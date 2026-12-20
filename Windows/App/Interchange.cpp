#include "Typeset.h"
#include <QFileInfo>
#include <QXmlStreamWriter>

// FCPXML interchange references the original files. A gap anchors all lanes,
// including sequences whose first clip starts after the first frame.
bool media::fcpxml(const gc::State& s,const QList<Asset>& assets,const QString& path,bool range) {
    int end=0;
    for(auto& c:s.clips)end=std::max(end,c.end());
    int first=range?std::max(0,s.inPoint):0;
    if(range && s.outPoint>=0)end=std::min(end,s.outPoint);
    if(end<=first)return false;
    QFile file(path);if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly))return false;
    QXmlStreamWriter xml(&file);xml.setAutoFormatting(true);
    auto attr=[&](QString k,QString v){xml.writeAttribute(k,v);};
    auto open=[&](QString k){xml.writeStartElement(k);};
    auto close=[&]{xml.writeEndElement();};
    int numerator=1000,denominator=qRound(s.rate*1000);
    for(int hz:{24,30,60,120})if(std::abs(s.rate-hz*1000./1001)<.001){numerator=1001;denominator=1000*hz;}
    auto time=[&](double f){return QString::number(qRound64(f*numerator))+"/"+QString::number(denominator)+"s";};
    auto ref=[](int i){return "asset"+QString::number(i);};
    xml.writeStartDocument();xml.writeDTD("<!DOCTYPE fcpxml>");
    open("fcpxml");attr("version","1.10");open("resources");
    open("format");attr("id","seq");attr("frameDuration",time(1));attr("width",QString::number(s.width));attr("height",QString::number(s.height));
    attr("colorSpace",s.hdr?"9-18-9 (Rec. 2020 HLG)":"1-1-1 (Rec. 709)");close();
    std::set<int> used;
    for(auto& c:s.clips)if(c.start<end && c.end()>first && !assets.at(c.asset).generated)used.insert(c.asset);
    for(auto i:used){
        auto& a=assets.at(i);
        open("asset");attr("id",ref(i));attr("name",a.name);attr("start","0s");attr("duration",time(a.frames));
        if(a.video)attr("hasVideo","1");
        if(a.audio)attr("hasAudio","1");
        open("media-rep");attr("kind","original-media");attr("src",QUrl::fromLocalFile(a.path).toString(QUrl::FullyEncoded));close();close();
    }
    open("effect");attr("id","title");attr("name","Basic Title");attr("uid",".../Titles.localized/Bumper:Opener.localized/Basic Title.localized/Basic Title.moti");close();
    open("effect");attr("id","solid");attr("name","Custom");attr("uid",".../Generators.localized/Solids.localized/Custom.localized/Custom.motn");close();
    close();open("library");open("event");attr("name","GhostCut");open("project");attr("name",QFileInfo(path).completeBaseName());
    open("sequence");attr("format","seq");attr("duration",time(end-first));attr("tcStart","0s");open("spine");
    open("gap");attr("name","Gap");attr("start","0s");attr("duration",time(end-first));
    auto clips=s.clips;
    std::stable_sort(clips.begin(),clips.end(),[](auto& a,auto& b){return a.start<b.start;});
    for(auto& c:clips) {
        int at=std::max(first,c.start),stop=std::min(end,c.end());
        if(stop<=at)continue;
        auto& a=assets.at(c.asset);
        bool text=!c.title.empty();
        double source=c.sourceAt(at-c.start,s.rate);
        if(c.clock.reverse)source=c.sourceLength-source;
        if(text || c.solid || a.still)source=0;
        open(text?"title":c.track>0?"video":"audio");
        attr("name",a.name);attr("ref",text?"title":c.solid?"solid":ref(c.asset));attr("lane",QString::number(c.track));
        attr("offset",time(at-first));attr("duration",time(stop-at));attr("start",time(source));
        if(!s.enabled(c.track))attr("enabled","0");
        if(text) {
            auto t=typeset::unpack(c.title);QString id="style"+QString::number(c.id);
            open("text");open("text-style");attr("ref",id);xml.writeCharacters(t["string"].toString());close();close();
            open("text-style-def");attr("id",id);open("text-style");attr("font",t["fontName"].toString("Helvetica"));
            attr("fontSize",QString::number(t["size"].toDouble(110)));attr("bold",t["bold"].toBool()?"1":"0");attr("alignment","center");close();close();
        }else if(c.solid){
            auto col=typeset::unpack(c.effects)["color"].toObject();
            open("param");attr("name","Color");attr("key","9999/999166631/999166633/5/999166635");
            attr("value",QString("%1 %2 %3 1").arg(col["r"].toDouble()).arg(col["g"].toDouble()).arg(col["b"].toDouble()));close();
        }else if(c.clock.reverse || c.clock.freeze || c.clock.speed!=1 || c.clock.ramped){
            open("timeMap");
            // Preserve the two ramps as piecewise-linear source times, even for a range export.
            std::set<int> points{0,stop-at};
            auto& p=c.clock;
            if(p.ramped)for(auto [a,b]:{std::pair{p.a,p.b},std::pair{p.c,p.d}}) {
                for(int j=0;j<=24;++j) {
                    double t=a+(b-a)*j/24;
                    if(t<=c.in/s.rate || t>=c.sourceAt(c.length,s.rate)/s.rate)continue;
                    int f=qRound(p.span(c.in/s.rate,t)*s.rate)+c.start-at;
                    if(f>0 && f<stop-at)points.insert(f);
                }
            }
            for(int f:points) {
                double value=c.sourceAt(at-c.start+f,s.rate);
                if(p.reverse)value=c.sourceLength-value;
                open("timept");attr("time",time(f));attr("value",time(value));attr("interp","linear");close();
            }
            close();
        }
        if(c.track<0){open("adjust-volume");attr("amount",QString::number(c.gain+s.tracks.at(c.track).gain)+"dB");close();}
        else if(c.transform!=gc::Transform{}) {
            open("adjust-transform");attr("position",QString("%1 %2").arg(c.transform.x*100*s.width/s.height).arg(-100*c.transform.y));
            attr("scale",QString("%1 %1").arg(c.transform.scale));close();
        }
        close();
    }
    for(auto& [at,m]:s.markers)if(at>=first && at<end){
        open("marker");attr("start",time(at-first));attr("duration",time(1));attr("value",QString::fromStdString(m.name));close();
    }
    xml.writeEndDocument();
    return !xml.hasError() && file.flush();
}
