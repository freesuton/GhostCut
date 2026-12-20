#include "Editor.h"
#include "Typeset.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QPainter>
#include <QDateTime>
#include <cmath>

namespace {
QString transcriptPath(const Asset& a) {
    const QFileInfo info(a.path);
    auto token=info.canonicalFilePath().toUtf8()+'\0'+QByteArray::number(info.size())+'\0'+QByteArray::number(info.lastModified().toMSecsSinceEpoch());
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)+"/speech-base-v1");
    dir.mkpath(".");
    return dir.filePath(QString::fromLatin1(QCryptographicHash::hash(token,QCryptographicHash::Sha256).toHex())+".json");
}
bool cached(Asset& a) {
    if(a.missing)return false;
    if(!a.words.isEmpty()) return true;
    QFile file(transcriptPath(a));
    if(file.open(QIODevice::ReadOnly)) a.words=QJsonDocument::fromJson(file.readAll()).array();
    return !a.words.isEmpty();
}
QJsonArray corrections(const gc::State& state,int asset) {
    auto it=state.captionFixes.find(asset);
    return it==state.captionFixes.end()?QJsonArray{}:QJsonDocument::fromJson(QByteArray::fromStdString(it->second)).array();
}
}

bool Editor::loadTranscript(int asset) {
    return asset>=0 && asset<library.size() && cached(library[asset]);
}

