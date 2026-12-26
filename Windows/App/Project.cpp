#include "TransformIO.h"
#include "Project.h"
#include "Analysis.h"
#include "Effects.h"
#include "Typeset.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>
#include <cmath>

namespace {
const QStringList tints{"white","yellow","green","blue","purple","red"};
const QJsonObject defaultText{{"string","Text"},{"fontName","Helvetica"},{"bold",true},{"size",110},
    {"x",0.5},{"y",0.5},{"color",QJsonObject{{"r",1},{"g",1},{"b",1},{"a",1}}}};
const QJsonObject defaultColor{{"r",0.16},{"g",0.16},{"b",0.2},{"a",1}};
QString uid(const QJsonValue& v) { return v.toString().toUpper(); }
bool legal(const QString& id) { return !QUuid(id).isNull(); }
QString posix(QString p) { return p.replace('\\','/'); }
bool isRelativePosix(const QString& p) {
    if (p.isEmpty() || p.startsWith('/')) return false;
    if (p.size()>=2 && p[1]==':') return false;
    return QDir::isRelativePath(p);
}
void stamp(QJsonObject& obj,const QString& path,const QString& base) {
    auto clean=posix(path);
    if (posix(obj["path"].toString())!=clean) {
        obj.remove("bookmark"); obj.remove("playablePath");
    }
    obj["path"]=clean;
    if (QFileInfo::exists(clean)) {
        const auto rel=posix(QDir(base).relativeFilePath(clean));
        if (isRelativePosix(rel)) obj["relativePath"]=rel;
        else obj.remove("relativePath");
    }
}
QJsonObject sanitizeEffect(const QString& key,QJsonObject v,const QString& base) {
    if (key=="grade") {
        if (v.contains("look")) {
            auto look=posix(v.value("look").toString());
            if (look.isEmpty()) {v.remove("look");v.remove("lookRelativePath");}
            else if (look.endsWith(".cube",Qt::CaseInsensitive)) {
                v["look"]=look;
                if (QFileInfo::exists(look)) {
                    auto rel=posix(QDir(base).relativeFilePath(look));
                    if (isRelativePosix(rel)) v["lookRelativePath"]=rel;
                    else v.remove("lookRelativePath");
                }
            } else v.remove("lookRelativePath");
        } else v.remove("lookRelativePath");
        return v;
    }
    if (key=="hueSaturation") {
        static const QStringList validRanges{"master","reds","yellows","greens","cyans","blues","magentas"};
        if (!v.contains("on")) v["on"]=true;
        QJsonObject cleanShifts;
        const auto raw=v.value("shifts").toObject();
        for (const auto& r:validRanges) {
            if (!raw.contains(r) || !raw.value(r).isObject()) continue;
            const auto sh=raw.value(r).toObject();
            cleanShifts[r]=QJsonObject{{"hue",sh.value("hue").toDouble()},{"saturation",sh.value("saturation").toDouble()},{"lightness",sh.value("lightness").toDouble()}};
        }
        v["shifts"]=cleanShifts;
        return v;
    }
    if (QStringList{"mask","greenScreen","dropShadow","levels","eq"}.contains(key)) {
        auto baseObj=fx::defaults(key);
        // Preserve optional Swift fields as absent when not explicitly set.
        if (key=="levels") baseObj.remove("midtones");
        if (key=="dropShadow") baseObj.remove("angle");
        for (auto it=v.begin();it!=v.end();++it) baseObj[it.key()]=it.value();
        return baseObj;
    }
    return v;
}
}

QString Project::uuid() {return QUuid::createUuid().toString(QUuid::WithoutBraces).toUpper();}

QString Project::resolve(const QJsonObject& object,const QString& base,bool folder) {
    auto path=posix(QDir::fromNativeSeparators(object["path"].toString()));
    auto rel=posix(object["relativePath"].toString());
    auto exists=[&](const QString& p){return folder?QFileInfo(p).isDir():QFileInfo(p).isFile();};
    if (QDir::isAbsolutePath(path) && exists(path)) return QDir::cleanPath(path);
    if (isRelativePosix(rel)) {
        auto other=QDir::cleanPath(QDir(base).absoluteFilePath(rel));
        if (exists(other)) return other;
    }
    return path;
}

