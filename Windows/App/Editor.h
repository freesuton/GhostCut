#pragma once
#include "Project.h"
#include "AgentMedia.h"
#include "Preview.h"
#include <QTemporaryDir>
#include <QTimer>
#include <QQueue>
#include <QVariantList>
#include <QPointer>
#include <optional>
#include "Analysis.h"

class Editor final : public QObject {
    Q_OBJECT
    Q_PROPERTY(double fps READ fps NOTIFY changed)
    Q_PROPERTY(int rangeIn READ rangeIn NOTIFY changed)
    Q_PROPERTY(int rangeOut READ rangeOut NOTIFY changed)
    Q_PROPERTY(bool settingsLocked READ settingsLocked NOTIFY changed)
    Q_PROPERTY(QVariantMap effectOptions READ effectOptions NOTIFY changed)
    Q_PROPERTY(bool copiedProperties READ copiedProperties NOTIFY changed)
    Q_PROPERTY(bool restricted READ restricted NOTIFY assetsChanged)
    Q_PROPERTY(int missing READ missing NOTIFY assetsChanged)
    Q_PROPERTY(bool indexing READ indexing NOTIFY indexingChanged)
    Q_PROPERTY(bool importing READ importing NOTIFY assetsChanged)
    Q_PROPERTY(QVariantList folders READ folders NOTIFY assetsChanged)
    Q_PROPERTY(QVariantList assets READ assets NOTIFY assetsChanged)
    Q_PROPERTY(QVariantList clips READ clips NOTIFY changed)
    Q_PROPERTY(QVariantList markers READ markers NOTIFY changed)
    Q_PROPERTY(QVariantList tracks READ tracks NOTIFY changed)
    Q_PROPERTY(bool canGroup READ canGroup NOTIFY changed)
    Q_PROPERTY(bool canAddDissolve READ canAddDissolve NOTIFY changed)
    Q_PROPERTY(int frameWidth READ frameWidth NOTIFY changed)
    Q_PROPERTY(int frameHeight READ frameHeight NOTIFY changed)
    Q_PROPERTY(int duration READ duration NOTIFY changed)
    Q_PROPERTY(int selected READ selected NOTIFY changed)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY changed)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY changed)
    Q_PROPERTY(bool preparing READ preparing NOTIFY statusChanged)
    Q_PROPERTY(bool exporting READ exporting NOTIFY statusChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QUrl preview READ preview NOTIFY previewChanged)
    Q_PROPERTY(QUrl liveSource READ liveSource NOTIFY previewChanged)
    Q_PROPERTY(QVariantMap previewInfo READ previewInfo NOTIFY statusChanged)
