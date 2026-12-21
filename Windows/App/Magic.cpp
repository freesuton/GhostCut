#include "Magic.h"
#include "MagicConfig.h"
#include "Analysis.h"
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
QString clientLabel(const QString& k) {
    if (k=="claude") return "Claude";
    if (k=="codex") return "ChatGPT";
    if (k=="antigravity") return "Antigravity";
    if (k=="gemini") return "Gemini";
    if (k=="deepseek") return "DeepSeek";
    return {};
}
QString tierLabel(int pct) {
    if (pct==108) return QStringLiteral("Light");
    if (pct==128) return QStringLiteral("Strong");
    return QStringLiteral("Balanced");
}
QList<double> sampleTimes(double lo,double hi,int count=6) {
    hi=std::max(lo,hi);
    const double dur=hi-lo;
    if (dur<=0.08 || count<=1) return {std::round((lo+hi)*50.0)/100.0};
    QList<double> out;
    for (int i=0;i<count;++i) {
        double f=(i+0.5)/double(count);
        out<<std::round((lo+dur*f)*100.0)/100.0;
    }
    return out;
}
QString profileLine(const Obj& p) {
    return QString("duration=%1s, frames=%2, segments=%3, aspect=%4, net_pan=(%5, %6) frame-heights, excursion=(%7, %8), jitter_rms=%9, sway_rms=%10, roll_peak=%11 deg, roll_jitter=%12 deg, scale_net=%13%, scale_jitter=%14, perspective_coverage=%15%")
        .arg(p["duration"].toDouble(),0,'f',2)
        .arg(p["frames"].toInt())
        .arg(p["segments"].toInt())
        .arg(p["aspect"].toDouble(),0,'f',3)
        .arg(p["pan_x"].toDouble(),0,'f',3)
        .arg(p["pan_y"].toDouble(),0,'f',3)
        .arg(p["excursion_x"].toDouble(),0,'f',3)
        .arg(p["excursion_y"].toDouble(),0,'f',3)
        .arg(p["jitter_rms"].toDouble(),0,'f',4)
        .arg(p["sway_rms"].toDouble(),0,'f',4)
        .arg(p["roll_peak_deg"].toDouble(),0,'f',2)
        .arg(p["roll_jitter_deg"].toDouble(),0,'f',3)
        .arg(p["scale_net"].toDouble()*100.0,0,'f',1)
        .arg(p["scale_jitter"].toDouble(),0,'f',4)
        .arg(p["perspective_coverage"].toDouble()*100.0,0,'f',0);
}
Obj extractJsonObject(const QString& raw) {
    const auto trimmed=raw.trimmed().toUtf8();
    if (auto doc=QJsonDocument::fromJson(trimmed);doc.isObject()) return doc.object();
    for (int start=0;start<trimmed.size();++start) {
        if (trimmed[start]!='{') continue;
        int depth=0;
        bool inStr=false,esc=false;
        for (int j=start;j<trimmed.size();++j) {
            char c=trimmed[j];
            if (inStr) {
                if (esc) esc=false;
                else if (c=='\\') esc=true;
                else if (c=='"') inStr=false;
            } else {
                if (c=='"') inStr=true;
                else if (c=='{') ++depth;
                else if (c=='}') {
                    if (--depth==0) {
                        auto doc=QJsonDocument::fromJson(trimmed.mid(start,j-start+1));
                        if (doc.isObject()) {
                            auto o=doc.object();
                            if (o.contains("clips") || o.contains("mode") || o.contains("cropping_ratio")) return o;
                        }
                        break;
                    }
                }
            }
        }
    }
    return {};
}
QString smartRules(int tierPct) {
    const double tierZoom=tierPct/100.0;
    const double maxCrop=1.0-1.0/tierZoom;
    const double cropPct=maxCrop*100.0;
    const double exCap=(tierZoom-1.0)*0.85;
    return QString(
        "Target Unified Zoom Tier: %1% (fixed constant zoom = %2x, maximum crop ceiling = %3%, cropping_ratio = %4).\n"
        "All selected clips will be locked to this exact %1% Zoom so cuts connect seamlessly without zoom jumps.\n"
        "Choose optimal stabilization parameters within this %1% Zoom ceiling:\n"
        "- mode: \"Translation\" (X/Y shift only; minimal distortion when roll_peak < 0.25 deg and no 3D tilt), "
        "\"Similarity\" (default; X/Y + roll + scale, safest for handheld shots, pans, telephoto, talking heads, or burned-in captions/watermarks), "
        "or \"Perspective\" (8-DOF 3D warp; use only when perspective_coverage >= 75% and wide-angle 3D walking/parallax clearly benefits).\n"
        "- camera_lock: true ONLY when the visual frames show an intended static tripod shot AND excursion_x < %5 AND excursion_y < %5 AND scale_net < 6% AND subjects/text have safe margin inside the %3% crop. Otherwise false.\n"
        "- zoom: true (always true).\n"
        "- optimize_path: true for smooth L1 camera velocity (set false only when camera_lock is true).\n"
        "- cropping_ratio: %4 (fixed to match the %1% unified Zoom tier).\n"
        "- smooth (0.0 to 1.0): temporal smoothing strength for the ADMM L1 corridor solver (0.35-0.55 for light micro-shake or snappy handheld feel; 0.60-0.80 for standard handheld/walking/panning; 0.80-0.95 for heavy shake or slow cinematic/aerial glide to extract maximum smoothness inside the %1% corridor).\n"
        "- strength (0.0 to 1.0): overall stabilization blend (0.85-1.00 normally; 0.55-0.82 if tight edge framing or heavy shake exceeds the %1% budget).\n"
        "- keyframes: [] when shake and framing are uniform; OR 2-4 {\"time\": <source_seconds_within_range>, \"value\": <0..1>} points sorted by time to adapt stabilization strength across different phases of the shot while keeping the unified %1% Zoom.")
        .arg(tierPct)
        .arg(tierZoom,0,'f',2)
        .arg(cropPct,0,'f',1)
        .arg(maxCrop,0,'f',4)
        .arg(exCap,0,'f',3);
}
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
    smartTimeout.setSingleShot(true);
    connect(&smartTimeout,&QTimer::timeout,this,[this]{failSmart("AI stabilization timed out. Try again.");});
    connect(&smartRunner,&QProcess::readyReadStandardOutput,this,&Magic::receiveSmart);
    connect(&smartRunner,&QProcess::readyReadStandardError,this,[this]{smartRunner.readAllStandardError();});
    connect(&smartRunner,&QProcess::finished,this,&Magic::finishSmart);
    connect(&smartRunner,&QProcess::errorOccurred,this,[this](auto e){
        if (e==QProcess::FailedToStart) failSmart("Could not launch the local AI runner. Check the installation.");
    });
    connect(w,&Workspace::switching,this,[this]{discard();cancelSmartStabilize();});
    connect(w,&Workspace::switched,this,[this]{emit changed();emit smartChanged();});
    connect(w,&Workspace::edited,this,[this]{
        if (draft && !valid()) fail("The project changed. Start a new draft to use the latest edit.");
        else if (phase=="done") discard();
    });
}
Magic::~Magic() {phase="destroying";stop();stopSmart();}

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
        emit preferencesChanged();
        return {};
    }
    if (client==key) discard();
    if (client==smartClient && smartActive) cancelSmartStabilize();
    QString result;
    if (prefs.value("managed/"+client).toBool())
        result=magic::mergeConfig(path(client),client,h->config(client),false);
    if (auto error=h->disable(client);!error.isEmpty()) return error;
    prefs.remove("managed/"+client);
    emit preferencesChanged();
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

