#include "Workspace.h"
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QElapsedTimer>
#include <iostream>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << " failed " << #x << "\n"; std::exit(1); } } while (false)
QByteArray bytes(QString path) {
    QFile f(path);CHECK(f.open(QIODevice::ReadOnly));return f.readAll();
}
void write(QString path,QJsonObject doc) {
    QFile f(path);CHECK(f.open(QIODevice::WriteOnly));CHECK(f.write(QJsonDocument(doc).toJson())>0);
}
QJsonObject read(QString path) {return QJsonDocument::fromJson(bytes(path)).object();}
template<class F> void wait(F condition) {
    QElapsedTimer timer;timer.start();
    while (!condition()) {
        QCoreApplication::processEvents();
        CHECK(timer.elapsed()<15000);
        QThread::msleep(10);
    }
}

int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    if (argc==3) {
        Workspace bridge;
        CHECK(bridge.open(QUrl::fromLocalFile(app.arguments()[1])));
        auto* e=bridge.editor();
        CHECK(e->fps()==25 && e->duration()==50 && !e->restricted());
        e->action("Split",25);
        CHECK(e->clips().size()==4);
        CHECK(bridge.save(QUrl::fromLocalFile(app.arguments()[2])));
        bridge.newTab();
        auto* rich=bridge.editor();
        rich->action("Marker",15);
        rich->setHDR(true);
        rich->renameTrack(1,"主轨");
        rich->trackAction(-2,"Duck",-1);
        rich->trackAction(-2,"DuckDB",-15);
        CHECK(rich->addTitle(0)==0);
        int id=rich->clips()[0].toMap()["id"].toInt();
        rich->setTitle(id,{{"string","中文标题"},{"outline.on",true},{"shadow.on",true},{"tracking",8}});
        rich->addSolid(30);
        int solidID=rich->clips().last().toMap()["id"].toInt();
        rich->select(solidID,false);
        rich->effect(false,"color",{{"color",QColor(40,120,200)}});
        rich->effect(false,"mask",{{"width",0.5},{"corners",20}});
        rich->effect(false,"dropShadow",{{"blur",12},{"distance",6}});
        rich->applyTransform({{"scale",1.5},{"x",0.1},{"y",-0.05}});
        rich->range(5,true);rich->range(120,false);
        // Also exercise Windows-authored dotted Hue/Saturation, cleared Look, Levels, EQ on the split clips.
        bridge.select(0);
        auto* splitEd=bridge.editor();
        int v0=splitEd->clips()[0].toMap()["id"].toInt();
        int a0=splitEd->clips()[1].toMap()["id"].toInt();
        splitEd->select(v0,false);
        splitEd->effect(false,"hueSaturation",{{"shifts.master.saturation",15},{"shifts.reds.hue",-12}});
        splitEd->effect(false,"grade",{{"look",""},{"exposure",0.4}});
        splitEd->select(a0,false);
        splitEd->effect(true,"eq",{{"cutRumble",true},{"bass",3}});
        CHECK(bridge.save(QUrl::fromLocalFile(app.arguments()[2]+".win-edited.ghostcut")));
        bridge.select(1);
        CHECK(bridge.save(QUrl::fromLocalFile(app.arguments()[2]+".empty.ghostcut")));
        return 0;
    }
    if (argc==4 && app.arguments()[1]=="--reopen") {
        Workspace verify;
        CHECK(verify.open(QUrl::fromLocalFile(app.arguments()[2])));
        CHECK(!verify.editor()->restricted() && verify.editor()->hdr());
        CHECK(verify.open(QUrl::fromLocalFile(app.arguments()[3])));
        CHECK(!verify.editor()->restricted() && verify.editor()->clips().size()==4);
        return 0;
    }
    QTemporaryDir temp;
    auto base=temp.path();
    auto dir=base+"/original";
    auto media=dir+"/Footage/旅行";
    auto movie=media+"/Shot.mp4";
    CHECK(QDir().mkpath(media));
    CHECK(QProcess::execute(media::tool("ffmpeg"),{"-nostdin","-loglevel","error","-f","lavfi","-i",
        "testsrc2=s=320x180:r=25:d=2","-f","lavfi","-i","sine=frequency=330:duration=2","-c:v","libx264",movie})==0);
    auto path=dir+"/旅行.ghostcut";
    auto url=[](QString p){return QUrl::fromLocalFile(p);};
    auto home=base+"/session";
    {
        Workspace w(home);
        auto* e=w.editor();
        e->importFolder(url(dir+"/Footage"));
        wait([&]{return !e->importing();});
        CHECK(e->assets().size()==1);
        CHECK(e->contents("","").first().toMap()["index"]==-1);
        CHECK(e->contents("","shot").first().toMap()["index"]==0);
        CHECK(e->folderFor(0)==media);
        CHECK(e->add(0,0,1,0));
        e->action("Marker",12);
        e->updateMarker(12,12,"游记",4);
        e->clipValue(true,"Volume",-9);
        CHECK(e->usage(-1,dir+"/Footage")==1);
        e->removeMedia(-1,dir+"/Footage");
        CHECK(e->folders().isEmpty() && !e->duration() && QFileInfo::exists(movie));
        e->action("Undo",0);
        CHECK(e->folders().size()==1 && e->duration()==60);
        CHECK(w.save(url(path)));
        auto p=read(path)["project"].toObject();
        CHECK(p["assets"].toArray()[0].toObject()["relativePath"]=="Footage/旅行/Shot.mp4");
        CHECK(p["clips"].toArray()[0].toObject()["text"].isObject());
        CHECK(p["markers"].toArray()[0].toObject()["tint"]=="purple");
        w.newTab();
        CHECK(w.active()==1 && w.tabs().size()==2 && !w.editor()->duration());
        CHECK(w.open(url(path)) && w.editor()==e && w.tabs().size()==2);
        e->action("Undo",0);
        CHECK(e->clips().last().toMap()["gain"]==0);
        wait([&]{return !w.tabs()[0].toMap()["dirty"].toBool();});
        CHECK(read(path)["project"].toObject()["clips"].toArray()[1].toObject()["gainDB"]==0);
        CHECK(!w.fcpxmlEnabled());w.setFcpxmlEnabled(true);
        w.setAutosave(false);w.setTheme("amber");w.setSimpleTime(true);w.setListView(true);
        auto before=bytes(path);
        e->action("Split",30);
        wait([&]{return QDir(home+"/Recovery").entryList(QDir::Files).size()==1;});
        CHECK(bytes(path)==before);
    }
    {
        Workspace w(home);w.restore();
        CHECK(w.active()==0 && w.tabs().size()==2 && w.editor()->clips().size()==4);
        CHECK(w.fcpxmlEnabled() && !w.autosave() && w.listView() && w.simpleTime() && w.theme()=="amber");
        CHECK(w.save());
        w.select(1);w.closeTab(1,true);
        CHECK(w.tabs().size()==1 && !w.editor()->duration());
    }
    auto dest=base+"/moved";
    CHECK(QDir().rename(dir,dest));
    auto legacy=dest+"/old.room";
    auto doc=read(dest+"/旅行.ghostcut");
    auto p=doc["project"].toObject();p["fps"]=25;p["futureField"]="retain";
    auto clips=p["clips"].toArray();
    auto first=clips[0].toObject(); first["extraKey"]=42;clips[0]=first;p["clips"]=clips;
    doc["project"]=p;write(legacy,doc);
    {
        Workspace w;
        CHECK(w.open(url(legacy)));
        auto* e=w.editor();
        CHECK(!e->missing() && e->duration()==50 && e->fps()==25);
        CHECK(e->folders().first()==dest+"/Footage");
        CHECK(e->markers().first().toMap()["frame"]==10);
        e->action("Split",12);
        CHECK(w.save(url(dest+"/windows.ghostcut")));
        auto win=read(dest+"/windows.ghostcut")["project"].toObject();
        CHECK(win["futureField"]=="retain" && win["markers"]==p["markers"]);
        auto result=win["clips"].toArray();
        CHECK(result.size()==6 && result[0].toObject()["id"]==first["id"] && result[0].toObject()["extraKey"]==42);
        CHECK(result[4].toObject()["sourceStart"].toDouble()==0.48);
        CHECK(result[4].toObject()["linkID"]==result[5].toObject()["linkID"]);
        CHECK(result[4].toObject()["id"]!=first["id"]);
        e->exportTo(url(dest+"/test.mp4"));
        wait([&]{return !e->exporting();});
        QProcess probe;probe.start(media::tool("ffprobe"),{"-v","error","-select_streams","v:0","-show_entries","stream=r_frame_rate,nb_frames","-of","json",dest+"/test.mp4"});
        CHECK(probe.waitForFinished(10000));
        auto stream=QJsonDocument::fromJson(probe.readAllStandardOutput()).object()["streams"].toArray()[0].toObject();
        CHECK(stream["r_frame_rate"]=="25/1" && stream["nb_frames"]=="50");
        auto bad=dest+"/bad.room";write(bad,{{"version",2}});
        CHECK(!w.open(url(bad)) && w.editor()==e && w.tabs().size()==1);
        write(dest+"/windows.ghostcut",{{"external",true}});
        CHECK(!w.save() && read(dest+"/windows.ghostcut")["external"]==true);
    }
    CHECK(QFile::rename(dest+"/Footage/旅行/Shot.mp4",dest+"/new.mp4"));
    first["transform"]=QJsonObject{{"scale",2.37},{"x",0.1},{"y",0}};
    clips[0]=first;p["clips"]=clips;doc["project"]=p;
    write(dest+"/position.room",doc);
    {
        Workspace w;
        CHECK(w.open(url(dest+"/position.room")));
        auto* e=w.editor();
        CHECK(!e->restricted());
        CHECK(e->clips()[0].toMap()["framing"].toMap()["scale"].toDouble()==2.37);
        e->select(e->clips()[0].toMap()["id"].toInt(),false);
        e->applyTransform({{"axis",0},{"enabled",true}});
        e->applyTransform({{"axis",1},{"enabled",true}});
        CHECK(w.save(url(dest+"/motion.ghostcut")));
        auto obj=read(dest+"/motion.ghostcut")["project"].toObject()["clips"].toArray()[0].toObject();
        CHECK(obj["extraKey"]==42 && obj["transform"].toObject()["xMove"].isObject());
        e->applyTransform({{"reset",true}});
        CHECK(w.save(url(dest+"/reset.ghostcut")));
        CHECK(!read(dest+"/reset.ghostcut")["project"].toObject()["clips"].toArray()[0].toObject().contains("transform"));
    }
    first["transform"]=QJsonObject{{"scale",2.37},{"x",0.1},{"y",0},{"futureMotion",true}};
    clips[0]=first;p["clips"]=clips;doc["project"]=p;
    auto advanced=dest+"/advanced.cutplay";write(advanced,doc);
    {
        Workspace w;
        CHECK(w.open(url(advanced)));
        auto* e=w.editor();
        CHECK(e->missing()==1 && e->restricted());
        e->action("Split",4);CHECK(e->clips().size()==4);
        e->locate(0,url(dest+"/new.mp4"));
        wait([&]{return !e->missing();});
        CHECK(w.save(url(dest+"/copy.ghostcut")));
        CHECK(read(dest+"/copy.ghostcut")["project"].toObject()["clips"].toArray()==clips);
        CHECK(read(advanced)==doc);
    }
    {
        Workspace w(base+"/untitled");
        w.editor()->action("Marker",15);
        w.bind("split","Ctrl+B");
        w.quit();
    }
    {
        Workspace w(base+"/untitled");
        w.restore();
        CHECK(w.editor()->markers().size()==1 && w.tabs()[0].toMap()["dirty"].toBool());
        CHECK(w.shortcuts()["split"].toStringList().contains("Ctrl+B"));
        w.closeTab(0);
        w.answer("cancel");
        CHECK(w.editor()->markers().size()==1);
        w.closeTab(0);
        w.answer("discard");
        CHECK(w.tabs().size()==1 && w.editor()->blank());
    }
    {
        Workspace w(base+"/cancel");
        w.setAutosave(false);
        w.editor()->action("Marker",15);
        w.newTab();
        w.editor()->action("Marker",30);
        w.quit();w.answer("discard");w.answer("cancel");
        CHECK(w.tabs().size()==2);
        for (auto t:w.tabs()) CHECK(t.toMap()["dirty"].toBool());
        CHECK(w.editor()->markers().size()==1);
    }
    {
        Workspace w(base+"/clipboard");
        auto* src=w.editor();
        src->importFiles({url(dest+"/new.mp4")});
        wait([&]{return !src->importing();});
        CHECK(src->matchPending()==0);
        src->match(0);src->acceptMatchPrompt();
        CHECK(src->fps()==25 && src->frameWidth()==320 && src->frameHeight()==180);
        CHECK(src->add(0,0,1,0) && src->duration()==50);
        src->select(src->clips().first().toMap()["id"].toInt(),false);
        src->clipValue(true,"Volume",-7);
        src->clipValue(false,"Fade In",0.2);
        src->applyTransform({{"scale",1.8},{"x",0.1}});
        src->applyTransform({{"axis",0},{"enabled",true}});
        src->applyTransform({{"axis",0},{"mode",1}});
        src->applyTransform({{"axis",2},{"enabled",true}});
        auto start=src->layersAt(0,{{"fromY",.1}}).first().toMap();
        CHECK(start["startY"].toBool() && start["y"].toDouble()==.1);
        CHECK(src->layersAt(0,{}).first().toMap()["y"].toDouble()==0);
        src->properties("copy");
        CHECK(src->duplicate()==100 && src->clips().size()==4);
        CHECK(src->clips()[0].toMap()["linkId"]!=src->clips()[2].toMap()["linkId"]);
        src->applyTransform({{"reset",true}});
        src->properties("removeFades");
        CHECK(src->clips()[2].toMap()["fadeIn"].toInt()==0);
        src->clipValue(true,"Volume",1);
        src->properties("paste");
        CHECK(src->clips()[2].toMap()["fadeIn"].toInt()==5 && src->clips()[3].toMap()["gain"].toInt()==-7);
        auto transform=src->clips()[2].toMap()["framing"].toMap();
        CHECK(transform["scale"].toDouble()==1.8 && transform["zoom"].toMap()["mode"]=="inOut");
        CHECK(transform.contains("yMove") && !src->clips()[3].toMap()["framing"].toMap().contains("zoom"));
        w.copyClips(true);
        CHECK(src->duration()==50);
        w.newTab();
        auto* target=w.editor();
        CHECK(w.pasteClips(0)==60 && target->assets().size()==1);
        target->action("Undo",0);
        CHECK(!target->duration() && target->assets()[0].toMap()["removed"].toBool());
        target->action("Redo",0);
        CHECK(!target->assets()[0].toMap()["removed"].toBool());
        CHECK(w.pasteClips(60)==120 && target->assets().size()==1);
        CHECK(target->clips()[0].toMap()["fadeIn"].toInt()==6);
        target->renameTrack(1,"主画面");
        target->range(15,true);target->range(75,false);
        target->setRate(48);
        CHECK(target->duration()==192 && target->rangeIn()==24 && target->rangeOut()==120);
        target->action("Undo",0);
        CHECK(target->fps()==30 && target->duration()==120);
        target->action("Redo",0);
        CHECK(w.save(url(dest+"/rates.ghostcut")));
        Workspace reopened(base+"/rates");
        CHECK(reopened.open(url(dest+"/rates.ghostcut")));
        auto* check=reopened.editor();
        CHECK(check->duration()==192 && check->fps()==48 && check->rangeIn()==24 && check->rangeOut()==120);
        CHECK(check->tracks()[1].toMap()["name"]=="主画面");
        CHECK(check->clips().first().toMap()["framing"].toMap()==transform);
        CHECK(!check->restricted() && check->clips().size()==4);
    }
    {
        // Phase 7.5: legacy Mac reversedFrom, null transform, object-form captionFixes,
        // dangling duckUnder, clearMarkers, multi-track closeAllGaps, addDissolve, evenOutLevels.
        auto compat=read(dest+"/position.room");
        auto cp=compat["project"].toObject();
        auto cassets=cp["assets"].toArray();
        auto a0=cassets[0].toObject();
        a0["path"]=dest+"/new.mp4";
        a0.remove("relativePath");
        cassets[0]=a0;
        auto origAsset=a0;
        auto origID=Project::uuid();
        origAsset["id"]=origID;
        cassets.append(origAsset);
        cp["assets"]=cassets;
        auto atracks=cp["audioTracks"].toArray();
        if (!atracks.isEmpty()) {
            auto at=atracks[0].toObject();
            at["duckUnder"]=Project::uuid(); // Dangling track ID should not force protected mode.
            atracks[0]=at;
            cp["audioTracks"]=atracks;
        }
        cp["captionFixes"]=QJsonObject{{cassets[0].toObject()["id"].toString(),
            QJsonArray{QJsonObject{{"start",0.1},{"text","你好"}}}},
            {Project::uuid(),QJsonArray{}}};
        auto cclips=cp["clips"].toArray();
        auto c0=cclips[0].toObject();
        c0["transform"]=QJsonValue::Null;
        c0["reversedFrom"]=QJsonObject{{"assetID",origID},{"sourceStart",0.2}};
        cclips[0]=c0;
        cp["clips"]=cclips;
        compat["project"]=cp;
        auto compatPath=dest+"/compat.room";
        write(compatPath,compat);
        Workspace w(base+"/compat");
        CHECK(w.open(url(compatPath)));
        auto* e=w.editor();
        CHECK(!e->restricted());
        CHECK(e->clips()[0].toMap()["reversed"].toBool());
        CHECK(w.save(url(dest+"/compat-saved.ghostcut")));
        auto savedClip=read(dest+"/compat-saved.ghostcut")["project"].toObject()["clips"].toArray()[0].toObject();
        CHECK(savedClip["reversedFrom"].toObject()["assetID"].toString().compare(origID,Qt::CaseInsensitive)==0);
        CHECK(std::abs(savedClip["reversedFrom"].toObject()["sourceStart"].toDouble()-0.2)<1e-6);
        // Un-reversing a legacy reversedFrom clip restores its original asset and sourceStart.
        e->select(e->clips()[0].toMap()["id"].toInt(),false);
        e->timing(1,true,false,{});
        CHECK(!e->clips()[0].toMap()["reversed"].toBool());
        CHECK(e->clips()[0].toMap()["asset"].toInt()==1);
        CHECK(std::abs(e->clips()[0].toMap()["inPoint"].toDouble()-5.0)<1e-6);
        e->action("Undo",0);
        CHECK(e->clips()[0].toMap()["reversed"].toBool() && e->clips()[0].toMap()["asset"].toInt()==0);
        // Clear all markers in one undo step.
        e->action("Marker",5);
        CHECK(e->markers().size()>=2);
        e->clearMarkers();
        CHECK(e->markers().isEmpty());
        e->action("Undo",0);
        CHECK(e->markers().size()>=2);
        // Add dissolve on selected cut, multi-track closeAllGaps, and evenOutLevels.
        e->select(e->clips()[0].toMap()["id"].toInt(),false);
        e->action("Split",25);
        e->select(e->clips().first().toMap()["id"].toInt(),false);
        CHECK(e->canAddDissolve());
        e->addDissolve(25);
        bool hasDissolve=false;
        for (const auto& c:e->clips()) if (c.toMap()["transition"].toString()=="dissolve") hasDissolve=true;
        CHECK(hasDissolve);
        e->evenOutLevels();
        double leveled=0;
        for (const auto& c:e->clips()) if (c.toMap()["track"].toInt()<0 && c.toMap()["selected"].toBool()) leveled=c.toMap()["gain"].toDouble();
        CHECK(std::abs(leveled)>1e-3);
        // Create a gap and verify multi-track closeGaps(0, -1, true).
        int secondID=0;
        for (const auto& c:e->clips()) if (c.toMap()["track"].toInt()>0 && c.toMap()["start"].toInt()>0) secondID=c.toMap()["id"].toInt();
        CHECK(secondID>0);
        e->select(secondID,false);
        e->drag(secondID,0,15,0,0,true);
        CHECK(e->hasGap(1,26));
        e->select(-1,false);
        e->closeGaps(0,-1,true);
        CHECK(!e->hasGap(1,26));
    }
    {
        // Phase 7.7: cross-OS backslash relativePath, hiddenMedia rebasing on folder move, and .cube LUT relocation.
        auto xsrc=base+"/xplatform-mac";
        auto xdest=base+"/xplatform-win";
        CHECK(QDir().mkpath(xsrc+"/Footage"));
        CHECK(QDir().mkpath(xsrc+"/LUTs"));
        CHECK(QFile::copy(dest+"/new.mp4",xsrc+"/Footage/Keep.mp4"));
        CHECK(QFile::copy(dest+"/new.mp4",xsrc+"/Footage/Hidden.mp4"));
        QFile lut(xsrc+"/LUTs/warm.cube");
        CHECK(lut.open(QIODevice::WriteOnly));
        lut.write("LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n");
        lut.close();
        {
            Workspace w(base+"/xbuild");
            auto* e=w.editor();
            e->importFolder(url(xsrc+"/Footage"));
            wait([&]{return !e->importing();});
            CHECK(e->assets().size()==2);
            int hiddenIdx=e->assets()[0].toMap()["name"].toString()=="Hidden"?0:1;
            int keepIdx=1-hiddenIdx;
            CHECK(e->add(keepIdx,0,1,0));
            e->select(e->clips().first().toMap()["id"].toInt(),false);
            e->loadLook(url(xsrc+"/LUTs/warm.cube"));
            e->removeMedia(hiddenIdx,"");
            CHECK(w.save(url(xsrc+"/cross.ghostcut")));
        }
        // Move entire directory and simulate Windows-style backslash relativePath inside JSON.
        CHECK(QDir().rename(xsrc,xdest));
        auto xdoc=read(xdest+"/cross.ghostcut");
        auto xp=xdoc["project"].toObject();
        auto xassets=xp["assets"].toArray();
        auto xa0=xassets[0].toObject();
        xa0["path"]="C:\\OldHost\\Footage\\Keep.mp4";
        xa0["relativePath"]="Footage\\Keep.mp4";
        xassets[0]=xa0;
        xp["assets"]=xassets;
        xdoc["project"]=xp;
        write(xdest+"/cross.ghostcut",xdoc);
        {
            Workspace w(base+"/xopen");
            CHECK(w.open(url(xdest+"/cross.ghostcut")));
            auto* e=w.editor();
            CHECK(!e->restricted() && !e->missing());
            CHECK(e->assets().size()==1);
            auto resolvedLook=e->clips().first().toMap()["effects"].toMap()["grade"].toMap()["look"].toString();
            CHECK(QFileInfo(resolvedLook).canonicalFilePath()==QFileInfo(xdest+"/LUTs/warm.cube").canonicalFilePath());
            // Reloading the relocated folder must NOT resurrect Hidden.mp4 because hiddenMedia was rebased.
            CHECK(!e->folders().isEmpty());
            e->reloadFolder(e->folders().first().toString());
            wait([&]{return !e->importing();});
            CHECK(e->assets().size()==1);
        }
    }
    {
        // Phase 7.9: Auto-update version comparison, Sparkle/GitHub feed parsing, HTTPS enforcement, and preference persistence.
        CHECK(Updates::compareVersions("0.7.10","0.7.9")>0);
        CHECK(Updates::compareVersions("v0.8.0","0.7.10")>0);
        CHECK(Updates::compareVersions("0.8.0-rc1","0.8.0")<0);
        CHECK(Updates::compareVersions("0.7.10","0.7.10")==0);
        CHECK(Updates::isSafeUpdateUrl(QUrl("https://github.com/freesuton/GhostCut/releases")));
        CHECK(!Updates::isSafeUpdateUrl(QUrl("http://github.com/freesuton/GhostCut/releases")));
        CHECK(!Updates::isSafeUpdateUrl(QUrl("file:///C:/Windows/System32/calc.exe")));
        CHECK(!Updates::isSafeUpdateUrl(QUrl("https://user:pass@example.com/a.exe")));

        const QByteArray appcastXml=R"(<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>GhostCut</title>
    <item>
      <title>Version 9.0.0 Mac Only</title>
      <enclosure url="https://example.com/GhostCut-9.0.0.dmg" sparkle:shortVersionString="9.0.0" sparkle:os="macos"/>
    </item>
    <item>
      <title>Version 1.2.0 Windows</title>
      <changes><![CDATA[Faster preview and HDR polish.]]></changes>
      <enclosure url="https://example.com/GhostCut-1.2.0-x64-Setup.exe" sparkle:shortVersionString="1.2.0" sparkle:os="windows" sparkle:sha256="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"/>
    </item>
    <item>
      <title>Insecure</title>
      <enclosure url="http://example.com/GhostCut-2.0.0-x64-Setup.exe" sparkle:shortVersionString="2.0.0" sparkle:os="windows"/>
    </item>
  </channel>
</rss>)";
        const auto parsedXml=Updates::parseFeed(appcastXml);
        CHECK(parsedXml.valid && parsedXml.version=="1.2.0" && parsedXml.url=="https://example.com/GhostCut-1.2.0-x64-Setup.exe");
        CHECK(parsedXml.notes.contains("Faster preview") && parsedXml.sha256.size()==64);

        const QByteArray ghJson=R"({
            "tag_name": "v1.3.0",
            "draft": false,
            "html_url": "https://github.com/freesuton/GhostCut/releases/tag/v1.3.0",
            "body": "Signed Windows installer.",
            "assets": [
                {"name": "GhostCut-1.3.0-macOS.dmg", "browser_download_url": "https://github.com/freesuton/GhostCut/releases/download/v1.3.0/GhostCut-1.3.0-macOS.dmg"},
                {"name": "GhostCut-Dev-1.3.0-x64-Setup.exe", "browser_download_url": "https://github.com/freesuton/GhostCut/releases/download/v1.3.0/GhostCut-Dev-1.3.0-x64-Setup.exe"}
            ]
        })";
        const auto parsedGh=Updates::parseFeed(ghJson);
        CHECK(parsedGh.valid && parsedGh.version=="1.3.0" && parsedGh.url.endsWith("-x64-Setup.exe"));
        CHECK(!Updates::parseFeed("<rss><broken").valid);

        // Incremental Patch ZIP parsing, SHA-256 verification, zip-slip rejection, and atomic apply.
        {
            const QString curVer=QStringLiteral(GHOSTCUT_VERSION);
            const QString newVer=QString::number(curVer.section('.',0,0).toInt()+1)+".0.0";
            const QString patchBase=base+"/patch-test";
            const QString oldDir=patchBase+"/old";
            const QString newDir=patchBase+"/new";
            const QString stageDir=patchBase+"/stage";
            const QString targetDir=patchBase+"/target";
            const QString patchZip=patchBase+"/patch.zip";
            QDir().mkpath(oldDir+"/sub"); QDir().mkpath(newDir+"/sub"); QDir().mkpath(targetDir+"/sub");
            auto writeBin=[](const QString& p,const QByteArray& b){QFile f(p);CHECK(f.open(QIODevice::WriteOnly));f.write(b);};
            writeBin(oldDir+"/GhostCut.exe","OLD-EXE");
            writeBin(oldDir+"/model.onnx","BIG-MODEL");
            writeBin(oldDir+"/sub/old.txt","remove-me");
            writeBin(targetDir+"/GhostCut.exe","OLD-EXE");
            writeBin(targetDir+"/model.onnx","BIG-MODEL");
            writeBin(targetDir+"/sub/old.txt","remove-me");
            writeBin(newDir+"/GhostCut.exe","NEW-EXE-V2");
            writeBin(newDir+"/model.onnx","BIG-MODEL");
            writeBin(newDir+"/sub/added.txt","hello-patch");

            QProcess py;
            py.start(QStringLiteral("python3"), {
                QFileInfo(QStringLiteral(__FILE__)).absoluteDir().filePath(QStringLiteral("../Packaging/make_patch.py")),
                QStringLiteral("--old-stage"), oldDir,
                QStringLiteral("--new-stage"), newDir,
                QStringLiteral("--from-version"), curVer,
                QStringLiteral("--to-version"), newVer,
                QStringLiteral("--output"), patchZip
            });
            CHECK(py.waitForFinished(30000) && py.exitCode()==0);
            const QString patchSha=Updates::sha256File(patchZip);
            CHECK(patchSha.size()==64);
            CHECK(Updates::inspectZipSafe(patchZip));
            // Wrong checksum must fail.
            QString err;
            CHECK(!Updates::verifyAndStagePatch(patchZip,QString(64,'0'),curVer,newVer,stageDir,&err));
            // Wrong base version must fail.
            CHECK(!Updates::verifyAndStagePatch(patchZip,patchSha,"0.0.1",newVer,stageDir,&err));
            // Valid patch stages and applies cleanly, keeping unchanged model untouched.
            CHECK(Updates::verifyAndStagePatch(patchZip,patchSha,curVer,newVer,stageDir,&err));
            CHECK(Updates::applyStagedPatch(stageDir,targetDir,&err));
            QFile updatedExe(targetDir+"/GhostCut.exe"); CHECK(updatedExe.open(QIODevice::ReadOnly));
            CHECK(updatedExe.readAll()=="NEW-EXE-V2");
            QFile keptModel(targetDir+"/model.onnx"); CHECK(keptModel.open(QIODevice::ReadOnly));
            CHECK(keptModel.readAll()=="BIG-MODEL");
            CHECK(!QFileInfo::exists(targetDir+"/sub/old.txt"));
            QFile addedFile(targetDir+"/sub/added.txt"); CHECK(addedFile.open(QIODevice::ReadOnly));
            CHECK(addedFile.readAll()=="hello-patch");

            // Zip-slip archive must be rejected before extraction.
            const QString evilZip=patchBase+"/evil.zip";
            QProcess pyEvil;
            pyEvil.start(QStringLiteral("python3"), {
                QStringLiteral("-c"),
                QStringLiteral("import sys, zipfile; z=zipfile.ZipFile(sys.argv[1],'w'); z.writestr('manifest.json','{}'); z.writestr('../escape.txt','x'); z.close()"),
                evilZip
            });
            CHECK(pyEvil.waitForFinished(10000) && pyEvil.exitCode()==0);
            CHECK(!Updates::inspectZipSafe(evilZip,&err));

            // Appcast <sparkle:patch> parsing and matching currentVersion.
            const QByteArray deltaXml=QStringLiteral(
                "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                "<rss version=\"2.0\" xmlns:sparkle=\"http://www.andymatuschak.org/xml-namespaces/sparkle\">"
                "<channel><title>GhostCut Windows</title><item>"
                "<title>Version %1</title>"
                "<sparkle:shortVersionString>%1</sparkle:shortVersionString>"
                "<enclosure url=\"https://example.com/GhostCut-%1-win-x64.zip\" length=\"380000000\" sparkle:os=\"windows\" sparkle:sha256=\"%2\"/>"
                "<sparkle:deltas>"
                "<sparkle:patch url=\"https://example.com/GhostCut-%1-from-%3-win-x64-patch.zip\" sparkle:deltaFrom=\"%3\" length=\"3500000\" sparkle:os=\"windows\" sparkle:sha256=\"%2\"/>"
                "</sparkle:deltas></item></channel></rss>").arg(newVer,patchSha,curVer).toUtf8();
            const auto parsedDelta=Updates::parseFeed(deltaXml);
            CHECK(parsedDelta.valid && parsedDelta.version==newVer && parsedDelta.patches.size()==1);
            CHECK(parsedDelta.patches[0].fromVersion==curVer && parsedDelta.patches[0].sha256==patchSha);
        }

        QStandardPaths::setTestModeEnabled(true);
        const auto updateHome=base+"/updates-home";
        // Keep the prompt fixture newer than the installed build after a version bump.
        const auto nextVersion=QString::number(QStringLiteral(GHOSTCUT_VERSION).section('.',0,0).toInt()+1)+".0.0";
        const auto feedFile=base+"/windows-appcast.xml";
        {
            QFile f(feedFile); CHECK(f.open(QIODevice::WriteOnly)); f.write(QByteArray(appcastXml).replace("1.2.0",nextVersion.toUtf8()));
        }
        qputenv("GHOSTCUT_UPDATE_FEED_URL",QUrl::fromLocalFile(feedFile).toString().toUtf8());
        {
            Workspace uw(updateHome);
            CHECK(uw.autoCheckUpdates());
            uw.setAutoCheckUpdates(false);
            CHECK(uw.autoCheckUpdates());
            int prompts=0;
            QObject::connect(uw.updates(),&Updates::promptUpdate,[&]{++prompts;});
            uw.updates()->check(false);
            CHECK(uw.updates()->status()=="available" && uw.updates()->availableVersion()==nextVersion);
            CHECK(uw.updates()->lastChecked()!="Never");
            CHECK(prompts==1);
            // Skipping a version suppresses future background prompts for that same version,
            // while an explicit user check still prompts and clears the skip.
            uw.updates()->skipAvailable();
            CHECK(uw.updates()->skippedVersion()==nextVersion);
            uw.updates()->check(false);
            CHECK(prompts==1);
            uw.updates()->check(true);
            CHECK(prompts==2 && uw.updates()->skippedVersion().isEmpty());
            uw.updates()->skipAvailable();
        }
        {
            // Skipped version persists across restarts; a newer version still prompts in background.
            Workspace uwSkip(updateHome);
            CHECK(uwSkip.updates()->skippedVersion()==nextVersion);
            int prompts=0;
            QObject::connect(uwSkip.updates(),&Updates::promptUpdate,[&]{++prompts;});
            uwSkip.updates()->check(false);
            CHECK(prompts==0);
        }
        {
            QFile f(feedFile); CHECK(f.open(QIODevice::WriteOnly|QIODevice::Truncate));
            f.write(R"(<?xml version="1.0" encoding="utf-8"?><rss version="2.0"><channel><title>GhostCut</title></channel></rss>)");
        }
        {
            Workspace uw2(updateHome);
            uw2.restore();
            CHECK(uw2.autoCheckUpdates());
            CHECK(uw2.updates()->lastChecked()!="Never");
            uw2.updates()->check(true);
            CHECK(uw2.updates()->status()=="up_to_date" && !uw2.updates()->hasUpdate());
        }
        qputenv("GHOSTCUT_UPDATE_FEED_URL","http://insecure.example.invalid/appcast.xml");
        {
            Workspace uw3(base+"/updates-insecure");
            uw3.updates()->check(true);
            CHECK(uw3.updates()->status()=="error" && uw3.updates()->message().contains("HTTPS"));
        }
        qunsetenv("GHOSTCUT_UPDATE_FEED_URL");
    }
    {
        // Virtual Media Folders (bins): create, nest, rename, move assets, search, cycle guard, persist, non-destructive delete + undo/redo.
        Workspace fw(base+"/virtual-folders");
        auto* e=fw.editor();
        CHECK(e->blank());
        e->importFiles({url(dest+"/new.mp4")});
        wait([&]{return !e->importing();});
        CHECK(e->assets().size()==1);
        CHECK(e->nextFolderName()=="Untitled Folder");
        const auto bRoll=e->createFolder("B-Roll");
        CHECK(bRoll.startsWith("bin:") && e->folderName(bRoll)=="B-Roll" && e->parentFolder(bRoll).isEmpty());
        CHECK(!e->blank());
        const auto untitled1=e->createFolder("");
        CHECK(e->folderName(untitled1)=="Untitled Folder");
        const auto untitled2=e->createFolder("");
        CHECK(e->folderName(untitled2)=="Untitled Folder 2");
        const auto drone=e->createFolder("Drone",bRoll);
        CHECK(e->parentFolder(drone)==bRoll && e->folderExists(drone));
        CHECK(!e->moveFolderToFolder(bRoll,drone)); // prevent nesting into own descendant
        CHECK(e->moveMediaToFolder(0,drone));
        CHECK(e->folderFor(0)==drone);
        auto rootItems=e->contents("","");
        bool sawBRoll=false, sawLooseAsset=false;
        for (const auto& v:rootItems) {
            auto m=v.toMap();
            if (m["path"].toString()==bRoll) { sawBRoll=true; CHECK(m["count"].toInt()==1 && m["virtual"].toBool() && !m["missing"].toBool()); }
            if (m["index"].toInt()==0) sawLooseAsset=true;
        }
        CHECK(sawBRoll && !sawLooseAsset);
        auto subItems=e->contents(bRoll,"");
        CHECK(subItems.size()==1 && subItems[0].toMap()["path"].toString()==drone && subItems[0].toMap()["count"].toInt()==1);
        auto leafItems=e->contents(drone,"");
        CHECK(leafItems.size()==1 && leafItems[0].toMap()["index"].toInt()==0);
        auto found=e->contents("","new");
        CHECK(found.size()==1 && found[0].toMap()["index"].toInt()==0 && found[0].toMap()["place"].toString()=="B-Roll / Drone");
        CHECK(e->renameFolder(drone,"Aerial"));
        CHECK(e->folderName(drone)=="Aerial");
        // Verify save & reopen round-trip on Windows:
        CHECK(fw.save(url(dest+"/folders.ghostcut")));
        {
            Workspace fw2(base+"/virtual-folders-reopen");
            CHECK(fw2.open(url(dest+"/folders.ghostcut")));
            auto* e2=fw2.editor();
            CHECK(e2->folderExists(bRoll) && e2->folderExists(drone));
            CHECK(e2->folderName(drone)=="Aerial" && e2->parentFolder(drone)==bRoll);
            CHECK(e2->folderFor(0)==drone);
            CHECK(e2->virtualFolders().size()==4);
        }
        // Import directly into an open virtual folder:
        const auto secondMedia=dest+"/second.mp4";
        CHECK(QFile::copy(dest+"/new.mp4",secondMedia));
        e->importFiles({url(secondMedia)},drone);
        wait([&]{return !e->importing();});
        CHECK(e->assets().size()==2 && e->folderFor(1)==drone);
        // Deleting a virtual folder removes it and its subfolders while keeping media & timeline clips intact:
        CHECK(e->add(0,0,1,0) && e->duration()>0);
        CHECK(e->usage(-1,bRoll)==0);
        e->removeMedia(-1,bRoll);
        CHECK(!e->folderExists(bRoll) && !e->folderExists(drone));
        CHECK(e->folderFor(0).isEmpty() && e->folderFor(1).isEmpty());
        CHECK(!e->assets()[0].toMap()["removed"].toBool() && e->duration()>0);
        // Undo restores both nested virtual folders and asset assignments:
        e->action("Undo",0);
        CHECK(e->folderExists(bRoll) && e->folderExists(drone) && e->folderFor(0)==drone && e->folderFor(1)==drone);
        e->action("Redo",0);
        CHECK(!e->folderExists(bRoll) && e->folderFor(0).isEmpty());
    }
    std::cout<<"Project OK\n";
}
