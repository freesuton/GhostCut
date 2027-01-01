#include "Typeset.h"
#include "TransformIO.h"
#include "Editor.h"
#include <QFileInfo>
#include <QDir>
#include <QUuid>
#include <cmath>

Editor::Editor() {
    connect(this,&Editor::changed,this,&Editor::analysisChanged);
    analysisTimer.setSingleShot(true);
    connect(&analysisTimer,&QTimer::timeout,this,&Editor::runAnalysis);
#ifdef Q_OS_WIN
    previewEncoders={"nvenc","qsv","amf"};
#endif
    previewEncoders.append(QString()); // CPU is always the last attempt.
    exportJob.setWorkingDirectory(cache.path());
    debounce.setSingleShot(true);
    connect(&debounce,&QTimer::timeout,this,&Editor::prepare);
    connect(&exportJob,&QProcess::finished,this,[this](int code,QProcess::ExitStatus result){
        finishExport(!code && result==QProcess::NormalExit);
    });
    connect(&exportJob,&QProcess::readyReadStandardOutput,this,[this]{
        while (exportJob.canReadLine()) {
            auto line = exportJob.readLine();
            if (line.startsWith("frame=")) {
                auto frame=line.mid(6).trimmed();
                if (batch && batch->index<batch->parts.size()) {
                    const auto& part=batch->parts.at(batch->index);
                    exportInfo["progress"]=.7*(part.begin+frame.toDouble())/batch->parts.last().end;
                    notify(QString("Rendering · %1/%2").arg(batch->index+1).arg(batch->parts.size()));
                } else {
                    const auto fraction=std::clamp(frame.toDouble()/qMax(1,exportFrames),0.,1.);
                    exportInfo["progress"]=batch?.7+.3*fraction:fraction;
                    notify("Exporting · frame "+QString::fromLatin1(frame));
                }
            }
        }
    });
    for (QProcess* p : {&probeJob,&exportJob}) {
        connect(p,&QProcess::errorOccurred,this,[this,p](QProcess::ProcessError error){
            if (error!=QProcess::FailedToStart) return;
            if (p==&probeJob) {pending.clear();importBins.clear();agentImports.clear();}
            if (p==&exportJob) finishExport(false);
            notify("Cannot start "+QFileInfo(p->program()).fileName()+" · check installation");
        });
    }
    connect(&probeJob,&QProcess::finished,this,[this](int code,QProcess::ExitStatus result){
        const auto path=pending.dequeue();
        const auto targetBin=importBins.take(path);
        const bool offerMatch=!agentImports.remove(path);
        auto a=media::probe(path,probeJob.readAllStandardOutput());
        const auto error=probeJob.readAllStandardError();
        if (code || result!=QProcess::NormalExit || !a.frames || !(a.video || a.audio)) {
            notify("Unsupported media · "+a.name+" "+QString::fromUtf8(error).right(100));
        } else {
            const int index=int(library.size());
            a.metadata["id"]=Project::uuid();
            a.frames=std::max(1,int(a.metadata["duration"].toDouble()*fps()+1e-6));
            library.append(a);
            if (!targetBin.isEmpty()) {
                const auto bid=targetBin.toStdString();
                const auto& bins=timeline.state().bins;
                if (std::any_of(bins.begin(),bins.end(),[&](const auto& b){return b.id==bid;}))
                    timeline.assignAssetBin(index,bid);
            }
            emit assetsChanged();
            emit imported(index);
            if (offerMatch && a.video && !a.still && !settingsLocked() && a.metadata["width"].toInt()>0 && a.metadata["height"].toInt()>0) {
                project.matchAsked=true;
                if (frameWidth()!=a.metadata["width"].toInt() || frameHeight()!=a.metadata["height"].toInt()
                    || fps()!=media::standardRate(a.metadata["fps"].toDouble())) {
                    pendingMatch=index;
                    emit matchOffered();
                }
                emit changed();
            }
            notify("Imported · "+a.name);
            thumbnail(index);
            emit modified();
        }
        emit assetsChanged();
        nextImport();
    });
}

