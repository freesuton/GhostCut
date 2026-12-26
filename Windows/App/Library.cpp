#include "Editor.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QDirIterator>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QSet>
#include <algorithm>
#include <functional>

namespace {
bool inside(const QString& dir,const QString& path) {
    return path==dir || path.startsWith(dir.endsWith('/')?dir:dir+"/");
}
QString folderPath(const QJsonValue& f) { return f.toObject()["path"].toString(); }
QString binToken(const std::string& id) { return id.empty()?QString():QString("bin:")+QString::fromStdString(id); }
std::string binId(const QString& folder) {
    return folder.startsWith("bin:")?folder.mid(4).toStdString():std::string();
}
const gc::Bin* findBin(const std::vector<gc::Bin>& bins,const std::string& id) {
    if (id.empty()) return nullptr;
    for (const auto& b:bins) if (b.id==id) return &b;
    return nullptr;
}
bool isDescendantBin(const std::vector<gc::Bin>& bins,const std::string& candidate,const std::string& ancestor) {
    if (candidate.empty() || ancestor.empty()) return false;
    std::string cur=candidate;
    std::set<std::string> seen;
    while (!cur.empty() && seen.insert(cur).second) {
        if (cur==ancestor) return true;
        const auto* b=findBin(bins,cur);
        cur=b?b->parent:std::string();
    }
    return false;
}
QString binLabel(const std::vector<gc::Bin>& bins,const std::string& id) {
    QStringList parts;
    std::string cur=id;
    std::set<std::string> seen;
    while (!cur.empty() && seen.insert(cur).second) {
        const auto* b=findBin(bins,cur);
        if (!b) break;
        parts.prepend(QString::fromStdString(b->name));
        cur=b->parent;
    }
    return parts.join(" / ");
}
std::string assetBinOf(const gc::State& state,int index) {
    auto it=state.assetBins.find(index);
    if (it==state.assetBins.end()) return {};
    return findBin(state.bins,it->second)?it->second:std::string();
}
int countInBin(const gc::State& state,const QList<Asset>& library,const std::string& bid) {
    int count=0;
    for (int i=0;i<library.size();++i) {
        if (library[i].generated || state.removedAssets.contains(i)) continue;
        auto ab=assetBinOf(state,i);
        if (!ab.empty() && isDescendantBin(state.bins,ab,bid)) ++count;
    }
    return count;
}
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
    auto bid=assetBinOf(timeline.state(),index);
    if (!bid.empty()) return binToken(bid);
    auto path=library[index].path;
    for (auto f:project.folders) if (inside(folderPath(f),path)) return QFileInfo(path).path();
    return {};
}

QString Editor::folderName(QString folder) const {
    auto bid=binId(folder);
    if (!bid.empty()) {
        if (const auto* b=findBin(timeline.state().bins,bid)) return QString::fromStdString(b->name);
        return {};
    }
    return QFileInfo(folder).fileName();
}

QString Editor::parentFolder(QString folder) const {
    if (folder.isEmpty()) return {};
    auto bid=binId(folder);
    if (!bid.empty()) {
        const auto& bins=timeline.state().bins;
        const auto* b=findBin(bins,bid);
        if (!b || b->parent.empty() || !findBin(bins,b->parent) || isDescendantBin(bins,b->parent,b->id)) return {};
        return binToken(b->parent);
    }
    if (folders().contains(folder)) return {};
    const auto slash=folder.lastIndexOf('/');
    return slash>0?folder.left(slash):QString();
}

bool Editor::folderExists(QString folder) const {
    if (folder.isEmpty()) return true;
    auto bid=binId(folder);
    if (!bid.empty()) return findBin(timeline.state().bins,bid)!=nullptr;
    if (folders().contains(folder)) return true;
    for (int i=0;i<library.size();++i) {
        if (library[i].generated || timeline.state().removedAssets.contains(i)) continue;
        if (assetBinOf(timeline.state(),i).empty() && inside(folder,library[i].path)) return true;
    }
    return false;
}

QString Editor::nextFolderName(QString parent) const {
    const auto& bins=timeline.state().bins;
    auto pid=binId(parent);
    if (!pid.empty() && !findBin(bins,pid)) pid.clear();
    QSet<QString> siblings;
    for (const auto& b:bins) {
        const std::string effective=(!b.parent.empty() && findBin(bins,b.parent) && !isDescendantBin(bins,b.parent,b.id))?b.parent:std::string();
        if (effective==pid) siblings.insert(QString::fromStdString(b.name).toLower());
    }
    if (!siblings.contains("untitled folder")) return "Untitled Folder";
    int n=2;
    while (siblings.contains(QString("untitled folder %1").arg(n))) ++n;
    return QString("Untitled Folder %1").arg(n);
}

