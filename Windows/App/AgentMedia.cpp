#include "AgentMedia.h"
#include "Vision.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSaveFile>
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>
#include <QBuffer>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QtEndian>
#include <cmath>
#include <algorithm>
#include <array>

namespace {
using Obj=QJsonObject;
using Arr=QJsonArray;
using agentmedia::Cancel;
QByteArray decode(const QString& path,QStringList before,QStringList after,Cancel stop,int limit) {
    if (*stop) throw QString("Cancelled.");
    QProcess p;
    p.setStandardErrorFile(QProcess::nullDevice());
    p.start(media::tool("ffmpeg"),QStringList{"-nostdin","-v","error","-threads","2","-protocol_whitelist","file"}
        +before+QStringList{"-i",path}+after+QStringList{"pipe:1"});
    QElapsedTimer timer;timer.start();
    QByteArray bytes;
    while (p.state()!=QProcess::NotRunning) {
        p.waitForFinished(100);
        bytes+=p.readAllStandardOutput();
        if (*stop || timer.elapsed()>45000 || bytes.size()>limit) {
            p.kill();p.waitForFinished();
            throw QString("Media read cancelled or exceeded the analysis limit.");
        }
    }
    if (p.exitStatus()!=QProcess::NormalExit || p.exitCode() || bytes.isEmpty())
        throw QString("Cannot decode media. Check the file and FFmpeg.");
    return bytes;
}
QImage frame(const Asset& a,double t,int size,Cancel stop) {
    QStringList seek;
    if (!a.still && t>0) seek={"-ss",QString::number(t,'f',6)};
    QString filter=QString("scale=%1:%1:force_original_aspect_ratio=decrease,setsar=1").arg(size);
    auto data=decode(a.path,seek,{"-map","0:V:0","-frames:v","1","-vf",filter,"-c:v","png","-f","image2pipe"},stop,4*1024*1024);
    auto image=QImage::fromData(data,"PNG");
    if (image.isNull()) throw QString("Frame unavailable at %1s.").arg(t);
    return image;
}
Obj imageContent(const QImage& image,bool png) {
    QByteArray bytes;
    QBuffer output(&bytes);output.open(QIODevice::WriteOnly);
    if (!image.save(&output,png?"PNG":"JPEG",png?-1:86)) throw QString("Image encoding unavailable.");
    return {{"type","image"},{"mimeType",png?"image/png":"image/jpeg"},{"data",QString::fromLatin1(bytes.toBase64())}};
}
Arr contact(const Asset& a,const Obj& args,Cancel stop) {
    if (!a.video) throw QString("Select a photo or video.");
    if (a.still) return {imageContent(frame(a,0,1024,stop),false),Obj{{"type","text"},{"text",a.name}}};
    double length=a.metadata["duration"].toDouble();
    Arr times=args["times"].toArray();
    if (times.isEmpty()) {
        int n=args["frames"].toInt(6);
        for (int i=0;i<n;++i) times.append((i+.5)*length/n);
    }
    int cols=qMin(3,int(times.size())),rows=(int(times.size())+cols-1)/cols;
    QImage grid(cols*320,rows*210,QImage::Format_RGB32);
    grid.fill(QColor("#101010"));
    QPainter painter(&grid);painter.setPen(Qt::white);
    QFont font;font.setPixelSize(15);painter.setFont(font);
    QStringList stamps;
    for (int i=0;i<times.size();++i) {
        double at=times.at(i).toDouble();
        if (at>=length) throw QString("Frame time outside the video.");
        auto last=qMax(0.,length-1/qMax(1.,a.metadata["fps"].toDouble(25)));
        auto img=frame(a,qMin(last,at),320,stop).scaled(320,180,Qt::KeepAspectRatio,Qt::SmoothTransformation);
        int x=(i%cols)*320,y=(i/cols)*210;
        painter.drawImage(x+(320-img.width())/2,y+(180-img.height())/2,img);
        stamps.append(QString::number(at,'f',3)+"s");
        painter.drawText(x+8,y+200,stamps.last());
    }
    painter.end();
    return {imageContent(grid,false),Obj{{"type","text"},{"text",a.name+" · "+stamps.join(", ")}}};
}

// Positive changes in 10 ms energy windows, with phase and tempo estimated separately.
Obj beats(const Asset& a,Cancel stop) {
    auto raw=decode(a.path,{},{"-t","300","-vn","-ar","8000","-ac","1","-f","s16le"},stop,5000000);
    QList<double> flux;
    double prior=0;
    for (int offset=0;offset+160<=raw.size();offset+=160) {
        double sum=0;
        for (int i=0;i<160;i+=2) sum+=std::abs(int(qFromLittleEndian<qint16>(raw.constData()+offset+i)));
        double energy=std::log1p(sum/80);
        flux.append(qMax(0.,energy-prior));prior=energy;
    }
    double best=0;
    int lag=0,phase=0;
    for (int d=30;d<=100 && d*3<flux.size();++d) {
        double corr=0;
        for (int i=d;i<flux.size();++i) corr+=flux[i]*flux[i-d];
        if (corr>best) {best=corr;lag=d;}
    }
    if (!lag || best<.001) throw QString("No regular beat detected in this sound.");
    best=0;
    for (int p=0;p<lag;++p) {
        double sum=0;
        for (int i=p;i<flux.size();i+=lag) sum+=flux[i];
        if (sum>best) {best=sum;phase=p;}
    }
    Arr bars;
    for (int i=phase;i<flux.size() && bars.size()<80;i+=4*lag) bars.append(i*.01);
    return {{"bpm",6000./lag},{"beat_length",lag*.01},{"beat_count",int((flux.size()-phase+lag-1)/lag)},
        {"first_beat",phase*.01},{"bar_starts",bars},{"analyzed_seconds",flux.size()*.01}};
}

Obj moments(const Asset& a,double length,Cancel stop) {
    // Bound both resolution and sample count. Compare adjacent thumbnails to penalize motion.
    double duration=a.metadata["duration"].toDouble();
    if (duration<=0) throw QString("Unknown duration.");
    double step=qMax(.25,duration/600.);
    QStringList opts{"-an","-vf",(a.still?QString():"fps="+QString::number(1/step)+":round=up,")+"scale=96:54",
                     "-frames:v",a.still?"1":"600","-f","rawvideo","-pix_fmt","rgb24"};
    auto bytes=decode(a.path,{},opts,stop,10000000);
    constexpr int pixels=96*54;
    int count=int(bytes.size())/(pixels*3);
    if (!count) throw QString("No frames decoded.");
    QList<double> scores;
    double mean=0;
    std::array<double,pixels> prev{};
    for (int n=0;n<count;++n) {
        auto* p=reinterpret_cast<const unsigned char*>(bytes.constData()+n*pixels*3);
        double light=0,color=0,edges=0,motion=0;
        for (int i=0;i<pixels;++i,p+=3) {
            double y=(.299*p[0]+.587*p[1]+.114*p[2])/255.;
            light+=y;
            color+=(std::max({p[0],p[1],p[2]})-std::min({p[0],p[1],p[2]}))/255.;
            if (i%96) edges+=std::abs(y-prev[i-1]);
            if (i>=96) edges+=std::abs(y-prev[i-96]);
            if (n) motion+=std::abs(y-prev[i]);
            prev[i]=y;
        }
        light/=pixels;mean+=light;
        scores.append(.35*(1-std::abs(2*light-1))+.3*qMin(1.,8*edges/pixels)
                    +.15*color/pixels+.2*(1-qMin(1.,4*motion/pixels)));
    }
    length=qMin(length,duration);
    int width=qBound(1,qRound(length/step),count);
    QList<QPair<double,double>> candidates;
    for (int i=0;i+width<=count;++i) {
        double score=0;
        for (int k=0;k<width;++k) score+=scores[i+k];
        candidates.append({score/width,qMin(i*step,duration-length)});
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](auto l,auto r){return l.first>r.first;});
    Arr best;
    for (auto [score,start]:candidates) {
        if (std::any_of(best.cbegin(),best.cend(),[&](auto v){return std::abs(v.toObject()["start"].toDouble()-start)<length;})) continue;
        best.append(Obj{{"start",start},{"end",start+length},{"score",score}});
        if (best.size()==8) break;
    }
    return {{"duration",duration},{"average_brightness",mean/count},{"best_moments",best},{"sample_count",count}};
}
}

