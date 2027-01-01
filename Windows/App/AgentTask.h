#pragma once
#include "AgentMedia.h"
#include "LocalRecipe.h"
#include <QElapsedTimer>
#include <QFuture>
#include <QPointer>
#include <QTimer>
#include <set>

class AgentHub;
class Editor;
class QLocalSocket;
class QNetworkReply;
class QTemporaryFile;

// One outstanding call per stdio bridge. GUI edits happen only in tick().
class AgentTask final : public QObject {
public:
    AgentTask(AgentHub*,QLocalSocket*,QJsonValue,QString,QJsonObject);
    ~AgentTask() override;
    static bool handles(QString name);
    static QJsonValue captions(Editor&);
    void start();
    void cancel();
    void approve(bool allowed);
private:
    AgentHub* hub;
    QLocalSocket* socket;
    QPointer<Editor> editor;
    QJsonValue id;
    QString name;
    QJsonObject args;
    qint64 revision;
    bool readingFrame=false;
    void releaseFrame();
    QElapsedTimer elapsed;
    QTimer timer;
    enum Step { Begin, Preview, Worker, Import, Speech, Export, Approval, Download } step=Begin;
    agentmedia::Cancel stop=std::make_shared<std::atomic_bool>(false);
    QFuture<agentmedia::Result> future;
    QStringList files,folders;
    std::set<int> targets;
    QJsonObject output;
    QProcess* probe=nullptr;
    QNetworkReply* reply=nullptr;
    QTemporaryFile* temp=nullptr;
    bool approved=false,declined=false;
    void tick();
    void run();
    void finish(QJsonValue value={},QString error={},QJsonArray content={});
    void launch(QMap<int,Asset> assets);
    void commit(gc::State state,int frame,int track);
    void importFiles();
    void importResult();
    void beginExport();
    void beginSpeech();
    void applyCaptions();
    LocalRecipe recipe;
    void assemble(const QMap<int,QJsonObject>&);
    void download();
    void receive();
};
