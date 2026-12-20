#include "Magic.h"
#include "MagicConfig.h"
#include "Workspace.h"
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

namespace {
using Obj=QJsonObject;
bool external(const QString& k) {return k=="gemini" || k=="antigravity" || k=="deepseek";}
bool supported(const QString& key) {return key=="claude" || key=="codex" || external(key);}
QString homeFor(QString folder) {
    return QStandardPaths::isTestModeEnabled()?folder+"/test-profile":QDir::homePath();
}
QString literal(QString str) {
    auto a=QJsonDocument(QJsonArray{str}).toJson(QJsonDocument::Compact);
    return QString::fromUtf8(a.mid(1,a.size()-2));
}
QString bridgePath() {
    return QCoreApplication::applicationDirPath()+"/ghostcut-mcp"
#ifdef Q_OS_WIN
        ".exe"
#endif
    ;
}
}

Magic::Magic(Workspace* w):QObject(w),live(w) {
    timeout.setSingleShot(true);
    connect(&timeout,&QTimer::timeout,this,[this]{fail("Draft timed out. Try a shorter request.");});
    connect(&poll,&QTimer::timeout,this,&Magic::review);
    connect(&runner,&QProcess::readyReadStandardOutput,this,&Magic::receive);
    connect(&runner,&QProcess::readyReadStandardError,this,[this]{runner.readAllStandardError();});
    connect(&runner,&QProcess::finished,this,&Magic::finished);
    connect(&runner,&QProcess::errorOccurred,this,[this](auto e){
        if (e==QProcess::FailedToStart) fail("Could not launch the local runner. Check the installation.");
    });
    connect(w,&Workspace::switching,this,&Magic::discard);
    connect(w,&Workspace::switched,this,&Magic::changed);
    connect(w,&Workspace::edited,this,[this]{
        if (draft && !valid()) fail("The project changed. Start a new draft to use the latest edit.");
        else if (phase=="done") discard();
    });
}
Magic::~Magic() {phase="destroying";stop();}

QString Magic::prefsFile() const {
    auto folder=live->agents()->folder;
    return folder.isEmpty()?QString():folder+"/preferences.ini";
}
QString Magic::lastTab() const {
    if (prefsFile().isEmpty()) return "claude";
    const auto tab=QSettings(prefsFile(),QSettings::IniFormat).value("tab").toString();
    return supported(tab)?tab:QStringLiteral("claude");
}
void Magic::setLastTab(QString value) {
    if (!supported(value) || prefsFile().isEmpty() || value==lastTab()) return;
    QSettings(prefsFile(),QSettings::IniFormat).setValue("tab",value);
    emit preferencesChanged();
}
QString Magic::path(QString client) const {
    const auto folder=live->agents()->folder;
    if (folder.isEmpty()) return {};
    auto home=homeFor(folder);
    auto roaming=QStandardPaths::isTestModeEnabled()?home+"/AppData/Roaming":QDir::fromNativeSeparators(qEnvironmentVariable("APPDATA"));
    return magic::configPath(client,home,roaming,folder);
}
QString Magic::setup(QString client,bool enable) {
    if (!supported(client)) return "Unknown client.";
    auto h=live->agents();
    if (prefsFile().isEmpty()) return "Open the primary GhostCut Dev window first.";
    QSettings prefs(prefsFile(),QSettings::IniFormat);
    if (enable) {
        bool active=h->servers.contains(client);
        if (auto error=h->enable(client);!error.isEmpty()) return error;
        auto error=magic::mergeConfig(path(client),client,h->config(client),true);
        if (!error.isEmpty()) {
            if (!active) h->disable(client);
            return error;
        }
        prefs.setValue("managed/"+client,true);
        return {};
    }
    if (client==key) discard();
    QString result;
    if (prefs.value("managed/"+client).toBool())
        result=magic::mergeConfig(path(client),client,h->config(client),false);
    if (auto error=h->disable(client);!error.isEmpty()) return error;
    prefs.remove("managed/"+client);
    return result.isEmpty()?QString():"Disconnected. Settings changed outside GhostCut. Remove the old entry manually.";
}

