#include "Updates.h"
#include "Workspace.h"
#include <QDateTime>
#include <QDesktopServices>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QXmlStreamReader>

namespace {
constexpr qint64 kMaxFeedBytes = 2 * 1024 * 1024;
const QString kDefaultFeedUrl = QStringLiteral("https://raw.githubusercontent.com/freesuton/GhostCut/main/windows-appcast.xml");
const QString kFallbackReleaseApiUrl = QStringLiteral("https://api.github.com/repos/freesuton/GhostCut/releases/latest");

struct ParsedVersion {
    QList<int> parts;
    QString prerelease;
    bool valid = false;
};

ParsedVersion parseVersion(QString raw) {
    raw = raw.trimmed();
    if (raw.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) raw.remove(0, 1);
    const int plus = raw.indexOf(QLatin1Char('+'));
    if (plus >= 0) raw = raw.left(plus);
    QString pre;
    const int dash = raw.indexOf(QLatin1Char('-'));
    if (dash >= 0) {
        pre = raw.mid(dash + 1).trimmed();
        raw = raw.left(dash);
    }
    const auto segments = raw.split(QLatin1Char('.'), Qt::KeepEmptyParts);
    if (segments.isEmpty() || segments.size() > 4) return {};
    ParsedVersion out;
    for (const auto& seg : segments) {
        bool ok = false;
        int n = seg.toInt(&ok);
        if (!ok || n < 0) return {};
        out.parts.append(n);
    }
    while (out.parts.size() < 3) out.parts.append(0);
    out.prerelease = pre;
    out.valid = true;
    return out;
}

QString stripHtml(QString text) {
    text.replace(QRegularExpression(QStringLiteral("<[^>]+>")), QStringLiteral(" "));
    text.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    return text.trimmed().left(600);
}
}

Updates::Updates(Workspace* w, QString directory) : QObject(w), workspace(w), home(std::move(directory)) {
    if (!settingsPath().isEmpty()) {
        QSettings prefs(settingsPath(), QSettings::IniFormat);
        checkedAt = prefs.value(QStringLiteral("lastCheck"), 0).toLongLong();
        skipped = prefs.value(QStringLiteral("skippedVersion")).toString().trimmed();
    }
}

QString Updates::settingsPath() const {
    return home.isEmpty() ? QString() : home + QStringLiteral("/updates.ini");
}

