#include "Updates.h"
#include "Workspace.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QXmlStreamReader>
#include <QtEndian>

namespace {
constexpr qint64 kMaxFeedBytes = 2 * 1024 * 1024;
constexpr qint64 kMaxPatchBytes = 128 * 1024 * 1024;
constexpr qint64 kMaxUncompressedPatchBytes = 512 * 1024 * 1024;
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

bool isHexSha256(const QString& s) {
    static const QRegularExpression re(QStringLiteral("^[0-9a-fA-F]{64}$"));
    return re.match(s.trimmed()).hasMatch();
}

QString stripHtml(QString text) {
    text.replace(QRegularExpression(QStringLiteral("<[^>]+>")), QStringLiteral(" "));
    text.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    return text.trimmed().left(600);
}

QString formatByteSize(qint64 bytes) {
    if (bytes <= 0) return {};
    if (bytes < 1024 * 1024) return QStringLiteral("%1 KB").arg(qMax<qint64>(1, (bytes + 512) / 1024));
    return QStringLiteral("%1 MB").arg(QString::number(double(bytes) / (1024.0 * 1024.0), 'f', 1));
}

QString tarExecutable() {
#ifdef Q_OS_WIN
    const QString sysTar = QStringLiteral("C:/Windows/System32/tar.exe");
    if (QFileInfo::exists(sysTar)) return sysTar;
    return QStringLiteral("tar.exe");
#else
    return QStringLiteral("/usr/bin/tar");
#endif
}

QString psSingleQuote(QString s) {
    return QLatin1Char('\'') + s.replace(QLatin1Char('\''), QStringLiteral("''")) + QLatin1Char('\'');
}
}

Updates::Updates(Workspace* w, QString directory) : QObject(w), workspace(w), home(std::move(directory)) {
    if (!settingsPath().isEmpty()) {
        QSettings prefs(settingsPath(), QSettings::IniFormat);
        checkedAt = prefs.value(QStringLiteral("lastCheck"), 0).toLongLong();
        skipped = prefs.value(QStringLiteral("skippedVersion")).toString().trimmed();
    }
    if (workspace) {
        connect(workspace, &Workspace::readyToQuit, this, [this] {
            if (!pendingStageDir.isEmpty() && !helperLaunched) {
                helperLaunched = launchPendingPatchHelper();
            }
        });
    }
}

QString Updates::settingsPath() const {
    return home.isEmpty() ? QString() : home + QStringLiteral("/updates.ini");
}

QString Updates::installDirectory() const {
    return QCoreApplication::applicationDirPath();
}

bool Updates::canWriteInstallDir() const {
#ifdef Q_OS_WIN
    const QString dir = installDirectory();
    if (dir.isEmpty()) return false;
    QFile probe(dir + QStringLiteral("/.ghostcut-update-probe-%1.tmp").arg(QCoreApplication::applicationPid()));
    if (!probe.open(QIODevice::WriteOnly)) return false;
    probe.close();
    probe.remove();
    return true;
#else
    return QStandardPaths::isTestModeEnabled();
#endif
}

bool Updates::hasPatch() const {
    return hasUpdate() && activePatch.valid() && canWriteInstallDir();
}

QString Updates::patchSizeText() const {
    return activePatch.valid() ? formatByteSize(activePatch.length) : QString();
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

bool Updates::isSafeRelativePath(const QString& rel) {
    if (rel.isEmpty() || rel.startsWith(QLatin1Char('/')) || rel.startsWith(QLatin1Char('\\'))) return false;
    if (rel.contains(QLatin1Char('\\')) || rel.contains(QLatin1Char('\0'))) return false;
    for (const auto& ch : rel) {
        if (ch.unicode() < 0x20) return false;
    }
    const auto parts = rel.split(QLatin1Char('/'), Qt::KeepEmptyParts);
    for (const auto& part : parts) {
        if (part.isEmpty() || part == QLatin1String(".") || part == QLatin1String("..")) return false;
        if (part.contains(QLatin1Char(':'))) return false;
    }
    return true;
}

QString Updates::sha256File(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file)) return {};
    return QString::fromLatin1(hash.result().toHex());
}