QString Magic::program(QString client) const {
    if (!supported(client)) return {};
    if (!prefsFile().isEmpty()) {
        auto file=QSettings(prefsFile(),QSettings::IniFormat).value("app/"+client).toString();
        if (QFileInfo(file).isAbsolute() && QFileInfo(file).isFile()) return file;
    }
    if (QStandardPaths::isTestModeEnabled()) return {};
    return external(client)?magic::desktop(client):magic::executable(client);
}
QString Magic::icon(QString client) const {
    if (QStandardPaths::isTestModeEnabled() || !supported(client)) return {};
    return magic::iconUrl(external(client)?program(client):magic::desktop(client));
}
QString Magic::showFile(QString client) {
    auto file=path(client);
    if (!QFile::exists(file)) return "Save a configuration file first.";
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(file).absolutePath()))) return file;
    return {};
}
QString Magic::chooseApp(QString client,QUrl url) {
    QFileInfo file(url.toLocalFile());
    if (!supported(client) || prefsFile().isEmpty() ||
        !file.isAbsolute() || !file.isFile() || !url.isLocalFile()) return "Choose a local application.";
#ifdef Q_OS_WIN
    auto suffix=file.suffix().toLower();
    if (suffix!="exe" && !(external(client) && suffix=="lnk")) return "Choose the installed application.";
#endif
    QSettings(prefsFile(),QSettings::IniFormat).setValue("app/"+client,file.absoluteFilePath());
    emit preferencesChanged();
    return {};
}
QString Magic::openApp(QString client,QString request) {
    if (!external(client)) return "Choose a desktop client.";
    prefilled=false;
#ifdef Q_OS_WIN
    const auto chosen=QSettings(prefsFile(),QSettings::IniFormat).value("app/"+client).toString();
    if (client=="antigravity" && !QFileInfo(chosen).isFile() && !QStandardPaths::isTestModeEnabled() &&
        QSettings("HKEY_CLASSES_ROOT\\antigravity",QSettings::NativeFormat).contains("URL Protocol")) {
        auto url=request.isEmpty()?QUrl("antigravity://open"):magic::antigravityLink(request);
        if (url.toEncoded().size()<=7900 && QDesktopServices::openUrl(url)) {
            prefilled=true;
            return {};
        }
    }
#endif
    auto app=program(client);
    if (app.isEmpty()) return "Choose the installed app or its Start menu shortcut.";
    if (!magic::launch(app)) return "Could not open the client. Check the application path.";
    if (!request.isEmpty()) QGuiApplication::clipboard()->setText(request);
    return {};
}

QVariantMap Magic::options(QString client) const {
    QStringList models{"Default"},efforts{"Default","low","medium","high","xhigh"};
    if (client=="claude") {
        models<< "claude-opus-5-5"<<"claude-sonnet-5-5"<<"claude-haiku-5-5"<<"claude-fable-5-2";
        efforts<<"max";
    } else if (client=="codex") {
        QFile file(homeFor(live->agents()->folder)+"/.codex/models_cache.json");
        if (file.open(QIODevice::ReadOnly)) {
            for (auto item:QJsonDocument::fromJson(file.read(4*1024*1024)).object()["models"].toArray()) {
                auto m=item.toObject();
                auto slug=m["slug"].toString();
                if (!slug.isEmpty() && !slug.startsWith('-') && m["visibility"]!="hide") models<<slug;
            }
        }
        if (models.size()==1) models<<"gpt-6.2-sol"<<"gpt-6.2-astra"<<"gpt-6.1-terra"<<"gpt-6-luna";
    }
    QSettings prefs(prefsFile(),QSettings::IniFormat);
    return {{"models",models},{"efforts",efforts},{"app",program(client)},{"model",prefs.value(client+"/model","Default")},
        {"effort",prefs.value(client+"/effort","Default")}};
}

