#include "Typeset.h"
#include "TransformIO.h"
#include "Editor.h"

namespace {
using gc::Move;
const QString modes[]={"in","inOut","out"};
const QString fields[]={"zoom","xMove","yMove"};
const QString points[]={"p1","p2","p3","p4"};
constexpr std::optional<Move> gc::Transform::*channels[]={&gc::Transform::zoom,&gc::Transform::xMove,&gc::Transform::yMove};

bool known(const QJsonObject& obj,QStringList options) {
    for (auto it=obj.begin();it!=obj.end();++it) if (!options.contains(it.key())) return false;
    return true;
}

bool number(QJsonValue v,double lo,double hi) {
    return v.isDouble() && v.toDouble()>=lo && v.toDouble()<=hi;
}

// Gestures supply absolute values. Compute every preview and the final commit
// from the same immutable clip so a drag makes exactly one undo step.
gc::Transform adjusted(const gc::Clip& clip,double rate,const QVariantMap& patch) {
    auto t=clip.transform;
    if (patch.isEmpty()) return t;
    if (patch.value("reset").toBool()) return {};
    if (patch.contains("scale")) {
        t.scale=std::clamp(std::round(patch.value("scale").toDouble()*1000)/1000,0.05,10.);
        t.clampOffsets();
    }
    if (patch.contains("x")) t.x=t.limit(patch.value("x").toDouble());
    if (patch.contains("y")) t.y=t.limit(patch.value("y").toDouble());
    if (patch.contains("fromX") && t.xMove) t.xMove->from=t.limit(patch.value("fromX").toDouble());
    if (patch.contains("fromY") && t.yMove) t.yMove->from=t.limit(patch.value("fromY").toDouble());
    const int i=patch.value("axis",-1).toInt();
    if (i<0 || i>2) return t;
    const double duration=clip.length/rate;
    auto& move=t.*channels[i];
    if (patch.contains("enabled")) {
        if (!patch.value("enabled").toBool()) {move.reset();return t;}
        if (!move) {
            if (!i && t.scale<=1.01) t.scale=2;
            if (i) {
                auto& v=i==1?t.x:t.y;
                bool fills=t.scale>1.001;
                double reach=(fills?t.scale-1:t.scale+1)/2;
                if (std::abs(v)<1e-4) v=(fills?-1:1)*std::min(.25,reach/2);
            }
            move=Move::starter(Move::In,i?0:1,duration);
        }
    }
    if (!move) return t;
    if (patch.contains("mode")) {
        auto mode=Move::Mode(std::clamp(patch.value("mode").toInt(),0,2));
        if (mode!=move->mode) {
            bool smooth=move->smooth;
            move=Move::starter(mode,move->from,duration);
            move->smooth=smooth;
        }
    }
    if (patch.contains("smooth")) move->smooth=patch.value("smooth").toBool();
    if (patch.contains("from")) {
        double from=patch.value("from").toDouble();
        move->from=i?t.limit(from):std::clamp(from,.05,10.);
    }
    const int point=patch.value("point",-1).toInt();
    if (point>=0 && point<4) {
        auto& p=move->points;
        double time=std::round(clip.length*patch.value("fraction").toDouble())/rate;
        p[point]=std::clamp(time,point?p[point-1]:0,point<3?p[point+1]:duration);
    }
    return t;
}
}

bool motion::read(const QJsonObject& obj,gc::Transform& value) {
    if (!known(obj,{"scale","x","y","zoom","xMove","yMove"}) || !number(obj["scale"],.05,10)
        || !number(obj["x"],-100,100) || !number(obj["y"],-100,100)) return false;
    gc::Transform t;
    t.scale=obj["scale"].toDouble();t.x=obj["x"].toDouble();t.y=obj["y"].toDouble();
    for (int i=0;i<3;++i) {
        if (!obj.contains(fields[i])) continue;
        const auto m=obj[fields[i]].toObject();
        if (!known(m,{"mode","from","smooth","p1","p2","p3","p4"}) || !m["smooth"].isBool()) return false;
        int mode=0;
        while (mode<3 && modes[mode]!=m["mode"].toString()) ++mode;
        if (mode==3 || (i && !number(m["from"],-100,100)) ||
            (!i && m.contains("from") && !number(m["from"],.05,10))) return false;
        Move v;v.mode=Move::Mode(mode);v.smooth=m["smooth"].toBool();v.from=m["from"].toDouble(1);
        double last=0;
        for (int j=0;j<4;++j) {
            if (!number(m[points[j]],last,604800)) return false;
            last=v.points[j]=m[points[j]].toDouble();
        }
        t.*channels[i]=v;
    }
    value=t;
    return true;
}