bool Updates::inspectZipSafe(const QString& zipPath, QString* errorOut) {
    auto fail = [&](const QString& msg) {
        if (errorOut) *errorOut = msg;
        return false;
    };
    QFile file(zipPath);
    if (!file.open(QIODevice::ReadOnly)) return fail(QStringLiteral("Could not open patch archive."));
    const qint64 fileSize = file.size();
    if (fileSize < 22 || fileSize > kMaxPatchBytes) return fail(QStringLiteral("Invalid patch archive size."));

    const qint64 tailSize = qMin<qint64>(fileSize, 65557);
    if (!file.seek(fileSize - tailSize)) return fail(QStringLiteral("Failed to seek patch archive."));
    const QByteArray tail = file.read(tailSize);
    int eocdPos = -1;
    for (int i = tail.size() - 22; i >= 0; --i) {
        if (qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(tail.constData() + i)) == 0x06054b50u) {
            const quint16 commentLen = qFromLittleEndian<quint16>(reinterpret_cast<const uchar*>(tail.constData() + i + 20));
            if (i + 22 + commentLen == tail.size()) {
                eocdPos = i;
                break;
            }
        }
    }
    if (eocdPos < 0) return fail(QStringLiteral("Malformed ZIP archive (missing central directory)."));
    const auto* eocd = reinterpret_cast<const uchar*>(tail.constData() + eocdPos);
    const quint16 entryCount = qFromLittleEndian<quint16>(eocd + 10);
    const quint32 cdSize = qFromLittleEndian<quint32>(eocd + 12);
    const quint32 cdOffset = qFromLittleEndian<quint32>(eocd + 16);
    if (entryCount == 0 || qint64(cdOffset) + qint64(cdSize) > fileSize) {
        return fail(QStringLiteral("Invalid ZIP central directory bounds."));
    }
    if (!file.seek(cdOffset)) return fail(QStringLiteral("Could not seek ZIP central directory."));
    const QByteArray cd = file.read(cdSize);
    if (cd.size() != qint64(cdSize)) return fail(QStringLiteral("Truncated ZIP central directory."));

    int pos = 0;
    qint64 totalUncompressed = 0;
    bool hasManifest = false;
    for (quint16 idx = 0; idx < entryCount; ++idx) {
        if (pos + 46 > cd.size()) return fail(QStringLiteral("Truncated ZIP entry header."));
        const auto* hdr = reinterpret_cast<const uchar*>(cd.constData() + pos);
        if (qFromLittleEndian<quint32>(hdr) != 0x02014b50u) return fail(QStringLiteral("Bad ZIP entry signature."));
        const quint16 verMadeBy = qFromLittleEndian<quint16>(hdr + 4);
        const quint32 uncompressed = qFromLittleEndian<quint32>(hdr + 24);
        const quint16 nameLen = qFromLittleEndian<quint16>(hdr + 28);
        const quint16 extraLen = qFromLittleEndian<quint16>(hdr + 30);
        const quint16 commentLen = qFromLittleEndian<quint16>(hdr + 32);
        const quint32 externalAttr = qFromLittleEndian<quint32>(hdr + 38);
        if (pos + 46 + nameLen + extraLen + commentLen > cd.size()) return fail(QStringLiteral("ZIP entry overflows central directory."));

        const QString name = QString::fromUtf8(cd.constData() + pos + 46, nameLen);
        pos += 46 + nameLen + extraLen + commentLen;
        if (name.endsWith(QLatin1Char('/'))) {
            const QString dirRel = name.left(name.size() - 1);
            if (!dirRel.isEmpty() && !isSafeRelativePath(dirRel)) return fail(QStringLiteral("Unsafe directory path in patch archive."));
            continue;
        }
        if (!isSafeRelativePath(name)) return fail(QStringLiteral("Unsafe file path in patch archive: %1").arg(name));
        if ((verMadeBy >> 8) == 3) {
            const quint32 unixMode = (externalAttr >> 16) & 0170000u;
            if (unixMode == 0120000u) return fail(QStringLiteral("Symlinks are not allowed in patch archive."));
        }
        totalUncompressed += uncompressed;
        if (totalUncompressed > kMaxUncompressedPatchBytes) return fail(QStringLiteral("Patch archive expands beyond size limit."));
        if (name == QLatin1String("manifest.json")) hasManifest = true;
    }
    if (!hasManifest) return fail(QStringLiteral("Patch archive is missing manifest.json."));
    return true;
}