QStringList Magic::history() const {
    QStringList list;
    for (auto value:live->editor()->project.root.value("project").toObject()["magicHistory"].toArray())
        list<<value.toObject()["text"].toString();
    return list;
}
void Magic::remember(QString prompt,QString client) {
    if (prompt.isEmpty()) return;
    auto& e=*live->editor();
    auto doc=e.project.root.value("project").toObject();
    QJsonArray entries{Obj{{"text",prompt},{"tab",client=="codex"?QString("chatgpt"):client},
        {"date",QDateTime::currentMSecsSinceEpoch()/1000.-978307200.}}};
    for (auto value:doc["magicHistory"].toArray())
        if (entries.size()<20 && value.toObject()["text"]!=prompt) entries.append(value);
    doc["magicHistory"]=entries;
    e.project.root["project"]=doc;
    emit e.modified();
}
QStringList Magic::mentions(QString query) const {
    auto& e=*live->editor();
    QStringList values{"playhead"};
    if (e.selected()) values<<"selected";
    if (e.rangeIn()>=0 || e.rangeOut()>=0) values<<"range";
    for (int i=0;i<e.library.size();++i) {
        const auto& a=e.library.at(i);
        if (!a.generated && !e.timeline.state().removedAssets.contains(i)) values<<a.name;
    }
    return values.filter(query,Qt::CaseInsensitive).mid(0,12);
}
QString Magic::context(QString prompt) const {
    const auto& e=*live->editor();
    QStringList lines;
    lines<<"Playhead at "+QString::number(live->agents()->playhead/e.fps(),'f',3)+" seconds.";
    if (prompt.contains("@selected")) lines<<"Use the clips with selected=true from get_project.";
    if (prompt.contains("@range")) lines<<"Use the in_out range in get_project.";
    for (const auto& a:e.library) if (!a.generated && prompt.contains("@"+a.name))
        lines<<("@"+a.name+" refers to asset "+a.metadata["id"].toString());
    return lines.join("\n");
}

bool Magic::valid() const {
    return owner && owner==live->editor() && live->agents()->revision==base && owner->library.size()==librarySize;
}
QUrl Magic::preview() const {return draft && phase=="review"?draft->editor()->preview():QUrl{};}