Editor::~Editor() {
    if (sceneJob) *sceneJob=true;
    if(activeJob) {
        activeJob->requestInterruption();
        activeJob->wait();
    }
    stopProxyWorkers();
    auto jobs=findChildren<QProcess*>();
    jobs << &probeJob << &exportJob;
    for (auto* job : jobs) {
        job->disconnect(this);
        if (job->state()!=QProcess::NotRunning) {job->kill(); job->waitForFinished();}
    }
    if (!stagePath.isEmpty()) QFile::remove(stagePath);
}

void Editor::thumbnail(int index) {
    if (library[index].missing || library[index].generated) return;
    graphics.enqueue(index);
    drawNext();
}

void Editor::drawNext() {
    if (drawing>=4 || graphics.empty() || suspended) return;
    const int index=graphics.dequeue();
    const auto& a=library[index];
    const auto path=a.path;
    if (a.video && !a.still) {
        // Swift documents carry no stream transfer field. Probe once on relink or open.
        if(!a.metadata.contains("transfer")) {
            auto* probe=new QProcess(this);++drawing;
            connect(probe,&QProcess::finished,this,[this,index,path,probe](int code){
                if(!code && library[index].path==path) {
                    auto transfer=QString::fromUtf8(probe->readAllStandardOutput()).trimmed();
                    library[index].metadata["transfer"]=transfer;
                    if(transfer=="smpte2084" || transfer=="arib-std-b67")rebuild();
                    else if (!suspended && !restricted() && liveMovie.isEmpty()) {
                        const auto direct=preview::directPlan(timeline.state(),library);
                        liveMovie=direct.source;
                        if (!liveMovie.isEmpty()) {
                            renderInfo["direct_available"]=true;
                            renderInfo["direct_in_frames"]=direct.inFrame;
                            renderInfo["direct_in_ms"]=qRound(direct.inFrame*1000./fps());
                            renderInfo["direct_duration_ms"]=qRound(direct.durationFrames*1000./fps());
                            renderInfo["direct_audio_gain"]=direct.audioGain;
                            renderInfo["direct_audio_muted"]=direct.audioMuted;
                            emit previewChanged();
                            emit statusChanged();
                        }
                    }
                }
                probe->deleteLater();--drawing;drawNext();
            });
            probe->start(media::tool("ffprobe"),{"-v","error","-protocol_whitelist","file","-select_streams","V:0",
                "-show_entries","stream=color_transfer","-of","default=nw=1:nk=1",path});
        }
        auto* strip=new QProcess(this); ++drawing;
        const QString file=cache.filePath(Project::uuid()+"-strip.jpg");
        connect(strip,&QProcess::finished,this,[this,index,path,file,strip](int code){
            if (!code && library[index].path==path) { library[index].strip=QUrl::fromLocalFile(file); emit assetsChanged(); }
            strip->deleteLater(); --drawing;drawNext();
        });
        // Limit the sample count even when the original is long.
        strip->start(media::tool("ffmpeg"),{"-nostdin","-loglevel","error","-threads","2",
            "-protocol_whitelist","file","-i",path,"-map","0:V:0","-vf",
            "fps="+QString::number(16*fps()/a.frames)+",scale=128:72,tile=16x1","-frames:v","1",file});
    }
    for (bool audio : {false,true}) {
        if (audio ? !a.audio : !a.video) continue;
        auto* job=new QProcess(this); ++drawing;
        QString dest=cache.filePath(Project::uuid()+(audio?"-wave.png":"-frame.jpg"));
        connect(job,&QProcess::finished,this,[this,index,path,job,audio,dest](int exit){
            if (!exit && library[index].path==path) {
                auto& asset=library[index];
                (audio?asset.waveform:asset.thumbnail)=QUrl::fromLocalFile(dest);
                emit assetsChanged();
            }
            job->deleteLater(); --drawing;drawNext();
        });
        QStringList args{"-nostdin","-loglevel","error","-protocol_whitelist","file","-i",path};
        if (audio) args << "-filter_complex" << "aresample=2000,aformat=channel_layouts=mono,showwavespic=s=1024x80:colors=0x999999:scale=sqrt";
        else args << "-map" << "0:V:0" << "-vf" << "scale=320:180:force_original_aspect_ratio=decrease";
        job->start(media::tool("ffmpeg"),args+QStringList{"-frames:v","1",dest});
    }
}

