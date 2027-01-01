#include "AgentTask.h"
#include "AgentHub.h"
#include "Workspace.h"
#include "Typeset.h"
#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QtConcurrentRun>
#include <QUuid>

namespace {
using Obj=QJsonObject;
using Arr=QJsonArray;
QString safeBase(QString base) {
    base=base.trimmed().left(128);
    if (base.isEmpty() || base=="." || base==".." || base.contains(QRegularExpression(R"([<>:"/\\|?*\x00-\x1f])"))
        || base.contains(QRegularExpression(R"(^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\.|$))",QRegularExpression::CaseInsensitiveOption)))
        throw QString("Use a file name without a directory or reserved characters.");
    return base;
}
QString nextPath(QString dir,QString base,QString suffix,const QSet<QString>& reserved={}) {
    for (int i=1;i<10000;++i) {
        auto path=QDir(dir).filePath(base+(i==1?QString():" "+QString::number(i))+"."+suffix);
        if (!reserved.contains(path.toCaseFolded()) && !QFileInfo::exists(path) && !QFileInfo(path).isSymLink()) return path;
    }
    throw QString("Choose another file name.");
}
QString projectPath(Workspace* w,Editor* e) {return w->tabs().value(w->indexOf(e)).toMap()["path"].toString();}
bool validWeb(const QUrl& url) {
    return url.isValid() && url.scheme()=="https" && !url.host().isEmpty() && url.userInfo().isEmpty()
        && url.port(443)==443 && !url.hasFragment();
}
}