bool Updates::verifyAndStagePatch(const QString& zipPath, const QString& expectedSha256,
                                  const QString& fromVersion, const QString& toVersion,
                                  const QString& stageDir, QString* errorOut) {
    auto fail = [&](const QString& msg) {
        if (errorOut) *errorOut = msg;
        return false;
    };
    if (!isHexSha256(expectedSha256)) return fail(QStringLiteral("Missing expected patch checksum."));
    const QString actualZipSha = sha256File(zipPath);
    if (actualZipSha.compare(expectedSha256.trimmed(), Qt::CaseInsensitive) != 0) {
        return fail(QStringLiteral("Downloaded patch checksum mismatch."));
    }
    if (!inspectZipSafe(zipPath, errorOut)) return false;

    QDir dir(stageDir);
    if (dir.exists()) dir.removeRecursively();
    if (!QDir().mkpath(stageDir)) return fail(QStringLiteral("Could not create patch staging directory."));

    QProcess tar;
    tar.start(tarExecutable(), {QStringLiteral("-xf"), zipPath, QStringLiteral("-C"), stageDir});
    if (!tar.waitForFinished(60000) || tar.exitStatus() != QProcess::NormalExit || tar.exitCode() != 0) {
        dir.removeRecursively();
        return fail(QStringLiteral("Failed to extract patch archive."));
    }

    QFile mf(stageDir + QStringLiteral("/manifest.json"));
    if (!mf.open(QIODevice::ReadOnly)) {
        dir.removeRecursively();
        return fail(QStringLiteral("Missing manifest.json in extracted patch."));
    }
    QJsonParseError err;
    const auto doc = QJsonDocument::fromJson(mf.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        dir.removeRecursively();
        return fail(QStringLiteral("Invalid patch manifest JSON."));
    }
    const auto obj = doc.object();
    if (obj.value(QStringLiteral("format")).toInt() != 1) {
        dir.removeRecursively();
        return fail(QStringLiteral("Unsupported patch manifest format."));
    }
    if (compareVersions(obj.value(QStringLiteral("fromVersion")).toString(), fromVersion) != 0 ||
        compareVersions(obj.value(QStringLiteral("toVersion")).toString(), toVersion) != 0) {
        dir.removeRecursively();
        return fail(QStringLiteral("Patch version does not match this installation."));
    }
    const auto files = obj.value(QStringLiteral("files")).toArray();
    for (const auto& item : files) {
        const auto entry = item.toObject();
        const QString rel = entry.value(QStringLiteral("path")).toString();
        const QString sha = entry.value(QStringLiteral("sha256")).toString();
        const qint64 expectedSize = entry.value(QStringLiteral("size")).toInteger(-1);
        if (!isSafeRelativePath(rel) || !isHexSha256(sha) || expectedSize < 0) {
            dir.removeRecursively();
            return fail(QStringLiteral("Invalid file entry in patch manifest."));
        }
        const QString stagedPath = stageDir + QLatin1Char('/') + rel;
        QFileInfo fi(stagedPath);
        if (!fi.exists() || !fi.isFile() || fi.isSymLink() || fi.size() != expectedSize) {
            dir.removeRecursively();
            return fail(QStringLiteral("Staged patch file missing or size mismatch: %1").arg(rel));
        }
        if (sha256File(stagedPath).compare(sha, Qt::CaseInsensitive) != 0) {
            dir.removeRecursively();
            return fail(QStringLiteral("Staged patch file checksum mismatch: %1").arg(rel));
        }
    }
    for (const auto& rem : obj.value(QStringLiteral("removed")).toArray()) {
        if (!isSafeRelativePath(rem.toString())) {
            dir.removeRecursively();
            return fail(QStringLiteral("Invalid removed path in patch manifest."));
        }
    }
    return true;
}

