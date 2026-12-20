#include "Typeset.h"
#include "Effects.h"
#include "Editor.h"
#include <QFileInfo>
#include <algorithm>
#include <cmath>

void Editor::refreshRate(double before) {
    if (before==fps()) return;
    for (auto& asset:library) {
        double seconds=asset.metadata["duration"].toDouble();
        if (seconds<=0 && asset.still) seconds=5;
        asset.frames=std::max(1,qRound(seconds*fps()));
    }
    emit assetsChanged();
    emit rateChanged(before,fps());
}

void Editor::changeSequence(int width,int height,double rate,std::optional<bool> hdr) {
    if (restricted() || !std::isfinite(rate) || rate<1 || rate>240 || width<1 || height<1) return;
    const double before=fps();
    if (timeline.sequence(width,height,rate,hdr)) {
        refreshRate(before);
        edit();
    } else if (before!=rate) emit problem("This rate would merge markers or collapse a clip or range. Choose a higher frame rate.");
}

void Editor::setRate(double rate) {changeSequence(frameWidth(),frameHeight(),rate);}

void Editor::match(int index) {
    if (index<0 || index>=library.size()) return;
    auto& a=library.at(index);
    if (a.video && !a.still) changeSequence(a.metadata["width"].toInt(),a.metadata["height"].toInt(),
                                          media::standardRate(a.metadata["fps"].toDouble()));
}

void Editor::renameTrack(int lane,QString name) {
    if (restricted()) return;
    auto s=timeline.state();
    if (!s.tracks.contains(lane)) return;
    s.tracks[lane].name=name.trimmed().toStdString();
    if (timeline.commit(std::move(s))) edit(false);
}

void Editor::closeGaps(int lane,int frame,bool all) {
    if (!restricted() && timeline.closeGaps(lane,frame,all)) edit();
}

int Editor::ripple(int frame,bool head) {
    if (restricted()) return -1;
    int target=timeline.rippleTrim(frame,head);
    if (target>=0) {checkStabilizedRanges(true);edit();}
    return target;
}

void Editor::range(int frame,bool head) {
    if (!restricted() && timeline.range(frame,head)) edit(false);
}

namespace {
const QStringList effectNames{"grade","hueSaturation","levels","mask","greenScreen","dropShadow","eq"};

bool footage(const gc::Clip& c) { return c.track>0 && !c.solid && c.title.empty(); }

bool accepts(const gc::Clip& c,const QString& group) {
    if(group=="eq")return c.track<0;
    if(group=="mask" || group=="dropShadow")return c.track>0 && c.title.empty();
    return footage(c) && effectNames.contains(group);
}

}

QJsonObject fx::defaults(const QString& group) {
    if(group=="eq")return {{"on",true},{"cutRumble",false},{"bass",0},{"mid",0},{"treble",0}};
    if(group=="mask")return {{"on",true},{"x",.5},{"y",.5},{"width",.6},{"height",.6},{"rotation",0},{"feather",0},{"corners",0},{"keepOutside",false}};
    if(group=="greenScreen")return {{"on",true},{"blue",false},{"threshold",40},{"feather",10}};
    if(group=="dropShadow")return {{"on",true},{"color",QJsonObject{{"r",0},{"g",0},{"b",0},{"a",1}}},{"opacity",.6},{"blur",14},{"distance",5},{"angle",180}};
    if(group=="levels")return {{"on",true},{"black",0},{"white",255},{"midtones",1}};
    if(group=="hueSaturation")return {{"on",true},{"shifts",QJsonObject{}}};
    return {{"off",false}};
}

namespace {
// A section's clipboard and the complete grade are independent of Copy Properties.
void resetEffects(gc::Clip& c,bool remove) {
    c.clearSeparation();
    auto fx=typeset::unpack(c.effects),before=fx;
    for(auto& key:effectNames)if(fx.contains(key)) {
        if(remove)fx.remove(key);
        else if(key!="dropShadow")fx[key]=fx::defaults(key);
    }
    if(before!=fx)c.effects=fx.empty()?std::string{}:typeset::pack(fx);
    if(!remove) {
        c.transform={};
        c.fadeIn=c.fadeOut=0;
        c.gain=0;
    }
}
}

