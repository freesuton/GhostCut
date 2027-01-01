#include "AgentHub.h"
#include "AgentTask.h"
#include "Workspace.h"
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QLocalSocket>

using Obj=QJsonObject;
using Arr=QJsonArray;

// Draft connections use the original, unscoped schemas and a separate Workspace.
Arr AgentHub::liveDefinitions() {
    Arr tools;
    const Obj id{{"type","string"},{"description","Open document ID. Overrides the current binding for this call only."}};
    for (auto item:definitions()) {
        auto def=item.toObject(),schema=def["inputSchema"].toObject(),props=schema["properties"].toObject();
        props["project_id"]=id;
        schema["properties"]=props;
        def["inputSchema"]=schema;
        tools.append(def);
    }
    auto add=[&](QString name,QString description,Obj fields,Arr required,bool read=false) {
        tools.append(Obj{{"name",name},{"title",name.split('_').join(' ')},{"description",description},
            {"inputSchema",Obj{{"type","object"},{"properties",fields},{"required",required},{"additionalProperties",false}}},
            {"annotations",Obj{{"readOnlyHint",read},{"destructiveHint",false},{"openWorldHint",false}}}});
    };
    const Obj project{{"project_id",id}};
    add("list_projects","List open projects, IDs and activity.",{},{},true);
    add("open_project","Open a local project in the background. Binds by default.",
        {{"path",Obj{{"type","string"}}},{"bind",Obj{{"type","boolean"}}}},{"path"});
    add("bind_project","Reserve this project for writes from this connection.",project,{"project_id"});
    add("unbind_project","Release the binding. Unscoped calls will follow the visible tab.",project,{});
    add("activate_project","Show a project only when the user requests it.",project,{"project_id"});
    add("get_project_status","Read project binding and background task status.",project,{},true);
    return tools;
}

bool AgentHub::owns(const Session& s) const {
    return !s.binding.isEmpty() && (QDateTime::currentMSecsSinceEpoch()-s.touched<900000 ||
        (s.pending && s.target==s.binding));
}

const AgentHub::Session* AgentHub::owner(QString id) const {
    for (const auto& s:sessions) if (s.binding==id && owns(s)) return &s;
    return nullptr;
}

Editor* AgentHub::target(const Session& s) const {
    if (auto* e=workspace->document(s.target)) return e;
    throw QString("Project closed or unknown. Call list_projects and bind_project again.");
}

int AgentHub::frameFor(Editor* e) const {
    if (e==workspace->editor()) return playhead;
    return workspace->pages.at(workspace->indexOf(e)).view.value("frame").toInt();
}

bool AgentHub::working(Editor* e) const {
    for (const auto& s:sessions) if (s.target==e->documentId && s.pending) return true;
    if (e->activeJob && !e->activeJob->request.agent.isEmpty()) return true;
    for (const auto& r:e->analysisQueue) if (!r.agent.isEmpty()) return true;
    return false;
}

bool AgentHub::reserved(Editor* e) const {
    return owner(e->documentId) || working(e);
}

void AgentHub::forget(Editor* e) {
    // Retain stale bindings so requests cannot silently fall through to another project.
    activity.remove(e->documentId);
    for (auto& s:sessions) s.contexts.remove(e->documentId);
}

void AgentHub::checkWriter(Editor* e,const Session& s) const {
    if (activity.value(e->documentId).stopped) throw QString("Agent edits stopped for this project. Resume in Project Agents.");
    auto* other=owner(e->documentId);
    if (other && other->socket!=s.socket) throw QString("Another agent is bound to this project.");
    for (const auto& call:sessions) if (call.writing && call.target==e->documentId)
        throw QString("Write in progress. Wait and refresh get_project.");
}

Obj AgentHub::route(Session& s,QString name,const Obj& args) {
    const QString id=args["project_id"].toString();
    if (args.contains("project_id") && id.isEmpty()) throw QString("Invalid project_id.");
    if (name=="list_projects") {
        Arr list;
        for (const auto& t:workspace->pages) list.append(status(t.model,&s));
        return {{"projects",list}};
    }
    if (name=="unbind_project") {
        if (!id.isEmpty() && id!=s.binding) throw QString("Project not bound to this session.");
        s.binding.clear();
        emit changed();
        return {{"bound",false}};
    }
    if (name=="get_project_status" && id.isEmpty() && !s.binding.isEmpty() && !owns(s))
        throw QString("Project binding expired. Use bind_project again.");
    auto* e=name=="open_project"?workspace->openBackground(args["path"].toString()):
        !id.isEmpty()?workspace->document(id):!s.binding.isEmpty()?workspace->document(s.binding):workspace->editor();
    if (!e) throw QString("Project closed or unknown. Call list_projects.");
    if (name=="bind_project" || (name=="open_project" && args["bind"].toBool(true))) {
        checkWriter(e,s);
        s.binding=e->documentId;
        s.touched=QDateTime::currentMSecsSinceEpoch();
        s.scoped=true;
        QTimer::singleShot(900001,this,&AgentHub::changed);
        emit changed();
    } else if (name=="activate_project") {
        workspace->select(workspace->indexOf(e));
    } else if (s.binding==e->documentId && owns(s)) s.touched=QDateTime::currentMSecsSinceEpoch();
    return status(e,&s);
}

void AgentHub::finishCall(Session& s,bool success) {
    if (s.tool.isEmpty()) return;
    if (s.pending && s.binding==s.target) s.touched=QDateTime::currentMSecsSinceEpoch();
    auto* e=workspace->document(s.target);
    if (e && s.writing && !privateDraft) {
        auto& a=activity[s.target];
        a.name=s.name;
        a.tool=s.tool;
        a.state=success?"completed":"failed";
        if (!activityTimer.isActive()) activityTimer.start();
    }
    const bool notify=s.writing || s.pending;
    s.writing=s.pending=false;
    s.task=nullptr;
    s.tool.clear();
    if (notify) emit changed();
}

