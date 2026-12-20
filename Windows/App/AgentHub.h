#pragma once
#include <QLocalServer>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>
#include <set>
#include <QVariantList>

class AgentTask;
class Workspace;
class Editor;

class AgentHub final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList cursors READ cursors NOTIFY changed)
    Q_PROPERTY(QVariantList clients READ clients NOTIFY changed)
public:
    AgentHub(Workspace* workspace,QString directory);
    QVariantList clients() const;
    QVariantList cursors() const;
    Q_INVOKABLE QString enable(QString key);
    Q_INVOKABLE QString disable(QString key);
    Q_INVOKABLE QString config(QString key) const;
    Q_INVOKABLE QString saveConfig(QString key,QUrl file) const;
    Q_INVOKABLE void attachView(QObject* window) {viewWindow=window;}
    Q_INVOKABLE void answerDownload(bool allow);
    Q_INVOKABLE void setFrame(int value) {playhead=value;}
signals:
    void downloadRequested(QString client,QString url,QString source,QString licence);
    void downloadClosed();
    void changed();
    void draftTool(QString tool);
    void reviewRequested();
    void playback(QString action,int frame);
private:
    friend class AgentTask;
    friend class Magic;
    QPointer<AgentHub> draftRoute;
    QString routedClient;
    bool sealed=false,reviewable=false;
    bool privateDraft=false;
    QString draftTitle;
    struct Session {
        QLocalSocket* socket=nullptr;
        QString key,name;
        int number=0;
        bool ready=false,pending=false;
        qint64 seen=-1;
        int undos=0,redos=0;
        std::set<int> selection;
        QVariantMap cursor;
    };
    QPointer<AgentTask> approval;
    Workspace* workspace;
    QString folder;
    QMap<QString,QLocalServer*> servers;
    QMap<QLocalSocket*,Session> sessions;
    qint64 revision=0,tabEpoch=0;
    int playhead=0;
    void invalidate();
    void accept(QString key);
    void read(QLocalSocket* socket);
    QJsonObject request(Session& session,QByteArray data);
    QPointer<QObject> viewWindow;
    static QJsonArray definitions();
    static QJsonArray controlDefinitions();
    QJsonValue control(Session&,QString,const QJsonObject&);
    static QVariantMap textPatch(const QJsonObject& args,bool caption);
    QJsonValue execute(Session& session,QString name,const QJsonObject& args);
    void point(Session& session,int frame,int track);
    QString listen(QString key,QString endpoint);
};
