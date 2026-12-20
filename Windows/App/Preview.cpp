#include "Preview.h"
#include "Effects.h"
#include "Editor.h"
#include <QDir>
#include "Typeset.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QSaveFile>
#include <algorithm>
#include <cmath>

// A native player can be the sequence clock only if its audio, frame times and
// endpoints are identical to the edit. Framing and warp are handled by Qt.
QUrl preview::directSource(const gc::State& s,const QList<Asset>& assets) {
    if (s.hdr || !s.captionTrack.empty()) return {};
    int index=-1,video=0,audio=0;
    for (const auto& c:s.clips) {
        if (!s.enabled(c.track) || (index>=0 && index!=c.asset)) return {};
        index=c.asset;
        const auto& a=assets.at(index);
        const auto& lane=s.tracks.at(c.track);
        if (a.generated || a.missing || a.still || !a.video || c.start || c.in!=0 || c.length!=a.frames ||
            c.clock!=gc::Playback{} || c.fixed() || !c.transition.empty() || c.fadeIn || c.fadeOut ||
            c.usesStem() || !typeset::unpack(c.effects).isEmpty()) return {};
        if (c.track>0) ++video;
        else {
            if (c.gain || lane.gain || lane.duckUnder) return {};
            ++audio;
        }
    }
    if (video!=1 || audio!=int(assets.at(index).audio)) return {};
    const auto& a=assets.at(index);
    const auto m=a.metadata;
    if (m["width"].toInt()<=0 || m["height"].toInt()<=0 ||
        !m.contains("transfer") || m["transfer"]=="arib-std-b67" || m["transfer"]=="smpte2084" ||
        std::abs(m["fps"].toDouble()-s.rate)>.001 || std::abs(m["duration"].toDouble()*s.rate-a.frames)>.05) return {};
    return QUrl::fromLocalFile(a.path);
}

namespace {
bool divisible(const gc::Clip& c,const Asset& a,double rate) {
    if (c.stabilization || c.usesStem() || c.fadeIn || c.fadeOut || c.clock.ramped ||
        c.clock.speed!=1 || c.clock.freeze || c.transform!=gc::Transform{} ||
        !c.transition.empty() || !typeset::unpack(c.effects).isEmpty()) return false;
    if (c.track>0 && !a.still && !a.generated)
        return std::abs(a.metadata["fps"].toDouble()-rate)<.001 && std::abs(c.in-std::round(c.in))<1e-6;
    return true;
}
}

// Keep effects with temporal state intact. A cut through a simple source advances
// its source clock exactly once, including when the clip is playing backwards.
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
        if (args[i]=="-/filter_complex") {++i;continue;}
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

void Editor::rebuild() {
    syncAnalysis();
    ++generation;
    debounce.stop();
    // kill() is asynchronous. A late completion can only clean up its own output.
    if (proxyJob.state()!=QProcess::NotRunning) proxyJob.kill();
    rendered.clear();
    parts.clear();
    cacheHits=0;
    wholePreview=false;
    sdrPreviewFallback=false;
    busy=!suspended && duration()>0;
    movie=QUrl{};
    liveMovie=busy && !restricted()?preview::directSource(timeline.state(),library):QUrl{};
    // While the proxy renders, allow paused scrubbing only when CanvasTools
    // can draw the layers without omitting color, transition or caption filters.
    const auto& state=timeline.state();
    bool interim=busy && !restricted() && !state.hdr && state.captionTrack.empty();
    for (const auto& c:state.clips) {
        if (!interim) break;
        if (c.track<=0 || !state.enabled(c.track)) continue;
        const auto& a=library.at(c.asset);
        const auto transfer=a.metadata["transfer"];
        if (!c.transition.empty() || a.missing || (!c.solid && !typeset::unpack(c.effects).isEmpty()) ||
            (!a.generated && !a.still && (!a.metadata.contains("transfer") || transfer=="smpte2084" || transfer=="arib-std-b67")))
            interim=false;
    }
    renderInfo={{"layer_preview",interim},{"direct_available",!liveMovie.isEmpty()},
        {"hdr_preview",state.hdr && !sdrPreviewFallback},{"color_space",(state.hdr && !sdrPreviewFallback)?"bt2020-hlg":"bt709-sdr"},
        {"status",busy?"building":"idle"}};
    emit previewChanged();
    if (busy) debounce.start(90);
    notify(busy?(liveMovie.isEmpty()?"Building preview…":"Live preview"):"Timeline empty");
}

