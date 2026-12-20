#include "AgentHub.h"
#include "AgentTask.h"
#include "Workspace.h"
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QSaveFile>
#include <QUuid>
#include <QUrl>

namespace {
struct Provider {QString key,name,color;};
const QList<Provider> providers={
    {"claude","Claude","#d97857"},{"codex","ChatGPT","#0fa37f"},
    {"gemini","Gemini","#9c7deb"},{"antigravity","Antigravity","#45c9b3"},
    {"deepseek","DeepSeek","#4a8df5"}
};
QString bridge() {
    return QCoreApplication::applicationDirPath()+"/ghostcut-mcp"
#ifdef Q_OS_WIN
        ".exe"
#endif
        ;
}
QString json(QJsonObject obj) {return QString::fromUtf8(QJsonDocument(obj).toJson());}
}

AgentHub::AgentHub(Workspace* w,QString home):QObject(w),workspace(w) {
    connect(w,&Workspace::switching,this,&AgentHub::invalidate);
    connect(w,&Workspace::edited,this,[this]{++revision;});
    if (home.isEmpty()) return;
    folder=home+"/Magic";
    for (const auto& p:providers) {
        QFile f(folder+"/"+p.key);
        if (!f.open(QIODevice::ReadOnly)) continue;
        auto token=QUuid::fromString(QString::fromUtf8(f.read(64)));
        if (!token.isNull()) listen(p.key,"ghostcut-dev-"+token.toString(QUuid::WithoutBraces).remove('-'));
    }
}
void AgentHub::invalidate() {
    ++tabEpoch;
    ++revision;
    playhead=0;
    for (auto& s:sessions) {s.cursor.clear();s.seen=-1;s.undos=s.redos=0;}
    emit changed();
}
QVariantList AgentHub::clients() const {
    QVariantList out;
    for (const auto& p:providers) {
        int count=0;
        for (const auto& s:sessions) if (s.key==p.key && s.ready) ++count;
        out.append(QVariantMap{{"key",p.key},{"name",p.name},{"color",p.color},
            {"enabled",servers.contains(p.key)},{"count",count}});
    }
    return out;
}
QVariantList AgentHub::cursors() const {
    QVariantList out;
    for (const auto& s:sessions) if (!s.cursor.isEmpty()) out.append(s.cursor);
    return out;
}
QString AgentHub::config(QString key) const {
    if (!servers.contains(key)) return {};
    auto endpoint=servers[key]->serverName();
    QString command=QDir::toNativeSeparators(bridge());
    if (command.contains('\n') || command.contains('\r')) return {};
    if (key=="codex") {
        auto encoded=QJsonDocument(QJsonArray{command}).toJson(QJsonDocument::Compact);
        return "[mcp_servers.ghostcut-dev]\ncommand = "+QString::fromUtf8(encoded.mid(1,encoded.size()-2))
            +"\nargs = [\""+endpoint+"\"]\nstartup_timeout_sec = 30\ntool_timeout_sec = 300\n";
    }
    if (key=="deepseek")
        return "- insert:\n    - id: mcp-server-ghostcut-dev\n      name: '@deepseek-ai/dsh-mcp-manager/server'\n"
            "      config:\n        serverName: ghostcut-dev\n        transport: stdio\n        command: '"
            +command.replace("'","''")+"'\n        args:\n          - '"+endpoint+"'\n";
    QJsonObject server{{"command",command},{"args",QJsonArray{endpoint}}};
    return json({{"mcpServers",QJsonObject{{"ghostcut-dev",server}}}});
}
QString AgentHub::saveConfig(QString key,QUrl file) const {
    auto data=config(key).toUtf8();
    QFile target(file.toLocalFile());
    if (data.isEmpty() || !file.isLocalFile() || !target.open(QIODevice::WriteOnly|QIODevice::NewOnly))
        return "Choose a new local file. Existing files are protected.";
    if (!target.setPermissions(QFile::ReadOwner|QFile::WriteOwner) || target.write(data)!=data.size() || !target.flush()) {
        target.remove();
        return "Cannot save configuration.";
    }
    return {};
}
QString AgentHub::listen(QString key,QString endpoint) {
    auto* server=new QLocalServer(this);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!server->listen(endpoint)) {
        auto reason=server->errorString();
        delete server;
        return "Cannot open the local GhostCut connection. "+reason;
    }
    servers[key]=server;
    connect(server,&QLocalServer::newConnection,this,[this,key]{accept(key);});
    return {};
}
QString AgentHub::enable(QString key) {
    if (servers.contains(key)) return {};
    if (folder.isEmpty() || !QDir().mkpath(folder)) return "Open the primary GhostCut Dev window first.";
    if (!QFileInfo::exists(bridge())) return "Missing ghostcut-mcp next to GhostCut Dev.";
    if (std::none_of(providers.begin(),providers.end(),[&](auto p){return p.key==key;})) return "Unknown client.";
    auto token=QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto error=listen(key,"ghostcut-dev-"+QString(token).remove('-'));
    if (!error.isEmpty()) return error;
    QSaveFile file(folder+"/"+key);
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
        || file.write(token.toUtf8())!=token.size() || !file.commit()) {
        delete servers.take(key);
        return "Cannot save the local connection.";
    }
    emit changed();
    return {};
}
void AgentHub::answerDownload(bool allow) {
    if (approval) approval->approve(allow);
}
QString AgentHub::disable(QString key) {
    if (!servers.contains(key)) return {};
    if (QFile::exists(folder+"/"+key) && !QFile::remove(folder+"/"+key)) return "Cannot remove connection.";
    auto* server=servers.take(key);
    server->close();
    for (auto* socket:sessions.keys()) if (sessions.value(socket).key==key) {
        sessions.remove(socket);
        socket->abort();
    }
    server->deleteLater();
    emit changed();
    return {};
}
void AgentHub::accept(QString key) {
    auto* server=servers.value(key);
    while (server && server->hasPendingConnections()) {
        auto* socket=server->nextPendingConnection();
        if (sessions.size()>=32) {socket->abort();socket->deleteLater();continue;}
        socket->setReadBufferSize(1024*1024+2);
        Session s; s.socket=socket;
        s.key=key;s.number=1;
        for (const auto& p:providers) if (p.key==key) s.name=p.name;
        for (const auto& other:sessions) if (other.key==key) s.number=qMax(s.number,other.number+1);
        if (s.number>1) s.name+=" "+QString::number(s.number);
        sessions.insert(socket,s);
        connect(socket,&QLocalSocket::disconnected,this,[this,socket] {
            if (approval && approval->parent()==socket) {approval=nullptr;emit downloadClosed();}
            if (draftRoute) draftRoute->sessions.remove(socket);
            sessions.remove(socket);socket->deleteLater();emit changed();
        });
        connect(socket,&QLocalSocket::readyRead,this,[this,socket]{read(socket);});
        read(socket);
    }
}
void AgentHub::read(QLocalSocket* socket) {
    while (sessions.contains(socket) && socket->canReadLine()) {
        auto& live=sessions[socket];
        auto* destination=draftRoute && live.key==routedClient?draftRoute.data():this;
        if (destination!=this && !destination->sessions.contains(socket) && !destination->sessions.isEmpty()) {
            const auto line=socket->readLine();
            QJsonParseError parse;
            const auto msg=QJsonDocument::fromJson(line,&parse).object();
            if (parse.error==QJsonParseError::NoError && msg.contains("id")) {
                QJsonObject busy{{"jsonrpc","2.0"},{"id",msg.value("id")},
                    {"error",QJsonObject{{"code",-32002},{"message","Another session is already editing the active draft."}}}};
                socket->write(QJsonDocument(busy).toJson(QJsonDocument::Compact));
            }
            socket->write("\n");
            continue;
        }
        if (!destination->sessions.contains(socket)) {
            auto fresh=live;
            fresh.seen=-1;fresh.undos=fresh.redos=0;fresh.selection.clear();
            destination->sessions.insert(socket,fresh);
        }
        auto& session=destination->sessions[socket];
        if (session.pending) {socket->abort();return;}
        auto response=destination->request(session,socket->readLine());
        if (destination!=this && session.ready && !live.ready) {live.ready=true;emit changed();}
        if (session.pending) return;
        if (socket->bytesToWrite()>16*1024*1024) {socket->abort();return;}
        if (!response.isEmpty()) socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact));
        socket->write("\n");
    }
    if (socket->bytesAvailable()>1024*1024) socket->abort();
}
void AgentHub::point(Session& s,int frame,int track) {
    QString color;
    for (const auto& p:providers) if (p.key==s.key) color=p.color;
    s.cursor={{"name",s.name},{"color",color},{"frame",frame},{"track",track}};
    auto* socket=s.socket;
    auto* timeout=socket->findChild<QTimer*>("cursorExpiry");
    if (!timeout) {
        timeout=new QTimer(socket);timeout->setSingleShot(true);timeout->setObjectName("cursorExpiry");
        connect(timeout,&QTimer::timeout,this,[this,socket]{
            if (sessions.contains(socket)) {sessions[socket].cursor.clear();emit changed();}
        });
    }
    timeout->start(12000);
    emit changed();
}