QString Magic::connectedClient() const {
    auto h=live->agents();
    const auto tab=lastTab();
    if (h->servers.contains(tab) && (external(tab) || !program(tab).isEmpty())) return tab;
    for (const QString& k:{QStringLiteral("claude"),QStringLiteral("codex")})
        if (h->servers.contains(k) && !program(k).isEmpty()) return k;
    for (const QString& k:{QStringLiteral("antigravity"),QStringLiteral("gemini"),QStringLiteral("deepseek")})
        if (h->servers.contains(k)) return k;
    if (h->servers.contains(tab)) return tab;
    for (const QString& k:{QStringLiteral("claude"),QStringLiteral("codex")})
        if (h->servers.contains(k)) return k;
    return {};
}
QString Magic::connectedClientName() const {
    return clientLabel(connectedClient());
}
int Magic::smartZoomTier() const {
    if (prefsFile().isEmpty()) return 116;
    const int v=QSettings(prefsFile(),QSettings::IniFormat).value("smartZoomTier",116).toInt();
    if (v==105 || v==108) return 108;
    if (v==120 || v==128) return 128;
    return 116;
}
void Magic::setSmartZoomTier(int value) {
    if (value!=108 && value!=116 && value!=128) return;
    if (prefsFile().isEmpty() || value==smartZoomTier()) return;
    QSettings(prefsFile(),QSettings::IniFormat).setValue("smartZoomTier",value);
    emit preferencesChanged();
}