bool Project::read(const QString& path,const QString& base,gc::Timeline& timeline,QList<Asset>& library) {
    QFile file(path);
    error="Unable to open "+QFileInfo(path).fileName()+".";
    if (!file.open(QIODevice::ReadOnly)) return false;
    root=QJsonDocument::fromJson(file.readAll()).object();
    auto p=root["project"].toObject();
    error="Invalid or unsupported GhostCut project.";
    if (root["version"].toInt()!=1 || !p["assets"].isArray() || !p["clips"].isArray()
        || !p["videoTracks"].isArray() || !p["audioTracks"].isArray()) return false;
    gc::State state;
    state.tracks.clear();
    state.rate=p["fps"].toDouble();
    state.width=p["width"].toInt(); state.height=p["height"].toInt();
    if (state.width<1 || state.height<1 || state.width>32768 || state.height>32768 ||
        state.rate<1 || state.rate>240) return false;
    state.hdr=p["hdr"].toBool();protectedEdit=false;
    if (p["captions"].isObject()) state.captionTrack=typeset::pack(p["captions"].toObject());
    QMap<QString,int> tracks,assets,keys;
    int serial=0;
    auto key=[&](QString id){
        if (id.isEmpty()) return 0;
        if (!keys.contains(id)) { keys[id]=++serial; ids[serial]=id; }
        return keys[id];
    };
    auto frame=[&](QJsonValue v) {
        double seconds=v.toDouble(-1);
        return seconds>=0 && seconds<=604800 ? qRound(seconds*state.rate) : -1;
    };
    state.settingsLocked=p["settingsLocked"].toBool();
    state.inPoint=frame(p["inPoint"]);state.outPoint=frame(p["outPoint"]);
    for (int sign:{1,-1}) {
        int lane=0;
        for (auto value:p[sign>0?"videoTracks":"audioTracks"].toArray()) {
            auto t=value.toObject(); auto id=uid(t["id"]);
            if (!legal(id) || tracks.contains(id) || t["kind"]!=(sign>0?"video":"audio")) return false;
            lane+=sign;
            lanes[lane]=t; tracks[id]=lane;
            state.tracks[lane]={t["locked"].toBool(),t[sign>0?"hidden":"muted"].toBool(),
                t["solo"].toBool(),t["gainDB"].toDouble(),t["name"].toString().toStdString(),lane};
            state.tracks[lane].duckDB=t["duckDB"].toDouble(-12);
        }
        if (!lane) state.tracks[sign]={};
    }
    for(auto& [key,t]:state.tracks) if(key<0) {
        auto ref=uid(lanes.value(key)["duckUnder"]);
        if(!ref.isEmpty() && tracks.contains(ref)) {
            int under=tracks.value(ref);
            if(under<0 && under!=key) t.duckUnder=under;
            else protectedEdit=true;
        }
    }
    QList<std::pair<QString,QString>> movedFolders;
    for (auto value:p["folders"].toArray()) {
        auto f=value.toObject();
        if (!legal(uid(f["id"])) || f["path"].toString().isEmpty()) return false;
        auto before=QDir::cleanPath(posix(f["path"].toString()));
        auto resolved=resolve(f,base,true);
        if (before!=resolved) movedFolders.append({before,resolved});
        stamp(f,resolved,base); folders.append(f);
    }
    for (auto value:p["hiddenMedia"].toArray()) {
        auto entry=QDir::cleanPath(posix(value.toString()));
        for (const auto& [oldDir,newDir]:movedFolders) {
            if (entry==oldDir || entry.startsWith(oldDir+"/")) {
                entry=newDir+entry.mid(oldDir.size());
                break;
            }
        }
        hidden.append(entry);
    }
    QSet<QString> validBins;
    for (auto value:p["bins"].toArray()) {
        auto b=value.toObject();
        auto id=uid(b["id"]);
        auto name=b["name"].toString().trimmed();
        if (!legal(id) || name.isEmpty() || validBins.contains(id)) return false;
        auto parent=uid(b["parentID"]);
        if (!parent.isEmpty() && !legal(parent)) return false;
        validBins.insert(id);
        state.bins.push_back({id.toStdString(),name.toStdString(),parent.toStdString()});
    }
    for (auto value:p["assets"].toArray()) {
        Asset a;
        auto obj=value.toObject(); auto id=uid(obj["id"]);
        if (!legal(id) || assets.contains(id) || obj["path"].toString().isEmpty()) return false;
        const int idx=int(library.size());
        assets[id]=idx;
        auto bid=uid(obj["binID"]);
        if (!bid.isEmpty() && validBins.contains(bid)) state.assetBins[idx]=bid.toStdString();
        a.metadata=obj; a.name=obj["name"].toString(); a.path=resolve(obj,base);
        a.missing=!QFileInfo(a.path).isFile();
        a.still=obj["kind"]=="image"; a.video=a.still || obj["kind"]=="video";
        a.audio=obj["kind"]=="audio" || obj["hasAudio"].toBool();
        a.frames=frame(obj["duration"]);
        if (a.still && a.frames<=0) a.frames=qRound(state.rate*5);
        if (a.frames==0) a.frames=1;
        if (a.frames<0 || (!a.video && !a.audio)) return false;
        library.append(a);
    }
    // Codable encodes dictionaries with UUID keys as alternating key/value arrays,
    // while some tools serialize UUID-keyed maps as JSON objects.
    auto rawFixes=p.value("captionFixes");
    if (rawFixes.isArray()) {
        auto fixes=rawFixes.toArray();
        if (fixes.size()%2) protectedEdit=true;
        for (int n=0;n+1<fixes.size();n+=2) {
            if (!fixes[n+1].isArray()) {protectedEdit=true;continue;}
            int idx=assets.value(uid(fixes[n]),-1);
            if (idx>=0) state.captionFixes[idx]=QJsonDocument(fixes[n+1].toArray()).toJson(QJsonDocument::Compact).toStdString();
        }
    } else if (rawFixes.isObject()) {
        auto map=rawFixes.toObject();
        for (auto it=map.begin();it!=map.end();++it) {
            if (!it.value().isArray()) {protectedEdit=true;continue;}
            int idx=assets.value(it.key().toUpper(),-1);
            if (idx>=0) state.captionFixes[idx]=QJsonDocument(it.value().toArray()).toJson(QJsonDocument::Compact).toStdString();
        }
    } else if (!rawFixes.isNull() && !rawFixes.isUndefined()) protectedEdit=true;
    for (auto value:p["clips"].toArray()) {
        auto obj=value.toObject(); auto id=uid(obj["id"]); auto kind=obj["kind"].toString();
        gc::Clip c{};
        if (!legal(id) || keys.contains(id)) return false;
        c.origin=c.id=key(id); originals[c.id]=obj;
        c.track=tracks.value(uid(obj["trackID"]));
        c.asset=assets.value(uid(obj["assetID"]),-1);
        c.start=frame(obj["start"]); c.length=frame(obj["duration"]); double sourceStart=obj.value("sourceStart").toDouble();
        if(sourceStart<0 || sourceStart>604800)return false;
        c.in=sourceStart*state.rate;
        if (!c.track || c.start<0 || c.length<0 || c.in<0 || (kind=="audio")!=(c.track<0)) return false;
        c.length=std::max(1,c.length);
        if (kind=="solid" || kind=="text") {
            if(kind=="solid") c.solid=true;
            else if(obj["text"].isObject()) c.title=typeset::pack(obj["text"].toObject());
            else if(obj["text"].isNull() || obj["text"].isUndefined()) c.title=typeset::pack(defaultText);
            else protectedEdit=true;
            Asset virtualAsset; virtualAsset.generated=true; virtualAsset.video=true; virtualAsset.frames=c.length;
            virtualAsset.name=kind=="solid"?"Solid":(obj["text"].isObject()?obj["text"].toObject()["string"].toString():QString("Text"));
            c.asset=int(library.size()); library.append(virtualAsset);
        }
        if (c.asset<0 || (kind!="audio" && !library[c.asset].video) || (kind=="audio" && !library[c.asset].audio)) return false;
        auto& clock=c.clock;
        clock.speed=obj["speed"].toDouble(1);
        clock.reverse=obj["reversed"].toBool();clock.freeze=obj["freeze"].toBool();
        if(clock.speed<.05 || clock.speed>100 || (clock.freeze && kind!="video"))return false;
        if(obj["ramp"].isObject()){
            auto r=obj["ramp"].toObject();
            clock.ramped=true;
            clock.a=r["inFrom"].toDouble();clock.b=r["inTo"].toDouble();
            clock.c=r["outFrom"].toDouble();clock.d=r["outTo"].toDouble();
            clock.first=r["startSpeed"].toDouble();clock.last=r["endSpeed"].toDouble();
            if(clock.first<.05 || clock.last<.05 || clock.first>100 || clock.last>100 ||
                clock.a>clock.b || clock.b>clock.c || clock.c>clock.d)return false;
        }
        c.sourceLength=std::max(library[c.asset].frames,int(std::ceil(c.in-1e-8)));
        if(!c.fixed() && c.available(state.rate,false)<c.length) {
            auto end=clock.source(c.in/state.rate,c.length/state.rate);
            if(end>604800)return false;
            c.sourceLength=int(std::ceil(end*state.rate));
        }
        if(!c.title.empty()) c.sourceLength=int(604800*state.rate);
        c.captioned=kind=="audio" && obj["captioned"].toBool();
        c.link=key(uid(obj["linkID"]));c.group=key(uid(obj["groupID"]));
        c.gain=obj["gainDB"].toDouble();
        c.fadeIn=std::max(0,frame(obj["fadeIn"])); c.fadeOut=std::max(0,frame(obj["fadeOut"]));
        auto rawTransition=obj.value("transitionIn");
        if(!rawTransition.isNull() && !rawTransition.isUndefined()){
            if(!rawTransition.isObject())protectedEdit=true;
            else {
                auto entry=rawTransition.toObject();
                if(!entry.empty()){
                    auto name=entry["kind"].toString();
                    if(name!="dissolve" && name!="dipToBlack" && name!="wipe")protectedEdit=true;
                    c.transition=name.toStdString();c.transitionSeconds=entry["duration"].toDouble(.5);
                    if(c.transitionSeconds<=0 || c.transitionSeconds>604800)return false;
                }
            }
        }
        auto rawTransform=obj.value("transform");
        if (!rawTransform.isNull() && !rawTransform.isUndefined()) {
            if (c.track<0 || !rawTransform.isObject() || !motion::read(rawTransform.toObject(),c.transform)) protectedEdit=true;
        }
        auto rawReversed=obj.value("reversedFrom");
        if (!rawReversed.isNull() && !rawReversed.isUndefined()) {
            if (!rawReversed.isObject() || (kind!="video" && kind!="audio")) protectedEdit=true;
            else {
                auto rf=rawReversed.toObject();
                int idx=assets.value(uid(rf["assetID"]),-1);
                double fromStart=rf.value("sourceStart").toDouble(-1);
                if (idx<0 || !std::isfinite(fromStart) || fromStart<0 || fromStart>604800 ||
                    (kind=="audio"?!library[idx].audio:!library[idx].video)) protectedEdit=true;
                else {
                    c.reversedFromAsset=idx;
                    c.reversedFromIn=fromStart*state.rate;
                }
            }
        }
        if(!analysis::load(c,obj,kind))protectedEdit=true;
        QJsonObject effects;
        for(auto k:{"grade","mask","greenScreen","dropShadow","hueSaturation","levels","eq","fadeInCurve","fadeOutCurve"})
            if(obj.contains(k) && !obj.value(k).isNull())effects[k]=obj.value(k);
        if (effects.value("grade").isObject()) {
            auto g=effects.value("grade").toObject();
            auto look=posix(g.value("look").toString());
            if (look.isEmpty()) g.remove("look");
            else if (look.endsWith(".cube",Qt::CaseInsensitive) && !QFileInfo::exists(look)) {
                auto rel=posix(g.value("lookRelativePath").toString());
                if (isRelativePosix(rel)) {
                    auto other=QDir::cleanPath(QDir(base).absoluteFilePath(rel));
                    if (QFileInfo::exists(other)) g["look"]=other;
                }
            }
            effects["grade"]=g;
        }
        if(c.solid)effects["color"]=obj["color"];
        if(!effects.empty())c.effects=typeset::pack(effects);
        state.clips.push_back(c);
    }
    int origin=0;
    for (auto value:p["markers"].toArray()) {
        auto m=value.toObject(); int at=frame(m["time"]);
        if (at<0 || !legal(uid(m["id"]))) return false;
        if (state.markers.contains(at)) {protectedEdit=true; continue;}
        marks[--origin]=m;
        state.markers[at]={m["name"].toString().toStdString(),int(std::max<qsizetype>(0,tints.indexOf(m["tint"].toString("yellow")))),origin};
    }
    if (!timeline.load(std::move(state))) {error="This project's clip timing cannot be represented safely.";return false;}
    error.clear(); return true;
}