void Editor::notify(QString text) {
    message=std::move(text);
    emit statusChanged();
}

QVariantList Editor::assets() const {
    QVariantList result;
    for (int i=0;i<library.size();++i) {
        const auto& a=library[i];
        result.append(QVariantMap{{"removed",timeline.state().removedAssets.contains(i)},
        {"width",a.metadata["width"].toInt()},{"height",a.metadata["height"].toInt()},
        {"rate",media::standardRate(a.metadata["fps"].toDouble())},{"name",QFileInfo(a.name).completeBaseName()},{"path",QUrl::fromLocalFile(a.path)},{"frames",a.frames},
        {"missing",a.missing},{"generated",a.generated},{"image",a.still},{"video",a.video},{"audio",a.audio},
        {"strip",a.strip},{"thumbnail",a.thumbnail},{"waveform",a.waveform}});
    }
    return result;
}

QVariantList Editor::clips() const {
    QVariantList result;
    for (auto& c : timeline.state().clips) result.append(QVariantMap{
        {"id",c.id},{"asset",c.asset},{"start",c.start},{"length",c.length},{"inPoint",c.in},
        {"track",c.track},{"linkId",c.link},{"gain",c.gain},{"fadeIn",c.fadeIn},{"fadeOut",c.fadeOut},{"linked",c.link!=0},{"grouped",c.group!=0},
        {"stabilization",analysis::summary(c,fps())},{"separation",QString::fromStdString(c.separation)},
        {"effects",typeset::unpack(c.effects).toVariantMap()},{"speed",c.clock.speed},{"reversed",c.isReversed()},
        {"freeze",c.clock.freeze},{"solid",c.solid},{"timed",!c.fixed() && !library.at(c.asset).still},
        {"transition",QString::fromStdString(c.transition)},{"transitionSeconds",c.transitionSeconds},
        {"ramp",c.clock.ramped?QVariantList{c.clock.a,c.clock.b,c.clock.c,c.clock.d,c.clock.first,c.clock.last}:QVariantList{}},
        {"sourceEnd",c.sourceAt(c.length,fps())},{"framing",motion::json(c.transform).toVariantMap()},{"title",typeset::unpack(c.title).toVariantMap()},{"isTitle",!c.title.empty()},{"captioned",c.captioned},{"selected",timeline.state().selected.contains(c.id)}});
    return result;
}

QVariantList Editor::markers() const {
    QVariantList result;
    for (auto& [frame,m] : timeline.state().markers)
        result.append(QVariantMap{{"frame",frame},{"name",QString::fromStdString(m.name)},{"color",m.color}});
    return result;
}

QVariantList Editor::tracks() const {
    QVariantList result;
    auto& state=timeline.state();
    for (auto it=state.tracks.rbegin();it!=state.tracks.rend();++it) {
        auto& [id,t]=*it;
        result.append(QVariantMap{{"lane",id},{"name",QString::fromStdString(t.name)},{"locked",t.locked},{"muted",t.muted},
            {"identity",t.identity},{"duckUnder",t.duckUnder},{"duckDB",t.duckDB},{"solo",t.solo},{"gain",t.gain},{"enabled",state.enabled(id)}});
    }
    return result;
}

void Editor::importFiles(const QList<QUrl>& urls,QString targetFolder) {
    if (restricted()) return;
    QString targetBin;
    if (targetFolder.startsWith("bin:")) {
        auto id=targetFolder.mid(4).toStdString();
        const auto& bins=timeline.state().bins;
        if (std::any_of(bins.begin(),bins.end(),[&](const auto& b){return b.id==id;}))
            targetBin=QString::fromStdString(id);
    }
    auto restored=timeline.state();
    if (!restored.removedAssets.empty()) {
        for (auto url:urls) if (url.isLocalFile()) {
            std::erase_if(restored.removedAssets,[&](int i){return library.at(i).path==url.toLocalFile();});
        }
        if (timeline.commit(std::move(restored))) {emit assetsChanged();edit(false);}
    }
    const bool start=pending.empty();
    for (auto& url : urls)
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile() && !pending.contains(url.toLocalFile()) &&
            std::none_of(library.begin(),library.end(),[&](auto& a){ return a.path==url.toLocalFile(); })) {
            const auto file=url.toLocalFile();
            pending.enqueue(file);
            if (!targetBin.isEmpty()) importBins[file]=targetBin;
        }
    if (start) {emit assetsChanged();nextImport();}
}