QVariantMap Editor::effectOptions() const {
    const auto& s=timeline.state();
    QVariantMap options;
    int pictures=0;
    bool reset=false,remove=false;
    for(const auto& c:s.clips)if(s.selected.contains(c.id) && !s.locked(c.track)) {
        if(footage(c))++pictures;
        if(!c.separation.empty())remove=true;
        auto fx=typeset::unpack(c.effects);
        for(auto& k:effectNames)if(accepts(c,k)) {
            if(!fx.contains(k))options[k]=true;
            else remove=true;
        }
        if(!reset) {
            auto copy=c;
            resetEffects(copy,false);
            reset=copy!=c;
        }
    }
    options["reset"]=reset;
    options["remove"]=remove;
    options["copyGrade"]=pictures==1;
    options["pasteGrade"]=pictures>0 && copiedGrade.has_value();
    options["sections"]=sectionCopies.keys();
    return options;
}

void Editor::effectAction(QString group,QString action) {
    if(restricted() || !effectNames.contains(group))return;
    auto s=timeline.state();
    for(auto& c:s.clips)if(s.selected.contains(c.id) && !s.locked(c.track) && accepts(c,group)) {
        auto fx=typeset::unpack(c.effects);
        if(action=="copy" && fx.contains(group)) {
            sectionCopies[group]=fx.value(group);
            emit changed();
            return;
        }
        if(action=="paste" && sectionCopies.contains(group))fx[group]=sectionCopies.value(group);
        else if(action=="add" && !fx.contains(group))fx[group]=fx::defaults(group);
        else if(action=="reset" && fx.contains(group))fx[group]=fx::defaults(group);
        else if(action=="remove" && fx.contains(group))fx.remove(group);
        else continue;
        c.effects=fx.empty()?std::string{}:typeset::pack(fx);
    }
    if(timeline.commit(std::move(s)))edit();
}

void Editor::properties(QString mode) {
    if (restricted()) return;
    auto s=timeline.state();
    if(mode=="copyGrade") {
        if(!effectOptions().value("copyGrade").toBool())return;
        for(auto& c:s.clips)if(s.selected.contains(c.id) && !s.locked(c.track) && footage(c)) {
            copiedGrade=typeset::unpack(c.effects);
            emit changed();
            return;
        }
        return;
    }
    if (mode=="copy") {
        std::set<int> sources;
        for (auto& c:s.clips) if (s.selected.contains(c.id)) sources.insert(c.link?c.link:c.id);
        if (sources.size()!=1) return;
        picture.reset();sound.reset();propsRate=fps();
        for (auto& c:s.clips) if (s.selected.contains(c.id)) (c.track>0?picture:sound)=c;
        emit changed();return;
    }
    for (auto& c:s.clips) if (s.selected.contains(c.id) && !s.locked(c.track)) {
        const auto& src=c.track>0?picture:sound;
        if(mode=="reset" || mode=="removeEffects")resetEffects(c,mode=="removeEffects");
        if(mode=="pasteGrade" && copiedGrade && footage(c)) {
            auto dst=typeset::unpack(c.effects);
            for(auto k:{"grade","hueSaturation","levels"})dst[k]=copiedGrade->value(k);
            c.effects=dst.empty()?std::string{}:typeset::pack(dst);
        }
        if (mode=="paste" && src) {
            auto dst=typeset::unpack(c.effects),from=typeset::unpack(src->effects);
            for(auto& key:effectNames)if(accepts(c,key) && accepts(*src,key))dst[key]=from.value(key);
            for(auto key:{"fadeInCurve","fadeOutCurve"})dst[key]=from.value(key);
            c.effects=typeset::pack(dst);
            if (c.track<0) {c.gain=src->gain;c.separation=src->separation;c.separationOn=src->separationOn;c.voiceAmount=src->voiceAmount;}
            else if (!c.title.empty() && !src->title.empty()) {
                auto style=typeset::unpack(src->title);
                style["string"]=typeset::unpack(c.title)["string"];
                c.title=typeset::pack(style);
            } else if(c.title.empty() && src->title.empty()) {
                c.transform=src->transform;
                c.transform.resize((c.length/fps())/(src->length/propsRate));
            }
            c.fadeIn=std::min(c.length,qRound(src->fadeIn*fps()/propsRate));
            c.fadeOut=std::min(c.length,qRound(src->fadeOut*fps()/propsRate));
        } else if (mode=="removeFades") c.fadeIn=c.fadeOut=0;
    }
    if (timeline.commit(std::move(s))) edit();
}

