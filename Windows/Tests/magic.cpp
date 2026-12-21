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
    const auto prompt=input.readAll();
    auto endpoint=QRegularExpression("ghostcut-dev-[0-9a-f]{32}").match(args.join(' ')).captured();
    CHECK(!endpoint.isEmpty());
    CHECK(args.contains("--strict-mcp-config") || args.contains("--ignore-user-config"));
    Client c;
    CHECK(c.start(qEnvironmentVariable("GC_TEST_BRIDGE"),endpoint) && c.initialize());
    if (prompt.contains("smart_stabilize=true")) {
        auto proj=c.call("get_project").toObject();
        CHECK(proj["magic_draft"]==true);
        auto clips=proj["clips"].toArray();
        CHECK(!clips.isEmpty());
        Arr recs;
        QString seenAsset;
        for (auto entry:clips) {
            auto clipObj=entry.toObject();
            if (clipObj["kind"].toString()!="video") continue;
            auto clipId=clipObj["id"].toString();
            auto assetId=clipObj["asset_id"].toString();
            CHECK(!clipId.isEmpty() && !assetId.isEmpty());
            auto stab=c.call("get_stabilization",{{"clip_ids",Arr{clipId}}}).toObject()[clipId].toObject();
            auto prof=stab["motion_profile"].toObject();
            CHECK(stab["analyzed"]==true && prof["frames"].toInt()>5 && prof["jitter_rms"].toDouble()>0);
            if (seenAsset.isEmpty()) {
                seenAsset=assetId;
                auto sheet=c.image("look_at_media",{{"asset_id",assetId},{"times",Arr{0.15,0.45,0.75,1.05}}});
                CHECK(!sheet.isNull() && sheet.width()>64);
            }
            recs.append(Obj{{"clip_id",clipId},{"mode","Similarity"},{"camera_lock",false},{"zoom",true},
                {"optimize_path",true},{"smooth",0.54},{"strength",0.92},
                {"keyframes",Arr{}},{"reason","Handheld shot tuned within unified Zoom."}});
        }
        CHECK(!recs.isEmpty());
        auto jsonStr=QString::fromUtf8(QJsonDocument(Obj{{"clips",recs}}).toJson(QJsonDocument::Compact));
        Obj out{{"type","result"},{"result",jsonStr}};
        puts(QJsonDocument(out).toJson(QJsonDocument::Compact).constData());
        return 0;
    }
    CHECK(prompt.contains("magic_draft=true"));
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
    auto home=tmp.filePath("演示's 工程");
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
        const QByteArray initial=key=="codex"
            ?QByteArray("\xEF\xBB\xBF# keep\r\n[mcp_servers.other]\r\ncommand='other'\r\n")
            :key=="deepseek"
            ?QByteArray("\xEF\xBB\xBF# keep\r\n- insert: []\r\n")
            :QByteArray("\xEF\xBB\xBF{\"keep\":true,\"mcpServers\":{\"other\":{\"command\":\"other\"}}}");
        file.write(initial);
        file.close();
        CHECK(m->setup(key,true).isEmpty());
        const auto backup=path+".before-ghostcut-dev";
        CHECK(readFile(backup)==initial);
        auto data=readFile(path);
        CHECK(data.contains("keep") && data.contains("ghostcut-dev"));
        if (key=="codex") CHECK(data.contains("startup_timeout_sec = 30") && data.contains("tool_timeout_sec = 300") && data.contains("\r\n"));
        if (key=="deepseek") CHECK(data.contains("\r\n"));
        CHECK(m->setup(key,true).isEmpty() && readFile(path)==data);
        CHECK(readFile(backup)==initial);
        // Simulate GhostCut Dev moving directories or upgrading an older managed block with the same endpoint token.
        const auto token=endpoint(w.agents(),key);
        CHECK(!token.isEmpty());
        QFile moved(path);
        CHECK(moved.open(QIODevice::WriteOnly|QIODevice::Truncate));
        if (key=="codex") moved.write("# keep\r\n[mcp_servers.ghostcut-dev]\r\ncommand = \"C:\\\\Old\\\\ghostcut-mcp.exe\"\r\nargs = [\""+token.toUtf8()+"\"]\r\n");
        else if (key=="deepseek") moved.write("# keep\r\n- insert:\r\n    - id: mcp-server-ghostcut-dev\r\n      name: '@deepseek-ai/dsh-mcp-manager/server'\r\n      config:\r\n        serverName: ghostcut-dev\r\n        transport: stdio\r\n        command: 'C:\\Old\\ghostcut-mcp.exe'\r\n        args:\r\n          - '"+token.toUtf8()+"'\r\n");
        else moved.write("{\"keep\":true,\"mcpServers\":{\"ghostcut-dev\":{\"command\":\"C:\\\\Old\\\\ghostcut-mcp.exe\",\"args\":[\""+token.toUtf8()+"\"]}}}");
        moved.close();
        CHECK(m->setup(key,true).isEmpty());
        CHECK(!readFile(path).contains("Old") && readFile(path).contains(token.toUtf8()));
        if (key=="codex") CHECK(readFile(path).contains("tool_timeout_sec = 300") && readFile(path).contains("\r\n"));
        CHECK(m->setup(key,false).isEmpty());
        CHECK(readFile(path).contains("keep") && !readFile(path).contains("ghostcut-dev"));
        CHECK(m->chooseApp(key,binary).isEmpty());
    }
    auto conflict=tmp.filePath("conflict.json");
    QFile f(conflict);
    CHECK(f.open(QIODevice::WriteOnly));f.write("{\"mcpServers\":{\"ghostcut-dev\":{\"command\":\"mine\",\"args\":[\"foreign\"]}}}");f.close();
    CHECK(!magic::mergeConfig(conflict,"claude","{\"mcpServers\":{\"ghostcut-dev\":{\"command\":\"other\",\"args\":[\"ghostcut-dev-0123456789abcdef0123456789abcdef\"]}}}",true).isEmpty());
    CHECK(readFile(conflict).contains("mine"));
    auto conflictToml=tmp.filePath("conflict.toml");
    QFile ft(conflictToml);
    CHECK(ft.open(QIODevice::WriteOnly));ft.write("[mcp_servers.ghostcut-dev]\ncommand = \"mine\"\nargs = [\"foreign\"]\n");ft.close();
    CHECK(!magic::mergeConfig(conflictToml,"codex","[mcp_servers.ghostcut-dev]\ncommand = \"other\"\nargs = [\"ghostcut-dev-0123456789abcdef0123456789abcdef\"]\n",true).isEmpty());
    CHECK(readFile(conflictToml).contains("mine"));
    auto conflictYaml=tmp.filePath("conflict.yml");
    QFile fy(conflictYaml);
    CHECK(fy.open(QIODevice::WriteOnly));fy.write("- insert:\n    - id: mcp-server-ghostcut-dev\n      config:\n        serverName: ghostcut-dev\n        command: 'mine'\n");fy.close();
    CHECK(!magic::mergeConfig(conflictYaml,"deepseek","- insert:\n    - id: mcp-server-ghostcut-dev\n      name: '@deepseek-ai/dsh-mcp-manager/server'\n      config:\n        serverName: ghostcut-dev\n        transport: stdio\n        command: 'other'\n        args:\n          - 'ghostcut-dev-0123456789abcdef0123456789abcdef'\n",true).isEmpty());
    CHECK(readFile(conflictYaml).contains("mine"));
    auto corruptJson=tmp.filePath("corrupt.json");
    QFile fc(corruptJson);
    CHECK(fc.open(QIODevice::WriteOnly));fc.write("{not valid json");fc.close();
    CHECK(!magic::mergeConfig(corruptJson,"antigravity","{\"mcpServers\":{\"ghostcut-dev\":{\"command\":\"other\",\"args\":[\"ghostcut-dev-0123456789abcdef0123456789abcdef\"]}}}",true).isEmpty());
    auto nulToml=tmp.filePath("nul.toml");
    QFile fn(nulToml);
    CHECK(fn.open(QIODevice::WriteOnly));fn.write(QByteArray("abc\0def",7));fn.close();
    CHECK(!magic::mergeConfig(nulToml,"codex","[mcp_servers.ghostcut-dev]\ncommand = \"other\"\nargs = [\"ghostcut-dev-0123456789abcdef0123456789abcdef\"]\n",true).isEmpty());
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
        if (key=="antigravity") {
            // A second concurrent session on the same profile must not hijack or contaminate the active draft.
            Client intruder;
            CHECK(intruder.start(bridge,endpoint(w.agents(),key)));
            CHECK(intruder.rpc("initialize",{{"protocolVersion","2025-03-26"}})["error"].toObject()["code"]==-32002);
        }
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

    // End-to-end Smart Stabilization verification (3 unified Zoom tiers, multi-clip unified Zoom, CLI runners & external handoff).
    for (QString key:{"claude","codex","antigravity","deepseek","gemini"}) CHECK(m->setup(key,false).isEmpty());
    CHECK(m->connectedClient().isEmpty());
    CHECK(m->smartZoomTier()==116);
    CHECK(m->smartStabilize()=="unconnected");
    auto shaky=tmp.filePath("shaky.mp4");
    {
        QProcess ff;
        ff.start(media::tool("ffmpeg"),{"-v","error","-f","lavfi",
            "-i","testsrc2=size=384x232:rate=30:duration=2.4,trim=end_frame=1,loop=loop=71:size=1:start=0,setpts=N/30/TB",
            "-vf","crop=320:180:32+8*sin(1.57*n):26+6*cos(1.57*n)","-c:v","libx264",shaky});
        CHECK(ff.waitForFinished(30000) && ff.exitCode()==0);
    }
    auto* ed=w.editor();
    ed->frameSize(320,180);
    ed->importFiles({QUrl::fromLocalFile(shaky)});
    CHECK(QTest::qWaitFor([&]{return !ed->importing();},15000));
    CHECK(ed->add(0,0,1,0));
    // Split into two timeline clips and multi-select both to verify unified Zoom across split cuts:
    int firstId=ed->clips().first().toMap()["id"].toInt();
    ed->cut(firstId,28);
    CHECK(ed->clips().size()==2);
    int secondId=ed->clips().at(1).toMap()["id"].toInt();
    ed->select(firstId,false);
    ed->select(secondId,true);

    // 1. Balanced 116% tier + Claude CLI smart stabilization from unanalyzed split clips:
    m->setLastTab("claude");
    CHECK(m->setup("claude",true).isEmpty());
    CHECK(m->connectedClientName()=="Claude");
    CHECK(m->smartStabilize().isEmpty());
    CHECK(QTest::qWaitFor([&]{return !m->smartRunning();},45000));
    if (!m->smartError().isEmpty()) qCritical()<<"smartError:"<<m->smartError()<<ed->analysis();
    CHECK(m->smartError().isEmpty());
    CHECK(m->smartNote().contains("Claude (Balanced): Handheld shot tuned within unified Zoom."));
    for (auto entry:ed->clips()) {
        auto stabMap=entry.toMap()["stabilization"].toMap();
        auto stabOpts=stabMap["settings"].toMap();
        CHECK(stabMap["covers"].toBool());
        CHECK(qAbs(stabMap["zoom"].toDouble()-1.16)<1e-6);
        CHECK(stabOpts["mode"].toString()=="Similarity");
        CHECK(qAbs(stabOpts["croppingRatio"].toDouble()-(1.0-1.0/1.16))<1e-6);
        CHECK(qAbs(stabOpts["smooth"].toDouble()-0.54)<1e-6);
        CHECK(qAbs(stabOpts["strength"].toDouble()-0.92)<1e-6);
    }

    // 2. Strong 128% tier + Codex CLI reusing cached motion immediately across both split clips:
    CHECK(m->setup("claude",false).isEmpty());
    m->setSmartZoomTier(128);
    CHECK(m->smartZoomTier()==128);
    m->setLastTab("codex");
    CHECK(m->setup("codex",true).isEmpty());
    CHECK(m->connectedClientName()=="ChatGPT");
    CHECK(m->smartStabilize().isEmpty());
    CHECK(QTest::qWaitFor([&]{return !m->smartRunning();},30000));
    CHECK(m->smartError().isEmpty() && m->smartNote().startsWith("ChatGPT (Strong): "));
    for (auto entry:ed->clips()) {
        CHECK(qAbs(entry.toMap()["stabilization"].toMap()["zoom"].toDouble()-1.28)<1e-6);
    }
    // Single undo step reverts both clips cleanly back to the 116% tier:
    ed->action("Undo",0);
    for (auto entry:ed->clips()) {
        CHECK(qAbs(entry.toMap()["stabilization"].toMap()["zoom"].toDouble()-1.16)<1e-6);
    }

    // 3. Light 108% tier + External desktop MCP client handoff (Antigravity):
    CHECK(m->setup("codex",false).isEmpty());
    m->setSmartZoomTier(108);
    CHECK(m->smartZoomTier()==108);
    m->setLastTab("antigravity");
    CHECK(m->setup("antigravity",true).isEmpty());
    int beforeLaunches=readFile(log).count("opened");
    CHECK(m->smartStabilize().isEmpty());
    CHECK(!m->smartRunning() && m->smartError().isEmpty());
    CHECK(QTest::qWaitFor([&]{return readFile(log).count("opened")==beforeLaunches+1;},5000));
    CHECK(QGuiApplication::clipboard()->text().contains("108% Zoom") &&
          QGuiApplication::clipboard()->text().contains("motion_profile:") &&
          QGuiApplication::clipboard()->text().contains("look_at_media"));
    CHECK(m->smartNote().contains("Antigravity (Light)"));
    return 0;
}