QJsonObject motion::json(const gc::Transform& t) {
    QJsonObject obj{{"scale",t.scale},{"x",t.x},{"y",t.y}};
    for (int i=0;i<3;++i) if (const auto& m=t.*channels[i]) {
        QJsonObject move{{"mode",modes[m->mode]},{"smooth",m->smooth}};
        if (i || m->from!=1) move["from"]=m->from;
        for (int j=0;j<4;++j) move[points[j]]=m->points[j];
        obj[fields[i]]=move;
    }
    return obj;
}

void Editor::applyTransform(QVariantMap patch) {
    if (restricted()) return;
    auto s=timeline.state();
    for (auto& c:s.clips) if (c.track>0 && s.selected.contains(c.id) && !s.locked(c.track)) {
        if(c.title.empty()) c.transform=adjusted(c,s.rate,patch);
        else if(patch.contains("titleX")) c.title=typeset::pack(typeset::patch(typeset::unpack(c.title),
            {{"x",patch["titleX"]},{"y",patch["titleY"]}}));
    }
    if (timeline.commit(std::move(s))) edit();
}

QVariantList Editor::layersAt(int frame,QVariantMap patch) const {
    QVariantList layers;
    const auto& s=timeline.state();
    for (const auto& c:s.clips) {
        if (c.track<=0 || frame<c.start || frame>=c.end() || !s.enabled(c.track)) continue;
        const auto& asset=library.at(c.asset);
        if (!c.title.empty()) {
            auto style=typeset::unpack(c.title);
            double ratio=std::min(1.,960./std::max(s.width,s.height));
            QSize canvas(std::max(2,qRound(s.width*ratio/2)*2),std::max(2,qRound(s.height*ratio/2)*2));
            auto glyph=typeset::raster(style,canvas,cache.path());
            bool selected=s.selected.contains(c.id);
            double x=style["x"].toDouble(.5),y=style["y"].toDouble(.5);
            if(selected && patch.contains("titleX")) {x=patch["titleX"].toDouble();y=patch["titleY"].toDouble();}
            layers.append(QVariantMap{{"id",c.id},{"asset",c.asset},{"selected",selected},{"track",c.track},{"title",true},
                {"x",x-.5},{"y",y-.5},{"originX",x},{"originY",y},{"image",QUrl::fromLocalFile(glyph.path)},
                {"w",glyph.size.width()/double(canvas.width())},{"h",glyph.size.height()/double(canvas.height())}});
            continue;
        }
        if (asset.missing || (asset.generated && !c.solid)) continue;
        const bool selected=s.selected.contains(c.id);
        const auto tf=selected?adjusted(c,s.rate,patch):c.transform;
        const int f=frame-c.start;
        const double time=f/s.rate;
        const auto pos=tf.at(time);
        const double aspect=asset.metadata["width"].toDouble()/std::max(1.,asset.metadata["height"].toDouble());
        const bool startX=tf.xMove && tf.xMove->amount(time)<=.001;
        const bool startY=tf.yMove && tf.yMove->amount(time)<=.001;
        const double fade=std::min(1.,c.fadeIn?double(f)/c.fadeIn:1.)*
            std::min(1.,c.fadeOut?double(c.length-f)/c.fadeOut:1.);
        const auto fxObj=typeset::unpack(c.effects);
        const auto gradeObj=fxObj.value("grade").toObject();
        QVariantMap liveGrade;
        if (!gradeObj.isEmpty() && gradeObj.value("on").toBool(true) && gradeObj.value("look").toString().isEmpty()) {
            const double exp=gradeObj.value("exposure").toDouble(0);
            const double con=gradeObj.value("contrast").toDouble(0);
            const double sat=gradeObj.value("saturation").toDouble(1);
            if (std::abs(exp)>1e-4 || std::abs(con)>1e-4 || std::abs(sat-1.)>1e-4) {
                liveGrade={{"brightness",std::clamp(exp*0.35,-0.8,0.8)},
                           {"contrast",std::clamp(con*0.5,-0.8,0.8)},
                           {"saturation",std::clamp(sat-1.0,-1.0,1.0)}};
            }
        }
        layers.append(QVariantMap{{"id",c.id},{"asset",c.asset},{"selected",selected},{"track",c.track},
            {"aspect",aspect},{"projection",analysis::projection(c,s.rate,aspect,f)},
            {"x",pos.x},{"y",pos.y},{"scale",pos.scale},{"fade",fade},{"startX",startX},{"startY",startY},
            {"originX",startX?tf.xMove->from:tf.limit(tf.x)},{"originY",startY?tf.yMove->from:tf.limit(tf.y)},
            {"solid",c.solid},{"color",fxObj["color"].toObject().toVariantMap()},
            {"liveGrade",liveGrade},
            {"time",qRound64((c.clock.reverse?std::max(0.,c.sourceLength-1-c.sourceAt(f,s.rate)):c.sourceAt(f,s.rate))*1000./s.rate)}});
    }
    return layers;
}