AgentTask::AgentTask(AgentHub* h,QLocalSocket* s,QJsonValue key,QString tool,Obj arguments)
    :QObject(s),hub(h),socket(s),editor(h->target(h->sessions[s])),id(key),name(tool),args(arguments),
      revision(editor->documentRevision) {
    connect(&timer,&QTimer::timeout,this,&AgentTask::tick);
}
AgentTask::~AgentTask() {*stop=true;releaseFrame();}
void AgentTask::releaseFrame() {
    if (readingFrame && editor && --editor->frameReaders==0 && editor->suspended) editor->rebuild();
    readingFrame=false;
}
void AgentTask::cancel() {
    if (*stop) return;
    if (editor && step==Speech) editor->cancelSpeech();
    if (editor && step==Import) {
        // Keep the in-flight probe at the head until its finished signal dequeues it.
        auto& queue=editor->pending;
        for (int i=int(queue.size())-1;i>0;--i) if (editor->agentImports.remove(queue.at(i))) {
            editor->importBins.remove(queue.at(i));
            queue.removeAt(i);
        }
        if (!queue.empty() && editor->agentImports.contains(queue.head())) editor->probeJob.kill();
    }
    finish({},"Agent edits stopped for this project.");
    if (reply) reply->abort();
}
bool AgentTask::handles(QString name) {
    static const QSet<QString> tools{"import_media","download_media","get_frame","look_at_media",
        "analyze_media","auto_edit","search_media","set_captions","export","get_transcript"};
    return tools.contains(name);
}
void AgentTask::start() {
    if (name=="get_frame") {
        readingFrame=true;
        if (++editor->frameReaders==1 && editor->suspended) editor->rebuild();
    }
    elapsed.start();
    timer.start(50);
    QTimer::singleShot(0,this,&AgentTask::tick);
}
void AgentTask::finish(QJsonValue value,QString error,Arr content) {
    if (stop->exchange(true)) return;
    timer.stop();
    releaseFrame();
    if (hub->approval==this) {
        hub->approval=nullptr;
        emit hub->downloadClosed();
    }
    if (hub->sessions.contains(socket)) {
        if (content.isEmpty()) {
            auto doc=value.isArray()?QJsonDocument(value.toArray()):QJsonDocument(value.toObject());
            content.append(Obj{{"type","text"},{"text",error.isEmpty()?QString::fromUtf8(doc.toJson(QJsonDocument::Compact)):error}});
        }
        Obj response{{"jsonrpc","2.0"},{"id",id},{"result",Obj{{"isError",!error.isEmpty()},{"content",content}}}};
        hub->finishCall(hub->sessions[socket],error.isEmpty());
        socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact)+"\n");
    }
    deleteLater();
}
void AgentTask::tick() {
    if (*stop) return;
    try {
        if (!hub->sessions.contains(socket) || !editor || hub->workspace->document(hub->sessions[socket].target)!=editor)
            throw QString("Project changed. Call get_project again.");
        if (step!=Import && step!=Export && revision!=editor->documentRevision)
            throw QString("Project changed during the request. Refresh get_project.");
        if (elapsed.elapsed()>300000) throw QString("The request timed out. Check the editor before retrying.");
        run();
    } catch (const QString& error) {finish({},error);}
}
void AgentTask::launch(QMap<int,Asset> assets) {
    step=Worker;
    future=QtConcurrent::run(agentmedia::run,name,args,std::move(assets),stop);
}
void AgentTask::run() {
    auto& e=*editor;
    if (step==Worker) {
        if (!future.isFinished()) return;
        auto result=future.result();
        if (!result.error.isEmpty()) throw result.error;
        bool changed=false;
        for (auto it=result.analysis.begin();it!=result.analysis.end();++it) {
            auto visual=name=="search_media"?it.value():it->value("visual").toObject();
            if (!visual.isEmpty() && it.key()<e.library.size() && e.library.at(it.key()).visuals!=visual) {
                e.library[it.key()].visuals=visual;
                changed=true;
            }
        }
        if (changed) emit e.assetsChanged();
        if (name=="search_media") finish(hub->execute(hub->sessions[socket],name,args));
        else if (name=="auto_edit") assemble(result.analysis);
        else finish(result.value,{},result.content);
        return;
    }
    if (step==Import) {if (!e.importing()) importResult();return;}
    if (step==Speech) {if (!e.transcribing()) applyCaptions();return;}
    if (step==Export) {
        if (e.exportInfo["file"]!=output["file"]) throw QString("Export replaced. Check export_status.");
        if (e.exporting() && elapsed.elapsed()<240000) return;
        if (e.exportInfo["status"]=="failed") throw QString("Export failed. Check the destination and source media.");
        finish(e.exportInfo);return;
    }
    if (name=="download_media") {download();return;}
    if (name=="import_media") {importFiles();return;}
    if (name=="export") {beginExport();return;}
    if (name=="set_captions" || name=="get_transcript") {beginSpeech();return;}
    if (name=="get_frame") {
        if (!e.duration()) throw QString("Timeline empty.");
        if (e.preparing()) {step=Preview;return;}
        if (e.preview().isEmpty()) throw QString("Timeline preview unavailable.");
        int frame=qBound(0,qRound(args["time"].toDouble(hub->frameFor(editor)/e.fps())*e.fps()),e.duration()-1);
        args["time"]=frame/e.fps();
        Asset a;a.path=e.preview().toLocalFile();a.video=true;
        launch({{0,a}});return;
    }
    if (name=="search_media") {
        QMap<int,Asset> sources;
#ifdef GC_VISION_READY
        if (!args["shows"].toString().trimmed().isEmpty()) {
            for (int i=0;i<e.library.size() && sources.size()<24;++i) {
                const auto& a=e.library.at(i);
                if (a.video && !a.missing && !a.generated && !e.timeline.state().removedAssets.contains(i)
                    && a.visuals.isEmpty()) sources.insert(i,a);
            }
        }
#endif
        if (sources.empty()) finish(hub->execute(hub->sessions[socket],name,args));
        else launch(sources);
        return;
    }
    bool automatic=name=="auto_edit";
    if (automatic && (e.transcribing() || e.importing() || e.exporting() || e.analysis()["count"].toInt()))
        throw QString("Wait for pending media jobs before auto editing.");
    const auto& state=e.timeline.state();
    if (automatic) {
        recipe=LocalRecipe::parse(args["prompt"].toString(),e.library,state);
        if (recipe.adjust) {
            auto next=state;
            recipe.format(next);
            for (auto& c:next.clips) {
                if (recipe.selected && !state.selected.contains(c.id)) continue;
                if (!recipe.sources.empty() && !recipe.sources.contains(c.asset)) continue;
                if (state.locked(c.track) && !recipe.look.isEmpty()) throw QString("Unlock the target tracks first.");
                recipe.grade(c);
            }
            if (next==state) throw QString("No matching clips or frame changes.");
            commit(std::move(next),hub->frameFor(editor),1);
            finish(hub->execute(hub->sessions[socket],"get_project",{}));
            return;
        }
    }
    if (automatic) for (const auto& [lane,t]:state.tracks) if (t.locked)
        throw QString("Unlock all tracks before replacing the timeline.");
    QMap<int,Asset> assets;
    bool audio=false;
    for (int i=0;i<e.library.size();++i) {
        const auto& a=e.library.at(i);
        if (a.generated || a.missing || state.removedAssets.contains(i)) continue;
        if (!automatic && a.metadata["id"]!=args["asset_id"]) continue;
        if (automatic && !recipe.sources.isEmpty() && !recipe.sources.contains(i)) continue;
        if (automatic && !a.video && (audio || recipe.noMusic)) continue;
        if (!a.video) audio=true;
        assets.insert(i,a);
    }
    if (assets.empty()) throw QString("No matching media. Check list_media or relink the source.");
    if (automatic) {
        int count=0;
        for (auto& a:std::as_const(assets)) if (a.video) ++count;
        if (!count) throw QString("Choose at least one video or photo.");
        args["visual_filter"]=!recipe.subjects.empty();
        int shots=recipe.shots?recipe.shots:count;
        args["moment_length"]=recipe.seconds?qMax(.1,recipe.seconds/shots):recipe.shotSeconds;
    }
    launch(assets);
}
void AgentTask::commit(gc::State next,int at,int track) {
    auto& e=*editor;
    if (next==e.timeline.state()) return;
    const bool changesSelection=next.selected!=e.timeline.state().selected;
    if (!e.timeline.commit(std::move(next))) throw QString("Invalid timeline. No changes applied.");
    e.edit();
    auto& s=hub->sessions[socket];
    if (changesSelection) s.doc().selection=e.timeline.state().selected;
    s.doc().seen=editor->documentRevision;s.doc().undos=qMin(100,s.doc().undos+1);s.doc().redos=0;
    hub->point(s,at,track);
}
void AgentTask::importFiles() {
    auto& e=*editor;
    if (e.importing()) throw QString("Wait for the current import.");
    if (name=="import_media") for (auto entry:args["paths"].toArray()) {
        auto path=QDir::fromNativeSeparators(entry.toString());
        if (path.startsWith("~/")) path=QDir::homePath()+path.mid(1);
        if (!QDir::isAbsolutePath(path) || path.startsWith("//") || path.startsWith(":"))
            throw QString("Specify absolute local media paths.");
        QFileInfo f(path);
        if (f.isDir() && !f.isRoot()) folders.append(f.canonicalFilePath());
        else if (f.isFile()) files.append(f.canonicalFilePath());
        else throw QString("Each path must be a local file or media folder.");
    }
    step=Import;
    for (auto& dir:folders) e.importFolder(QUrl::fromLocalFile(dir));
    QList<QUrl> urls;
    for (auto& path:files) urls.append(QUrl::fromLocalFile(path));
    e.importFiles(urls);
    for (auto& path:e.pending) {
        e.agentImports.insert(path);
        if (!files.contains(path)) files.append(path);
    }
    if (!e.importing()) importResult();
}
void AgentTask::importResult() {
    auto& e=*editor;
    auto& s=hub->sessions[socket];
    auto media=hub->execute(s,"list_media",{}).toArray();
    QSet<QString> matching;
    for (auto& a:e.library) {
        if (files.contains(a.path)) matching.insert(a.metadata["id"].toString());
        else for (auto& dir:folders) if (a.path.startsWith(dir+"/")) matching.insert(a.metadata["id"].toString());
    }
    Arr imported;
    for (auto entry:media) if (matching.contains(entry.toObject()["id"].toString())) imported.append(entry);
    if (name=="download_media") {
        if (imported.empty()) throw QString("Cannot import the downloaded audio.");
        Obj item=imported.first().toObject();item["saved_to"]=files.first();
        finish(Obj{{"added",item}});return;
    }
    finish(Obj{{"imported",imported},{"failed",qMax(0,int(files.size()-imported.size()))}});
}
void AgentTask::beginExport() {
    auto& e=*editor;
    if (e.exporting() || !e.duration()) throw QString("The timeline is empty or already exporting.");
    bool wav=args["format"]=="audio",range=args["range_only"].toBool();
    if (range && e.rangeIn()<0 && e.rangeOut()<0) throw QString("Set the playback range first.");
    if (wav && std::none_of(e.timeline.state().clips.begin(),e.timeline.state().clips.end(),[](auto& c){return c.track<0;}))
        throw QString("No sound on the timeline.");
    auto path=projectPath(hub->workspace,editor);
    auto dir=path.isEmpty()?QStandardPaths::writableLocation(QStandardPaths::MoviesLocation):QFileInfo(path).absolutePath();
    if (dir.isEmpty() || !QDir().mkpath(dir)) throw QString("Cannot create the export folder.");
    auto base=safeBase(args["name"].toString(path.isEmpty()?"Untitled":QFileInfo(path).completeBaseName()));
    QSet<QString> reserved;
    for (const auto& tab:hub->workspace->tabs()) {
        auto* other=hub->workspace->document(tab.toMap()["project_id"].toString());
        if (other && other->exporting()) reserved.insert(other->exportInfo["file"].toString().toCaseFolded());
    }
    auto file=nextPath(dir,base,wav?"wav":"mp4",reserved);
    QVariantMap options{{"format",wav?"wav":"mp4"},{"height",args["height"].toInt()},{"shape",args["shape"].toString()},
        {"audio",args["include_audio"].toBool(true)},{"codec",args["codec"]=="hevc"?"HEVC":"H264"},
        {"hardware",args["hardware"].toBool()},{"quality",args["quality"]=="web"?"Web":"High"},{"x",args["reframe_x"].toDouble(.5)},{"y",args["reframe_y"].toDouble(.5)}};
    if (args.contains("loudness")) options["loudness"]=qRound(args["loudness"].toDouble());
    QString error;
    auto connection=connect(&e,&Editor::problem,this,[&](QString reason){error=reason;});
    e.exportTo(QUrl::fromLocalFile(file),range,options);
    disconnect(connection);
    if (!e.exporting()) throw error.isEmpty()?QString("Could not start export. Check the timeline and destination."):error;
    auto& activity=hub->activity[e.documentId];
    activity.exportFile=file;
    activity.exportSerial=e.exportSerial;
    activity.exportAgent=hub->sessions[socket].name;
    hub->activityTimer.start();
    emit hub->changed();
    output={{"file",file},{"status","started"}};
    if (args["wait"].toBool()) step=Export;
    else finish(output);
}