void AgentHub::toggleStop(QString id) {
    auto* e=workspace->document(id);
    if (!e || privateDraft) return;
    auto& a=activity[id];
    if (a.stopped && e->activeJob && e->activeJob->request.cancelled && !e->activeJob->request.agent.isEmpty()) return;
    a.stopped=!a.stopped;
    a.state.clear();
    if (a.stopped) {
        for (auto& s:sessions) {
            if (s.contexts.contains(id)) s.contexts[id].cursorUntil=0;
            if (s.writing && s.target==id && s.task) s.task->cancel();
        }
        if (!a.exportFile.isEmpty() && e->exportSerial==a.exportSerial && e->exporting()) e->cancelExport();
        a.exportFile.clear();
        auto cancel=[&](const analysis::Request& r) {
            if (r.agent.isEmpty() || (!r.video && e->waitingExport)) return false;
            if (!r.video) e->analysisErrors[r.key]="Separation stopped. Retry or restore Original.";
            return true;
        };
        e->analysisQueue.removeIf(cancel);
        if (e->activeJob && cancel(e->activeJob->request)) {
            e->activeJob->request.cancelled=true;
            e->activeJob->requestInterruption();
        }
        emit e->analysisChanged();
    }
    emit changed();
}

void AgentHub::refreshActivity() {
    bool busy=false;
    for (const auto& t:workspace->pages) {
        auto* e=t.model;
        auto it=activity.find(e->documentId);
        if (it==activity.end()) continue;
        auto& a=it.value();
        if (!a.exportFile.isEmpty()) {
            if (e->exporting() && e->exportSerial==a.exportSerial) busy=true;
            else {
                const auto result=e->exportSerial==a.exportSerial?e->exportInfo["status"].toString():QString("cancelled");
                a.state=result=="done"?"completed":result;
                a.name=a.exportAgent;
                a.tool="export";
                a.exportFile.clear();
            }
        }
        if (working(e)) busy=true;
    }
    if (!busy) activityTimer.stop();
    emit changed();
}

Obj AgentHub::status(Editor* e,const Session* caller) const {
    const auto id=e->documentId;
    const auto& tab=workspace->pages.at(workspace->indexOf(e));
    const auto* bound=owner(id);
    const auto a=activity.value(id);
    Obj out{{"project_id",id},{"title",tab.path.isEmpty()?"Untitled":QFileInfo(tab.path).completeBaseName()},
        {"active",e==workspace->editor()},{"dirty",tab.dirty},{"bound",bound && bound==caller},
        {"loading",e->importing()},{"exporting",e->exporting()},{"agent_writes_stopped",a.stopped}};
    if (!tab.path.isEmpty()) out["path"]=tab.path;
    if (bound) out["bound_agent"]=bound->name;
    Arr calls,jobs;
    auto job=[&](QString agent,QString tool,QString state,double progress=-1.) {
        Obj item{{"agent",agent},{"tool",tool},{"state",state}};
        if (progress>=0) item["progress"]=qBound(0.,progress,1.);
        jobs.append(item);
    };
    if (e->exporting()) {
        auto p=e->exportInfo["progress"];
        if (p.isDouble()) out["export_progress"]=p;
        if (!a.exportFile.isEmpty() && e->exportSerial==a.exportSerial)
            job(a.exportAgent,"export",e->exportInfo["status"]=="waiting"?"waiting":"running",p.toDouble(-1));
    }
    int audio=0;
    bool video=false;
    auto analysis=[&](const analysis::Request& r,bool active) {
        if (r.cancelled) return;
        if (r.video) {
            video=true;
            if (active) out["stabilization_progress"]=e->progress/100.;
        } else ++audio;
        if (!r.agent.isEmpty()) job(r.agent,r.video?"stabilization":"audio_separation",
            active?"running":"waiting",active?e->progress/100.:-1.);
    };
    if (e->activeJob) analysis(e->activeJob->request,true);
    for (auto& r:e->analysisQueue) analysis(r,false);
    out["separating"]=audio;
    out["stabilization"]=video?"running":!e->cameraError.isEmpty()?"failed":e->cameraApplied?"completed":"idle";
    for (const auto& s:sessions) if (s.target==id && s.pending) {
        calls.append(Obj{{"agent",s.name},{"tool",s.tool}});
        if (s.tool!="export" || a.exportFile.isEmpty()) job(s.name,s.tool,"running");
    }
    out["agents"]=calls;
    if (a.stopped) {
        out["agent_stopping"]=e->activeJob && e->activeJob->request.cancelled && !e->activeJob->request.agent.isEmpty();
        jobs=Arr();
        job(bound?bound->name:a.name,"","stopped");
    }
    if (jobs.empty() && !a.state.isEmpty() && (!bound || a.name==bound->name)) job(a.name,a.tool,a.state);
    if (jobs.empty() && bound) job(bound->name,"","bound");
    out["tasks"]=jobs;
    if (!jobs.empty()) {
        auto first=jobs.first().toObject();
        out["agent_name"]=first["agent"];
        out["agent_tool"]=first["tool"];
        out["agent_state"]=first["state"];
        if (first.contains("progress")) out["agent_progress"]=first["progress"];
    }
    return out;
}

QVariantList AgentHub::projects() const {
    QVariantList list;
    for (const auto& t:workspace->pages) list.append(status(t.model,nullptr).toVariantMap());
    return list;
}
