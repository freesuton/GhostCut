#include "Analysis.h"
#include "Typeset.h"
#include "MotionTracker.h"
#include <opencv2/imgproc.hpp>
#include <QUuid>
#include <QTransform>
#include <QDir>
#include <QStandardPaths>
#include <QSaveFile>
#include <QDateTime>
#include <algorithm>
#include <cmath>

namespace {
using namespace analysis;
using Point=cv::Point2d;
using Quad=std::array<Point,4>;
using Pose=cv::Vec4d;
using Matrix=cv::Matx33d;
const Quad unit={Point(-.5,-.5),Point(.5,-.5),Point(.5,.5),Point(-.5,.5)};
const QStringList names={"tl","tr","br","bl"};

QJsonObject settings(QJsonObject input) {
    auto mode=input["mode"].toString();
    if(mode!="Translation" && mode!="Perspective")mode="Similarity";
    input["mode"]=mode;
    for(auto key:{"cameraLock","autoZoom","optimizePath"})input[key]=input[key].toBool(QString(key)!="cameraLock");
    for(auto [key,value]:{std::pair{"smooth",.25},{"croppingRatio",.5},{"strength",1.}})
        input[key]=std::clamp(input[key].toDouble(value),0.,1.);
    return input;
}

void check(){if(QThread::currentThread()->isInterruptionRequested())throw QString("Cancelled");}
QString num(double x){return QString::number(x,'f',9);}

QJsonObject track(const Request& r,std::function<void(int)> report,bool& cacheHit) {
    QDir cache(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+"/motion-v1");
    const auto name=cache.filePath(QString(r.key).replace('/','-')+"-"+num(r.fps)+".motion");
    QFile file(name);
    if(!r.force && r.existing.isEmpty() && file.open(QIODevice::ReadOnly)){
        auto cached=QJsonDocument::fromJson(file.readAll()).object();
        if(!cached["steps"].toArray().empty() && cached["aspect"].toDouble()>0){
            file.setFileTime(QDateTime::currentDateTime(),QFileDevice::FileModificationTime);
            cacheHit=true;return cached;
        }
        file.close();
    }
    std::unique_ptr<GCMotionTracker,decltype(&GCTrackerDestroy)> tracker(GCTrackerCreate(),GCTrackerDestroy);
    if(!tracker)throw QString("Could not start motion tracking.");
    // PGM framing gives the actual post-rotation dimensions. Stream luma one
    // frame at a time, never the full-resolution clip.
    QByteArray buffer;
    QJsonArray steps;
    int segment=0,reliable=0;
    double aspect=1;
    const double duration=(r.last-r.first)/48000.;
    if(duration<=0)throw QString("Empty analysis range.");
    execute(media::tool("ffmpeg"),{"-nostdin","-v","error","-protocol_whitelist","file","-ss",num(r.first/48000.),
        "-t",num(duration),"-i",r.source,"-map","0:V:0","-vf","fps="+num(r.fps)+
        ",scale=960:960:force_original_aspect_ratio=decrease,format=gray","-c:v","pgm","-f","image2pipe","pipe:1"},
        [&](const QByteArray& data){
            buffer+=data;
            for(;;){
                check();
                int split=buffer.indexOf("\n255\n");
                if(split<0){if(buffer.size()>64)throw QString("Invalid video frame.");break;}
                auto header=buffer.left(split).simplified().split(' ');
                int w=header.value(1).toInt(),h=header.value(2).toInt();
                if(header.value(0)!="P5" || w<32 || h<32 || w>960 || h>960)throw QString("Invalid tracking dimensions.");
                int bytes=split+5+w*h;
                if(buffer.size()<bytes)break;
                double dx=0,dy=0;
                GCSimilarity s{};
                int ok=GCTrack(tracker.get(),reinterpret_cast<const uint8_t*>(buffer.constData()+split+5),w,h,w,&dx,&dy,&s);
                if(ok<0)throw QString("Tracking failed.");
                if(ok)++reliable;else ++segment;
                aspect=double(w)/h;
                QJsonArray matrix;
                if(s.projective)matrix={s.h00,s.h01,s.h02,s.h10,s.h11,s.h12,s.h20,s.h21};
                double time=steps.size()/r.fps;
                steps.append(QJsonObject{{"time",r.first/48000.+time},{"segment",segment},{"dx",dx*aspect},{"dy",dy},
                    {"x",s.x},{"y",s.y},{"angle",s.angle},{"logScale",s.logScale},{"homography",matrix}});
                buffer.remove(0,bytes);
                report(std::clamp(int(95*time/duration),0,95));
            }
        });
    if(!buffer.isEmpty() || reliable<2 || reliable*4<steps.size())throw QString("Too few reliable features. Try a longer or more detailed shot.");
    const QJsonObject motion{{"aspect",aspect},{"steps",steps}};
    // Once saved, the project owns a copy. Eviction only affects future analyses.
    QSaveFile output(name);
    if(cache.mkpath(".") && output.open(QIODevice::WriteOnly)){
        auto bytes=QJsonDocument(motion).toJson(QJsonDocument::Compact);
        if(output.write(bytes)==bytes.size() && output.commit()){
            qint64 used=0;
            for(auto& f:cache.entryInfoList({"*.motion"},QDir::Files|QDir::NoSymLinks,QDir::Time)){
                used+=f.size();
                if(used>512LL*1024*1024)QFile::remove(f.absoluteFilePath());
            }
        }
    }
    return motion;
}

struct Step {
    double time;
    int segment;
    double weight;
};
double medianOf(std::vector<double> v) {
    if(v.empty())return 0;
    std::sort(v.begin(),v.end());
    size_t m=v.size()/2;
    return v.size()%2?v[m]:.5*(v[m-1]+v[m]);
}
// Blend local-linear pan preservation (at low/moderate Smooth) with Gaussian tripod
// damping (at high Smooth + high Cropping Ratio), while keeping logScale on a tight
// local-linear filter so 3D forward dolly walks never suffer digital zoom-pumping.
std::vector<Pose> targets(const std::vector<Pose>& raw,const std::vector<Step>& steps,QJsonObject opts,double aspect,bool cornerAxes=false) {
    auto out=raw;
    const double smooth=std::clamp(opts["smooth"].toDouble(),0.,1.);
    const double ratio=std::clamp(opts["croppingRatio"].toDouble(),0.,1.);
    // Higher Cropping Ratio allows more cropping headroom and stronger stabilization.
    const double headroom=ratio;
    const bool autoZoom=opts["autoZoom"].toBool();
    const double cropScale=autoZoom?(0.15+1.70*headroom):1.0;
    const double sigma=(0.04+0.40*smooth+1.80*smooth*smooth)*cropScale;
    const double sigmaScale=std::min(0.20,sigma);
    const double tripod=std::pow(smooth,1.3)*(autoZoom?std::min(1.0,headroom*1.25):0.0);
    for(int start=0,end=0;start<int(raw.size());start=end){
        ++end;
        while(end<int(raw.size()) && steps[end].segment==steps[start].segment)++end;
        if(opts["cameraLock"].toBool()){
            std::fill(out.begin()+start,out.begin()+end,raw[(start+end)/2]);continue;
        }
        if(!smooth)continue;
        for(int i=start,left=start,leftSc=start;i<end;++i){
            check();
            while(left<i && steps[i].time-steps[left].time>3*sigma)++left;
            double w=0,wt=0,wtt=0;
            Pose v{},vt{};
            for(int j=left;j<end;++j) {
                double t=steps[j].time-steps[i].time;
                if(t>3*sigma)break;
                double k=std::exp(-.5*t*t/(sigma*sigma));
                w+=k;wt+=k*t;wtt+=k*t*t;
                auto d=(raw[j]-raw[i])*k;
                v+=d;vt+=d*t;
            }
            Pose avg=w>1e-12?v*(1./w):Pose{};
            double det=w*wtt-wt*wt;
            Pose lin=det>1e-12?(v*wtt-vt*wt)*(1./det):avg;
            if(cornerAxes){
                out[i]=raw[i]+lin*(1.0-tripod)+avg*tripod;
            }else{
                out[i][0]=raw[i][0]+(1.0-tripod)*lin[0]+tripod*avg[0];
                out[i][1]=raw[i][1]+(1.0-tripod)*lin[1]+tripod*avg[1];
                double rotTripod=0.35*tripod;
                out[i][2]=raw[i][2]+(1.0-rotTripod)*lin[2]+rotTripod*avg[2];
                while(leftSc<i && steps[i].time-steps[leftSc].time>3*sigmaScale)++leftSc;
                double sw=0,swt=0,swtt=0,sv=0,svt=0;
                for(int j=leftSc;j<end;++j){
                    double t=steps[j].time-steps[i].time;
                    if(t>3*sigmaScale)break;
                    double k=std::exp(-.5*t*t/(sigmaScale*sigmaScale));
                    sw+=k;swt+=k*t;swtt+=k*t*t;
                    double dw=(raw[j][3]-raw[i][3])*k;
                    sv+=dw;svt+=dw*t;
                }
                double sdet=sw*swtt-swt*swt;
                double slin=sdet>1e-12?(sv*swtt-svt*swt)/sdet:(sw>1e-12?sv/sw:0.0);
                out[i][3]=raw[i][3]+slin;
            }
        }
        if(opts["optimizePath"].toBool()){
            const std::array<double,4> budgets=!autoZoom
                ? std::array<double,4>{1e6,1e6,1e6,1e6}
                : cornerAxes
                ? std::array<double,4>{0.5*headroom,0.5*headroom,0.5*headroom,0.5*headroom}
                : std::array<double,4>{0.5*headroom*aspect,0.5*headroom,0.35*headroom,0.15*headroom};
            const double effectiveSmooth=std::min(1.5,smooth*std::max(0.55,cropScale));
            const int axisCount=cornerAxes?4:3;
            for(int axis=0;axis<axisCount;++axis){
                check();
                std::vector<double> times,source,result;
                for(int i=start;i<end;++i){
                    times.push_back(steps[i].time);source.push_back(raw[i][axis]);result.push_back(out[i][axis]);
                }
                if(GCRefineAxis(times.data(),source.data(),result.data(),end-start,effectiveSmooth,budgets[axis]))
                    for(int i=start;i<end;++i)if(std::isfinite(result[i-start]))out[i][axis]=result[i-start];
            }
        }
    }
    return out;
}

bool project(const Matrix& h,Quad& out) {
    for(int i=0;i<4;++i){
        auto p=h*cv::Vec3d(unit[i].x,unit[i].y,1);
        if(!(p[2]>.1 && p[2]<10 && std::isfinite(p[0]) && std::isfinite(p[1])))return false;
        out[i]={p[0]/p[2],p[1]/p[2]};
    }
    return true;
}
Quad blend(const Quad& q,double t) {
    Quad out;
    for(int i=0;i<4;++i)out[i]=unit[i]+(q[i]-unit[i])*t;
    return out;
}
double needed(const Quad& q) {
    double zoom=1;
    for(int i=0;i<4;++i){
        Point side=q[(i+1)%4]-q[i],next=q[(i+2)%4]-q[(i+1)%4],opp=q[(i+3)%4]-q[(i+2)%4];
        double room=q[i].cross(side);
        if(!(room>.01 && side.cross(next)>.45 && cv::norm(side)<1.65 && cv::norm(side)<1.32*cv::norm(opp)))return 1e9;
        zoom=std::max(zoom,.5*(std::abs(side.x)+std::abs(side.y))/room);
    }
    return zoom;
}
Quad rigid(double x,double y,double a,double b,double aspect){
    auto q=unit;
    for(auto& p:q)p={x+a*p.x-b*p.y/aspect,y+b*aspect*p.x+a*p.y};
    return q;
}
Quad limitDistortion(const Quad& q,double aspect) {
    auto center=(q[0]+q[1]+q[2]+q[3])*.25;
    auto right=(q[1]+q[2]-q[0]-q[3])*.5,down=(q[3]+q[2]-q[0]-q[1])*.5;
    double a=(right.x*aspect*aspect+down.y)/(aspect*aspect+1),b=aspect*(right.y-down.x)/(aspect*aspect+1);
    auto fitted=rigid(center.x,center.y,a,b,aspect);
    double residual=0;
    for(int i=0;i<4;++i)residual=std::max(residual,std::hypot((q[i].x-fitted[i].x)*aspect,q[i].y-fitted[i].y));
    if(residual<=.045)return q;
    double k=(.045+.040*(1-std::exp(-((residual-.045)/.040))))/residual;
    for(int i=0;i<4;++i)fitted[i]+=(q[i]-fitted[i])*k;
    return fitted;
}
// Optimize one common framing adjustment, never a per-frame zoom.
void fitFrame(QJsonArray& samples,double& zoom,const std::vector<Quad>& corners) {
    std::vector<cv::Vec3d> planes;
    planes.reserve(4*corners.size());
    for(const auto& q:corners)for(int j=0;j<4;++j){
        auto side=q[(j+1)%4]-q[j];
        Point normal=Point(side.y,-side.x)*(2./(std::abs(side.x)+std::abs(side.y)));
        planes.emplace_back(normal.x,normal.y,normal.dot(q[j]));
    }
    Point offset;
    double retained=1./zoom;
    for(double step:{.01,.005,.0025,.00125,.000625}){
        check();
        auto origin=offset;
        for(double dx:{-step,0.,step})for(double dy:{-step,0.,step}){
            Point trial=origin+Point(dx,dy);
            if(std::max(std::abs(trial.x),std::abs(trial.y))>.015)continue;
            double room=1;
            for(const auto& p:planes){
                room=std::min(room,p.dot(cv::Vec3d(trial.x,trial.y,1)));
                if(room<=retained)break;
            }
            if(room>=retained && room-.04*cv::norm(trial)>retained-.04*cv::norm(offset)+1e-6){
                retained=room;offset=trial;
            }
        }
    }
    if(offset==Point())return;
    zoom=1./retained;
    for(int i=0;i<samples.size();++i){
        auto s=samples[i].toObject();
        s["x"]=s["x"].toDouble()+offset.x;
        s["y"]=s["y"].toDouble()+offset.y;
        if(s.contains("quad")){
            QJsonObject q;
            for(int j=0;j<4;++j){
                auto p=corners[i][j]+offset;
                q[names[j]]=QJsonArray{p.x,p.y};
            }
            s["quad"]=q;
        }
        samples[i]=s;
    }
}
double strength(const QJsonObject& opts,double t){
    auto keys=opts["keys"].toArray();
    if(keys.empty())return opts["strength"].toDouble();
    auto prev=keys.first().toObject();
    for(auto entry:keys){
        auto next=entry.toObject();
        if(t<=next["time"].toDouble()){
            auto f=std::clamp((t-prev["time"].toDouble())/std::max(1e-9,next["time"].toDouble()-prev["time"].toDouble()),0.,1.);
            return (1-f)*prev["value"].toDouble()+f*next["value"].toDouble();
        }
        prev=next;
    }
    return prev["value"].toDouble();
}
}

