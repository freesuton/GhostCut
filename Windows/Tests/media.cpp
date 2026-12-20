#include "Editor.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QtEndian>
#include <QFileInfo>
#include <QThread>
#include <iostream>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << " failed " << #x << "\n"; std::exit(1); } } while (false)

QByteArray ffmpeg(QStringList args) {
    QProcess p;
    p.start(media::tool("ffmpeg"),QStringList{"-v","error","-nostdin"}+args);
    CHECK(p.waitForFinished(30000));
    if (p.exitCode()) std::cerr << p.readAllStandardError().constData();
    CHECK(!p.exitCode());
    return p.readAllStandardOutput();
}
template<class Predicate> void wait(Predicate done) {
    QElapsedTimer clock;
    clock.start();
    while (!done()) {
        QCoreApplication::processEvents();
        CHECK(clock.elapsed()<40000);
        QThread::msleep(10);
    }
}

// Align a flash and an audio cue to a frame boundary, then cut across it.
// The test measures the decoded result, not just container metadata.
void delivery4K() {
    QTemporaryDir dir;
    CHECK(dir.isValid());
    auto input=dir.filePath("同步源.mp4");
    ffmpeg({"-f","lavfi","-i","color=black:s=3840x2160:r=25:d=1,drawbox=color=white:t=fill:enable='between(n,10,14)'",
            "-f","lavfi","-i","aevalsrc=0.4*sin(2*PI*440*t)*between(t\\,0.4\\,0.6):s=48000:d=1",
            "-c:v","libx264","-threads","4","-preset","ultrafast","-c:a","aac",input});
    Editor e;
    e.setRate(25);
    e.frameSize(3840,2160);
    e.importFiles({QUrl::fromLocalFile(input)});
    wait([&]{return !e.importing();});
    CHECK(e.add(0,0,1,0) && e.duration()==25);
    e.action("Split",10);
    CHECK(e.clips().size()==4);
    QElapsedTimer elapsed;
    elapsed.start();
    wait([&]{return !e.preparing();});
    qInfo()<<"UHD proxy ms"<<elapsed.restart();
    auto output=dir.filePath("剪辑 4K.mp4");
    e.exportTo(QUrl::fromLocalFile(output));
    wait([&]{return !e.exporting();});
    qInfo()<<"UHD export ms"<<elapsed.elapsed();
    CHECK(QFileInfo::exists(output));
    for (const auto& file:{e.preview().toLocalFile(),output}) {
        QProcess probe;
        probe.start(media::tool("ffprobe"),{"-v","error","-select_streams","v:0","-show_entries",
                    "stream=width,height,avg_frame_rate","-of","json",file});
        CHECK(probe.waitForFinished() && probe.exitCode()==0);
        auto streams=QJsonDocument::fromJson(probe.readAllStandardOutput()).object()["streams"].toArray();
        CHECK(streams.size()==1);
        auto info=streams.first().toObject();
        CHECK(info["width"]==(file==output?3840:960) && info["height"]==(file==output?2160:540));
        CHECK(info["avg_frame_rate"]=="25/1");
        auto luma=ffmpeg({"-i",file,"-vf","scale=1:1","-pix_fmt","gray","-f","rawvideo","pipe:1"});
        auto pcm=ffmpeg({"-i",file,"-ar","48000","-ac","1","-f","s16le","pipe:1"});
        CHECK(luma.size()==25 && std::abs(pcm.size()/2-48000)<1024);
        for(int f=0;f<25;++f) {
            bool cue=f>=10 && f<15;
            int level=static_cast<unsigned char>(luma[f]);
            CHECK(cue?level>225:level<30);
            // Sample the centre of each frame, away from AAC ringing at the edges.
            double sum=0;
            for(int i=480;i<1440;++i) {
                auto sample=qFromLittleEndian<qint16>(pcm.constData()+2*(f*1920+i));
                sum+=std::abs(int(sample));
            }
            CHECK(cue?sum/960>1000:sum/960<200);
        }
    }
}