namespace {
void validate(QJsonValue value,QJsonObject schema,QString path) {
    auto type=schema["type"].toString();
    if (type=="object" && value.isObject()) {
        auto object=value.toObject(),props=schema["properties"].toObject();
        for (auto k:schema["required"].toArray())
            if (!object.contains(k.toString())) throw QString("Missing ")+path+k.toString();
        for (auto it=object.begin();it!=object.end();++it) {
            if (!props.contains(it.key())) throw QString("Unknown parameter ")+path+it.key();
            validate(it.value(),props[it.key()].toObject(),path+it.key()+".");
        }
        return;
    }
    if (type=="array" && value.isArray()) {
        auto items=value.toArray();
        if (items.size()<schema["minItems"].toInt() || items.size()>schema["maxItems"].toInt(256)) throw QString("Invalid item count in ")+path;
        QSet<QString> seen;
        for (auto v:items) {
            validate(v,schema["items"].toObject(),path);
            if (v.isString() && seen.contains(v.toString())) throw QString("Duplicate ID in ")+path;
            seen.insert(v.toString());
        }
        return;
    }
    if (type=="string" && value.isString() && value.toString().size()<=8192 &&
        (!schema.contains("enum") || schema["enum"].toArray().contains(value))) return;
    if (type=="boolean" && value.isBool()) return;
    if ((type=="number" || type=="integer") && value.isDouble() &&
        (type!="integer" || value.toInt()==value.toDouble()) &&
        value.toDouble()>=schema["minimum"].toDouble(0) && value.toDouble()<=schema["maximum"].toDouble(604800)) return;
    throw QString("Invalid value for ")+path;
}
}

