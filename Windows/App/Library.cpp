#include "Editor.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QDirIterator>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QSet>

namespace {
bool inside(const QString& dir,const QString& path) {
    return path==dir || path.startsWith(dir.endsWith('/')?dir:dir+"/");
}
QString folderPath(const QJsonValue& f) { return f.toObject()["path"].toString(); }
}

bool Editor::load(const QString& path,const QString& base) {
    if (!project.read(path,base,timeline,library)) {message=project.error;return false;}
    suspended=true;initialSync=true;
    checkStabilizedRanges(false);
    restoreSpeech();
    for (int i=0;i<library.size();++i) thumbnail(i);
    return true;
}

bool Editor::write(const QString& path,const QString& base) {
    if (project.write(path,base,timeline.state(),library)) return true;
    notify(project.error);
    return false;
}

void Editor::suspend() {suspended=true;rebuild();}
void Editor::resume() {
    suspended=false;
    drawNext();
    rebuild();
    if (initialSync) {
        initialSync=false;
        for (auto f:project.folders) {
            auto path=folderPath(f);
            if (QFileInfo(path).isDir() && !QDir(path).isRoot()) reloadFolder(path);
        }
    }
}

int Editor::missing() const {
    int n=0;
    for (int i=0;i<library.size();++i) if (library[i].missing && !timeline.state().removedAssets.contains(i)) ++n;
    return n;
}

QVariantList Editor::folders() const {
    QVariantList list;
    for (auto f:project.folders) if (!timeline.state().removedFolders.contains(folderPath(f).toStdString())) list.append(folderPath(f));
    return list;
}

QString Editor::folderFor(int index) const {
    if (index<0 || index>=library.size()) return {};
    auto path=library[index].path;
    for (auto f:project.folders) if (inside(folderPath(f),path)) return QFileInfo(path).path();
    return {};
}

void Editor::indexScene(int i) {
    if (sceneJob || suspended || i<0 || i>=library.size() || !library.at(i).visuals.isEmpty()) return;
    const auto a=library.at(i);
    sceneJob=std::make_shared<std::atomic_bool>(false);
    emit indexingChanged();
    auto watcher=new QFutureWatcher<QJsonObject>(this);
    connect(watcher,&QFutureWatcherBase::finished,this,[this,i,path=a.path,watcher]{
        auto data=watcher->result();
        watcher->deleteLater();
        sceneJob.reset();
        if (i<library.size() && library.at(i).path==path && library.at(i).visuals.isEmpty())
            library[i].visuals=data;
        emit indexingChanged();
        emit assetsChanged();
    });
    watcher->setFuture(QtConcurrent::run([a,cancel=sceneJob]{
        try {
            auto data=agentmedia::indexVisuals(a,cancel);
            if (!data.isEmpty()) return data;
        } catch (const QString&) {}
        return QJsonObject{{"unavailable",true}};
    }));
}

QVariantList Editor::contents(QString folder,QString query) {
    QVariantList list;
    QMap<QString,int> children;
    auto term=query.simplified();
    auto words=term.split(' ',Qt::SkipEmptyParts);
    int pendingIndex=-1;
    if (folder.isEmpty() && term.isEmpty()) for (auto f:folders()) children[f.toString()]=0;
    for (int i=0;i<library.size();++i) {
        const auto& a=library[i];
        if (a.generated || timeline.state().removedAssets.contains(i)) continue;
        if (!folder.isEmpty() && !inside(folder,a.path)) continue;
        if (!term.isEmpty()) {
#ifdef GC_VISION_READY
            if (!sceneJob && pendingIndex<0 && a.video && !a.missing && a.visuals.isEmpty()) pendingIndex=i;
#endif
            if (!a.name.contains(term,Qt::CaseInsensitive) && agentmedia::matches(a.visuals,words).empty()) continue;
        } else if (folder.isEmpty()) {
            bool linked=false;
            for (auto f:project.folders) if (inside(folderPath(f),a.path)) {
                ++children[folderPath(f)]; linked=true;break;
            }
            if (linked) continue;
        } else {
            auto slash=a.path.indexOf('/',folder.size()+1);
            if (slash>=0) {++children[a.path.left(slash)];continue;}
        }
        list.append(QVariantMap{{"index",i}});
    }
    QVariantList dirs;
    for (auto it=children.begin();it!=children.end();++it) {
        QFileInfo info(it.key());
        if (!term.isEmpty()) continue;
        dirs.append(QVariantMap{{"index",-1},{"path",it.key()},{"name",info.fileName()},
            {"count",it.value()},{"missing",!info.isDir()}});
    }
    if (pendingIndex>=0) QTimer::singleShot(0,this,[this,pendingIndex]{indexScene(pendingIndex);});
    return dirs+list;
}

void Editor::importFolder(QUrl folder) {
    if (restricted() || !folder.isLocalFile() || !QFileInfo(folder.toLocalFile()).isDir()) return;
    QString path=QDir::cleanPath(folder.toLocalFile());
    auto state=timeline.state();
    if (state.removedFolders.erase(path.toStdString())) {
        std::erase_if(state.removedAssets,[&](int i){return inside(path,library[i].path);});
        if (timeline.commit(state)) {emit assetsChanged(); edit(false);}
    }
    for (auto f:project.folders) if (inside(folderPath(f),path)) {reloadFolder(path);return;}
    for (int i=int(project.folders.size())-1;i>=0;--i)
        if (inside(path,folderPath(project.folders.at(i)))) project.folders.removeAt(i);
    project.folders.append(QJsonObject{{"id",Project::uuid()},{"path",path}});
    emit assetsChanged();emit modified();
    reloadFolder(path);
}