void AgentTask::approve(bool allowed) {
    approved=allowed;declined=!allowed;
}
void AgentTask::receive() {
    if (*stop || !reply || !temp) return;
    auto chunk=reply->readAll();
    if (chunk.size()+temp->size()>100*1024*1024 || temp->write(chunk)!=chunk.size()) {
        finish({},"Audio exceeds 100 MB or the temporary file cannot be written.");
        reply->abort();
    }
}
void AgentTask::download() {
    const QUrl url(args["url"].toString(),QUrl::StrictMode);
    const QUrl page(args["source_page"].toString(),QUrl::StrictMode);
    if (step==Begin) {
        if (!validWeb(url) || !validWeb(page) || args["licence"].toString().trimmed().isEmpty())
            throw QString("Supply HTTPS audio and source links plus licence information.");
        if (hub->approval) throw QString("Another download is awaiting approval.");
        safeBase(args["name"].toString("Audio"));
        hub->approval=this;step=Approval;
        emit hub->downloadRequested(hub->sessions[socket].name,url.toString(QUrl::RemoveQuery),
            page.toString(QUrl::RemoveQuery),args["licence"].toString());
        return;
    }
    if (step==Approval) {
        if (declined) throw QString("Download declined.");
        if (!approved) return;
        hub->approval=nullptr;emit hub->downloadClosed();
        auto project=projectPath(hub->workspace,editor);
        auto dir=(project.isEmpty()?hub->folder:QFileInfo(project).absolutePath())+"/Downloaded Music";
        if (!QDir().mkpath(dir)) throw QString("Music folder unavailable.");
        temp=new QTemporaryFile(dir+"/.audio-XXXXXX",this);
        if (!temp->open()) throw QString("Cannot write temporary music file.");
        auto* manager=new QNetworkAccessManager(this);
        QNetworkRequest request(url);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,QNetworkRequest::ManualRedirectPolicy);
        request.setTransferTimeout(30000);
        reply=manager->get(request);
        reply->setReadBufferSize(256*1024);
        connect(reply,&QNetworkReply::readyRead,this,&AgentTask::receive);
        step=Download;
        return;
    }
    if (!reply->isFinished()) return;
    if (!probe) {
        receive();
        if (*stop) return;
        if (reply->error()!=QNetworkReply::NoError || reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt()!=200
            || !temp->size() || !temp->flush()) throw QString("Download failed. Use a direct HTTPS audio link.");
        temp->close();
        probe=new QProcess(this);
        probe->start(media::tool("ffprobe"),{"-v","error","-protocol_whitelist","file","-format_whitelist","mp3,mov,wav",
            "-show_streams","-show_format","-of","json",temp->fileName()});
        return;
    }
    if (probe->state()!=QProcess::NotRunning) return;
    auto data=probe->readAllStandardOutput();
    auto a=media::probe(temp->fileName(),data);
    if (probe->exitCode() || !a.audio || a.video || !a.frames) throw QString("Expected playable audio without video.");
    auto format=QJsonDocument::fromJson(data).object()["format"].toObject()["format_name"].toString().section(',',0,0);
    if (format=="mov") format="m4a";
    if (!QStringList{"mp3","m4a","wav"}.contains(format)) throw QString("Use MP3, M4A or WAV audio.");
    auto dir=QFileInfo(temp->fileName()).absolutePath();
    auto dest=nextPath(dir,safeBase(args["name"].toString("Audio")),format);
    if (!temp->rename(dest)) throw QString("Cannot save downloaded audio.");
    Obj provenance{{"source_page",page.toString(QUrl::RemoveQuery)},{"licence",args["licence"]},
        {"url",url.toString(QUrl::RemoveQuery)}};
    QFile note(dest+".source.json");
    if (!note.open(QIODevice::WriteOnly|QIODevice::NewOnly)) throw QString("Cannot save licence.");
    auto bytes=QJsonDocument(provenance).toJson();
    if (note.write(bytes)!=bytes.size() || !note.flush()) {note.remove();throw QString("Cannot write licence.");}
    temp->setAutoRemove(false);
    files.append(dest);
    importFiles();
}