bool Updates::applyStagedPatch(const QString& stageDir, const QString& targetDir, QString* errorOut) {
    auto fail = [&](const QString& msg) {
        if (errorOut) *errorOut = msg;
        return false;
    };
    QFile mf(stageDir + QStringLiteral("/manifest.json"));
    if (!mf.open(QIODevice::ReadOnly)) return fail(QStringLiteral("Missing staged manifest.json."));
    const auto obj = QJsonDocument::fromJson(mf.readAll()).object();
    if (obj.value(QStringLiteral("format")).toInt() != 1) return fail(QStringLiteral("Invalid staged manifest."));

    const QString backupDir = stageDir + QStringLiteral("/.backup");
    QDir(backupDir).removeRecursively();
    if (!QDir().mkpath(backupDir)) return fail(QStringLiteral("Could not create backup directory."));

    QStringList backedUp;
    QStringList created;
    auto rollback = [&] {
        for (const auto& rel : created) QFile::remove(targetDir + QLatin1Char('/') + rel);
        for (const auto& rel : backedUp) {
            const QString dst = targetDir + QLatin1Char('/') + rel;
            QFile::remove(dst);
            QFile::copy(backupDir + QLatin1Char('/') + rel, dst);
        }
    };

    const auto files = obj.value(QStringLiteral("files")).toArray();
    for (const auto& item : files) {
        const auto entry = item.toObject();
        const QString rel = entry.value(QStringLiteral("path")).toString();
        if (!isSafeRelativePath(rel)) { rollback(); return fail(QStringLiteral("Unsafe path in manifest.")); }
        const QString src = stageDir + QLatin1Char('/') + rel;
        const QString dst = targetDir + QLatin1Char('/') + rel;
        if (QFileInfo::exists(dst)) {
            const QString bak = backupDir + QLatin1Char('/') + rel;
            QDir().mkpath(QFileInfo(bak).path());
            if (!QFile::copy(dst, bak)) { rollback(); return fail(QStringLiteral("Failed to back up %1").arg(rel)); }
            backedUp.append(rel);
            if (!QFile::remove(dst)) { rollback(); return fail(QStringLiteral("Failed to replace %1").arg(rel)); }
        } else {
            QDir().mkpath(QFileInfo(dst).path());
            created.append(rel);
        }
        if (!QFile::copy(src, dst)) { rollback(); return fail(QStringLiteral("Failed to write %1").arg(rel)); }
    }
    for (const auto& rem : obj.value(QStringLiteral("removed")).toArray()) {
        const QString rel = rem.toString();
        if (!isSafeRelativePath(rel)) continue;
        const QString dst = targetDir + QLatin1Char('/') + rel;
        if (QFileInfo::exists(dst)) {
            const QString bak = backupDir + QLatin1Char('/') + rel;
            QDir().mkpath(QFileInfo(bak).path());
            QFile::copy(dst, bak);
            backedUp.append(rel);
            if (!QFile::remove(dst)) { rollback(); return fail(QStringLiteral("Failed to remove %1").arg(rel)); }
        }
    }
    QDir(backupDir).removeRecursively();
    return true;
}

