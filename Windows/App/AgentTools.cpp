#include "AgentHub.h"
#include "AgentMedia.h"
#include "AgentTask.h"
#include "AgentEditing.h"
#include "Workspace.h"
#include "Typeset.h"
#include <optional>
#include <QColor>
#include <QFontDatabase>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QSaveFile>
#include <QRegularExpression>

namespace {
using Obj=QJsonObject;
using Arr=QJsonArray;
const QStringList looks{"Warm film","Golden hour","Film print","Teal and orange","Pastel","Bleach bypass","Mono","Cool night"};
const QMap<QString,QString> gradeFields{{"look","look"},{"look_intensity","lookIntensity"},{"exposure","exposure"},
    {"contrast","contrast"},{"saturation","saturation"},{"temperature","temperature"},{"tint","tint"},
    {"shadows_level","shadowsLevel"},{"midtones_level","midtonesLevel"},{"highlights_level","highlightsLevel"}};
const QStringList tints{"white","yellow","green","blue","purple","red"};
Obj number(double low=0,double high=604800) {
    return {{"type","number"},{"minimum",low},{"maximum",high}};
}
Obj choice(Arr values) {return {{"type","string"},{"enum",values}};}
Obj object(Obj fields,Arr required={}) {
    return {{"type","object"},{"properties",fields},{"required",required},{"additionalProperties",false}};
}
QString laneName(int lane) {return (lane>0?"V":"A")+QString::number(std::abs(lane));}
int parseLane(QString name) {
    static const QRegularExpression pattern("^[VA][1-9][0-9]?$");
    if (!pattern.match(name).hasMatch()) throw QString("Use a track such as V1 or A2.");
    return name.mid(1).toInt()*(name.startsWith("A")?-1:1);
}
QColor hexColor(QString s) {
    static const QRegularExpression hex("^#[0-9a-fA-F]{6}$");
    if (!hex.match(s).hasMatch()) throw QString("Use #RRGGBB.");
    return QColor(s);
}
QString noteFile(const QString& folder,const Asset& asset) {
    QFileInfo info(asset.path);
    if (asset.missing || !info.isFile()) return {};
    auto identity=info.canonicalFilePath().toUtf8()+'\0'+QByteArray::number(info.size())+'\0'
        +QByteArray::number(info.lastModified().toMSecsSinceEpoch());
    auto hash=QCryptographicHash::hash(identity,QCryptographicHash::Sha256).toHex();
    return folder+"/Notes/"+QString::fromLatin1(hash)+".json";
}
QString readNote(const QString& folder,const Asset& asset) {
    auto path=noteFile(folder,asset);
    if (path.isEmpty()) return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return QJsonDocument::fromJson(file.read(16384)).object()["text"].toString();
}
std::vector<double> speedRamp(const gc::Clip& clip,double rate,const Obj& args) {
    if (args["remove"].toBool()) {
        if (!clip.clock.ramped || args.size()!=2) throw QString("Use remove alone on a ramped clip.");
        return {};
    }
    if (!args.contains("speed") || (!args.contains("from") && !args.contains("to")))
        throw QString("Specify speed and at least one source time, from or to.");
    double start=clip.in/rate,stop=clip.sourceAt(clip.length,rate)/rate;
    if (stop<=start) throw QString("The source interval is empty.");
    double ease=qMax(.04,args["ease"].toDouble(.4)),around=args["around"].toDouble(1);
    double from=std::clamp(args["from"].toDouble(start),start,stop);
    double to=std::clamp(args["to"].toDouble(stop),from,stop);
    auto fraction=[&](double time){return std::clamp((time-start)/(stop-start),0.,1.);};
    std::vector<double> points{0,0,1,1,around,around};
    if (from>start+.001) {points[0]=fraction(from-ease);points[1]=fraction(from);}
    if (to<stop-.001) {points[2]=fraction(to);points[3]=fraction(to+ease);}
    if (points[1]-points[0]<.001 && points[3]-points[2]<.001)
        throw QString("The ramp must change speed within the source range.");
    return points;
}
Obj camera(const gc::Clip& c,double fps) {
    auto out=Obj::fromVariantMap(analysis::summary(c,fps));
    auto settings=out["settings"].toObject();
    out["keyframes"]=settings["keys"].toArray();
    out["analyzed"]=bool(c.stabilization);
    if (c.stabilization) {
        out["source_start"]=c.stabilization->data["start"];
        out["source_end"]=c.stabilization->data["end"];
        out["covered"]=out["covers"];
        out["zoom_factor"]=out["zoom"];
        out["zoom"]=settings["autoZoom"];
        out["camera_lock"]=settings["cameraLock"];
        out["optimize_path"]=settings["optimizePath"];
        out["cropping_ratio"]=settings["croppingRatio"];
        for (auto k:{"mode","strength","smooth"}) out[k]=settings[k];
        auto motion=c.stabilization->data["motion"].toObject();
        if (!motion["steps"].toArray().isEmpty()) out["motion_profile"]=analysis::motionProfile(motion);
    }
    return out;
}
}

QVariantMap AgentHub::textPatch(const Obj& args,bool caption) {
    QVariantMap changes;
    for (auto key:{"size","bold","tracking","highlight","reveal","x","y","align"})
        if (args.contains(key)) changes[key]=args[key].toVariant();
    if (args.contains("text")) changes["string"]=args["text"].toString();
    if (args.contains("position")) changes["y"]=args["position"].toDouble();
    if (args.contains("font")) {
        auto family=args["font"].toString().trimmed();
        if (family.compare("system",Qt::CaseInsensitive)==0) family.clear();
        if (!family.isEmpty() && !QFontDatabase::families().contains(family,Qt::CaseInsensitive))
            throw QString("Font family is not installed.");
        changes["fontName"]=family;
    }
    if (args.contains("align")) {
        auto align=args["align"].toString();
        if (align!="left" && align!="center" && align!="right") throw QString("Use left, center or right.");
        if (!args.contains("x")) changes["x"]=align=="left"?.07:align=="right"?.93:.5;
    }
    if (args.contains("color")) changes[caption?"textColor":"color"]=hexColor(args["color"].toString());
    if (args.contains("highlight_color")) changes["highlightColor"]=hexColor(args["highlight_color"].toString());
    if (args.contains("outline_color")) changes[caption?"outlineColor":"outline.color"]=hexColor(args["outline_color"].toString());
    if (args.contains("outline_width")) changes["outline.width"]=args["outline_width"].toDouble();
    if (args.contains("outline") || (!caption && (args.contains("outline_width") || args.contains("outline_color"))))
        changes[caption?"outline":"outline.on"]=args["outline"].toBool(true);
    bool shadow=args.contains("shadow") || args.contains("shadow_color");
    if (args.contains("shadow_color")) changes["shadow.color"]=hexColor(args["shadow_color"].toString());
    for (QString key:{"opacity","blur","distance","angle"}) if (args.contains("shadow_"+key)) {
        changes["shadow."+key]=args["shadow_"+key].toDouble();
        shadow=true;
    }
    if (shadow) changes["shadow.on"]=args["shadow"].toBool(true);
    return changes;
}

