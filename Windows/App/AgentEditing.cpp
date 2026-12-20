#include "AgentEditing.h"
#include "Typeset.h"
#include "Effects.h"
#include <QColor>
#include <QRegularExpression>

namespace {
using Obj=QJsonObject;
using Arr=QJsonArray;
QString hex(const Obj& color) {
    return QColor::fromRgbF(color["r"].toDouble(),color["g"].toDouble(),color["b"].toDouble()).name();
}
const Obj flag{{"type","boolean"}};
Obj num(double low,double high) {return {{"type","number"},{"minimum",low},{"maximum",high}};}
Obj choices(Arr values) {return {{"type","string"},{"enum",values}};}
Obj effect(Obj properties) {
    properties["on"]=flag;
    properties["remove"]=flag;
    return {{"type","object"},{"properties",properties},{"additionalProperties",false}};
}
const QMap<QString,Arr> presets{
    {"flat",{0,0,0,false}},{"clearer_voice",{-2,1.5,2.5,true}},{"background_music",{1,-4,1.5,false}},
    {"phone_call",{-12,4,-12,true}},{"fuller",{3,-1,-3,false}},{"crisper",{-1,1,4,false}}
};
const QMap<QString,QString> groups{{"mask","mask"},{"green_screen","greenScreen"},{"drop_shadow","dropShadow"},
    {"hue_saturation","hueSaturation"},{"levels","levels"},{"equalizer","eq"}};

void animation(std::optional<gc::Move>& dest,const Obj& args,QString axis,double scale,double length) {
    using Move=gc::Move;
    const bool zoom=axis=="zoom";
    auto mode=args[zoom?axis:axis+"_move"].toString();
    if (mode=="off") {dest.reset();return;}
    auto from=args[axis+"_from"];
    if (!zoom && args.contains("from_focus_"+axis)) from=(.5-args["from_focus_"+axis].toDouble())*scale;
    const bool implicit=!zoom && !dest && mode.isEmpty() && from.isDouble();
    if (implicit) mode="in";
    auto smooth=args[axis+"_smooth"],seconds=args[axis+"_seconds"],start=args[axis+"_start"];
    if (!mode.isEmpty()) {
        auto kind=mode=="in"?Move::In:mode=="out"?Move::Out:Move::InOut;
        auto next=Move::starter(kind,zoom?1:dest?dest->from:0,length);
        if (!zoom && dest) next.smooth=dest->smooth;
        dest=next;
    }
    if (!dest) return;
    auto& m=*dest;
    if (from.isDouble()) m.from=from.toDouble();
    m.smooth=smooth.toBool(m.smooth);
    if (mode.isEmpty() && !seconds.isDouble() && !start.isDouble()) return;
    auto& p=m.points;
    int i=m.mode==Move::Out?2:0;
    double span=implicit?length:p[i+1]-p[i];
    if (seconds.isDouble()) span=qMin(qMax(.05,seconds.toDouble()),m.mode==Move::InOut?length/2:length);
    double at=start.toDouble(m.mode==Move::Out?length-span:p[0]);
    if (m.mode==Move::Out) p={0,0,at,at+span};
    else p={at,at+span,m.mode==Move::In?length:qMax(at+span,length-span),length};
    m.fit(length);
}

Obj describeMove(const gc::Move& m) {
    Obj out{{"mode",m.mode==gc::Move::In?"in":m.mode==gc::Move::Out?"out":"in_out"},{"from",m.from},{"smooth",m.smooth}};
    if (m.mode!=gc::Move::Out) out["in"]=Arr{m.points[0],m.points[1]};
    if (m.mode!=gc::Move::In) out["out"]=Arr{m.points[2],m.points[3]};
    return out;
}
}

Obj agentedit::transformFields() {
    const auto unit=num(0,1),offset=num(-5,5),scale=num(.05,10);
    Obj fields{{"clip_id",Obj{{"type","string"}}},{"scale",scale},{"x",offset},{"y",offset},{"reset",flag},
        {"focus_x",unit},{"focus_y",unit},{"from_focus_x",unit},{"from_focus_y",unit}};
    for (QString axis:{"zoom","x","y"}) {
        fields[axis=="zoom"?axis:axis+"_move"]=choices({"in","in_out","out","off"});
        fields[axis+"_from"]=axis=="zoom"?scale:offset;
        fields[axis+"_start"]=fields[axis+"_seconds"]=num(0,604800);
        fields[axis+"_smooth"]=flag;
    }
    return fields;
}

