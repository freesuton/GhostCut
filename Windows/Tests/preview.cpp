#include "Editor.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDir>
#include <QThread>
#include <QtEndian>
#include <cmath>

#define VERIFY(x) do {if(!(x)){qCritical()<<__LINE__<<#x;exit(1);}} while(false)

QByteArray ffmpeg(QStringList args) {
    QProcess p;
    p.start(media::tool("ffmpeg"),QStringList{"-nostdin","-v","error"}+args);
    VERIFY(p.waitForFinished(30000));
    if (p.exitCode()) qCritical()<<p.readAllStandardError();
    VERIFY(!p.exitCode());
    return p.readAllStandardOutput();
}

template<class F> void wait(F done){
    QElapsedTimer t;t.start();
    while(!done()) {
        QCoreApplication::processEvents();
        VERIFY(t.elapsed()<40000);
        QThread::msleep(5);
    }
}
void checkMovie(QString file,bool reverse=false) {
    auto pixels=ffmpeg({"-i",file,"-vf","scale=1:1","-pix_fmt","gray","-f","rawvideo","pipe:1"});
    auto audio=ffmpeg({"-i",file,"-ar","48000","-ac","1","-f","s16le","pipe:1"});
    VERIFY(pixels.size()==425 && std::abs(audio.size()/2-816000)<1024);
    QList<int> white;
    for(int i=0;i<425;++i) if(uchar(pixels[i])>150) white<<i;
    qInfo()<<"Flashes"<<white;
    for (int i=0;i<425;++i) {
        int at=reverse?424-i:i;
        bool on=(at>=200 && at<204) || (at>=397 && at<400);
        VERIFY(on?uchar(pixels[i])>220:uchar(pixels[i])<35);
        double volume=0;
        for (int j=400;j<1520;++j) volume+=std::abs(int(qFromLittleEndian<qint16>(audio.constData()+2*(i*1920+j))));
        VERIFY(on?volume>500000:volume<100000);
    }
}
int main(int argc,char**argv) {
    QCoreApplication app(argc,argv);
    QTemporaryDir dir;
    auto path=dir.filePath("接缝 test.mp4");
    ffmpeg({"-f","lavfi","-i","color=black:s=160x90:r=25:d=17,drawbox=color=white:t=fill:enable='between(n,200,203)+between(n,397,399)'",
            "-f","lavfi","-i","aevalsrc=0.4*sin(2*PI*440*t)*(between(t\\,8\\,8.16)+between(t\\,15.88\\,16)):s=48000:d=17",
            "-c:v","libx264","-preset","ultrafast","-c:a","aac",path});
    auto original=QFileInfo(path).size();
    Editor e;
    e.setRate(25);e.frameSize(160,90);
    e.importFiles({QUrl::fromLocalFile(path)});
    wait([&]{return !e.importing();});
    QElapsedTimer timer;timer.start();
    VERIFY(e.add(0,0,1,0));
    VERIFY(e.liveSource()==QUrl::fromLocalFile(path) && e.preparing());
    qInfo()<<"Source available ms"<<timer.elapsed();
    wait([&]{return !e.preparing();});
    qInfo()<<"Cold render ms"<<timer.restart()<<e.previewInfo();
    VERIFY(e.previewInfo()["segments"]==3 && e.previewInfo()["completed"]==3);
    VERIFY(e.previewInfo()["parallel_workers"].toInt()>=2);
    checkMovie(e.preview().toLocalFile());
    e.action("Split",200);
    VERIFY(e.liveSource().isEmpty());
    wait([&]{return !e.preparing();});
    VERIFY(e.previewInfo()["cache_hits"].toInt()>=2);
    qInfo()<<"After split"<<e.previewInfo();
    e.select(e.clips().first().toMap()["id"].toInt(),false);
    e.applyTransform({{"scale",1.25}});
    wait([&]{return !e.preparing();});
    VERIFY(e.previewInfo()["cache_hits"]==2);
    e.action("Undo",0);
    wait([&]{return !e.preparing();});
    VERIFY(e.previewInfo()["cache_hits"]==3);
    e.action("Undo",0);
    wait([&]{return !e.preparing();});
    VERIFY(e.previewInfo()["cache_hits"]==3);
    auto first=e.clips().first().toMap()["id"].toInt();
    e.select(first,false);
    e.applyTransform({{"scale",1.25}});
    VERIFY(!e.liveSource().isEmpty());
    wait([&]{return e.previewInfo().contains("encoder");});
    e.action("Undo",0);
    wait([&]{return !e.preparing();});
    VERIFY(e.previewInfo()["cache_hits"]==3);
    checkMovie(e.preview().toLocalFile());
    e.select(first,false);
    e.timing(1,true,false,{});
    wait([&]{return !e.preparing();});
    VERIFY(e.liveSource().isEmpty());
    VERIFY(e.previewInfo()["segments"].toInt()>=3);
    checkMovie(e.preview().toLocalFile(),true);
    VERIFY(QFileInfo(path).size()==original);
    auto cancelled=dir.filePath("cancelled.mp4");
    e.exportTo(QUrl::fromLocalFile(cancelled));
    VERIFY(e.exporting());
    e.cancelExport();
    wait([&]{return !e.exporting();});
    VERIFY(!QFileInfo::exists(cancelled));
    auto output=dir.filePath("export.mp4");
    e.exportTo(QUrl::fromLocalFile(output));
    wait([&]{return !e.exporting();});
    qInfo()<<e.status();
    VERIFY(QFileInfo::exists(output));
    checkMovie(output,true);
    auto excerpt=dir.filePath("excerpt.mp4");
    e.range(190,true);e.range(213,false);
    e.exportTo(QUrl::fromLocalFile(excerpt),true,{{"audio",false},{"shape","square"},{"height",100}});
    wait([&]{return !e.exporting();});
    VERIFY(QFileInfo::exists(excerpt));
    auto cropped=ffmpeg({"-i",excerpt,"-pix_fmt","gray","-f","rawvideo","pipe:1"});
    VERIFY(cropped.size()==23*100*100);

    // Exercise the large MP4 path with actual linked cuts and many FFmpeg inputs.
    e.select(first,false);
    e.timing(1,true,false,{}); // Toggle reverse back off.
    VERIFY(!e.liveSource().isEmpty());
    for (int i=1;i<=25;++i) e.action("Split",i*10);
    VERIFY(e.clips().size()==52);
    auto multicut=dir.filePath("multicut.mp4");
    e.exportTo(QUrl::fromLocalFile(multicut));
    wait([&]{return !e.exporting();});
    qInfo()<<"Multicut"<<e.status();
    VERIFY(QFileInfo::exists(multicut));
    checkMovie(multicut);

    gc::State state;
    state.rate=25;
    Asset a;a.video=true;a.metadata["fps"]=25;
    gc::Clip left{1,0,1,0,200,0,425},right{2,0,1,200,225,200,425};
    right.transition="dissolve";
    state.clips={left,right};
    VERIFY(preview::partition(state,{a}).size()==1);
    // A nominal boundary just before the cut must not shorten the outgoing handle.
    left.length=201;right.start=201;--right.length;
    state.clips={left,right};
    VERIFY(preview::partition(state,{a}).size()==1);
    right.transition.clear();
    state.clips={left,right};state.captionTrack="{}";
    VERIFY(preview::partition(state,{a}).size()==1);
    state.captionTrack.clear();
    state.clips.clear();
    for(int i=0;i<500;++i) state.clips.push_back({i+1,0,1,i,1,0,425});
    auto many=preview::partition(state,{a});
    int pos=0;
    for(const auto& p:many) {
        VERIFY(p.begin==pos && p.end>pos && p.clips.size()<=32);
        pos=p.end;
    }
    VERIFY(pos==500);
    auto data=std::make_shared<gc::CameraPath>();
    data->data={{"start",0},{"end",8},{"zoom",1.},{"samples",QJsonArray{
        QJsonObject{{"time",0},{"x",.125}},QJsonObject{{"time",4},{"y",-.25}}}}};
    left.length=200;
    left.stabilization=data;
    auto t=analysis::projection(left,25,1.,0);
    auto u=analysis::projection(left,25,1.,100);
    VERIFY(t.size()==9 && std::abs(t[2].toDouble()-.125)<1e-6);
    VERIFY(u.size()==9 && std::abs(u[5].toDouble()+.25)<1e-6);
    data->data["samples"]=QJsonArray{QJsonObject{{"time",0},{"quad",QJsonObject{
        {"tl",QJsonArray{-.4,-.5}},{"tr",QJsonArray{.4,-.5}}}}}};
    auto p=analysis::projection(left,25,1.,0);
    VERIFY(p.size()==9 && std::abs(p[2].toDouble()-.1)<1e-6 && std::abs(p[7].toDouble())>.01);
    VERIFY(std::abs((p[1].toDouble()+p[2].toDouble())/(p[7].toDouble()+1))<1e-6);

    // Phase 9: Stateless visual effects & static transform partitioning vs animated transform / audio EQ indivisibility.
    {
        gc::State graded;
        graded.rate=25;
        Asset va; va.video=true; va.audio=true; va.frames=425; va.path=path;
        va.metadata={{"width",160},{"height",90},{"fps",25.0},{"duration",17.0},{"transfer","bt709"}};
        gc::Clip vclip{1,0,1,0,425,0,425};
        vclip.transform.scale=1.25;
        vclip.effects=R"({"grade":{"on":true,"look":"Mono"}})";
        graded.clips={vclip};
        VERIFY(preview::partition(graded,{va}).size()==3);
        // Animated transform must remain indivisible.
        vclip.transform.zoom=gc::Move{};
        graded.clips={vclip};
        VERIFY(preview::partition(graded,{va}).size()==1);
        // Audio EQ has temporal IIR state and must remain indivisible.
        gc::Clip aclip{2,0,-1,0,425,0,425};
        aclip.effects=R"({"eq":{"on":true,"bass":3}})";
        graded.clips={aclip};
        VERIFY(preview::partition(graded,{va}).size()==1);

        // Phase 9: Expanded DirectPlan for trimmed, attenuated, and muted single clips.
        gc::State directState;
        directState.rate=25;
        directState.tracks[1]={};
        directState.tracks[-1]={};
        gc::Clip dv{1,0,1,0,200,50,425};
        gc::Clip da{2,0,-1,0,200,50,425};
        da.gain=-6.0;
        directState.clips={dv,da};
        const auto plan=preview::directPlan(directState,{va});
        VERIFY(!plan.source.isEmpty() && plan.inFrame==50 && plan.durationFrames==200);
        VERIFY(!plan.audioMuted && std::abs(plan.audioGain-std::pow(10.0,-6.0/20.0))<1e-4);
        // Muted audio track stays direct-playable with audioMuted=true.
        directState.tracks[-1].muted=true;
        const auto mutedPlan=preview::directPlan(directState,{va});
        VERIFY(!mutedPlan.source.isEmpty() && mutedPlan.audioMuted);
        // Positive gain > 0 dB requires FFmpeg limiter/mix (not direct).
        directState.tracks[-1].muted=false;
        directState.clips[1].gain=6.0;
        VERIFY(preview::directPlan(directState,{va}).source.isEmpty());
    }

    // Phase 9: Parallel duplicate-segment hash safety & live grade/mask interim preview.
    {
        Editor pe;
        pe.setRate(25); pe.frameSize(160,90);
        pe.importFiles({QUrl::fromLocalFile(path)});
        wait([&]{return !pe.importing();});
        // Add two identical 8-second (200-frame) segments back-to-back to exercise concurrent identical segment hashing.
        VERIFY(pe.add(0,0,1,0));
        pe.action("Split",200);
        auto clips=pe.clips();
        pe.select(clips.last().toMap()["id"].toInt(),false);
        pe.action("Delete",0);
        pe.select(pe.clips().first().toMap()["id"].toInt(),false);
        pe.duplicate();
        VERIFY(pe.duration()==400);
        wait([&]{return !pe.preparing();});
        VERIFY(pe.previewInfo()["status"]=="ready" && pe.previewInfo()["segments"]==2);
        // Verify basic exposure/contrast grade keeps layer_preview enabled and populates liveGrade in layersAt.
        pe.select(pe.clips().first().toMap()["id"].toInt(),false);
        pe.effect(false,"grade",{{"on",true},{"exposure",0.5},{"contrast",0.2}});
        VERIFY(pe.previewInfo()["layer_preview"].toBool());
        const auto layers=pe.layersAt(10,{});
        VERIFY(!layers.isEmpty() && layers.first().toMap()["liveGrade"].toMap()["brightness"].toDouble()>0.1);
        wait([&]{return !pe.preparing();});
        VERIFY(pe.previewInfo()["status"]=="ready");
    }
    return 0;
}