QJsonObject analysis::stabilize(const Request& r,std::function<void(int)> report,bool& cacheHit){
    cacheHit=r.adjust;
    const auto motion=r.adjust?r.existing["motion"].toObject():track(r,report,cacheHit);
    auto opts=settings(r.settings);
    double aspect=motion["aspect"].toDouble();
    if(aspect<=0 || aspect>100)throw QString("Invalid motion data.");
    bool translation=opts["mode"]=="Translation",perspective=opts["mode"]=="Perspective";
    const auto motionArr=motion["steps"].toArray();
    std::vector<Step> steps;
    std::vector<Pose> raw,upper,lower;
    std::vector<Matrix> frames;
    struct RawStep { double time; int seg; double dx,dy,x,y,angle,scale; QJsonArray h; };
    std::vector<RawStep> parsed;
    parsed.reserve(motionArr.size());
    for(auto entry:motionArr){
        check();
        auto s=entry.toObject();
        double time=s["time"].toDouble();
        if(!parsed.empty() && time<=parsed.back().time)throw QString("Invalid motion timestamps.");
        parsed.push_back({time,s["segment"].toInt(),s["dx"].toDouble(),s["dy"].toDouble(),
            s["x"].toDouble(),s["y"].toDouble(),s["angle"].toDouble(),s["logScale"].toDouble(),s["homography"].toArray()});
    }
    if(parsed.empty())throw QString("No motion data.");
    raw.assign(parsed.size(),Pose{});
    Matrix acc=Matrix::eye();
    for(size_t start=0,end=0;start<parsed.size();start=end){
        ++end;
        while(end<parsed.size() && parsed[end].seg==parsed[start].seg)++end;
        std::vector<double> medAng(end-start,0),medSc(end-start,0),devAng,devSc;
        if(!translation){
            for(size_t i=start+1;i<end;++i){
                size_t lo=std::max(start+1,i>=4?i-4:start+1),hi=std::min(end-1,i+4);
                std::vector<double> va,vs;
                for(size_t j=lo;j<=hi;++j){va.push_back(parsed[j].angle);vs.push_back(parsed[j].scale);}
                medAng[i-start]=medianOf(va);medSc[i-start]=medianOf(vs);
                devAng.push_back(std::abs(parsed[i].angle-medAng[i-start]));
                devSc.push_back(std::abs(parsed[i].scale-medSc[i-start]));
            }
        }
        const double madAng=std::max(0.0010,1.4826*medianOf(devAng));
        const double madSc=std::max(0.0012,1.4826*medianOf(devSc));
        Pose pose{};
        for(size_t i=start;i<end;++i){
            const auto& s=parsed[i];
            bool reset=(i==start);
            double ux=s.x,uy=s.y,ua=s.angle,us=s.scale;
            if(reset){pose={};}
            else if(translation){pose[0]-=s.dx;pose[1]-=s.dy;}
            else{
                double ma=medAng[i-start],ms=medSc[i-start];
                double ca=std::clamp(s.angle,ma-2.2*madAng,ma+2.2*madAng);
                double cs=std::clamp(s.scale,ms-2.2*madSc,ms+2.2*madSc);
                double disc=std::hypot(s.x-s.dx,s.y-s.dy);
                double trust=disc<=0.0010?1.0:1.0/(1.0+std::pow((disc-0.0010)/0.0010,2));
                if(s.h.empty())trust*=0.2;
                ux=s.dx+trust*(s.x-s.dx);uy=s.dy+trust*(s.y-s.dy);
                ua=ma+trust*(ca-ma);us=ms+trust*(cs-ms);
                pose[2]-=ua;pose[3]-=us;
                double a=std::cos(pose[2])*std::exp(pose[3]),b=std::sin(pose[2])*std::exp(pose[3]);
                pose[0]-=a*ux-b*uy;pose[1]-=b*ux+a*uy;
            }
            raw[i]=pose;
            if(perspective){
                double a=std::cos(ua)*std::exp(us),b=std::sin(ua)*std::exp(us);
                Matrix m(a,-b/aspect,ux/aspect,b*aspect,a,uy,0,0,1);
                if(s.h.size()==8)for(int j=0;j<8;++j)m.val[j]=s.h[j].toDouble();
                Matrix next=m*acc;
                Quad q;
                double det=std::abs(cv::determinant(next));
                if(reset || !(det>=.05 && det<=20 && std::abs(next(2,2))>=.2) || !project(next,q)){
                    next=Matrix::eye();q=unit;reset=true;
                }
                acc=next*(1./next(2,2));frames.push_back(acc);
                upper.emplace_back(q[0].x,q[0].y,q[1].x,q[1].y);
                lower.emplace_back(q[3].x,q[3].y,q[2].x,q[2].y);
            }
            steps.push_back({s.time,steps.empty()?0:steps.back().segment+int(reset),strength(opts,s.time)});
        }
    }
    int n=int(steps.size());
    if(opts["optimizePath"].toBool())for(int i=0,end=0;i<n;i=end){
        ++end;while(end<n && steps[end].segment==steps[i].segment)++end;
        for(int j=i;j<end;++j){
            double k=std::clamp(std::min(i?(steps[j].time-steps[i].time)/.16:1.,end<n?(steps[end-1].time-steps[j].time)/.16:1.),0.,1.);
            steps[j].weight*=k*k*(3-2*k);
        }
    }
    auto target=targets(raw,steps,opts,aspect,false);
    if(perspective){upper=targets(upper,steps,opts,aspect,true);lower=targets(lower,steps,opts,aspect,true);}
    QJsonArray samples;
    std::vector<Quad> corners;
    const double retainedMin=std::max(0.25,std::min(1.0,1.0-std::clamp(opts["croppingRatio"].toDouble(),0.,1.)));
    double zoom=1,cap=1.0/retainedMin;
    bool automatic=opts["autoZoom"].toBool();
    std::vector<double> amounts(n,1.0);
    std::vector<Quad> rawWarps(n);
    std::vector<char> hasWarp(n,0);
    for(int i=0;i<n;++i){
        check();
        auto d=(raw[i]-target[i])*steps[i].weight;
        auto apply=[&](double amount){
            auto v=d*amount;
            double u=std::cos(raw[i][2]-v[2])*std::exp(v[3]-raw[i][3]);
            double w=std::sin(raw[i][2]-v[2])*std::exp(v[3]-raw[i][3]);
            return Pose((u*v[0]+w*v[1])/aspect,u*v[1]-w*v[0],std::cos(v[2])*std::exp(v[3]),std::sin(v[2])*std::exp(v[3]));
        };
        auto quad=[&](Pose p){return rigid(p[0],p[1],p[2],p[3],aspect);};
        Quad q=quad(apply(1));
        if(perspective){
            const auto& t=upper[i];const auto& b=lower[i];
            cv::Point2f src[4]={{-.5,-.5},{.5,-.5},{.5,.5},{-.5,.5}};
            cv::Point2f dst[4]={{float(t[0]),float(t[1])},{float(t[2]),float(t[3])},{float(b[2]),float(b[3])},{float(b[0]),float(b[1])}};
            Matrix m=cv::getPerspectiveTransform(src,dst);
            Quad candidate;
            if(project(m*frames[i].inv(),candidate)){
                candidate=limitDistortion(blend(candidate,steps[i].weight),aspect);
                if(needed(candidate)<1e9){hasWarp[i]=1;rawWarps[i]=q=candidate;}
            }
        }
        if(automatic && needed(q)>cap){
            double lo=0,hi=1;
            for(int j=0;j<14;++j){
                double mid=.5*(lo+hi);
                if(needed(hasWarp[i]?blend(q,mid):quad(apply(mid)))<=cap)lo=mid;else hi=mid;
            }
            amounts[i]=lo;
        }
    }
    if(automatic){
        auto rawAmounts=amounts;
        for(int i=0;i<n;++i){
            int lo=std::max(0,i-3),hi=std::min(n-1,i+3);
            double wsum=0,asum=0;
            for(int j=lo;j<=hi;++j)if(steps[j].segment==steps[i].segment){
                double d=double(j-i),k=std::exp(-.5*d*d/2.25);
                wsum+=k;asum+=rawAmounts[j]*k;
            }
            if(wsum>0)amounts[i]=std::min(rawAmounts[i],asum/wsum);
        }
    }
    for(int i=0;i<n;++i){
        auto d=(raw[i]-target[i])*(steps[i].weight*amounts[i]);
        double u=std::cos(raw[i][2]-d[2])*std::exp(d[3]-raw[i][3]);
        double w=std::sin(raw[i][2]-d[2])*std::exp(d[3]-raw[i][3]);
        Pose p((u*d[0]+w*d[1])/aspect,u*d[1]-w*d[0],std::cos(d[2])*std::exp(d[3]),std::sin(d[2])*std::exp(d[3]));
        Quad q=hasWarp[i]?blend(rawWarps[i],amounts[i]):rigid(p[0],p[1],p[2],p[3],aspect);
        if(automatic)zoom=std::max(zoom,needed(q));
        QJsonObject sample{{"time",steps[i].time},{"x",p[0]},{"y",p[1]},{"a",p[2]},{"b",p[3]}};
        if(hasWarp[i]){
            QJsonObject warp;
            for(int j=0;j<4;++j)warp[names[j]]=QJsonArray{q[j].x,q[j].y};
            sample["quad"]=warp;
        }
        samples.append(sample);
        corners.push_back(q);
    }
    if(automatic && zoom>1.005 && opts["optimizePath"].toBool() && !opts["cameraLock"].toBool())fitFrame(samples,zoom,corners);
    if(automatic && r.lockedZoom>1.0)zoom=std::max(zoom,r.lockedZoom);
    report(100);
    return {{"asset",r.uid},{"start",r.adjust?r.existing["start"].toDouble():r.first/48000.},
        {"end",r.adjust?r.existing["end"].toDouble():r.last/48000.},{"enabled",true},{"zoom",zoom},
        {"samples",samples},{"motion",motion},{"settings",opts},{"revision",QUuid::createUuid().toString(QUuid::WithoutBraces)}};
}

