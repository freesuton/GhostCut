#include "Analysis.h"
#include "Editor.h"
#include "Typeset.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QStandardPaths>
#include <QDateTime>
#include <QFile>
#include <algorithm>
#include <cmath>
#include <mutex>
#include <chrono>

namespace {
using namespace analysis;
QString stamp(const QString& file) {
    QFileInfo f(file);
    QByteArray id=f.absoluteFilePath().toUtf8()+'\0'+QByteArray::number(f.size())+':'+QByteArray::number(f.lastModified().toMSecsSinceEpoch());
    return QCryptographicHash::hash(id,QCryptographicHash::Sha256).toHex();
}
QString root(const Request& r) {
    return QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+"/BandIt-v2-fp32-r2/"+r.key.section('/',0,0);
}
bool valid(QString dir,qint64 count) {
    // gc-separate writes standard interleaved float WAVs, 8 bytes per frame.
    for(auto name:{"/voice.wav","/background.wav"}) {
        QFile f(dir+name);
        if(!f.open(QIODevice::ReadOnly) || f.size()!=count*8+44 || f.read(4)!="RIFF")return false;
    }
    return true;
}
QString decimal(double value) {return QString::number(value,'f',9);}
void separateAudio(const Request& r,std::function<void(int)> report) {
    // One model at a time across tabs. Check the disk cache after acquiring
    // the slot so two documents requesting the same audio can share a result.
    static std::timed_mutex slot;
    std::unique_lock lock(slot,std::defer_lock);
    while(!lock.try_lock_for(std::chrono::milliseconds(50)))
        if(QThread::currentThread()->isInterruptionRequested())throw QString("Cancelled");
    qint64 origin;
    if(!stem(r,"voice",origin).isEmpty())return;
    auto bin=QCoreApplication::applicationDirPath()+"/";
#ifdef Q_OS_WIN
    auto worker=bin+"gc-separate.exe";
#else
    auto worker=bin+"gc-separate";
#endif
    auto graph=bin+"BandIt-v2.onnx";
#ifdef Q_OS_MACOS
    if(QFileInfo::exists(bin+"BandIt-v2-mac.onnx"))graph=bin+"BandIt-v2-mac.onnx";
#endif
    if(!QFileInfo::exists(worker) || !QFileInfo::exists(graph))throw QString("Missing local BandIt model or gc-separate worker.");
    const auto n=r.last-r.first;
    if(n<=0 || n>536870895)throw QString("Audio interval exceeds WAV limits. Split the clip.");
    auto dir=root(r);
    if(!QDir().mkpath(dir))throw QString("Cannot create audio cache.");
    QTemporaryDir temp(dir+"/part-XXXXXX");
    if(!temp.isValid())throw QString("Cannot write audio cache.");
    const auto input=temp.filePath("input.wav");
    execute(media::tool("ffmpeg"),{"-nostdin","-v","error","-protocol_whitelist","file",
        "-ss",decimal(r.first/48000.),"-t",decimal(n/48000.),"-i",r.source,"-map","0:a:0",
        "-af","aresample=48000:first_pts=0,apad,atrim=end_sample="+QString::number(n),
        "-ac","2","-c:a","pcm_f32le",input},{});
    report(5);
    QByteArray buffer;
    execute(worker,{graph,input,temp.filePath("voice.wav"),temp.filePath("background.wav")},[&](auto bytes){
        buffer+=bytes;
        while(buffer.contains('\n')){
            auto i=buffer.indexOf('\n');
            report(std::clamp(5+qRound(buffer.left(i).toDouble()*93),5,98));
            buffer.remove(0,i+1);
        }
    });
    if(!QFile::remove(input) || !valid(temp.path(),n))throw QString("Incomplete audio separation. Check disk space.");
    const auto dest=dir+"/"+r.key.section('/',1);
    if(!valid(dest,n)){
        if(QFileInfo::exists(dest))QDir(dest).removeRecursively();
        if(!QDir().rename(temp.path(),dest) && !valid(dest,n))throw QString("Cannot publish separated audio.");
    }
}
}

