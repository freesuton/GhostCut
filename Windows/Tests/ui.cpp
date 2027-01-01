#include "FrameView.h"
#include "Workspace.h"
#include <QGuiApplication>
#include <QLocalSocket>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QInputMethodEvent>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQuickItem>
#include <QTest>
#include <QMediaPlayer>
#include <QVideoSink>
#include <QVideoFrame>
#include <iostream>

#define CHECK(x) do { if (!(x)) { qCritical() << __LINE__ << "failed" << #x; return 1; } } while(false)

QQuickItem* item(QQuickItem* parent, const QString& name) {
    if (parent->objectName()==name) return parent;
    for (auto child : parent->childItems())
        if (auto found=item(child,name)) return found;
    return nullptr;
}

static int testLayout(const QString& home) {
    CHECK(WindowLayout::fitted(QRect(1450,925,1200,760),QRect(-1440,0,1440,900),{1024,680})==QRect(-1200,140,1200,760));
    CHECK(WindowLayout::fitted(QRect(-120,-310,1920,1080),QRect(0,0,1366,768),{1024,680})==QRect(0,0,1366,768));
    {
        WindowLayout regular(home,false),dev(home,true);
        regular.write("test",true);
        CHECK(!dev.read("test",false).toBool());
    }
    int width=0,right=0,height=0;
    QPoint position;
    for (int launch=0;launch<2;++launch) {
        Workspace workspace(home);
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextObject(&workspace);
        engine.rootContext()->setContextProperty("workspace",&workspace);
        engine.load(QUrl("qrc:/UI/Main.qml"));
        CHECK(!engine.rootObjects().isEmpty());
        auto* w=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        CHECK(w && w->isVisible());
        QTest::qWait(250);
        auto find=[&](QString name){return item(w->contentItem(),name);};
        auto* library=find("library");
        auto* inspector=find("inspector");
        auto* timeline=find("timeline");
        auto* header=find("sectionFrame");
        CHECK(library && inspector && timeline && header);
        if (!launch) {
            w->resize(1250,790);
            w->setFramePosition({46,52});
            QTest::qWait(100);
            position=w->framePosition();
            auto drag=[&](QPoint from,QPoint delta) {
                QTest::mouseMove(w,from);
                QTest::mousePress(w,Qt::LeftButton,Qt::NoModifier,from);
                QTest::mouseMove(w,from+delta/2,30);
                QTest::mouseMove(w,from+delta,30);
                QTest::mouseRelease(w,Qt::LeftButton,Qt::NoModifier,from+delta);
                QTest::qWait(80);
            };
            drag(library->mapToScene({library->width()+1,100}).toPoint(),{48,0});
            drag(inspector->mapToScene({-1,100}).toPoint(),{-40,0});
            drag(timeline->mapToScene({400,-1}).toPoint(),{0,40});
            QTest::mouseClick(w,Qt::LeftButton,Qt::NoModifier,header->mapToScene(header->boundingRect().center()).toPoint());
            QTest::qWait(80);
            width=library->width();right=inspector->width();height=timeline->height();
            qInfo()<<"After dragging"<<width<<right<<height<<position;
            CHECK(width>252 && right>320 && height<360);
            CHECK(!header->parentItem()->property("expanded").toBool());
            workspace.newTab();
            CHECK(w->framePosition()==position);
            QTest::qWait(300);
        } else {
            qInfo()<<"Restored"<<library->width()<<inspector->width()<<timeline->height()<<w->framePosition();
            CHECK(w->size()==QSize(1250,790) && w->framePosition()==position);
            CHECK(library->width()==width && inspector->width()==right && timeline->height()==height);
            CHECK(!header->parentItem()->property("expanded").toBool());
        }
    }
    return 0;
}

