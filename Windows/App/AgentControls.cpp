#include "Workspace.h"
#include "Typeset.h"
#include <QDir>
#include <QKeySequence>
#include <QRegularExpression>
#include <QJSValue>

namespace {
using Obj=QJsonObject;
using Arr=QJsonArray;
const Obj str{{"type","string"}},flag{{"type","boolean"}};
Obj number(double lo,double hi,bool integer=false) {
    return {{"type",integer?"integer":"number"},{"minimum",lo},{"maximum",hi}};
}
Obj choice(Arr options) {return {{"type","string"},{"enum",options}};}
const Obj sec=number(0,604800);
QString localPath(QString input) {
    auto path=QDir::cleanPath(QDir::fromNativeSeparators(input));
    if (!QDir::isAbsolutePath(path) || path.startsWith("//") || path.startsWith(':'))
        throw QString("Specify an absolute local path.");
    return path;
}
int laneOf(QString track,const gc::State& state) {
    if (!QRegularExpression("^[VA][1-9][0-9]?$").match(track).hasMatch()) throw QString("Expected V1 or A1 style track name.");
    int lane=track.mid(1).toInt()*(track[0]=='V'?1:-1);
    if (!state.tracks.contains(lane)) throw QString("Unknown track.");
    return lane;
}
}

QJsonArray AgentHub::controlDefinitions() {
    Arr out;
    auto tool=[&](QString name,QString description,Obj fields={},Arr required={},bool read=false){
        out.append(Obj{{"name",name},{"description",description},{"inputSchema",Obj{{"type","object"},
            {"properties",fields},{"required",required},{"additionalProperties",false}}},
            {"annotations",Obj{{"readOnlyHint",read},{"destructiveHint",!read},{"openWorldHint",false}}}});
    };
    tool("magic_draft","Start a private draft on this client, read status, or send the result for review. Call get_project after start. Only the user can apply the draft.",
        {{"action",choice({"start","status","review"})}},{"action"});
    tool("get_workspace","Read tabs, media folders, selection context and editor preferences.",{},{},true);
    tool("workspace_action","New/open/select/close project tabs, save a new copy, or manage the recent list. Refresh get_project after switching.",
        {{"action",choice({"new","open","select","close","close_others","save_as","clear_recent","quit"})},{"tab",number(0,10000,true)},{"path",str}},{"action"});
    tool("set_preferences","Change the editor's General preferences.",{{"theme",choice({"auto","dark","grey","amber","light"})},
        {"autosave",flag},{"list_view",flag},{"simple_time",flag},{"play_from_skimmer",flag},{"fcpxml_enabled",flag},
        {"auto_check_updates",flag},{"settings_page",choice({"general","shortcuts","magic","updates"})}});
    tool("select_clips","Select by project clip IDs. Empty clears selection. within_group picks members independently.",
        {{"clip_ids",Obj{{"type","array"},{"items",str},{"uniqueItems",true}}},{"within_group",flag}},{"clip_ids"});
    tool("selection_action","Apply to the current selection. Clip cut/copy/paste work across project tabs. Times are sequence seconds.",
        {{"action",choice({"group","ungroup","link","unlink","copy","cut","paste","copy_properties","paste_properties","copy_grade","paste_grade","reset_properties","remove_effects","remove_fades","ripple_head","ripple_tail","load_lut","add_dissolve","even_out_levels"})},
         {"time",sec},{"path",str}},{"action"});
    tool("effect_section","Add, remove, reset, copy or paste an inspector effect on the selection.",{{"section",choice({"grade","hueSaturation","levels","mask","greenScreen","dropShadow","eq"})},
         {"action",choice({"add","remove","reset","copy","paste"})}},{"section","action"});
    tool("track_action","Delete a track, close gaps or set audio ducking. Omit under to disable ducking.",
        {{"track",str},{"action",choice({"delete","close_gap","close_all_gaps","duck"})},{"time",sec},{"under",str},{"gain_db",number(-60,0)}},{"track","action"});
    tool("media_action","Browse or reload folders, relink/remove library entries, match the sequence, or preview/insert a library asset. Paths refer to local files.",
        {{"action",choice({"browse","reload","relink","relink_folder","remove","match","keep_sequence","place","preview_placement"})},
         {"asset_id",str},{"folder",str},{"path",str},{"query",str},{"track",str},{"time",sec},{"insert",flag}},{"action"});
    tool("timeline_gesture","Preview or commit the editor's drag, trim or insert behavior. Time and delta are in seconds. Track offset is signed.",
        {{"clip_id",str},{"edge",choice({"move","left","right"})},{"delta",number(-604800,604800)},{"track_delta",number(-99,99,true)},
            {"snap_seconds",sec},{"insert",flag},{"sticky",flag},{"preview",flag}},{"clip_id","edge","delta"});
    tool("job_action","Cancel export, speech or separation, retry failed audio analysis, or export an FCPXML timeline.",
        {{"action",choice({"cancel_export","cancel_speech","cancel_separation","retry_separation","export_fcpxml"})},{"path",str},{"range_only",flag}},{"action"});
    tool("inspect_timeline","Read canvas layer geometry, track gaps, asset usage and stabilization strength at a sequence time.",
        {{"time",sec},{"track",str},{"asset_id",str},{"clip_id",str}},{},true);
    tool("get_editor_view","Read live viewer and timeline settings, library view and keyboard bindings.",{},{},true);
    tool("set_editor_view","Set viewer zoom (100 fits), source preview, toolbar switches, or timeline zoom and scroll. Times are seconds.",
        {{"zoom",number(1,400,true)},{"source_asset",str},{"source_time",sec},{"show_sequence",flag},{"fullscreen",flag},{"fit_timeline",flag},
         {"scale",number(.00001,10000)},{"rows",number(0,400)},{"left",number(0,1e9)},{"top",number(0,1e9)},{"folder",str},{"query",str},
         {"navigate",choice({"previous_edit","next_edit","previous_frame","next_frame","start","end","reveal_selected"})},
         {"panel",choice({"settings","magic","export"})},{"loop",flag},{"snap",flag},{"strip",flag},{"sticky",flag},{"skim",flag},{"audio",flag},{"blade",flag}});
    tool("set_shortcut","Change a keyboard binding by action ID from get_editor_view. Use default to restore, action all with default to restore all, or an empty shortcut to remove.",
        {{"action",str},{"shortcut",str}},{"action","shortcut"});
    return out;
}