namespace analysis {
Request interval(const gc::Clip& c,const Asset& a,double rate,fx::Edge edge) {
    Request r;
    r.video=c.track>0;r.id=c.id;r.asset=c.asset;r.source=a.path;r.uid=a.metadata["id"].toString();
    double start=c.sourceAt(-edge.lead,rate),stop=c.sourceAt(c.length+edge.tail,rate);
    if(c.clock.reverse){std::swap(start,stop);start=c.sourceLength-start;stop=c.sourceLength-stop;}
    const auto pad=r.video?0:12000;
    r.first=std::max<qint64>(0,qRound64(start*48000/rate)-pad);
    r.last=std::min(qRound64(c.sourceLength*48000./rate),qRound64(stop*48000/rate)+pad);
    r.key=stamp(a.path)+"/"+QString::number(r.first)+"-"+QString::number(r.last);
    r.fps=a.metadata["fps"].toDouble();
    if(r.fps<1 || r.fps>240)r.fps=rate;
    r.aspect=a.metadata["width"].toDouble()/std::max(1.,a.metadata["height"].toDouble());
    return r;
}

QString stem(const Request& r,QString mode,qint64& origin) {
    if(mode!="voice" && mode!="background")return {};
    QDir dir(root(r));
    QString chosen;
    qint64 best=std::numeric_limits<qint64>::max();
    for(const auto& name:dir.entryList(QDir::Dirs|QDir::NoDotAndDotDot|QDir::NoSymLinks,QDir::Name)) {
        auto range=name.split('-');
        if(range.size()!=2)continue;
        bool ok=false;
        auto lo=range.first().toLongLong(&ok);
        if(!ok || lo<0 || lo>r.first)continue;
        auto hi=range.last().toLongLong(&ok);
        if(!ok || hi<r.last || hi-lo>=best || hi-lo>536870895 || !valid(dir.filePath(name),hi-lo))continue;
        origin=lo;best=hi-lo;chosen=dir.filePath(name)+"/"+mode+".wav";
    }
    return chosen;
}

QList<Request> pending(const gc::State& state,const QList<Asset>& assets) {
    QList<Request> list;
    auto plan=fx::overlaps(state,state.clips);
    QSet<QString> seen;
    for(auto& c:state.clips)if(c.usesStem() && !assets.at(c.asset).missing) {
        auto r=interval(c,assets.at(c.asset),state.rate,plan[c.id]);
        qint64 origin;
        if(!seen.contains(r.key) && stem(r,"voice",origin).isEmpty())list.append(r);
        seen.insert(r.key);
    }
    std::sort(list.begin(),list.end(),[](const Request& a,const Request& b){return a.last-a.first>b.last-b.first;});
    return list;
}

void execute(QString program,QStringList args,Bytes consume) {
    QProcess p;
    p.start(program,args);
    if(!p.waitForStarted(5000))throw QString("Cannot start ")+QFileInfo(program).fileName();
    try {
        do {
            p.waitForReadyRead(40);
            if(QThread::currentThread()->isInterruptionRequested())throw QString("Cancelled");
            if(consume)consume(p.readAllStandardOutput());
        }while(p.state()!=QProcess::NotRunning);
        if(p.exitCode() || p.exitStatus()!=QProcess::NormalExit)
            throw QFileInfo(program).fileName()+" failed. "+QString::fromUtf8(p.readAllStandardError()).right(240);
    } catch(...) {
        p.kill();p.waitForFinished();throw;
    }
}

void Job::run() {
    try {
        int last=-1;
        auto report=[&](int pct){if(pct!=last){last=pct;emit progressed(pct);}};
        if(request.video)result=stabilize(request,report,cacheHit);
        else separateAudio(request,report);
    }catch(const QString& message){error=message;}
    catch(const std::exception& e){error=QString::fromUtf8(e.what());}
    catch(...){error="Analysis failed.";}
}

bool load(gc::Clip& c,QJsonObject obj,QString kind) {
    if(obj["voiceIsolation"].isObject()) {
        auto v=obj["voiceIsolation"].toObject();
        QString mode=v["mode"].toString();
#ifndef GC_AUDIO_READY
        return false;
#endif
        if(kind!="audio" || !v["on"].isBool())return false;
        if(mode.isEmpty() && v["amount"].isDouble()) {
            c.voiceAmount=v["amount"].toDouble();
            if(c.voiceAmount<0 || c.voiceAmount>100)return false;
            mode="voice";
        }
        if(mode!="voice" && mode!="background")return false;
        c.separationOn=v["on"].toBool();
        c.separation=mode.toStdString();
    }
    if(obj["stabilization"].isObject()){
        auto path=obj["stabilization"].toObject();
        if(kind!="video" || path["asset"].toString().compare(obj["assetID"].toString(),Qt::CaseInsensitive) ||
           path["samples"].toArray().empty() || path["zoom"].toDouble()<=0 ||
           path["end"].toDouble()<=path["start"].toDouble())return false;
        c.stabilization=std::make_shared<const gc::CameraPath>(path);
    }
    return true;
}

void save(const gc::Clip& c,QJsonObject& obj) {
    if(c.separation.empty())obj.remove("voiceIsolation");
    else {
        QJsonObject isolation{{"on",c.separationOn},{"amount",c.voiceAmount<0?100:c.voiceAmount}};
        if(c.voiceAmount<0)isolation["mode"]=QString::fromStdString(c.separation);
        obj["voiceIsolation"]=isolation;
    }
    if(!c.stabilization)obj.remove("stabilization");
    else {
        auto path=c.stabilization->data;
        path["asset"]=obj["assetID"];
        obj["stabilization"]=path;
    }
}
}