std::set<int> Editor::speechTargets() const {
    const auto& s=timeline.state();
    std::set<int> targets,links;
    bool defaults=s.selected.empty() || s.selected.size()==s.clips.size();
    for (auto& c:s.clips) if(c.link && s.selected.contains(c.id)) links.insert(c.link);
    for (auto& c:s.clips) if(c.track<0 && !s.locked(c.track) && !library.at(c.asset).missing &&
        (defaults?library.at(c.asset).video:(s.selected.contains(c.id)||links.contains(c.link)))) targets.insert(c.id);
    if(defaults && targets.empty() && !s.selected.empty())
        for(auto& c:s.clips) if(c.track<0 && !s.locked(c.track) && !library.at(c.asset).missing) targets.insert(c.id);
    return targets;
}
bool Editor::canCaption() const {return !restricted() && !speechTargets().empty();}
bool Editor::allCaptioned() const {
    auto ids=speechTargets();
    if(ids.empty() || !timeline.state().selected.size()) return false;
    for (auto& c:timeline.state().clips) if(ids.contains(c.id) && !c.captioned) return false;
    return true;
}
void Editor::toggleCaptions() {
    if(restricted() || transcribing())return;
    auto ids=speechTargets();
    if(allCaptioned()) {
        auto s=timeline.state();
        for (auto& c:s.clips) if(ids.contains(c.id)) c.captioned=false;
        if(timeline.commit(std::move(s)))edit();
        return;
    }
    pendingCaptions=ids;
    restoreSpeech();
}
void Editor::restoreSpeech() {
    if (restricted() || transcribing()) return;
    for(auto& c:timeline.state().clips) if(c.captioned || pendingCaptions.contains(c.id)) {
        auto& a=library[c.asset];
        if (!a.missing && !speechQueue.contains(c.asset) && !cached(a)) speechQueue.enqueue(c.asset);
    }
    if(!speechQueue.empty() || !pendingCaptions.empty()) nextSpeech();
}
void Editor::cancelSpeech() {
    if(speechJob) {
        speechJob->disconnect(this);
        speechJob->kill();speechJob->waitForFinished();speechJob->deleteLater();speechJob=nullptr;
    }
    speechQueue.clear();pendingCaptions.clear();
    QFile::remove(cache.filePath("speech.wav"));QFile::remove(cache.filePath("result.json"));
    notify("Caption analysis cancelled");
}
void Editor::speechFailed(QString reason) {
    cancelSpeech();emit problem(reason);
}
void Editor::nextSpeech() {
    if(speechQueue.empty()) {
        auto s=timeline.state();
        for(auto& c:s.clips) if(pendingCaptions.contains(c.id) && !s.locked(c.track) && !library.at(c.asset).words.isEmpty()) c.captioned=true;
        pendingCaptions.clear();
        if(timeline.commit(std::move(s)))edit();
        else {emit changed();rebuild();}
        return;
    }
    int idx=speechQueue.head();
    const QString path=library.at(idx).path;
    QString bin=QCoreApplication::applicationDirPath()+"/";
    QString engine=bin+"whisper-cli";
#ifdef Q_OS_WIN
    engine+=".exe";
#endif
    QString model=bin+"speech.bin";
    if (!QFile::exists(engine) || !QFile::exists(model)) {
        speechFailed("Local speech files are missing. Reinstall GhostCut Dev to enable captions.");return;
    }
#ifdef Q_OS_WIN
    // Some CLI builds only accept narrow argv. Keep every CLI argument ASCII
    // even when the Windows user profile or installation directory is Unicode.
    if(model.toLatin1()!=model.toUtf8() || model.contains('?')) {
        const QString local=cache.filePath("speech.bin");
        if (!QFile::exists(local) && !QFile::copy(model,local)) {
            speechFailed("Could not stage the local speech model. Check free disk space.");return;
        }
        model="speech.bin";
    }
#endif
    notify("Listening · "+QFileInfo(path).fileName());
    auto job=new QProcess(this);speechJob=job;
    job->setWorkingDirectory(cache.path());
    job->setStandardOutputFile(QProcess::nullDevice());
    job->setStandardErrorFile(QProcess::nullDevice());
    connect(job,&QProcess::errorOccurred,this,[this](auto err){
        if(err==QProcess::FailedToStart)speechFailed("Could not start the local speech engine.");
    });
    connect(job,&QProcess::finished,this,[this,idx,path,job,engine,model,decoded=false](int code,QProcess::ExitStatus status) mutable {
        if (code || status!=QProcess::NormalExit || library.at(idx).path!=path) {
            speechFailed("Could not analyze this audio. Check the source and try again.");return;
        }
        if(!decoded) {
            decoded=true;
            job->start(engine,{"-m",model,"-l","auto","-oj","-ml","1","-sow","-np","-t","4","-f","speech.wav","-of","result"});
            return;
        }
        QFile::remove(cache.filePath("speech.wav"));
        QFile file(cache.filePath("result.json"));file.open(QIODevice::ReadOnly);
        auto rows=QJsonDocument::fromJson(file.readAll()).object()["transcription"].toArray();
        file.close();file.remove();
        QJsonArray words;
        for(auto value:rows) {
            auto row=value.toObject(),time=row["offsets"].toObject();
            QString text=row["text"].toString().trimmed();
            int a=time["from"].toInt(),b=time["to"].toInt();
            if(text.isEmpty() || b<=a || text=="[BLANK_AUDIO]")continue;
            words.append(QJsonObject{{"start",a/1000.},{"end",b/1000.},{"text",text}});
        }
        if(words.isEmpty()) {speechFailed("No speech was detected in "+QFileInfo(path).fileName()+".");return;}
        library[idx].words=words;
        QSaveFile save(transcriptPath(library[idx]));
        if(save.open(QIODevice::WriteOnly)) {save.write(QJsonDocument(words).toJson(QJsonDocument::Compact));save.commit();}
        speechJob=nullptr;job->deleteLater();speechQueue.dequeue();nextSpeech();
    });
    job->start(media::tool("ffmpeg"),{"-v","error","-nostdin","-y","-protocol_whitelist","file","-i",path,
        "-vn","-ar","16000","-ac","1","-c:a","pcm_s16le","speech.wav"});
}

void Editor::removeCaptionTrack() {
    if (restricted()) return;
    if(transcribing())cancelSpeech();
    auto s=timeline.state();
    for(auto& c:s.clips)c.captioned=false;
    if(timeline.commit(std::move(s)))edit();
}
QVariantMap Editor::captionTrack() const {
    const auto& s=timeline.state();
    if (s.captionTrack.empty()) return {};
    return {{"hidden",typeset::unpack(s.captionTrack)["hidden"].toBool()},{"style",typeset::captionStyle(s).toVariantMap()}};
}
void Editor::setCaptionStyle(QVariantMap patch) {
    auto s=timeline.state();
    if(restricted() || s.captionTrack.empty())return;
    auto track=typeset::unpack(s.captionTrack);
    if(patch.contains("hidden"))track["hidden"]=patch.take("hidden").toBool();
    track["style"]=typeset::patch(typeset::captionStyle(s),patch);
    s.captionTrack=typeset::pack(track);
    if(timeline.commit(std::move(s)))edit();
}