Editor::Clipboard Editor::copy() {
    Clipboard board;
    if (restricted()) return board;
    board.rate=fps();board.source=this;
    const auto& s=timeline.state();
    int first=duration();
    for (auto c:s.clips) if (s.selected.contains(c.id) && !s.locked(c.track)) {
        board.clips.push_back(c);
        if(c.captioned) {
            board.captionTrack=s.captionTrack;
            if(s.captionFixes.contains(c.asset))board.captionFixes[c.asset]=s.captionFixes.at(c.asset);
        }
        first=std::min(first,c.start);
        board.trackIds[c.track]=s.tracks.at(c.track).identity;
        board.assets[c.asset]=library.at(c.asset);
        if (c.reversedFromAsset>=0 && c.reversedFromAsset<library.size())
            board.assets[c.reversedFromAsset]=library.at(c.reversedFromAsset);
        board.metadata[c.id]=project.originals.value(c.origin);
    }
    for (auto& c:board.clips) c.start-=first;
    return board;
}

int Editor::paste(const Clipboard& board,int at) {
    if (restricted() || board.clips.empty() || at<0) return -1;
    auto copies=board.clips;
    if (!gc::Timeline::retime(copies,board.rate,fps())) {
        emit problem("The destination frame rate is too low for this selection.");return -1;
    }
    QMap<int,int> mapping;
    QList<Asset> added;
    for (auto it=board.assets.cbegin();it!=board.assets.cend();++it) {
        Asset src=it.value();
        auto found=std::find_if(library.cbegin(),library.cend(),[&](auto& a){
            if (a.generated || src.generated) return a.generated && src.generated && a.name==src.name;
            return (!src.metadata["id"].toString().isEmpty() && a.metadata["id"]==src.metadata["id"]) || a.path==src.path;
        });
        if (found!=library.cend()) mapping[it.key()]=int(found-library.cbegin());
        else {
            mapping[it.key()]=int(library.size()+added.size());
            src.strip=src.thumbnail=src.waveform=QUrl();
            src.frames=std::max(1,qRound(src.frames*fps()/board.rate));
            src.missing=!src.generated && !QFileInfo(src.path).isFile();
            added.append(src);
        }
    }
    int end=at;
    const int initial=int(timeline.state().clips.size());
    for (auto& c:copies) {
        c.asset=mapping.value(c.asset);
        if (c.reversedFromAsset>=0) c.reversedFromAsset=mapping.value(c.reversedFromAsset,-1);
        end=std::max(end,at+c.end());
        if (board.source==this) {
            auto& lanes=timeline.state().tracks;
            auto it=std::find_if(lanes.begin(),lanes.end(),[&](auto& p){return p.second.identity==board.trackIds.value(c.track);});
            // Assign each deleted source lane a distinct, currently unused key.
            // insertCopies will resolve those keys to available tracks of the same kind.
            if (it!=lanes.end()) c.track=it->first;
            else c.track+=(c.track>0?1:-1)*int(lanes.size()+board.trackIds.size());
        }
        c.origin=0;
    }
    std::map<int,std::string> fixes;
    for(const auto& [key,value]:board.captionFixes) fixes[mapping.value(key)]=value;
    if (!timeline.insertCopies(copies,at,board.source!=this,int(library.size()),board.captionTrack,fixes)) {
        notify("No space to paste without changing locked clips.");return -1;
    }
    // Clipboard objects can outlive the source tab. Never reuse its temporary thumbnails or IDs.
    auto& clips=timeline.state().clips;
    for (int i=0;i<int(copies.size());++i) {
        auto obj=board.metadata.value(copies[i].id);
        if (!obj.isEmpty()) project.originals[clips[initial+i].id]=obj;
    }
    int start=int(library.size());
    library.append(added);
    for (int i=start;i<library.size();++i) thumbnail(i);
    emit assetsChanged();edit();
    if (!board.captionTrack.empty()) restoreSpeech();
    return end;
}

