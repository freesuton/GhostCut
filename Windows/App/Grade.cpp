#include "Media.h"
#include <QSaveFile>
#include <QFileInfo>
#include <QDir>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QColor>
#include <QFile>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
using RGB=std::array<double,3>;
double unit(double x){return std::clamp(x,0.,1.);}
struct Cube {
    int n=0;
    std::vector<RGB> data;
    bool read(QString path) {
        QFile f(path);
        if(!path.endsWith(".cube",Qt::CaseInsensitive) || !QFileInfo(path).isFile() || f.size()>96*1024*1024 || !f.open(QIODevice::ReadOnly))return false;
        while(!f.atEnd()) {
            auto line=f.readLine().split('#').first().simplified();
            if(line.isEmpty() || line.startsWith("TITLE") || line.startsWith("DOMAIN_"))continue;
            auto parts=line.split(' ');
            if(parts.size()==2 && parts[0]=="LUT_3D_SIZE") {
                n=parts[1].toInt();if(n<2 || n>256)return false;
            }else {
                if(parts.size()!=3 || int(data.size())>=n*n*n)return false;
                RGB row{};
                for(int i=0;i<3;++i) {
                    bool ok;
                    row[i]=parts[i].toDouble(&ok);
                    if(!ok || !std::isfinite(row[i]))return false;
                }
                data.push_back(row);
            }
        }
        return n>=2 && int(data.size())==n*n*n;
    }
    RGB sample(RGB v) const {
        RGB out{};
        int offsets[3]{};
        for(int i=0;i<3;++i) {
            v[i]=unit(v[i])*(n-1);
            offsets[i]=std::min(n-2,int(v[i]));
            v[i]-=offsets[i];
        }
        for(int mask=0;mask<8;++mask) {
            double w=1;int pos=0;
            for(int i=2;i>=0;--i) {
                int high=(mask>>i)&1;
                w*=high?v[i]:1-v[i];
                pos=pos*n+offsets[i]+high;
            }
            for(int i=0;i<3;++i)out[i]+=w*data[pos][i];
        }
        return out;
    }
};
double luma(RGB v){return .2126*v[0]+.7152*v[1]+.0722*v[2];}
RGB tint(RGB v,RGB delta,double amount=1) {
    for(int i=0;i<3;++i)v[i]=unit(v[i]+amount*delta[i]);
    return v;
}
RGB split(RGB v,RGB dark,RGB bright) {
    double l=unit(luma(v));
    return tint(tint(v,dark,(1-l)*(1-l)),bright,l*l);
}
RGB contrast(RGB v,double k) {
    for(double& x:v){x=unit(x);x=unit(x+2*k*(x*x*(3-2*x)-x));}
    return v;
}
RGB saturate(RGB v,double k) {
    double l=luma(v);
    for(double& x:v)x=unit(l+k*(x-l));
    return v;
}
RGB band(RGB v,double center,double width,double shift,double sat,double value=1) {
    QColor c=QColor::fromRgbF(unit(v[0]),unit(v[1]),unit(v[2]));
    double h=std::max(0.,360.*c.hsvHueF()),s=c.hsvSaturationF();
    double d=std::abs(std::remainder(h-center,360.));
    if(d>=width)return v;
    double w=(.5+.5*std::cos(d/width*3.14159265))*std::min(1.,s*2.5);
    c=QColor::fromHsvF(std::fmod(h+shift*w+360,360.)/360,unit(s*(1+(sat-1)*w)),unit(c.valueF()*(1+(value-1)*w)));
    return {c.redF(),c.greenF(),c.blueF()};
}
RGB wheel(QJsonObject g,QString name) {
    auto w=g[name].toObject();
    double x=w["x"].toDouble(),y=w["y"].toDouble(),a=std::atan2(y,x);
    double m=.22*unit(std::hypot(x,y)),level=.002*g[name+"Level"].toDouble();
    return {level+m*std::cos(a),level+m*std::cos(a-2.0943951),level+m*std::cos(a+2.0943951)};
}
struct Recipe {
    double ev=0,k=0,sat=0,temp=0,hue=0;
    RGB dark{},mid{},light{},lift{};
    double fade=0;
    RGB apply(RGB v) const {
        for(auto& x:v)x*=std::exp2(ev);
        v[0]+=temp*.0024;v[2]-=temp*.0024;v[1]-=hue*.002;
        double l=unit(luma(v));
        for(int i=0;i<3;++i) {
            double x=v[i]+dark[i]*(1-l)+mid[i]*4*l*(1-l)+light[i]*l+lift[i];
            v[i]=((x-.5)*(1+k*.012)+.5)*(1-fade)+fade;
        }
        l=luma(v);for(auto& x:v)x=l+(x-l)*(1+sat*.01);
        return v;
    }
};
RGB look(RGB v,const QString& name) {
    if(name=="Faded")return Recipe{0,-18,-20,0,0,{},{},{},{},.07}.apply(v);
    if(name=="Warm film")return Recipe{0,8,-8,18,0,{},{},{},{.02,0,-.02},.03}.apply(v);
    if(name=="Teal and orange")return Recipe{0,12,10,0,0,{-.05,.01,.05},{},{.06,.01,-.05}}.apply(v);
    if(name=="Cool night")return Recipe{-.25,6,-15,-22}.apply(v);
    if(name=="Mono")return Recipe{0,14,-100}.apply(v);
    if(name=="Golden hour")return saturate(contrast(split(v,{-.012,0,.03},{.085,.04,-.06}),.08),1.08);
    if(name=="Bleach bypass")return tint(contrast(saturate(v,.42),.42),{-.01,0,.008});
    if(name=="Pastel") {
        for(auto& x:v)x=std::pow(unit(x),.8);
        v=contrast(v,-.36);for(auto& x:v)x=.14+.86*x;
        return saturate(split(v,{.03,0,.05},{.01,0,.012}),.8);
    }
    if(name=="Film print") {
        v=tint(v,{.126,.0872,.113});
        for(auto& x:v)x=std::pow(x,.9273);
        v=band(v,28,22,4.3723,1.1754);
        v=band(v,110,60,-6.7912,.8993);
        v=band(v,210,45,-3.0058,1.0943);
        v=split(v,{-.2338,-.1982,-.2908},{-.1016,-.0275,-.071});
        v=band(saturate(contrast(v,.1846),.8248),356,20,0,1.0324,1.0304);
        for(auto& x:v)x=.035+.965*x;
    }
    return v;
}
// Exact HSL conversion and Photoshop-style Hue/Saturation matching GhostCut/Engine/ClipEffects.swift.
RGB toHsl(RGB c) {
    double mx=std::max({c[0],c[1],c[2]}),mn=std::min({c[0],c[1],c[2]}),l=(mx+mn)/2;
    double d=mx-mn;
    if(d<=1e-9)return {0,0,l};
    double s=l>.5?d/(2-mx-mn):d/(mx+mn);
    double h=0;
    if(mx==c[0])h=(c[1]-c[2])/d+(c[1]<c[2]?6:0);
    else if(mx==c[1])h=(c[2]-c[0])/d+2;
    else h=(c[0]-c[1])/d+4;
    return {h*60,s,l};
}
RGB fromHsl(double h,double s,double l) {
    if(s<=1e-9)return {l,l,l};
    double q=l<.5?l*(1+s):l+s-l*s,p=2*l-q;
    auto f=[&](double t) {
        if(t<0)t+=1;
        if(t>1)t-=1;
        if(t<1./6)return p+(q-p)*6*t;
        if(t<.5)return q;
        if(t<2./3)return p+(q-p)*(2./3-t)*6;
        return p;
    };
    double hh=h/360;
    return {f(hh+1./3),f(hh),f(hh-1./3)};
}
RGB applyHueSaturation(RGB v,const QJsonObject& shifts) {
    if(shifts.empty())return v;
    static const QStringList ranges{"master","reds","yellows","greens","cyans","blues","magentas"};
    auto [h,s,l]=toHsl({unit(v[0]),unit(v[1]),unit(v[2])});
    double dh=0,ds=0,dl=0;
    for(int i=0;i<ranges.size();++i) {
        auto it=shifts.find(ranges[i]);
        if(it==shifts.end() || !it.value().isObject())continue;
        auto sh=it.value().toObject();
        double shH=sh["hue"].toDouble(),shS=sh["saturation"].toDouble(),shL=sh["lightness"].toDouble();
        if(!shH && !shS && !shL)continue;
        double w=1;
        if(i>0) {
            if(s<=1e-9)continue;
            double center=(i-1)*60.;
            double d=std::abs(std::fmod(h-center+540.,360.)-180.);
            w=d<=15?1:d>=45?0:1-(d-15)/30.;
            if(w<=0)continue;
        }
        dh+=shH*w;
        ds+=shS/100.*w;
        dl+=shL/100.*w;
    }
    ds=std::clamp(ds,-1.,1.);
    dl=std::clamp(dl,-1.,1.);
    h=std::fmod(h+dh+720.,360.);
    if(s>1e-9) s=ds<0?s*(1+ds):s+(1-s)*ds;
    l=dl<0?l*(1+dl):l+(1-l)*dl;
    return fromHsl(h,unit(s),unit(l));
}
// Convert transfer functions in linear light matching GhostCut/Engine/SourceColor.swift.
// HLG puts diffuse white at 75% (scene light 0.2647, BT.2408); PQ puts diffuse white at 203 nits.
double hlg(double x){return x<=1./12?std::sqrt(3*std::max(0.,x)):.17883277*std::log(12*x-.28466892)+.55991073;}
double rec709Oetf(double x){double v=unit(x);return v<.018?4.5*v:1.099*std::pow(v,.45)-.099;}
RGB rollOff(RGB c,double knee) {
    double peak=std::max({c[0],c[1],c[2]});
    if(peak<=knee)return c;
    double scale=(knee+(1-knee)*(1-std::exp(-(peak-knee)/(1-knee))))/peak;
    return {c[0]*scale,c[1]*scale,c[2]*scale};
}
RGB convert(RGB v,QString transfer,bool hdr) {
    bool pq=transfer=="smpte2084",arib=transfer=="arib-std-b67";
    if(hdr && arib)return v;
    if(!pq && !arib) {
        if(!hdr)return v;
        for(auto& x:v)x=x<.081?x/4.5:std::pow((x+.099)/1.099,1/.45);
        auto [r,g,b]=v;
        v={.6274*r+.3293*g+.0433*b,.0691*r+.9195*g+.0114*b,.0164*r+.088*g+.8956*b};
        for(auto& x:v)x=hlg(x*.2647);
        return v;
    }
    // Decode HDR to linear light where diffuse white = 1.0 (BT.2408).
    for(auto& x:v) {
        if(pq) {
            double p=std::pow(std::max(0.,x),32./2523);
            double y=std::pow(std::max(0.,p-.8359375)/(18.8515625-18.6875*p),16384./2610);
            x=y*(10000./203.);
        } else {
            double e=x<=.5?x*x/3:(std::exp((x-.55991073)/.17883277)+.28466892)/12;
            x=e/.2647;
        }
    }
    if(hdr) {
        for(auto& x:v)x=hlg(x*.2647);
        return v;
    }
    auto [r,g,b]=v;
    v={std::max(0.,1.6605*r-.5876*g-.0729*b),
       std::max(0.,-.1246*r+1.1329*g-.0083*b),
       std::max(0.,-.0182*r-.1006*g+1.1188*b)};
    double y=.2126*v[0]+.7152*v[1]+.0722*v[2];
    if(y>1e-6) {
        double target=.317*std::pow(y,.88)+.0143*std::min(1.,y/.02);
        double scale=target/y;
        double grey=y*scale;
        for(auto& x:v)x=grey+(x*scale-grey)*.88;
    }
    v=rollOff(v,.85);
    for(auto& x:v)x=rec709Oetf(x);
    return v;
}
}

