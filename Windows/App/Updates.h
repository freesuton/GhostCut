#pragma once
#include <QNetworkAccessManager>
#include <QObject>
#include <QUrl>

class Workspace;

class Updates final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString releasesPage READ releasesPage CONSTANT)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(QString availableVersion READ availableVersion NOTIFY changed)
    Q_PROPERTY(QString releaseNotes READ releaseNotes NOTIFY changed)
    Q_PROPERTY(QString downloadUrl READ downloadUrl NOTIFY changed)
    Q_PROPERTY(QString lastChecked READ lastChecked NOTIFY changed)
    Q_PROPERTY(QString skippedVersion READ skippedVersion NOTIFY changed)
    Q_PROPERTY(bool checking READ checking NOTIFY changed)
    Q_PROPERTY(bool hasUpdate READ hasUpdate NOTIFY changed)
public:
    struct ReleaseInfo {
        QString version;
        QString url;
        QString notes;
        QString sha256;
        bool valid = false;
    };

    Updates(Workspace* workspace, QString directory);

    QString currentVersion() const { return QStringLiteral(GHOSTCUT_VERSION); }
    QString releasesPage() const { return QStringLiteral("https://github.com/freesuton/GhostCut/releases"); }
    QString status() const { return state; }
    QString message() const { return note; }
    QString availableVersion() const { return latestVersion; }
    QString releaseNotes() const { return latestNotes; }
    QString downloadUrl() const { return latestUrl; }
    QString lastChecked() const;
    QString skippedVersion() const { return skipped; }
    bool checking() const { return state == QLatin1String("checking"); }
    bool hasUpdate() const { return state == QLatin1String("available"); }

    Q_INVOKABLE void check(bool userInitiated = true);
    Q_INVOKABLE bool openDownload() const;
    Q_INVOKABLE bool openReleases() const;
    Q_INVOKABLE void skipAvailable();
    void scheduleAutomatic();

    static int compareVersions(QString a, QString b);
    static bool isSafeUpdateUrl(const QUrl& url);
    static ReleaseInfo parseAppcast(const QByteArray& xml);
    static ReleaseInfo parseGitHubRelease(const QByteArray& json);
    static ReleaseInfo parseFeed(const QByteArray& data);

signals:
    void changed();
    void promptUpdate();

private:
    Workspace* workspace;
    QString home;
    QNetworkAccessManager network;
    QString state = QStringLiteral("idle");
    QString note;
    QString latestVersion;
    QString latestNotes;
    QString latestUrl;
    QString skipped;
    qint64 checkedAt = 0;

    QString settingsPath() const;
    QUrl feedUrl() const;
    void fetchUrl(const QUrl& url, bool userInitiated, bool allowFallback);
    void applyResult(const QByteArray& data, bool userInitiated, bool allowFallback);
    void recordCheckTime();
};