namespace {
bool covers(const gc::Clip& clip,double rate,const QJsonObject& path) {
    double first=clip.in,last=clip.sourceAt(clip.length,rate);
    if(clip.clock.reverse){std::swap(first,last);first=clip.sourceLength-first;last=clip.sourceLength-last;}
    return first/rate>=path["start"].toDouble()-.0001 && last/rate<=path["end"].toDouble()+.0001;
}
// Resolve the source clock in C++ once. A balanced expression keeps FFmpeg's
// evaluation depth logarithmic and uses only numbers, never project text.
QString coordinate(const std::vector<Quad>& points,int corner,bool y,int begin,int end) {
    if(end-begin==1)return num(y?points[begin][corner].y:points[begin][corner].x);
    int mid=begin+(end-begin)/2;
    auto a=coordinate(points,corner,y,begin,mid),b=coordinate(points,corner,y,mid,end);
    if(a==b)return a;
    // The perspective filter numbers its first input frame 1.
    return "if(lte(in,"+QString::number(mid)+"),"+a+","+b+")";
}
}

QVariantMap analysis::summary(const gc::Clip& c,double rate) {
    if(!c.stabilization)return {};
    auto p=c.stabilization->data;
    return {{"enabled",p["enabled"].toBool(true)},{"covers",covers(c,rate,p)},
        {"zoom",p["zoom"].toDouble(1)},{"adjustable",!p["motion"].toObject()["steps"].toArray().empty()},
        {"settings",settings(p["settings"].toObject()).toVariantMap()}};
}