QString Updates::lastChecked() const {
    if (checkedAt <= 0) return QStringLiteral("Never");
    return QDateTime::fromSecsSinceEpoch(checkedAt).toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

int Updates::compareVersions(QString a, QString b) {
    const auto pa = parseVersion(a);
    const auto pb = parseVersion(b);
    if (!pa.valid || !pb.valid) return a.compare(b, Qt::CaseInsensitive);
    const int n = qMax(pa.parts.size(), pb.parts.size());
    for (int i = 0; i < n; ++i) {
        const int va = i < pa.parts.size() ? pa.parts.at(i) : 0;
        const int vb = i < pb.parts.size() ? pb.parts.at(i) : 0;
        if (va != vb) return va < vb ? -1 : 1;
    }
    if (pa.prerelease.isEmpty() && !pb.prerelease.isEmpty()) return 1;
    if (!pa.prerelease.isEmpty() && pb.prerelease.isEmpty()) return -1;
    return pa.prerelease.compare(pb.prerelease, Qt::CaseInsensitive);
}

bool Updates::isSafeUpdateUrl(const QUrl& url) {
    if (!url.isValid() || url.isRelative()) return false;
    if (url.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0) return false;
    if (url.host().isEmpty() || !url.userInfo().isEmpty()) return false;
    return true;
}

Updates::ReleaseInfo Updates::parseAppcast(const QByteArray& xml) {
    QXmlStreamReader reader(xml);
    bool inChannel = false;
    bool inItem = false;
    QString itemVersion, itemUrl, itemNotes, itemOs, itemSha256;
    ReleaseInfo best;

    auto consider = [&] {
        if (!itemOs.isEmpty() && itemOs.compare(QStringLiteral("windows"), Qt::CaseInsensitive) != 0 &&
            itemOs.compare(QStringLiteral("win64"), Qt::CaseInsensitive) != 0 &&
            itemOs.compare(QStringLiteral("windows-x64"), Qt::CaseInsensitive) != 0) {
            return;
        }
        const auto parsed = parseVersion(itemVersion);
        if (!parsed.valid) return;
        const QUrl target(itemUrl);
        if (!isSafeUpdateUrl(target)) return;
        if (!best.valid || compareVersions(itemVersion, best.version) > 0) {
            best = {itemVersion.trimmed(), target.toString(), stripHtml(itemNotes), itemSha256.trimmed(), true};
        }
    };

    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const auto name = reader.name().toString();
            if (name == QLatin1String("channel")) {
                inChannel = true;
            } else if (inChannel && name == QLatin1String("item")) {
                inItem = true;
                itemVersion.clear();
                itemUrl.clear();
                itemNotes.clear();
                itemOs.clear();
                itemSha256.clear();
            } else if (inItem) {
                if (name == QLatin1String("shortVersionString") || name == QLatin1String("version")) {
                    const auto v = reader.readElementText().trimmed();
                    if (name == QLatin1String("shortVersionString") || itemVersion.isEmpty()) itemVersion = v;
                } else if (name == QLatin1String("changes")) {
                    itemNotes = reader.readElementText();
                } else if (name == QLatin1String("description") && itemNotes.isEmpty()) {
                    itemNotes = reader.readElementText();
                } else if (name == QLatin1String("link") && itemUrl.isEmpty()) {
                    itemUrl = reader.readElementText().trimmed();
                } else if (name == QLatin1String("enclosure")) {
                    const auto attrs = reader.attributes();
                    const auto encUrl = attrs.value(QStringLiteral("url")).toString().trimmed();
                    if (!encUrl.isEmpty()) itemUrl = encUrl;
                    for (const auto& attr : attrs) {
                        const auto attrName = attr.name().toString();
                        if (attrName == QLatin1String("shortVersionString")) itemVersion = attr.value().toString().trimmed();
                        else if (attrName == QLatin1String("version") && itemVersion.isEmpty()) itemVersion = attr.value().toString().trimmed();
                        else if (attrName == QLatin1String("os")) itemOs = attr.value().toString().trimmed();
                        else if (attrName == QLatin1String("sha256")) itemSha256 = attr.value().toString().trimmed();
                    }
                }
            }
        } else if (token == QXmlStreamReader::EndElement) {
            const auto name = reader.name().toString();
            if (inItem && name == QLatin1String("item")) {
                consider();
                inItem = false;
            } else if (name == QLatin1String("channel")) {
                inChannel = false;
            }
        }
    }
    if (reader.hasError()) return {};
    return best;
}

Updates::ReleaseInfo Updates::parseGitHubRelease(const QByteArray& json) {
    QJsonParseError err;
    const auto doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError) return {};
    auto considerObj = [](const QJsonObject& obj, ReleaseInfo& best) {
        if (obj.value(QStringLiteral("draft")).toBool()) return;
        const auto version = obj.value(QStringLiteral("tag_name")).toString().trimmed();
        if (!parseVersion(version).valid) return;
        QString url = obj.value(QStringLiteral("html_url")).toString().trimmed();
        for (const auto& item : obj.value(QStringLiteral("assets")).toArray()) {
            const auto asset = item.toObject();
            const auto name = asset.value(QStringLiteral("name")).toString();
            const auto dl = asset.value(QStringLiteral("browser_download_url")).toString().trimmed();
            if ((name.endsWith(QStringLiteral("-x64-Setup.exe"), Qt::CaseInsensitive) ||
                 name.endsWith(QStringLiteral("-win-x64.zip"), Qt::CaseInsensitive)) && isSafeUpdateUrl(QUrl(dl))) {
                url = dl;
                break;
            }
        }
        const QUrl target(url);
        if (!isSafeUpdateUrl(target)) return;
        if (!best.valid || compareVersions(version, best.version) > 0) {
            QString cleanVersion = version;
            if (cleanVersion.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) cleanVersion.remove(0, 1);
            best = {cleanVersion, target.toString(), obj.value(QStringLiteral("body")).toString().trimmed().left(600), QString(), true};
        }
    };

    ReleaseInfo best;
    if (doc.isObject()) {
        considerObj(doc.object(), best);
    } else if (doc.isArray()) {
        for (const auto& entry : doc.array()) {
            if (entry.isObject()) considerObj(entry.toObject(), best);
        }
    }
    return best;
}

