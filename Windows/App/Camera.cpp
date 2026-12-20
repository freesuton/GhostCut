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
// Local linear regression avoids slowing down constant-speed pans near the ends.
// Solve each shot independently, using the exact same DaVinci-aligned curves and
// L1 refinement as CameraPath.swift.
std::vector<Pose> targets(const std::vector<Pose>& raw,const std::vector<Step>& steps,QJsonObject opts,double aspect,bool cornerAxes=false) {
    auto out=raw;
    const double smooth=std::clamp(opts["smooth"].toDouble(),0.,1.);
    const double ratio=std::clamp(opts["croppingRatio"].toDouble(),0.,1.);
    const double headroom=1.0-ratio;
    const bool autoZoom=opts["autoZoom"].toBool();
    const double cropScale=autoZoom?(0.15+1.70*headroom):1.0;
    const double sigma=(0.03+0.35*smooth+1.80*smooth*smooth)*cropScale;
    for(int start=0,end=0;start<int(raw.size());start=end){
        ++end;
        while(end<int(raw.size()) && steps[end].segment==steps[start].segment)++end;
        if(opts["cameraLock"].toBool()){
            std::fill(out.begin()+start,out.begin()+end,raw[(start+end)/2]);continue;
        }
        if(!smooth)continue;
        for(int i=start,left=start;i<end;++i){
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
            double det=w*wtt-wt*wt;
            if(det>1e-12)out[i]+=(v*wtt-vt*wt)/det;
        }
        if(opts["optimizePath"].toBool()){
            const std::array<double,4> budgets=!autoZoom
                ? std::array<double,4>{1e6,1e6,1e6,1e6}
                : cornerAxes
                ? std::array<double,4>{0.5*headroom,0.5*headroom,0.5*headroom,0.5*headroom}
                : std::array<double,4>{0.5*headroom*aspect,0.5*headroom,0.35*headroom,0.5*headroom};
            const double effectiveSmooth=std::min(1.5,smooth*cropScale);
            for(int axis=0;axis<4;++axis){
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
    std::vector<Step> steps;
    std::vector<Pose> raw,upper,lower;
    std::vector<Matrix> frames;
    Pose pose{};
    Matrix acc=Matrix::eye();
    int segment=-1,uncertain=0;
    for(auto entry:motion["steps"].toArray()){
        check();
        auto s=entry.toObject();
        double time=s["time"].toDouble();
        if(!steps.empty() && time<=steps.back().time)throw QString("Invalid motion timestamps.");
        bool reset=segment!=s["segment"].toInt();
        segment=s["segment"].toInt();
        double angle=s["angle"].toDouble(),scale=s["logScale"].toDouble(),x=s["x"].toDouble(),y=s["y"].toDouble();
        auto h=s["homography"].toArray();
        if(h.empty() && !steps.empty())++uncertain;
        if(reset)pose={};
        else if(translation){pose[0]-=s["dx"].toDouble();pose[1]-=s["dy"].toDouble();}
        else{
            pose[2]-=angle;pose[3]-=scale;
            double a=std::cos(pose[2])*std::exp(pose[3]),b=std::sin(pose[2])*std::exp(pose[3]);
            pose[0]-=a*x-b*y;pose[1]-=b*x+a*y;
        }
        raw.push_back(pose);
        if(perspective){
            double a=std::cos(angle)*std::exp(scale),b=std::sin(angle)*std::exp(scale);
            Matrix m(a,-b/aspect,x/aspect,b*aspect,a,y,0,0,1);
            if(h.size()==8)for(int j=0;j<8;++j)m.val[j]=h[j].toDouble();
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
        steps.push_back({time,steps.empty()?0:steps.back().segment+int(reset),strength(opts,time)});
    }
    if(steps.empty())throw QString("No motion data.");
    int n=int(steps.size());
    if(opts["optimizePath"].toBool())for(int i=0,end=0;i<n;i=end){
        ++end;while(end<n && steps[end].segment==steps[i].segment)++end;
        for(int j=i;j<end;++j){
            double k=std::clamp(std::min(i?(steps[j].time-steps[i].time)/.16:1.,end<n?(steps[end-1].time-steps[j].time)/.16:1.),0.,1.);
            steps[j].weight*=k*k*(3-2*k);
        }
    }
    auto safe=opts;
    if(uncertain>std::max(3,n/20))safe["optimizePath"]=false;
    auto target=targets(raw,steps,safe,aspect,false);
    if(perspective){upper=targets(upper,steps,opts,aspect,true);lower=targets(lower,steps,opts,aspect,true);}
    QJsonArray samples;
    std::vector<Quad> corners;
    const double retainedMin=std::max(0.25,std::min(1.0,opts["croppingRatio"].toDouble()));
    double zoom=1,cap=1.0/retainedMin;
    bool automatic=opts["autoZoom"].toBool();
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
        auto p=apply(1);
        Quad q=quad(p);
        bool useWarp=false;
        if(perspective) {
            const auto& t=upper[i];const auto& b=lower[i];
            cv::Point2f src[4]={{-.5,-.5},{.5,-.5},{.5,.5},{-.5,.5}};
            cv::Point2f dst[4]={{float(t[0]),float(t[1])},{float(t[2]),float(t[3])},{float(b[2]),float(b[3])},{float(b[0]),float(b[1])}};
            Matrix m=cv::getPerspectiveTransform(src,dst);
            Quad candidate;
            if(project(m*frames[i].inv(),candidate)){
                candidate=limitDistortion(blend(candidate,steps[i].weight),aspect);
                if(needed(candidate)<1e9){useWarp=true;q=candidate;}
            }
        }
        if(automatic && needed(q)>cap){
            double lo=0,hi=1;
            for(int j=0;j<14;++j){
                double mid=.5*(lo+hi);
                if(needed(useWarp?blend(q,mid):quad(apply(mid)))<=cap)lo=mid;else hi=mid;
            }
            if(useWarp)q=blend(q,lo);
            else {p=apply(lo);q=quad(p);}
        }
        if(automatic)zoom=std::max(zoom,needed(q));
        QJsonObject sample{{"time",steps[i].time},{"x",p[0]},{"y",p[1]},{"a",p[2]},{"b",p[3]}};
        if(useWarp){
            QJsonObject warp;
            for(int j=0;j<4;++j)warp[names[j]]=QJsonArray{q[j].x,q[j].y};
            sample["quad"]=warp;
        }
        samples.append(sample);
        corners.push_back(q);
    }
    if(automatic && zoom>1.005 && opts["optimizePath"].toBool() && !opts["cameraLock"].toBool())fitFrame(samples,zoom,corners);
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