void Magic::stopSmart() {
    smartTimeout.stop();
    if (smartTrackConn) {disconnect(smartTrackConn);smartTrackConn={};}
    if (smartPhase=="tracking" && smartOwner && smartOwner->analysis()["kind"]=="video")
        smartOwner->cancelAnalysis();
    if (smartRunner.state()!=QProcess::NotRunning) {smartRunner.kill();smartRunner.waitForFinished(1500);}
    smartDraft.reset();
    smartTemp.reset();
    smartTargets.clear();
    smartActive=false;
    smartPhase.clear();
    smartText.clear();
    smartBuffer.clear();
    smartLastMsg.clear();
    smartRunnerErr.clear();
}
void Magic::cancelSmartStabilize() {
    if (!smartActive && smartReason.isEmpty() && smartProblem.isEmpty()) return;
    stopSmart();
    emit smartChanged();
}
void Magic::failSmart(QString reason) {
    stopSmart();
    smartProblem=reason;
    emit smartChanged();
}

QString Magic::smartStabilize() {
    if (smartActive || phase!="idle" || runner.state()!=QProcess::NotRunning)
        return "Wait for the current AI task to finish.";
    const auto client=connectedClient();
    if (client.isEmpty()) return "unconnected";
    auto& e=*live->editor();
    if (e.restricted() || e.importing() || e.transcribing() || e.exporting() || e.analysis()["count"].toInt())
        return "Wait for an editable, idle project.";
    if (!external(client) && program(client).isEmpty()) {
        smartProblem="Choose the installed command line runner in Magic settings first.";
        emit smartChanged();
        return smartProblem;
    }
    const auto& state=e.timeline.state();
    QList<int> targets;
    bool needsTracking=false;
    for (const auto& c:state.clips) {
        if (!state.selected.contains(c.id) || c.track<=0 || c.fixed() || state.locked(c.track)) continue;
        if (c.asset<0 || c.asset>=e.library.size()) continue;
        const auto& a=e.library.at(c.asset);
        if (a.still || a.missing || !a.video) continue;
        if (e.project.ids.value(c.id).isEmpty()) e.project.ids[c.id]=Project::uuid();
        targets<<c.id;
        const bool hasMotion=c.stabilization &&
            !c.stabilization->data["motion"].toObject()["steps"].toArray().isEmpty() &&
            analysis::summary(c,state.rate)["covers"].toBool();
        if (!hasMotion) needsTracking=true;
    }
    if (targets.isEmpty()) return "Select an unlocked video clip first.";

    smartOwner=&e;
    smartClient=client;
    smartTargets=targets;
    smartRunTier=smartZoomTier();
    smartReason.clear();
    smartProblem.clear();
    smartActive=true;

    if (needsTracking) {
        smartPhase="tracking";
        smartText="Tracking motion · 0%";
        smartTrackConn=connect(&e,&Editor::analysisChanged,this,&Magic::checkSmartTracking);
        emit smartChanged();
        e.stabilize("start",{});
        return {};
    }
    launchSmartAI();
    return {};
}

