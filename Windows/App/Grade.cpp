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
                n=parts[1].toInt();if(n<2 || n>128)return false;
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
// Convert transfer functions in linear light. SDR reference white maps to HLG 75%.
double hlg(double x){return x<=1./12?std::sqrt(3*x):.17883277*std::log(12*x-.28466892)+.55991073;}
RGB convert(RGB v,QString transfer,bool hdr) {
    bool pq=transfer=="smpte2084",arib=transfer=="arib-std-b67";
    if(hdr && arib)return v;
    if(!pq && !arib) {
        if(!hdr)return v;
        for(auto& x:v)x=x<.081?x/4.5:std::pow((x+.099)/1.099,1/.45);
        auto [r,g,b]=v;
        v={.6274*r+.3293*g+.0433*b,.0691*r+.9195*g+.0114*b,.0164*r+.088*g+.8956*b};
        for(auto& x:v)x=hlg(x*.265);
        return v;
    }
    for(auto& x:v) {
        if(pq) {
            double y=std::pow(x,32./2523);
            x=std::pow(10*std::pow(std::max(0.,y-.8359375)/(18.8515625-18.6875*y),16384./2610),1/1.2);
        } else x=x<=.5?x*x/3:(std::exp((x-.55991073)/.17883277)+.28466892)/12;
    }
    if(hdr){for(auto& x:v)x=hlg(x);return v;}
    auto [r,g,b]=v;
    v={1.6605*r-.5876*g-.0729*b,-.1246*r+1.1329*g-.0083*b,-.0182*r-.1006*g+1.1188*b};
    for(auto& x:v) {
        x=std::max(0.,x);x=unit(5*x/(1+4*x));
        x=x<.018?4.5*x:1.099*std::pow(x,.45)-.099;
    }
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
    QByteArray seed=QJsonDocument(QJsonArray{g,lv,hs,transfer,hdr}).toJson(QJsonDocument::Compact);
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
        const QStringList colors{"reds","yellows","greens","cyans","blues","magentas"};
        QByteArray data="LUT_3D_SIZE 32\n";
        for(int b=0;b<32;++b)for(int y=0;y<32;++y)for(int r=0;r<32;++r) {
            RGB v=convert({r/31.,y/31.,b/31.},transfer,hdr);
            if(!name.isEmpty()) {
                RGB style=lut.n?lut.sample(v):look(v,name);
                for(int i=0;i<3;++i)v[i]+=(style[i]-v[i])*mix;
            }
            v=user.apply(v);
            if(!lv.empty())for(auto& x:v)x=std::pow(unit((x*255-low)/(high-low)),1/gamma);
            for(auto it=shifts.begin();it!=shifts.end();++it) {
                auto shift=it.value().toObject();
                auto col=QColor::fromRgbF(unit(v[0]),unit(v[1]),unit(v[2]));
                double h=std::max(0.,360.*col.hslHueF());
                double weight=it.key()=="master"?1:unit(1-std::abs(std::remainder(h-60*colors.indexOf(it.key()),360.))/60);
                double light=shift["lightness"].toDouble()*weight/100;
                col=QColor::fromHslF(std::fmod(h+shift["hue"].toDouble()*weight+720,360.)/360,
                    unit(col.hslSaturationF()*(1+shift["saturation"].toDouble()*weight/100)),
                    unit(col.lightnessF()*(1-std::abs(light))+std::max(0.,light)));
                v={col.redF(),col.greenF(),col.blueF()};
            }
            for(int i=0;i<3;++i)data+=QByteArray::number(unit(v[i]),'f',6)+(i==2?'\n':' ');
        }
        QSaveFile output(path);
        if(!output.open(QIODevice::WriteOnly) || output.write(data)!=data.size() || !output.commit())return QStringLiteral("error");
    }
    return ",scale=in_color_matrix="+QString(wide?"bt2020":"bt709")+",format=gbrap16le,lut3d=file="+file+
        ":interp=tetrahedral,scale=out_color_matrix="+(hdr?"bt2020":"bt709")+",format="+(hdr?"yuva444p10le":"yuva444p");
}