void Editor::nextImport() {
    if (pending.empty()) return;
    probeJob.start(media::tool("ffprobe"),{"-v","error","-protocol_whitelist","file","-show_streams",
                                          "-show_format","-of","json",pending.head()});
}

void Editor::edit(bool pixels) {
    checkStabilizedRanges(false);
    if(waitingExport)cancelExport();
    emit modified();
    emit changed();
    if (pixels) rebuild();
}

gc::State Editor::placement(int index,int frame,int lane,int snap,int gate) const {
    if (restricted() || index<0 || index>=library.size() || library[index].missing || library[index].generated || timeline.state().removedAssets.contains(index)) return timeline.state();
    auto& a=library.at(index);
    if (frame<0) frame=duration();
    int offset=0,best=snap+1;
    auto check=[&](int point) {
        for (int d : {point-frame,point-frame-a.frames})
            if (std::abs(d)<best && frame+d>=0) {best=std::abs(d);offset=d;}
    };
    check(0);
    for (auto& c : timeline.state().clips) {check(c.start);check(c.end());}
    for (auto& [marker,m] : timeline.state().markers) check(marker);
    for (int at:{rangeIn(),rangeOut()}) if (at>=0) check(at);
    return timeline.placement(index,a.video,a.audio,a.frames,frame+offset,lane,gate);
}

static QVariantList geometry(const gc::State& state) {
    QVariantList result;
    for (auto& c:state.clips)
        result.append(QVariantMap{{"start",c.start},{"length",c.length},{"track",c.track},{"inPoint",c.in},{"asset",c.asset},
            {"sourceEnd",c.sourceAt(c.length,state.rate)},{"lastFrame",c.sourceAt(c.length-1,state.rate)}});
    return result;
}

QVariantList Editor::dropPreview(int index,int frame,int lane,int snap,int gate) {
    return geometry(placement(index,frame,lane,snap,gate));
}

bool Editor::add(int index,int frame,int lane,int snap,int gate) {
    if (!timeline.commit(placement(index,frame,lane,snap,gate))) {
        notify("Track occupied · choose another lane or time");
        return false;
    }
    edit();
    return true;
}

void Editor::select(int id,bool toggle) {
    timeline.select(id,toggle);
    emit changed();
}

void Editor::selectDirection(int frame,bool forward,int onlyLane) {
    timeline.selectDirection(frame,forward,onlyLane);
    emit changed();
}

QVariantList Editor::drag(int id,int edge,int delta,int laneDelta,int snap,bool release,int gate,bool sticky,int playhead) {
    if (restricted()) return {};
    auto next=timeline.proposal(id,edge<0?gc::Edit::Left:edge>0?gc::Edit::Right:gc::Edit::Move,
                                delta,laneDelta,snap,gate,sticky,playhead);
    if (release) {
        if (timeline.commit(std::move(next))) {
            if(edge)checkStabilizedRanges(true);
            edit();
        }
        return {};
    }
    return geometry(next);
}

void Editor::trackAction(int lane,QString name,double value) {
    if (restricted()) return;
    auto next=timeline.state();
    if (name=="Delete") {if(timeline.removeTrack(lane))edit();return;}
    if (name=="Add") {
        int step=lane>0?1:-1;
        while (next.tracks.contains(lane)) lane+=step;
        next.tracks.try_emplace(lane);
    } else {
        if (!next.tracks.contains(lane)) return;
        auto& t=next.tracks[lane];
        if (name=="Lock") t.locked=!t.locked;
        if (name=="Mute") t.muted=!t.muted;
        if (name=="Solo" && lane<0) t.solo=!t.solo;
        if (name=="Duck" && lane<0 && value!=lane) t.duckUnder=next.tracks.contains(int(value)) && value<0?next.tracks.at(int(value)).identity:0;
        if (name=="DuckDB" && lane<0) t.duckDB=std::clamp(value,-60.,0.);
        if (name=="Gain" && lane<0) t.gain=std::clamp(value,-60.,12.);
    }
    if (timeline.commit(std::move(next))) edit(name!="Lock" && name!="Add");
}

