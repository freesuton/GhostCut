#include "Preview.h"
#include "Effects.h"
#include "Editor.h"
#include <QDir>
#include "Typeset.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QSaveFile>
#include <QThread>
#include <algorithm>
#include <cmath>

// A native player can be the sequence clock when the timeline is a single contiguous
// SDR clip starting at 0 (optionally trimmed, muted, or attenuated). Framing and warp
// are handled live by Qt.
preview::DirectPlan preview::directPlan(const gc::State& s,const QList<Asset>& assets) {
    if (s.hdr || !s.captionTrack.empty()) return {};
    int index=-1,video=0,audio=0;
    double clipIn=-1;
    int clipLen=-1;
    double audioGain=1.0;
    bool audioMuted=false;
    for (const auto& c:s.clips) {
        const auto& lane=s.tracks.at(c.track);
        if (!s.enabled(c.track)) {
            if (c.track<0 && c.asset>=0 && (index<0 || index==c.asset)) {
                // Muted or non-soloed audio track on the same single clip stays direct-playable with muted audio.
                audioMuted=true;
                ++audio;
                if (index<0) index=c.asset;
                if (clipIn<0) {clipIn=c.in;clipLen=c.length;}
                else if (std::abs(c.in-clipIn)>1e-6 || c.length!=clipLen) return {};
                continue;
            }
            return {};
        }
        if (index>=0 && index!=c.asset) return {};
        index=c.asset;
        const auto& a=assets.at(index);
        if (a.generated || a.missing || a.still || !a.video || c.start || c.in<0 ||
            std::abs(c.in-std::round(c.in))>1e-6 || c.length<=0 || c.in+c.length>a.frames+1e-6 ||
            c.clock!=gc::Playback{} || c.fixed() || !c.transition.empty() || c.fadeIn || c.fadeOut ||
            c.usesStem() || !typeset::unpack(c.effects).isEmpty()) return {};
        if (clipIn<0) {clipIn=c.in;clipLen=c.length;}
        else if (std::abs(c.in-clipIn)>1e-6 || c.length!=clipLen) return {};
        if (c.track>0) ++video;
        else {
            if (lane.duckUnder) return {};
            const double totalDb=c.gain+lane.gain;
            if (totalDb>1e-6) return {}; // Amplification > 0 dB requires FFmpeg limiter/mix.
            if (totalDb<=-60.0) {audioMuted=true;audioGain=0.0;}
            else audioGain=std::pow(10.0,totalDb/20.0);
            ++audio;
        }
    }
    if (video!=1 || index<0) return {};
    const auto& a=assets.at(index);
    if (a.audio && audio==0) audioMuted=true;
    else if (audio!=int(a.audio)) return {};
    const auto m=a.metadata;
    if (m["width"].toInt()<=0 || m["height"].toInt()<=0 ||
        !m.contains("transfer") || m["transfer"]=="arib-std-b67" || m["transfer"]=="smpte2084" ||
        std::abs(m["fps"].toDouble()-s.rate)>.001 || std::abs(m["duration"].toDouble()*s.rate-a.frames)>.05) return {};
    return {QUrl::fromLocalFile(a.path),qRound(clipIn),clipLen,audioGain,audioMuted};
}

QUrl preview::directSource(const gc::State& s,const QList<Asset>& assets) {
    return directPlan(s,assets).source;
}

namespace {
bool hasAnimatedTransform(const gc::Transform& t) {
    return t.zoom.has_value() || t.xMove.has_value() || t.yMove.has_value();
}

bool hasStatefulEffects(const gc::Clip& c) {
    const auto fxObj=typeset::unpack(c.effects);
    if (fxObj.isEmpty()) return false;
    // Audio EQ has temporal IIR filter state across samples. All visual effects
    // (grade, hueSaturation, levels, mask, greenScreen, dropShadow, solid color)
    // are purely per-frame stateless and safe to split across segment boundaries.
    if (c.track<0) return true;
    for (auto it=fxObj.begin();it!=fxObj.end();++it) {
        static const QSet<QString> statelessVisual{"grade","hueSaturation","levels","mask","greenScreen","dropShadow","color"};
        if (!statelessVisual.contains(it.key())) return true;
    }
    return false;
}

bool livePreviewableEffects(const gc::Clip& c) {
    const auto fxObj=typeset::unpack(c.effects);
    if (fxObj.isEmpty()) return true;
    for (auto it=fxObj.begin();it!=fxObj.end();++it) {
        if (it.key()=="color" && c.solid) continue;
        if (it.key()=="mask") {
            const auto m=it.value().toObject();
            if (!m.value("on").toBool(true)) continue;
            if (!m.value("invert").toBool(false)) continue;
            return false;
        }
        if (it.key()=="grade") {
            const auto g=it.value().toObject();
            if (!g.value("on").toBool(true)) continue;
            // Basic exposure/contrast/saturation/brightness without external LUT/preset can preview live on GPU.
            if (g.value("look").toString().isEmpty() && !g.contains("shadows") && !g.contains("midtones") && !g.contains("highlights"))
                continue;
            return false;
        }
        return false;
    }
    return true;
}

bool divisible(const gc::Clip& c,const Asset& a,double rate) {
    if (c.stabilization || c.usesStem() || c.fadeIn || c.fadeOut || c.clock.ramped ||
        c.clock.speed!=1 || c.clock.freeze || hasAnimatedTransform(c.transform) ||
        !c.transition.empty() || hasStatefulEffects(c)) return false;
    if (c.track>0 && !a.still && !a.generated)
        return std::abs(a.metadata["fps"].toDouble()-rate)<.001 && std::abs(c.in-std::round(c.in))<1e-6;
    return true;
}
}