QJsonValue AgentTask::captions(Editor& e) {
    const auto& state=e.timeline.state();
    if (state.captionTrack.empty()) return QJsonValue::Null;
    auto style=typeset::captionStyle(state);
    Arr ids,rows;
    for (const auto& c:state.clips) if (c.captioned) {
        auto& key=e.project.ids[c.id];
        if (key.isEmpty()) key=Project::uuid();
        ids.append(key);
    }
    auto blocks=e.captions();
    for (auto v:blocks) {
        auto b=v.toMap();
        rows.append(Obj{{"start",b["start"].toDouble()/state.rate},{"end",b["end"].toDouble()/state.rate},
                        {"text",b["text"].toString()}});
        if (rows.size()==60) break;
    }
    auto hex=[](Obj rgb) {
        return QColor::fromRgbF(rgb["r"].toDouble(),rgb["g"].toDouble(),rgb["b"].toDouble()).name();
    };
    Obj out{{"clip_ids",ids},{"captions",rows},{"count",blocks.size()},{"hidden",e.captionTrack()["hidden"].toBool()},
        {"size",style["size"]},{"position",style["y"]},{"highlight",style["highlight"]},{"color",hex(style["textColor"].toObject())},
        {"highlight_color",hex(style["highlightColor"].toObject())},{"outline",style["outline"]},
        {"outline_color",hex(style["outlineColor"].toObject())}};
    for (auto key:{"tracking","bold","align","x","reveal"}) if (style.contains(key)) out[key]=style[key];
    if (!style["fontName"].toString().isEmpty()) out["font"]=style["fontName"];
    if (style.contains("shadow")) {
        auto shadow=style["shadow"].toObject();
        shadow["color"]=hex(shadow["color"].toObject());
        out["shadow"]=shadow;
    }
    return out;
}