public:
    Editor();
    int rangeIn() const {return timeline.state().inPoint;}
    int rangeOut() const {return timeline.state().outPoint;}
    bool settingsLocked() const {return project.matchAsked || timeline.state().settingsLocked;}
    bool copiedProperties() const {return picture.has_value() || sound.has_value();}
    Q_INVOKABLE void setRate(double rate);
    Q_INVOKABLE void match(int index);
    Q_INVOKABLE void renameTrack(int lane,QString name);
    Q_INVOKABLE bool hasGap(int lane,int frame) const {return timeline.hasGap(lane,frame);}
    Q_INVOKABLE void closeGaps(int lane,int frame,bool all);
    Q_INVOKABLE int ripple(int frame,bool head);
    Q_INVOKABLE void range(int frame,bool head);
    QVariantMap effectOptions() const;
    Q_INVOKABLE void effectAction(QString group,QString action);
    Q_INVOKABLE void properties(QString mode);
    Q_INVOKABLE int duplicate();
    Q_INVOKABLE void acceptMatchPrompt() {pendingMatch=-1;emit changed();}
    Q_PROPERTY(int pendingMatch READ matchPending NOTIFY changed)
    int matchPending() const {return pendingMatch;}
    double fps() const { return timeline.state().rate; }
    bool restricted() const {return project.protectedEdit;}
    int missing() const;
    bool importing() const {return !pending.empty();}
    QVariantList folders() const;
    bool load(const QString& path,const QString& base);
    bool write(const QString& path,const QString& base);
    void suspend();
    void resume();
    bool blank() const {return library.isEmpty() && project.folders.isEmpty() && timeline.state().bins.empty() && !duration() && timeline.state().markers.empty();}
    Q_INVOKABLE void importFolder(QUrl folder);
    Q_INVOKABLE void reloadFolder(QString path);
    Q_INVOKABLE void locate(int index,QUrl url);
    Q_INVOKABLE void locateFolder(QString oldPath,QUrl url);
    Q_INVOKABLE int usage(int index,QString folder) const;
    Q_INVOKABLE void removeMedia(int index,QString folder);
    Q_INVOKABLE QString folderFor(int index) const;
    Q_INVOKABLE QString nextFolderName(QString parent={}) const;
    Q_INVOKABLE QString createFolder(QString name={},QString parent={},QVariantList assetIndices={});
    Q_INVOKABLE bool renameFolder(QString folder,QString name);
    Q_INVOKABLE bool moveMediaToFolder(int index,QString targetFolder);
    Q_INVOKABLE bool moveFolderToFolder(QString folder,QString targetFolder);
    Q_INVOKABLE QVariantList virtualFolders() const;
    Q_INVOKABLE QString folderName(QString folder) const;
    Q_INVOKABLE QString parentFolder(QString folder) const;
    Q_INVOKABLE bool folderExists(QString folder) const;
    bool indexing() const {return bool(sceneJob);}
    Q_INVOKABLE QVariantList contents(QString folder,QString query);
    ~Editor() override;
    QVariantList assets() const;
    QVariantList clips() const;
    QVariantList markers() const;
    QVariantList tracks() const;
    bool canGroup() const {return timeline.canGroup();}
    bool canAddDissolve() const;
    Q_INVOKABLE void addDissolve(int frame);
    Q_INVOKABLE void evenOutLevels();
    Q_INVOKABLE void clearMarkers();
    int frameWidth() const {return timeline.state().width;}
    int frameHeight() const {return timeline.state().height;}
    int duration() const {return timeline.duration();}
    int selected() const {return int(timeline.state().selected.size());}
    auto undoSerial() const {return timeline.commitCount();}
    bool canUndo() const {return timeline.canUndo();}
    bool canRedo() const {return timeline.canRedo();}
    bool preparing() const {return busy;}
    bool exporting() const {return exportingNow;}
    QString status() const {return message;}
    QUrl preview() const {return movie;}
    QUrl liveSource() const {return liveMovie;}
    QVariantMap previewInfo() const {return renderInfo;}
    Q_INVOKABLE void importFiles(const QList<QUrl>& urls,QString targetFolder={});
    Q_INVOKABLE bool add(int index,int frame,int lane,int snap,int gate=-1);
    Q_INVOKABLE QVariantList dropPreview(int index,int frame,int lane,int snap,int gate);
    Q_INVOKABLE void trackAction(int lane,QString name,double value=0);
    Q_INVOKABLE void clipValue(bool audio,QString name,double value);
    Q_PROPERTY(QVariantList captions READ captions NOTIFY changed)
    Q_PROPERTY(QVariantMap captionTrack READ captionTrack NOTIFY changed)
    Q_PROPERTY(bool transcribing READ transcribing NOTIFY statusChanged)
    Q_PROPERTY(bool canCaption READ canCaption NOTIFY changed)
    Q_PROPERTY(bool allCaptioned READ allCaptioned NOTIFY changed)
    QVariantList captions() const;
    QVariantMap captionTrack() const;
    bool transcribing() const {return !speechQueue.isEmpty();}
    bool canCaption() const;
    bool allCaptioned() const;
    Q_INVOKABLE void toggleCaptions();
    Q_INVOKABLE void cancelSpeech();
    Q_PROPERTY(QVariantMap analysis READ analysis NOTIFY analysisChanged)
    QVariantMap analysis() const;
    Q_INVOKABLE void separate(QString mode);
    Q_INVOKABLE void stabilize(QString action,QVariantMap options={});
    Q_INVOKABLE QVariantMap strengthKey(int id,int frame) const;
    Q_INVOKABLE void cancelAnalysis();
    Q_INVOKABLE void retryAnalysis();
    Q_INVOKABLE void removeCaptionTrack();
    Q_INVOKABLE void setCaptionStyle(QVariantMap patch);
    Q_INVOKABLE void setCaptionText(QString key,QString text);
    Q_INVOKABLE int addTitle(int frame);
    Q_INVOKABLE void setTitle(int id,QVariantMap patch);
    Q_PROPERTY(bool hdr READ hdr NOTIFY changed)
    bool hdr() const {return timeline.state().hdr;}
    Q_INVOKABLE void loadLook(QUrl url);
    Q_INVOKABLE void setHDR(bool enabled);
    bool applyTiming(double speed,bool reverse,bool sticky,const std::vector<double>& ramp);
    Q_INVOKABLE void timing(double speed,bool reverse,bool sticky,QVariantList curve);
    Q_INVOKABLE void freezeFrame(int frame);
    Q_INVOKABLE void transition(int id,bool out,QString kind,double duration);
    Q_INVOKABLE void effect(bool audio,QString group,QVariantMap patch);
    Q_INVOKABLE void addSolid(int frame);
    Q_INVOKABLE void applyTransform(QVariantMap patch);
    Q_INVOKABLE QVariantList layersAt(int frame,QVariantMap patch) const;
    Q_INVOKABLE void frameSize(int w,int h);
    Q_INVOKABLE void updateMarker(int oldFrame,int frame,QString name,int color);
    Q_INVOKABLE void cut(int id,int frame);
    Q_INVOKABLE void pickWithin(int id);
    Q_INVOKABLE void select(int id, bool toggle);
    Q_INVOKABLE void selectDirection(int frame, bool forward, int onlyLane = 0);
    Q_INVOKABLE QVariantList drag(int id, int edge, int delta, int laneDelta, int snap, bool release,int gate=-1,bool sticky=false,int playhead=-1);
    Q_INVOKABLE void action(const QString& name, int frame);
    Q_INVOKABLE void exportTo(QUrl url,bool rangeOnly=false,QVariantMap options={});
    Q_INVOKABLE void cancelExport();