QJsonObject analysis::motionProfile(const QJsonObject& motion) {
    const auto arr=motion["steps"].toArray();
    const double aspect=motion["aspect"].toDouble(1.0);
    auto round4=[](double v){return std::isfinite(v)?std::round(v*10000.0)/10000.0:0.0;};
    if(arr.isEmpty()) {
        return {{"duration",0.0},{"aspect",round4(aspect)},{"frames",0},{"segments",0},
            {"pan_x",0.0},{"pan_y",0.0},{"excursion_x",0.0},{"excursion_y",0.0},
            {"jitter_rms",0.0},{"sway_rms",0.0},{"roll_peak_deg",0.0},{"roll_jitter_deg",0.0},
            {"scale_net",0.0},{"scale_jitter",0.0},{"perspective_coverage",0.0}};
    }
    struct Item { double time; int seg; double dx,dy,angle,scale; bool persp; };
    std::vector<Item> items;
    items.reserve(arr.size());
    int homographyHits=0;
    for(int i=0;i<arr.size();++i) {
        auto s=arr[i].toObject();
        bool hp=s["homography"].toArray().size()==8;
        if(i>0 && hp)++homographyHits;
        items.push_back({s["time"].toDouble(),s["segment"].toInt(),s["dx"].toDouble(),s["dy"].toDouble(),
            s["angle"].toDouble(),s["logScale"].toDouble(),hp});
    }
    const double duration=std::max(0.0,items.back().time-items.front().time);
    const double persp=items.size()>1?double(homographyHits)/double(items.size()-1):0.0;
    int segmentCount=0;
    size_t longestLen=0;
    double domPanX=0,domPanY=0,maxExX=0,maxExY=0,maxRollPeak=0,maxScaleNet=0;
    double jitterSq=0,swaySq=0,rollJitSq=0,scaleJitSq=0;
    int jitterN=0,swayN=0,rotScaleN=0;
    const double rad2deg=180.0/3.14159265358979323846;

    for(size_t start=0,end=0;start<items.size();start=end) {
        ++end;
        while(end<items.size() && items[end].seg==items[start].seg)++end;
        ++segmentCount;
        const size_t len=end-start;
        if(len>1) {
            std::vector<double> tx(len,0),ty(len,0),clampedAng(len,0),clampedSc(len,0),medAng(len,0),medSc(len,0),devAng,devSc;
            for(size_t i=start+1;i<end;++i) {
                size_t lo=std::max(start+1,i>=4?i-4:start+1),hi=std::min(end-1,i+4);
                std::vector<double> va,vs;
                for(size_t j=lo;j<=hi;++j){va.push_back(items[j].angle);vs.push_back(items[j].scale);}
                medAng[i-start]=medianOf(va);medSc[i-start]=medianOf(vs);
                devAng.push_back(std::abs(items[i].angle-medAng[i-start]));
                devSc.push_back(std::abs(items[i].scale-medSc[i-start]));
            }
            const double madAng=std::max(0.0010,1.4826*medianOf(devAng));
            const double madSc=std::max(0.0012,1.4826*medianOf(devSc));
            double cumAng=0,cumSc=0,minX=0,maxX=0,minY=0,maxY=0,minA=0,maxA=0;
            for(size_t k=1;k<len;++k) {
                const auto& s=items[start+k];
                tx[k]=tx[k-1]+s.dx;
                ty[k]=ty[k-1]+s.dy;
                minX=std::min(minX,tx[k]);maxX=std::max(maxX,tx[k]);
                minY=std::min(minY,ty[k]);maxY=std::max(maxY,ty[k]);
                double ca=std::clamp(s.angle,medAng[k]-2.2*madAng,medAng[k]+2.2*madAng);
                double cs=std::clamp(s.scale,medSc[k]-2.2*madSc,medSc[k]+2.2*madSc);
                clampedAng[k]=ca;clampedSc[k]=cs;
                cumAng+=ca;cumSc+=cs;
                minA=std::min(minA,cumAng);maxA=std::max(maxA,cumAng);
            }
            if(len>longestLen) {longestLen=len;domPanX=tx[len-1];domPanY=ty[len-1];}
            maxExX=std::max(maxExX,maxX-minX);
            maxExY=std::max(maxExY,maxY-minY);
            maxRollPeak=std::max(maxRollPeak,(maxA-minA)*rad2deg);
            maxScaleNet=std::max(maxScaleNet,std::exp(std::abs(cumSc))-1.0);
            const double endX=tx[len-1],endY=ty[len-1];
            for(size_t k=0;k<len;++k) {
                double f=double(k)/double(len-1);
                double rx=tx[k]-endX*f,ry=ty[k]-endY*f;
                swaySq+=rx*rx+ry*ry;
                ++swayN;
            }
            if(len>=3) {
                for(size_t k=1;k+1<len;++k) {
                    const auto& s0=items[start+k];
                    const auto& s1=items[start+k+1];
                    double jx=0.5*(s1.dx-s0.dx),jy=0.5*(s1.dy-s0.dy);
                    jitterSq+=jx*jx+jy*jy;++jitterN;
                    double ja=0.5*(clampedAng[k+1]-clampedAng[k])*rad2deg;
                    double js=0.5*(clampedSc[k+1]-clampedSc[k]);
                    rollJitSq+=ja*ja;scaleJitSq+=js*js;++rotScaleN;
                }
            }
        }
    }
    return {
        {"duration",round4(duration)},
        {"aspect",round4(aspect)},
        {"frames",int(items.size())},
        {"segments",segmentCount},
        {"pan_x",round4(domPanX)},
        {"pan_y",round4(domPanY)},
        {"excursion_x",round4(maxExX)},
        {"excursion_y",round4(maxExY)},
        {"jitter_rms",round4(jitterN>0?std::sqrt(jitterSq/jitterN):0.0)},
        {"sway_rms",round4(swayN>0?std::sqrt(swaySq/swayN):0.0)},
        {"roll_peak_deg",round4(maxRollPeak)},
        {"roll_jitter_deg",round4(rotScaleN>0?std::sqrt(rollJitSq/rotScaleN):0.0)},
        {"scale_net",round4(maxScaleNet)},
        {"scale_jitter",round4(rotScaleN>0?std::sqrt(scaleJitSq/rotScaleN):0.0)},
        {"perspective_coverage",round4(persp)}
    };
}