void Editor::prepare() {
    if (!busy) return;
    if (proxyJob.state()!=QProcess::NotRunning) {debounce.start(25);return;}
    if (parts.empty()) {
        if (wholePreview) parts={{0,duration(),timeline.state().clips}};
        else parts=preview::partition(timeline.state(),library);
    }
    renderPart();
}

void Editor::renderPart() {
    if (parts.empty()) {previewFailed("Empty render plan");return;}
    const auto encoder=previewEncoders.first();
    const int index=int(rendered.size());
    const bool segmented=parts.size()>1;
    const bool hdrPreview=timeline.state().hdr && !sdrPreviewFallback;
    joining=index==parts.size();
    renderInfo["segments"]=parts.size();
    renderInfo["hdr_preview"]=hdrPreview;
    renderInfo["color_space"]=hdrPreview?"bt2020-hlg":"bt709-sdr";
    renderInfo["encoder"]=hdrPreview?(encoder.isEmpty()?"libx265":("hevc_"+encoder)):(encoder.isEmpty()?"libx264":("h264_"+encoder));
    renderInfo["cache_hits"]=cacheHits;
    renderInfo["completed"]=index;
    jobGeneration=generation;
    pendingFile=cache.filePath(QString("work-%1").arg(generation)+(segmented && !joining?".mov":".mp4"));
    QFile::remove(pendingFile);
    QStringList args;
    if (joining) {
        args=preview::join(parts,rendered,fps(),cache.filePath("join.txt"),pendingFile);
        finishedFile=cache.filePath(QString("preview-%1.mp4").arg(generation));
    } else {
        const auto& part=parts.at(index);
        const auto& source=timeline.state();
        gc::State slice;
        if (segmented) {
            slice.rate=source.rate;slice.width=source.width;slice.height=source.height;
            slice.hdr=source.hdr;
            slice.tracks=source.tracks;
            slice.clips=part.clips;
        }
        auto graph=cache.filePath("preview.txt");
        args=media::render(segmented?slice:source,library,true,graph,pendingFile,false,
            {{"backend",encoder},{"sdr_preview",sdrPreviewFallback}},segmented?part.end-part.begin:0);
        if (args.empty()) {previewFailed("Preview cache unavailable");return;}
        auto key=preview::fingerprint(args,graph);
        if (key.isEmpty()) {previewFailed("Cannot read preview graph");return;}
        finishedFile=cache.filePath("part-"+key+(segmented?".mov":".mp4"));
        if (QFileInfo(finishedFile).size()>0) {
            ++cacheHits;
            renderInfo["cache_hits"]=cacheHits;
            if (!segmented) {publishPreview(finishedFile);return;}
            rendered.append(finishedFile);
            debounce.start(0);
            return;
        }
    }
    if (args.empty()) {previewFailed("Could not assemble preview");return;}
    if (segmented && liveMovie.isEmpty()) notify(joining?"Joining preview…":QString("Building preview · %1/%2").arg(index+1).arg(parts.size()));
    proxyJob.start(media::tool("ffmpeg"),args);
}

void Editor::finishPart(bool ok) {
    const auto error=QString::fromUtf8(proxyJob.readAllStandardError()).right(220);
    if (jobGeneration!=generation || !busy) {
        QFile::remove(pendingFile);
        return;
    }
    if (!ok || QFileInfo(pendingFile).size()<=0) {
        QFile::remove(pendingFile);
        if (!joining && previewEncoders.size()>1) {
            // Never concatenate segments made with different codec configurations.
            previewEncoders.removeFirst();
            cacheHits=0;rendered.clear();debounce.start(0);
        } else if (!wholePreview && parts.size()>1) {
            wholePreview=true;
            parts.clear();rendered.clear();cacheHits=0;debounce.start(0);
        } else if (timeline.state().hdr && !sdrPreviewFallback) {
            sdrPreviewFallback=true;
            wholePreview=false;
            parts.clear();rendered.clear();cacheHits=0;debounce.start(0);
        } else previewFailed(error.isEmpty()?"Check FFmpeg or free disk space":error);
        return;
    }
    if (!QFile::rename(pendingFile,finishedFile)) {
        QFile::remove(pendingFile);
        previewFailed("Cannot publish preview");return;
    }
    if (joining || parts.size()==1) {publishPreview(finishedFile);return;}
    rendered.append(finishedFile);
    debounce.start(0);
}

void Editor::previewFailed(QString reason) {
    busy=false;
    renderInfo["status"]="failed";
    parts.clear();rendered.clear();
    notify("Preview failed · "+reason);
}

void Editor::publishPreview(QString file) {
    busy=false;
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
    parts.clear();rendered.clear();
    notify("Preview ready");
}
