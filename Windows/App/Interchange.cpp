#include "Typeset.h"
#include <QFileInfo>
#include <QXmlStreamWriter>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <numeric>
#include <set>
#include <vector>

namespace {
struct Rational {
    qint64 num=0, den=1;
    Rational()=default;
    Rational(qint64 n,qint64 d) {
        if (d<0) {n=-n;d=-d;}
        if (d==0) d=1;
        const qint64 g=std::gcd(std::llabs(n),d);
        num=n/std::max<qint64>(1,g);
        den=d/std::max<qint64>(1,g);
    }
    QString str() const {
        if (num==0) return "0s";
        if (den==1) return QString::number(num)+"s";
        return QString::number(num)+"/"+QString::number(den)+"s";
    }
    Rational operator+(const Rational& r) const {return {num*r.den+r.num*den,den*r.den};}
    Rational operator-(const Rational& r) const {return {num*r.den-r.num*den,den*r.den};}
    bool operator<(const Rational& r) const {return num*r.den<r.num*den;}
    bool operator<=(const Rational& r) const {return num*r.den<=r.num*den;}
};

Rational frameDuration(double fps) {
    struct Entry {double rate;qint64 num,den;};
    static constexpr Entry table[]={
        {23.976,1001,24000},{24.,100,2400},{25.,100,2500},{29.97,1001,30000},
        {30.,100,3000},{50.,100,5000},{59.94,1001,60000},{60.,100,6000},{120.,100,12000}
    };
    for (const auto& e:table) if (std::abs(e.rate-fps)<.05) return {e.num,e.den};
    return {100,std::max<qint64>(1,qRound64(fps))*100};
}

QString fmtNum(double v) {
    double r=std::round(v*1000.)/1000.;
    if (std::abs(r-std::round(r))<1e-6) return QString::number(qRound64(r));
    auto s=QString::number(r,'f',3);
    while (s.endsWith('0')) s.chop(1);
    if (s.endsWith('.')) s.chop(1);
    return s;
}

QString fmtFps(double fps) {
    return std::abs(fps-std::round(fps))<.01?QString::number(qRound(fps)):QString::number(fps,'f',2);
}
}