QVariantList typeset::blocks(const gc::State& s,const QList<Asset>& assets) {
    QVariantList result;
    for(const auto& c:s.clips) if(c.captioned && c.track<0) {
        QMap<int,QJsonObject> fixes;
        for(auto v:corrections(s,c.asset)) fixes[qRound(v.toObject()["start"].toDouble()*1000)]=v.toObject();
        QVariantList words;
        QString phrase;
        int start=0,end=0;
        auto flush=[&] {
            if(words.empty())return;
            QString id=QString::number(c.id)+"@"+QString::number(words.first().toMap()["source"].toInt());
            result.append(QVariantMap{{"key",id},{"asset",c.asset},{"start",start},{"end",end},{"text",phrase},{"words",words}});
            words.clear();phrase.clear();
        };
        auto transcript=assets.at(c.asset).words;
        for(int n=0;n<transcript.size();++n) {
            auto value=transcript.at(c.clock.reverse?transcript.size()-1-n:n);
            auto w=value.toObject();
            int source=qRound(w["start"].toDouble()*1000);
            double first=w["start"].toDouble(),last=w["end"].toDouble();
            if(c.clock.reverse) {std::swap(first,last);first=c.sourceLength/s.rate-first;last=c.sourceLength/s.rate-last;}
            int a=qRound(c.clock.span(c.in/s.rate,first)*s.rate)+c.start,b=qRound(c.clock.span(c.in/s.rate,last)*s.rate)+c.start;
            if(b<=c.start || a>=c.end())continue;
            a=std::max(c.start,a);b=std::min(c.end(),std::max(a+1,b));
            auto fix=fixes.value(source);
            QString text=fix.value("text").toString(w["text"].toString());
            if (fix["merged"].toBool() && !words.empty()) {
                auto prev=words.last().toMap();
                auto sources=prev["sources"].toList();sources.append(source);
                prev["sources"]=sources;prev["end"]=b;words.last()=prev;end=b;continue;
            }
            if(text.isEmpty()) continue;
            if(!words.empty() && (a-end>=.5*s.rate || b-start>2.6*s.rate || phrase.size()+1+text.size()>26)) flush();
            if(words.empty())start=a;
            else {
                auto cjk=[](QChar ch) {
                    const auto script=ch.script();
                    return script==QChar::Script_Han || script==QChar::Script_Hiragana ||
                        script==QChar::Script_Katakana || (ch.unicode()>=0x3000 && ch.unicode()<=0x303f) ||
                        (ch.unicode()>=0xff01 && ch.unicode()<=0xff60);
                };
                if(!cjk(phrase.back()) && !cjk(text.front()) && !text.front().isPunct())phrase+=" ";
            }
            words.append(QVariantMap{{"start",a},{"end",b},{"source",source},{"sources",QVariantList{source}},
                {"at",int(phrase.size())},{"text",text}});
            phrase+=text;end=b;
        }
        flush();
    }
    std::stable_sort(result.begin(),result.end(),[](auto a,auto b){return a.toMap()["start"].toInt()<b.toMap()["start"].toInt();});
    for(int i=int(result.size())-2;i>=0;--i) {
        auto b=result[i].toMap();
        int end=std::min(b["end"].toInt(),result[i+1].toMap()["start"].toInt());
        if(end<=b["start"].toInt()) result.removeAt(i);
        else {b["end"]=end;result[i]=b;}
    }
    return result;
}
QVariantList Editor::captions() const {return typeset::blocks(timeline.state(),library);}
void typeset::fixCaption(gc::State& s,QVariantMap b,QString text) {
    int index=b["asset"].toInt();
    QMap<int,QJsonObject> fixes;
    for(auto val:corrections(s,index)) fixes[qRound(val.toObject()["start"].toDouble()*1000)]=val.toObject();
    QVariantList sources;
    for(auto word:b["words"].toList()) sources+=word.toMap()["sources"].toList();
    auto split=text.simplified().split(' ',Qt::SkipEmptyParts);
    for(int i=0;i<sources.size();++i) {
        int at=sources[i].toInt();
        bool merged=split.size()!=sources.size() && i>0;
        fixes[at]={{"start",at/1000.},{"text",split.size()==sources.size()?split[i]:i?QString():text.trimmed()},{"merged",merged && !split.empty()}};
    }
    QJsonArray out;for(auto val:fixes)out.append(val);
    s.captionFixes[index]=QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString();
}
void Editor::setCaptionText(QString key,QString text) {
    if(restricted())return;
    auto s=timeline.state();
    for(auto v:captions()) {
        auto b=v.toMap();
        if(b["key"]!=key || b["text"]==text)continue;
        typeset::fixCaption(s,b,text);
        if(timeline.commit(std::move(s)))edit();
        return;
    }
}

