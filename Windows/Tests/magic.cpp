#include "McpClient.h"
#include "MagicConfig.h"
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QSettings>

static QByteArray readFile(QString path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly)?f.readAll():QByteArray{};
}

// A stand-in executable exercises the actual launch, stdin, and stdio bridge.
// No installed clients, credentials, user profiles or model calls are involved.
static int runner(QStringList args) {
    QFile input;
    CHECK(input.open(stdin,QIODevice::ReadOnly));
    CHECK(input.readAll().contains("magic_draft=true"));
    auto endpoint=QRegularExpression("ghostcut-dev-[0-9a-f]{32}").match(args.join(' ')).captured();
    CHECK(!endpoint.isEmpty());
    CHECK(args.contains("--strict-mcp-config") || args.contains("--ignore-user-config"));
    Client c;
    CHECK(c.start(qEnvironmentVariable("GC_TEST_BRIDGE"),endpoint) && c.initialize());
    CHECK(c.call("get_project").toObject()["magic_draft"]==true);
    CHECK(c.rpc("tools/call",{{"name","save_project"}}).contains("error"));
    CHECK(c.call("add_title",{{"text","Edited on the draft"},{"start",0},{"duration",.4}}).isObject());
    CHECK(c.call("set_marker",{{"time",.2}}).isObject());
    puts("{\"type\":\"result\",\"result\":\"Two edits\"}");
    return 0;
}