// Keep effects with temporal state intact. A cut through a simple or stateless-effect
// source advances its source clock exactly once, including when playing backwards.
QList<preview::Part> preview::partition(const gc::State& s,const QList<Asset>& assets) {
    int end=0;
    bool whole=!s.captionTrack.empty();
    int span=qMax(1,qRound(s.rate*8));
    for (auto& [key,track]:s.tracks) if (track.duckUnder) whole=true;
    for (const auto& clip:s.clips) {
        end=qMax(end,clip.end());
        if (clip.clock.reverse && clip.track>0) {
            auto meta=assets.at(clip.asset).metadata;
            double pixels=qMax(1.,meta["width"].toDouble()*meta["height"].toDouble());
            span=qMin(span,qMax(2,int(std::min(180.,128.*1024*1024/pixels))));
        }
    }
    if (!end) return {};
    // Segment edges must land on an integral 48 kHz audio sample.
    int grid=1;
    while (grid<=1000 && std::abs(grid*48000./s.rate-std::round(grid*48000./s.rate))>1e-7) ++grid;
    if (grid>1000) whole=true;
    span=qMax(grid,(span/grid)*grid);
    if (whole || (end<=span && s.clips.size()<=32)) return {{0,end,s.clips}};
    const auto edges=fx::overlaps(s,s.clips);
    std::vector<const gc::Clip*> ordered;
    for (const auto& c:s.clips) ordered.push_back(&c);
    std::sort(ordered.begin(),ordered.end(),[](auto a,auto b){return a->start<b->start;});
    QList<Part> result;
    std::vector<const gc::Clip*> active;
    size_t next=0;
    for (int start=0;start<end;) {
        int stop=qMin(start+span,end);
        while (next<ordered.size() && ordered[next]->start<stop) {
            auto c=ordered[next++];
            active.push_back(c);
            if (active.size()>=32 && next<ordered.size()) {
                int boundary=ordered[next]->start/grid*grid;
                if (boundary>c->start) stop=qMin(stop,boundary);
            }
        }
        // Extend through unsplittable clips and across both sides of a transition.
        for (size_t i=0;i<active.size();++i) {
            auto c=active[i];
            if (c->end()>stop && (edges.contains(c->id) || !divisible(*c,assets.at(c->asset),s.rate)))
                stop=qMin(end,((c->end()+grid-1)/grid)*grid);
            while (next<ordered.size() && ordered[next]->start<=stop) {
                if (ordered[next]->start==stop) {
                    bool transition=false;
                    for (auto k=next;k<ordered.size() && ordered[k]->start==stop;++k)
                        if (!ordered[k]->transition.empty()) transition=true;
                    if (!transition) break;
                    stop=qMin(end,stop+grid);
                }
                active.push_back(ordered[next++]);
            }
        }
        if (active.empty() && next<ordered.size())
            stop=qMax(stop,ordered[next]->start/grid*grid);
        Part part{start,stop,{}};
        for (auto c:active) {
            auto slice=*c;
            int begin=qMax(c->start,start);
            if (begin>c->start && !assets.at(c->asset).still) slice.in=c->sourceAt(begin-c->start,s.rate);
            slice.start=begin-start;
            slice.length=qMin(stop,c->end())-begin;
            part.clips.push_back(std::move(slice));
        }
        result.append(std::move(part));
        std::erase_if(active,[&](auto clip){return clip->end()<=stop;});
        start=stop;
    }
    return result;
}