void Editor::reloadFolder(QString path) {
    if (restricted()) return;
    bool linked=false;
    for (auto f:project.folders) if (inside(folderPath(f),path)) linked=true;
    if (!linked) return;
    bool refresh=false;
    for (int i=0;i<library.size();++i) {
        auto& a=library[i];
        if (inside(path,a.path) && a.missing==QFileInfo(a.path).isFile()) {
            moved(i,a.path); refresh=true;
        }
    }
    if (refresh) {emit assetsChanged();rebuild();}
    QDirIterator it(path,QDir::Files|QDir::NoSymLinks,QDirIterator::Subdirectories);
    QMimeDatabase mime;
    QStringList files;
    while (it.hasNext()) {
        auto file=it.next();
        if (std::any_of(timeline.state().removedAssets.begin(),timeline.state().removedAssets.end(),
            [&](int i){return library.at(i).path==file;})) continue;
        if (std::any_of(timeline.state().removedFolders.begin(),timeline.state().removedFolders.end(),
            [&](auto& f){return inside(QString::fromStdString(f),file);})) continue;
        if (std::any_of(project.hidden.begin(),project.hidden.end(),[&](auto& h){return inside(h,file);})) continue;
        auto type=mime.mimeTypeForFile(file,QMimeDatabase::MatchExtension).name().section('/',0,0);
        if (type=="video" || type=="audio" || type=="image" ||
            QStringList{"mts","m2ts","mxf","ts","vob","ogg"}.contains(it.fileInfo().suffix().toLower()))
            files.append(file);
    }
    files.sort(Qt::CaseInsensitive);
    QList<QUrl> urls;
    for (auto& file:files) urls.append(QUrl::fromLocalFile(file));
    importFiles(urls);
}

void Editor::moved(int i,QString path) {
    auto& a=library[i];
    a.path=path; a.name=QFileInfo(path).fileName();
    a.missing=!QFileInfo(path).isFile();
    a.words=QJsonArray{};
    a.visuals={};
    a.metadata.remove("transfer");
    if(speechQueue.contains(i))cancelSpeech();
    if(!a.missing)QTimer::singleShot(0,this,&Editor::restoreSpeech);
    a.strip=a.thumbnail=a.waveform=QUrl();
    thumbnail(i);
}

void Editor::locateFolder(QString oldPath,QUrl url) {
    auto dir=QDir::cleanPath(url.toLocalFile());
    if (!url.isLocalFile() || !QFileInfo(dir).isDir()) return;
    for (int j=0;j<project.folders.size();++j) {
        auto f=project.folders.at(j).toObject();
        if (folderPath(f)!=oldPath) continue;
        f["path"]=dir; f.remove("bookmark"); f.remove("relativePath"); project.folders[j]=f;
        for (auto& path:project.hidden) if (inside(oldPath,path)) path=dir+path.mid(oldPath.size());
        for (int i=0;i<library.size();++i) if (inside(oldPath,library[i].path))
            moved(i,dir+library[i].path.mid(oldPath.size()));
        emit assetsChanged();edit();reloadFolder(dir);return;
    }
}

void Editor::locate(int index,QUrl url) {
    if (index<0 || index>=library.size() || !url.isLocalFile() || library[index].generated) return;
    QFileInfo file(url.toLocalFile());
    if (!file.isFile()) {emit problem("The selected file cannot be found.");return;}
    auto* check=new QProcess(this);
    auto old=library[index].path;
    connect(check,&QProcess::finished,this,[this,check,index,old,file](int code) {
        check->deleteLater();
        auto a=media::probe(file.filePath(),check->readAllStandardOutput());
        const auto& source=library[index];
        if (old!=source.path) return;
        if (code || !a.frames || a.video!=source.video || a.still!=source.still || (source.audio && !a.audio)) {
            emit problem("Choose a file with the same media type and audio streams.");return;
        }
        auto dir=file.dir();
        moved(index,file.filePath());
        for (int i=0;i<library.size();++i) {
            auto& item=library[i]; QFileInfo info(item.path);
            if (item.missing && info.path()==QFileInfo(old).path() && QFileInfo(dir.filePath(info.fileName())).isFile())
                moved(i,dir.filePath(info.fileName()));
        }
        emit assetsChanged();edit();
    });
    check->start(media::tool("ffprobe"),{"-v","error","-protocol_whitelist","file","-show_streams","-show_format","-of","json",file.filePath()});
}

int Editor::usage(int index,QString folder) const {
    std::set<int> clips;
    for (auto& c:timeline.state().clips)
        if (index==c.asset || (!folder.isEmpty() && inside(folder,library[c.asset].path)))
            clips.insert(c.link?c.link:c.id);
    return int(clips.size());
}

void Editor::removeMedia(int index,QString folder) {
    if (restricted() || importing()) return;
    auto state=timeline.state();
    if (!folder.isEmpty()) state.removedFolders.insert(folder.toStdString());
    for (int i=0;i<library.size();++i)
        if (i==index || (!folder.isEmpty() && inside(folder,library[i].path))) state.removedAssets.insert(i);
    std::erase_if(state.clips,[&](auto& c){
        if (state.removedAssets.contains(c.reversedFromAsset)) {c.reversedFromAsset=-1;c.reversedFromIn=0;}
        if (!state.removedAssets.contains(c.asset)) return false;
        state.selected.erase(c.id);
        return true;
    });
    if (timeline.commit(std::move(state))) {emit assetsChanged();edit();}
}
