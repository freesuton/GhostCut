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