// FFmpeg's resolved graph includes the actual raster, LUT, audio stem and
// stabilization expressions. File stamps also invalidate replaced media.
QString preview::fingerprint(const QStringList& args,const QString& graph) {
    QFile file(graph);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file)) return {};
    for (int i=0;i+1<args.size();++i) {
        if (args[i]=="-/filter_complex" || args[i]=="-threads") {++i;continue;}
        hash.addData(args[i].toUtf8());
        hash.addData(QByteArray(1,0));
        if (i && args[i-1]=="-i") {
            QFileInfo input(args[i]);
            if (input.isFile()) {
                hash.addData(QByteArray::number(input.size())+":");
                hash.addData(QByteArray::number(input.lastModified().toMSecsSinceEpoch())+":");
            }
        }
    }
    return QString::fromLatin1(hash.result().toHex());
}

bool preview::manifest(const QList<Part>& parts,const QStringList& files,double rate,const QString& list) {
    if (parts.size()!=files.size() || parts.empty()) return {};
    QByteArray data="ffconcat version 1.0\n";
    for (int i=0;i<files.size();++i) {
        // Only generated cache names, relative to the generated manifest.
        data+="file "+QFileInfo(files[i]).fileName().toLatin1()+"\n";
        data+="duration "+QByteArray::number((parts[i].end-parts[i].begin)/rate,'f',9)+"\n";
    }
    QSaveFile file(list);
    return file.open(QIODevice::WriteOnly) && file.write(data)==data.size() && file.commit();
}

QStringList preview::join(const QList<Part>& parts,const QStringList& files,double rate,const QString& list,const QString& output) {
    if (!manifest(parts,files,rate,list)) return {};
    return {"-nostdin","-v","error","-n","-protocol_whitelist","file","-f","concat","-safe","1","-i",list,
        "-map","0:v:0","-map","0:a:0","-c:v","copy","-c:a","aac","-b:a","192k","-movflags","+faststart",output};
}

void Editor::stopProxyWorkers() {
    auto active=proxyWorkers;
    proxyWorkers.clear();
    joining=false;
    for (const auto& w:active) {
        if (w.process) {
            w.process->disconnect(this);
            if (w.process->state()!=QProcess::NotRunning) {
                w.process->kill();
                w.process->waitForFinished(1500);
            }
            w.process->deleteLater();
        }
        if (!w.pendingFile.isEmpty()) QFile::remove(w.pendingFile);
    }
}

void Editor::rebuild() {
    syncAnalysis();
    ++generation;
    debounce.stop();
    stopProxyWorkers();
    rendered.clear();
    parts.clear();
    cacheHits=0;
    nextPart=0;
    completedParts=0;
    wholePreview=false;
    sdrPreviewFallback=false;
    busy=(!suspended || frameReaders>0) && duration()>0;
    movie=QUrl{};
    const auto direct=busy && !restricted()?preview::directPlan(timeline.state(),library):preview::DirectPlan{};
    liveMovie=direct.source;
    // While the proxy renders, allow paused scrubbing when CanvasTools can represent
    // the layers without omitting unsupported color, transition or caption filters.
    const auto& state=timeline.state();
    bool interim=busy && !restricted() && !state.hdr && state.captionTrack.empty();
    for (const auto& c:state.clips) {
        if (!interim) break;
        if (c.track<=0 || !state.enabled(c.track)) continue;
        const auto& a=library.at(c.asset);
        const auto transfer=a.metadata["transfer"];
        if (!c.transition.empty() || a.missing || !livePreviewableEffects(c) ||
            (!a.generated && !a.still && (!a.metadata.contains("transfer") || transfer=="smpte2084" || transfer=="arib-std-b67")))
            interim=false;
    }
    renderInfo={{"layer_preview",interim},{"direct_available",!liveMovie.isEmpty()},
        {"direct_in_frames",direct.inFrame},{"direct_in_ms",qRound(direct.inFrame*1000./fps())},
        {"direct_duration_ms",qRound(direct.durationFrames*1000./fps())},
        {"direct_audio_gain",direct.audioGain},{"direct_audio_muted",direct.audioMuted},
        {"hdr_preview",state.hdr && !sdrPreviewFallback},{"color_space",(state.hdr && !sdrPreviewFallback)?"bt2020-hlg":"bt709-sdr"},
        {"parallel_workers",1},{"status",busy?"building":"idle"}};
    emit previewChanged();
    if (busy) debounce.start(90);
    notify(busy?(liveMovie.isEmpty()?"Building preview…":"Live preview"):"Timeline empty");
}