void Editor::clipValue(bool audio,QString name,double value) {
    if (restricted()) return;
    auto next=timeline.state();
    for (auto& c:next.clips) if ((c.track<0)==audio && next.selected.contains(c.id)) {
        if (name=="Volume" && audio) c.gain=std::clamp(value,-60.,12.);
        if (name=="Fade In") c.fadeIn=qRound(value*fps());
        if (name=="Fade Out") c.fadeOut=qRound(value*fps());
    }
    if (timeline.commit(std::move(next))) edit();
}

void Editor::frameSize(int w,int h) {
    if (restricted()) return;
    changeSequence(std::clamp(w,16,8192)/2*2,std::clamp(h,16,8192)/2*2,fps());
}

void Editor::updateMarker(int oldFrame,int frame,QString name,int color) {
    if (restricted()) return;
    auto next=timeline.state();
    if (!next.markers.contains(oldFrame)) return;
    auto origin=next.markers.at(oldFrame).origin;
    next.markers.erase(oldFrame);
    if (frame>=0) {
        if (next.markers.contains(frame)) return;
        next.markers[frame]={name.toStdString(),std::clamp(color,0,5),origin};
    }
    if (timeline.commit(std::move(next))) edit(false);
}

void Editor::cut(int id,int frame) {
    if (restricted()) return;
    if (timeline.cut(id,frame)) edit();
}

void Editor::pickWithin(int id) {
    auto& state=timeline.state();
    auto found=std::find_if(state.clips.begin(),state.clips.end(),[&](auto& c){return c.id==id;});
    if (found!=state.clips.end()) {
        timeline.select(id,false,true);
        emit changed();
    }
}

void Editor::action(const QString& name,int frame) {
    if (restricted()) return;
    bool ok=false;
    auto previous=timeline.state();
    auto& old=previous.clips;
    if (name=="Split") ok=timeline.split(frame);
    if (name=="Delete" || name=="Ripple delete") ok=timeline.remove(name!="Delete");
    if (name=="Link" || name=="Detach audio") ok=timeline.link(name=="Link");
    if (name=="Group" || name=="Ungroup") ok=timeline.group(name=="Group");
    if (name=="Marker") ok=timeline.marker(frame);
    if (name=="Undo") ok=timeline.undo();
    if (name=="Redo") ok=timeline.redo();
    if (!ok) { notify(name=="Link"?"Select aligned audio and video of equal duration":"No applicable edit · "+name);return; }
    if (previous.removedAssets!=timeline.state().removedAssets || previous.removedFolders!=timeline.state().removedFolders
        || previous.bins!=timeline.state().bins || previous.assetBins!=timeline.state().assetBins)
        emit assetsChanged();
    auto& current=timeline.state().clips;
    if (previous.rate!=fps()) refreshRate(previous.rate);
    bool pixels=previous.hdr!=timeline.state().hdr || previous.captionTrack!=timeline.state().captionTrack || previous.captionFixes!=timeline.state().captionFixes || previous.rate!=fps() || old.size()!=current.size() || previous.tracks!=timeline.state().tracks ||
        previous.width!=frameWidth() || previous.height!=frameHeight();
    for (size_t i=0;!pixels && i<current.size();++i) {
        old[i].link=current[i].link;
        old[i].group=current[i].group;
        pixels=old[i]!=current[i];
    }
    edit(pixels);
}

void Editor::recordExport(QString file,QString status) {
    const bool continuing=exportInfo["file"]==file && exportInfo["status"]=="waiting";
    if (!continuing) ++exportSerial;
    if (!exportInfo.empty() && !continuing) {
        exportHistory.prepend(exportInfo);
        if (exportHistory.size()>99) exportHistory.removeLast();
    }
    exportInfo={{"file",file},{"status",status}};
}