QString Editor::createFolder(QString name,QString parent,QVariantList assetIndices) {
    if (restricted()) return {};
    auto state=timeline.state();
    auto pid=binId(parent);
    if (!pid.empty() && !findBin(state.bins,pid)) pid.clear();
    auto trimmed=name.trimmed();
    if (trimmed.isEmpty()) trimmed=nextFolderName(pid.empty()?QString():binToken(pid));
    gc::Bin bin{Project::uuid().toStdString(),trimmed.toStdString(),pid};
    state.bins.push_back(bin);
    for (const auto& v:assetIndices) {
        const int idx=v.toInt();
        if (idx>=0 && idx<library.size() && !library[idx].generated && !state.removedAssets.contains(idx))
            state.assetBins[idx]=bin.id;
    }
    if (!timeline.commit(std::move(state))) return {};
    emit assetsChanged();
    edit(false);
    return binToken(bin.id);
}

bool Editor::renameFolder(QString folder,QString name) {
    if (restricted()) return false;
    auto trimmed=name.trimmed();
    auto bid=binId(folder);
    if (trimmed.isEmpty() || bid.empty()) return false;
    auto state=timeline.state();
    bool changed=false;
    for (auto& b:state.bins) {
        if (b.id==bid) {
            if (b.name==trimmed.toStdString()) return false;
            b.name=trimmed.toStdString();
            changed=true;
            break;
        }
    }
    if (!changed || !timeline.commit(std::move(state))) return false;
    emit assetsChanged();
    edit(false);
    return true;
}

bool Editor::moveMediaToFolder(int index,QString targetFolder) {
    if (restricted() || index<0 || index>=library.size() || library[index].generated) return false;
    auto state=timeline.state();
    if (state.removedAssets.contains(index)) return false;
    std::string targetId;
    if (!targetFolder.isEmpty()) {
        targetId=binId(targetFolder);
        if (!findBin(state.bins,targetId)) return false;
    }
    auto current=assetBinOf(state,index);
    if (current==targetId) return false;
    if (targetId.empty()) state.assetBins.erase(index);
    else state.assetBins[index]=targetId;
    if (!timeline.commit(std::move(state))) return false;
    emit assetsChanged();
    edit(false);
    return true;
}

bool Editor::moveFolderToFolder(QString folder,QString targetFolder) {
    if (restricted()) return false;
    auto bid=binId(folder);
    if (bid.empty()) return false;
    auto state=timeline.state();
    if (!findBin(state.bins,bid)) return false;
    std::string targetId;
    if (!targetFolder.isEmpty()) {
        targetId=binId(targetFolder);
        if (!findBin(state.bins,targetId) || isDescendantBin(state.bins,targetId,bid)) return false;
    }
    bool changed=false;
    for (auto& b:state.bins) {
        if (b.id==bid) {
            if (b.parent==targetId) return false;
            b.parent=targetId;
            changed=true;
            break;
        }
    }
    if (!changed || !timeline.commit(std::move(state))) return false;
    emit assetsChanged();
    edit(false);
    return true;
}