void Editor::prepare() {
    if (!busy) return;
    if (!proxyWorkers.isEmpty()) {debounce.start(25);return;}
    if (parts.empty()) {
        if (wholePreview) parts={{0,duration(),timeline.state().clips}};
        else parts=preview::partition(timeline.state(),library);
        rendered=QStringList(parts.size());
        nextPart=0;
        completedParts=0;
        joining=false;
    }
    maxParallelWorkers=parts.size()>1?std::clamp(QThread::idealThreadCount()/2,2,4):1;
    renderInfo["parallel_workers"]=maxParallelWorkers;
    dispatchParts();
}

void Editor::dispatchParts() {
    if (!busy || joining) return;
    if (parts.empty()) {previewFailed("Empty render plan");return;}
    const auto encoder=previewEncoders.first();
    const bool segmented=parts.size()>1;
    const bool hdrPreview=timeline.state().hdr && !sdrPreviewFallback;
    const int threadsPerWorker=segmented?std::max(1,QThread::idealThreadCount()/std::max(1,maxParallelWorkers)):0;
    renderInfo["segments"]=parts.size();
    renderInfo["hdr_preview"]=hdrPreview;
    renderInfo["color_space"]=hdrPreview?"bt2020-hlg":"bt709-sdr";
    renderInfo["encoder"]=hdrPreview?(encoder.isEmpty()?"libx265":("hevc_"+encoder)):(encoder.isEmpty()?"libx264":("h264_"+encoder));
    renderInfo["cache_hits"]=cacheHits;
    renderInfo["completed"]=completedParts;

    while (nextPart<parts.size() && proxyWorkers.size()<maxParallelWorkers) {
        const int index=nextPart++;
        const auto& part=parts.at(index);
        const auto& source=timeline.state();
        gc::State slice;
        if (segmented) {
            slice.rate=source.rate;slice.width=source.width;slice.height=source.height;
            slice.hdr=source.hdr;
            slice.tracks=source.tracks;
            slice.clips=part.clips;
        }
        const QString graph=cache.filePath(QString("preview-%1-%2.txt").arg(generation).arg(index));
        const QString pendingFile=cache.filePath(QString("work-%1-%2%3").arg(generation).arg(index).arg(segmented?".mov":".mp4"));
        QFile::remove(pendingFile);
        QVariantMap opts{{"backend",encoder},{"sdr_preview",sdrPreviewFallback}};
        if (threadsPerWorker>0) opts["threads"]=threadsPerWorker;
        const auto args=media::render(segmented?slice:source,library,true,graph,pendingFile,false,
            opts,segmented?part.end-part.begin:0);
        if (args.empty()) {stopProxyWorkers();previewFailed("Preview cache unavailable");return;}
        const auto key=preview::fingerprint(args,graph);
        if (key.isEmpty()) {stopProxyWorkers();previewFailed("Cannot read preview graph");return;}
        const QString finishedFile=cache.filePath("part-"+key+(segmented?".mov":".mp4"));
        if (QFileInfo(finishedFile).size()>0) {
            ++cacheHits;
            ++completedParts;
            rendered[index]=finishedFile;
            renderInfo["cache_hits"]=cacheHits;
            renderInfo["completed"]=completedParts;
            if (!segmented) {publishPreview(finishedFile);return;}
            continue;
        }
        auto* proc=new QProcess(this);
        proc->setWorkingDirectory(cache.path());
        proc->setStandardOutputFile(QProcess::nullDevice());
        proxyWorkers.append(ProxyWorker{proc,index,generation,false,pendingFile,finishedFile});
        connect(proc,&QProcess::finished,this,[this,proc](int exit,QProcess::ExitStatus result){
            finishWorker(proc,exit==0 && result==QProcess::NormalExit);
        });
        connect(proc,&QProcess::errorOccurred,this,[this,proc](QProcess::ProcessError error){
            if (error==QProcess::FailedToStart) finishWorker(proc,false);
        });
        proc->start(media::tool("ffmpeg"),args);
    }

    if (segmented && liveMovie.isEmpty() && completedParts<parts.size()) {
        notify(QString("Building preview · %1/%2").arg(completedParts).arg(parts.size()));
    }
    if (completedParts==parts.size() && proxyWorkers.isEmpty()) {
        if (segmented) startJoin();
        else if (!rendered.isEmpty() && !rendered.first().isEmpty()) publishPreview(rendered.first());
    }
}