namespace {
std::set<int> soundSelection(const gc::State& s) {
    std::set<int> links,ids;
    for(auto& c:s.clips)if(c.track>0 && c.link && s.selected.contains(c.id))links.insert(c.link);
    for(auto& c:s.clips)if(c.track<0 && (s.selected.contains(c.id) || links.contains(c.link)))ids.insert(c.id);
    return ids;
}
bool matches(const Request& r,const gc::State& s,const QList<Asset>& library) {
    for(auto& c:s.clips)if(c.id==r.id && c.asset==r.asset && !c.fixed() && !s.locked(c.track))
        return interval(c,library.at(c.asset),s.rate).key==r.key;
    return false;
}
}

QVariantMap Editor::analysis() const {
    const auto& s=timeline.state();
    auto sounds=soundSelection(s);
    QString mode;
    bool locked=false,first=true;
    for(auto& c:s.clips)if(sounds.contains(c.id)){
        locked|=s.locked(c.track);
        auto current=c.usesStem()?QString::fromStdString(c.separation):QString();
        mode=first || mode==current?current:"mixed";
        first=false;
    }
    const auto* next=activeJob?&activeJob->request:analysisQueue.empty()?nullptr:&analysisQueue.head();
    const bool zh=QLocale::system().language()==QLocale::Chinese;
    QVariantList activeAudioIds,queuedAudioIds,failedAudioIds;
    const QString activeAudioKey=(activeJob && !activeJob->request.video)?activeJob->request.key:QString();
    QSet<QString> queuedAudioKeys;
    for (const auto& r:analysisQueue) if (!r.video) queuedAudioKeys.insert(r.key);
    if (!activeAudioKey.isEmpty() || !queuedAudioKeys.isEmpty() || !analysisErrors.isEmpty()) {
        auto plan=fx::overlaps(s,s.clips);
        for (const auto& c:s.clips) if (c.track<0 && c.usesStem()) {
            const auto key=interval(c,library.at(c.asset),s.rate,plan[c.id]).key;
            if (!activeAudioKey.isEmpty() && key==activeAudioKey) activeAudioIds.append(c.id);
            else if (queuedAudioKeys.contains(key)) queuedAudioIds.append(c.id);
            if (analysisErrors.contains(key)) failedAudioIds.append(c.id);
        }
    }
#ifndef GC_AUDIO_READY
    first=true;
#endif
    return {{"sound",!first},{"locked",locked},{"mode",mode},{"zh",zh},{"progress",progress},
        {"activeAudioIds",activeAudioIds},{"queuedAudioIds",queuedAudioIds},{"failedAudioIds",failedAudioIds},
        {"audioError",analysisErrors.isEmpty()?QString():analysisErrors.first()},{"cameraError",cameraError},
        {"kind",next?(next->video?"video":"audio"):""},{"adjusting",next?(next->video && next->adjust):false},
        {"count",analysisQueue.size()+(activeJob?1:0)},
        {"id",next?next->id:0},{"title",zh?"音频分离":"Audio Separation"},
        {"voice",zh?"只保留人声":"Keep Voice Only"},{"background",zh?"只保留背景音":"Keep Background Only"},
        {"original",zh?"还原原声":"Restore Original Audio"}};
}

void Editor::separate(QString mode) {
    if(restricted() || (!mode.isEmpty() && mode!="voice" && mode!="background"))return;
    auto next=timeline.state();
    auto ids=soundSelection(next);
    for(auto& c:next.clips)if(ids.contains(c.id)){
        if(next.locked(c.track))return;
        c.clearSeparation();
        c.separation=mode.toStdString();
    }
    if(timeline.commit(std::move(next)))edit();
}