void AgentTask::beginSpeech() {
    auto& e=*editor;
    if (e.transcribing()) throw QString("Speech recognition is busy.");
    const auto& state=e.timeline.state();
    std::set<int> sources;
    if (name=="get_transcript") {
        for (int i=0;i<e.library.size();++i) {
            const auto& a=e.library.at(i);
            if (a.generated || state.removedAssets.contains(i) || a.metadata["id"]!=args["asset_id"]) continue;
            if (a.missing) throw QString("Relink the missing audio first.");
            if (!a.audio) {
                finish(Obj{{"asset_id",args["asset_id"]},{"status","no_sound"},{"note","This asset has no sound."}});
                return;
            }
            sources.insert(i);
        }
        if (sources.empty()) throw QString("No matching media with sound.");
    } else {
        bool remove=args["remove"].toBool();
        auto ids=args["clip_ids"].toArray();
        for (auto id:ids) {
            auto it=std::find_if(state.clips.begin(),state.clips.end(),[&](const auto& c){
                return !id.toString().isEmpty() && e.project.ids[c.id]==id.toString();
            });
            if (it==state.clips.end()) throw QString("Unknown clip ID.");
            auto audio=std::find_if(state.clips.begin(),state.clips.end(),[&](const auto& c){
                return c.track<0 && (c.id==it->id || (it->link && c.link==it->link));
            });
            if (audio==state.clips.end()) throw QString("Clip has no linked sound.");
            targets.insert(audio->id);
        }
        if (ids.empty() && remove) {
            for (const auto& c:state.clips) if (c.captioned) targets.insert(c.id);
        } else if (ids.empty() && state.captionTrack.empty()) {
            for (const auto& c:state.clips) if (c.track<0 && e.library.at(c.asset).video) targets.insert(c.id);
            if (targets.empty()) for (const auto& c:state.clips) if (c.track<0) targets.insert(c.id);
            if (targets.empty()) throw QString("Add audio to the timeline first.");
        }
        for (const auto& c:state.clips) if (targets.contains(c.id)) {
            if (state.locked(c.track)) throw QString("Unlock the sound track first.");
            if (remove) continue;
            if (e.library.at(c.asset).missing) throw QString("Relink the missing audio first.");
            sources.insert(c.asset);
        }
    }
    for (int i:sources) if (!e.loadTranscript(i)) e.speechQueue.enqueue(i);
    if (e.speechQueue.empty()) {applyCaptions();return;}
    step=Speech;
    e.nextSpeech();
}