bool media::validCube(QString path){return Cube{}.read(path);}

QString media::gradeFilter(QJsonObject fx,QString transfer,bool hdr,const QString& graph) {
    auto g=fx["grade"].toObject(),lv=fx["levels"].toObject(),hs=fx["hueSaturation"].toObject();
    if(g["off"].toBool())g={};
    if(!lv["on"].toBool(true))lv={};
    if(!hs["on"].toBool(true))hs={};
    bool wide=transfer=="smpte2084" || transfer=="arib-std-b67";
    if(!wide && !hdr && g.empty() && lv.empty() && hs.empty())return {};
    QByteArray seed=QJsonDocument(QJsonArray{g,lv,hs,transfer,hdr,3}).toJson(QJsonDocument::Compact);
    auto file="grade-"+QString::fromLatin1(QCryptographicHash::hash(seed,QCryptographicHash::Sha256).toHex())+".cube";
    auto path=QFileInfo(graph).dir().filePath(file);
    if(!QFile::exists(path)) {
        Recipe user{g["exposure"].toDouble(),g["contrast"].toDouble(),g["saturation"].toDouble(),
            g["temperature"].toDouble(),g["tint"].toDouble(),wheel(g,"shadows"),wheel(g,"midtones"),wheel(g,"highlights")};
        auto name=g["look"].toString();
        Cube lut;
        if(name.endsWith(".cube",Qt::CaseInsensitive) && !lut.read(name))return QStringLiteral("error");
        double mix=unit(g["lookIntensity"].toDouble(1));
        double low=lv["black"].toDouble(),high=std::max(low+1,lv["white"].toDouble(255));
        double gamma=std::clamp(lv["midtones"].toDouble(1),.01,10.);
        auto shifts=hs["shifts"].toObject();
        constexpr int dim=33;
        QByteArray data="LUT_3D_SIZE 33\n";
        for(int b=0;b<dim;++b)for(int y=0;y<dim;++y)for(int r=0;r<dim;++r) {
            RGB v=convert({r/32.,y/32.,b/32.},transfer,hdr);
            if(!name.isEmpty()) {
                RGB style=lut.n?lut.sample(v):look(v,name);
                for(int i=0;i<3;++i)v[i]+=(style[i]-v[i])*mix;
            }
            v=user.apply(v);
            // Match Mac pipeline order: Grade -> Hue/Saturation -> Levels.
            if(!shifts.empty())v=applyHueSaturation(v,shifts);
            if(!lv.empty())for(auto& x:v)x=std::pow(unit((x*255-low)/(high-low)),1/gamma);
            for(int i=0;i<3;++i)data+=QByteArray::number(unit(v[i]),'f',6)+(i==2?'\n':' ');
        }
        QSaveFile output(path);
        if(!output.open(QIODevice::WriteOnly) || output.write(data)!=data.size() || !output.commit())return QStringLiteral("error");
    }
    return ",scale=in_color_matrix="+QString(wide?"bt2020":"bt709")+",format=gbrap16le,lut3d=file="+file+
        ":interp=tetrahedral,scale=out_color_matrix="+(hdr?"bt2020":"bt709")+",format="+(hdr?"yuva444p10le":"yuva444p");
}