QJsonObject agentmedia::indexVisuals(const Asset& a,Cancel stop) {
#ifdef GC_VISION_READY
    if (*stop) throw QString("Cancelled.");
    if (!a.video || a.missing || a.generated) return {};
    QFileInfo info(a.path);
    const QString fingerprint=info.absoluteFilePath()+"|"+QString::number(info.size())+"|"+
        QString::number(info.lastModified().toMSecsSinceEpoch());
    auto key=QCryptographicHash::hash(fingerprint.toUtf8(),QCryptographicHash::Sha256).toHex();
    auto dir=QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+"/scenes-v1";
    auto file=dir+"/"+key+".json";
    QFile saved(file);
    if (saved.open(QIODevice::ReadOnly)) {
        auto data=QJsonDocument::fromJson(saved.read(256*1024)).object();
        if (!data["samples"].toArray().empty()) return data;
    }
    saved.close();
    double duration=a.metadata["duration"].toDouble();
    if (duration<=0) return {};
    // Seek directly into long recordings instead of decoding every intervening frame.
    int count=a.still?1:qBound(1,int(std::ceil(duration/3)),12);
    bool face=false,document=false;
    QStringList tags;
    Arr samples;
    for (int i=0;i<count;++i) {
        if (*stop) throw QString("Cancelled.");
        double at=(i+.5)*duration/count;
        auto sample=vision::describe(frame(a,a.still?0:at,640,stop));
        sample["time"]=a.still?0:at;
        face|=sample["face"].toBool();
        document|=sample["document"].toBool();
        for (auto label:sample["tags"].toArray()) if (!tags.contains(label.toString())) tags.append(label.toString());
        samples.append(sample);
    }
    info.refresh();
    if (*stop || !info.exists() || fingerprint!=info.absoluteFilePath()+"|"+QString::number(info.size())+"|"+
        QString::number(info.lastModified().toMSecsSinceEpoch())) throw QString("Media changed during indexing.");
    Obj data{{"tags",Arr::fromStringList(tags)},{"samples",samples},{"contains_face",face},{"likely_document",document}};
    QSaveFile cache(file);
    auto bytes=QJsonDocument(data).toJson(QJsonDocument::Compact);
    if (QDir().mkpath(dir) && cache.open(QIODevice::WriteOnly) && cache.write(bytes)==bytes.size()) cache.commit();
    return data;
#else
    return {};
#endif
}