void Editor::exportTo(QUrl url,bool rangeOnly,QVariantMap options) {
    if (!url.isLocalFile() || !duration() || exportingNow) return;
    if (restricted()) {emit problem("Export requires features available on Mac.");return;}
    if (options["format"]!="fcpxml") {
        if (options["format"]!="wav" && (analysis()["kind"]=="video" || std::any_of(analysisQueue.cbegin(),analysisQueue.cend(),[](auto& job){return job.video;}))) {
            emit problem("Wait for stabilization to finish or cancel it before exporting.");return;
        }
        if ((options["format"]=="wav" || options.value("audio",true).toBool()) &&
            !analysis::pending(timeline.state(),library).isEmpty()) {
            if(!analysisErrors.isEmpty()){emit problem("Audio separation failed. Retry or restore original audio.");return;}
            recordExport(url.toLocalFile(),"waiting");
            waitingExport=PendingExport{url,rangeOnly,options};
            exportingNow=true;
            syncAnalysis();
            notify("Waiting for audio separation…");return;
        }
    }
    if (transcribing()) {emit problem("Wait for captions to finish before exporting.");return;}
    for (auto& c:timeline.state().clips) if (!library[c.asset].generated && (library[c.asset].missing || !QFileInfo(library[c.asset].path).isFile())) {
        emit problem("Locate missing media before exporting.");return;
    }
    if (!timeline.state().captionTrack.empty() && !captionTrack()["hidden"].toBool()) {
        for (const auto& c:timeline.state().clips) if(c.captioned && library.at(c.asset).words.isEmpty()) {
            emit problem("Missing captions. Reopen the project to retry transcription, or hide the caption track before exporting.");
            return;
        }
    }
    for(auto& c:timeline.state().clips) {
        auto& asset=library.at(c.asset);
        if(c.track>0 && !asset.still && !asset.generated && !asset.metadata.contains("transfer") &&
            options["format"]!="wav" && options["format"]!="fcpxml") {
            // A freshly opened project may be exported before thumbnail probing finishes.
            QProcess probe;
            probe.start(media::tool("ffprobe"),{"-v","error","-protocol_whitelist","file","-select_streams","V:0",
                "-show_entries","stream=color_transfer","-of","default=nw=1:nk=1",asset.path});
            if(!probe.waitForFinished(5000) || probe.exitCode()) {emit problem("Could not read source color information.");return;}
            library[c.asset].metadata["transfer"]=QString::fromUtf8(probe.readAllStandardOutput()).trimmed();
        }
        auto grade=typeset::unpack(c.effects)["grade"].toObject();
        auto look=grade["look"].toString();
        if(!grade["off"].toBool() && look.endsWith(".cube",Qt::CaseInsensitive) && !QFileInfo(look).isFile() &&
            options["format"]!="wav" && options["format"]!="fcpxml") {
            emit problem("Missing lookup table. Load the .cube file again in Color before exporting.");return;
        }
    }
    exportPath=url.toLocalFile();
    QString suffix=options["format"]=="wav"?".wav":options["format"]=="fcpxml"?".fcpxml":".mp4";
    if (!exportPath.endsWith(suffix,Qt::CaseInsensitive))exportPath+=suffix;
    if (QFile::exists(exportPath)) {notify("File already exists · choose a new name");return;}
    stagePath=QFileInfo(exportPath).absoluteDir().filePath("."+QUuid::createUuid().toString(QUuid::WithoutBraces)+suffix);
    encoderFallback.clear();
    if(suffix==".fcpxml") {
        bool ok=media::fcpxml(timeline.state(),library,stagePath,rangeOnly) && QFile::rename(stagePath,exportPath);
        recordExport(exportPath,ok?"done":"failed");
        if(ok)notify("Exported · "+exportPath);
        else {QFile::remove(stagePath);notify("FCPXML export failed");}
        stagePath.clear();return;
    }
    options.remove("backend");
    exportingNow=true;
    exportFrames=rangeOnly?(rangeOut()<0?duration():rangeOut())-std::max(0,rangeIn()):duration();
    recordExport(exportPath,"running");
    const auto& source=timeline.state();
    // Avoid opening hundreds of input decoders at once. Also bound the number
    // of decoded frames buffered by FFmpeg's reverse filter on eligible shots.
    qint64 budget=0;
    bool reverse=false;
    for (const auto& c:source.clips) {
        budget+=128+library.at(c.asset).path.size();
        reverse|=c.clock.reverse;
    }
    if (suffix==".mp4" && (source.clips.size()>48 || budget>24000 || reverse)) {
        auto plan=preview::partition(source,library);
        if (plan.size()>1) {
            auto dir=cache.filePath("batch-"+Project::uuid());
            if (!QDir().mkpath(dir)) {finishExport(false);return;}
            batch=Batch{source,library,std::move(plan),{},options,rangeOnly,0,dir};
            exportInfo["segments"]=batch->parts.size();
            renderBatchPart();
            return;
        }
    }
    encodeExport(source,library,rangeOnly,options);
}