QJsonArray AgentHub::definitions() {
    Arr tools;
    const Obj str{{"type","string"}},flag{{"type","boolean"}},sec=number(),unit=number(0,1);
    const Obj ids{{"type","array"},{"items",str},{"minItems",1},{"uniqueItems",true}};
    const Obj dimension{{"type","integer"},{"minimum",16},{"maximum",8192}};
    auto add=[&](QString name,QString description,Obj fields={},Arr required={},bool read=false) {
        tools.append(Obj{{"name",name},{"title",name.split('_').join(' ')},{"description",description},
            {"inputSchema",object(fields,required)},{"annotations",Obj{{"readOnlyHint",read},
                {"destructiveHint",!read},{"openWorldHint",name=="download_media"}}}});
    };
    add("get_project","Read the targeted timeline and refresh editing access. Times are seconds. Tracks use V1, A1 etc.",{},{},true);
    add("list_media","List imported files with asset IDs.",{},{},true);
    add("import_media","Import absolute paths to local media files and folders. Refresh get_project afterwards.",{{"paths",ids}},{"paths"});
    add("download_media","Fetch a licensed HTTPS audio file after local approval. Record source and licence beside it.",
        {{"url",str},{"name",str},{"source_page",str},{"licence",str}},{"url","source_page","licence"});
    add("get_frame","Read a PNG from the current timeline at time, default playhead.",{{"time",sec}},{},true);
    add("look_at_media","Inspect a photo or a time-labelled contact sheet of up to 12 video frames.",
        {{"asset_id",str},{"frames",Obj{{"type","integer"},{"minimum",1},{"maximum",12}}},
         {"times",Obj{{"type","array"},{"items",sec},{"minItems",1},{"maxItems",12}}}},{"asset_id"},true);
    add("analyze_media","Estimate audio beats or score visual moments. Visual reports include sampled source times, bilingual tags, face presence and likely documents.",
        {{"asset_id",str},{"moment_length",number(.1,600)}},{"asset_id"},true);
    add("auto_edit","Create a new cut from Media, replacing the timeline. Optional local prompt supports duration, shot count, pace, no music, no title, title in quotes, showing in quotes and @filenames. Frame or look alone adjusts an existing edit. Undo as one edit.",{{"prompt",str}});
    add("export","Export MP4 or WAV next to the project, or in Movies. Never overwrites a file.",
        {{"name",str},{"format",choice({"video","audio"})},{"shape",choice({"original","vertical","square","portrait"})},
         {"height",Obj{{"type","integer"},{"minimum",144},{"maximum",4320}}},{"codec",choice({"h264","hevc"})},{"quality",choice({"high","web"})},{"include_audio",flag},
         {"loudness",number(-40,-5)},{"range_only",flag},{"hardware",flag},{"reframe_x",unit},{"reframe_y",unit},{"wait",flag}});
    add("set_captions","Transcribe linked sound locally, style captions, edit at timeline times or remove them.",
        {{"clip_ids",ids},{"remove",flag},{"size",number(28,400)},{"position",number(.1,.95)},{"highlight",flag},
         {"font",str},{"bold",flag},{"tracking",number(-50,100)},{"color",str},{"highlight_color",str},{"outline",flag},
         {"outline_color",str},{"shadow",flag},{"shadow_color",str},{"shadow_opacity",unit},{"shadow_blur",number(0,60)},
         {"shadow_distance",number(0,60)},{"shadow_angle",number(0,360)},{"align",str},{"x",unit},{"reveal",flag},
         {"hidden",flag},{"edit",Obj{{"type","array"},{"items",object({{"at",sec},{"text",str}},{"at","text"})}}}});
    add("save_project","Save the current project to its existing file.");
    add("note_media","Store a local note for this source file (up to 800 characters).",{{"asset_id",str},{"notes",str}},{"asset_id","notes"});
    add("search_media","Search file names, notes and sampled visual tags with shows, or cached speech with said. Repeat while unindexed decreases. Times are source seconds.",{{"shows",str},{"said",str}},{},true);
    add("get_transcript","Transcribe sound locally or read cached words.",{{"asset_id",str},{"words",flag}},{"asset_id"},true);
    add("export_status","Read current export status.",{},{},true);
    add("playback","Control timeline playback.",{{"action",choice({"play","pause","seek"})},{"time",sec}},{"action"});
    add("history","Undo or redo a consecutive edit from this connection.",{{"action",choice({"undo","redo"})}},{"action"});
    add("set_sequence","Change even dimensions and standard frame rate or HDR.",{{"hdr",flag},{"width",dimension},{"height",dimension},{"fps",number(1,120)}});
    add("add_track","Add an empty track.",{{"kind",choice({"video","audio"})}},{"kind"});
    add("set_track","Change a track.",{{"track",str},{"label",str},{"hidden",flag},{"muted",flag},{"solo",flag},{"locked",flag},{"gain_db",number(-60,12)}},{"track"});
    add("set_marker","Add at time or edit by ID.",{{"marker_id",str},{"time",sec},{"name",str},{"color",choice(Arr::fromStringList(tints))}});
    add("delete_markers","Delete by IDs, or explicitly set all.",{{"marker_ids",ids},{"all",flag}});
    add("set_in_out","Set or clear playback range.",{{"in",sec},{"out",sec},{"clear",flag}});
    add("add_clip","Place imported media, optionally trimming its source.",{{"asset_id",str},{"track",str},{"start",sec},{"duration",sec},{"source_start",sec}},{"asset_id"});
    add("add_title","Create a title.",{{"text",str},{"track",str},{"start",sec},{"duration",sec}},{"text"});
    add("add_solid","Create a solid color (#RRGGBB).",{{"color",str},{"track",str},{"start",sec},{"duration",sec}});
    add("set_solid_color","Update a solid (#RRGGBB).",{{"clip_id",str},{"color",str}},{"clip_id","color"});
    add("set_title_style","Edit one or more titles.",{{"clip_id",str},{"clip_ids",ids},{"text",str},{"font",str},
        {"bold",flag},{"size",number(12,600)},{"color",str},{"x",unit},{"y",unit},{"tracking",number(-50,100)},
        {"outline",flag},{"outline_color",str},{"outline_width",number(1,40)},{"shadow",flag},{"shadow_color",str},
        {"shadow_opacity",unit},{"shadow_blur",number(0,60)},{"shadow_distance",number(0,60)},{"shadow_angle",number(0,360)}});
    add("list_looks","List built-in color looks.",{},{},true);
    add("set_grade","Grade video or images. Use none to clear the look.",{{"clip_ids",ids},{"look",str},{"look_intensity",unit},
        {"shadows",object({{"x",number(-1,1)},{"y",number(-1,1)}},{"x","y"})},
        {"midtones",object({{"x",number(-1,1)},{"y",number(-1,1)}},{"x","y"})},
        {"highlights",object({{"x",number(-1,1)},{"y",number(-1,1)}},{"x","y"})},
        {"exposure",number(-2,2)},{"contrast",number(-50,50)},{"saturation",number(-100,100)},{"temperature",number(-50,50)},
        {"tint",number(-50,50)},{"shadows_level",number(-100,100)},{"midtones_level",number(-100,100)},
        {"highlights_level",number(-100,100)},{"enabled",flag}},{"clip_ids"});
    add("freeze_frame","Insert a held frame inside a video clip.",{{"clip_id",str},{"at",sec},{"seconds",number(.001,604800)}},{"clip_id"});
    add("set_transform","Frame and animate zoom, pan or tilt. Move times are clip-relative seconds.",agentedit::transformFields(),{"clip_id"});
    add("move_clip","Move a clip and linked audio.",{{"clip_id",str},{"start",sec},{"track",str}},{"clip_id","start"});
    add("trim_clip","Change start or end on the timeline.",{{"clip_id",str},{"start",sec},{"end",sec}},{"clip_id"});
    add("split_clip","Split a clip and linked media.",{{"clip_id",str},{"at",sec}},{"clip_id","at"});
    add("delete_clips","Delete clips and their linked media.",{{"clip_ids",ids},{"ripple",flag}},{"clip_ids"});
    add("duplicate_clip","Copy a clip and its linked media.",{{"clip_id",str},{"start",sec}},{"clip_id"});
    add("set_speed_ramp","Ramp to speed between from and to in source seconds. Set remove alone to clear.",{{"clip_id",str},
        {"speed",number(.05,100)},{"around",number(.05,100)},{"from",sec},{"to",sec},{"ease",sec},{"remove",flag}},{"clip_id"});
    add("set_speed","Set constant playback speed.",{{"clip_id",str},{"speed",number(.05,100)}},{"clip_id","speed"});
    add("reverse_clip","Toggle reverse playback.",{{"clip_id",str}},{"clip_id"});
    add("detach_audio","Unlink audio and video.",{{"clip_id",str}},{"clip_id"});
    add("set_audio","Gain in dB on audio clips or fade durations in seconds.",{{"clip_id",str},{"gain_db",number(-60,12)},{"fade_in",sec},{"fade_out",sec},
        {"fade_in_curve",choice({"linear","easeIn","easeOut","smooth"})},{"fade_out_curve",choice({"linear","easeIn","easeOut","smooth"})}},{"clip_id"});
    add("set_transition","Set a transition on the selected edge of the clip.",{{"clip_id",str},{"out",flag},{"kind",choice({"dissolve","dipToBlack","wipe","none"})},{"duration",number(.01,10)}},{"clip_id","kind"});
    add("set_effects","Apply or remove visual and linked audio effects together.",agentedit::effectFields(),{"clip_id"});
    Obj opts{{"clip_ids",ids},{"mode",choice({"Translation","Similarity","Perspective"})},{"camera_lock",flag},{"zoom",flag},
        {"optimize_path",flag},{"strength",unit},{"smooth",unit},{"cropping_ratio",unit},
        {"keyframes",Obj{{"type","array"},{"items",object({{"time",sec},{"value",unit}},{"time","value"})}}}};
    opts["force"]=flag;
    add("analyze_stabilization","Queue video stabilization. Poll get_stabilization_status.",opts,{"clip_ids"});
    opts.remove("force");opts["enabled"]=flag;
    add("set_stabilization","Adjust analyzed clips. Use enabled separately.",opts,{"clip_ids"});
    add("reset_stabilization","Remove stabilization.",{{"clip_ids",ids}},{"clip_ids"});
    add("get_stabilization","Read video stabilization settings.",{{"clip_ids",ids}},{"clip_ids"},true);
    add("get_stabilization_status","Read analysis queue progress and errors.",{},{},true);
    add("cancel_stabilization","Cancel current video analysis.",{});
    for (auto t:controlDefinitions()) tools.append(t);
    return tools;
}