QJsonArray agentmedia::matches(const QJsonObject& index,const QStringList& words) {
    Arr found;
    for (auto row:index["samples"].toArray()) {
        QStringList tags;
        for (auto tag:row.toObject()["tags"].toArray()) tags.append(tag.toString());
        const auto text=tags.join(' ');
        if (std::all_of(words.begin(),words.end(),[&](auto w){return text.contains(w,Qt::CaseInsensitive);}))
            found.append(row.toObject()["time"]);
    }
    return found;
}

agentmedia::Result agentmedia::run(QString name,Obj args,QMap<int,Asset> assets,Cancel stop) {
    Result out;
    try {
        if (assets.isEmpty()) throw QString("No available media.");
        if (name=="get_frame") out.content={imageContent(frame(assets.first(),args["time"].toDouble(),640,stop),true)};
        else if (name=="look_at_media") out.content=contact(assets.first(),args,stop);
        else {
            QElapsedTimer timer;
            timer.start();
            for (auto it=assets.cbegin();it!=assets.cend();++it) {
                if (name=="search_media" && timer.elapsed()>12000) break;
                if (*stop) throw QString("Cancelled.");
                const auto& a=it.value();
                try {
                    if (name=="search_media") {
                        out.analysis[it.key()]=indexVisuals(a,stop);
                        continue;
                    }
                    auto report=a.video?moments(a,args["moment_length"].toDouble(2.),stop):beats(a,stop);
                    if (a.video && (name=="analyze_media" || args["visual_filter"].toBool())) {
                        try {
                            auto data=indexVisuals(a,stop);
                            if (!data.isEmpty()) report["visual"]=data;
                        } catch (const QString& error) {
                            if (*stop) throw;
                            report["visual_error"]=error;
                        }
                    }
                    out.analysis[it.key()]=report;
                } catch (const QString&) {
                    if (name=="search_media" && !*stop) {
                        out.analysis[it.key()]=Obj{{"unavailable",true}};
                        continue;
                    }
                    if (name!="auto_edit" || a.video || *stop) throw;
                    // A voiceover or ambient track may have no reliable tempo.
                }
            }
            if (!out.analysis.empty()) out.value=out.analysis.first();
        }
    } catch (const QString& reason) {out.error=reason;}
    return out;
}
