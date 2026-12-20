#include "Editor.h"
#include <QGuiApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QDir>
#include <cmath>

#define VERIFY(test) do {if(!(test)){qCritical()<<__LINE__<<#test;exit(1);}} while(false)
static QByteArray ffmpeg(QStringList args) {
    QProcess p;p.start(media::tool("ffmpeg"),QStringList{"-v","error"}+args);
    VERIFY(p.waitForFinished(45000));
    if(p.exitCode())qCritical()<<p.readAllStandardError();
    VERIFY(!p.exitCode());return p.readAllStandardOutput();
}
template<class F> void wait(F ready) {
    QElapsedTimer timer;timer.start();
    while(!ready()){
        QCoreApplication::processEvents();
        QThread::msleep(10);
        VERIFY(timer.elapsed()<90000);
    }
}
int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir dir;
    auto file=[&](QString name){return dir.filePath(name);};
    auto url=[&](QString name){return QUrl::fromLocalFile(file(name));};
    ffmpeg({"-f","lavfi","-i","testsrc2=size=384x232:rate=30:duration=3,trim=end_frame=1,loop=loop=89:size=1:start=0,setpts=N/30/TB","-f","lavfi","-i","anoisesrc=d=3:r=48000:seed=35",
        "-vf","crop=320:180:32+8*sin(1.57*n):26+6*cos(1.57*n)","-c:v","libx264","-c:a","aac",file("旅行 clip.mp4")});
    Editor e;e.frameSize(320,180);
    e.importFiles({url("旅行 clip.mp4")});wait([&]{return !e.importing();});
    VERIFY(e.add(0,0,1,0));
    auto clip=[&]{return e.clips().first().toMap();};
    int id=clip()["id"].toInt();
    e.select(id,false);
    e.drag(id,-1,15,0,0,true);e.drag(id,1,-15,0,0,true);
    VERIFY(clip()["length"]==60);
    auto finish=[&]{
        wait([&]{return e.analysis()["count"].toInt()==0;});
        qInfo()<<e.analysis()["cameraError"]<<e.analysis()["audioError"];
        VERIFY(e.analysis()["cameraError"].toString().isEmpty());
        VERIFY(e.analysis()["audioError"].toString().isEmpty());
    };
    auto render=[&](QString name,bool audio=false){
        e.exportTo(url(name),false,audio?QVariantMap{{"format","wav"}}:QVariantMap{});
        wait([&]{return !e.exporting();});
        qInfo()<<e.status();VERIFY(QFileInfo::exists(file(name)));
    };
    auto path=[&]{return clip()["stabilization"].toMap();};
    e.stabilize("start",{{"mode","Translation"}});e.cancelAnalysis();finish();
    VERIFY(path().isEmpty());
    e.stabilize("start",{{"mode","Translation"}});finish();
    VERIFY(path()["covers"].toBool() && path()["zoom"].toDouble()>1);
    auto jitter=[&](QString name,int skip){
        auto raw=ffmpeg({"-i",file(name),"-vf","crop=240:120,format=gray","-f","rawvideo","-"});
        const int stride=240*120;
        VERIFY(raw.size()>=(skip+55)*stride);
        double change=0;
        for(int j=(skip+5)*stride;j<(skip+55)*stride;++j)change+=std::abs(int(uchar(raw[j]))-int(uchar(raw[j-stride])));
        return change/(50*stride);
    };
    double before=jitter("旅行 clip.mp4",15);
    render("translation.mp4");
    double steady=jitter("translation.mp4",15);
    qInfo()<<"Mean frame change"<<before<<steady;
    VERIFY(before>3 && steady<before*.5);
    for(auto mode:{"Similarity","Perspective"}){
        e.stabilize("adjust",{{"mode",mode},{"strength",.95}});finish();
        VERIFY(path()["settings"].toMap()["mode"]==mode);
        render(QString(mode)+".mp4");
        auto change=jitter(QString(mode)+".mp4",15);
        qInfo()<<mode<<"mean frame change"<<change;
        VERIFY(change<before*.6);
    }
    // Verify DaVinci-aligned Cropping Ratio ceiling on fast-jitter clip (~6.7% shake -> max zoom ~1.074).
    {
        e.stabilize("adjust",{{"mode","Similarity"},{"strength",1.0},{"smooth",0.6},{"croppingRatio",0.50},{"autoZoom",true}});finish();
        const double zoom50=path()["zoom"].toDouble();
        e.stabilize("adjust",{{"mode","Similarity"},{"strength",1.0},{"smooth",0.6},{"croppingRatio",0.96},{"autoZoom",true}});finish();
        const double zoom96=path()["zoom"].toDouble();
        e.stabilize("adjust",{{"mode","Similarity"},{"strength",1.0},{"smooth",0.6},{"croppingRatio",1.00},{"autoZoom",true}});finish();
        const double zoom100=path()["zoom"].toDouble();
        qInfo()<<"Fast-jitter Cropping Ratio zooms (0.50 / 0.96 / 1.00):"<<zoom50<<zoom96<<zoom100;
        VERIFY(zoom50>1.06);
        VERIFY(zoom96<=1.0/0.96+1e-3 && zoom96<zoom50-0.01);
        VERIFY(std::abs(zoom100-1.0)<1e-3);
        // Verify rapid back-to-back adjust calls preserve earlier parameters and never drop the latest value.
        e.stabilize("adjust",{{"smooth",0.65}});
        e.stabilize("adjust",{{"croppingRatio",0.95}});
        finish();
        auto rapid=path()["settings"].toMap();
        VERIFY(std::abs(rapid["smooth"].toDouble()-0.65)<1e-6);
        VERIFY(std::abs(rapid["croppingRatio"].toDouble()-0.95)<1e-6);
        // Restore normal settings for remaining tests.
        e.stabilize("adjust",{{"mode","Similarity"},{"strength",0.95},{"smooth",0.25},{"croppingRatio",0.50},{"autoZoom",true}});finish();
    }
    // Verify realistic multi-frequency handheld sway + bob clip: Cropping Ratio sweep, Smooth sweep, and L1 path optimization.
    {
        ffmpeg({"-f","lavfi","-i","testsrc2=size=448x252:rate=30:duration=4,trim=end_frame=1,loop=loop=119:size=1:start=0,setpts=N/30/TB",
            "-vf","crop=320:180:64+24*sin(0.11*n)+6*sin(1.3*n):36+18*cos(0.19*n)+5*cos(1.1*n)","-c:v","libx264",file("handheld.mp4")});
        Editor h;h.frameSize(320,180);
        h.importFiles({url("handheld.mp4")});wait([&]{return !h.importing();});
        VERIFY(h.add(0,0,1,0));
        int hid=h.clips().first().toMap()["id"].toInt();
        h.select(hid,false);
        auto hfinish=[&]{wait([&]{return h.analysis()["count"].toInt()==0;});VERIFY(h.analysis()["cameraError"].toString().isEmpty());};
        auto hzoom=[&]{return h.clips().first().toMap()["stabilization"].toMap()["zoom"].toDouble();};
        h.stabilize("start",{{"mode","Similarity"},{"smooth",0.25},{"croppingRatio",0.50},{"strength",1.0},{"autoZoom",true}});hfinish();
        const double z50=hzoom();
        h.stabilize("adjust",{{"croppingRatio",0.25}});hfinish();
        const double z25=hzoom();
        h.stabilize("adjust",{{"croppingRatio",0.75}});hfinish();
        const double z75=hzoom();
        h.stabilize("adjust",{{"croppingRatio",0.90}});hfinish();
        const double z90=hzoom();
        h.stabilize("adjust",{{"croppingRatio",1.00}});hfinish();
        const double z100=hzoom();
        qInfo()<<"Handheld Cropping Ratio sweep (0.25/0.50/0.75/0.90/1.00):"<<z25<<z50<<z75<<z90<<z100;
        VERIFY(z25>z50 && z50>z75 && z75>z90 && z90>z100);
        VERIFY(z75<=1.0/0.75+1e-3 && z90<=1.0/0.90+1e-3 && std::abs(z100-1.0)<1e-3);
        h.stabilize("adjust",{{"croppingRatio",0.50},{"smooth",0.00}});hfinish();
        const double zs0=hzoom();
        h.stabilize("adjust",{{"smooth",0.25}});hfinish();
        const double zs25=hzoom();
        h.stabilize("adjust",{{"smooth",0.75}});hfinish();
        const double zs75=hzoom();
        qInfo()<<"Handheld Smooth sweep (0.00/0.25/0.75):"<<zs0<<zs25<<zs75;
        VERIFY(std::abs(zs0-1.0)<1e-3 && zs25>1.08 && zs75>zs25+0.02);
        h.stabilize("adjust",{{"smooth",0.40},{"croppingRatio",0.50},{"optimizePath",false}});hfinish();
        const double zNoL1=hzoom();
        h.stabilize("adjust",{{"optimizePath",true}});hfinish();
        const double zL1=hzoom();
        qInfo()<<"Handheld L1 off vs on zoom:"<<zNoL1<<zL1;
        VERIFY(std::abs(zL1-zNoL1)>0.002);
    }
    auto key=e.strengthKey(id,30);
    VERIFY(!key.isEmpty() && !key["has"].toBool());
    QVariantMap point{{"time",key["time"]},{"value",.6}};
    e.stabilize("adjust",{{"keys",QVariantList{point}}});finish();
    VERIFY(e.strengthKey(id,30)["has"].toBool() && e.strengthKey(id,30)["value"]==.6);
    e.stabilize("toggle");VERIFY(!path()["enabled"].toBool());
    e.action("Undo",0);VERIFY(path()["enabled"].toBool());
    bool prompt=false;int prompts=0;
    QObject::connect(&e,&Editor::rangeChangedForStabilization,[&](int count,bool outside){++prompts;prompt=count==1 && outside;});
    e.drag(id,1,10,0,0,true);VERIFY(!path()["covers"].toBool() && prompt);
    e.stabilize("range");finish();VERIFY(path()["covers"].toBool());
    e.action("Undo",0);VERIFY(!path()["covers"].toBool());
    e.action("Undo",0);VERIFY(path()["covers"].toBool() && prompts==1);
