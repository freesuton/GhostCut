#include "McpClient.h"
#include "FrameView.h"
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQuickItem>

static QQuickItem* findControl(QQuickItem* root,const QString& name) {
    if (root->objectName()==name) return root;
    for (auto* child:root->childItems()) if (auto* found=findControl(child,name)) return found;
    return nullptr;
}

// Two editing bridges, one observer, three documents, no agent credentials or user projects.
int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir dir;
    CHECK(dir.isValid() && argc==2);
    QQuickStyle::setStyle("Basic");
    qmlRegisterType<FrameView>("GhostCut",1,0,"FrameView");
    Workspace w(dir.filePath("state"));
    w.setAutosave(false);
    auto* hub=w.agents();
    auto* front=w.editor();
    front->resume();
    auto aFile=dir.filePath("沙巴.ghostcut"),bFile=dir.filePath("Tokyo.ghostcut");
    {
        Workspace seed;
        seed.editor()->frameSize(480,270);
        CHECK(seed.save(QUrl::fromLocalFile(aFile)));
        CHECK(seed.save(QUrl::fromLocalFile(bFile)));
    }
    Client a,b,other;
    auto program=app.arguments()[1];
    for (QString provider:{"claude","codex"}) CHECK(hub->enable(provider).isEmpty());
    CHECK(a.start(program,endpoint(hub,"claude")) && a.initialize());
    CHECK(b.start(program,endpoint(hub,"codex")) && b.initialize());
    CHECK(other.start(program,endpoint(hub,"claude")) && other.initialize());
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextObject(&w);
    engine.rootContext()->setContextProperty("workspace",&w);
    bool warned=false;
    QObject::connect(&engine,&QQmlApplicationEngine::warnings,[&](const QList<QQmlError>&){warned=true;});
    engine.load(QUrl("qrc:/UI/Main.qml"));
    CHECK(!engine.rootObjects().isEmpty());
    auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    CHECK(window);
    auto find=[&](QString name) {return findControl(window->contentItem(),name);};
    auto press=[&](QString name) {
        auto* item=find(name);
        if (!item || !item->isVisible()) return false;
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,item->mapToScene(item->boundingRect().center()).toPoint());
        QTest::qWait(60);
        return true;
    };
    auto original=other.call("get_project").toObject();
    auto aid=a.call("open_project",{{"path",aFile}}).toObject()["project_id"].toString();
    auto bid=b.call("open_project",{{"path",bFile},{"bind",false}}).toObject()["project_id"].toString();
    CHECK(!aid.isEmpty() && !bid.isEmpty() && bid!=aid && w.editor()==front);
    CHECK(b.call("bind_project",{{"project_id",bid}}).toObject()["bound"]==true);
    CHECK(b.call("bind_project",{{"project_id",aid}},true).isString());
    CHECK(a.call("list_projects").toObject()["projects"].toArray().size()==3);
    CHECK(a.call("get_project_status").toObject()["bound_agent"]=="Claude");
    CHECK(a.call("get_project").toObject()["name"]=="沙巴");
    CHECK(b.call("get_project").toObject()["name"]=="Tokyo");
    CHECK(a.call("add_title",{{"text","A"},{"duration",30}}).isObject());
    CHECK(b.call("add_title",{{"text","B"},{"duration",2}}).isObject());
    CHECK(hub->cursors().empty());
    CHECK(press("projectAgentsButton"));
    CHECK(find("agentBadge1") && find("agentBadge1")->property("text")=="Claude");
    CHECK(find("agentBadge2") && find("agentBadge2")->property("text")=="ChatGPT");
    CHECK(find("agentStop2"));
    auto shot=qEnvironmentVariable("GC_WORKSPACE_SCREENSHOT");
    if (!shot.isEmpty()) CHECK(window->grabWindow().save(shot));
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(100);
    CHECK(a.call("get_project_status").toObject()["agent_state"]=="completed");
    CHECK(a.call("get_project",{{"project_id",bid}}).toObject()["name"]=="Tokyo");
    CHECK(a.call("set_marker",{{"project_id",bid},{"time",1}},true).isString());
    CHECK(a.call("save_project",{{"project_id","invalid"}},true).isString());
    CHECK(a.call("open_project",{{"path",dir.filePath("missing.ghostcut")}},true).isString());
    CHECK(a.call("get_project").toObject()["project_id"]==aid);
    for (int i=0;i<12;++i) {
        const auto id=i%2?bid:aid;
        CHECK(other.call("activate_project",{{"project_id",id}}).toObject()["active"]==true);
        CHECK(w.editor()==w.document(id));
        CHECK(hub->cursors().size()==1);
        CHECK(hub->cursors().first().toMap()["name"]==(i%2?"ChatGPT":"Claude"));
        CHECK(a.call("set_marker",{{"time",i/10.},{"name","A"}}).isObject());
        CHECK(b.call("set_marker",{{"time",i/10.},{"name","B"}}).isObject());
    }
    w.select(0);
    CHECK(a.call("history",{{"action","undo"}}).isObject());
    CHECK(w.document(aid)->markers().size()==11 && w.document(bid)->markers().size()==12);
    CHECK(a.call("history",{{"action","redo"}}).isObject());
    CHECK(a.call("save_project").toObject()["saved"]==true);
    CHECK(b.call("save_project").toObject()["saved"]==true);
    CHECK(other.call("get_project").toObject()==original);
    CHECK(!a.image("get_frame",{{"time",.5}}).isNull());
    CHECK(w.editor()==front && !w.document(aid)->preparing());
    // Start two exports with the same name. Switching tabs must not redirect either job.
    auto one=a.call("export",{{"name","shared"}}).toObject();
    auto two=b.call("export",{{"name","shared"}}).toObject();
    CHECK(one["status"]=="started" && two["status"]=="started" && one["file"]!=two["file"]);
    CHECK(press("projectAgentsButton"));
    CHECK(press("agentStop1"));
    CHECK(find("agentStop1")->property("text")=="Resume" && find("agentStop2")->property("text")=="Stop");
    CHECK(a.call("get_project_status").toObject()["agent_writes_stopped"]==true);
    CHECK(QTest::qWaitFor([&]{return !w.document(aid)->exporting();},5000));
    auto stopped=a.call("export_status").toObject()["exports"].toArray();
    CHECK(!stopped.empty() && stopped.first().toObject()["status"]=="cancelled");
    CHECK(!QFileInfo::exists(one["file"].toString()));
    CHECK(a.call("set_marker",{{"time",1.5}},true).isString());
    CHECK(b.call("set_marker",{{"time",1.5},{"name","survives"}}).isObject());
    CHECK(QTest::qWaitFor([&]{return !w.document(bid)->exporting();},30000));
    CHECK(QFileInfo(two["file"].toString()).size()>0);
    CHECK(w.document(aid)->markers().size()==12 && w.document(bid)->markers().size()==13);
    CHECK(press("agentStop1"));
    QTest::keyClick(window,Qt::Key_Escape);
    CHECK(b.call("unbind_project").toObject()["bound"]==false);
    CHECK(a.call("get_project",{{"project_id",bid}}).isObject());
    CHECK(a.call("set_marker",{{"time",1.7},{"project_id",bid}}).isObject());
    CHECK(a.call("set_marker",{{"time",1.7}}).isObject());
    CHECK(w.document(aid)->markers().size()==13 && w.document(bid)->markers().size()==14);
    CHECK(a.call("save_project").isObject());
    QSignalSpy asked(&w,&Workspace::askAgentClose);
    w.closeTab(w.indexOf(w.document(aid)));
    CHECK(asked.size()==1 && w.document(aid));
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(80);
    CHECK(w.document(aid));
    w.closeTab(w.indexOf(w.document(aid)));
    CHECK(asked.size()==2 && press("confirmAgentClose"));
    CHECK(!w.document(aid) && w.editor()==front);
    CHECK(a.call("get_project",{},true).isString());
    CHECK(a.call("set_marker",{{"time",0}},true).isString());
    CHECK(other.call("get_project").toObject()==original);
    CHECK(a.call("unbind_project").isObject());
    CHECK(a.call("bind_project",{{"project_id",bid}}).isObject());
    CHECK(a.call("unbind_project").isObject());
    // A legacy foreground read must not wipe the history of a different, explicit target.
    CHECK(other.call("get_project",{{"project_id",bid}}).isObject());
    CHECK(other.call("set_marker",{{"project_id",bid},{"time",1.9}}).isObject());
    CHECK(other.call("get_project").toObject()==original);
    w.select(w.indexOf(w.document(bid)));
    w.select(0);
    CHECK(other.call("history",{{"project_id",bid},{"action","undo"}}).isObject());
    CHECK(w.document(bid)->markers().size()==14);
    CHECK(a.call("bind_project",{{"project_id",bid}}).isObject());
    a.process.closeWriteChannel();
    CHECK(QTest::qWaitFor([&]{return !hub->reserved(w.document(bid));},3000));
    CHECK(b.call("bind_project",{{"project_id",bid}}).isObject());
    CHECK(w.editor()==front && front->blank());
    CHECK(!warned);
    return 0;
}