int main(int argc,char**argv) {
    QGuiApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    QQuickStyle::setStyle("Basic");
    qmlRegisterType<FrameView>("GhostCut",1,0,"FrameView");
    QTemporaryDir dir;
    CHECK(dir.isValid());
    if (app.arguments().contains("--layout")) return testLayout(dir.path());
    Workspace workspace(dir.filePath("workspace"));
    Editor& editor=*workspace.editor();
    auto input=dir.filePath("Sunrise.mp4");
    CHECK(QProcess::execute(media::tool("ffmpeg"),{"-nostdin","-loglevel","error","-f","lavfi","-i",
        "testsrc2=s=480x270:r=30:d=6","-f","lavfi","-i","sine=frequency=330:duration=6","-c:v","libx264",input})==0);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextObject(&workspace);
    engine.rootContext()->setContextProperty("workspace",&workspace);
    bool qmlWarning=false;
    QObject::connect(&engine,&QQmlApplicationEngine::warnings,[&](const QList<QQmlError>&){qmlWarning=true;});
    engine.load(QUrl("qrc:/UI/Main.qml"));
    CHECK(!engine.rootObjects().isEmpty());
    auto window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
    CHECK(window);
    QTest::qWait(200);
    auto find=[&](const QString& name){return item(window->contentItem(),name);};
    auto pressAgentControl=[&](QString name) {
        auto* control=find(name);
        if (!control || !control->isVisible()) return false;
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,control->mapToScene(control->boundingRect().center()).toPoint());
        QTest::qWait(100);
        return true;
    };
    CHECK(pressAgentControl("projectAgentsButton"));
    CHECK(pressAgentControl("agentStop0"));
    CHECK(workspace.agents()->projects()[0].toMap()["agent_writes_stopped"].toBool());
    CHECK(find("agentStop0")->property("text")=="Resume");
    CHECK(find("agentBadge0")->property("text")=="Stopped");
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".agents.png"));
    CHECK(pressAgentControl("agentStop0"));
    CHECK(!workspace.agents()->projects()[0].toMap()["agent_writes_stopped"].toBool());
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(100);
    auto magic=find("magicButton");
    CHECK(magic);
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,magic->mapToScene(magic->boundingRect().center()).toPoint());
    CHECK(QTest::qWaitFor([&]{return find("providerdeepseek")!=nullptr;},1500));
    auto* panel=window->findChild<QObject*>("magicPanel");
    CHECK(panel && panel->property("width").toInt()==380);
    CHECK(!find("providerlocal"));
    for (auto provider:{"claude","codex","gemini","antigravity","deepseek"})
        CHECK(find("provider"+QString(provider)) && find("provider"+QString(provider))->height()==26);
    CHECK(find("providerclaude")->y()==find("providercodex")->y());
    CHECK(find("providergemini")->y()>find("providerclaude")->y());
    CHECK(qAbs(find("providergemini")->width()-find("providerantigravity")->width())<=2);
    CHECK(qAbs(find("providerdeepseek")->width()-find("providerantigravity")->width())<=2);
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".magic.png"));
    auto* gemini=find("providergemini");
    CHECK(gemini);
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,gemini->mapToScene(gemini->boundingRect().center()).toPoint());
    CHECK(find("toggleAgent") && find("toggleAgent")->property("text")=="Connect Gemini");
    auto* toggle=find("toggleAgent");
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,toggle->mapToScene(toggle->boundingRect().center()).toPoint());
    QTest::qWait(100);
    auto* request=find("magicRequest");
    CHECK(request && request->isVisible() && find("magicSubmit")->property("text")=="Open Gemini");
    CHECK(QFileInfo::exists(workspace.magic()->path("gemini")));
    request->setProperty("text","剪辑 @playhead");
    CHECK(find("magicSubmit")->property("text")=="Start draft");
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".prompt.png"));
    auto config=QJsonDocument::fromJson(workspace.agents()->config("gemini").toUtf8()).object();
    auto server=config["mcpServers"].toObject()["ghostcut-dev"].toObject();
    CHECK(server.contains("args"));
    QLocalSocket socket;
    socket.connectToServer(server["args"].toArray().first().toString());
    CHECK(socket.waitForConnected(1500));
    socket.write(R"({"jsonrpc":"2.0","id":1,"method":"initialize"}
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"get_project"}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"playback","arguments":{"action":"seek","time":0}}}
)");
    CHECK(QTest::qWaitFor([&]{return find("agentCursor0")!=nullptr;},2000));
    socket.write(R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"set_editor_view","arguments":{"zoom":137,"snap":false}}}
{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"get_editor_view"}}
)");
    CHECK(QTest::qWaitFor([&]{return window->property("zoom").toInt()==137 && socket.bytesAvailable()>0;},2500));
    QByteArray replies;
    CHECK(QTest::qWaitFor([&]{replies+=socket.readAll();return replies.contains("\"id\":5");},2000));
    bool readView=false;
    for (auto line:replies.split('\n')) {
        auto packet=QJsonDocument::fromJson(line).object();
        if (packet["id"]!=5) continue;
        auto item=packet["result"].toObject()["content"].toArray().at(0).toObject();
        auto view=QJsonDocument::fromJson(item["text"].toString().toUtf8()).object();
        readView=view["preview"].toObject()["direct"].isBool() &&
                 view["preview"].toObject()["gpu_scene"].isBool() && view["zoom"]==137 && view["snap"]==false && !view["shortcuts"].toObject().empty();
    }
    CHECK(readView);
    socket.write(R"({"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"set_shortcut","arguments":{"action":"split","shortcut":"F8"}}}
)");
    CHECK(QTest::qWaitFor([&]{return workspace.shortcuts().value("split").toStringList()==QStringList{"F8"};},2000));
    socket.write(R"({"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"set_shortcut","arguments":{"action":"addDissolve","shortcut":"F9"}}}
)");
    CHECK(QTest::qWaitFor([&]{return workspace.shortcuts().value("addDissolve").toStringList()==QStringList{"F9"};},2000));
    socket.write(R"({"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"set_shortcut","arguments":{"action":"all","shortcut":"default"}}}
)");
    CHECK(QTest::qWaitFor([&]{return workspace.shortcuts().isEmpty();},2000));
    socket.write(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"set_editor_view","arguments":{"zoom":100,"snap":true}}}
)");
    CHECK(QTest::qWaitFor([&]{return window->property("zoom").toInt()==100;},2000));
    QTest::qWait(100);
    CHECK(workspace.agents()->disable("gemini").isEmpty());
    CHECK(QTest::qWaitFor([&]{return !find("agentCursor0");},1500));
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(100);
    CHECK(find("library")->width()==252 && find("inspector")->width()==320);
    CHECK(find("transport")->height()==76 && find("trackHeaders")->width()==176);
    CHECK(find("timelineToolbar")->height()==44 && editor.tracks().size()==4);
    CHECK(!window->property("skim").toBool() && window->property("snap").toBool());
    CHECK(find("modeStrip") && find("modeSnap") && find("modeSticky") && find("modeSkim") && find("modeAudio"));
    CHECK(find("clipMenuButton") && find("markMenuButton") && find("viewMenuButton"));
    // Virtual folders in Media list: header button, create dialog, open/back navigation, undo cleanup.
    auto* newFolderBtn=find("newFolderButton");
    CHECK(newFolderBtn && newFolderBtn->isVisible() && newFolderBtn->isEnabled());
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,newFolderBtn->mapToScene(newFolderBtn->boundingRect().center()).toPoint());
    QTest::qWait(100);
    auto* folderDlg=window->findChild<QObject*>("folderNameDialog");
    auto* folderField=find("folderNameField");
    CHECK(folderDlg && folderDlg->property("visible").toBool() && folderField && folderField->property("text").toString()=="Untitled Folder");
    folderField->setProperty("text","B-Roll");
    QMetaObject::invokeMethod(folderDlg,"accept");
    QTest::qWait(100);
    CHECK(editor.virtualFolders().size()==1 && editor.virtualFolders().first().toMap()["name"].toString()=="B-Roll");
    auto* folderCard=find("folder0");
    CHECK(folderCard && folderCard->isVisible());
    const auto binPath=editor.virtualFolders().first().toMap()["path"].toString();
    QMetaObject::invokeMethod(window,"browse",Q_ARG(QVariant,binPath));
    QTest::qWait(80);
    CHECK(window->property("folder").toString()==binPath);
    auto* backBtn=find("mediaBackButton");
    CHECK(backBtn && backBtn->isVisible());
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,backBtn->mapToScene(backBtn->boundingRect().center()).toPoint());
    QTest::qWait(80);
    CHECK(window->property("folder").toString().isEmpty());
    editor.action("Undo",0);
    QTest::qWait(80);
    CHECK(editor.virtualFolders().isEmpty());
    editor.importFiles({QUrl::fromLocalFile(input)});
    CHECK(QTest::qWaitFor([&]{return editor.assets().size()==1;},5000));
    QTest::qWait(120);
    auto* match=window->findChild<QObject*>("matchSequence");
    CHECK(match && match->property("visible").toBool());
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(140);
    CHECK(editor.matchPending()<0);
    // Drag media card directly into a virtual folder, verify it moves inside, then drag back out via header & clean up.
    {
        const auto binPath=editor.createFolder("DragTarget");
        QTest::qWait(100);
        auto* fCard=find("folder0");
        auto* mCard=find("card0");
        CHECK(fCard && mCard);
        auto fromPt=mCard->mapToScene(QPointF(mCard->width()/2,mCard->height()/2)).toPoint();
        auto toPt=fCard->mapToScene(QPointF(fCard->width()/2,fCard->height()/2)).toPoint();
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,fromPt);
        for (int i=1;i<=8;++i) QTest::mouseMove(window,fromPt+(toPt-fromPt)*i/8,15);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,toPt);
        CHECK(QTest::qWaitFor([&]{return editor.folderFor(0)==binPath;},2000));
        // Open folder and drag media back onto the Back header to return to top-level Media.
        QMetaObject::invokeMethod(window,"browse",Q_ARG(QVariant,binPath));
        QTest::qWait(100);
        auto* innerCard=find("card0");
        auto* backBtn=find("mediaBackButton");
        CHECK(innerCard && backBtn);
        auto innerPt=innerCard->mapToScene(QPointF(innerCard->width()/2,innerCard->height()/2)).toPoint();
        auto hdrPt=backBtn->mapToScene(QPointF(backBtn->width()/2,backBtn->height()/2)).toPoint();
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,innerPt);
        for (int i=1;i<=8;++i) QTest::mouseMove(window,innerPt+(hdrPt-innerPt)*i/8,15);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,hdrPt);
        CHECK(QTest::qWaitFor([&]{return editor.folderFor(0).isEmpty();},2000));
        QMetaObject::invokeMethod(window,"browse",Q_ARG(QVariant,QString()));
        editor.removeMedia(-1,binPath);
        QTest::qWait(100);
        CHECK(editor.virtualFolders().isEmpty() && editor.folderFor(0).isEmpty());
    }
    auto* card=item(window->contentItem(),"card0");
    CHECK(card);
    auto pos=card->mapToScene(QPointF(card->width()-10,10)).toPoint();
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,pos);
    CHECK(window->property("sourceMode").toBool() && !editor.duration());
    QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,pos);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,pos);
    CHECK(editor.duration()==180);
    auto* player=window->findChild<QMediaPlayer*>("previewPlayer");
    CHECK(player);
    CHECK(player->source()==QUrl::fromLocalFile(input));
    CHECK(QTest::qWaitFor([&]{return player->isSeekable() && !editor.preparing();},15000));
    QTest::qWait(250);
    QTest::keyClick(window,Qt::Key_Space);
    CHECK(QTest::qWaitFor([&]{return window->property("frame").toInt()>2;},3000));
    QTest::keyClick(window,Qt::Key_Space);
    QTest::qWait(100);
    auto surface=find("sequenceSurface");
    CHECK(surface);
    editor.select(editor.clips().first().toMap()["id"].toInt(),false);
    editor.applyTransform({{"scale",1.25}});
    CHECK(player->source()==QUrl::fromLocalFile(input));
    CHECK(qAbs(surface->scale()-1.25)<.001);
    editor.action("Undo",0);
    CHECK(qAbs(surface->scale()-1.)<.001);
    auto clip=item(window->contentItem(),"clip0");
    CHECK(clip);
    auto mid=clip->mapToScene(QPointF(clip->width()/2,20)).toPoint();
    auto drag=[&](QPoint from,QPoint to){
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,from);
        for (int i=1;i<=8;++i) QTest::mouseMove(window,from+(to-from)*i/8,15);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,to);
        QTest::qWait(100);
    };
    drag(mid,mid+QPoint(60,0));
    CHECK(editor.clips()[0].toMap()["start"].toInt()>18);
    CHECK(find("stabilizeTabAI") && find("stabilizeTabManual") && find("stabilizeTabAI")->isVisible());
    CHECK(find("stabilizeTabAI")->x() < find("stabilizeTabManual")->x());
    CHECK(find("smartStabilize") && find("smartStabilize")->isVisible());
    CHECK(find("smartZoom108") && find("smartZoom116") && find("smartZoom128"));
    CHECK(!find("stabilize")->isVisible());
    QMetaObject::invokeMethod(find("stabilizeTabManual"),"clicked");
    QTest::qWait(60);
    CHECK(find("stabilize") && find("stabilize")->isVisible());
    CHECK(!find("smartStabilize")->isVisible());
    QMetaObject::invokeMethod(find("stabilizeTabAI"),"clicked");
    QTest::qWait(60);
    CHECK(find("smartStabilize")->isVisible());
    // Audio Separation was removed from Inspector and kept strictly on right-clicking an audio clip.
    CHECK(!find("separate_voice"));
    if(editor.analysis()["sound"].toBool()){
        auto* clipMenu=window->findChild<QObject*>("clipContextMenu");
        auto* sepMenu=window->findChild<QObject*>("separateMenu");
        CHECK(clipMenu && sepMenu);
        // Right-clicking a video clip must NOT expose Audio Separation.
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,clip->mapToScene(QPointF(clip->width()/2,20)).toPoint());
        QTest::qWait(80);
        CHECK(!clipMenu->property("sepShown").toBool());
        QTest::keyClick(window,Qt::Key_Escape);
        QTest::qWait(80);
        // Right-clicking the linked audio clip MUST expose Audio Separation.
        auto audioClip=item(window->contentItem(),"clip1");
        CHECK(audioClip);
        QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,audioClip->mapToScene(QPointF(audioClip->width()/2,20)).toPoint());
        QTest::qWait(80);
        CHECK(clipMenu->property("sepShown").toBool());
        auto* sepVoice=sepMenu->findChild<QObject*>("separate_voice");
        auto* sepBg=sepMenu->findChild<QObject*>("separate_background");
        auto* sepOrig=sepMenu->findChild<QObject*>("separate_original");
        CHECK(sepVoice && sepBg && sepOrig);
        CHECK(sepBg->property("text")==editor.analysis()["background"]);
        CHECK(sepOrig->property("checked").toBool());
        QTest::keyClick(window,Qt::Key_Escape);
        QTest::qWait(80);
    }
    CHECK(editor.clips()[1].toMap()["start"]==editor.clips()[0].toMap()["start"]);
    auto end=clip->mapToScene(QPointF(clip->width()-3,20)).toPoint();
    drag(end,end-QPoint(40,0));
    CHECK(editor.clips()[1].toMap()["length"].toInt()<170);
    auto body=item(window->contentItem(),"trackBody");
    CHECK(body);
    auto ruler=body->mapToScene(QPointF(120,-8)).toPoint();
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,ruler);
    CHECK(window->property("frame").toInt()>40);
    QTest::keyClick(window,Qt::Key_K,Qt::ControlModifier);
    CHECK(editor.clips().size()==4);
    QTest::keyClick(window,Qt::Key_M);
    CHECK(editor.markers().size()==1);
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,ruler+QPoint(60,-25));
    CHECK(window->property("frame").toInt()==editor.markers()[0].toMap()["frame"].toInt());
    auto saved=window->property("frame").toInt();
    QTest::keyClick(window,Qt::Key_M);
    QTest::qWait(50);
    CHECK(editor.markers().size()==1);
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(100);
    QTest::keyClick(window,Qt::Key_Escape);
    {
        auto* markerBtn=find("addMarkerButton");
        auto* lane=find("markerLane");
        CHECK(markerBtn && lane);
        QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,lane->mapToScene(QPointF(220,10)).toPoint());
        CHECK(QTest::qWaitFor([&]{return editor.markers().size()==2;},1500));
        QTest::keyClick(window,Qt::Key_Escape);
        QTest::qWait(80);
        // Clicking the toolbar Marker button at the existing marker frame opens the editor without duplicating.
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,markerBtn->mapToScene(QPointF(markerBtn->width()/2,markerBtn->height()/2)).toPoint());
        QTest::qWait(80);
        CHECK(editor.markers().size()==2);
        QTest::keyClick(window,Qt::Key_Escape);
        QTest::qWait(80);
        // Undo the extra marker so subsequent checks start from the single-marker baseline.
        QTest::keyClick(window,Qt::Key_Z,Qt::ControlModifier);
        CHECK(QTest::qWaitFor([&]{return editor.markers().size()==1;},1500));
    }
    QTest::mouseMove(window,card->mapToScene(QPointF(40,30)).toPoint());
    QTest::qWait(100);
    CHECK(window->property("frame").toInt()==saved);
    CHECK(window->property("sourceMode").toBool());
    drag(card->mapToScene(QPointF(30,30)).toPoint(),mid+QPoint(270,-48));
    CHECK(editor.clips().size()==6);
    CHECK(window->property("frame").toInt()==saved);
    CHECK(QTest::qWaitFor([&]{return player->isSeekable() && !editor.preparing();},15000));
    QTest::qWait(450);
    CHECK(player->videoSink());
    auto sample=player->videoSink()->videoFrame();
    CHECK(player->playbackState()==QMediaPlayer::PausedState);
    CHECK(sample.isValid());
    CHECK(sample.startTime() >= (window->property("frame").toInt()*1000000LL/30-1));
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])));
    QTest::keyClick(window,Qt::Key_Delete);
    CHECK(editor.clips().size()==4);
    QTest::keyClick(window,Qt::Key_Z,Qt::ControlModifier);
    CHECK(editor.clips().size()==6);
    QTest::keyClick(window,Qt::Key_C);
    CHECK(window->property("blade").toBool());
    clip=item(window->contentItem(),"clip0");
    CHECK(clip);
    auto cut=clip->mapToScene(QPointF(clip->width()/2,20)).toPoint();
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,cut);
    CHECK(editor.clips().size()==8);
    QTest::keyClick(window,Qt::Key_V);
    CHECK(!window->property("blade").toBool());
    // Track Select Forward (]) and Backward ([) tools + Shift single-track selection.
    {
        QTest::keyClick(window,Qt::Key_BracketRight);
        CHECK(window->property("trackSelect").toString()=="forward" && !window->property("blade").toBool());
        auto* c0=find("clip0");
        CHECK(c0);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,c0->mapToScene(QPointF(c0->width()/2,20)).toPoint());
        CHECK(editor.selected()==editor.clips().size());
        // Shift-click restricts selection to the clicked track only.
        QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,c0->mapToScene(QPointF(c0->width()/2,20)).toPoint());
        CHECK(editor.selected()>0 && editor.selected()<editor.clips().size());
        QTest::keyClick(window,Qt::Key_BracketLeft);
        CHECK(window->property("trackSelect").toString()=="backward");
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,c0->mapToScene(QPointF(c0->width()/2,20)).toPoint());
        CHECK(editor.selected()>=2 && editor.selected()<editor.clips().size());
        QTest::keyClick(window,Qt::Key_V);
        CHECK(window->property("trackSelect").toString().isEmpty());
    }
    QTest::keyClick(window,Qt::Key_Z,Qt::ShiftModifier);
    CHECK(find("timeline")->property("scaleX").toReal()>3);
    const int savedFrame=window->property("frame").toInt();
    CHECK(workspace.save(QUrl::fromLocalFile(dir.filePath("Sunrise.ghostcut"))));
    QTest::keyClick(window,Qt::Key_N,Qt::ControlModifier);
    QTest::qWait(120);
    CHECK(workspace.tabs().size()==2 && workspace.active()==1 && !workspace.editor()->duration());
    CHECK(!find("clip0") && find("tab0") && find("tab1"));
    auto* firstTab=find("tab0");
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,firstTab->mapToScene(QPointF(15,14)).toPoint());
    QTest::qWait(120);
    CHECK(workspace.editor()==&editor && find("clip0"));
    CHECK(window->property("frame").toInt()==savedFrame);
    QTest::mouseMove(window,QPoint(650,24));
    workspace.setListView(true);workspace.setTheme("grey");
    QTest::qWait(100);
    CHECK(find("card0")->width()>180);
    CHECK(QTest::qWaitFor([&]{return player->isSeekable() && !editor.preparing()
        && player->videoSink() && player->videoSink()->videoFrame().isValid();},15000));
    QTest::qWait(350);
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".tabs.png"));
    QTest::keyClick(window,Qt::Key_Comma,Qt::ControlModifier);
    QTest::qWait(180);
    auto* settings=window->findChild<QObject*>("settingsPanel");
    CHECK(settings && settings->property("visible").toBool());
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".settings.png"));
    workspace.setSettingsPage("magic");
    QTest::qWait(120);
    CHECK(find("settingsTab_magic") && find("settingsMagicPage") && find("settingsMagicPage")->isVisible());
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".settings-magic.png"));
    workspace.setSettingsPage("updates");
    QTest::qWait(120);
    CHECK(find("settingsTab_updates") && find("settingsUpdatesPage") && find("settingsUpdatesPage")->isVisible());
    CHECK(find("installedVersionLabel") && find("installedVersionLabel")->property("text").toString().contains(GHOSTCUT_VERSION));
    CHECK(find("autoCheckUpdatesLabel") && find("checkUpdatesButton"));
    auto* updateDialog=window->findChild<QObject*>("updateDialog");
    CHECK(updateDialog && !updateDialog->property("opened").toBool());
    emit workspace.updates()->promptUpdate();
    QTest::qWait(120);
    CHECK(updateDialog->property("opened").toBool());
    QMetaObject::invokeMethod(updateDialog,"close");
    QTest::qWait(120);
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".settings-updates.png"));
    workspace.setSettingsPage("general");
    workspace.setTheme("dark");
    QTest::qWait(200);
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".general.png"));
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(200);
    auto* about=window->findChild<QObject*>("aboutDialog");
    CHECK(about);
    QMetaObject::invokeMethod(about,"open");
    QTest::qWait(120);
    CHECK(about->property("visible").toBool() && find("aboutVersionLabel")->property("text").toString().contains(GHOSTCUT_VERSION));
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".about.png"));
    QMetaObject::invokeMethod(about,"close");
    QTest::qWait(120);
    workspace.bind("cutTool","B");
    QTest::keyClick(window,Qt::Key_B);
    CHECK(window->property("blade").toBool());
    workspace.bind("","");
    QTest::keyClick(window,Qt::Key_W,Qt::ControlModifier);
    QTest::qWait(100);
    CHECK(workspace.tabs().size()==1 && workspace.editor()->blank());
    CHECK(workspace.open(QUrl::fromLocalFile(dir.filePath("Sunrise.ghostcut"))));
    QTest::qWait(100);
    CHECK(workspace.tabs().size()==1 && workspace.editor()->clips().size()==8);
    CHECK(find("clip0") && find("card0"));
    CHECK(!workspace.editor()->canUndo());
    auto* active=workspace.editor();
    auto* timeline=find("timeline");
    auto* horizontal=find("timeZoom");
    auto* vertical=find("rowZoom");
    CHECK(horizontal && vertical);
    auto scale=timeline->property("scaleX").toDouble();
    auto rows=timeline->property("laneHeight").toInt();
    auto from=horizontal->mapToScene(QPointF(5,7)).toPoint();
    drag(from,from+QPoint(150,0));
    CHECK(timeline->property("scaleX").toDouble()>scale);
    from=vertical->mapToScene(QPointF(7,vertical->property("start").toDouble()+5)).toPoint();
    drag(from,from+QPoint(0,55));
    CHECK(timeline->property("laneHeight").toInt()>rows);
    auto first=active->clips().first().toMap();
    active->select(first["id"].toInt(),false);
    int inside=first["start"].toInt()+first["length"].toInt()/2;
    window->setProperty("frame",inside);
    auto clickItem=[&](QString name) {
        auto* it=find(name);
        if (!it || !it->isVisible()) return false;
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,it->mapToScene(QPointF(it->width()/2,it->height()/2)).toPoint());
        QTest::qWait(80);
        return true;
    };
    QTest::qWait(120);
    CHECK(QTest::qWaitFor([&]{return !active->preparing() && !active->preview().isEmpty();},30000));
    CHECK(QMetaObject::invokeMethod(window,"chooseOutput"));
    QTest::qWait(380);
    auto* exportPanel=window->findChild<QObject*>("exportSheet");
    CHECK(exportPanel && exportPanel->property("visible").toBool());
    auto* exportPlayer=window->findChild<QMediaPlayer*>("exportPlayer");
    CHECK(exportPlayer && QTest::qWaitFor([&]{
        return exportPlayer->videoSink() && exportPlayer->videoSink()->videoFrame().isValid()
            && exportPlayer->videoSink()->videoFrame().startTime()==player->videoSink()->videoFrame().startTime();
    },5000));
    if(argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".export.png"));
    CHECK(QMetaObject::invokeMethod(exportPanel,"close"));
    QTest::qWait(120);
    CHECK(clickItem("speedRamp"));
    CHECK(!active->clips().first().toMap()["ramp"].toList().empty());
    CHECK(QTest::qWaitFor([&]{return !active->preparing() && !active->preview().isEmpty();},30000));
    QTest::qWait(300);
    if(argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".speed.png"));
    active->action("Undo",0);
    CHECK(QTest::qWaitFor([&]{return !active->preparing() && !active->preview().isEmpty();},30000));
    QTest::qWait(300);
    CHECK(clickItem("clipProperties"));
    auto* props=window->findChild<QObject*>("clipPropertiesMenu");
    CHECK(props && props->property("visible").toBool());
    CHECK(QMetaObject::invokeMethod(props,"close"));
    QTest::qWait(150);
    CHECK(clickItem("addEffect"));
    auto* menu=window->findChild<QObject*>("addEffectMenu");
    CHECK(menu && menu->property("visible").toBool());
    if(argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".menu.png"));
    CHECK(clickItem("add_grade"));
    QTest::qWait(180);
    CHECK(active->clips().first().toMap()["effects"].toMap().contains("grade"));
    CHECK(clickItem("options_grade"));
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(120);
    active->action("Undo",0);
    active->effect(false,"grade",{{"look","Golden hour"}});
    QTest::qWait(100);
    CHECK(find("parameterExposure") && find("parameterExposure")->isVisible());
    active->action("Undo",0);
    QTest::qWait(160);
    active->effect(false,"mask",{{"on",true}});
    QTest::qWait(100);
    auto* mask=find("maskHandle0");
    CHECK(mask && mask->isVisible());
    auto maskCenter=mask->mapToScene(QPointF(mask->width()/2,mask->height()/2)).toPoint();
    drag(maskCenter,maskCenter+QPoint(32,20));
    CHECK(active->clips().first().toMap()["effects"].toMap()["mask"].toMap()["x"].toDouble()>.5);
    active->action("Undo",0);
    active->action("Undo",0);
    QTest::qWait(100);
    CHECK(clickItem("expandTransform"));
    CHECK(clickItem("valuescale"));
    QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
    QTest::keyClick(window,Qt::Key_1);
    QTest::keyClick(window,Qt::Key_5);
    QTest::keyClick(window,Qt::Key_0);
    QTest::keyClick(window,Qt::Key_Return);
    auto framing=[&](){return active->clips().first().toMap()["framing"].toMap();};
    CHECK(framing()["scale"].toDouble()==1.5);
    CHECK(clickItem("diamondscale") && framing().contains("zoom"));
    auto* canvas=find("canvasMove");
    CHECK(canvas);
    auto center=canvas->mapToScene(QPointF(canvas->width()/2,canvas->height()/2)).toPoint();
    CHECK(find("selectionBox0") && find("selectionBox0")->width()>canvas->width());
    const int dragFrame=window->property("frame").toInt();
    drag(center,center+QPoint(60,-30));
    CHECK(framing()["x"].toDouble()>0 && framing()["y"].toDouble()<0);
    CHECK(window->property("frame").toInt()==dragFrame);
    QTest::keyClick(window,Qt::Key_Z,Qt::ControlModifier);
    CHECK(framing()["x"].toDouble()==0 && framing().contains("zoom"));
    auto* dot=find("pointscale1");
    CHECK(dot);
    auto endPoint=dot->mapToScene(QPointF(5,5)).toPoint();
    auto previous=framing()["zoom"].toMap()["p2"].toDouble();
    drag(endPoint,endPoint+QPoint(70,0));
    CHECK(framing()["zoom"].toMap()["p2"].toDouble()>previous);
    auto verticalPoint=dot->mapToScene(QPointF(5,5)).toPoint();
    drag(verticalPoint,verticalPoint-QPoint(0,10));
    CHECK(framing()["scale"].toDouble()>1.5);
    window->setProperty("zoom",50);
    CHECK(QTest::qWaitFor([&]{return !active->preparing() && player->isSeekable();},15000));
    QTest::qWait(200);
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".transform.png"));
    CHECK(clickItem("resetTransform"));
    CHECK(!framing().contains("zoom") && framing()["scale"].toDouble()==1);
    window->setProperty("frame",inside);
    QTest::keyClick(window,Qt::Key_I);
    window->setProperty("frame",inside+10);
    QTest::keyClick(window,Qt::Key_O);
    CHECK(active->rangeIn()==inside && active->rangeOut()==inside+10);
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".range.png"));
    QTest::keyClick(window,Qt::Key_X,Qt::ShiftModifier);
    CHECK(active->rangeIn()<0 && active->rangeOut()<0);
    window->setProperty("frame",inside);
    QTest::keyClick(window,Qt::Key_Q);
    CHECK(window->property("frame").toInt()==first["start"].toInt());
    QTest::keyClick(window,Qt::Key_Z,Qt::ControlModifier);
    window->setProperty("frame",inside);
    QTest::keyClick(window,Qt::Key_W);
    CHECK(active->clips().first().toMap()["length"].toInt()==inside-first["start"].toInt());
    QTest::keyClick(window,Qt::Key_Z,Qt::ControlModifier);
    active->select(first["id"].toInt(),false);
    QTest::keyClick(window,Qt::Key_C,Qt::ControlModifier|Qt::AltModifier);
    CHECK(active->copiedProperties());
    QTest::keyClick(window,Qt::Key_C,Qt::ControlModifier);
    window->setProperty("frame",active->duration());
    QTest::keyClick(window,Qt::Key_V,Qt::ControlModifier);
    CHECK(active->clips().size()==10 && window->property("frame").toInt()==active->duration());
    QTest::keyClick(window,Qt::Key_X,Qt::ControlModifier);
    CHECK(active->clips().size()==8);
    window->setProperty("frame",60);
    active->setRate(48);
    CHECK(window->property("frame").toInt()==96);
    active->action("Undo",0);
    CHECK(window->property("frame").toInt()==60);
    QTest::qWait(100);
    QTest::keyClick(window,Qt::Key_N,Qt::ControlModifier);
    QTest::qWait(100);
    CHECK(workspace.tabs().size()==2 && workspace.editor()->blank());
    auto* rate=find("customRate");
    CHECK(rate && rate->isVisible());
    auto field=rate->mapToScene(QPointF(rate->width()/2,rate->height()/2)).toPoint();
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,field);
    QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
    QTest::keyClick(window,Qt::Key_4);
    QTest::keyClick(window,Qt::Key_8);
    QTest::keyClick(window,Qt::Key_Return);
    CHECK(workspace.editor()->fps()==48);
    auto* name=find("trackName1");
    CHECK(name);
    auto point=name->mapToScene(QPointF(16,name->height()/2)).toPoint();
    QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,point);
    QTest::qWait(150);
    auto* rename=window->findChild<QObject*>("renameTrack");
    CHECK(rename && rename->property("visible").toBool());
    QTest::keyClick(window,Qt::Key_Q);
    QTest::keyClick(window,Qt::Key_W);
    QTest::keyClick(window,Qt::Key_Return);
    QTest::qWait(150);
    CHECK(workspace.editor()->tracks()[1].toMap()["name"]=="qw");
    if (argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".sequence.png"));
    QTest::keyClick(window,Qt::Key_T,Qt::ControlModifier|Qt::AltModifier);
    QTest::qWait(150);
    auto* titles=workspace.editor();
    CHECK(titles->duration()==240 && titles->clips().size()==1);
    CHECK(clickItem("titleText"));
    auto* titleEntry=find("titleText");
    CHECK(titleEntry && titleEntry->hasActiveFocus());
    QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
    auto compose=[&](QString preedit,QString value){
        QInputMethodEvent pre(preedit,{});
        QGuiApplication::sendEvent(titleEntry,&pre);
        QInputMethodEvent commit;
        commit.setCommitString(value);
        QGuiApplication::sendEvent(titleEntry,&commit);
        QTest::qWait(100);
    };
    compose("nihao","你好");
    QTest::keyClick(window,Qt::Key_Left);
    compose("zhong","中");
    CHECK(titleEntry->hasActiveFocus() && titleEntry->property("cursorPosition").toInt()==2);
    CHECK(titles->clips()[0].toMap()["title"].toMap()["string"]=="你中好");
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::qWait(600);
    canvas=find("canvasMove");
    CHECK(canvas && canvas->isVisible());
    center=canvas->mapToScene(QPointF(canvas->width()/2,canvas->height()/2)).toPoint();
    drag(center,center+QPoint(50,20));
    CHECK(titles->clips()[0].toMap()["title"].toMap()["x"].toDouble()>0.5);
    QTest::qWait(800);
    if(argc==2)CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".text.png"));
    CHECK(clickItem("fontPicker"));
    QTest::keyClick(window,Qt::Key_Escape);
    const auto speech=qEnvironmentVariable("GC_TEST_SPEECH");
    if (!speech.isEmpty()) {
        workspace.newTab();
        auto* voice=workspace.editor();
        voice->frameSize(480,270);
        auto audio=dir.filePath("Sample.wav");
        CHECK(QFile::copy(speech,audio));
        voice->importFiles({QUrl::fromLocalFile(audio)});
        CHECK(QTest::qWaitFor([&]{return !voice->importing();},5000));
        CHECK(voice->add(0,0,1,0));
        CHECK(QMetaObject::invokeMethod(window,"captionAction"));
        CHECK(QTest::qWaitFor([&]{return !voice->transcribing() && !voice->preparing();},60000));
        CHECK(!voice->captions().isEmpty());
        QTest::qWait(200);
        auto key=voice->captions().first().toMap()["key"].toString();
        auto* bodyItem=find("trackBody");
        CHECK(bodyItem);
        QQuickItem* block=nullptr;
        for(auto child:bodyItem->property("contentItem").value<QQuickItem*>()->childItems()) {
            if(child->property("modelData").toMap()["key"].toString()==key)block=child;
        }
        CHECK(block);
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,block->mapToScene(QPointF(block->width()/2,block->height()/2)).toPoint());
        QTest::qWait(120);
        CHECK(window->property("captionKey").toString()==key && clickItem("titleText"));
        QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
        compose("zimu","字幕测试");
        QTest::keyClick(window,Qt::Key_Return,Qt::ControlModifier);
        QTest::qWait(250);
        CHECK(voice->captions().first().toMap()["text"]=="字幕测试");
        CHECK(QTest::qWaitFor([&]{return !voice->preparing();},5000));
        QTest::qWait(350);
        if(argc==2) CHECK(window->grabWindow().save(QString::fromLocal8Bit(argv[1])+".captions.png"));
        voice->select(voice->clips().first().toMap()["id"].toInt(),false);
        workspace.copyClips(false);
        workspace.newTab();
        CHECK(workspace.pasteClips(0)>0);
        CHECK(!workspace.editor()->captions().empty());
        CHECK(workspace.editor()->captions().first().toMap()["text"]=="字幕测试");
    }
    CHECK(!qmlWarning);
    qInfo()<<"Gestures OK";
}