void Magic::checkSmartTracking() {
    if (!smartActive || smartPhase!="tracking" || !smartOwner) return;
    const auto info=smartOwner->analysis();
    if (info["count"].toInt()>0) {
        smartText=QString("Tracking motion · %1%").arg(info["progress"].toInt());
        emit smartChanged();
        return;
    }
    if (smartTrackConn) {disconnect(smartTrackConn);smartTrackConn={};}
    const auto camErr=info["cameraError"].toString();
    const auto& state=smartOwner->timeline.state();
    bool anyReady=false;
    for (const auto& c:state.clips) {
        if (!smartTargets.contains(c.id) || !c.stabilization) continue;
        if (!c.stabilization->data["motion"].toObject()["steps"].toArray().isEmpty() &&
            analysis::summary(c,state.rate)["covers"].toBool()) {
            anyReady=true;
            break;
        }
    }
    if (!anyReady) {
        failSmart(camErr.isEmpty()?"Motion tracking failed for this clip.":camErr);
        return;
    }
    launchSmartAI();
}

void Magic::launchSmartAI() {
    if (!smartOwner || smartOwner!=live->editor()) {failSmart("The project closed.");return;}
    auto& e=*smartOwner;
    const auto& state=e.timeline.state();
    QStringList clipLines;
    QList<int> readyIDs;
    for (const auto& c:state.clips) {
        if (!smartTargets.contains(c.id) || !c.stabilization) continue;
        const auto motion=c.stabilization->data["motion"].toObject();
        if (motion["steps"].toArray().isEmpty() || !analysis::summary(c,state.rate)["covers"].toBool()) continue;
        const auto& a=e.library.at(c.asset);
        const auto clipUUID=e.project.ids.value(c.id);
        const auto assetUUID=a.metadata["id"].toString();
        const double s0=c.stabilization->data["start"].toDouble();
        const double s1=c.stabilization->data["end"].toDouble();
        QStringList tList;
        for (double t:sampleTimes(s0,s1)) tList<<QString::number(t,'f',2);
        const auto prof=analysis::motionProfile(motion);
        clipLines<<QString("- clip_id: \"%1\", name: \"%2\", asset_id: \"%3\", source_range: [%4, %5], sample_times: [%6]\n  motion_profile: %7")
            .arg(clipUUID,a.name,assetUUID)
            .arg(s0,0,'f',3).arg(s1,0,'f',3)
            .arg(tList.join(", "),profileLine(prof));
        readyIDs<<c.id;
    }
    if (readyIDs.isEmpty()) {failSmart("No tracked motion data available.");return;}
    smartTargets=readyIDs;
    const auto projectTitle=live->tabs().at(live->active()).toMap()["name"].toString();

    if (external(smartClient)) {
        const double maxCrop=1.0-100.0/double(smartRunTier);
        const QString request="Use only the ghostcut-dev MCP tools. Call get_project first and verify the project name "+
            literal(projectTitle)+". Otherwise stop.\n\n"
            "Smart-stabilize the following timeline video clip(s) at the unified "+QString::number(smartRunTier)+"% Zoom tier by combining visual frame inspection with optical-flow motion telemetry:\n"+
            clipLines.join("\n")+"\n\n"
            "Steps:\n"
            "1. Call look_at_media for each clip's asset_id with times set to sample_times.\n"
            "2. Choose optimal parameters using these rules:\n"+smartRules(smartRunTier)+"\n"
            "3. Call set_stabilization for each clip with cropping_ratio set to "+QString::number(maxCrop,'f',4)+" and your chosen parameters, and briefly explain your choices.";
        auto err=openApp(smartClient,request);
        stopSmart();
        if (!err.isEmpty()) smartProblem=err;
        else smartReason=prefilled
            ?QString("Sent to %1 (%2) — review and send there to apply AI parameters.").arg(clientLabel(smartClient),tierLabel(smartRunTier))
            :QString("Copied request for %1 (%2) — paste and send there to apply AI parameters.").arg(clientLabel(smartClient),tierLabel(smartRunTier));
        emit smartChanged();
        return;
    }

    auto app=program(smartClient);
    if (app.isEmpty()) {failSmart("Choose the installed command line runner first.");return;}
    smartTemp=std::make_unique<QTemporaryDir>();
    if (!smartTemp->isValid()) {failSmart("Temporary folder unavailable.");return;}
    smartDraft=std::make_unique<Workspace>();
    auto d=smartDraft->editor();
    d->timeline=e.timeline;d->library=e.library;d->project=e.project;
    auto pipe=smartDraft->agents();
    pipe->privateDraft=true;
    pipe->playhead=live->agents()->playhead;
    pipe->draftTitle=projectTitle;
    connect(pipe,&AgentHub::draftTool,this,[this](QString name){
        if (!smartActive || smartPhase!="ai") return;
        if (name=="look_at_media" || name=="get_frame") {
            smartText=clientLabel(smartClient)+" is watching frames…";
            emit smartChanged();
        }
    });
    auto endpoint="ghostcut-dev-"+QUuid::createUuid().toString(QUuid::WithoutBraces).remove('-');
    if (auto why=pipe->listen(smartClient,endpoint);!why.isEmpty()) {failSmart(why);return;}

    smartPhase="ai";
    smartText=QString("%1 is inspecting frames (%2)…").arg(clientLabel(smartClient),tierLabel(smartRunTier));
    smartBuffer.clear();smartLastMsg.clear();smartRunnerErr.clear();
    smartTimeout.start(4*60*1000);

    const double maxCrop=1.0-100.0/double(smartRunTier);
    const QString prompt=
        "You are GhostCut's Smart Stabilization cinematographer (smart_stabilize=true).\n"
        "Inspect the video frames for each clip below by calling look_at_media with its asset_id and times = sample_times.\n"
        "Evaluate both the visual composition (subject type, proximity of faces/heads/subtitles/UI to frame borders, intentional camera movement vs unwanted shake) and the quantitative motion_profile.\n\n"
        "Clips to analyze:\n"+clipLines.join("\n")+"\n\n"+smartRules(smartRunTier)+"\n\n"
        "Do not ask questions and do not modify the project. After calling look_at_media, output ONLY raw valid JSON (no markdown fences, no extra prose) in this exact format:\n"
        "{\"clips\":[{\"clip_id\":\"<UUID>\",\"mode\":\"Similarity\",\"camera_lock\":false,\"zoom\":true,\"optimize_path\":true,\"cropping_ratio\":"+
        QString::number(maxCrop,'f',4)+",\"smooth\":0.48,\"strength\":0.95,\"keyframes\":[],\"reason\":\"One concise sentence explaining what you saw in the frames and how you tuned parameters for "+
        QString::number(smartRunTier)+"% Zoom.\"}]}";

    auto opt=options(smartClient);
    auto chosenModel=opt["models"].toStringList().contains(opt["model"].toString())?opt["model"].toString():QStringLiteral("Default");
    auto bridge=QDir::toNativeSeparators(bridgePath());
    QStringList args;
    if (smartClient=="claude") {
        Obj server{{"command",bridge},{"args",QJsonArray{endpoint}}};
        Obj config{{"mcpServers",Obj{{"ghostcut",server}}}};
        args<<"-p"<<"--output-format"<<"stream-json"<<"--verbose"<<"--no-session-persistence"
            <<"--strict-mcp-config"<<"--mcp-config"<<QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Compact))
            <<"--permission-mode"<<"dontAsk"<<"--tools"<<""
            <<"--allowedTools"<<"mcp__ghostcut__look_at_media"<<"mcp__ghostcut__get_frame"<<"mcp__ghostcut__get_stabilization"<<"mcp__ghostcut__get_project";
        if (chosenModel!="Default") args<<"--model"<<chosenModel;
        args<<"--effort"<<"low";
    } else {
        args<<"exec"<<"--json"<<"--ephemeral"<<"--skip-git-repo-check"<<"--ignore-user-config"
            <<"-s"<<"read-only"<<"-C"<<smartTemp->path()
            <<"-c"<<"mcp_servers.ghostcut.command="+literal(bridge)
            <<"-c"<<"mcp_servers.ghostcut.args=["+literal(endpoint)+"]"
            <<"-c"<<"mcp_servers.ghostcut.tool_timeout_sec=120"
            <<"-c"<<"approval_policy=\"never\"";
        if (chosenModel!="Default") args<<"-m"<<chosenModel;
        args<<"-c"<<"model_reasoning_effort=\"low\""<<"-";
    }
    smartRunner.setWorkingDirectory(smartTemp->path());
    smartRunner.start(app,args);
    smartRunner.write(prompt.toUtf8()+"\n");
    smartRunner.closeWriteChannel();
    emit smartChanged();
}