int Editor::duplicate() {
    auto selection=copy();
    int end=0;
    for (auto& c:timeline.state().clips) if (timeline.state().selected.contains(c.id)) end=std::max(end,c.end());
    return paste(selection,end);
}

void Editor::addSolid(int frame) {
    if(restricted())return;
    Asset a;a.generated=a.video=true;a.name="Solid";a.frames=qRound(fps()*5);
    if(!timeline.addTitle(library.size(),frame,R"({"color":{"r":0.16,"g":0.16,"b":0.2,"a":1}})",true))return;
    library.append(a);emit assetsChanged();edit();
}

bool Editor::applyTiming(double speed,bool rev,bool sticky,const std::vector<double>& points) {
    if(restricted())return false;
    for(auto& c:timeline.state().clips) if(timeline.state().selected.contains(c.id) && library.at(c.asset).still)return false;
    if(rev) {
        auto s=timeline.state();
        bool legacy=false;
        for(auto& c:s.clips) if(s.selected.contains(c.id) && !s.locked(c.track) && !c.fixed() && c.reversedFromAsset>=0) {
            int orig=c.reversedFromAsset;
            if(orig>=library.size() || s.removedAssets.contains(orig))return false;
            c.asset=orig;
            c.in=c.reversedFromIn;
            c.sourceLength=std::max(library.at(orig).frames,int(std::ceil(c.in-1e-8)));
            if(c.available(s.rate,false)<c.length)
                c.sourceLength=std::max(c.sourceLength,int(std::ceil(c.clock.source(c.in/s.rate,c.length/s.rate)*s.rate)));
            c.reversedFromAsset=-1;
            c.reversedFromIn=0;
            c.stabilization.reset();
            legacy=true;
        }
        if(legacy)return timeline.commit(std::move(s));
    }
    return timeline.timing(speed,rev,sticky,points);
}
void Editor::timing(double speed,bool rev,bool sticky,QVariantList curve) {
    std::vector<double> points;
    for(auto v:curve) {if(!std::isfinite(v.toDouble()))return;points.push_back(v.toDouble());}
    if(applyTiming(speed,rev,sticky,points))edit();
}
void Editor::freezeFrame(int frame) {
    if(restricted())return;
    for(auto& c:timeline.state().clips)if(c.track>0 && timeline.state().selected.contains(c.id) &&
        c.start<=frame && frame<c.end() && library.at(c.asset).still)return;
    if(timeline.freezeFrame(frame))edit();
}
void Editor::transition(int id,bool out,QString kind,double seconds) {
    if(restricted() || !std::isfinite(seconds))return;
    if(!QStringList{"","dissolve","dipToBlack","wipe"}.contains(kind))return;
    if(timeline.transition(id,out,kind.toStdString(),seconds)) edit();
}