signals:
    void rateChanged(double before,double after);
    void matchOffered();
    void modified();
    void analysisChanged();
    void agentAnalysisFinished(QString name,QString tool,QString state);
    void rangeChangedForStabilization(int count,bool outside);
    void problem(QString reason);
    void changed();
    void indexingChanged();
    void assetsChanged();
    void statusChanged();
    void previewChanged();
    void imported(int index);
private:
    friend class Workspace;
    QString documentId,agentInitiator;
    qint64 documentRevision=0;
    int frameReaders=0;
    friend class AgentHub;
    friend class Magic;
    friend class AgentTask;
    agentmedia::Cancel sceneJob;
    void indexScene(int index);
    QSet<QString> agentImports;
    quint64 exportSerial=0;
    QJsonObject exportInfo;
    QJsonArray exportHistory;
    int exportFrames=0;
    struct Batch {
        gc::State source;
        QList<Asset> assets;
        QList<preview::Part> parts;
        QStringList files;
        QVariantMap options;
        bool range=false;
        int index=0;
        QString directory;
    };
    std::optional<Batch> batch;
    void renderBatchPart();
    void encodeExport(const gc::State& source,const QList<Asset>& assets,bool range,QVariantMap options,const QString& manifest={});
    void recordExport(QString file,QString status);
    struct Clipboard {
        QPointer<Editor> source;
        double rate=30;
        std::vector<gc::Clip> clips;
        QMap<int,Asset> assets;
        QMap<int,QJsonObject> metadata;
        QMap<int,int> trackIds;
        std::string captionTrack;
        std::map<int,std::string> captionFixes;
    };
    Clipboard copy();
    int paste(const Clipboard& board,int at);
    std::optional<gc::Clip> picture,sound;
    std::optional<QJsonObject> copiedGrade;
    QJsonObject sectionCopies;
    double propsRate=30;
    int pendingMatch=-1;
    void changeSequence(int w,int h,double rate,std::optional<bool> hdr=std::nullopt);
    bool loadTranscript(int asset);
    void refreshRate(double before);
    std::set<int> speechTargets() const;
    QQueue<int> speechQueue;
    std::set<int> pendingCaptions;
    QProcess* speechJob=nullptr;
    void nextSpeech();
    void syncAnalysis();
    void checkStabilizedRanges(bool prompt);
    std::map<int,double> stabilizedLengths;
    std::set<int> pendingRanges;
    void runAnalysis();
    void completeAnalysis();
    QTimer analysisTimer;
    QQueue<analysis::Request> analysisQueue;
    analysis::Job* activeJob=nullptr;
    QMap<QString,QString> analysisErrors;
    int cameraTotal=0,cameraProcessed=0,cameraApplied=0,cameraHits=0;
    QMap<int,QString> cameraFailures;
    QString cameraError;
    int progress=0;
    void restoreSpeech();
    void speechFailed(QString reason);
    Project project;
    bool suspended=false,initialSync=false;
    QQueue<int> graphics;
    int drawing=0;
    void thumbnail(int index);
    void drawNext();
    void moved(int index,QString path);
    void rebuild();
    gc::Timeline timeline;
    QList<Asset> library;
    QTemporaryDir cache;
    QQueue<QString> pending;
    QMap<QString,QString> importBins;
    QList<QStringList> encoderFallback;
    QProcess probeJob, exportJob;
    QTimer debounce;
    QString message, exportPath, stagePath, proxyPath;
    QUrl movie,liveMovie;
    QVariantMap renderInfo;
    int generation=0,cacheHits=0,nextPart=0,completedParts=0,maxParallelWorkers=1;
    QList<preview::Part> parts;
    QStringList rendered;
    QStringList previewEncoders;
    struct ProxyWorker {
        QProcess* process=nullptr;
        int index=-1;
        int generation=0;
        bool joining=false;
        QString pendingFile;
        QString finishedFile;
    };
    QList<ProxyWorker> proxyWorkers;
    bool joining=false,wholePreview=false,sdrPreviewFallback=false;
    void stopProxyWorkers();
    void dispatchParts();
    void startJoin();
    void finishWorker(QProcess* process,bool ok);
    void previewFailed(QString reason);
    void publishPreview(QString file);
    bool busy = false, exportingNow = false;
    gc::State placement(int index,int frame,int lane,int snap,int gate) const;
    void nextImport();
    void edit(bool pixels=true);
    void prepare();
    struct PendingExport {QUrl url;bool rangeOnly;QVariantMap options;};
    std::optional<PendingExport> waitingExport;
    void finishExport(bool ok);
    void notify(QString text);
};
