#pragma once
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QUrl>

class QNetworkReply;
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
    Q_PROPERTY(bool hasPatch READ hasPatch NOTIFY changed)
    Q_PROPERTY(bool installing READ installing NOTIFY changed)
    Q_PROPERTY(bool readyToRestart READ readyToRestart NOTIFY changed)
    Q_PROPERTY(double progress READ progress NOTIFY changed)
    Q_PROPERTY(QString patchSizeText READ patchSizeText NOTIFY changed)
public:
    struct PatchInfo {
        QString fromVersion;
        QString url;
        QString sha256;
        qint64 length = 0;
        bool valid() const { return !fromVersion.isEmpty() && !url.isEmpty() && sha256.size() == 64; }
    };

    struct ReleaseInfo {
        QString version;
        QString url;
        QString notes;
        QString sha256;
        bool valid = false;
        qint64 length = 0;
        QList<PatchInfo> patches;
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
    bool hasUpdate() const { return !latestVersion.isEmpty() && (state == QLatin1String("available") || installing() || readyToRestart() || state == QLatin1String("error")); }
    bool hasPatch() const;
    bool installing() const { return state == QLatin1String("downloading") || state == QLatin1String("installing"); }
    bool readyToRestart() const { return state == QLatin1String("ready_to_restart"); }
    double progress() const { return downloadRatio; }
    QString patchSizeText() const;

    Q_INVOKABLE void check(bool userInitiated = true);
    Q_INVOKABLE bool openDownload() const;
    Q_INVOKABLE bool openReleases() const;
    Q_INVOKABLE void skipAvailable();
    Q_INVOKABLE bool installUpdate();
    Q_INVOKABLE void cancelInstall();
    void scheduleAutomatic();

    static int compareVersions(QString a, QString b);
    static bool isSafeUpdateUrl(const QUrl& url);
    static bool isSafeRelativePath(const QString& rel);
    static QString sha256File(const QString& path);
    static bool inspectZipSafe(const QString& zipPath, QString* errorOut = nullptr);
    static bool verifyAndStagePatch(const QString& zipPath, const QString& expectedSha256,
                                    const QString& fromVersion, const QString& toVersion,
                                    const QString& stageDir, QString* errorOut = nullptr);
    static bool applyStagedPatch(const QString& stageDir, const QString& targetDir, QString* errorOut = nullptr);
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
    QPointer<QNetworkReply> activeDownload;
    QString state = QStringLiteral("idle");
    QString note;
    QString latestVersion;
    QString latestNotes;
    QString latestUrl;
    PatchInfo activePatch;
    QString pendingStageDir;
    bool helperLaunched = false;
    double downloadRatio = 0.0;
    QString skipped;
    qint64 checkedAt = 0;

    QString settingsPath() const;
    QString installDirectory() const;
    bool canWriteInstallDir() const;
    QUrl feedUrl() const;
    void fetchUrl(const QUrl& url, bool userInitiated, bool allowFallback);
    void applyResult(const QByteArray& data, bool userInitiated, bool allowFallback);
    void recordCheckTime();
    void finishPatchDownload(const QString& zipPath);
    bool launchPendingPatchHelper();
};