QString Magic::start(QString client,QString prompt,QString model,QString effort) {
    return begin(client,prompt,model,effort,false);
}
QString Magic::startConnected(QString client) {
    return begin(client,{}, {}, {},true);
}
QString Magic::begin(QString client,QString prompt,QString model,QString effort,bool connected) {
    if (phase!="idle" || runner.state()!=QProcess::NotRunning) return "Close the previous draft first.";
    auto h=live->agents();
    auto& e=*live->editor();
    const bool handoff=connected || external(client);
    if (!supported(client)) return "Unknown client.";
    if (e.restricted() || e.importing() || e.transcribing() || e.exporting() || e.analysis()["count"].toInt())
        return "Wait for an editable, idle project.";
    if (!h->servers.contains(client)) return "Connect the client first.";
    for (const auto& s:h->sessions) if (s.key==client && s.pending) return "Wait for the current client request.";
    prompt=prompt.trimmed();
    if (!connected && handoff && prompt.isEmpty()) return "Describe the edit first.";
    if (!connected && handoff) {
        int count=0;
        for (const auto& session:h->sessions) if (session.key==client && session.ready) ++count;
        if (count>1) return "Multiple sessions share this profile. Disconnect the extra sessions before starting a draft.";
    }
    if (prompt.size()>16384) return "Try a shorter request.";
    auto app=program(client);
    if (!connected && app.isEmpty() && client!="antigravity") return handoff?"Choose the installed desktop app first.":"Choose the installed command line runner first.";
    auto opt=options(client);
    if (!handoff && (!opt["models"].toStringList().contains(model) || !opt["efforts"].toStringList().contains(effort)))
        return "Select a model and effort.";
    temp=std::make_unique<QTemporaryDir>();
    if (!temp->isValid()) return "Temporary folder unavailable.";
    key=client;routed=handoff;
    owner=&e;
    const auto draftTitle=live->tabs().at(live->active()).toMap()["name"].toString();
    const QString text="Use only the "+QString(handoff?"ghostcut-dev":"ghostcut")+
        " MCP tools. Call get_project first and verify the project name "+literal(draftTitle)+
        " and magic_draft=true. Otherwise stop. Edit this draft only. Use list_media and look_at_media when needed. "
        "Keep linked audio in sync. Do not save, export, use the shell or access other files. Summarize the result.\n"+
        context(prompt)+"\n\n"+(prompt.isEmpty()?QString("Make the best cut from the available footage and music."):prompt);
    if (handoff && !connected) {
        handoffText=text+"\nWhen done call magic_draft with action review.";
        auto error=openApp(key,handoffText);
        if (!error.isEmpty()) {discard();return error;}
    }
    remember(prompt,key);
    base=h->revision;librarySize=e.library.size();
    draft=std::make_unique<Workspace>();
    auto d=draft->editor();
    for (const auto& c:e.timeline.state().clips)
        if (e.project.ids.value(c.id).isEmpty()) e.project.ids[c.id]=Project::uuid();
    d->timeline=e.timeline;d->library=e.library;d->project=e.project;
    d->resume();
    auto pipe=draft->agents();
    pipe->privateDraft=true;
    pipe->playhead=h->playhead;
    pipe->draftTitle=draftTitle;
    connect(pipe,&AgentHub::draftTool,this,[this](QString name){
        if (phase!="running" && phase!="external") return;
        message="Editing draft · "+name.replace('_',' ');
        emit changed();
    });
    problem.clear();buffer.clear();lastMessage.clear();
    timeout.start(30*60*1000);
    if (handoff) {
        pipe->reviewable=true;
        h->draftRoute=pipe;h->routedClient=key;
        connect(pipe,&AgentHub::reviewRequested,this,&Magic::finishExternal);
        message="Request copied. Paste and send it in the app. Return here to review when it finishes.";
        if (connected) message="Editing a separate draft. Review when the client finishes.";
        else if (prefilled) message="Review and send the request in Antigravity. Then return to this draft.";
        phase="external";
        emit changed();
        return {};
    }
    auto endpoint="ghostcut-dev-"+QUuid::createUuid().toString(QUuid::WithoutBraces).remove('-');
    if (auto why=pipe->listen(key,endpoint);!why.isEmpty()) {discard();return why;}
    phase="running";message="Thinking…";
    auto bridge=QDir::toNativeSeparators(bridgePath());
    QStringList args;
    if (key=="claude") {
        Obj server{{"command",bridge},{"args",QJsonArray{endpoint}}};
        Obj config{{"mcpServers",Obj{{"ghostcut",server}}}};
        args<<"-p"<<"--output-format"<<"stream-json"<<"--verbose"<<"--no-session-persistence"
            <<"--strict-mcp-config"<<"--mcp-config"<<QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Compact))
            <<"--permission-mode"<<"dontAsk"<<"--tools"<<""<<"--allowedTools"<<"mcp__ghostcut";
        if (model!="Default") args<<"--model"<<model;
        if (effort!="Default") args<<"--effort"<<effort;
    } else {
        args<<"exec"<<"--json"<<"--ephemeral"<<"--skip-git-repo-check"<<"--ignore-user-config"
            <<"-s"<<"read-only"<<"-C"<<temp->path()
            <<"-c"<<"mcp_servers.ghostcut.command="+literal(bridge)
            <<"-c"<<"mcp_servers.ghostcut.args=["+literal(endpoint)+"]"
            <<"-c"<<"mcp_servers.ghostcut.tool_timeout_sec=300"
            <<"-c"<<"approval_policy=\"never\"";
        if (model!="Default") args<<"-m"<<model;
        if (effort!="Default") args<<"-c"<<"model_reasoning_effort="+literal(effort);
        args<<"-";
    }
    QSettings prefs(prefsFile(),QSettings::IniFormat);
    prefs.setValue(key+"/model",model);prefs.setValue(key+"/effort",effort);
    runner.setWorkingDirectory(temp->path());
    runner.start(app,args);
    runner.write(text.toUtf8()+"\n");
    runner.closeWriteChannel();
    emit changed();
    return {};
}