int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    if (argc==1) {
        QFile log(qEnvironmentVariable("GC_TEST_OPEN_LOG"));
        CHECK(log.open(QIODevice::WriteOnly|QIODevice::Append));
        log.write("opened\n");
        return 0;
    }
    if (argc>2) return runner(app.arguments());
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    auto home=tmp.filePath("演示 工程");
    auto bridge=app.arguments().at(1),log=tmp.filePath("launch.log");
    qputenv("GC_TEST_OPEN_LOG",log.toUtf8());
    qputenv("GC_TEST_BRIDGE",bridge.toUtf8());
    Workspace w(home);
    QSettings(home+"/preferences.ini",QSettings::IniFormat).setValue("tab","local");
    auto m=w.magic();
    CHECK(m->lastTab()=="claude");
    m->setLastTab("deepseek");
    m->setLastTab("local");
    CHECK(m->lastTab()=="deepseek");
    auto binary=QUrl::fromLocalFile(app.applicationFilePath());
    auto ready=[&]{
        if (!QTest::qWaitFor([&]{return m->stage()=="review" || m->stage()=="error";},15000) ||
            m->stage()!="review") {qWarning()<<m->stage()<<m->status();return false;}
        return !m->preview().isEmpty() && QFileInfo(m->preview().toLocalFile()).size()>0;
    };
    CHECK(magic::antigravityLink("C++ & 中文 #1").toEncoded().contains("C%2B%2B%20%26%20"));
    for (QString key:{"claude","codex","antigravity","deepseek","gemini"}) {
        auto path=m->path(key);
        CHECK(path.startsWith(home));
        CHECK(QDir().mkpath(QFileInfo(path).absolutePath()));
        QFile file(path);
        CHECK(file.open(QIODevice::WriteOnly));
        file.write(key=="codex"?"# keep\n[mcp_servers.other]\ncommand='other'\n":key=="deepseek"?
                   "# keep\n- insert: []\n":"{\"keep\":true,\"mcpServers\":{\"other\":{\"command\":\"other\"}}}");
        file.close();
        CHECK(m->setup(key,true).isEmpty());
        auto data=readFile(path);
        CHECK(data.contains("keep") && data.contains("ghostcut-dev"));
        CHECK(m->setup(key,true).isEmpty() && readFile(path)==data);
        CHECK(m->setup(key,false).isEmpty());
        CHECK(readFile(path).contains("keep") && !readFile(path).contains("ghostcut-dev"));
        CHECK(m->chooseApp(key,binary).isEmpty());
    }
    auto conflict=tmp.filePath("conflict.json");
    QFile f(conflict);
    CHECK(f.open(QIODevice::WriteOnly));f.write("{\"mcpServers\":{\"ghostcut-dev\":{\"command\":\"mine\"}}}");f.close();
    CHECK(!magic::mergeConfig(conflict,"claude","{\"mcpServers\":{\"ghostcut-dev\":{\"command\":\"other\"}}}",true).isEmpty());
    CHECK(readFile(conflict).contains("mine"));
    for (QString key:{"claude","codex"}) {
        CHECK(m->setup(key,true).isEmpty());
        CHECK(m->start(key,"制作字幕","Default","Default").isEmpty());
        CHECK(ready() && w.editor()->duration()==0 && w.editor()->markers().isEmpty());
        m->apply();
        CHECK(m->stage()=="done" && w.editor()->duration()==12 && w.editor()->markers().size()==1);
        m->undo();
        CHECK(!w.editor()->duration() && w.editor()->markers().isEmpty() && !w.editor()->canUndo());
    }
    CHECK(m->history().size()==1);
    auto saved=tmp.filePath("History.ghostcut");
    CHECK(w.save(QUrl::fromLocalFile(saved)));
    {
        Workspace fresh(tmp.filePath("second"));
        CHECK(fresh.open(QUrl::fromLocalFile(saved)));
        CHECK(fresh.magic()->history()==QStringList{"制作字幕"});
    }
    Client independent;
    CHECK(independent.start(bridge,endpoint(w.agents(),"claude")) && independent.initialize());
    CHECK(independent.call("get_project").isObject());
    CHECK(independent.call("magic_draft",{{"action","start"}}).toObject()["magic_draft"]==true);
    CHECK(independent.call("get_project").toObject()["magic_draft"]==true);
    CHECK(independent.call("magic_draft",{{"action","status"}}).toObject()["stage"]=="editing");
    m->discard();
    int launches=0;
    QGuiApplication::clipboard()->setText("keep clipboard");
    for (QString key:{"gemini","antigravity","deepseek"}) {
        CHECK(m->openApp(key).isEmpty());
        ++launches;
        CHECK(QTest::qWaitFor([&]{return readFile(log).count("opened")==launches;},5000));
        CHECK(m->stage()=="idle" && QGuiApplication::clipboard()->text()=="keep clipboard");
    }
    for (QString key:{"gemini","antigravity","deepseek"}) {
        CHECK(m->setup(key,true).isEmpty());
        Client desktop;
        CHECK(desktop.start(bridge,endpoint(w.agents(),key)) && desktop.initialize());
        CHECK(desktop.call("get_project").isObject());
        CHECK(m->start(key,"Create a title @playhead","Default","Default").isEmpty());
        ++launches;
        CHECK(QTest::qWaitFor([&]{return readFile(log).count("opened")==launches;},5000));
        CHECK(m->canCopyRequest());
        auto sent=QGuiApplication::clipboard()->text();
        CHECK(sent.contains("magic_draft=true"));
        m->finishExternal();
        CHECK(m->stage()=="external");
        QGuiApplication::clipboard()->setText("changed");
        m->copyRequest();
        CHECK(QGuiApplication::clipboard()->text()==sent);
        CHECK(desktop.call("get_project").toObject()["magic_draft"]==true);
        CHECK(desktop.call("magic_draft",{{"action","review"}},true).isString());
        CHECK(desktop.rpc("tools/call",{{"name","workspace_action"},{"arguments",Obj{{"action","new"}}}}).contains("error"));
        CHECK(desktop.call("add_title",{{"text",key},{"duration",.5}}).isObject());
        CHECK(independent.call("get_project").toObject()["clips"].toArray().empty());
        if (key=="deepseek") m->finishExternal();
        else CHECK(desktop.call("magic_draft",{{"action","review"}}).toObject()["stage"]=="review_requested");
        CHECK(ready());
        CHECK(desktop.rpc("tools/call",{{"name","get_project"}}).contains("error"));
        if (key=="gemini") {
            m->apply();CHECK(w.editor()->duration()==15);m->undo();
        } else m->discard();
        CHECK(!w.editor()->duration());
        CHECK(!m->canCopyRequest());
        CHECK(desktop.call("add_title",{{"text","late"}},true).isString());
    }
    CHECK(m->start("gemini","try again","Default","Default").isEmpty());
    w.editor()->addTitle(0);
    CHECK(m->stage()=="error" && w.editor()->duration()>0);
    m->discard();
    CHECK(m->start("claude","cancel","Default","Default").isEmpty());
    w.newTab();
    CHECK(m->stage()=="idle" && m->history().isEmpty() && !w.editor()->duration());
    CHECK(!m->start("local","","Default","Default").isEmpty());
    CHECK(!m->startConnected("local").isEmpty());
    CHECK(!m->setup("local",true).isEmpty());
    CHECK(m->stage()=="idle" && !w.editor()->duration());
    return 0;
}
