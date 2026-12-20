#pragma once
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QPointer>
#include <QTemporaryDir>
#include <QVariant>
#include <QUrl>
#include <memory>

class Workspace;
class Editor;
class Magic final:public QObject {
    Q_OBJECT
    Q_PROPERTY(bool canCopyRequest READ canCopyRequest NOTIFY changed)
    Q_PROPERTY(QString stage READ stage NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString provider READ provider NOTIFY changed)
    Q_PROPERTY(QUrl preview READ preview NOTIFY changed)
    Q_PROPERTY(QStringList history READ history NOTIFY changed)
    Q_PROPERTY(QString lastTab READ lastTab WRITE setLastTab NOTIFY preferencesChanged)
public:
    explicit Magic(Workspace* parent);
    ~Magic() override;
    QString stage() const {return phase;}
    QString status() const {return message;}
    QString provider() const {return key;}
    QUrl preview() const;
    QStringList history() const;
    QString lastTab() const;
    void setLastTab(QString value);
    Q_INVOKABLE QString setup(QString client,bool enable);
    Q_INVOKABLE QString path(QString client) const;
    Q_INVOKABLE QString icon(QString client) const;
    Q_INVOKABLE QStringList mentions(QString query) const;
    Q_INVOKABLE QVariantMap options(QString client) const;
    Q_INVOKABLE QString showFile(QString client);
    Q_INVOKABLE QString chooseApp(QString client,QUrl file);
    Q_INVOKABLE QString openApp(QString client,QString request={});
    bool canCopyRequest() const {return phase=="external" && !handoffText.isEmpty();}
    Q_INVOKABLE void copyRequest();
    Q_INVOKABLE void finishExternal();
    QString startConnected(QString client);
    Q_INVOKABLE QString start(QString client,QString prompt,QString model,QString effort);
    Q_INVOKABLE void discard();
    Q_INVOKABLE void apply();
    Q_INVOKABLE void undo();
signals:
    void changed();
    void preferencesChanged();
private:
    Workspace* live;
    std::unique_ptr<Workspace> draft;
    std::unique_ptr<QTemporaryDir> temp;
    QPointer<Editor> owner;
    QProcess runner;
    QTimer timeout,poll;
    qint64 base=0;
    int librarySize=0;
    bool routed=false,prefilled=false;
    QString begin(QString client,QString prompt,QString model,QString effort,bool connected);
    QString phase="idle",message,key,lastMessage,problem,handoffText;
    QByteArray buffer;
    void remember(QString prompt,QString client);
    QString context(QString prompt) const;
    void receive();
    void generate();
    void finished(int code,QProcess::ExitStatus status);
    void review();
    void fail(QString reason);
    void stop();
    bool valid() const;
    QString program(QString client) const;
    QString prefsFile() const;
};