bool Project::write(const QString& path,const QString& base,const gc::State& state,const QList<Asset>& library) {
    auto doc=root; doc["version"]=1;
    auto p=doc.value("project").toObject();
    QJsonArray media,dirs;
    QStringList excluded=hidden;
    for (auto value:folders) {
        auto f=value.toObject();
        QString dir=f["path"].toString();
        if (state.removedFolders.contains(dir.toStdString())) continue;
        for (auto i:state.removedAssets) if (library[i].path.startsWith(dir+"/")) excluded.append(library[i].path);
        for (auto& child:state.removedFolders) if (QString::fromStdString(child).startsWith(dir+"/"))
            excluded.append(QString::fromStdString(child));
        stamp(f,dir,base);dirs.append(f);
    }
    p["folders"]=dirs; p["hiddenMedia"]=QJsonArray::fromStringList(excluded);
    QSet<QString> liveBins;
    QJsonArray binsJson;
    for (const auto& b:state.bins) {
        const auto id=QString::fromStdString(b.id);
        liveBins.insert(id);
        QJsonObject obj{{"id",id},{"name",QString::fromStdString(b.name)}};
        if (!b.parent.empty()) obj["parentID"]=QString::fromStdString(b.parent);
        binsJson.append(obj);
    }
    if (binsJson.isEmpty()) p.remove("bins");
    else p["bins"]=binsJson;
    for (int i=0;i<library.size();++i) {
        if (state.removedAssets.contains(i)) continue;
        const auto& a=library.at(i);
        if (a.generated) continue;
        auto obj=a.metadata;
        stamp(obj,a.path,base);
        obj["name"]=a.name;obj["kind"]=a.still?"image":a.video?"video":"audio";
        obj["hasAudio"]=a.audio;
        auto bit=state.assetBins.find(i);
        if (bit!=state.assetBins.end()) {
            const auto bid=QString::fromStdString(bit->second);
            if (liveBins.contains(bid)) obj["binID"]=bid;
            else obj.remove("binID");
        } else obj.remove("binID");
        for (auto field:{"width","height","fps"}) if (!obj.contains(field)) obj[field]=0;
        media.append(obj);
    }
    p["assets"]=media;
    // A later-phase document can be relocated or copied without re-encoding effects or timing.
    if (!protectedEdit) {
        if (state.captionTrack.empty()) p.remove("captions");
        else p["captions"]=typeset::unpack(state.captionTrack);
        QJsonArray fixes;
        for (auto& [index,data]:state.captionFixes) {
            fixes.append(library.at(index).metadata["id"]);
            fixes.append(QJsonDocument::fromJson(QByteArray::fromStdString(data)).array());
        }
        if (fixes.isEmpty()) p.remove("captionFixes");else p["captionFixes"]=fixes;
        if(state.hdr)p["hdr"]=true;else p.remove("hdr");
        for(auto& [k,t]:state.tracks)if(!lanes[t.identity].contains("id"))lanes[t.identity]["id"]=uuid();
        p["width"]=state.width; p["height"]=state.height; p["fps"]=state.rate;
        p["settingsLocked"]=state.settingsLocked || matchAsked;
        auto setPoint=[&](const QString& name,int frame) {
            if (frame<0) p.remove(name);
            else if (std::round(p.value(name).toDouble(-1)*state.rate)!=frame) p[name]=frame/state.rate;
        };
        setPoint("inPoint",state.inPoint);setPoint("outPoint",state.outPoint);
        for (int sign:{1,-1}) {
            QJsonArray tracks;
            for (int lane=sign;state.tracks.contains(lane);lane+=sign) {
                auto& track=state.tracks.at(lane);auto& obj=lanes[track.identity];
                if (track.name.empty()) obj.remove("name"); else obj["name"]=QString::fromStdString(track.name);
                if (!obj.contains("id")) obj["id"]=uuid();
                obj["kind"]=sign>0?"video":"audio";
                obj["locked"]=track.locked;obj[sign>0?"hidden":"muted"]=track.muted;
                obj["gainDB"]=track.gain;obj["solo"]=track.solo;
                obj.remove("duckUnder");
                if(sign<0 && track.duckUnder)for(auto& [k,t]:state.tracks)if(t.identity==track.duckUnder) {
                    obj["duckUnder"]=lanes[t.identity]["id"];obj["duckDB"]=track.duckDB;
                }
                tracks.append(obj);
            }
            p[sign>0?"videoTracks":"audioTracks"]=tracks;
        }
        auto stable=[&](int id) {if (!ids.contains(id)) ids[id]=uuid();return ids[id];};
        auto time=[&](QJsonObject& obj,const QString& name,int frames) {
            if (qRound(obj.value(name).toDouble(-1)*state.rate)!=frames) obj[name]=frames/state.rate;
        };
        QJsonArray clips,markers;
        for (auto& c:state.clips) {
            auto obj=originals.value(c.origin);
            const auto& a=library.at(c.asset);
            obj["id"]=stable(c.id);obj["assetID"]=a.metadata["id"];obj["trackID"]=lanes[state.tracks.at(c.track).identity]["id"];
            obj["kind"]=c.track<0?"audio":a.still?"image":"video";
            if(!c.title.empty()) {
                obj["kind"]="text";obj.remove("assetID");obj["text"]=typeset::unpack(c.title);
            }
            if(c.captioned) obj["captioned"]=true;else obj.remove("captioned");
            if (c.transform==gc::Transform{}) obj.remove("transform");
            else obj["transform"]=motion::json(c.transform);
            if (c.group) obj["groupID"]=stable(c.group);else obj.remove("groupID");
            if (c.link) obj["linkID"]=stable(c.link);else obj.remove("linkID");
            time(obj,"start",c.start); time(obj,"duration",c.length); obj["sourceStart"]=c.in/state.rate;
            time(obj,"fadeIn",c.fadeIn);time(obj,"fadeOut",c.fadeOut);
            obj["gainDB"]=c.gain;obj["speed"]=c.clock.speed;
            if(c.solid){obj["kind"]="solid";obj.remove("assetID");}
            if(c.clock.reverse)obj["reversed"]=true;else obj.remove("reversed");
            if(c.reversedFromAsset>=0 && c.reversedFromAsset<library.size() && !library.at(c.reversedFromAsset).generated) {
                obj["reversedFrom"]=QJsonObject{{"assetID",library.at(c.reversedFromAsset).metadata["id"]},
                    {"sourceStart",c.reversedFromIn/state.rate}};
            } else obj.remove("reversedFrom");
            if(c.clock.freeze)obj["freeze"]=true;else obj.remove("freeze");
            auto& r=c.clock;
            if(r.ramped)obj["ramp"]=QJsonObject{{"inFrom",r.a},{"inTo",r.b},{"outFrom",r.c},{"outTo",r.d},{"startSpeed",r.first},{"endSpeed",r.last}};
            else obj.remove("ramp");
            if(c.transition.empty())obj.remove("transitionIn");
            else obj["transitionIn"]=QJsonObject{{"kind",QString::fromStdString(c.transition)},{"duration",c.transitionSeconds}};
            analysis::save(c,obj);
            auto effects=typeset::unpack(c.effects);
            for(auto k:{"grade","mask","greenScreen","dropShadow","hueSaturation","levels","eq","fadeInCurve","fadeOutCurve"}) {
                auto val=effects.value(k);
                if (val.isObject()) obj[k]=sanitizeEffect(k,val.toObject(),base);
                else obj[k]=val;
            }
            if(c.solid)obj["color"]=effects.value("color");
            if (!obj.contains("color")) obj["color"]=defaultColor;
            if (!obj.contains("text")) obj["text"]=defaultText;
            clips.append(obj);
        }
        for (auto& [at,m]:state.markers) {
            auto& obj=marks[m.origin];
            if (!obj.contains("id")) obj["id"]=uuid();
            time(obj,"time",at);obj["name"]=QString::fromStdString(m.name);obj["tint"]=tints.at(m.color);
            markers.append(obj);
        }
        p["clips"]=clips; p["markers"]=markers;
    }
    doc["project"]=p;
    auto data=QJsonDocument(doc).toJson();
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || output.write(data)!=data.size() || !output.commit()) {
        error="Couldn't save "+QFileInfo(path).fileName()+" · "+output.errorString();return false;
    }
    return true;
}