#ifdef TEST_BANDIT
    e.separate("voice");e.cancelAnalysis();finish();
    VERIFY(e.analysis()["mode"]=="");
    e.separate("voice");
    render("voice.wav",true);
    finish();
    VERIFY(e.analysis()["mode"]=="voice");
    e.separate("background");VERIFY(e.analysis()["count"]==0);
    render("background.wav",true);
    auto audio=[&](QString name){return ffmpeg({"-i",file(name),"-f","s16le","-"});};
    auto voice=audio("voice.wav"),bg=audio("background.wav");
    e.timing(1,true,false,{});
    VERIFY(e.analysis()["count"]==0 && path()["covers"].toBool());
    render("reverse.wav",true);
    auto backwards=audio("reverse.wav");
    VERIFY(backwards.size()==bg.size());
    for(int i=0;i<60*1600;++i){
        int src=(15*1600+i)*4,dst=(15*1600+60*1600-1-i)*4;
        VERIFY(bg.mid(src,4)==backwards.mid(dst,4));
    }
    e.action("Undo",0);
    VERIFY(voice!=bg && voice.size()==bg.size());
    e.separate("");VERIFY(e.analysis()["mode"]=="");
    e.action("Undo",0);VERIFY(e.analysis()["mode"]=="background");
#endif
    prompt=false;
    e.action("Split",45);VERIFY(!prompt && prompts==1);
    VERIFY(e.clips().size()==4 && e.analysis()["count"]==0);
    VERIFY(e.write(file("edit.ghostcut"),dir.path()));
    Editor loaded;VERIFY(loaded.load(file("edit.ghostcut"),dir.path()));
    VERIFY(!loaded.restricted());loaded.resume();
    VERIFY(loaded.analysis()["count"]==0);
    VERIFY(loaded.clips().first().toMap()["stabilization"].toMap()["covers"].toBool());
    wait([&]{return !loaded.preparing();});
    qInfo()<<loaded.status();
    VERIFY(!loaded.preview().isEmpty());
#ifdef TEST_BANDIT
    render("split.wav",true);
    VERIFY(audio("split.wav")==bg);
#endif
    e.stabilize("reset");VERIFY(path().empty());
    e.select(id,false);
    auto all=e.clips();
    for(auto item:all) {
        auto c=item.toMap();
        if(c["track"].toInt()>0 && c["id"]!=id)e.select(c["id"].toInt(),true);
    }
    e.stabilize("start",{{"mode","Translation"},{"cameraLock",true}});finish();
    for(auto item:e.clips())if(item.toMap()["track"].toInt()>0)
        VERIFY(item.toMap()["stabilization"].toMap()["settings"].toMap()["cameraLock"].toBool());
}