Updates::ReleaseInfo Updates::parseFeed(const QByteArray& data) {
    const auto trimmed = data.trimmed();
    if (trimmed.isEmpty()) return {};
    if (trimmed.startsWith('{') || trimmed.startsWith('[')) return parseGitHubRelease(trimmed);
    if (trimmed.startsWith('<')) return parseAppcast(trimmed);
    return {};
}

QUrl Updates::feedUrl() const {
    const auto overrideUrl = qEnvironmentVariable("GHOSTCUT_UPDATE_FEED_URL").trimmed();
    if (!overrideUrl.isEmpty()) {
        const QUrl candidate = QUrl::fromUserInput(overrideUrl);
        if (QStandardPaths::isTestModeEnabled() && candidate.isLocalFile()) return candidate;
        if (isSafeUpdateUrl(candidate)) return candidate;
        return {};
    }
    return QUrl(kDefaultFeedUrl);
}

void Updates::recordCheckTime() {
    checkedAt = QDateTime::currentSecsSinceEpoch();
    if (!settingsPath().isEmpty()) {
        QSettings(settingsPath(), QSettings::IniFormat).setValue(QStringLiteral("lastCheck"), checkedAt);
    }
}

void Updates::applyResult(const QByteArray& data, bool userInitiated, bool allowFallback) {
    const auto trimmed = data.trimmed();
    if (trimmed.isEmpty()) {
        if (allowFallback) {
            fetchUrl(QUrl(kFallbackReleaseApiUrl), userInitiated, false);
            return;
        }
        state = QStringLiteral("error");
        note = QStringLiteral("Update feed is empty.");
        emit changed();
        return;
    }
    const bool validXmlChannel = trimmed.startsWith('<') && trimmed.contains("<channel") && !trimmed.contains("<item");
    const auto info = parseFeed(trimmed);
    if (!info.valid) {
        if (validXmlChannel) {
            if (allowFallback) {
                fetchUrl(QUrl(kFallbackReleaseApiUrl), userInitiated, false);
                return;
            }
            recordCheckTime();
            state = QStringLiteral("up_to_date");
            latestVersion.clear();
            latestUrl.clear();
            latestNotes.clear();
            note = QStringLiteral("GhostCut %1 is up to date.").arg(currentVersion());
            emit changed();
            return;
        }
        state = QStringLiteral("error");
        note = userInitiated ? QStringLiteral("Could not read the update feed.") : QString();
        emit changed();
        return;
    }
    recordCheckTime();
    if (compareVersions(info.version, currentVersion()) > 0) {
        state = QStringLiteral("available");
        latestVersion = info.version;
        latestUrl = info.url;
        latestNotes = info.notes;
        note = QStringLiteral("GhostCut %1 is available.").arg(info.version);
        const bool shouldPrompt = userInitiated || skipped.isEmpty() || compareVersions(info.version, skipped) != 0;
        if (userInitiated && !skipped.isEmpty() && compareVersions(info.version, skipped) == 0) {
            skipped.clear();
            if (!settingsPath().isEmpty()) {
                QSettings(settingsPath(), QSettings::IniFormat).remove(QStringLiteral("skippedVersion"));
            }
        }
        emit changed();
        if (shouldPrompt) emit promptUpdate();
        return;
    }
    state = QStringLiteral("up_to_date");
    latestVersion.clear();
    latestUrl.clear();
    latestNotes.clear();
    note = QStringLiteral("GhostCut %1 is up to date.").arg(currentVersion());
    emit changed();
}