void agentedit::transform(gc::Clip& c,const Obj& args,double rate) {
    if (c.track<0 || !c.title.empty()) throw QString("Select footage or a solid. Use set_title_style for titles.");
    auto& t=c.transform;
    if (args["reset"].toBool()) t={};
    t.scale=args["scale"].toDouble(t.scale);
    if (args.contains("zoom") && args["zoom"]!="off" && !args.contains("scale") && t.scale<=1.01) t.scale=2;
    t.x=args.contains("focus_x")?(.5-args["focus_x"].toDouble())*t.scale:args["x"].toDouble(t.x);
    t.y=args.contains("focus_y")?(.5-args["focus_y"].toDouble())*t.scale:args["y"].toDouble(t.y);
    animation(t.zoom,args,"zoom",t.scale,c.length/rate);
    animation(t.xMove,args,"x",t.scale,c.length/rate);
    animation(t.yMove,args,"y",t.scale,c.length/rate);
    t.clampOffsets();
}

Obj agentedit::effectFields() {
    const auto percent=num(0,100),gain=num(-12,12),signedPercent=num(-100,100),position=num(-1,2);
    Obj fields{{"clip_id",Obj{{"type","string"}}},
        {"equalizer",effect({{"preset",choices(Arr::fromStringList(presets.keys()))},{"bass",gain},{"mid",gain},{"treble",gain},{"low_cut",flag}})},
        {"green_screen",effect({{"screen",choices({"green","blue"})},{"threshold",percent},{"feather",percent}})},
        {"levels",effect({{"black",num(0,254)},{"white",num(1,255)},{"midtones",num(0,255)}})},
        {"mask",effect({{"x",position},{"y",position},{"width",num(.02,2)},{"height",num(.02,2)},{"rotation",num(-360,360)},
            {"feather",num(0,200)},{"corners",percent},{"shadow",percent},{"keep_outside",flag}})},
        {"drop_shadow",effect({{"color",Obj{{"type","string"}}},{"opacity",num(0,1)},{"angle",num(0,360)},{"blur",percent},{"distance",percent}})},
        {"hue_saturation",effect({{"range",choices({"master","reds","yellows","greens","cyans","blues","magentas"})},
            {"hue",num(-180,180)},{"saturation",signedPercent},{"lightness",signedPercent}})}};
#ifdef GC_AUDIO_READY
    fields["voice_isolation"]=effect({{"mode",choices({"voice","background","original"})},{"amount",percent}});
#endif
    return fields;
}

namespace {
void update(Obj& fx,QString field,Obj patch) {
    auto group=groups.value(field);
    if (patch.take("remove").toBool()) {fx.remove(group);return;}
    auto v=fx.value(group).toObject();
    if (v.empty() || patch.contains("preset")) v=fx::defaults(group);
    v["on"]=patch.take("on").toBool(true);
    if (group=="eq") {
        if (patch.contains("preset")) {
            auto p=presets.value(patch.take("preset").toString());
            v["bass"]=p.at(0);v["mid"]=p.at(1);v["treble"]=p.at(2);v["cutRumble"]=p.at(3);
        }
        if (patch.contains("low_cut")) v["cutRumble"]=patch.take("low_cut");
    }
    if (patch.contains("keep_outside")) v["keepOutside"]=patch.take("keep_outside");
    if (patch.contains("screen")) v["blue"]=patch.take("screen")=="blue";
    if (group=="dropShadow" && patch.contains("color")) {
        auto hex=patch.take("color").toString();
        if (!QRegularExpression("^#[a-fA-F0-9]{6}$").match(hex).hasMatch()) throw QString("Expected #RRGGBB.");
        v=typeset::patch(v,{{"color",QColor(hex)}});
    }
    if (group=="hueSaturation") {
        auto range=patch.take("range").toString("master");
        auto shifts=v["shifts"].toObject(),shift=shifts.value(range).toObject();
        bool zero=true;
        for (auto k:{"hue","saturation","lightness"}) {
            auto value=patch.take(k).toDouble(shift.value(k).toDouble());
            shift[k]=value;
            if (value!=0) zero=false;
        }
        if (zero) shifts.remove(range);else shifts[range]=shift;
        v["shifts"]=shifts;
    }
    if (group=="levels") {
        double black=patch.take("black").toDouble(v.value("black").toDouble());
        double white=qMax(black+1,patch.take("white").toDouble(v.value("white").toDouble(255)));
        v["black"]=black;v["white"]=white;
        if (patch.contains("midtones")) {
            const double gap=qMin(2.,(white-black)/4);
            const double x=qBound(black+gap,patch.take("midtones").toDouble(),white-gap);
            v["midtones"]=std::abs(x-(black+white)/2)<=.5?1.:qBound(.01,std::log2((white-black)/(x-black)),9.99);
        }
    }
    for (auto it=patch.begin();it!=patch.end();++it) v[it.key()]=it.value();
    fx[group]=v;
}
}