// Keep a fixed-size alpha surface even at 1000% scale. A transparent gutter
// stops perspective's edge replication from smearing pixels into lower tracks.
QString motion::filter(const gc::Transform& t,double rate,QString size) {
    if (t==gc::Transform{}) return {};
    auto num=[](double v){return QString::number(v,'g',15);};
    // The perspective filter counts its output frames from one.
    const QString time="((on-1)/"+num(rate)+")";
    auto amount=[&](const Move& m) {
        auto ramp=[&](int i) {
            double span=m.points[i+1]-m.points[i];
            if (span<=1e-6) return "gte("+time+","+num(m.points[i])+")";
            auto k="clip(("+time+"-"+num(m.points[i])+")/"+num(span)+",0,1)";
            return m.smooth?"(st(2,"+k+");ld(2)*ld(2)*(3-2*ld(2)))":k;
        };
        if (m.mode==Move::In) return ramp(0);
        QString back="(1-"+ramp(2)+")";
        if (m.mode==Move::Out) return back;
        return "if(lt("+time+","+num(m.points[2])+"),"+ramp(0)+","+back+")";
    };
    double start=t.zoom?t.zoom->from:1;
    const QString k=t.zoom?amount(*t.zoom):QString("1");
    QString init="st(0,"+k+");st(1,"+num(start)+"+("+num(t.scale-start)+")*ld(0));";
    auto corner=[&](bool horizontal,bool high) {
        const auto& move=horizontal?t.xMove:t.yMove;
        double pos=t.limit(horizontal?t.x:t.y);
        QString dim=horizontal?"W":"H";
        QString factor=start>1.001 && t.scale>1.001?"((ld(1)-1)/"+num(t.scale-1)+")":QString("ld(0)");
        QString offset=move?num(move->from)+"+("+num(pos-move->from)+")*"+amount(*move):num(pos)+"*"+factor;
        return init+"st(3,"+offset+");"+dim+(high?"*(1+ld(1))/2":"*(1-ld(1))/2")+
            "+("+dim+"-4)*if(gt(ld(1),1.001),clip(ld(3),(1-ld(1))/2,(ld(1)-1)/2),ld(3))";
    };
    QString result=",format=yuva444p,pad="+size.replace('x',':')+":(ow-iw)/2:(oh-ih)/2:color=black@0,"
                   "pad=iw+4:ih+4:2:2:color=black@0,perspective=sense=destination:eval=frame";
    for (int i=0;i<4;++i) {
        auto id=QString::number(i);
        result+=":x"+id+"='"+corner(true,i%2)+"':y"+id+"='"+corner(false,i>=2)+"'";
    }
    return result+",crop=iw-4:ih-4:2:2";
}