QJsonValue AgentHub::execute(Session& session,QString name,const Obj& args) {
    static const auto controls=[] {
        QSet<QString> names;
        for (auto t:controlDefinitions()) names.insert(t.toObject()["name"].toString());
        return names;
    }();
    if (controls.contains(name)) return control(session,name,args);
    auto& e=*target(session);
    const auto playhead=frameFor(&e);
    auto& timeline=e.timeline;
    const auto& state=timeline.state();
    auto rate=state.rate;
    auto frame=[&](QString key,int fallback=0){return args.contains(key)?qRound(args[key].toDouble()*rate):fallback;};
    auto clipID=[&](int id) {
        auto& key=e.project.ids[id];
        if (key.isEmpty()) key=Project::uuid();
        return key;
    };
    auto markerID=[&](const gc::Marker& m) {
        auto& obj=e.project.marks[m.origin];
        if (!obj.contains("id")) obj["id"]=Project::uuid();
        return obj["id"].toString();
    };
    auto marker=[&](int at,const gc::Marker& m) {
        return Obj{{"id",markerID(m)},{"time",at/rate},{"name",QString::fromStdString(m.name)},{"color",tints.value(m.color)}};
    };
    std::optional<std::map<int,fx::Edge>> edges;
    auto clip=[&](const gc::Clip& c) {
        const auto& a=e.library.at(c.asset);
        QString kind=c.track<0?"audio":c.solid?"solid":!c.title.empty()?"text":a.still?"image":"video";
        Obj result{{"id",clipID(c.id)},{"name",a.name},{"kind",kind},{"track",laneName(c.track)},
            {"start",c.start/rate},{"end",c.end()/rate},{"duration",c.length/rate},
            {"selected",state.selected.contains(c.id)},{"fade_in",c.fadeIn/rate},{"fade_out",c.fadeOut/rate}};
        if (!a.generated) {
            result["asset_id"]=a.metadata["id"];
            result["source_start"]=c.in/rate;
            result["speed"]=c.clock.speed;
            if (c.clock.ramped) result["speed_ramp"]=Obj{{"from",c.clock.b},{"to",c.clock.c},
                {"ease_in",c.clock.b-c.clock.a},{"ease_out",c.clock.d-c.clock.c},
                {"start_speed",c.clock.first},{"end_speed",c.clock.last}};
            result["reversed"]=c.isReversed();
            result["freeze_frame"]=c.clock.freeze;
        }
        if (c.link) for (auto& other:state.clips)
            if (other.id!=c.id && other.link==c.link) {result["linked_to"]=clipID(other.id);break;}
        if (c.track<0) {
            result["gain_db"]=c.gain;
        } else {
            auto grade=typeset::unpack(c.effects)["grade"].toObject();
            if (!grade.isEmpty()) {
                Obj fields{{"enabled",!grade["off"].toBool()}};
                for (auto k=gradeFields.begin();k!=gradeFields.end();++k)
                    if (grade.contains(k.value())) fields[k.key()]=grade[k.value()];
                if (fields["look"].toString().endsWith(".cube",Qt::CaseInsensitive))
                    fields["look"]=QFileInfo(fields["look"].toString()).fileName();
                for (auto wheel:{"shadows","midtones","highlights"}) if (grade.contains(wheel)) fields[wheel]=grade[wheel];
                result["grade"]=fields;
            }
            if (c.stabilization) result["stabilization"]=camera(c,rate);
            if (!c.transition.empty()) result["transition_in"]=Obj{{"kind",QString::fromStdString(c.transition)},{"duration",c.transitionSeconds}};
        }
        agentedit::describe(c,result);
        if (c.track<0 && c.usesStem()) {
            if (!edges) edges=fx::overlaps(state,state.clips);
            const auto request=analysis::interval(c,a,rate,(*edges)[c.id]);
            qint64 origin=0;
            if (!analysis::stem(request,QString::fromStdString(c.separation),origin).isEmpty()) result["separation_status"]="ready";
            else if (e.analysisErrors.contains(request.key)) result["separation_status"]="failed";
            else if (e.activeJob && !e.activeJob->request.video && e.activeJob->request.key==request.key) result["separation_status"]="processing";
            else result["separation_status"]="pending";
        }
        if (c.group) result["group_id"]=c.group;
        return result;
    };
    auto assetIndex=[&] {
        for (int i=0;i<e.library.size();++i) {
            auto& a=e.library.at(i);
            if (!a.generated && !state.removedAssets.contains(i) && a.metadata["id"]==args["asset_id"]) return i;
        }
        throw QString("Unknown asset. Call list_media.");
    };
    if (name=="list_looks") return Arr::fromStringList(looks);
    if (name=="get_project") {
        session.doc().selection=state.selected;
        Arr clips,tracks,markers;
        for (const auto& c:state.clips) clips.append(clip(c));
        for (const auto& [at,m]:state.markers) markers.append(marker(at,m));
        for (const auto& [lane,t]:state.tracks) {
            Obj info{{"name",laneName(lane)},{"label",QString::fromStdString(t.name)},{"kind",lane>0?"video":"audio"},{"locked",t.locked}};
            info[lane>0?"hidden":"muted"]=t.muted;
            if (lane<0) {info["solo"]=t.solo;info["gain_db"]=t.gain;}
            if (lane<0) {
                info["duck_gain_db"]=t.duckDB;
                for (const auto& [other,s]:state.tracks)
                    if (other<0 && t.duckUnder && s.identity==t.duckUnder) info["duck_under"]=laneName(other);
            }
            tracks.append(info);
        }
        Obj sequence{{"width",state.width},{"height",state.height},{"fps",rate},{"duration",e.duration()/rate},{"hdr",state.hdr}};
        auto title=workspace->tabs().value(workspace->indexOf(&e)).toMap()["name"].toString();
        if (privateDraft) title=draftTitle;
        Obj out{{"name",title},{"sequence",sequence},{"playhead",playhead/rate},{"clips",clips},{"tracks",tracks},{"markers",markers},
            {"in_out",QJsonValue::Null},{"revision",e.documentRevision},{"project_id",e.documentId},{"analysis",Obj::fromVariantMap(e.analysis())},{"preview",Obj::fromVariantMap(e.previewInfo())}};
        if (state.inPoint>=0 || state.outPoint>=0)
            out["in_out"]=Obj{{"in",qMax(0,state.inPoint)/rate},{"out",(state.outPoint<0?e.duration():state.outPoint)/rate}};
        if (privateDraft) {out["magic_draft"]=true;out.remove("project_id");}
        out["captions"]=AgentTask::captions(e);
        return out;
    }
    if (name=="save_project") {
        if (!workspace->saveDocument(&e)) throw QString("Save in GhostCut first and resolve any disk conflict.");
        return Obj{{"saved",true}};
    }
    if (name=="note_media") {
        auto path=noteFile(folder,e.library.at(assetIndex()));
        auto text=args["notes"].toString().trimmed();
        if (text.isEmpty() || text.toUcs4().size()>800) throw QString("Use a note of 1 to 800 characters.");
        if (path.isEmpty() || !QDir().mkpath(folder+"/Notes")) throw QString("Media or note storage unavailable.");
        auto data=QJsonDocument(Obj{{"text",text},{"by",session.name},{"date",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}}).toJson();
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(data)!=data.size() || !file.commit())
            throw QString("Could not save this note.");
        return Obj{{"saved",true},{"asset_id",args["asset_id"]}};
    }
    if (name=="search_media") {
        auto words=args["shows"].toString().simplified().split(' ',Qt::SkipEmptyParts);
        auto said=args["said"].toString().trimmed();
        if (words.empty() && said.isEmpty()) throw QString("Specify shows or said.");
        Arr found;
        int unheard=0,unindexed=0,unavailable=0;
        for (int i=0;i<e.library.size();++i) {
            if (state.removedAssets.contains(i) || e.library.at(i).generated) continue;
            Arr times;
            if (!words.empty()) {
                const auto& a=e.library.at(i);
                if (a.video && (a.missing || a.visuals["unavailable"].toBool())) ++unavailable;
                else if (a.video && a.visuals.isEmpty()) ++unindexed;
                auto text=e.library.at(i).name+" "+readNote(folder,e.library.at(i));
                QStringList remaining;
                for (const auto& w:words) if (!text.contains(w,Qt::CaseInsensitive)) remaining<<w;
                if (!remaining.empty()) {
                    times=agentmedia::matches(a.visuals,remaining);
                    if (times.empty()) continue;
                }
            }
            Obj hit{{"asset_id",e.library.at(i).metadata["id"]},{"name",e.library.at(i).name}};
            if (!times.empty()) hit["shows"]=times;
            if (!said.isEmpty()) {
                if (!e.library.at(i).audio) continue;
                if (!e.loadTranscript(i)) {++unheard;continue;}
                Arr matches;
                const auto& transcript=e.library.at(i).words;
                QString phrase;
                QList<int> offsets;
                for (const auto& v:transcript) {
                    if (!phrase.isEmpty()) phrase+=' ';
                    offsets.append(phrase.size());
                    phrase+=v.toObject()["text"].toString();
                }
                for (qsizetype pos=0;matches.size()<10;) {
                    pos=phrase.indexOf(said,pos,Qt::CaseInsensitive);
                    if (pos<0) break;
                    auto first=std::upper_bound(offsets.cbegin(),offsets.cend(),pos)-offsets.cbegin()-1;
                    pos+=said.size();
                    auto last=std::lower_bound(offsets.cbegin(),offsets.cend(),pos)-offsets.cbegin()-1;
                    matches.append(Obj{{"start",transcript.at(first).toObject()["start"]},
                        {"end",transcript.at(last).toObject()["end"]},{"words",phrase.mid(pos-said.size(),said.size())}});
                }
                if (matches.empty()) continue;
                hit["said"]=matches;
            }
            found.append(hit);
        }
        return Obj{{"found",found},{"times","Seconds in each file."},{"untranscribed",unheard},{"unindexed",unindexed},{"unavailable",unavailable}};
    }
    if (name=="list_media") {
        Arr list;
        for (int i=0;i<e.library.size();++i) {
            const auto& a=e.library.at(i);
            if (state.removedAssets.contains(i) || a.generated) continue;
            Obj item{{"id",a.metadata["id"]},{"name",a.name},{"kind",a.still?"image":a.video?"video":"audio"},
                {"duration",a.frames/rate},{"missing",a.missing}};
            for (auto k:{"width","height","fps"}) if (a.metadata.contains(k)) item[k]=a.metadata[k];
            auto note=readNote(folder,a);
            if (!note.isEmpty()) item["notes"]=note;
            list.append(item);
        }
        return list;
    }
    if (name=="get_transcript") {
        auto index=assetIndex();
        e.loadTranscript(index);
        const auto& asset=e.library.at(index);
        const auto& words=asset.words;
        if (words.isEmpty()) throw QString("Speech recognition did not return any words.");
        const auto duration=asset.metadata["duration"].toDouble();
        QStringList parts,phrase;
        Arr sentences,pauses;
        double start=0,end=0;
        auto flush=[&] {
            if (phrase.empty()) return;
            sentences.append(Obj{{"start",start},{"end",end},{"text",phrase.join(' ')}});
            phrase.clear();
        };
        for (auto word:words) {
            auto w=word.toObject();
            const auto at=w["start"].toDouble();
            if (at-end>=.5) {
                flush();
                pauses.append(Obj{{"start",end},{"end",at}});
            }
            if (phrase.empty()) start=at;
            const auto text=w["text"].toString();
            phrase.append(text);
            parts.append(text);
            end=w["end"].toDouble();
            if (!text.isEmpty() && QString(".!?。！？").contains(text.back())) flush();
        }
        flush();
        if (duration-end>=.5) pauses.append(Obj{{"start",end},{"end",duration}});
        Obj out{{"text",parts.join(' ')},{"name",asset.name},{"asset_id",args["asset_id"]},{"duration",duration},
                {"times","Seconds in the source file."},{"status","ready"},{"sentences",sentences},{"pauses",pauses}};
        if (args["words"].toBool()) out["words"]=words;
        return out;
    }
    if (name=="export_status") {
        Arr items=e.exportHistory;
        if (!e.exportInfo.empty()) items.prepend(e.exportInfo);
        return Obj{{"exports",items},{"exporting",e.exporting()},{"status",e.status()}};
    }
    auto cameraStatus=[&] {
        auto job=e.analysis();
        bool active=job["kind"]=="video";
        auto error=job["cameraError"].toString();
        Obj failures;
        for (auto it=e.cameraFailures.begin();it!=e.cameraFailures.end();++it) failures[clipID(it.key())]=it.value();
        return Obj{{"processed",e.cameraProcessed},{"total",e.cameraTotal},{"applied",e.cameraApplied},
            {"cache_hits",e.cameraHits},{"errors",failures},{"state",active?"running":error.isEmpty()?"idle":"failed"},
            {"fraction",active?job["progress"].toInt()/100.:0.},
            {"active_clip",active?clipID(job["id"].toInt()):QString()},
            {"pending",active?job["count"].toInt():0},{"error",error}};
    };
    if (name=="get_stabilization_status") return cameraStatus();
    if (name=="playback") {
        auto action=args["action"].toString();
        if (action=="seek" && !args.contains("time")) throw QString("Seek needs a time.");
        if (action=="play" && e.preview().isEmpty() && e.liveSource().isEmpty()) throw QString("Wait for the timeline preview.");
        int at=action=="seek"?qMin(frame("time"),e.duration()):playhead;
        emit playback(action,at);
        point(session,at,1);
        return Obj{{"action",action},{"time",at/rate}};
    }
    if (name=="history") {
        bool undo=args["action"]=="undo";
        if (!(undo?session.doc().undos && e.canUndo():session.doc().redos && e.canRedo()))
            throw QString("No matching edit from this connection.");
        e.action(undo?"Undo":"Redo",0);
        session.doc().undos+=undo?-1:1;
        session.doc().redos+=undo?1:-1;
        return Obj{{"action",args["action"]},{"duration",e.duration()/e.fps()}};
    }
    if (name=="cancel_stabilization") {
        if (e.analysis()["kind"]!="video") throw QString("No active video analysis.");
        e.cancelAnalysis();
        return cameraStatus();
    }
    auto commit=[&](gc::State next,bool pixels=true) {
        if (!timeline.commit(std::move(next))) throw QString("No change, overlapping media or invalid source range.");
        e.edit(pixels);
    };
    if (name=="set_sequence") {
        auto w=args["width"].toInt(state.width),h=args["height"].toInt(state.height);
        double fps=args["fps"].toDouble(rate);
        if (w%2 || h%2 || (args.contains("fps") && media::standardRate(fps)!=fps))
            throw QString("Use even dimensions and a supported frame rate.");
        auto hdr=args["hdr"].toBool(state.hdr);
        e.changeSequence(w,h,fps,hdr);
        if (state.hdr!=hdr || state.rate!=fps || state.width!=w || state.height!=h) throw QString("Sequence change would collapse edits.");
        return Obj{{"width",w},{"height",h},{"fps",fps},{"hdr",state.hdr}};
    }
    if (name=="add_track" || name=="set_track") {
        auto next=state;
        int lane=0;
        if (name=="add_track") {
            int sign=args["kind"]=="video"?1:-1;
            do {lane+=sign;} while (next.tracks.contains(lane));
            if (std::abs(lane)>99) throw QString("Track limit reached.");
        } else {
            lane=parseLane(args["track"].toString());
            if (!next.tracks.contains(lane)) throw QString("Unknown track.");
            if (lane>0?(args.contains("muted") || args.contains("solo") || args.contains("gain_db")):args.contains("hidden"))
                throw QString("Invalid setting for this track type.");
        }
        auto& t=next.tracks[lane];
        if (args.contains("label")) t.name=args["label"].toString().toStdString();
        t.locked=args["locked"].toBool(t.locked);t.muted=args[lane<0?"muted":"hidden"].toBool(t.muted);
        t.solo=args["solo"].toBool(t.solo);t.gain=args["gain_db"].toDouble(t.gain);
        commit(std::move(next));
        point(session,playhead,lane);
        const auto& track=state.tracks.at(lane);
        return Obj{{"track",laneName(lane)},{"label",QString::fromStdString(track.name)},{"hidden",lane>0 && track.muted},
            {"muted",lane<0 && track.muted},{"locked",track.locked},{"solo",track.solo},{"gain_db",track.gain}};
    }
    if (name=="set_in_out") {
        auto next=state;
        if (args["clear"].toBool()) next.inPoint=next.outPoint=-1;
        else {
            next.inPoint=frame("in",qMax(0,next.inPoint));
            next.outPoint=frame("out",next.outPoint<0?e.duration():next.outPoint);
            if (next.inPoint>=next.outPoint || next.outPoint>e.duration()) throw QString("Invalid playback range.");
        }
        commit(std::move(next),false);
        if (state.inPoint<0) return Obj{{"in",QJsonValue::Null},{"out",QJsonValue::Null}};
        return Obj{{"in",state.inPoint/rate},{"out",state.outPoint/rate}};
    }
    if (name=="set_marker" || name=="delete_markers") {
        auto next=state;
        auto locate=[&](QString id) {
            for (const auto& [at,m]:next.markers) if (markerID(m)==id) return at;
            throw QString("Unknown marker.");
        };
        if (name=="delete_markers") {
            if (args["all"].toBool()) next.markers.clear();
            else for (auto id:args["marker_ids"].toArray()) next.markers.erase(locate(id.toString()));
            commit(std::move(next),false);
            return Obj{{"remaining",int(state.markers.size())}};
        }
        int old=args.contains("marker_id")?locate(args["marker_id"].toString()):-1;
        int at=frame("time",old);
        if (at<0 || (old!=at && next.markers.contains(at))) throw QString("Choose an unoccupied marker time.");
        gc::Marker m;
        if (old>=0) {m=next.markers.at(old);next.markers.erase(old);}
        else {
            m.name="Marker "+std::to_string(next.markers.size()+1);
            m.origin=e.project.marks.empty()?-1:qMin(-1,e.project.marks.firstKey()-1);
        }
        if (args.contains("name")) m.name=args["name"].toString().toStdString();
        if (args.contains("color")) m.color=tints.indexOf(args["color"].toString());
        next.markers[at]=m;
        commit(std::move(next),false);
        point(session,at,1);
        return marker(at,m);
    }
    auto added=[&] {
        Arr items;
        for (auto& c:state.clips) if (state.selected.contains(c.id)) items.append(clip(c));
        return Obj{{"added",items}};
    };
    if (name=="add_clip" || name=="add_title" || name=="add_solid") {
        bool generated=name!="add_clip",solid=name=="add_solid";
        int index=generated?int(e.library.size()):assetIndex();
        Asset a;
        if (generated) {
            a.generated=a.video=true;a.name=solid?"Solid":"Text";a.frames=qRound(rate*5);
        } else a=e.library.at(index);
        if (a.missing) throw QString("Relink this media first.");
        int lane=args.contains("track")?parseLane(args["track"].toString()):a.video?1:-1;
        if (a.video!=(lane>0) || !state.tracks.contains(lane)) throw QString("Choose an existing track matching this media.");
        int start=frame("start"),source=frame("source_start");
        if (!args.contains("start") && !generated)
            for (const auto& c:state.clips) if (c.track==lane) start=qMax(start,c.end());
        int length=frame("duration",generated?qRound(3*rate):a.frames-source);
        if (length<=0 || (!generated && !a.still && length+source>a.frames) || (a.still && source))
            throw QString("Invalid source range.");
        if (name=="add_title" && !args.contains("track")) {
            lane=2;
            while (state.locked(lane) || std::any_of(state.clips.begin(),state.clips.end(),[&](auto& c){
                return c.track==lane && c.start<start+length && c.end()>start;
            })) ++lane;
        }
        auto next=timeline.placement(index,a.video,a.audio,length,start,std::abs(lane),-1);
        if (next.clips.size()==state.clips.size()) throw QString("Track locked or occupied.");
        for (auto& c:next.clips) if (next.selected.contains(c.id)) {
            c.sourceLength=generated || a.still?qRound(604800*rate):a.frames;c.in=source;
            if (solid) {
                c.solid=true;
                c.effects=typeset::pack(typeset::patch({},{{"color",hexColor(args["color"].toString("#000000"))}}));
            } else if (generated) {
                auto words=args["text"].toString();
                if (words.trimmed().isEmpty()) throw QString("Enter title text.");
                c.title=typeset::pack(typeset::patch(typeset::title(),{{"string",words}}));
            }
        }
        if (!timeline.commit(std::move(next))) throw QString("Cannot place this media.");
        if (generated) {e.library.append(a);emit e.assetsChanged();}
        e.edit();
        point(session,start,lane);
        if (!generated) return added();
        if (solid) return Arr{clip(state.clips.back())};
        return Obj{{"added",clip(state.clips.back())}};
    }
    auto ids=args["clip_ids"].toArray();
    if (ids.isEmpty() && args.contains("clip_id")) ids.append(args["clip_id"]);
    std::set<int> targets;
    for (auto key:ids) {
        auto it=std::find_if(state.clips.begin(),state.clips.end(),[&](auto& c){return clipID(c.id)==key.toString();});
        if (it==state.clips.end()) throw QString("Unknown clip. Call get_project.");
        if (name!="get_stabilization" && state.locked(it->track)) throw QString("Track locked.");
        targets.insert(it->id);
    }
    if (targets.empty()) throw QString("Specify a clip.");
    const gc::Clip first=*std::find_if(state.clips.begin(),state.clips.end(),[&](auto& c){return targets.contains(c.id);});
    auto next=state;
    if (name=="set_grade") {
        Arr result;
        for (auto& c:next.clips) if (targets.contains(c.id)) {
            if (c.track<0 || c.solid || !c.title.empty()) throw QString("Only images and video can be graded.");
            auto fx=typeset::unpack(c.effects),grade=fx["grade"].toObject();
            for (auto k=gradeFields.begin();k!=gradeFields.end();++k)
                if (args.contains(k.key())) grade[k.value()]=args[k.key()];
            for (auto wheel:{"shadows","midtones","highlights"}) if (args.contains(wheel)) grade[wheel]=args[wheel];
            if (args.contains("look")) {
                auto look=args["look"].toString();
                if (look.toLower()=="none") grade.remove("look");
                else if (!looks.contains(look)) throw QString("Use a built-in look from list_looks.");
            }
            grade["off"]=!args["enabled"].toBool(!grade["off"].toBool());
            fx["grade"]=grade;
            c.effects=typeset::pack(fx);
            result.append(clip(c));
        }
        commit(std::move(next));
        point(session,first.start,first.track);
        return result;
    }
    if (name.endsWith("_stabilization")) {
        Obj info;
        bool direct=args.contains("enabled") || name=="reset_stabilization";
        if (args.contains("enabled") && args.size()!=2) throw QString("Set enabled separately.");
        if (name!="get_stabilization" && e.analysis()["count"].toInt()) throw QString("Wait for the current analysis.");
        for (auto& c:next.clips) if (targets.contains(c.id)) {
            auto& a=e.library.at(c.asset);
            if (c.track<0 || c.fixed() || a.still || !a.video) throw QString("Select video clips.");
            auto summary=camera(c,rate);
            if (name=="set_stabilization" && (!c.stabilization || (!direct &&
                (!summary["covers"].toBool() || !summary["adjustable"].toBool())))) throw QString("Analyze these clips first.");
            if (name=="reset_stabilization") c.stabilization.reset();
            else if (args.contains("enabled")) {
                auto data=c.stabilization->data;
                data["enabled"]=args["enabled"];
                c.stabilization=std::make_shared<const gc::CameraPath>(data);
            } else if (a.missing && name!="get_stabilization") throw QString("Relink this video first.");
            info[clipID(c.id)]=camera(c,rate);
        }
        if (name=="get_stabilization") return info;
        if (direct) commit(std::move(next));
        else {
            double previous=-1;
            for (auto key:args["keyframes"].toArray()) {
                auto time=key.toObject()["time"].toDouble();
                if (time<=previous) throw QString("Keyframe times must increase.");
                previous=time;
            }
            auto options=args.toVariantMap();
            options.remove("clip_ids");
            if (name=="analyze_stabilization") options["force"]=args["force"].toBool();
            const QMap<QString,QString> keys{{"zoom","autoZoom"},{"camera_lock","cameraLock"},{"cropping_ratio","croppingRatio"},
                {"optimize_path","optimizePath"},{"keyframes","keys"}};
            for (auto k=keys.begin();k!=keys.end();++k) if (options.contains(k.key())) options[k.value()]=options.take(k.key());
            timeline.select(-1);
            for (auto id:targets) timeline.select(id,true,true);
            emit e.changed();
            e.stabilize(name=="analyze_stabilization"?"start":"adjust",options);
        }
        point(session,first.start,first.track);
        return direct?info:cameraStatus();
    }
    std::set<int> links;
    for (auto& c:state.clips) if (targets.contains(c.id) && c.link) links.insert(c.link);
    for (auto& c:state.clips) if (links.contains(c.link)) targets.insert(c.id);
    auto& selected=*std::find_if(next.clips.begin(),next.clips.end(),[&](auto& c){return c.id==first.id;});
    auto selectTargets=[&] {
        for (auto& c:state.clips) if (targets.contains(c.id) && state.locked(c.track)) throw QString("Linked track locked.");
        timeline.select(-1);
        for (int id:targets) if (!state.selected.contains(id)) timeline.select(id,true,true);
    };
    int at=first.start,lane=first.track;
    if (name=="set_audio") {
        if (first.track>0 && args.contains("gain_db")) throw QString("Use the linked audio clip ID for gain.");
        auto effects=typeset::unpack(selected.effects);
        if (args.contains("fade_in_curve")) effects["fadeInCurve"]=args["fade_in_curve"];
        if (args.contains("fade_out_curve")) effects["fadeOutCurve"]=args["fade_out_curve"];
        if (!effects.empty()) selected.effects=typeset::pack(effects);
        selected.gain=args["gain_db"].toDouble(first.gain);
        selected.fadeIn=frame("fade_in",first.fadeIn);
        selected.fadeOut=frame("fade_out",first.fadeOut);
        if (selected.fadeIn+selected.fadeOut>first.length) throw QString("Fades exceed the clip length.");
        commit(std::move(next));
    } else if (name=="set_effects") {
        agentedit::effects(next,first.id,e.library,args);
        if (next!=state) commit(std::move(next));
    } else if (name=="set_transform") {
        agentedit::transform(selected,args,rate);
        if (next!=state) commit(std::move(next));

    } else if (name=="set_title_style" || name=="set_solid_color") {
        bool solid=name=="set_solid_color";
        if (solid?!first.solid:first.title.empty()) throw QString("Wrong clip type.");
        auto patch=textPatch(args,false);
        if (patch.empty()) throw QString("Specify text or a style to change.");
        for (auto& c:next.clips) if (targets.contains(c.id)) {
            if (solid?!c.solid:c.title.empty()) throw QString("Wrong clip type.");
            auto& data=solid?c.effects:c.title;
            data=typeset::pack(typeset::patch(typeset::unpack(data),patch));
        }
        commit(std::move(next));
    } else if (name=="move_clip" || name=="trim_clip") {
        at=frame("start",first.start);
        if (args.contains("track")) lane=parseLane(args["track"].toString());
        if (!state.tracks.contains(lane) || state.locked(lane) || lane*first.track<=0) throw QString("Invalid target track.");
        int delta=at-first.start;
        for (auto& c:next.clips) if (targets.contains(c.id)) {
            if (state.locked(c.track)) throw QString("Linked track locked.");
            if (name=="trim_clip") {
                if (delta < -c.available(rate,true) || delta>=c.length) throw QString("Invalid trim start.");
                c.in=c.sourceAt(delta,rate);
                c.length+=frame("end",first.end())-first.end()-delta;
                if (c.length<1) throw QString("Invalid trim end.");
                c.transform.fit(c.length/rate,delta/rate);
            } else if (c.id==first.id) c.track=lane;
            c.start+=delta;
        }
        commit(std::move(next));
    } else if (name=="set_transition") {
        auto kind=args["kind"].toString();
        if (!timeline.transition(first.id,args["out"].toBool(),kind=="none"?"":kind.toStdString(),args["duration"].toDouble(.5)))
            throw QString("Check the adjacent clip and available media.");
        e.edit();
    } else if (name=="duplicate_clip") {
        std::vector<gc::Clip> copies;
        at=frame("start",first.end());
        for (auto c:state.clips) if (targets.contains(c.id)) {
            if (state.locked(c.track)) throw QString("Linked track locked.");
            c.start-=first.start;
            for (auto& other:state.clips) if (other.track==c.track && other.start<c.end()+at && other.end()>c.start+at)
                throw QString("Destination occupied.");
            copies.push_back(c);
        }
        if (!timeline.insertCopies(copies,at,false,e.library.size())) throw QString("Cannot duplicate here.");
        e.edit();point(session,at,lane);
        return added()["added"].toArray();
    } else {
        if (name=="freeze_frame") {
            at=frame("at",first.start+first.length/2);
            if (first.track<0 || first.fixed() || e.library.at(first.asset).still || at<=first.start || at>=first.end())
                throw QString("Freeze inside a video clip.");
        }
        if (name=="split_clip") {
            at=frame("at");
            if (at<=first.start || at>=first.end()) throw QString("Split inside the clip.");
        }
        if ((name=="reverse_clip" || name=="set_speed" || name=="set_speed_ramp") && (first.fixed() || e.library.at(first.asset).still))
            throw QString("Use video or audio media.");
        std::vector<double> ramp;
        if (name=="set_speed_ramp") ramp=speedRamp(first,rate,args);
        selectTargets();
        bool ok=false;
        if (name=="freeze_frame") ok=timeline.freezeFrame(at,args["seconds"].toDouble(2));
        if (name=="split_clip") ok=timeline.split(at);
        if (name=="delete_clips") ok=timeline.remove(args["ripple"].toBool());
        if (name=="detach_audio") ok=timeline.link(false);
        if (name=="set_speed" || name=="reverse_clip" || name=="set_speed_ramp")
            ok=e.applyTiming(args["speed"].toDouble(first.clock.speed),name=="reverse_clip",name=="set_speed_ramp",ramp);
        if (!ok) {
            timeline.select(-1);
            for (auto id:next.selected) if (!state.selected.contains(id)) timeline.select(id,true,true);
            throw QString("Cannot apply this edit. Check timing, links and track space.");
        }
        e.edit();
        if (name=="freeze_frame") {point(session,at,lane);return Arr{clip(state.clips.back())};}
        if (name=="split_clip") {
            Arr left,right;
            for (auto& c:state.clips) {
                if (targets.contains(c.id)) left.append(clip(c));
                if (std::none_of(next.clips.begin(),next.clips.end(),[&](auto& old){return old.id==c.id;})) right.append(clip(c));
            }
            point(session,at,lane);
            return Obj{{"left",left},{"right",right}};
        }
    }
    point(session,at,lane);
    Arr changed;
    for (auto& c:state.clips) if (targets.contains(c.id)) changed.append(clip(c));
    if (name=="delete_clips") return Obj{{"deleted",int(targets.size())}};
    return changed;
}