void Editor::stabilize(QString action,QVariantMap options) {
    if(restricted())return;
    auto next=timeline.state();
    const auto targets=action=="range"?pendingRanges:next.selected;
    if(action=="range")pendingRanges.clear();
    bool direct=action=="reset" || action=="toggle";
    if(!direct && action!="start" && action!="adjust" && action!="range")return;
    QHash<int,QJsonObject> pendingSettings;
    if(!direct && action!="range" && activeJob && activeJob->request.video) {
        if (action=="adjust" && activeJob->request.adjust) {
            if (targets.contains(activeJob->request.id)) pendingSettings[activeJob->request.id]=activeJob->request.settings;
            activeJob->request.cancelled=true;
            activeJob->requestInterruption();
            for (const auto& q:analysisQueue) if (q.video && q.adjust && targets.contains(q.id)) pendingSettings[q.id]=q.settings;
            analysisQueue.removeIf([&](const Request& q){return q.video && q.adjust && targets.contains(q.id);});
        } else return;
    }
    cameraError.clear();
    if (!direct) {
        cameraTotal=cameraProcessed=cameraApplied=cameraHits=0;
        cameraFailures.clear();
    }
    for(auto& c:next.clips) {
        if(!targets.contains(c.id) || c.track<0 || c.fixed() || next.locked(c.track))continue;
        const auto& a=library.at(c.asset);
        if(a.still || a.missing || !a.video)continue;
        auto existing=c.stabilization?c.stabilization->data:QJsonObject{};
        if(direct) {
            if(action=="reset")c.stabilization.reset();
            else if(c.stabilization){
                existing["enabled"]=!existing["enabled"].toBool(true);
                c.stabilization=std::make_shared<const gc::CameraPath>(existing);
            }
            continue;
        }
        auto r=interval(c,a,next.rate);
        r.force=options.value("force",false).toBool();
        r.adjust=action=="adjust" || (action=="start" && options.contains("force") && !r.force
            && !existing["motion"].toObject()["steps"].toArray().empty() && summary(c,next.rate)["covers"].toBool());
        if(r.adjust && (existing["motion"].toObject()["steps"].toArray().empty() ||
           !summary(c,next.rate)["covers"].toBool()))continue;
        r.existing=existing;
        r.settings=pendingSettings.contains(c.id)?pendingSettings.value(c.id):existing["settings"].toObject();
        for(auto it=options.cbegin();it!=options.cend();++it)if(it.key()!="force")r.settings[it.key()]=QJsonValue::fromVariant(it.value());
        r.agent=agentInitiator;
        analysisQueue.enqueue(r);
        ++cameraTotal;
    }
    if(direct && timeline.commit(std::move(next)))edit();
    else {emit analysisChanged();runAnalysis();}
}

void Editor::syncAnalysis() {
    if(restricted())return;
    const auto& state=timeline.state();
    const auto audio=analysis::pending(state,library);
    QSet<QString> needed;
    for(const auto& r:audio)needed.insert(r.key);
    if(activeJob) {
        const auto& r=activeJob->request;
        if(r.video?!matches(r,state,library):!needed.contains(r.key)){
            activeJob->request.cancelled=true;
            activeJob->requestInterruption();
        }
    }
    analysisErrors.removeIf([&](auto i){return !needed.contains(i.key());});
    QMap<QString,QString> owners;
    for (const auto& r:analysisQueue) if (!r.video) owners[r.key]=r.agent;
    analysisQueue.removeIf([&](const Request& r){return !r.video || !matches(r,state,library);});
    for(auto r:audio)if(!analysisErrors.contains(r.key) &&
        !(activeJob && !activeJob->request.video && activeJob->request.key==r.key && !activeJob->isInterruptionRequested()))
    {
        r.agent=owners.value(r.key,agentInitiator);
        analysisQueue.enqueue(r);
    }
    if(!activeJob && !analysisQueue.empty())analysisTimer.start(180);
    emit analysisChanged();
}

void Editor::runAnalysis() {
    if(activeJob || analysisQueue.isEmpty())return;
    auto r=analysisQueue.dequeue();
    progress=0;
    auto* job=activeJob=new Job(r,this);
    connect(job,&Job::progressed,this,[this,job](int pct){
        if(activeJob==job){progress=pct;emit analysisChanged();}
    });
    connect(job,&QThread::finished,this,&Editor::completeAnalysis);
    job->start(QThread::LowPriority);
    emit analysisChanged();
}