namespace {
// Both Qt's scene graph and the FFmpeg renderer use these destination corners.
Quad quadAt(const gc::Clip& c,double rate,double aspect,int delta,const QJsonArray& samples,double zoom) {
    double pos=c.sourceAt(delta,rate);
    double t=c.clock.reverse?(c.sourceLength-pos)/rate-1e-6:pos/rate+1e-6;
    int lo=0,hi=int(samples.size());
    while(lo<hi){
        int mid=(lo+hi)/2;
        if(samples[mid].toObject()["time"].toDouble()<=t)lo=mid+1;
        else hi=mid;
    }
    const auto sample=samples[std::max(0,lo-1)].toObject();
    auto quad=sample["quad"].toObject();
    auto q=rigid(sample["x"].toDouble(),sample["y"].toDouble(),sample["a"].toDouble(1),sample["b"].toDouble(),aspect);
    for(int j=0;j<4;++j){
        auto p=quad[names[j]].toArray();
        if(p.size()==2)q[j]={p[0].toDouble(),p[1].toDouble()};
        q[j]=Point(.5,.5)+q[j]*zoom;
    }
    return q;
}
}

QVariantList analysis::projection(const gc::Clip& c,double rate,double aspect,int delta) {
    if (!c.stabilization) return {};
    const auto& path=c.stabilization->data;
    const auto samples=path["samples"].toArray();
    if (samples.empty() || !path["enabled"].toBool(true) || !covers(c,rate,path)) return {};
    if (!(aspect>0)) aspect=path["motion"].toObject()["aspect"].toDouble(1);
    auto q=quadAt(c,rate,aspect,delta,samples,path["zoom"].toDouble(1));
    QPolygonF target;
    for (auto p:q) target<<QPointF(p.x,p.y);
    QTransform t;
    if (!QTransform::squareToQuad(target,t)) return {};
    // Row-major matrix in normalized coordinates. QML scales it to the fitted video.
    return {t.m11(),t.m21(),t.m31(),t.m12(),t.m22(),t.m32(),t.m13(),t.m23(),t.m33()};
}

