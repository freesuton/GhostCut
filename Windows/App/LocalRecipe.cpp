#include "LocalRecipe.h"
#include "Typeset.h"
#include <QRegularExpression>

LocalRecipe LocalRecipe::parse(QString prompt,const QList<Asset>& library,const gc::State& state) {
    LocalRecipe r;
    prompt=prompt.simplified();
    if (prompt.isEmpty()) return r;
    if (prompt.size()>2048) throw QString("Shorten the local editing request.");
    auto take=[&](QString pattern) {
        auto m=QRegularExpression(pattern,QRegularExpression::CaseInsensitiveOption).match(prompt);
        auto text=m.captured(1).trimmed();
        if (m.hasMatch()) prompt.remove(m.capturedStart(),m.capturedLength());
        return text;
    };
    r.title=take(R"gc((?:标题(?:为|是)?|片名|title|call it)\s*[:：]?\s*["“「]([^"”」]+)["”」])gc");
    r.subjects=take(R"gc((?:画面|内容|包含|showing|shows)\s*[:：]?\s*["“「]([^"”」]+)["”」])gc").split(' ',Qt::SkipEmptyParts);
    while (prompt.contains('@')) {
        int at=prompt.indexOf('@');
        auto fragment=prompt.mid(at+1);
        if (fragment.startsWith("selected",Qt::CaseInsensitive)) {
            r.selected=true;
            prompt.remove(at,9);
            continue;
        }
        int best=-1;
        for (int i=0;i<library.size();++i) {
            auto& a=library.at(i);
            if (a.generated || a.missing || state.removedAssets.contains(i) || a.name.isEmpty()) continue;
            if (fragment.startsWith(a.name,Qt::CaseInsensitive) && (best<0 || library.at(best).name.size()<a.name.size())) best=i;
        }
        if (best<0) throw QString("Choose an available @media name or @selected.");
        r.sources.insert(best);
        prompt.remove(at,1+library.at(best).name.size());
    }
    if (r.selected) {
        if (state.selected.empty()) throw QString("Select clips first.");
        for (auto& clip:state.clips) if (state.selected.contains(clip.id)) r.sources.insert(clip.asset);
    }
    auto has=[&](QString pattern){return prompt.contains(QRegularExpression(pattern,QRegularExpression::CaseInsensitiveOption));};
    auto duration=QRegularExpression(R"((\d+(?:\.\d+)?)\s*-?\s*(秒钟?|分钟|min(?:ute)?s?\b|s(?:ec(?:ond)?s?)?\b))",
                                     QRegularExpression::CaseInsensitiveOption).match(prompt);
    if (duration.hasMatch()) {
        auto unit=duration.captured(2).toLower();
        r.seconds=duration.captured(1).toDouble()*(unit.startsWith('m') || unit=="分钟"?60:1);
        if (r.seconds<.1 || r.seconds>3600) throw QString("Choose a duration between 0.1 and 3600 seconds.");
    }
    auto count=take(R"((\d+)\s*(?:个?镜头|个?片段|shots?\b|clips?\b))");
    if (!count.isEmpty()) {
        r.shots=count.toInt();
        if (r.shots<1 || r.shots>500) throw QString("Choose between 1 and 500 shots.");
    }
    int formats=0;
    if (has(R"(竖版|竖屏|9:16|\bvertical\b)")) {r.width=1080;r.height=1920;++formats;}
    if (has(R"(横版|横屏|16:9|\bhorizontal\b)")) {r.width=1920;r.height=1080;++formats;}
    if (has(R"(正方形|方形|1:1|\bsquare\b)")) {r.width=r.height=1080;++formats;}
    if (formats>1) throw QString("Choose one frame format.");
    const QList<QPair<QString,QString>> styles{
        {"黑白|monochrome|black and white|\\bmono\\b","Mono"},{"暖色|暖调|warm film","Warm film"},
        {"冷调|冷色|cool night","Cool night"},{"黄金时刻|golden hour","Golden hour"},
        {"粉彩|pastel","Pastel"},{"胶片印片|film print","Film print"},
        {"青橙|teal and orange","Teal and orange"},{"漂白|bleach bypass","Bleach bypass"}};
    for (const auto& [pattern,look]:styles) if (has(pattern)) {
        if (!r.look.isEmpty()) throw QString("Choose one color look.");
        r.look=look;
    }
    if (has(R"(快节奏|快剪|\bfast\b)")) r.shotSeconds=1;
    if (has(R"(慢节奏|舒缓|\bcalm\b|\bslow\b)")) r.shotSeconds=4;
    r.noMusic=has(R"(不要配乐|不加配乐|无配乐|不要音乐|无音乐|(?:no|without) (?:background )?music)");
    r.noTitle=has(R"(无标题|不要标题|不加标题|(?:no|without) (?:a )?title)");
    const bool cut=r.shots || r.seconds || r.noMusic || r.noTitle || !r.title.isEmpty() || !r.subjects.isEmpty()
        || r.shotSeconds!=2 || has(R"(混剪|剪辑|成片|精选|集锦|配乐|montage|highlights|\bcut\b)");
    if (!cut && !r.width && r.look.isEmpty() && r.sources.isEmpty())
        throw QString("Local supports cut length, pace, frame, look, music, title and footage. Try an idea.");
    r.adjust=!cut && !state.clips.empty() && (r.width || !r.look.isEmpty());
    if (r.selected && !r.adjust) throw QString("Use @selected with a color look. For a new cut, use @media names.");
    if (r.noTitle && !r.title.isEmpty()) throw QString("Choose a title or no title.");
    return r;
}

void LocalRecipe::format(gc::State& state) const {
    if (width) {state.width=width;state.height=height;state.settingsLocked=true;}
}
void LocalRecipe::grade(gc::Clip& clip) const {
    if (look.isEmpty() || clip.track<0 || clip.solid || !clip.title.empty()) return;
    auto fx=typeset::unpack(clip.effects),grade=fx["grade"].toObject();
    grade["look"]=look;grade["lookIntensity"]=1;grade["off"]=false;
    fx["grade"]=grade;
    clip.effects=typeset::pack(fx);
}