void agentedit::effects(gc::State& next,int id,const QList<Asset>& library,const Obj& args) {
    auto& target=*std::find_if(next.clips.begin(),next.clips.end(),[&](auto& c){return c.id==id;});
    if (args.size()==1) throw QString("Specify at least one effect.");
    for (auto it=groups.begin();it!=groups.end();++it) {
        if (it.key()=="equalizer" || !args.contains(it.key())) continue;
        if (target.track<0 || !target.title.empty() || (target.solid && it.key()!="mask" && it.key()!="drop_shadow"))
            throw QString("Effect unavailable on this clip type.");
        auto fx=typeset::unpack(target.effects);
        update(fx,it.key(),args[it.key()].toObject());
        target.effects=fx.empty()?std::string{}:typeset::pack(fx);
    }
    if (!args.contains("voice_isolation") && !args.contains("equalizer")) return;
    bool found=false;
    for (auto& c:next.clips) {
        if (c.track>=0 || (c.id!=id && !(target.track>0 && target.link && target.link==c.link))) continue;
        if (next.locked(c.track)) throw QString("Audio locked.");
        found=true;
        if (args.contains("equalizer")) {
            auto fx=typeset::unpack(c.effects);
            update(fx,"equalizer",args["equalizer"].toObject());
            c.effects=fx.empty()?std::string{}:typeset::pack(fx);
        }
        if (args.contains("voice_isolation")) {
            auto v=args["voice_isolation"].toObject();
            if (v.contains("mode") && v.contains("amount")) throw QString("Use mode or amount separately.");
            if (v.value("remove").toBool() || v.value("mode")=="original") c.clearSeparation();
            else {
                if (v.contains("mode")) {c.separation=v["mode"].toString().toStdString();c.voiceAmount=-1;}
                else if (v.contains("amount") || c.separation.empty()) {c.separation="voice";c.voiceAmount=v["amount"].toDouble(100);}
                c.separationOn=v["on"].toBool(true);
                if (c.usesStem() && library.at(c.asset).missing) throw QString("Relink the missing audio first.");
            }
        }
    }
    if (!found) throw QString("This clip has no linked sound.");
}

void agentedit::describe(const gc::Clip& c,Obj& out) {
    if (c.track>0 && c.title.empty()) {
        const auto& t=c.transform;
        Obj tf{{"scale",t.scale},{"x",t.x},{"y",t.y}};
        if (t.zoom) tf["zoom"]=describeMove(*t.zoom);
        if (t.xMove) tf["x_move"]=describeMove(*t.xMove);
        if (t.yMove) tf["y_move"]=describeMove(*t.yMove);
        out["transform"]=tf;
    }
    if (c.track<0) out["voice_isolation"]=Obj{{"mode",c.separation.empty()?QString("original"):QString::fromStdString(c.separation)},
        {"on",!c.separation.empty() && c.separationOn},{"amount",c.voiceAmount<0?100:c.voiceAmount}};
    auto fx=typeset::unpack(c.effects);
    if (c.solid) out["color"]=hex(fx.value("color").toObject());
    for (auto it=groups.begin();it!=groups.end();++it) {
        auto v=fx.value(it.value()).toObject();
        if (v.empty()) continue;
        if (it.key()=="equalizer") {
            v["low_cut"]=v.take("cutRumble").toBool();
            Arr values{v["bass"],v["mid"],v["treble"],v["low_cut"]};
            v["preset"]=presets.key(values,"custom");
        } else if (it.key()=="hue_saturation") v["ranges"]=v.take("shifts");
        else if (it.key()=="green_screen") v["screen"]=v.take("blue").toBool()?"blue":"green";
        else if (it.key()=="mask") v["keep_outside"]=v.take("keepOutside").toBool();
        else if (it.key()=="drop_shadow") {
            v["color"]=hex(v.value("color").toObject());
        } else if (it.key()=="levels") {
            double low=v.value("black").toDouble(),high=v.value("white").toDouble(255);
            v["midtones"]=std::round(10*(low+(high-low)*std::pow(.5,v.value("midtones").toDouble(1))))/10;
        }
        out[it.key()]=v;
    }
    out["fade_in_curve"]=fx.value("fadeInCurve").toString("linear");
    out["fade_out_curve"]=fx.value("fadeOutCurve").toString("linear");
    if (!c.title.empty()) {
        auto style=typeset::unpack(c.title);
        out["text"]=style.take("string");
        const auto family=style.take("fontName").toString();
        style["font"]=family.isEmpty()?QString("System"):family;
        style["color"]=hex(style.value("color").toObject());
        for (auto field:{"shadow","outline"}) if (style.contains(field)) {
            auto section=style.value(field).toObject();
            section["color"]=hex(section.value("color").toObject());
            style[field]=section;
        }
        out["style"]=style;
    }
}