QString analysis::warp(const gc::Clip& c,double rate,double aspect,int lead,int frames) {
    if(!c.stabilization || frames<=0)return {};
    const auto path=c.stabilization->data;
    if(!path["enabled"].toBool(true) || !covers(c,rate,path))return {};
    const auto samples=path["samples"].toArray();
    if(samples.empty())return {};
    if(!(aspect>0))aspect=path["motion"].toObject()["aspect"].toDouble(1);
    double zoom=path["zoom"].toDouble(1);
    std::vector<Quad> points;
    points.reserve(frames);
    for(int i=0;i<frames;++i) points.push_back(quadAt(c,rate,aspect,i-lead,samples,zoom));
    QString filter=",perspective=sense=destination:eval=frame";
    int index=0;
    for(int j:{0,1,3,2}){
        auto k=QString::number(index++);
        filter+=":x"+k+"='W*"+coordinate(points,j,false,0,frames)+"':y"+k+"='H*"+coordinate(points,j,true,0,frames)+"'";
    }
    return filter;
}

QVariantMap analysis::strengthKey(const gc::Clip& c,double rate,int frame){
    if(!c.stabilization || frame<c.start || frame>=c.end())return {};
    auto& data=c.stabilization->data;
    auto samples=data["samples"].toArray();
    if(samples.empty())return {};
    double pos=c.sourceAt(frame-c.start,rate);
    double time=c.clock.reverse?(c.sourceLength-pos)/rate-1e-6:pos/rate+1e-6;
    int lo=0,hi=int(samples.size());
    while(lo<hi){
        int mid=(lo+hi)/2;
        if(samples[mid].toObject()["time"].toDouble()<=time)lo=mid+1;
        else hi=mid;
    }
    time=samples[std::max(0,lo-1)].toObject()["time"].toDouble();
    auto opts=settings(data["settings"].toObject());
    bool found=false;
    for(auto k:opts["keys"].toArray())if(std::abs(k.toObject()["time"].toDouble()-time)<1e-6)found=true;
    return {{"time",time},{"value",strength(opts,time)},{"has",found}};
}
