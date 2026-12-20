#include "Typeset.h"
#include "Editor.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QPainter>
#include <QTextLayout>
#include <QImageReader>
#include <cmath>

namespace {
const QJsonObject white{{"r",1},{"g",1},{"b",1},{"a",1}};
const QJsonObject black{{"r",0},{"g",0},{"b",0},{"a",1}};
QColor ink(QJsonValue value,QColor fallback) {
    if (!value.isObject()) return fallback;
    auto c=value.toObject();
    auto channel=[&](QString key,double d=0){return float(std::clamp(c[key].toDouble(d),0.,1.));};
    return QColor::fromRgbF(channel("r"),channel("g"),channel("b"),channel("a",1));
}
QJsonObject shadowDefaults() {
    return {{"on",true},{"color",black},{"blur",14},{"distance",5},{"opacity",.6}};
}
// Three separable box passes approximate a soft shadow without a platform graphics API.
QImage shadow(const QImage& image,int radius,QColor color) {
    int w=image.width(),h=image.height();
    QImage mask(w,h,QImage::Format_Alpha8),temp(w,h,QImage::Format_Alpha8);
    for(int y=0;y<h;++y) for(int x=0;x<w;++x) mask.scanLine(y)[x]=qAlpha(image.pixel(x,y));
    for(int pass=0;radius && pass<3;++pass) for(bool vertical:{false,true}) {
        int len=vertical?h:w,lines=vertical?w:h;
        auto stride=vertical?mask.bytesPerLine():1;
        auto step=vertical?1:mask.bytesPerLine();
        for(int i=0;i<lines;++i) {
            auto in=mask.constBits()+step*i;
            auto out=temp.bits()+step*i;
            int sum=0;
            for(int j=-radius;j<len;++j) {
                if (j+radius<len) sum+=in[(j+radius)*stride];
                if (j>radius) sum-=in[(j-radius-1)*stride];
                if (j>=0) out[j*stride]=uchar(sum/(2*radius+1));
            }
        }
        mask.swap(temp);
    }
    QImage result(w,h,QImage::Format_ARGB32_Premultiplied);
    result.fill(color);result.setAlphaChannel(mask);
    return result;
}
}
QJsonObject typeset::title() {
    return {{"string","Text"},{"fontName","Helvetica"},{"bold",true},{"size",110},{"color",white},{"x",.5},{"y",.5}};
}
QJsonObject typeset::captionStyle(const gc::State& state) {
    auto s=unpack(state.captionTrack)["style"].toObject();
    QJsonObject defaults{{"size",64},{"y",.78},{"highlight",true},{"textColor",white},{"outline",true},
        {"outlineColor",black},{"highlightColor",QJsonObject{{"r",1},{"g",.84},{"b",.25},{"a",1}}}};
    for(auto it=defaults.begin();it!=defaults.end();++it) if (!s.contains(it.key())) s[it.key()]=it.value();
    return s;
}
QJsonObject typeset::patch(QJsonObject base,const QVariantMap& changes) {
    for (auto it=changes.begin();it!=changes.end();++it) {
        auto key=it.key();
        if (key.contains('.')) {
            auto group=key.section('.',0,0);
            auto sub=base[group].toObject();
            if (sub.isEmpty()) {
                if (group=="shadow") sub=shadowDefaults();
                else if (group=="outline") sub=QJsonObject{{"on",true},{"width",6},{"color",black}};
                else if (QStringList{"master","reds","yellows","greens","cyans","blues","magentas"}.contains(group))
                    sub=QJsonObject{{"hue",0},{"saturation",0},{"lightness",0}};
            }
            base[group]=patch(sub,{{key.section('.',1),it.value()}});
        } else if (key.endsWith("Color") || key=="color") {
            QColor c=it.value().value<QColor>();
            if(c.isValid()) base[key]=QJsonObject{{"r",c.redF()},{"g",c.greenF()},{"b",c.blueF()},{"a",c.alphaF()}};
        } else base[key]=QJsonValue::fromVariant(it.value());
    }
    return base;
}

int Editor::addTitle(int frame) {
    if (restricted()) return -1;
    int index=0;
    while(index<library.size() && (!library[index].generated || library[index].name=="Solid")) ++index;
    if (!timeline.addTitle(index,frame,typeset::pack(typeset::title()))) return -1;
    if(index==library.size()) {
        Asset a;a.generated=a.video=true;a.name="Text";a.frames=qRound(fps()*5);
        library.append(a);emit assetsChanged();
    }
    int start=timeline.state().clips.back().start;
    edit();return start;
}
void Editor::setTitle(int id,QVariantMap changes) {
    if (restricted()) return;
    auto s=timeline.state();
    for (auto& c:s.clips) if (c.id==id && !c.title.empty() && !s.locked(c.track)) {
        c.title=typeset::pack(typeset::patch(typeset::unpack(c.title),changes));
        if (timeline.commit(std::move(s))) edit();
        return;
    }
}

