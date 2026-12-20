#include "Effects.h"
#include <algorithm>
#include <cmath>
#include <QColor>

namespace {
QString num(double x){return QString::number(x,'f',9);}
QString curve(QString name,QString p) {
    auto x="clip("+p+",0,1)";
    if(name=="easeIn")return "pow("+x+",3)";
    if(name=="easeOut")return "(1-pow(1-"+x+",3))";
    if(name=="smooth")return "("+x+"*"+x+"*(3-2*"+x+"))";
    return x;
}
}

std::map<int,fx::Edge> fx::overlaps(const gc::State& s,const std::vector<gc::Clip>& clips) {
    std::map<int,Edge> plan;
    for(auto& b:clips)if(!b.transition.empty() && b.track>0) {
        for(auto& a:clips)if(a.track==b.track && a.end()==b.start) {
            auto& x=plan[a.id];auto& y=plan[b.id];
            if(b.transition=="dipToBlack"){
                y.dip=true;x.out=y.in=std::min({a.length,b.length,std::max(1,qRound(b.transitionSeconds*s.rate/2))});
            }else{
                int want=std::min({a.length,b.length,qRound(b.transitionSeconds*s.rate)});
                int head=b.available(s.rate,true),tail=std::max(0,a.available(s.rate,false)-a.length);
                y.wipe=b.transition=="wipe";
                if(head>=want || head>=tail)y.lead=std::min(want,head);else x.tail=std::min(want,tail);
                y.in=y.lead+x.tail;
            }
            if(a.link && b.link)for(auto& left:clips)if(left.track<0 && left.link==a.link && left.end()==b.start)
                for(auto& right:clips)if(right.track==left.track && right.link==b.link && right.start==b.start) {
                    auto& l=plan[left.id];auto& r=plan[right.id];
                    l.tail=std::min(x.tail,std::max(0,left.available(s.rate,false)-left.length));
                    r.lead=std::min(y.lead,right.available(s.rate,true));
                    if(y.dip){l.out=x.out;r.in=y.in;r.dip=true;}
                    else l.out=r.in=l.tail+r.lead;
                }
        }
    }
    return plan;
}

// Sample the same source clock used for trims, captions and project I/O.
// Accumulate the slope changes in one expression (no per-frame process or duplicated input).
QString fx::clock(const gc::Clip& c,double rate,bool video) {
    auto& p=c.clock;
    if(p.freeze)return "setpts=PTS-STARTPTS";
    double start=c.in/rate,stop=p.source(start,c.length/rate);
    std::vector<double> sample{0};
    if(p.ramped) {
        for(auto [a,b]:{std::pair{p.a,p.b},std::pair{p.c,p.d}}){
            a=std::max(a,start);b=std::min(b,stop);
            if(b<=a)continue;
            for(int i=0;i<=24;++i) {
                double x=a-start+(b-a)*i/24;
                if(x>sample.back()+1e-7)sample.push_back(x);
            }
        }
    }
    if(stop-start>sample.back()+1e-7)sample.push_back(stop-start);
    if(video) {
        QString out=p.reverse?"reverse,":"";
        if(!p.ramped && p.speed==1)return out+"setpts=PTS-STARTPTS";
        QString e="0";double prev=0;
        for(size_t i=1;i<sample.size();++i) {
            double x=sample[i-1],y=sample[i];
            double slope=p.span(start+x,start+y)/(y-x);
            if(std::abs(slope-prev)>1e-8)e+="+("+num(slope-prev)+")*max(0,(PTS-STARTPTS)*TB-"+num(x)+")";
            prev=slope;
        }
        return out+"settb=AVTB,setpts='("+e+")/TB'";
    }
    QString out=p.reverse?"areverse,asetpts=PTS-STARTPTS":"asetpts=PTS-STARTPTS";
    if(!p.ramped && p.speed==1)return out;
    double lo=std::min({p.first,p.last,p.speed}),hi=std::max({p.first,p.last,p.speed});
    int stages=std::max(1,int(std::ceil(std::log2(std::max(hi,1/lo)))));
    auto tempo=[&](double x){return num(std::pow(p.velocity(start+x),1./stages));};
    QStringList commands;
    for(size_t i=1;i+1<sample.size();++i)commands<<num(sample[i])+" atempo tempo "+tempo(sample[i]);
    if(!commands.isEmpty())out+=",asendcmd=c='"+commands.join(";")+"'";
    for(int i=0;i<stages;++i)out+=",atempo="+tempo(0);
    return out;
}

QString fx::audio(const gc::Clip& c,const gc::State& s,const QJsonObject& effects,Edge edge) {
    auto sec=[&](int t){return num(t/s.rate);};
    QString result;
    auto eq=effects["eq"].toObject();
    if(eq["on"].toBool()){
        if(eq["cutRumble"].toBool())result+=",highpass=f=80:t=q:w=0.71";
        for(auto [key,f]:{std::pair{"bass",150},std::pair{"mid",1000},std::pair{"treble",5000}}) {
            auto gain=eq[key].toDouble();
            if(gain)result+=",equalizer=f="+QString::number(f)+":t=q:w=0.7:g="+num(gain);
        }
    }
    if(edge.in)result+=",afade=in:d="+sec(edge.in)+":curve=qsin";
    if(edge.out)result+=",afade=out:st="+sec(std::max(0,c.length-edge.out))+":d="+sec(edge.out)+":curve=qsin";
    auto& track=s.tracks.at(c.track);
    QStringList factors;
    if(c.fadeIn)factors<<curve(effects["fadeInCurve"].toString(),"t/"+sec(c.fadeIn));
    if(c.fadeOut)factors<<curve(effects["fadeOutCurve"].toString(),"("+sec(c.length)+"-t)/"+sec(c.fadeOut));
    if(track.duckUnder) {
        QString low=num(std::pow(10.,track.duckDB/20)),envelope="0";
        for(auto& other:s.clips)if(other.track<0 && s.tracks.at(other.track).identity==track.duckUnder &&
            s.enabled(other.track) && other.start<c.end()+s.rate && other.end()>c.start-s.rate) {
            auto a=sec(other.start-c.start),b=sec(other.end()-c.start);
            envelope="max("+envelope+",clip(min(1+(t-("+a+"))/0.15,1+("+b+"-t)/0.35),0,1))";
        }
        factors<<"(1-(1-"+low+")*"+envelope+")";
    }
    if(!factors.empty())result+=",volume='"+factors.join("*")+"':eval=frame";
    return result;
}