void Updates::fetchUrl(const QUrl& url, bool userInitiated, bool allowFallback) {
    QNetworkRequest request(url);
    request.setTransferTimeout(10000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("GhostCut-Windows/%1").arg(currentVersion()));
    if (url.host().compare(QStringLiteral("api.github.com"), Qt::CaseInsensitive) == 0) {
        request.setRawHeader("Accept", "application/vnd.github+json");
    }
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    auto* reply = network.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, userInitiated, allowFallback] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            if (allowFallback) {
                fetchUrl(QUrl(kFallbackReleaseApiUrl), userInitiated, false);
                return;
            }
            // GitHub Releases returns 404 when no release has been published yet.
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404 &&
                reply->url().host().compare(QStringLiteral("api.github.com"), Qt::CaseInsensitive) == 0) {
                recordCheckTime();
                state = QStringLiteral("up_to_date");
                latestVersion.clear();
                latestUrl.clear();
                latestNotes.clear();
                note = QStringLiteral("GhostCut %1 is up to date.").arg(currentVersion());
                emit changed();
                return;
            }
            state = QStringLiteral("error");
            note = userInitiated ? QStringLiteral("Could not check for updates. Check your internet connection.") : QString();
            emit changed();
            return;
        }
        if (!isSafeUpdateUrl(reply->url())) {
            state = QStringLiteral("error");
            note = QStringLiteral("Rejected insecure update redirect.");
            emit changed();
            return;
        }
        const auto data = reply->read(kMaxFeedBytes + 1);
        if (data.size() > kMaxFeedBytes) {
            state = QStringLiteral("error");
            note = QStringLiteral("Update feed is too large.");
            emit changed();
            return;
        }
        applyResult(data, userInitiated, allowFallback);
    });
}

void Updates::check(bool userInitiated) {
    if (checking()) return;
    const QUrl url = feedUrl();
    if (!url.isValid()) {
        state = QStringLiteral("error");
        note = QStringLiteral("Update feed URL must use HTTPS.");
        emit changed();
        return;
    }
    state = QStringLiteral("checking");
    note = QStringLiteral("Checking for updates…");
    emit changed();

    if (url.isLocalFile()) {
        QFile file(url.toLocalFile());
        if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxFeedBytes) {
            state = QStringLiteral("error");
            note = QStringLiteral("Could not open local update feed.");
            emit changed();
            return;
        }
        applyResult(file.readAll(), userInitiated, false);
        return;
    }

    const bool allowFallback = qEnvironmentVariable("GHOSTCUT_UPDATE_FEED_URL").trimmed().isEmpty() &&
                               url.toString() == kDefaultFeedUrl;
    fetchUrl(url, userInitiated, allowFallback);
}

bool Updates::openDownload() const {
    const QUrl target(latestUrl.isEmpty() ? releasesPage() : latestUrl);
    return isSafeUpdateUrl(target) && QDesktopServices::openUrl(target);
}

bool Updates::openReleases() const {
    return QDesktopServices::openUrl(QUrl(releasesPage()));
}

void Updates::skipAvailable() {
    if (latestVersion.isEmpty()) return;
    skipped = latestVersion;
    if (!settingsPath().isEmpty()) {
        QSettings(settingsPath(), QSettings::IniFormat).setValue(QStringLiteral("skippedVersion"), skipped);
    }
    emit changed();
}

void Updates::scheduleAutomatic() {
    if (QStandardPaths::isTestModeEnabled()) return;
    // Always check in the background shortly after launch; silent unless a newer version exists.
    QTimer::singleShot(2500, this, [this] {
        if (!checking()) check(false);
    });
}