// FCPXML 1.10 interchange aligned with GhostCut/Engine/FCPXMLExporter.swift:
// V1 forms the primary <spine>, synced linked V+A pairs merge into <asset-clip>,
// V2+ and standalone audio attach as connected clips, and speed ramps emit piecewise <timeMap>.
bool media::fcpxml(const gc::State& s,const QList<Asset>& assets,const QString& path,bool range) {
    int end=0;
    for (const auto& c:s.clips) end=std::max(end,c.end());
    int first=range?std::max(0,s.inPoint):0;
    if (range && s.outPoint>=0) end=std::min(end,s.outPoint);
    if (end<=first) return false;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)) return false;
    QXmlStreamWriter xml(&file);
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(4);
    auto attr=[&](QString k,QString v){xml.writeAttribute(k,v);};
    auto open=[&](QString k){xml.writeStartElement(k);};
    auto close=[&]{xml.writeEndElement();};

    const Rational seqFD=frameDuration(s.rate);
    auto frames=[&](qint64 f){return Rational(f*seqFD.num,seqFD.den);};
    auto seconds=[&](double sec){return Rational(qRound64(std::max(0.,sec)*60000.),60000);};
    const int totalFrames=std::max(1,end-first);
    const Rational seqDuration=frames(totalFrames);

    struct Span {
        const gc::Clip* clip=nullptr;
        int at=0, stop=0;
        int offset() const {return at;}
        int length() const {return stop-at;}
    };
    std::vector<Span> active;
    for (const auto& c:s.clips) {
        int a=std::max(first,c.start), b=std::min(end,c.end());
        if (b>a) active.push_back({&c,a-first,b-first});
    }

    // Identify linked video+audio pairs sharing identical timing/asset so they export as a single <asset-clip>.
    std::map<int,const gc::Clip*> linkedAudio;
    std::set<int> consumedAudio;
    for (const auto& v:active) {
        const auto& vc=*v.clip;
        if (vc.track<=0 || vc.solid || !vc.title.empty() || assets.at(vc.asset).still || !vc.link || vc.clock.freeze) continue;
        for (const auto& a:active) {
            const auto& ac=*a.clip;
            if (ac.track>=0 || consumedAudio.contains(ac.id) || ac.link!=vc.link || ac.asset!=vc.asset) continue;
            if (a.at==v.at && a.stop==v.stop && std::abs(ac.in-vc.in)<1e-3 && ac.clock==vc.clock) {
                linkedAudio[vc.id]=&ac;
                consumedAudio.insert(ac.id);
                break;
            }
        }
    }

    int nextID=2; // r1 is the sequence format.
    auto allocID=[&]{return "r"+QString::number(nextID++);};

    std::map<int,QString> assetRef, assetFormat;
    std::vector<int> usedAssets;
    std::set<int> usedSet;
    for (const auto& sp:active) {
        int idx=sp.clip->asset;
        if (assets.at(idx).generated || !usedSet.insert(idx).second) continue;
        usedAssets.push_back(idx);
        const auto& a=assets.at(idx);
        if (a.video) {
            int aw=a.metadata["width"].toInt(), ah=a.metadata["height"].toInt();
            double afps=a.metadata["fps"].toDouble();
            if (aw==s.width && ah==s.height && (a.still || std::abs(afps-s.rate)<.05)) assetFormat[idx]="r1";
            else assetFormat[idx]=allocID();
        }
        assetRef[idx]=allocID();
    }

    bool needsTransition=false, needsTitle=false, needsSolid=false;
    for (const auto& sp:active) {
        if (sp.clip->track==1 && !sp.clip->transition.empty()) needsTransition=true;
        if (!sp.clip->title.empty()) needsTitle=true;
        if (sp.clip->solid) needsSolid=true;
    }
    const QString dissolveID=needsTransition?allocID():QString();
    const QString titleID=needsTitle?allocID():QString();
    const QString solidID=needsSolid?allocID():QString();

    // Partition into primary storyline (V1) and connected clips (V2+ as +1,+2...; standalone audio as -1,-2...).
    std::vector<Span> v1;
    std::vector<std::pair<Span,int>> connected;
    for (const auto& sp:active) {
        if (sp.clip->track<0) {
            if (consumedAudio.contains(sp.clip->id)) continue;
            connected.push_back({sp,sp.clip->track});
        } else if (sp.clip->track==1) {
            v1.push_back(sp);
        } else {
            connected.push_back({sp,sp.clip->track-1});
        }
    }
    std::sort(v1.begin(),v1.end(),[](const Span& a,const Span& b){return a.at<b.at;});
    std::sort(connected.begin(),connected.end(),[](const auto& a,const auto& b){
        return a.first.at!=b.first.at?a.first.at<b.first.at:a.second<b.second;
    });

    struct Segment {
        int offset=0, duration=0;
        const Span* primary=nullptr;
        bool hasTransition=false;
        std::vector<std::pair<Span,int>> children;
        std::vector<std::pair<int,gc::Marker>> markers;
    };
    std::vector<Segment> segments;
    int cursor=0;
    for (const auto& sp:v1) {
        if (sp.at>cursor) {
            segments.push_back({cursor,sp.at-cursor,nullptr,false,{},{}});
            cursor=sp.at;
        }
        int start=std::max(sp.at,cursor);
        int dur=std::max(1,sp.stop-start);
        bool trans=!sp.clip->transition.empty() && !segments.empty() && segments.back().primary!=nullptr;
        segments.push_back({start,dur,&sp,trans,{},{}});
        cursor=start+dur;
    }
    if (cursor<totalFrames) segments.push_back({cursor,totalFrames-cursor,nullptr,false,{},{}});
    if (segments.empty()) segments.push_back({0,totalFrames,nullptr,false,{},{}});

    auto segmentFor=[&](int relFrame) -> Segment& {
        size_t idx=0;
        for (size_t i=0;i<segments.size();++i) if (segments[i].offset<=relFrame) idx=i;
        return segments[idx];
    };
    for (const auto& item:connected) segmentFor(item.first.at).children.push_back(item);
    for (const auto& [at,m]:s.markers) if (at>=first && at<end) segmentFor(at-first).markers.push_back({at-first,m});

    auto emitClip=[&](const Span& sp,const Rational& offset,int lane,bool isConnected,
                      const std::function<void()>& emitNested) {
        const auto& c=*sp.clip;
        const auto& a=assets.at(c.asset);
        const bool isText=!c.title.empty();
        const bool isImage=!isText && !c.solid && c.track>0 && a.still;
        const int absStart=first+sp.at;
        const int durFrames=sp.length();
        const Rational duration=frames(durFrames);

        auto writeInner=[&](bool withVolume,double gainDB,bool muted) {
            if (c.track>0 && !isText && c.transform!=gc::Transform{}) {
                double aspect=double(s.width)/std::max(1,s.height);
                open("adjust-transform");
                attr("position",fmtNum(c.transform.x*100.*aspect)+" "+fmtNum(-100.*c.transform.y));
                attr("scale",fmtNum(c.transform.scale)+" "+fmtNum(c.transform.scale));
                close();
            }
            if (!isText && !c.solid && !isImage && (c.clock.reverse || c.clock.freeze || c.clock.speed!=1 || c.clock.ramped)) {
                open("timeMap");
                std::set<int> pts{0,durFrames};
                const auto& p=c.clock;
                if (p.ramped) {
                    for (auto [lo,hi]:{std::pair{p.a,p.b},std::pair{p.c,p.d}}) {
                        for (int j=0;j<=24;++j) {
                            double t=lo+(hi-lo)*j/24.;
                            if (t<=c.in/s.rate || t>=c.sourceAt(c.length,s.rate)/s.rate) continue;
                            int f=qRound(p.span(c.in/s.rate,t)*s.rate)+c.start-absStart;
                            if (f>0 && f<durFrames) pts.insert(f);
                        }
                    }
                }
                for (int f:pts) {
                    double value=c.sourceAt(absStart-c.start+f,s.rate);
                    if (p.reverse) value=std::max(0.,c.sourceLength-value);
                    open("timept");
                    attr("time",frames(f).str());
                    attr("value",seconds(value/s.rate).str());
                    attr("interp","linear");
                    close();
                }
                close();
            }
            if (withVolume) {
                if (muted) {
                    open("adjust-volume");attr("amount","-96dB");close();
                } else if (std::abs(gainDB)>.05) {
                    open("adjust-volume");attr("amount",fmtNum(gainDB)+"dB");close();
                }
            }
        };

        const bool enabled=s.enabled(c.track);
        if (isText) {
            auto t=typeset::unpack(c.title);
            auto col=t["color"].toObject();
            QString styleID="ts_"+QString::number(c.id);
            open("title");
            attr("ref",titleID);
            if (isConnected) attr("lane",QString::number(lane));
            attr("offset",offset.str());
            attr("name",t["string"].toString("Text"));
            attr("duration",duration.str());
            attr("start","0s");
            if (!enabled) attr("enabled","0");
            open("text");open("text-style");attr("ref",styleID);xml.writeCharacters(t["string"].toString());close();close();
            open("text-style-def");attr("id",styleID);open("text-style");
            attr("font",t["fontName"].toString("Helvetica").isEmpty()?"Helvetica":t["fontName"].toString("Helvetica"));
            attr("fontSize",fmtNum(t["size"].toDouble(110)));
            attr("fontColor",QString("%1 %2 %3 %4").arg(fmtNum(col.value("r").toDouble(1)),
                fmtNum(col.value("g").toDouble(1)),fmtNum(col.value("b").toDouble(1)),fmtNum(col.value("a").toDouble(1))));
            if (t["bold"].toBool(true)) attr("bold","1");
            attr("alignment","center");
            close();close();
            writeInner(false,0,false);
            if (emitNested) emitNested();
            close();
            return;
        }
        if (c.solid) {
            auto col=typeset::unpack(c.effects)["color"].toObject();
            open("video");
            attr("ref",solidID);
            if (isConnected) attr("lane",QString::number(lane));
            attr("offset",offset.str());
            attr("name","Solid");
            attr("duration",duration.str());
            attr("start","0s");
            if (!enabled) attr("enabled","0");
            open("param");attr("name","Color");attr("key","9999/999166631/999166633/5/999166635");
            attr("value",QString("%1 %2 %3 %4").arg(fmtNum(col.value("r").toDouble(.16)),
                fmtNum(col.value("g").toDouble(.16)),fmtNum(col.value("b").toDouble(.2)),fmtNum(col.value("a").toDouble(1))));
            close();
            writeInner(false,0,false);
            if (emitNested) emitNested();
            close();
            return;
        }
        if (isImage) {
            open("video");
            attr("ref",assetRef[c.asset]);
            if (isConnected) attr("lane",QString::number(lane));
            attr("offset",offset.str());
            attr("name",a.name);
            attr("duration",duration.str());
            attr("start","0s");
            if (!enabled) attr("enabled","0");
            writeInner(false,0,false);
            if (emitNested) emitNested();
            close();
            return;
        }
        double srcFrame=c.sourceAt(absStart-c.start,s.rate);
        if (c.clock.reverse) srcFrame=std::max(0.,c.sourceLength-srcFrame);
        const Rational srcStart=c.clock.freeze?Rational(0,1):seconds(srcFrame/s.rate);
        if (c.track>0) {
            const gc::Clip* linked=linkedAudio.contains(c.id)?linkedAudio.at(c.id):nullptr;
            const QString tag=(linked || !a.audio)?"asset-clip":"video";
            open(tag);
            attr("ref",assetRef[c.asset]);
            if (isConnected) attr("lane",QString::number(lane));
            attr("offset",offset.str());
            attr("name",a.name);
            attr("duration",duration.str());
            attr("start",srcStart.str());
            if (assetFormat.contains(c.asset)) attr("format",assetFormat[c.asset]);
            if (!enabled) attr("enabled","0");
            if (linked) {
                const bool audible=s.enabled(linked->track);
                writeInner(true,linked->gain+s.tracks.at(linked->track).gain,!audible);
            } else writeInner(false,0,false);
            if (emitNested) emitNested();
            close();
        } else {
            const QString tag=!a.video?"asset-clip":"audio";
            open(tag);
            attr("ref",assetRef[c.asset]);
            if (isConnected) attr("lane",QString::number(lane));
            attr("offset",offset.str());
            attr("name",a.name);
            attr("duration",duration.str());
            attr("start",srcStart.str());
            attr("role","dialogue");
            if (!enabled) attr("enabled","0");
            writeInner(true,c.gain+s.tracks.at(c.track).gain,!enabled);
            if (emitNested) emitNested();
            close();
        }
    };

    const QString seqName=QFileInfo(path).completeBaseName().isEmpty()?"Untitled":QFileInfo(path).completeBaseName();
    xml.writeStartDocument();
    xml.writeDTD("<!DOCTYPE fcpxml>");
    open("fcpxml");attr("version","1.10");
    open("resources");
    open("format");
    attr("id","r1");
    attr("name","FFVideoFormat"+QString::number(s.height)+"p"+fmtFps(s.rate));
    attr("frameDuration",seqFD.str());
    attr("width",QString::number(s.width));
    attr("height",QString::number(s.height));
    attr("colorSpace",s.hdr?"9-18-9 (Rec. 2020 HLG)":"1-1-1 (Rec. 709)");
    close();

    for (int idx:usedAssets) {
        if (!assetFormat.contains(idx) || assetFormat[idx]=="r1") continue;
        const auto& a=assets.at(idx);
        double afps=a.metadata["fps"].toDouble();
        open("format");
        attr("id",assetFormat[idx]);
        attr("frameDuration",frameDuration(afps>0?afps:s.rate).str());
        attr("width",QString::number(std::max(2,a.metadata["width"].toInt())));
        attr("height",QString::number(std::max(2,a.metadata["height"].toInt())));
        close();
    }
    for (int idx:usedAssets) {
        const auto& a=assets.at(idx);
        open("asset");
        attr("id",assetRef[idx]);
        attr("name",a.name);
        attr("start","0s");
        attr("duration",a.still?"0s":frames(std::max(1,a.frames)).str());
        if (a.video) {
            attr("hasVideo","1");
            if (assetFormat.contains(idx)) attr("format",assetFormat[idx]);
        }
        if (a.audio) {
            attr("hasAudio","1");
            attr("audioSources","1");
            attr("audioChannels","2");
            attr("audioRate","48000");
        }
        open("media-rep");
        attr("kind","original-media");
        attr("src",QUrl::fromLocalFile(a.path).toString(QUrl::FullyEncoded));
        close();
        close();
    }
    if (!dissolveID.isEmpty()) {
        open("effect");attr("id",dissolveID);attr("name","Cross Dissolve");
        attr("uid","FxPlug:4731E73A-8DAC-4113-9A30-AE85B1761265");close();
    }
    if (!titleID.isEmpty()) {
        open("effect");attr("id",titleID);attr("name","Basic Title");
        attr("uid",".../Titles.localized/Bumper:Opener.localized/Basic Title.localized/Basic Title.moti");close();
    }
    if (!solidID.isEmpty()) {
        open("effect");attr("id",solidID);attr("name","Custom");
        attr("uid",".../Generators.localized/Solids.localized/Custom.localized/Custom.motn");close();
    }
    close(); // resources

    open("library");
    open("event");attr("name",seqName);
    open("project");attr("name",seqName);
    open("sequence");
    attr("format","r1");
    attr("duration",seqDuration.str());
    attr("tcStart","0s");
    attr("tcFormat","NDF");
    attr("audioLayout","stereo");
    attr("audioRate","48k");
    open("spine");

    for (const auto& seg:segments) {
        if (seg.hasTransition && !dissolveID.isEmpty()) {
            const int tFrames=std::max(1,qRound(seg.primary->clip->transitionSeconds*s.rate));
            const Rational tDur=frames(tFrames);
            const Rational half(tDur.num,tDur.den*2);
            const Rational segOff=frames(seg.offset);
            const Rational tOff=half<segOff?segOff-half:Rational(0,1);
            open("transition");
            attr("name","Cross Dissolve");
            attr("offset",tOff.str());
            attr("duration",tDur.str());
            open("filter-video");attr("ref",dissolveID);attr("name","Cross Dissolve");close();
            close();
        }
        Rational segLocalStart(0,1);
        if (seg.primary) {
            const auto& c=*seg.primary->clip;
            const auto& a=assets.at(c.asset);
            if (c.title.empty() && !c.solid && !a.still && !c.clock.freeze) {
                double src=c.sourceAt(first+seg.primary->at-c.start,s.rate);
                if (c.clock.reverse) src=std::max(0.,c.sourceLength-src);
                segLocalStart=seconds(src/s.rate);
            }
        }
        auto emitNested=[&] {
            for (const auto& [child,lane]:seg.children) {
                Rational relOff=segLocalStart+frames(child.at-seg.offset);
                emitClip(child,relOff,lane,true,{});
            }
            for (const auto& [relFrame,m]:seg.markers) {
                Rational mStart=segLocalStart+frames(relFrame-seg.offset);
                open("marker");
                attr("start",mStart.str());
                attr("duration",seqFD.str());
                attr("value",m.name.empty()?"Marker":QString::fromStdString(m.name));
                close();
            }
        };
        if (seg.primary) {
            emitClip(*seg.primary,frames(seg.offset),0,false,emitNested);
        } else {
            open("gap");
            attr("name","Gap");
            attr("offset",frames(seg.offset).str());
            attr("duration",frames(seg.duration).str());
            attr("start","0s");
            emitNested();
            close();
        }
    }

    close(); // spine
    close(); // sequence
    close(); // project
    close(); // event
    close(); // library
    close(); // fcpxml
    xml.writeEndDocument();
    return !xml.hasError() && file.flush();
}