void Editor::completeAnalysis() {
    auto* job=activeJob;
    activeJob=nullptr;progress=0;
    job->deleteLater();
    const auto& r=job->request;
    const auto agentFinished=[&](QString state) {
        if (!r.agent.isEmpty()) emit agentAnalysisFinished(r.agent,r.video?"stabilization":"audio_separation",state);
    };
    if(r.cancelled){agentFinished("cancelled");emit analysisChanged();runAnalysis();return;}
    if (r.video) {
        ++cameraProcessed;
        if (job->cacheHit) ++cameraHits;
    }
    if(!job->error.isEmpty() && job->error!="Cancelled") {
        if(r.video){cameraError=job->error;cameraFailures[r.id]=job->error;}
        else analysisErrors[r.key]=job->error;
    }else if(job->error.isEmpty() && !r.video) {
        rebuild();
    }else if(job->error.isEmpty() && !job->result.empty() && matches(r,timeline.state(),library)){
        auto next=timeline.state();
        for(auto& c:next.clips)if(c.id==r.id) {
            auto path=c.stabilization?c.stabilization->data:QJsonObject{};
            if(path!=r.existing)break;
            c.stabilization=std::make_shared<const gc::CameraPath>(job->result);
            if(timeline.commit(std::move(next))) {++cameraApplied;edit();}
            break;
        }
    }
    agentFinished(job->error=="Cancelled"?"cancelled":!job->error.isEmpty()?"failed":
        r.video && !cameraFailures.isEmpty()?"partial":"completed");
    emit analysisChanged();
    runAnalysis();
    if(waitingExport && !activeJob && analysisQueue.isEmpty()){
        auto request=*waitingExport;
        waitingExport.reset();exportingNow=false;
        if(!analysisErrors.empty()){
            exportInfo["status"]="failed";
            notify("Audio separation failed");
            emit problem("Audio separation failed. Retry or restore original audio.");
        }else {
            exportTo(request.url,request.rangeOnly,request.options);
            if (!exportingNow && exportInfo["status"]=="waiting") exportInfo["status"]="failed";
        }
    }
}

void Editor::cancelAnalysis() {
    analysisTimer.stop();
    bool video=activeJob?activeJob->request.video:!analysisQueue.empty() && analysisQueue.head().video;
    if(waitingExport)cancelExport();
    if(activeJob){activeJob->request.cancelled=true;activeJob->requestInterruption();}
    analysisQueue.removeIf([&](const Request& r){return r.video==video;});
    if(!video) {
        auto next=timeline.state();
        auto plan=fx::overlaps(next,next.clips);
        for(auto& c:next.clips)if(!c.separation.empty() && !next.locked(c.track)) {
            auto r=interval(c,library.at(c.asset),fps(),plan[c.id]);
            qint64 origin;
            if(stem(r,"voice",origin).isEmpty())c.clearSeparation();
        }
        if(timeline.commit(std::move(next)))edit();
    }
    emit analysisChanged();
}
void Editor::retryAnalysis() {analysisErrors.clear();syncAnalysis();}

void Editor::checkStabilizedRanges(bool prompt) {
    const auto& s=timeline.state();
    std::map<int,double> lengths;
    std::set<int> changed;
    bool outside=false;
    for(const auto& c:s.clips)if(c.stabilization && !c.fixed()) {
        auto seconds=(c.sourceAt(c.length,s.rate)-c.in)/s.rate;
        lengths[c.id]=seconds;
        if(!prompt || s.locked(c.track) || !c.stabilization->data["enabled"].toBool(true))continue;
        auto old=stabilizedLengths.find(c.id);
        if(old!=stabilizedLengths.end() && std::abs(old->second-seconds)<.0001)continue;
        changed.insert(c.id);
        outside|=!summary(c,s.rate)["covers"].toBool();
    }
    stabilizedLengths=std::move(lengths);
    if(!changed.empty()){
        pendingRanges=std::move(changed);
        emit rangeChangedForStabilization(int(pendingRanges.size()),outside);
    }
}

QVariantMap Editor::strengthKey(int id,int frame) const {
    for(const auto& c:timeline.state().clips)if(c.id==id)return analysis::strengthKey(c,fps(),frame);
    return {};
}