namespace {
const gc::Clip* dissolveCandidate(const gc::State& s,int frame) {
    const gc::Clip* best=nullptr;
    int bestDist=std::numeric_limits<int>::max();
    for(const auto& b:s.clips) {
        if(b.track<=0 || s.locked(b.track))continue;
        auto prev=std::find_if(s.clips.begin(),s.clips.end(),[&](const auto& a){
            return a.track==b.track && a.end()==b.start;
        });
        if(prev==s.clips.end())continue;
        if(!s.selected.contains(b.id) && !s.selected.contains(prev->id))continue;
        int dist=std::abs(b.start-frame);
        if(!best || dist<bestDist) {best=&b;bestDist=dist;}
    }
    return best;
}
}

bool Editor::canAddDissolve() const {
    return !restricted() && dissolveCandidate(timeline.state(),0)!=nullptr;
}

void Editor::addDissolve(int frame) {
    if(restricted())return;
    const auto* target=dissolveCandidate(timeline.state(),frame);
    if(!target)return;
    if(target->transition.empty() && timeline.transition(target->id,false,"dissolve",0.5)) edit();
}

void Editor::evenOutLevels() {
    if(restricted())return;
    auto s=timeline.state();
    std::vector<gc::Clip*> targets;
    for(auto& c:s.clips) if(c.track<0 && s.selected.contains(c.id) && !s.locked(c.track)) targets.push_back(&c);
    if(targets.empty()) {
        for(auto& c:s.clips) if(c.track<0 && !s.locked(c.track)) targets.push_back(&c);
    }
    bool changedAny=false;
    for(auto* c:targets) {
        const auto& a=library.at(c->asset);
        if(a.missing || a.generated)continue;
        double start=c->in/s.rate, stop=c->sourceAt(c->length,s.rate)/s.rate;
        if(c->clock.reverse) {
            double total=c->sourceLength/s.rate;
            std::swap(start,stop);
            start=std::max(0.,total-start);
            stop=std::max(start,total-stop);
        }
        auto level=media::meanLevelDB(a.path,start,stop-start);
        if(!level)continue;
        double gain=std::clamp(std::round((-20.0-*level)*10.0)/10.0,-24.0,12.0);
        if(std::abs(c->gain-gain)>1e-6) {c->gain=gain;changedAny=true;}
    }
    if(changedAny && timeline.commit(std::move(s))) edit();
}

void Editor::clearMarkers() {
    if(restricted() || timeline.state().markers.empty())return;
    auto s=timeline.state();
    s.markers.clear();
    if(timeline.commit(std::move(s))) edit(false);
}
void Editor::loadLook(QUrl url) {
    if(!url.isLocalFile() || !media::validCube(url.toLocalFile())) {
        emit problem("Choose a valid 3D .cube lookup table (2–256 points per axis).");return;
    }
    effect(false,"grade",{{"look",url.toLocalFile()},{"off",false}});
}
void Editor::setHDR(bool enabled) {
    if(restricted())return;
    auto s=timeline.state();s.hdr=enabled;
    if(timeline.commit(std::move(s)))edit();
}

void Editor::effect(bool audio,QString group,QVariantMap patch) {
    if(restricted())return;
    auto s=timeline.state();
    for(auto& c:s.clips)if(s.selected.contains(c.id) && !s.locked(c.track) && (c.track<0)==audio) {
        auto fx=typeset::unpack(c.effects);
        if(group=="fadeInCurve" || group=="fadeOutCurve")fx[group]=patch.value("curve").toString();
        else if(group=="color" && c.solid)fx=typeset::patch(fx,patch);
        else if(c.title.empty()){
            auto obj=fx[group].toObject();
            if(!accepts(c,group))continue;
            if(obj.empty())obj=fx::defaults(group);
            if(patch.isEmpty())fx.remove(group);
            else {
                auto merged=typeset::patch(obj,patch);
                if(group=="grade" && merged.contains("look") && merged["look"].toString().isEmpty()) merged.remove("look");
                fx[group]=merged;
            }
        }
        c.effects=typeset::pack(fx);
    }
    if(timeline.commit(std::move(s)))edit();
}