int main(int argc,char**argv) {
    QCoreApplication app(argc,argv);
    if (app.arguments().contains("--uhd")) {delivery4K();return 0;}
    QTemporaryDir temp;
    CHECK(temp.isValid());
    auto movie=temp.filePath("sample 旅行.mp4");
    auto photo=temp.filePath("overlay.png");
    auto sound=temp.filePath("sound.wav");
    ffmpeg({"-f","lavfi","-i","color=red:s=480x270:r=30:d=2","-f","lavfi","-i","sine=frequency=400:duration=2",
            "-c:v","libx264","-c:a","aac",movie});
    ffmpeg({"-f","lavfi","-i","color=blue:s=480x270","-frames:v","1",photo});
    ffmpeg({"-f","lavfi","-i","sine=frequency=800:duration=1",sound});
    auto rotated=media::probe("phone.mov",R"({"format":{"duration":"2"},"streams":[{"codec_type":"video","width":1920,"height":1080,"side_data_list":[{"rotation":-90}]}]})");
    CHECK(rotated.metadata["width"]==1080 && rotated.metadata["height"]==1920);
    Editor e;
    QObject::connect(&e,&Editor::statusChanged,[&]{std::cout << e.status().toStdString() << std::endl;});
    e.importFiles({QUrl::fromLocalFile(movie),QUrl::fromLocalFile(photo),QUrl::fromLocalFile(sound)});
    wait([&]{return e.assets().size()==3;});
    CHECK(e.add(0,0,1,0));
    CHECK(e.duration()==60 && e.clips().size()==2);
    e.action("Split",30);
    CHECK(e.clips().size()==4);
    e.action("Undo",0);
    CHECK(e.clips().size()==2);
    CHECK(e.add(1,30,2,0));
    auto id=e.clips().last().toMap()["id"].toInt();
    e.drag(id,1,-135,0,0,true);
    CHECK(e.add(2,60,1,0));
    CHECK(e.duration()==90);
    wait([&]{return !e.preparing();});
    CHECK(QFileInfo::exists(e.preview().toLocalFile()));
    wait([&]{return !e.assets()[0].toMap()["strip"].toUrl().isEmpty();});
    for (auto item : e.assets()) {
        auto a=item.toMap();
        if (a["video"].toBool()) CHECK(QFileInfo::exists(a["thumbnail"].toUrl().toLocalFile()));
        if (a["audio"].toBool()) CHECK(QFileInfo::exists(a["waveform"].toUrl().toLocalFile()));
    }
    auto output=temp.filePath("edited 视频.mp4");
    e.exportTo(QUrl::fromLocalFile(output));
    wait([&]{return !e.exporting();});
    CHECK(QFileInfo::exists(output));
    for (auto path : {e.preview().toLocalFile(),output}) {
        auto frames=ffmpeg({"-i",path,"-vf","scale=1:1","-f","rawvideo","-pix_fmt","rgb24","pipe:1"});
        CHECK(frames.size()==90*3);
        for (int f=0;f<90;++f) {
            auto rgb=(const unsigned char*)frames.data()+f*3;
            if (f>=60) CHECK(rgb[0]<15 && rgb[2]<15);
            else if (f>=30 && f<45) CHECK(rgb[2]>200 && rgb[0]<15);
            else CHECK(rgb[0]>200 && rgb[2]<15);
        }
        auto audio=ffmpeg({"-i",path,"-ar","48000","-ac","1","-f","s16le","pipe:1"});
        CHECK(std::abs(audio.size()/2-144000)<1024);
        // An inserted audio-only clip must start in the third second.
        auto crossings=[&](int second){
            int count=0;
            for(int i=second*48000+1000;i<second*48000+25000;++i)
                if (audio[2*i+1]<0 && audio[2*i+3]>=0) ++count;
            return count;
        };
        CHECK(std::abs(crossings(0)-200)<5 && std::abs(crossings(2)-400)<5);
    }
    e.range(25,true);e.range(50,false);
    auto portion=temp.filePath("portion.mp4");
    e.exportTo(QUrl::fromLocalFile(portion),true);
    wait([&]{return !e.exporting();});
    auto region=ffmpeg({"-i",portion,"-vf","scale=1:1","-f","rawvideo","-pix_fmt","rgb24","pipe:1"});
    CHECK(region.size()==25*3);
    for (int f=0;f<25;++f) {
        const int channel=(f>=5 && f<20)?2:0;
        CHECK((unsigned char)region[3*f+channel]>200);
    }
    auto samples=ffmpeg({"-i",portion,"-ar","48000","-ac","1","-f","s16le","pipe:1"});
    CHECK(std::abs(samples.size()/2-40000)<1024);
    e.range(-1,false);
    e.exportTo(QUrl::fromLocalFile(movie));
    CHECK(!e.exporting() && e.status().contains("already exists"));
    e.exportTo(QUrl::fromLocalFile(temp.filePath("cancelled.mp4")));
    e.cancelExport();
    CHECK(!e.exporting() && !QFileInfo::exists(temp.filePath("cancelled.mp4")));
    // Animate a half-size blue overlay from centre to right above red.
    e.frameSize(320,180);
    e.select(id,false);
    e.applyTransform({{"scale",0.5},{"x",0.25}});
    e.applyTransform({{"axis",1},{"enabled",true}});
    e.applyTransform({{"axis",1},{"smooth",false}});
    e.applyTransform({{"axis",0},{"enabled",true}});
    e.applyTransform({{"axis",0},{"from",0.5},{"scale",0.75}});
    wait([&]{return !e.preparing();});
    auto motion=temp.filePath("motion.mp4");
    e.exportTo(QUrl::fromLocalFile(motion));
    wait([&]{return !e.exporting();});
    for (auto file:{e.preview().toLocalFile(),motion}) {
        CHECK(QFileInfo::exists(file));
        auto frames=ffmpeg({"-i",file,"-vf","crop=320:2:0:90","-f","rawvideo","-pix_fmt","rgb24","pipe:1"});
        CHECK(frames.size()==90*320*2*3);
        for (int f=30;f<45;++f) {
            auto layer=e.layersAt(f,{}).last().toMap();
            double x=layer["x"].toDouble(),scale=layer["scale"].toDouble();
            for (int px=4;px<316;++px) {
                double margin=(scale/2-std::abs(px/320.-.5-x))*320;
                if (std::abs(margin)<5) continue;
                CHECK((unsigned char)frames[(f*640+px)*3+(margin>0?2:0)]>180);
            }
        }
    }
    e.applyTransform({{"reset",true}});
    // An invisible overlay, muted audio and clip fade must match in monitor and export.
    e.frameSize(720,1280);
    e.trackAction(2,"Mute");
    e.trackAction(-1,"Mute");
    e.select(e.clips().first().toMap()["id"].toInt(),false);
    e.clipValue(false,"Fade In",0.5);
    e.clipValue(true,"Volume",-12);
    wait([&]{return !e.preparing();});
    auto portrait=temp.filePath("portrait.mp4");
    e.exportTo(QUrl::fromLocalFile(portrait));
    wait([&]{return !e.exporting();});
    CHECK(QFileInfo::exists(portrait));
    for (auto path : {e.preview().toLocalFile(),portrait}) {
        auto frames=ffmpeg({"-i",path,"-vf","crop=2:2,scale=1:1","-f","rawvideo","-pix_fmt","rgb24","pipe:1"});
        CHECK(frames.size()==90*3);
        CHECK((unsigned char)frames[0]<15);
        CHECK((unsigned char)frames[3*35]>200 && (unsigned char)frames[3*35+2]<15);
        auto pcm=ffmpeg({"-i",path,"-ar","48000","-ac","1","-f","s16le","pipe:1"});
        CHECK(pcm.size()>=144000*2 && pcm.count(char(0))==pcm.size());
    }
    std::cout << "Media OK\n";
}
