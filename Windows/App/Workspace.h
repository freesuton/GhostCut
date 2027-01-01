#pragma once
#include "Editor.h"
#include "WindowLayout.h"
#include "AgentHub.h"
#include "Magic.h"
#include "Updates.h"
#include <QLockFile>
#include <memory>

class Workspace final : public QObject {
    Q_OBJECT
    Q_PROPERTY(WindowLayout* windowLayout MEMBER layout CONSTANT)
    Q_PROPERTY(Magic* magic READ magic CONSTANT)
    Q_PROPERTY(AgentHub* agents READ agents CONSTANT)
    Q_PROPERTY(Updates* updates READ updates CONSTANT)
    Q_PROPERTY(Editor* editor READ editor NOTIFY switched)
    Q_PROPERTY(int active READ active NOTIFY tabsChanged)
    Q_PROPERTY(QVariantList tabs READ tabs NOTIFY tabsChanged)
    Q_PROPERTY(QStringList recent READ recent NOTIFY tabsChanged)
    Q_PROPERTY(QVariantMap shortcuts READ shortcuts NOTIFY preferencesChanged)
    Q_PROPERTY(bool playFromSkimmer READ playFromSkimmer WRITE setPlayFromSkimmer NOTIFY preferencesChanged)
    Q_PROPERTY(QString settingsPage READ settingsPage WRITE setSettingsPage NOTIFY preferencesChanged)
    Q_PROPERTY(bool fcpxmlEnabled READ fcpxmlEnabled WRITE setFcpxmlEnabled NOTIFY preferencesChanged)
    Q_PROPERTY(bool autosave READ autosave WRITE setAutosave NOTIFY preferencesChanged)
    Q_PROPERTY(QString theme READ theme WRITE setTheme NOTIFY preferencesChanged)
    Q_PROPERTY(bool listView READ listView WRITE setListView NOTIFY preferencesChanged)
    Q_PROPERTY(bool simpleTime READ simpleTime WRITE setSimpleTime NOTIFY preferencesChanged)
    Q_PROPERTY(bool autoCheckUpdates READ autoCheckUpdates WRITE setAutoCheckUpdates NOTIFY preferencesChanged)
public:
    explicit Workspace(QString directory={});
    Magic* magic();
    AgentHub* agents() const {return hub;}
    Updates* updates() const {return updater;}
    Editor* editor() const {return current;}
    int active() const;
    QVariantList tabs() const;
    QStringList recent() const {return recents;}
    bool fcpxmlEnabled() const {return xmlExport;}
    void setFcpxmlEnabled(bool v) {xmlExport=v;settingsChanged();}
    bool autosave() const {return automatic;}
    QString theme() const {return appearance;}
    bool listView() const {return list;}
    bool simpleTime() const {return simple;}
    bool autoCheckUpdates() const {return autoUpdates;}
    QVariantMap shortcuts() const {return overrides;}
    bool playFromSkimmer() const {return fromSkimmer;}
    QString settingsPage() const {return page;}
    void setSettingsPage(QString v) {page=v;settingsChanged();}
    void setPlayFromSkimmer(bool v) {fromSkimmer=v;settingsChanged();}
    Q_INVOKABLE QString combination(int key,int modifiers) const;
    Q_INVOKABLE void bind(QString action,QString combo);
    void setAutosave(bool value);
    void setTheme(QString value);
    void setListView(bool value);
    void setSimpleTime(bool value);
    void setAutoCheckUpdates(bool value);
    Q_INVOKABLE void copyClips(bool cut);
    Q_INVOKABLE int pasteClips(int frame);
    Q_INVOKABLE void newTab();
    Q_INVOKABLE void select(int index);
    Q_INVOKABLE bool open(QUrl url);
    Q_INVOKABLE void openRecent(int index);
    Q_INVOKABLE void clearRecent();
    Q_INVOKABLE void handle(const QList<QUrl>& urls,QString targetFolder={});
    Editor* openBackground(QString path);
    Editor* document(const QString& id) const;
    int indexOf(Editor* model) const;
    bool saveDocument(Editor* model);
    Q_INVOKABLE void answerAgentClose(bool allow);
    bool saveExisting() {
        return closing.isEmpty() && !quitting && !pages.at(active()).path.isEmpty() && save();
    }
    Q_INVOKABLE bool save(QUrl url={});
    Q_INVOKABLE void closeTab(int index,bool others=false);
    Q_INVOKABLE void quit();
    Q_INVOKABLE void answer(QString choice);
    Q_INVOKABLE QVariantMap view() const;
    Q_INVOKABLE void rememberView(QVariantMap values);
    Q_INVOKABLE void restore();
signals:
    void edited();
    void switching();
    void switched();
    void tabsChanged();
    void preferencesChanged();
    void problem(QString reason);
    void askSave();
    void askAgentClose(QString title);
    void missingMedia();
    void needPath();
    void readyToQuit();
private:
    friend class AgentHub;
    struct Tab {
        Editor* model;
        QString id, path;
        bool dirty=false;
        QVariantMap view;
        QByteArray fingerprint;
        QTimer* delay;
    };
    Editor::Clipboard clipboard;
    QList<Tab> pages;
    Magic* controller=nullptr;
    WindowLayout* layout=nullptr;
    AgentHub* hub=nullptr;
    Updates* updater=nullptr;
    Editor* current=nullptr;
    QString home,appearance="dark";
    bool xmlExport=false,automatic=true,list=false,simple=false,autoUpdates=true,quitting=false;
    QStringList recents;
    QString page;
    bool fromSkimmer=true;
    QVariantMap overrides;
    QList<Editor*> closing,discardOnQuit;
    QPointer<Editor> awaitingAgentClose,confirmedAgentClose;
    std::unique_ptr<QLockFile> lock;
    Tab makeTab(QString id={});
    QString recovery(const Tab& t) const;
    bool flush(Tab& t);
    bool saveTo(Tab& t,const QString& path);
    void proceed();
    void drop(Editor* model);
    void note(QString path);
    bool remember();
    void settingsChanged();
};