QVariantList Editor::virtualFolders() const {
    QVariantList out;
    const auto& bins=timeline.state().bins;
    std::set<std::string> visited;
    std::function<void(const std::string&)> visit=[&](const std::string& parentId) {
        std::vector<const gc::Bin*> children;
        for (const auto& b:bins) {
            const std::string effective=(!b.parent.empty() && findBin(bins,b.parent) && !isDescendantBin(bins,b.parent,b.id))?b.parent:std::string();
            if (effective==parentId) children.push_back(&b);
        }
        std::sort(children.begin(),children.end(),[](const gc::Bin* a,const gc::Bin* b){
            return QString::fromStdString(a->name).compare(QString::fromStdString(b->name),Qt::CaseInsensitive)<0;
        });
        for (const auto* b:children) {
            if (!visited.insert(b->id).second) continue;
            const auto parentToken=(!b->parent.empty() && findBin(bins,b->parent) && !isDescendantBin(bins,b->parent,b->id))?binToken(b->parent):QString();
            out.append(QVariantMap{{"path",binToken(b->id)},{"name",QString::fromStdString(b->name)},
                {"label",binLabel(bins,b->id)},{"parent",parentToken}});
            visit(b->id);
        }
    };
    visit("");
    return out;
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
    QMap<QString,int> diskChildren;
    const auto& state=timeline.state();
    const auto openBinId=binId(folder);
    const bool inVirtual=!openBinId.empty();
    auto term=query.simplified();
    auto words=term.split(' ',Qt::SkipEmptyParts);
    int pendingIndex=-1;
    if (folder.isEmpty() && term.isEmpty()) for (auto f:folders()) diskChildren[f.toString()]=0;
    for (int i=0;i<library.size();++i) {
        const auto& a=library[i];
        if (a.generated || state.removedAssets.contains(i)) continue;
        const auto ab=assetBinOf(state,i);
        if (inVirtual) {
            if (ab.empty() || !isDescendantBin(state.bins,ab,openBinId)) continue;
            if (term.isEmpty() && ab!=openBinId) continue;
        } else if (!folder.isEmpty()) {
            if (!ab.empty() || !inside(folder,a.path)) continue;
        }
        if (!term.isEmpty()) {
#ifdef GC_VISION_READY
            if (!sceneJob && pendingIndex<0 && a.video && !a.missing && a.visuals.isEmpty()) pendingIndex=i;
#endif
            if (!a.name.contains(term,Qt::CaseInsensitive) && agentmedia::matches(a.visuals,words).empty()) continue;
        } else if (folder.isEmpty()) {
            if (!ab.empty()) continue;
            bool linked=false;
            for (auto f:project.folders) if (!state.removedFolders.contains(folderPath(f).toStdString()) && inside(folderPath(f),a.path)) {
                ++diskChildren[folderPath(f)]; linked=true;break;
            }
            if (linked) continue;
        } else if (!inVirtual) {
            auto slash=a.path.indexOf('/',folder.size()+1);
            if (slash>=0) {++diskChildren[a.path.left(slash)];continue;}
        }
        QVariantMap item{{"index",i}};
        if (!term.isEmpty() && !ab.empty() && ab!=openBinId) item["place"]=binLabel(state.bins,ab);
        list.append(item);
    }
    QVariantList dirs;
    if (term.isEmpty()) {
        if (folder.isEmpty() || inVirtual) {
            for (const auto& b:state.bins) {
                const std::string effective=(!b.parent.empty() && findBin(state.bins,b.parent) && !isDescendantBin(state.bins,b.parent,b.id))?b.parent:std::string();
                if (effective!=openBinId) continue;
                dirs.append(QVariantMap{{"index",-1},{"path",binToken(b.id)},{"name",QString::fromStdString(b.name)},
                    {"count",countInBin(state,library,b.id)},{"missing",false},{"virtual",true}});
            }
        }
        for (auto it=diskChildren.begin();it!=diskChildren.end();++it) {
            QFileInfo info(it.key());
            dirs.append(QVariantMap{{"index",-1},{"path",it.key()},{"name",info.fileName()},
                {"count",it.value()},{"missing",!info.isDir()},{"virtual",false}});
        }
        std::sort(dirs.begin(),dirs.end(),[](const QVariant& a,const QVariant& b){
            return a.toMap()["name"].toString().compare(b.toMap()["name"].toString(),Qt::CaseInsensitive)<0;
        });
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
    if (!binId(folder).empty()) return 0;
    std::set<int> clips;
    for (auto& c:timeline.state().clips)
        if (index==c.asset || (!folder.isEmpty() && inside(folder,library[c.asset].path)))
            clips.insert(c.link?c.link:c.id);
    return int(clips.size());
}

void Editor::removeMedia(int index,QString folder) {
    if (restricted() || importing()) return;
    auto state=timeline.state();
    const auto doomedRoot=binId(folder);
    if (!doomedRoot.empty()) {
        if (!findBin(state.bins,doomedRoot)) return;
        std::set<std::string> doomed;
        for (const auto& b:state.bins) if (isDescendantBin(state.bins,b.id,doomedRoot)) doomed.insert(b.id);
        auto survivingParent=[&](const std::string& bid) -> std::string {
            const auto* b=findBin(state.bins,bid);
            std::string cur=b?b->parent:std::string();
            std::set<std::string> seen;
            while (!cur.empty() && seen.insert(cur).second) {
                if (!doomed.contains(cur) && findBin(state.bins,cur)) return cur;
                const auto* p=findBin(state.bins,cur);
                cur=p?p->parent:std::string();
            }
            return {};
        };
        for (auto it=state.assetBins.begin();it!=state.assetBins.end();) {
            if (doomed.contains(it->second)) {
                auto target=survivingParent(it->second);
                if (target.empty()) it=state.assetBins.erase(it);
                else { it->second=target; ++it; }
            } else ++it;
        }
        std::erase_if(state.bins,[&](const gc::Bin& b){return doomed.contains(b.id);});
        if (timeline.commit(std::move(state))) {emit assetsChanged();edit(false);}
        return;
    }
    if (!folder.isEmpty()) state.removedFolders.insert(folder.toStdString());
    for (int i=0;i<library.size();++i)
        if (i==index || (!folder.isEmpty() && assetBinOf(state,i).empty() && inside(folder,library[i].path))) state.removedAssets.insert(i);
    std::erase_if(state.clips,[&](auto& c){
        if (state.removedAssets.contains(c.reversedFromAsset)) {c.reversedFromAsset=-1;c.reversedFromIn=0;}
        if (!state.removedAssets.contains(c.asset)) return false;
        state.selected.erase(c.id);
        return true;
    });
    if (timeline.commit(std::move(state))) {emit assetsChanged();edit();}
}