void AgentTask::applyCaptions() {
    auto& e=*editor;
    if (name=="get_transcript") {
        finish(hub->execute(hub->sessions[socket],name,args));
        return;
    }
    auto next=e.timeline.state();
    bool remove=args["remove"].toBool();
    for (auto& c:next.clips) if (targets.contains(c.id)) {
        if (!remove && e.library.at(c.asset).words.empty()) throw QString("No transcript available. Check the speech job.");
        c.captioned=!remove;
    }
    if (!remove) {
        auto changes=AgentHub::textPatch(args,true);
        auto track=typeset::unpack(next.captionTrack);
        track["style"]=typeset::patch(typeset::captionStyle(next),changes);
        track["hidden"]=args["hidden"].toBool(track.value("hidden").toBool());
        next.captionTrack=typeset::pack(track);
        if (args.contains("edit")) {
            const auto blocks=typeset::blocks(next,e.library);
            for (auto edit:args["edit"].toArray()) {
                auto item=edit.toObject();
                auto at=qRound(item["at"].toDouble()*next.rate);
                QVariantMap match;
                int distance=qRound(.5*next.rate)+1;
                for (auto v:blocks) {
                    auto block=v.toMap();
                    int d=std::max({0,block["start"].toInt()-at,at-block["end"].toInt()+1});
                    if (d<distance) {distance=d;match=block;}
                }
                if (match.empty()) throw QString("No caption near the requested time.");
                typeset::fixCaption(next,match,item["text"].toString());
            }
        }
    }
    commit(std::move(next),0,-1);
    finish(Obj{{"captions",captions(e)}});
}