void Magic::receiveSmart() {
    smartBuffer+=smartRunner.readAllStandardOutput();
    int nl;
    while ((nl=smartBuffer.indexOf('\n'))>=0) {
        auto obj=QJsonDocument::fromJson(smartBuffer.left(nl)).object();
        smartBuffer.remove(0,nl+1);
        auto type=obj["type"].toString();
        if (type=="result") {
            if (obj["is_error"].toBool()) smartRunnerErr=clientLabel(smartClient)+" could not complete AI stabilization. Check sign-in and model access.";
            else smartLastMsg=obj["result"].toString();
        } else if (type=="item.completed" && obj["item"].toObject()["type"]=="agent_message") {
            smartLastMsg=obj["item"].toObject()["text"].toString();
        } else if (type=="turn.failed") {
            smartRunnerErr=clientLabel(smartClient)+" could not complete AI stabilization. Check sign-in and model access.";
        }
    }
    if (smartBuffer.size()>4*1024*1024) smartBuffer.clear();
}

void Magic::finishSmart(int code,QProcess::ExitStatus status) {
    if (!smartActive || smartPhase!="ai") return;
    receiveSmart();
    if (!smartBuffer.isEmpty()) {smartBuffer+='\n';receiveSmart();}
    if (!smartRunnerErr.isEmpty()) {failSmart(smartRunnerErr);return;}
    if (code || status!=QProcess::NormalExit) {
        failSmart("The AI runner stopped. Check your sign-in, model and installation.");
        return;
    }
    if (!smartOwner || smartOwner!=live->editor()) {failSmart("The project closed.");return;}
    auto root=extractJsonObject(smartLastMsg);
    QJsonArray list=root["clips"].toArray();
    if (list.isEmpty() && (root.contains("mode") || root.contains("cropping_ratio") || root.contains("smooth")))
        list.append(root);
    if (list.isEmpty()) {
        failSmart(smartLastMsg.trimmed().isEmpty()
            ?clientLabel(smartClient)+" did not return valid stabilization JSON."
            :smartLastMsg.trimmed().left(240));
        return;
    }

    auto& e=*smartOwner;
    auto next=e.timeline.state();
    QHash<QString,int> uuidToId;
    for (int id:smartTargets) uuidToId[e.project.ids.value(id)]=id;

    QHash<int,QPair<Obj,QString>> recs;
    for (int i=0;i<list.size();++i) {
        auto item=list[i].toObject();
        int targetId=uuidToId.value(item["clip_id"].toString(),0);
        if (!targetId && list.size()==smartTargets.size() && i<smartTargets.size()) targetId=smartTargets[i];
        else if (!targetId && smartTargets.size()==1) targetId=smartTargets[0];
        if (!targetId) continue;

        Obj s;
        auto mode=item["mode"].toString();
        if (mode.compare("Translation",Qt::CaseInsensitive)==0) s["mode"]="Translation";
        else if (mode.compare("Perspective",Qt::CaseInsensitive)==0) s["mode"]="Perspective";
        else s["mode"]="Similarity";

        auto readBool=[&](const char* a,const char* b,bool def){
            if (item.contains(a)) return item[a].toBool(def);
            if (item.contains(b)) return item[b].toBool(def);
            return def;
        };
        auto readNum=[&](const char* a,const char* b,double def){
            QJsonValue v=item.contains(a)?item[a]:item.value(b);
            double d=v.isDouble()?v.toDouble():v.isString()?v.toString().toDouble():def;
            return std::isfinite(d)?std::clamp(d,0.0,1.0):def;
        };
        s["cameraLock"]=readBool("camera_lock","cameraLock",false);
        s["autoZoom"]=readBool("zoom","autoZoom",true);
        s["optimizePath"]=readBool("optimize_path","optimizePath",true);
        s["croppingRatio"]=readNum("cropping_ratio","croppingRatio",0.35);
        s["smooth"]=readNum("smooth","smooth",0.40);
        s["strength"]=readNum("strength","strength",0.95);
        if (item["keyframes"].isArray()) s["keys"]=item["keyframes"].toArray();
        else s["keys"]=QJsonArray{};
        recs[targetId]={s,item["reason"].toString().trimmed()};
    }
    if (recs.isEmpty()) {failSmart("AI response did not match the selected clip.");return;}

    const double tierZoom=smartRunTier/100.0;
    const double maxCrop=1.0-1.0/tierZoom;
    const double exCap=(tierZoom-1.0)*1.15;
    QString firstReason;
    int applied=0;
    for (auto& c:next.clips) {
        if (!recs.contains(c.id) || next.locked(c.track) || !c.stabilization) continue;
        if (c.asset<0 || c.asset>=e.library.size()) continue;
        const auto& a=e.library.at(c.asset);
        if (a.still || a.missing || !a.video) continue;
        auto existing=c.stabilization->data;
        auto motion=existing["motion"].toObject();
        if (motion["steps"].toArray().isEmpty()) continue;

        auto [opts,reason]=recs[c.id];
        opts["autoZoom"]=true;
        opts["croppingRatio"]=maxCrop;
        const auto prof=analysis::motionProfile(motion);
        if (opts["cameraLock"].toBool() &&
            (prof["excursion_x"].toDouble()>exCap || prof["excursion_y"].toDouble()>exCap || prof["scale_net"].toDouble()>0.08)) {
            opts["cameraLock"]=false;
        }
        if (opts["mode"].toString()=="Perspective" && prof["perspective_coverage"].toDouble()<=0.0) {
            opts["mode"]="Similarity";
        }
        const double s0=existing["start"].toDouble(),s1=existing["end"].toDouble();
        QJsonArray validKeys;
        double prevT=-1e9;
        for (auto kv:opts["keys"].toArray()) {
            auto ko=kv.toObject();
            if (!ko.contains("time") || !ko.contains("value")) continue;
            double t=ko["time"].toDouble(),val=std::clamp(ko["value"].toDouble(1.0),0.0,1.0);
            if (t<s0-1e-4 || t>s1+1e-4) continue;
            t=std::clamp(t,s0,s1);
            if (t<=prevT+1e-4) continue;
            prevT=t;
            validKeys.append(Obj{{"time",t},{"value",val}});
        }
        opts["keys"]=validKeys.size()>=2?validKeys:QJsonArray{};

        analysis::Request req=analysis::interval(c,a,next.rate);
        req.adjust=true;
        req.lockedZoom=tierZoom;
        req.existing=existing;
        req.settings=opts;
        try {
            bool hit=true;
            auto solved=analysis::stabilize(req,[](int){},hit);
            c.stabilization=std::make_shared<const gc::CameraPath>(solved);
            if (firstReason.isEmpty() && !reason.isEmpty()) firstReason=reason;
            ++applied;
        } catch (const QString& err) {
            failSmart(err);
            return;
        }
    }
    if (!applied) {failSmart("Clip changed while AI was analyzing. Try again.");return;}
    const auto providerLabel=clientLabel(smartClient);
    const int usedTier=smartRunTier;
    stopSmart();
    if (e.timeline.commit(std::move(next))) e.edit();
    smartReason=QString("%1 (%2): %3").arg(providerLabel,tierLabel(usedTier),
        firstReason.isEmpty()?QStringLiteral("Parameters tuned for unified stabilization."):firstReason);
    emit smartChanged();
}