// A single timed image stream keeps the Windows command line short even when
// every spoken word needs a different highlight. Only generated file names enter it.
QString typeset::captionStream(const gc::State& s,const QList<Asset>& assets,QSize frame,int frames,QString graph) {
    auto style=captionStyle(s);
    QMap<int,QJsonObject> cues;
    cues[0]={};
    for(auto value:blocks(s,assets)) {
        auto block=value.toMap();
        const QString phrase=block["text"].toString();
        for(auto word:block["words"].toList()) {
            auto w=word.toMap();auto paint=style;
            int offset=w["at"].toInt(),length=w["text"].toString().size();
            paint["string"]=style["reveal"].toBool()?phrase.left(offset+length):phrase;
            paint["highlightAt"]=offset;paint["highlightLength"]=length;
            if(w["start"].toInt()>=block["end"].toInt())break;
            cues[w["start"].toInt()]=paint;
            if (!style["highlight"].toBool() && !style["reveal"].toBool()) break;
        }
        cues[block["end"].toInt()]={};
    }
    cues[frames]={};
    auto dir=QFileInfo(graph).absoluteDir();
    QString name=graph+".ffconcat";
    QFile list(name);
    if(!list.open(QIODevice::WriteOnly|QIODevice::Truncate))return {};
    list.write("ffconcat version 1.0\n");
    for(auto it=cues.cbegin();it!=cues.cend();++it) {
        auto paint=it.value();
        auto seed=QJsonDocument(paint).toJson(QJsonDocument::Compact)+QByteArray::number(frame.width())+"x"+QByteArray::number(frame.height());
        auto file="caption-"+QCryptographicHash::hash(seed,QCryptographicHash::Sha256).toHex()+".png";
        auto path=dir.filePath(QString::fromLatin1(file));
        if(!QFile::exists(path)) {
            QImage image(frame,QImage::Format_ARGB32_Premultiplied);
            if(image.isNull())return {};
            image.fill(Qt::transparent);
            if(!paint.isEmpty()) {
                auto glyph=raster(paint,frame,dir.path());
                if(glyph.path.isEmpty())return {};
                auto align=paint["align"].toString();
                double anchor=align=="left"?0:align=="right"?1:.5;
                int x=qRound(paint["x"].toDouble(.07+.86*anchor)*frame.width()-anchor*glyph.size.width());
                int y=qRound(paint["y"].toDouble(.78)*frame.height()-glyph.size.height()/2.);
                QPainter p(&image);p.drawImage(x,y,QImage(glyph.path));
            }
            if(!image.save(path,"PNG",95)) return {};
        }
        list.write("file "+file+"\noption framerate 1000\n");
        auto next=std::next(it);
        if(next!=cues.cend())list.write("duration "+QByteArray::number((next.key()-it.key())/s.rate,'f',9)+"\n");
    }
    return list.flush()?name:QString();
}