void Editor::startJoin() {
    if (!busy || joining) return;
    joining=true;
    const QString pendingFile=cache.filePath(QString("work-%1-join.mp4").arg(generation));
    const QString finishedFile=cache.filePath(QString("preview-%1.mp4").arg(generation));
    QFile::remove(pendingFile);
    const auto args=preview::join(parts,rendered,fps(),cache.filePath(QString("join-%1.txt").arg(generation)),pendingFile);
    if (args.empty()) {joining=false;previewFailed("Could not assemble preview");return;}
    if (liveMovie.isEmpty()) notify("Joining preview…");
    auto* proc=new QProcess(this);
    proc->setWorkingDirectory(cache.path());
    proc->setStandardOutputFile(QProcess::nullDevice());
    proxyWorkers.append(ProxyWorker{proc,-1,generation,true,pendingFile,finishedFile});
    connect(proc,&QProcess::finished,this,[this,proc](int exit,QProcess::ExitStatus result){
        finishWorker(proc,exit==0 && result==QProcess::NormalExit);
    });
    connect(proc,&QProcess::errorOccurred,this,[this,proc](QProcess::ProcessError error){
        if (error==QProcess::FailedToStart) finishWorker(proc,false);
    });
    proc->start(media::tool("ffmpeg"),args);
}

void Editor::finishWorker(QProcess* proc,bool ok) {
    int pos=-1;
    for (int i=0;i<proxyWorkers.size();++i) if (proxyWorkers[i].process==proc) {pos=i;break;}
    if (pos<0) return;
    const auto worker=proxyWorkers.takeAt(pos);
    const auto error=QString::fromUtf8(proc->readAllStandardError()).right(220);
    proc->disconnect(this);
    proc->deleteLater();

    if (worker.generation!=generation || !busy) {
        QFile::remove(worker.pendingFile);
        return;
    }
    if (!ok || QFileInfo(worker.pendingFile).size()<=0) {
        QFile::remove(worker.pendingFile);
        stopProxyWorkers();
        if (!worker.joining && previewEncoders.size()>1) {
            // Never concatenate segments made with different codec configurations.
            previewEncoders.removeFirst();
            parts.clear();rendered.clear();cacheHits=0;nextPart=0;completedParts=0;debounce.start(0);
        } else if (!wholePreview && parts.size()>1) {
            wholePreview=true;
            parts.clear();rendered.clear();cacheHits=0;nextPart=0;completedParts=0;debounce.start(0);
        } else if (timeline.state().hdr && !sdrPreviewFallback) {
            sdrPreviewFallback=true;
            wholePreview=false;
            parts.clear();rendered.clear();cacheHits=0;nextPart=0;completedParts=0;debounce.start(0);
        } else previewFailed(error.isEmpty()?"Check FFmpeg or free disk space":error);
        return;
    }
    // Two identical parallel segments can share the exact same content hash; keep the first completed file.
    if (!QFile::rename(worker.pendingFile,worker.finishedFile)) {
        QFile::remove(worker.pendingFile);
        if (QFileInfo(worker.finishedFile).size()<=0) {
            stopProxyWorkers();
            previewFailed("Cannot publish preview");
            return;
        }
    }
    if (worker.joining || parts.size()==1) {
        joining=false;
        publishPreview(worker.finishedFile);
        return;
    }
    rendered[worker.index]=worker.finishedFile;
    ++completedParts;
    renderInfo["completed"]=completedParts;
    dispatchParts();
}

void Editor::previewFailed(QString reason) {
    busy=false;
    joining=false;
    renderInfo["status"]="failed";
    parts.clear();rendered.clear();nextPart=0;completedParts=0;
    notify("Preview failed · "+reason);
}

void Editor::publishPreview(QString file) {
    busy=false;
    joining=false;
    renderInfo["status"]="ready";
    renderInfo["completed"]=parts.size();
    movie=QUrl::fromLocalFile(file);
    emit previewChanged();
    // Retain recent proxy data within a per-tab budget. Only delete our own
    // generated files. Windows may still have the previous movie open.
    QDir dir(cache.path());
    qint64 bytes=0;
    for (const auto& f:dir.entryInfoList({"part-*.mov","part-*.mp4","preview-*.mp4"},QDir::Files,QDir::Time)) {
        if (f.absoluteFilePath()==file) continue;
        bytes+=f.size();
        if (f.fileName().startsWith("preview-") || bytes>512LL*1024*1024) QFile::remove(f.absoluteFilePath());
    }
    parts.clear();rendered.clear();nextPart=0;completedParts=0;
    notify("Preview ready");
}