QJsonObject AgentHub::request(Session& session,QByteArray data) {
    QJsonParseError parse;
    auto doc=QJsonDocument::fromJson(data,&parse);
    auto msg=doc.object();
    QJsonObject reply{{"jsonrpc","2.0"},{"id",msg.value("id").isUndefined()?QJsonValue(QJsonValue::Null):msg.value("id")}};
    auto error=[&](int code,QString description){
        reply["error"]=QJsonObject{{"code",code},{"message",description}};
        return reply;
    };
    if (parse.error!=QJsonParseError::NoError) return error(-32700,"Parse error");
    if (msg["jsonrpc"]!="2.0" || !msg["method"].isString()) return error(-32600,"Invalid request");
    if (!msg.contains("id")) return {};
    if (!msg["id"].isString() && !msg["id"].isDouble()) return error(-32600,"Invalid request ID");
    if (msg.contains("params") && !msg["params"].isObject()) return error(-32602,"Expected object params");
    auto method=msg["method"].toString();
    auto params=msg["params"].toObject();
    QJsonObject result;
    if (method=="initialize") {
        QStringList versions{"2025-06-18","2025-03-26","2024-11-05"};
        auto asked=params["protocolVersion"].toString();
        result={{"protocolVersion",versions.contains(asked)?asked:versions.first()},
                {"serverInfo",QJsonObject{{"name","ghostcut-dev"},{"version",GHOSTCUT_VERSION}}},
                {"capabilities",QJsonObject{{"tools",QJsonObject{}}}},
                {"instructions","Call get_project before editing and after external changes. Times are in seconds. Only the active project is available."}};
        session.ready=true;
        emit changed();
    } else if (method!="ping") {
        if (!session.ready) return error(-32002,"Initialize first");
        static const auto all=definitions();
        // A draft pipe has no access to the real workspace, disk output or user preferences.
        // Filter dispatch as well as discovery, even if a client knows a hidden tool name.
        static const auto allowed=[] {
            const QSet<QString> safe{
                "magic_draft","get_project","list_media","get_frame","look_at_media","get_transcript","analyze_media","search_media","auto_edit",
                "list_looks","set_sequence","inspect_timeline","add_clip","add_solid","set_solid_color","add_title",
                "set_title_style","set_captions","move_clip","trim_clip","reverse_clip","set_speed","set_speed_ramp",
                "delete_clips","duplicate_clip","split_clip","detach_audio","freeze_frame","set_transform","set_effects",
                "set_grade","set_audio","set_transition","add_track","set_track","track_action","set_in_out","set_marker",
                "delete_markers","history","select_clips","selection_action","effect_section","timeline_gesture",
                "get_stabilization","get_stabilization_status","set_stabilization","reset_stabilization",
                "analyze_stabilization","cancel_stabilization"
            };
            QJsonArray selected;
            for (auto t:all) if (safe.contains(t.toObject()["name"].toString())) selected.append(t);
            return selected;
        }();
        const auto& tools=privateDraft?allowed:all;
        if (method=="tools/list") result["tools"]=tools;
        else if (method=="tools/call") {
            if (sealed && params["name"]!="magic_draft") return error(-32002,"This draft is already in review.");
            auto name=params["name"].toString();
            if (params.contains("arguments") && !params["arguments"].isObject()) return error(-32602,"Expected arguments object");
            auto args=params["arguments"].toObject();
            QJsonObject def;
            for (auto t:tools) if (t.toObject()["name"]==name) {def=t.toObject();break;}
            if (def.isEmpty()) return error(-32602,"Unknown tool");
            QString text;
            bool failed=false;
            try {
                validate(args,def["inputSchema"].toObject(),{});
                if (privateDraft && name=="selection_action" && args["action"]=="load_lut")
                    throw QString("Load external LUTs in the main editor.");
                if (privateDraft) emit draftTool(name);
                bool readOnly=def["annotations"].toObject()["readOnlyHint"].toBool();
                if (name=="get_project") {
                    if (session.seen!=revision) session.undos=session.redos=0;
                    session.seen=revision;
                }
                if (!readOnly && session.seen!=revision)
                    throw QString("Project changed or not yet read. Call get_project before editing.");
                const bool navigation=name=="workspace_action" || name=="set_preferences" || name=="set_shortcut" ||
                    name=="set_editor_view" || (name=="media_action" && QStringList{"browse","relink","relink_folder"}.contains(args["action"].toString()));
                if (!readOnly && workspace->editor()->restricted() && name!="playback" && !navigation)
                    throw QString("This project is preview-only.");
                if (AgentTask::handles(name)) {
                    session.pending=true;
                    auto* job=new AgentTask(this,session.socket,msg["id"],name,args);
                    if (privateDraft) job->setParent(this);
                    job->start();
                    return {};
                }
                auto before=revision;
                auto epoch=tabEpoch;
                auto commits=workspace->editor()->undoSerial();
                const auto selectionBefore=workspace->editor()->timeline.state().selected;
                auto value=execute(session,name,args);
                // A different client can change selection without changing the revision.
                // Only adopt an implicit selection made by this call.
                if (!readOnly && epoch==tabEpoch && selectionBefore!=workspace->editor()->timeline.state().selected)
                    session.selection=workspace->editor()->timeline.state().selected;
                if (epoch==tabEpoch && before!=revision) {
                    if (name!="history") {
                        auto count=workspace->editor()->undoSerial()-commits;
                        session.undos=count>0?qMin(100,session.undos+int(count)):0;
                        session.redos=0;
                    }
                    session.seen=revision;
                }
                auto content=value.isArray()?QJsonDocument(value.toArray()):QJsonDocument(value.toObject());
                text=QString::fromUtf8(content.toJson(QJsonDocument::Compact));
            } catch (const QString& reason) {failed=true;text=reason;}
            result={{"isError",failed},{"content",QJsonArray{QJsonObject{{"type","text"},{"text",text}}}}};
        } else return error(-32601,"Method not found");
    }
    reply["result"]=result;
    return reply;
}