void Editor::renderBatchPart() {
    auto& b=*batch;
    auto& part=b.parts.at(b.index);
    gc::State slice;
    slice.width=b.source.width;slice.height=b.source.height;slice.rate=b.source.rate;
    slice.tracks=b.source.tracks;slice.hdr=b.source.hdr;slice.clips=part.clips;
    const auto file=b.directory+"/part-"+QString::number(b.index)+".nut";
    auto args=media::render(slice,b.assets,false,b.directory+"/graph.txt",file,false,{},part.end-part.begin);
    if (args.empty()) {finishExport(false);return;}
    b.files.append(file);
    exportJob.setWorkingDirectory(b.directory);
    notify(QString("Rendering · %1/%2").arg(b.index+1).arg(b.parts.size()));
    exportJob.start(media::tool("ffmpeg"),args);
}

void Editor::encodeExport(const gc::State& source,const QList<Asset>& assets,bool rangeOnly,QVariantMap options,const QString& manifest) {
    exportJob.setWorkingDirectory(cache.path());
    auto build=[&]{return media::render(source,assets,false,cache.filePath("export.txt"),stagePath,rangeOnly,options,0,manifest);};
    auto args=build();
#ifdef Q_OS_WIN
    if(!args.isEmpty() && options["hardware"].toBool() && stagePath.endsWith(".mp4")) {
        for(auto name:{"nvenc","qsv","amf"}) {
            options["backend"]=name;
            auto gpu=build();if(!gpu.empty())encoderFallback.append(gpu);
        }
        encoderFallback.append(args);args=encoderFallback.takeFirst();
    }
#endif
    if (args.isEmpty()) {finishExport(false);return;}
    notify("Exporting…");
    exportJob.start(media::tool("ffmpeg"),args);
}

void Editor::cancelExport() {
    if (exportingNow) exportInfo["status"]="cancelled";
    if(waitingExport){
        waitingExport.reset();exportingNow=false;
        notify("Export cancelled");return;
    }
    encoderFallback.clear();
    if (exportingNow) {exportJob.kill();exportJob.waitForFinished();notify("Export cancelled");}
}

void Editor::finishExport(bool ok) {
    auto error=exportJob.isOpen()?exportJob.readAllStandardError():QByteArray{};
    if (ok && batch && batch->index<batch->parts.size() && exportInfo["status"]!="cancelled") {
        auto& b=*batch;
        if (++b.index<b.parts.size()) {renderBatchPart();return;}
        auto manifest=b.directory+"/input.txt";
        if (preview::manifest(b.parts,b.files,b.source.rate,manifest)) {
            encodeExport(b.source,b.assets,b.range,b.options,manifest);
            return;
        }
        ok=false;
    }
    if(!ok && !encoderFallback.empty()){
        QFile::remove(stagePath);
        auto next=encoderFallback.takeFirst();
        notify(encoderFallback.empty()?"Exporting · CPU":"Trying next hardware encoder…");
        exportJob.start(media::tool("ffmpeg"),next);return;
    }
    if (batch) {
        QDir(batch->directory).removeRecursively();
        batch.reset();
    }
    exportingNow=false;encoderFallback.clear();
    if (exportInfo["status"]=="cancelled") QFile::remove(stagePath);
    else if (ok && QFile::rename(stagePath,exportPath)) {
        exportInfo["status"]="done";
        notify("Exported · "+exportPath);
    } else {
        exportInfo["status"]="failed";
        QFile::remove(stagePath);
        notify("Export failed · "+QString::fromUtf8(error).right(220));
    }
    stagePath.clear();
}