void Magic::receive() {
    buffer+=runner.readAllStandardOutput();
    int nl;
    while ((nl=buffer.indexOf('\n'))>=0) {
        auto obj=QJsonDocument::fromJson(buffer.left(nl)).object();
        buffer.remove(0,nl+1);
        auto type=obj["type"].toString();
        if (type=="result") {
            if (obj["is_error"].toBool()) problem="Claude could not complete the edit. Check sign-in and model access.";
            else lastMessage=obj["result"].toString();
        } else if (type=="item.completed" && obj["item"].toObject()["type"]=="agent_message")
            lastMessage=obj["item"].toObject()["text"].toString();
        else if (type=="turn.failed") problem="Codex could not complete the edit. Check sign-in and model access.";
    }
    if (buffer.size()>8*1024*1024) buffer.clear();
}
void Magic::finished(int code,QProcess::ExitStatus status) {
    if (phase!="running") return;
    receive();
    if (!buffer.isEmpty()) {buffer+='\n';receive();}
    if (!problem.isEmpty()) {fail(problem);return;}
    if (code || status!=QProcess::NormalExit) {fail("The runner stopped. Check your sign-in, model and installation.");return;}
    generate();
}
void Magic::copyRequest() {
    if (!canCopyRequest() || !valid()) return;
    QGuiApplication::clipboard()->setText(handoffText);
    message="Request copied. Paste it in the client and review before sending.";
    emit changed();
}
void Magic::finishExternal() {
    if (phase!="external" || !draft) return;
    if (valid() && !draft->agents()->sealed && draft->editor()->timeline.state()==owner->timeline.state()) {
        message="No edits yet. Check the MCP connection and send the request in the client.";
        emit changed();
        return;
    }
    generate();
}
void Magic::generate() {
    if (!valid()) {fail("The original project changed.");return;}
    for (auto& s:draft->agents()->sessions) if (s.pending) {
        if (phase=="external") {message="Wait for the current tool to finish.";emit changed();return;}
        fail("The runner exited during a tool request.");return;
    }
    draft->agents()->sealed=true;
    phase="rendering";message="Preparing draft preview…";emit changed();
    poll.start(150);
}
void Magic::review() {
    if (!valid()) {fail("The original project changed.");return;}
    auto d=draft->editor();
    if (d->analysis()["count"].toInt() || d->preparing() || d->transcribing()) return;
    if (!d->analysisErrors.isEmpty() || !d->cameraFailures.isEmpty()) {fail("Draft analysis failed. Check the source media.");return;}
    auto next=d->timeline.state();
    next.selected=owner->timeline.state().selected;
    if (next==owner->timeline.state()) {
        fail(lastMessage.isEmpty()?"No timeline edits received. Check the client's MCP connection.":lastMessage.left(480));return;
    }
    if (d->duration() && d->preview().isEmpty()) {fail("Could not render the draft preview.");return;}
    timeout.stop();poll.stop();
    phase="review";
    message=QString("%1 clips · %2 s").arg(next.clips.size()).arg(d->duration()/d->fps(),0,'f',2);
    if (!lastMessage.isEmpty()) message+="\n"+lastMessage.left(280);
    emit changed();
}
void Magic::apply() {
    if (phase!="review" || !draft) return;
    if (!valid()) {fail("The project changed. Make a new draft.");return;}
    auto d=draft->editor();
    auto e=owner.data();
    auto rate=e->fps();
    if (!e->timeline.commitDraft(d->timeline)) {fail("Cannot apply this draft.");return;}
    // Preserve live save metadata. Only draft-generated object identities travel with the edit.
    e->project.ids=d->project.ids;
    e->project.marks=d->project.marks;
    e->project.originals=d->project.originals;
    for (int i=0;i<librarySize;++i) if (!d->library.at(i).words.empty()) e->library[i].words=d->library.at(i).words;
    e->library.append(d->library.mid(librarySize));
    phase="applying";
    stop();
    e->refreshRate(rate);
    emit e->assetsChanged();
    e->edit();
    base=live->agents()->revision;librarySize=e->library.size();
    phase="done";message="Applied as one edit.";emit changed();
}
void Magic::undo() {
    if (phase=="done" && valid() && owner->canUndo()) {
        phase="undoing";
        owner->action("Undo",0);
        discard();
    }
}
void Magic::stop() {
    poll.stop();timeout.stop();
    if (runner.state()!=QProcess::NotRunning) {runner.kill();runner.waitForFinished(1500);}
    if (draft && routed && phase!="destroying") {
        auto h=live->agents();
        h->draftRoute.clear();h->routedClient.clear();
        for (auto& s:h->sessions) if (s.key==key) {s.seen=-1;s.undos=s.redos=0;}
    }
    draft.reset();temp.reset();routed=false;handoffText.clear();
}
void Magic::discard() {
    phase="idle";stop();key.clear();owner.clear();message.clear();emit changed();
}
void Magic::fail(QString reason) {
    phase="error";stop();message=reason;emit changed();
}