QString fx::video(const gc::Clip& c,double rate,QSize size,const QJsonObject& effects,Edge edge,bool hdr) {
    auto sec=[&](int t){return num(t/rate);};
    QString result;
    auto mask=effects["mask"].toObject(),key=effects["greenScreen"].toObject();
    if(key["on"].toBool())result+=",format="+QString(hdr?"yuva444p10le":"yuva444p")+",chromakey="+QString(key["blue"].toBool()?"0x0000ff":"0x00ff00")+
        ":"+num(std::clamp(key["threshold"].toDouble(40)*.005,.01,.8))+":"+num(key["feather"].toDouble(10)*.005);
    if(edge.dip && edge.in)result+=",fade=in:d="+sec(edge.in);
    if(edge.out)result+=",fade=out:st="+sec(c.length-edge.out)+":d="+sec(edge.out);
    QStringList alpha;
    if(!edge.dip && edge.in)alpha<<(edge.wipe?"lte(X/W,T/"+sec(edge.in)+")":curve("linear","T/"+sec(edge.in)));
    if(c.fadeIn)alpha<<curve(effects["fadeInCurve"].toString(),"T/"+sec(c.fadeIn));
    if(c.fadeOut)alpha<<curve(effects["fadeOutCurve"].toString(),"("+sec(c.length)+"-T)/"+sec(c.fadeOut));
    if(mask["on"].toBool()) {
        result+=",format="+QString(hdr?"yuva444p10le":"yuva444p")+",pad="+QString::number(size.width())+":"+QString::number(size.height())+":(ow-iw)/2:(oh-ih)/2:color=black@0";
        double angle=mask["rotation"].toDouble()*3.14159265/180;
        double w=mask["width"].toDouble(.6)*size.width()/2,h=mask["height"].toDouble(.6)*size.height()/2;
        double r=std::min(w,h)*mask["corners"].toDouble()/100;
        auto x="(X-W*"+num(mask["x"].toDouble(.5))+")",y="(Y-H*"+num(mask["y"].toDouble(.5))+")";
        auto dx="abs("+x+"*"+num(std::cos(angle))+"+"+y+"*"+num(std::sin(angle))+")-"+num(w-r);
        auto dy="abs("+y+"*"+num(std::cos(angle))+"-"+x+"*"+num(std::sin(angle))+")-"+num(h-r);
        auto distance="(st(0,"+dx+");st(1,"+dy+");hypot(max(ld(0),0),max(ld(1),0))+min(0,max(ld(0),ld(1)))-"+num(r)+")";
        auto feather=num(std::max(.01,mask["feather"].toDouble()*size.height()/1080.));
        alpha<<"clip(0.5"+QString(mask["keepOutside"].toBool()?"+":"-")+distance+"/"+feather+",0,1)";
    }
    if(!alpha.empty())result+=",format="+QString(hdr?"yuva444p10le":"yuva444p")+",geq=lum='lum(X,Y)':cb='cb(X,Y)':cr='cr(X,Y)':a='alpha(X,Y)*"+alpha.join("*")+"':i=nearest";
    return result;
}

QString fx::shadow(QString layer,QString index,QStringList& filters,QJsonObject effects,QSize size,bool hdr) {
    auto shade=effects["dropShadow"].toObject();
    auto mask=effects["mask"].toObject();
    if(shade.isEmpty() && mask["on"].toBool() && mask["shadow"].toDouble()>0) {
        double k=std::clamp(mask["shadow"].toDouble()/100.,0.,1.);
        shade={{"on",true},{"opacity",.8*k},{"blur",12+48*k},{"distance",4+14*k}};
    }
    if(!shade["on"].toBool())return layer;
    auto rgb=shade["color"].toObject();
    auto col=QColor::fromRgbF(rgb["r"].toDouble(),rgb["g"].toDouble(),rgb["b"].toDouble()).name();
    double angle=shade["angle"].toDouble(180)*3.14159265/180;
    double k=size.height()/1080.,dist=k*shade["distance"].toDouble(5);
    auto x=QString::number(qRound(std::sin(angle)*dist)),y=QString::number(qRound(-std::cos(angle)*dist));
    auto fmt=hdr?"yuv420p10":"auto";
    filters<<layer+"split[original"+index+"][shadow"+index+"]";
    filters<<"[shadow"+index+"]format=rgba,drawbox=c="+col+":t=fill,colorchannelmixer=aa="+num(shade["opacity"].toDouble(.6))+
        ",gblur=sigma="+num(std::max(.01,k*shade["blur"].toDouble(14)))+"[soft"+index+"]";
    // Offset the shadow on a transparent surface before compositing the sharp original.
    filters<<"[soft"+index+"]pad=iw*3:ih*3:iw+("+x+"):ih+("+y+"):color=black@0,crop=iw/3:ih/3:iw/3:ih/3[shift"+index+"]";
    filters<<"[shift"+index+"][original"+index+"]overlay=format="+fmt+":alpha=straight[cast"+index+"]";
    return "[cast"+index+"]";
}