typeset::Raster typeset::raster(QJsonObject s,QSize frame,QString dir) {
    auto key=QJsonDocument(s).toJson(QJsonDocument::Compact)+QByteArray::number(frame.width())+"x"+QByteArray::number(frame.height());
    auto file=QDir(dir).filePath(QString::fromLatin1(QCryptographicHash::hash(key,QCryptographicHash::Sha256).toHex())+".png");
    if (QFile::exists(file)) return {file,QImageReader(file).size()};
    bool caption=s.contains("textColor");
    double k=(caption?std::min(frame.width(),frame.height()):frame.height())/1080.;
    double size=std::clamp(s["size"].toDouble(110),12.,600.)*k;
    QFont font(s["fontName"].toString());
    font.setPixelSize(std::max(1,qRound(size)));font.setBold(s["bold"].toBool(true));
    font.setLetterSpacing(QFont::AbsoluteSpacing,size*std::clamp(s["tracking"].toDouble(),-50.,100.)/100);
    auto text=s["string"].toString().replace('\n',QChar::LineSeparator);
    auto outline=s["outline"].toObject(),shade=s["shadow"].toObject();
    double edge=caption?(s["outline"].toBool()?size*.075:0):outline["on"].toBool()?k*std::clamp(outline["width"].toDouble(),0.,100.):0;
    double blur=shade["on"].toBool()?k*std::clamp(shade["blur"].toDouble(),0.,100.):0;
    double distance=shade["on"].toBool()?k*std::clamp(shade["distance"].toDouble(),0.,200.):0;
    int pad=qCeil(size*.25+edge+1.5*blur+distance)+2;
    auto align=s["align"].toString();
    QTextLayout layout(text,font);
    QTextOption opt;opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);layout.setTextOption(opt);
    double width=0,height=0;
    layout.beginLayout();
    while (true) {
        auto line=layout.createLine();if(!line.isValid())break;
        line.setLineWidth(frame.width()*(caption?.86:.94));
        line.setPosition({0,height});height+=line.height();width=std::max(width,line.naturalTextWidth());
        if (height>16384) {layout.endLayout();return {};}
    }
    layout.endLayout();
    for(int i=0;i<layout.lineCount();++i) {
        auto line=layout.lineAt(i);
        double extra=width-line.naturalTextWidth();
        line.setPosition({double(pad)+(align=="left"?0:align=="right"?extra:extra/2),pad+line.y()});
    }
    QSize extent(qCeil(width)+2*pad,qCeil(height)+2*pad);
    if (extent.width()>16384 || extent.height()>16384 || qint64(extent.width())*extent.height()>40000000) return {};
    QImage layer(extent,QImage::Format_ARGB32_Premultiplied);layer.fill(Qt::transparent);
    QPainter painter(&layer);painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(ink(s[caption?"textColor":"color"],Qt::white));
    if(edge>0) {
        QTextCharFormat fmt;
        fmt.setTextOutline(QPen(ink(caption?s["outlineColor"]:outline["color"],Qt::black),2*edge,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
        layout.draw(&painter,{},{{0,int(text.size()),fmt}});
    }
    QList<QTextLayout::FormatRange> marks;
    if(s["highlight"].toBool() && s.contains("highlightAt")) {
        QTextCharFormat fmt;fmt.setForeground(ink(s["highlightColor"],Qt::yellow));
        marks.append({s["highlightAt"].toInt(),s["highlightLength"].toInt(),fmt});
    }
    layout.draw(&painter,{},marks);
    painter.end();
    if(shade["on"].toBool()) {
        auto mask=shadow(layer,qRound(blur/2),ink(shade["color"],Qt::black));
        QPainter p(&layer);p.setCompositionMode(QPainter::CompositionMode_DestinationOver);
        p.setOpacity(std::clamp(shade["opacity"].toDouble(.6),0.,1.));
        double angle=shade["angle"].toDouble(180)*3.141592653589793/180;
        p.drawImage(QPointF(std::sin(angle)*distance,-std::cos(angle)*distance),mask);
    }
    if (!layer.save(file)) return {};
    return {file,extent};
}