Updates::ReleaseInfo Updates::parseAppcast(const QByteArray& xml) {
    QXmlStreamReader reader(xml);
    bool inChannel = false;
    bool inItem = false;
    QString itemVersion, itemUrl, itemNotes, itemOs, itemSha256;
    qint64 itemLength = 0;
    QList<PatchInfo> itemPatches;
    ReleaseInfo best;

    auto osMatches = [](const QString& os) {
        return os.isEmpty() || os.compare(QStringLiteral("windows"), Qt::CaseInsensitive) == 0 ||
               os.compare(QStringLiteral("win64"), Qt::CaseInsensitive) == 0 ||
               os.compare(QStringLiteral("windows-x64"), Qt::CaseInsensitive) == 0;
    };

    auto consider = [&] {
        if (!osMatches(itemOs)) return;
        const auto parsed = parseVersion(itemVersion);
        if (!parsed.valid) return;
        const QUrl target(itemUrl);
        if (!isSafeUpdateUrl(target)) return;
        if (!best.valid || compareVersions(itemVersion, best.version) > 0) {
            best = {itemVersion.trimmed(), target.toString(), stripHtml(itemNotes), itemSha256.trimmed(), true, itemLength, itemPatches};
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
                itemLength = 0;
                itemPatches.clear();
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
                    itemLength = attrs.value(QStringLiteral("length")).toLongLong();
                    for (const auto& attr : attrs) {
                        const auto attrName = attr.name().toString();
                        if (attrName == QLatin1String("shortVersionString")) itemVersion = attr.value().toString().trimmed();
                        else if (attrName == QLatin1String("version") && itemVersion.isEmpty()) itemVersion = attr.value().toString().trimmed();
                        else if (attrName == QLatin1String("os")) itemOs = attr.value().toString().trimmed();
                        else if (attrName == QLatin1String("sha256")) itemSha256 = attr.value().toString().trimmed();
                    }
                } else if (name == QLatin1String("patch")) {
                    const auto attrs = reader.attributes();
                    PatchInfo patch;
                    QString patchOs;
                    patch.url = attrs.value(QStringLiteral("url")).toString().trimmed();
                    patch.length = attrs.value(QStringLiteral("length")).toLongLong();
                    for (const auto& attr : attrs) {
                        const auto attrName = attr.name().toString();
                        if (attrName == QLatin1String("deltaFrom")) patch.fromVersion = attr.value().toString().trimmed();
                        else if (attrName == QLatin1String("sha256")) patch.sha256 = attr.value().toString().trimmed().toLower();
                        else if (attrName == QLatin1String("os")) patchOs = attr.value().toString().trimmed();
                    }
                    if (osMatches(patchOs) && parseVersion(patch.fromVersion).valid &&
                        isSafeUpdateUrl(QUrl(patch.url)) && isHexSha256(patch.sha256)) {
                        itemPatches.append(patch);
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
    static const QRegularExpression patchRe(QStringLiteral("-from-([0-9]+\\.[0-9]+\\.[0-9]+(?:-[0-9A-Za-z.]+)?)-win-x64-patch\\.zip$"),
                                            QRegularExpression::CaseInsensitiveOption);
    auto considerObj = [](const QJsonObject& obj, ReleaseInfo& best) {
        if (obj.value(QStringLiteral("draft")).toBool()) return;
        const auto version = obj.value(QStringLiteral("tag_name")).toString().trimmed();
        if (!parseVersion(version).valid) return;
        QString url = obj.value(QStringLiteral("html_url")).toString().trimmed();
        qint64 fullLength = 0;
        QList<PatchInfo> patches;
        for (const auto& item : obj.value(QStringLiteral("assets")).toArray()) {
            const auto asset = item.toObject();
            const auto name = asset.value(QStringLiteral("name")).toString();
            const auto dl = asset.value(QStringLiteral("browser_download_url")).toString().trimmed();
            const auto m = patchRe.match(name);
            if (m.hasMatch() && isSafeUpdateUrl(QUrl(dl))) {
                const QString digest = asset.value(QStringLiteral("digest")).toString().trimmed();
                if (digest.startsWith(QLatin1String("sha256:"), Qt::CaseInsensitive)) {
                    const QString hex = digest.mid(7).trimmed().toLower();
                    if (isHexSha256(hex)) {
                        patches.append({m.captured(1), dl, hex, asset.value(QStringLiteral("size")).toInteger(0)});
                    }
                }
                continue;
            }
            if ((name.endsWith(QStringLiteral("-x64-Setup.exe"), Qt::CaseInsensitive) ||
                 name.endsWith(QStringLiteral("-win-x64.zip"), Qt::CaseInsensitive)) && isSafeUpdateUrl(QUrl(dl))) {
                url = dl;
                fullLength = asset.value(QStringLiteral("size")).toInteger(0);
            }
        }
        const QUrl target(url);
        if (!isSafeUpdateUrl(target)) return;
        if (!best.valid || compareVersions(version, best.version) > 0) {
            QString cleanVersion = version;
            if (cleanVersion.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) cleanVersion.remove(0, 1);
            best = {cleanVersion, target.toString(), obj.value(QStringLiteral("body")).toString().trimmed().left(600),
                    QString(), true, fullLength, patches};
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
            activePatch = {};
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
        activePatch = {};
        for (const auto& p : info.patches) {
            if (compareVersions(p.fromVersion, currentVersion()) == 0) {
                activePatch = p;
                break;
            }
        }
        note = hasPatch() && !patchSizeText().isEmpty()
            ? QStringLiteral("GhostCut %1 is available (incremental update %2).").arg(info.version, patchSizeText())
            : QStringLiteral("GhostCut %1 is available.").arg(info.version);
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
    activePatch = {};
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
            if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 404 &&
                reply->url().host().compare(QStringLiteral("api.github.com"), Qt::CaseInsensitive) == 0) {
                recordCheckTime();
                state = QStringLiteral("up_to_date");
                latestVersion.clear();
                latestUrl.clear();
                latestNotes.clear();
                activePatch = {};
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
    if (checking() || installing()) return;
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

bool Updates::installUpdate() {
    if (readyToRestart()) {
        if (workspace) workspace->quit();
        return true;
    }
    if (installing()) return false;
    if (!hasPatch()) return openDownload();

    const QUrl url(activePatch.url);
    if (!isSafeUpdateUrl(url)) return openDownload();

    const QString tempRoot = QDir::tempPath() + QStringLiteral("/ghostcut-update-%1").arg(latestVersion);
    QDir().mkpath(tempRoot);
    const QString zipPath = tempRoot + QStringLiteral("/patch.zip");
    QFile::remove(zipPath);

    auto* outFile = new QFile(zipPath, this);
    if (!outFile->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        outFile->deleteLater();
        state = QStringLiteral("error");
        note = QStringLiteral("Could not create temporary download file.");
        emit changed();
        return false;
    }

    QNetworkRequest req(url);
    req.setTransferTimeout(60000);
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("GhostCut-Windows/%1").arg(currentVersion()));
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);

    state = QStringLiteral("downloading");
    downloadRatio = 0.0;
    note = QStringLiteral("Downloading GhostCut %1 patch (%2)…").arg(latestVersion, patchSizeText());
    emit changed();

    QNetworkReply* reply = network.get(req);
    activeDownload = reply;
    qint64* written = new qint64(0);

    connect(reply, &QNetworkReply::readyRead, this, [this, reply, outFile, written] {
        const QByteArray chunk = reply->readAll();
        *written += chunk.size();
        if (*written > kMaxPatchBytes) {
            reply->abort();
            return;
        }
        outFile->write(chunk);
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        const qint64 denom = total > 0 ? total : activePatch.length;
        if (denom > 0) {
            downloadRatio = qBound(0.0, double(got) / double(denom), 1.0);
            emit changed();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, outFile, written, zipPath] {
        const bool aborted = reply->error() == QNetworkReply::OperationCanceledError;
        const auto err = reply->error();
        const QUrl finalUrl = reply->url();
        outFile->flush();
        outFile->close();
        outFile->deleteLater();
        delete written;
        reply->deleteLater();
        activeDownload = nullptr;

        if (aborted && state == QLatin1String("available")) {
            QFile::remove(zipPath);
            return;
        }
        if (err != QNetworkReply::NoError || !isSafeUpdateUrl(finalUrl)) {
            QFile::remove(zipPath);
            state = QStringLiteral("error");
            note = QStringLiteral("Patch download failed. You can still download the full ZIP.");
            emit changed();
            return;
        }
        finishPatchDownload(zipPath);
    });
    return true;
}

void Updates::cancelInstall() {
    if (activeDownload) {
        state = QStringLiteral("available");
        downloadRatio = 0.0;
        note = QStringLiteral("GhostCut %1 is available (incremental update %2).").arg(latestVersion, patchSizeText());
        activeDownload->abort();
        emit changed();
    }
}

void Updates::finishPatchDownload(const QString& zipPath) {
    state = QStringLiteral("installing");
    downloadRatio = 1.0;
    note = QStringLiteral("Verifying and preparing GhostCut %1…").arg(latestVersion);
    emit changed();

    const QString stageDir = QDir::tempPath() + QStringLiteral("/ghostcut-update-%1/stage").arg(latestVersion);
    QString err;
    if (!verifyAndStagePatch(zipPath, activePatch.sha256, currentVersion(), latestVersion, stageDir, &err)) {
        QFile::remove(zipPath);
        state = QStringLiteral("error");
        note = err + QStringLiteral(" You can download the full ZIP instead.");
        emit changed();
        return;
    }
    QFile::remove(zipPath);
    pendingStageDir = stageDir;
    helperLaunched = false;
    state = QStringLiteral("ready_to_restart");
    note = QStringLiteral("GhostCut %1 is ready to install and relaunch.").arg(latestVersion);
    emit changed();
    if (workspace) workspace->quit();
}

bool Updates::launchPendingPatchHelper() {
#ifdef Q_OS_WIN
    if (pendingStageDir.isEmpty()) return false;
    const QString targetDir = QDir::toNativeSeparators(installDirectory());
    const QString stageDir = QDir::toNativeSeparators(pendingStageDir);
    const QString backupDir = QDir::toNativeSeparators(QDir::tempPath() + QStringLiteral("/ghostcut-backup-%1").arg(QCoreApplication::applicationPid()));
    const QString scriptPath = QDir::toNativeSeparators(QDir::tempPath() + QStringLiteral("/ghostcut-apply-%1.ps1").arg(QCoreApplication::applicationPid()));
    const qint64 pid = QCoreApplication::applicationPid();

    const QString ps = QStringLiteral(
        "$ErrorActionPreference = 'Stop'\n"
        "$ParentPid = %1\n"
        "$StageDir = %2\n"
        "$TargetDir = %3\n"
        "$BackupDir = %4\n"
        "$ScriptPath = %5\n"
        "for ($i = 0; $i -lt 100; $i++) {\n"
        "  if (-not (Get-Process -Id $ParentPid -ErrorAction SilentlyContinue)) { break }\n"
        "  Start-Sleep -Milliseconds 200\n"
        "}\n"
        "Start-Sleep -Milliseconds 300\n"
        "$manifest = Get-Content -LiteralPath (Join-Path $StageDir 'manifest.json') -Raw -Encoding UTF8 | ConvertFrom-Json\n"
        "if (Test-Path -LiteralPath $BackupDir) { Remove-Item -LiteralPath $BackupDir -Recurse -Force }\n"
        "New-Item -ItemType Directory -Path $BackupDir -Force | Out-Null\n"
        "$backedUp = @()\n"
        "$created = @()\n"
        "try {\n"
        "  foreach ($f in $manifest.files) {\n"
        "    $rel = $f.path -replace '/', '\\'\n"
        "    $src = Join-Path $StageDir $rel\n"
        "    $dst = Join-Path $TargetDir $rel\n"
        "    $dstParent = Split-Path -Parent $dst\n"
        "    if (-not (Test-Path -LiteralPath $dstParent)) { New-Item -ItemType Directory -Path $dstParent -Force | Out-Null }\n"
        "    if (Test-Path -LiteralPath $dst) {\n"
        "      $bak = Join-Path $BackupDir $rel\n"
        "      New-Item -ItemType Directory -Path (Split-Path -Parent $bak) -Force | Out-Null\n"
        "      Copy-Item -LiteralPath $dst -Destination $bak -Force\n"
        "      $backedUp += $rel\n"
        "    } else {\n"
        "      $created += $rel\n"
        "    }\n"
        "    Copy-Item -LiteralPath $src -Destination $dst -Force\n"
        "  }\n"
        "  foreach ($r in $manifest.removed) {\n"
        "    $rel = $r -replace '/', '\\'\n"
        "    $dst = Join-Path $TargetDir $rel\n"
        "    if (Test-Path -LiteralPath $dst) {\n"
        "      $bak = Join-Path $BackupDir $rel\n"
        "      New-Item -ItemType Directory -Path (Split-Path -Parent $bak) -Force | Out-Null\n"
        "      Copy-Item -LiteralPath $dst -Destination $bak -Force\n"
        "      $backedUp += $rel\n"
        "      Remove-Item -LiteralPath $dst -Force\n"
        "    }\n"
        "  }\n"
        "  Remove-Item -LiteralPath $BackupDir -Recurse -Force -ErrorAction SilentlyContinue\n"
        "  Remove-Item -LiteralPath (Split-Path -Parent $StageDir) -Recurse -Force -ErrorAction SilentlyContinue\n"
        "} catch {\n"
        "  foreach ($rel in $created) { Remove-Item -LiteralPath (Join-Path $TargetDir $rel) -Force -ErrorAction SilentlyContinue }\n"
        "  foreach ($rel in $backedUp) { Copy-Item -LiteralPath (Join-Path $BackupDir $rel) -Destination (Join-Path $TargetDir $rel) -Force -ErrorAction SilentlyContinue }\n"
        "}\n"
        "$exe = Join-Path $TargetDir 'GhostCut.exe'\n"
        "if (Test-Path -LiteralPath $exe) { Start-Process -FilePath $exe }\n"
        "Remove-Item -LiteralPath $ScriptPath -Force -ErrorAction SilentlyContinue\n"
    ).arg(QString::number(pid), psSingleQuote(stageDir), psSingleQuote(targetDir), psSingleQuote(backupDir), psSingleQuote(scriptPath));

    QFile sf(scriptPath);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    sf.write("\xEF\xBB\xBF");
    sf.write(ps.toUtf8());
    sf.close();
    return QProcess::startDetached(
        QStringLiteral("powershell.exe"),
        {QStringLiteral("-NoProfile"), QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass"),
         QStringLiteral("-WindowStyle"), QStringLiteral("Hidden"), QStringLiteral("-File"), scriptPath});
#else
    return false;
#endif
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
    QTimer::singleShot(2500, this, [this] {
        if (!checking()) check(false);
    });
}