void AgentTask::assemble(const QMap<int,Obj>& results) {
    auto& e=*editor;
    if (e.importing() || e.exporting() || e.transcribing() || e.analysis()["count"].toInt())
        throw QString("Media jobs changed during auto edit. Try again after they finish.");
    gc::Timeline draft=e.timeline;
    auto reset=draft.state();
    recipe.format(reset);
    reset.clips.clear();
    reset.selected.clear();
    reset.markers.clear();
    reset.inPoint=reset.outPoint=-1;
    reset.captionTrack.clear();
    reset.captionFixes.clear();
    draft.commit(reset);
    const double rate=reset.rate;
    int song=-1;
    for (auto it=results.begin();it!=results.end();++it)
        if (!e.library.at(it.key()).video && it->value("beat_length").toDouble()>0) {song=it.key();break;}
    const auto rhythm=results.value(song);
    const double beat=rhythm["beat_length"].toDouble(),phase=rhythm["first_beat"].toDouble();
    int pos=0;
    QString title=recipe.title.isEmpty()?QFileInfo(projectPath(hub->workspace,editor)).completeBaseName():recipe.title;
    auto add=[&](int index,int start,int length,int offset,bool video,bool audio) {
        auto next=draft.placement(index,video,audio,length,start,1,-1);
        if (next.clips.size()!=draft.state().clips.size()+video+audio) throw QString("Cannot assemble clips.");
        const auto& a=e.library.at(index);
        for (auto& c:next.clips) if (next.selected.contains(c.id)) {
            c.in=offset;
            recipe.grade(c);
            c.sourceLength=a.still?qRound(604800*rate):a.frames;
        }
        if (!draft.commit(std::move(next))) throw QString("Invalid clip range.");
    };
    // Take one shot per source first. If more shots were requested, use the
    // next best non-overlapping windows from each file before reusing footage.
    struct Shot {int index,center,capacity,length;};
    QList<Shot> shots;
    int target=qRound(rate*recipe.seconds);
    for (int rank=0;rank<(recipe.shots?8:1);++rank) {
        for (auto it=results.begin();it!=results.end();++it) {
            if (recipe.shots && shots.size()>=recipe.shots) break;
            const auto& a=e.library.at(it.key());
            auto best=it->value("best_moments").toArray();
            if (!a.video || rank>=best.size()) continue;
            auto moment=best.at(rank).toObject();
            double center=(moment["start"].toDouble()+moment["end"].toDouble())/2;
            if (!recipe.subjects.empty()) {
                auto times=agentmedia::matches(it->value("visual").toObject(),recipe.subjects);
                if (rank>=times.size()) continue;
                center=times.at(rank).toDouble();
            }
            int length=qRound(rate*args["moment_length"].toDouble());
            int capacity=a.still?qRound(rate*3600):a.frames;
            if (rank>0) capacity=qMin(capacity,length);
            shots.append({it.key(),qRound(rate*center),capacity,qMin(capacity,length)});
        }
    }
    if (target>0) {
        // Redistribute short clips' unused share over longer matching sources.
        QList<int> order;
        for (int i=0;i<shots.size();++i) order.append(i);
        std::stable_sort(order.begin(),order.end(),[&](int a,int b){return shots[a].capacity<shots[b].capacity;});
        int remaining=target;
        for (int i=0;i<order.size();++i) {
            auto& shot=shots[order[i]];
            shot.length=qMin(shot.capacity,qRound(double(remaining)/(order.size()-i)));
            remaining-=shot.length;
        }
    }
    for (const auto& shot:shots) {
        const auto& a=e.library.at(shot.index);
        int length=shot.length;
        if (length<=0) continue;
        if (song>=0 && !target) {
            int n=int(std::floor(((pos+length)/rate-phase)/beat+1e-7));
            int aligned=qRound((phase+n*beat)*rate)-pos;
            if (aligned>length/2 && aligned<=length) length=aligned;
        }
        int offset=a.still?0:qBound(0,shot.center-length/2,a.frames-length);
        add(shot.index,pos,length,offset,true,song<0 && a.audio);
        if (title.isEmpty()) title=QFileInfo(a.path).completeBaseName();
        pos+=length;
    }
    if (!pos) throw QString("No matching visual footage. Try a different subject or import video or photos.");
    if (song>=0) add(song,0,qMin(pos,e.library.at(song).frames),0,false,true);
    if (recipe.noTitle) {
        auto next=draft.state();
        next.selected.clear();
        commit(std::move(next),0,1);
        finish(hub->execute(hub->sessions[socket],"get_project",{}));
        return;
    }
    int index=0;
    while (index<e.library.size() && (!e.library.at(index).generated || e.library.at(index).name=="Solid")) ++index;
    auto next=draft.placement(index,true,false,qMin(pos,qRound(rate*2)),0,2,-1);
    if (next.clips.size()!=draft.state().clips.size()+1) throw QString("Cannot place the title.");
    auto& text=next.clips.back();
    text.title=typeset::pack(typeset::patch(typeset::title(),{{"string",title}}));
    text.sourceLength=qRound(604800*rate);
    next.selected.clear();
    if (!draft.commit(std::move(next))) throw QString("Cannot complete auto edit.");
    bool created=index==e.library.size();
    if (created) {
        Asset a;a.generated=a.video=true;a.name="Text";a.frames=qRound(rate*5);
        e.library.append(a);
    }
    commit(draft.state(),0,1);
    if (created) emit e.assetsChanged();
    finish(hub->execute(hub->sessions[socket],"get_project",{}));
}
