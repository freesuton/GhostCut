#include "Editor.h"
#include <QGuiApplication>
#include <QElapsedTimer>
#include <QThread>
#include <QXmlStreamReader>
#include <QDir>
#include <iostream>
#define CHECK(x) do { if(!(x)){qCritical()<<__LINE__<<#x;exit(1);} }while(false)
static QByteArray run(QStringList args,QString tool="ffmpeg") {
    QProcess p;p.start(media::tool(tool),args);
    CHECK(p.waitForFinished(40000));if(p.exitCode())qWarning()<<p.readAllStandardError();
    CHECK(!p.exitCode());return p.readAllStandardOutput();
}
template<class F> void wait(F fn) {
    QElapsedTimer t;t.start();
    while(!fn()){QCoreApplication::processEvents();QThread::msleep(10);CHECK(t.elapsed()<45000);}
}
int main(int argc,char** argv){
    QGuiApplication app(argc,argv);
    QTemporaryDir dir;
    auto path=[&](QString file){return dir.filePath(file);};
    auto url=[&](QString file){return QUrl::fromLocalFile(path(file));};
    for(auto color:{"red","blue","green"}) {
        run({"-v","error","-f","lavfi","-i",QString("color=%1:s=320x180:r=30:d=2").arg(color),
            "-f","lavfi","-i","sine=frequency=440:duration=2","-c:v","libx264","-c:a","aac",path(QString(color)+".mp4")});
    }
    Editor e;e.frameSize(320,180);
    e.importFiles({url("red.mp4"),url("blue.mp4"),url("green.mp4")});
    wait([&]{return !e.importing();});
    CHECK(e.add(0,0,1,0));CHECK(e.add(1,60,1,0));
    auto render=[&](QString file,QVariantMap options=QVariantMap{}){
        e.exportTo(url(file),false,options);wait([&]{return !e.exporting();});
        qInfo()<<e.status();
        CHECK(QFile::exists(path(file)));
    };
    auto frames=[&](QString file){return run({"-v","error","-i",path(file),"-vf","scale=2:2,format=rgb24","-f","rawvideo","-"});};
    auto id=[&](int i){return e.clips()[i].toMap()["id"].toInt();};
    e.select(id(0),false);e.timing(.5,false,false,{});
    CHECK(e.duration()==180 && e.clips()[1].toMap()["length"]==120);
    e.action("Split",29);
    CHECK(e.clips().size()==6 && e.clips()[4].toMap()["inPoint"].toDouble()==14.5);
    CHECK(e.write(path("half.ghostcut"),dir.path()));
    Editor half;
    CHECK(half.load(path("half.ghostcut"),dir.path()));
    CHECK(half.clips()[4].toMap()["inPoint"].toDouble()==14.5 && half.clips()[5].toMap()["inPoint"].toDouble()==14.5);
    e.action("Undo",0);
    e.timing(1,true,false,{});
    CHECK(e.clips()[1].toMap()["reversed"].toBool());
    e.action("Split",30);CHECK(e.clips().size()==6 && e.clips()[4].toMap()["inPoint"]==15);
    e.action("Undo",0);e.freezeFrame(30);CHECK(e.duration()==240 && e.clips().last().toMap()["freeze"].toBool());
    render("freeze.mp4");CHECK(frames("freeze.mp4").size()==240*12);
    e.action("Undo",0);e.action("Undo",0);e.action("Undo",0);CHECK(e.duration()==120);
    e.select(id(0),false);
    e.timing(1.25,false,false,{0,.3,.7,1,.5,2.});
    CHECK(e.clips()[0].toMap()["ramp"].toList().size()==6);
    render("ramp.mp4");CHECK(frames("ramp.mp4").size()==e.duration()*12);
    render("ramp.fcpxml",{{"format","fcpxml"}});
    QFile rampFile(path("ramp.fcpxml"));
    CHECK(rampFile.open(QIODevice::ReadOnly) && rampFile.readAll().count("<timept ")>4);
    e.action("Undo",0);
    e.transition(id(0),true,"dissolve",.5);
    CHECK(e.duration()==105);
    render("dissolve.mp4");
    auto d=frames("dissolve.mp4");
    CHECK(d.size()==105*12 && uchar(d[52*12])>55 && uchar(d[52*12+2])>55);
    e.transition(id(0),true,"wipe",.5);render("wipe.mp4");
    e.transition(id(0),true,"dipToBlack",.4);render("dip.mp4");
    CHECK(uchar(frames("dip.mp4")[60*12+2])<20);
    e.effect(false,"grade",{{"look","Mono"},{"exposure",.3}});
    e.effect(false,"levels",{{"midtones",1.1}});
    e.effect(false,"hueSaturation",{{"shifts.master.saturation",10}});
    e.effect(true,"eq",{{"cutRumble",true},{"bass",3}});
    e.clipValue(true,"Fade In",.1);e.effect(true,"fadeInCurve",{{"curve","smooth"}});
    auto look=[&](int i){return e.clips()[i].toMap()["effects"].toMap()["grade"].toMap()["look"].toString();};
    e.properties("copyGrade");
    e.effectAction("levels","copy");
    e.properties("reset");
    CHECK(look(0).isEmpty() && e.clips()[1].toMap()["fadeIn"].toInt()==0);
    e.properties("copy");
    e.properties("removeEffects");
    CHECK(!e.effectOptions()["remove"].toBool());
    e.action("Undo",0);
    CHECK(e.effectOptions()["remove"].toBool());
    e.action("Undo",0);
    CHECK(look(0)=="Mono");
    e.select(id(2),false);
    e.properties("pasteGrade");
    CHECK(look(2)=="Mono" && !e.clips()[3].toMap()["effects"].toMap().contains("eq"));
    e.properties("paste");
    CHECK(look(2).isEmpty());
    e.effectAction("levels","paste");
    CHECK(e.clips()[2].toMap()["effects"].toMap()["levels"].toMap()["midtones"].toDouble()==1.1);
    for(int i=0;i<3;++i)e.action("Undo",0);
    e.select(id(0),false);
    render("graded.mp4");auto gray=frames("graded.mp4");
    CHECK(std::abs(uchar(gray[120])-uchar(gray[122]))<8);
    CHECK(e.add(2,0,2,0));
    e.effect(false,"mask",{{"corners",50},{"rotation",25},{"feather",4}});
    render("mask.mp4");
    auto masked=run({"-v","error","-i",path("mask.mp4"),"-frames:v","1","-vf","format=rgb24","-f","rawvideo","-"});
    CHECK(masked.size()==320*180*3);
    CHECK(uchar(masked[3*(90*320+160)+1])>100 && std::abs(uchar(masked[0])-uchar(masked[1]))<12);
    e.effect(false,"greenScreen",{{"threshold",60}});
    e.effect(false,"dropShadow",{{"blur",4}});
    e.trackAction(-2,"Duck",-1);
    render("portrait.mp4",{{"shape","vertical"},{"height",180},{"audio",false}});
    auto info=[&](QString file){return run({"-v","error","-show_streams","-of","json",path(file)},"ffprobe");};
    auto portrait=info("portrait.mp4");
    CHECK(portrait.contains("320") && !portrait.contains("\"audio\""));
    render("mix.wav",{{"format","wav"},{"loudness",-16}});
    CHECK(info("mix.wav").contains("pcm_s24le"));
    e.setHDR(true);render("hlg.mp4");
    auto hdr=info("hlg.mp4");CHECK(hdr.contains("arib-std-b67") && hdr.contains("yuv420p10le") && hdr.contains("hevc"));
    // Phase 7.6: real 10-bit HLG preview proxy & explicit SDR bt709 color signaling.
    wait([&]{return !e.preparing() && !e.preview().isEmpty();});
    CHECK(e.previewInfo()["hdr_preview"].toBool() && e.previewInfo()["color_space"]=="bt2020-hlg");
    auto hdrPreview=run({"-v","error","-show_streams","-of","json",e.preview().toLocalFile()},"ffprobe");
    CHECK(hdrPreview.contains("arib-std-b67") && hdrPreview.contains("yuv420p10le") && hdrPreview.contains("hevc"));
    auto sdrInfo=info("dissolve.mp4");
    CHECK(sdrInfo.contains("bt709"));
    e.action("Marker",15);
    render("timeline.fcpxml",{{"format","fcpxml"}});
    QFile f(path("timeline.fcpxml"));CHECK(f.open(QIODevice::ReadOnly));
    auto xmlBytes=f.readAll();
    CHECK(xmlBytes.contains("FFVideoFormat180p30") && xmlBytes.contains("9-18-9 (Rec. 2020 HLG)"));
    CHECK(xmlBytes.contains("tcFormat=\"NDF\"") && xmlBytes.contains("audioLayout=\"stereo\""));
    CHECK(xmlBytes.contains("<asset-clip ") && xmlBytes.contains("<transition name=\"Cross Dissolve\""));
    CHECK(xmlBytes.contains("lane=\"1\"") && xmlBytes.contains("<marker "));
    QXmlStreamReader xml(xmlBytes);while(!xml.atEnd())xml.readNext();CHECK(!xml.hasError());
    CHECK(e.write(path("effects.ghostcut"),dir.path()));
    Editor copy;CHECK(copy.load(path("effects.ghostcut"),dir.path()) && !copy.restricted() && copy.hdr());
    CHECK(copy.clips()[0].toMap()["effects"].toMap()["grade"].toMap()["look"]=="Mono");
    e.setHDR(false);
    e.addSolid(10);CHECK(e.clips().last().toMap()["solid"].toBool());
    render("solid.mp4");
    wait([&]{return !e.preparing();});CHECK(!e.preview().isEmpty());
    run({"-v","error","-f","lavfi","-i","color=red:s=320x180:r=30:d=1","-f","lavfi","-i","color=blue:s=320x180:r=30:d=1",
        "-filter_complex","[0][1]concat=n=2:v=1:a=0","-c:v","libx264",path("sequence.mp4")});
    Editor backwards;backwards.frameSize(320,180);
    backwards.importFiles({url("sequence.mp4")});
    wait([&]{return !backwards.importing();});
    CHECK(backwards.add(0,0,1,0));
    backwards.timing(.5,false,false,{});
    backwards.action("Split",59);
    backwards.exportTo(url("half.mp4"));wait([&]{return !backwards.exporting();});
    auto slow=frames("half.mp4");
    CHECK(slow.size()==120*12 && uchar(slow[59*12])>200 && uchar(slow[60*12+2])>200);
    backwards.action("Undo",0);backwards.action("Undo",0);
    backwards.timing(1,true,false,{});
    backwards.exportTo(url("backwards.mp4"));wait([&]{return !backwards.exporting();});
    auto reversed=frames("backwards.mp4");
    CHECK(reversed.size()==60*12 && uchar(reversed[2])>200 && uchar(reversed[59*12])>200);
    QFile lut(path("invert.cube"));CHECK(lut.open(QIODevice::WriteOnly));
    lut.write("LUT_3D_SIZE 2\n1 1 1\n0 1 1\n1 0 1\n0 0 1\n1 1 0\n0 1 0\n1 0 0\n0 0 0\n");
    lut.close();CHECK(media::validCube(lut.fileName()));
    backwards.loadLook(url("invert.cube"));
    backwards.exportTo(url("inverted.mp4"));wait([&]{return !backwards.exporting();});
    auto lutFrames=frames("inverted.mp4");
    CHECK(lutFrames.size()==60*12 && uchar(lutFrames[0])>200 && uchar(lutFrames[2])<30);
    // Phase 7.6: Hue/Saturation leaves neutral grey untouched when shifting Reds, and HLG->SDR tone mapping works.
    run({"-v","error","-f","lavfi","-i","color=0x808080:s=320x180:r=30:d=1","-c:v","libx264",path("grey.mp4")});
    Editor colorTest;colorTest.frameSize(320,180);
    colorTest.importFiles({url("grey.mp4"),url("hlg.mp4")});
    wait([&]{return !colorTest.importing();});
    CHECK(colorTest.add(0,0,1,0));
    colorTest.select(colorTest.clips().first().toMap()["id"].toInt(),false);
    colorTest.effect(false,"hueSaturation",{{"shifts.reds.hue",120},{"shifts.reds.saturation",100}});
    colorTest.exportTo(url("grey-check.mp4"));wait([&]{return !colorTest.exporting();});
    auto gf=frames("grey-check.mp4");
    CHECK(gf.size()==30*12 && std::abs(uchar(gf[0])-uchar(gf[1]))<4 && std::abs(uchar(gf[1])-uchar(gf[2]))<4);
    colorTest.action("Delete",0);
    CHECK(colorTest.add(1,0,1,0));
    colorTest.exportTo(url("hlg-to-sdr.mp4"));wait([&]{return !colorTest.exporting();});
    auto mapped=info("hlg-to-sdr.mp4");
    CHECK(mapped.contains("bt709") && frames("hlg-to-sdr.mp4").size()>0);
    qInfo()<<"Effects OK";
}