QJsonValue AgentHub::control(Session& session,QString name,const Obj& args) {
    auto& e=*target(session);
    const auto playhead=frameFor(&e);
    const auto& state=e.timeline.state();
    auto action=args["action"].toString();
    if (name=="magic_draft") {
        if (action=="start") {
            if (privateDraft) throw QString("A draft is already open.");
            for (const auto& s:sessions) if (s.key==session.key && s.socket!=session.socket)
                throw QString("Another session uses this client profile.");
            if (auto why=workspace->magic()->startConnected(session.key);!why.isEmpty()) throw why;
            return Obj{{"stage","editing"},{"magic_draft",true}};
        }
        if (action=="review") {
            if (!privateDraft || !reviewable || sealed) throw QString("No active external draft.");
            for (const auto& s:sessions) if (s.pending) throw QString("Wait for pending tools.");
            if (!revision) throw QString("Make an edit before requesting review.");
            sealed=true;
            QTimer::singleShot(0,this,&AgentHub::reviewRequested);
            return Obj{{"stage","review_requested"},{"magic_draft",true}};
        }
        return Obj{{"stage",privateDraft?(sealed?"sealed":"editing"):"live"},{"magic_draft",privateDraft}};
    }
    auto require=[&](QString key) {
        if (!args.contains(key) || (args[key].isString() && args[key].toString().isEmpty())) throw "Missing "+key;
    };
    auto asset=[&](QString key) {
        require(key);
        for (int i=0;i<e.library.size();++i) if (!state.removedAssets.contains(i) && e.library.at(i).metadata.value("id")==args[key]) return i;
        throw QString("Unknown library asset.");
    };
    auto clip=[&](QString id) {
        for (const auto& c:state.clips) if (!id.isEmpty() && e.project.ids.value(c.id)==id) {
            if (state.locked(c.track)) throw QString("Track is locked.");
            return c.id;
        }
        throw QString("Unknown clip. Refresh get_project.");
    };
    auto project=[&]{return execute(session,"get_project",{});};
    auto at=qRound(args["time"].toDouble(playhead/state.rate)*state.rate);
    auto work=[&]{
        return Obj{{"active",workspace->active()},{"tabs",Arr::fromVariantList(workspace->tabs())},{"recent",Arr::fromStringList(workspace->recent())},
            {"folders",Arr::fromVariantList(e.folders())},{"theme",workspace->theme()},{"autosave",workspace->autosave()},
            {"list_view",workspace->listView()},{"simple_time",workspace->simpleTime()},{"play_from_skimmer",workspace->playFromSkimmer()},
            {"settings_page",workspace->settingsPage()},{"fcpxml_enabled",workspace->fcpxmlEnabled()},
            {"auto_check_updates",workspace->autoCheckUpdates()},{"version",workspace->updates()->currentVersion()},{"restricted",e.restricted()}};
    };
    if (name=="inspect_timeline") {
        Obj out;
        Arr layers;
        for (auto entry:e.layersAt(at,{})) {
            auto layer=entry.toMap();
            layer.remove("image");
            int id=layer.take("id").toInt();
            auto& key=e.project.ids[id];
            if (key.isEmpty()) key=Project::uuid();
            layer["clip_id"]=key;
            layers.append(Obj::fromVariantMap(layer));
        }
        out["layers"]=layers;
        if (args.contains("track")) out["gap"]=e.hasGap(laneOf(args["track"].toString(),state),at);
        if (args.contains("asset_id")) {
            int index=asset("asset_id");
            out["uses"]=e.usage(index,{});
            out["folder"]=e.folderFor(index);
        }
        if (args.contains("clip_id")) {
            require("clip_id");
            auto it=std::find_if(state.clips.begin(),state.clips.end(),[&](auto& c){return e.project.ids.value(c.id)==args["clip_id"].toString();});
            if (it==state.clips.end()) throw QString("Unknown clip ID.");
            out["strength"]=Obj::fromVariantMap(e.strengthKey(it->id,at));
        }
        return out;
    }
    if (name=="get_workspace") return work();
    if (name=="workspace_action") {
        int tab=args["tab"].toInt(workspace->active());
        if (tab<0 || tab>=workspace->tabs().size()) throw QString("Unknown tab.");
        if (action=="open" || action=="save_as") {
            auto path=localPath(args["path"].toString());
            if (action=="open") {
                if (!workspace->open(QUrl::fromLocalFile(path))) throw QString("Project could not be opened.");
            } else {
                if (!path.endsWith(".ghostcut",Qt::CaseInsensitive)) path+=".ghostcut";
                if (QFileInfo::exists(path) || !workspace->save(QUrl::fromLocalFile(path))) throw QString("Choose a new writable .ghostcut file.");
            }
        } else if (action=="new") workspace->newTab();
        else if (action=="select") workspace->select(tab);
        else if (action=="clear_recent") workspace->clearRecent();
        else if (action=="quit") QTimer::singleShot(0,workspace,&Workspace::quit);
        else workspace->closeTab(tab,action=="close_others");
        return Obj{{"active",workspace->active()},{"tabs",Arr::fromVariantList(workspace->tabs())}};
    }
    if (name=="set_preferences") {
        if (args.contains("settings_page")) workspace->setSettingsPage(args["settings_page"].toString());
        if (args.contains("theme")) workspace->setTheme(args["theme"].toString());
        if (args.contains("autosave")) workspace->setAutosave(args["autosave"].toBool());
        if (args.contains("list_view")) workspace->setListView(args["list_view"].toBool());
        if (args.contains("simple_time")) workspace->setSimpleTime(args["simple_time"].toBool());
        if (args.contains("play_from_skimmer")) workspace->setPlayFromSkimmer(args["play_from_skimmer"].toBool());
        if (args.contains("fcpxml_enabled")) workspace->setFcpxmlEnabled(args["fcpxml_enabled"].toBool());
        if (args.contains("auto_check_updates")) workspace->setAutoCheckUpdates(args["auto_check_updates"].toBool());
        return work();
    }
    if (name=="get_editor_view" || name=="set_editor_view" || name=="set_shortcut") {
        auto fields=args;
        if (args.contains("source_asset")) fields["assetIndex"]=asset("source_asset");
        if (name=="set_shortcut") {
            auto key=args["shortcut"].toString();
            if (!key.isEmpty() && key!="default") {
                auto normalized=QKeySequence::fromString(key,QKeySequence::PortableText).toString(QKeySequence::PortableText);
                if (normalized.isEmpty()) throw QString("Unrecognized keyboard shortcut.");
                fields["shortcut"]=normalized;
            }
        }
        QVariant result;
        if (!viewWindow || !QMetaObject::invokeMethod(viewWindow,"agentView",Qt::DirectConnection,Q_RETURN_ARG(QVariant,result),
                Q_ARG(QVariant,QVariant(name)),Q_ARG(QVariant,QVariant(fields.toVariantMap()))))
            throw QString("The editor window is unavailable.");
        if (result.metaType()==QMetaType::fromType<QJSValue>()) result=result.value<QJSValue>().toVariant();
        auto out=Obj::fromVariantMap(result.toMap());
        if (out.contains("error")) throw out["error"].toString();
        return out;
    }
    if (name=="select_clips") {
        std::vector<int> ids;
        for (auto v:args["clip_ids"].toArray()) ids.push_back(clip(v.toString()));
        e.timeline.select(-1);
        for (int id:ids) if (!state.selected.contains(id)) e.timeline.select(id,true,args["within_group"].toBool());
        emit e.changed();
        return project();
    }
    if (name=="track_action") {
        if (action=="close_all_gaps" && args["track"].toString()=="all") {
            if (!e.timeline.closeGaps(0,-1,true)) throw QString("No applicable track edit.");
            e.edit();
            return project();
        }
        int lane=laneOf(args["track"].toString(),state);
        if (state.locked(lane)) throw QString("Track is locked.");
        if (action=="duck") {
            if (lane>=0) throw QString("Select an audio track.");
            int under=args.contains("under")?laneOf(args["under"].toString(),state):0;
            if (under>0 || under==lane) throw QString("Choose a different audio track.");
            auto next=state;
            auto& t=next.tracks.at(lane);
            t.duckUnder=under?next.tracks.at(under).identity:0;
            t.duckDB=args["gain_db"].toDouble(t.duckDB);
            if (e.timeline.commit(std::move(next))) e.edit();
        } else {
            bool ok=action=="delete"?e.timeline.removeTrack(lane):e.timeline.closeGaps(lane,at,action=="close_all_gaps");
            if (!ok) throw QString("No applicable track edit.");
            e.edit();
        }
        return project();
    }
    if ((name=="selection_action" || name=="effect_section" || name=="timeline_gesture") && session.doc().selection!=state.selected)
        throw QString("Selection changed. Refresh get_project or select_clips.");
    if (name=="selection_action") {
        if (action=="paste") {
            if (e.paste(session.scoped?session.doc().clipboard:workspace->clipboard,at)<0) throw QString("No clips to paste at this time.");
        } else if (action=="ripple_head" || action=="ripple_tail") {
            if (e.ripple(at,action=="ripple_head")<0) throw QString("Cannot ripple trim at this time.");
        } else if (action=="even_out_levels") {
            e.evenOutLevels();
        } else {
            if (!e.selected()) throw QString("Select clips first.");
            if (action=="add_dissolve") {
                if (!e.canAddDissolve()) throw QString("Select clips next to a video edit to add a dissolve.");
                e.addDissolve(at);
            } else if (action=="group" || action=="ungroup" || action=="link" || action=="unlink") {
                bool ok=(action=="group" || action=="ungroup")?e.timeline.group(action=="group"):e.timeline.link(action=="link");
                if (!ok) throw QString("Selection cannot be grouped or linked this way.");
                e.edit(false);
            } else if (action=="cut" || action=="copy") {
                if (session.scoped) {
                    session.doc().clipboard=e.copy();
                    if (action=="cut" && !session.doc().clipboard.clips.empty()) e.action("Delete",0);
                } else workspace->copyClips(action=="cut");
            }
            else if (action=="load_lut") {
                auto path=localPath(args["path"].toString());
                if (!media::validCube(path)) throw QString("Invalid 3D LUT.");
                if (!e.effectOptions().value("copyGrade").toBool() && std::none_of(state.clips.begin(),state.clips.end(),[&](const auto& c) {
                    return state.selected.contains(c.id) && !state.locked(c.track) && c.track>0 && !c.solid && c.title.empty();
                })) throw QString("Select a video or image to grade.");
                e.loadLook(QUrl::fromLocalFile(path));
            } else {
                const QMap<QString,QString> modes{{"copy_properties","copy"},{"paste_properties","paste"},{"copy_grade","copyGrade"},
                    {"paste_grade","pasteGrade"},{"reset_properties","reset"},{"remove_effects","removeEffects"},{"remove_fades","removeFades"}};
                const auto mode=modes.value(action);
                if (mode=="copyGrade" || mode=="pasteGrade") {
                    if (!e.effectOptions().value(mode).toBool()) throw QString("Select eligible clips and copy a grade before pasting.");
                }
                if (mode=="paste" && !e.copiedProperties()) throw QString("Copy properties before pasting.");
                if (mode=="copy") {
                    std::set<int> sources;
                    for (const auto& c:state.clips) if (state.selected.contains(c.id)) sources.insert(c.link?c.link:c.id);
                    if (sources.size()!=1) throw QString("Copy properties from one source clip or linked pair.");
                }
                e.properties(mode);
            }
        }
        return project();
    }
    if (name=="effect_section") {
        if (!e.selected()) throw QString("Select clips first.");
        auto section=args["section"].toString();
        auto options=e.effectOptions();
        if (action=="paste" && !e.sectionCopies.contains(section)) throw QString("Copy this section before pasting.");
        if (action=="add" && !options.value(section).toBool()) throw QString("Effect already exists or is unavailable on this selection.");
        if (action=="copy" || action=="reset" || action=="remove") {
            bool hasEffect=std::any_of(state.clips.begin(),state.clips.end(),[&](const auto& c) {
                return state.selected.contains(c.id) && !state.locked(c.track) && typeset::unpack(c.effects).contains(section);
            });
            if (!hasEffect) throw QString("The selected clips do not contain this effect.");
        }
        e.effectAction(section,action);
        return project();
    }
    if (name=="timeline_gesture") {
        auto edge=args["edge"].toString();
        auto id=clip(args["clip_id"].toString());
        int delta=qRound(args["delta"].toDouble()*state.rate),lane=args["track_delta"].toInt();
        auto kind=edge=="left"?gc::Edit::Left:edge=="right"?gc::Edit::Right:gc::Edit::Move;
        int tolerance=qRound(args["snap_seconds"].toDouble()*state.rate),gate=args["insert"].toBool()?0:-1;
        auto next=e.timeline.proposal(id,kind,delta,lane,tolerance,gate,args["sticky"].toBool(),playhead);
        if (args["preview"].toBool()) {
            Arr clips;
            for (const auto& c:next.clips) clips.append(Obj{{"clip_id",e.project.ids.value(c.id)},{"start",c.start/state.rate},
                {"duration",c.length/state.rate},{"track",(c.track>0?"V":"A")+QString::number(std::abs(c.track))}});
            return Obj{{"clips",clips}};
        }
        if (!e.timeline.commit(std::move(next))) throw QString("No applicable timeline change.");
        if (kind!=gc::Edit::Move) e.checkStabilizedRanges(true);
        e.edit();
        return project();
    }
    if (name=="media_action") {
        auto dir=args["folder"].toString();
        if (action=="browse") return Arr::fromVariantList(e.contents(dir,args["query"].toString()));
        if (action=="keep_sequence") {e.acceptMatchPrompt();return project();}
        if (!dir.isEmpty() && !e.folders().contains(dir)) throw QString("Unknown project media folder.");
        if (action=="reload" || action=="relink_folder") {
            require("folder");
            if (action=="reload") e.reloadFolder(dir);
            else {
                auto path=localPath(args["path"].toString());
                if (!QFileInfo(path).isDir()) throw QString("Folder unavailable.");
                e.locateFolder(dir,QUrl::fromLocalFile(path));
            }
        } else if (action=="remove") {
            if (e.importing()) throw QString("Wait for the import to finish.");
            int index=dir.isEmpty()?asset("asset_id"):-1;
            for (const auto& c:state.clips) if (state.locked(c.track) && (c.asset==index ||
                    (!dir.isEmpty() && e.library.at(c.asset).path.startsWith(dir+"/"))))
                throw QString("Unlock tracks referencing this media first.");
            e.removeMedia(index,dir);
        } else {
            auto i=asset("asset_id");
            if (action=="match") {e.match(i);e.acceptMatchPrompt();}
            else if (action=="relink") {
                auto path=localPath(args["path"].toString());
                if (!QFileInfo(path).isFile()) throw QString("File unavailable.");
                e.locate(i,QUrl::fromLocalFile(path));
                return Obj{{"status","validating"},{"asset_id",args["asset_id"]}};
            } else {
                int lane=args.contains("track")?std::abs(laneOf(args["track"].toString(),state)):1;
                int gate=args["insert"].toBool()?0:-1;
                if (action=="preview_placement") return Arr::fromVariantList(e.dropPreview(i,at,lane,0,gate));
                if (!e.add(i,at,lane,0,gate)) throw QString("Placement failed.");
            }
        }
        return project();
    }
    if (name=="job_action") {
        if (action=="cancel_export" && e.exporting()) e.cancelExport();
        else if (action=="cancel_speech" && e.transcribing()) e.cancelSpeech();
        else if (action=="cancel_separation" && e.analysis()["kind"]=="audio") e.cancelAnalysis();
        else if (action=="retry_separation") e.retryAnalysis();
        else if (action=="export_fcpxml") {
            auto path=localPath(args["path"].toString());
            if (!path.endsWith(".fcpxml",Qt::CaseInsensitive) || QFileInfo::exists(path) || e.exporting())
                throw QString("Choose a new .fcpxml file.");
            e.exportTo(QUrl::fromLocalFile(path),args["range_only"].toBool(),{{"format","fcpxml"}});
            if (!QFileInfo::exists(path)) throw QString("FCPXML export failed.");
            return Obj{{"file",path}};
        } else throw QString("No matching active job.");
        return Obj{{"analysis",Obj::fromVariantMap(e.analysis())},{"exporting",e.exporting()},{"transcribing",e.transcribing()}};
    }
    throw QString("Unknown editor control.");
}
