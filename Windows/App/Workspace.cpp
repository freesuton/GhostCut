#include "Workspace.h"
#include <QCryptographicHash>
#include <QDir>
#include <QKeySequence>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>

namespace {
QByteArray fingerprint(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&f)?hash.result().toHex():QByteArray{};
}
QString normalized(QString path) {
    QFileInfo info(path);
    return info.exists()?info.canonicalFilePath():info.absoluteFilePath();
}
bool same(const QString& a,const QString& b) {
#ifdef Q_OS_WIN
    return a.compare(b,Qt::CaseInsensitive)==0;
#else
    return a==b;
#endif
}
}

Workspace::Workspace(QString directory):home(directory) {
    if (!home.isEmpty()) {
        QDir().mkpath(home+"/Recovery");
        lock=std::make_unique<QLockFile>(home+"/session.lock");
        if (!lock->tryLock()) home.clear();
    }
    hub=new AgentHub(this,home);
    updater=new Updates(this,home);
    pages.append(makeTab()); current=pages.first().model;
}

Magic* Workspace::magic() {
    if (!controller) controller=new Magic(this);
    return controller;
}

Workspace::Tab Workspace::makeTab(QString id) {
    auto* model=new Editor();
    model->setParent(this);
    auto* timer=new QTimer(model);
    timer->setSingleShot(true);
    connect(model,&Editor::problem,this,&Workspace::problem);
    connect(model,&Editor::modified,this,[this,model,timer]{
        if (current==model) emit edited();
        for (auto& t:pages) if (t.model==model) {
            if (!t.dirty) {t.dirty=true;emit tabsChanged();}
            timer->start(2000);
        }
    });
    connect(timer,&QTimer::timeout,this,[this,model]{
        for (auto& t:pages) if (t.model==model && t.dirty) {flush(t);remember();break;}
    });
    return {model,id.isEmpty()?Project::uuid():id,{},false,{},{},timer};
}

int Workspace::active() const {
    for (int i=0;i<pages.size();++i) if (pages[i].model==current) return i;
    return -1;
}

QVariantList Workspace::tabs() const {
    QVariantList result;
    for (const auto& t:pages) result.append(QVariantMap{{"name",t.path.isEmpty()?"Untitled":QFileInfo(t.path).completeBaseName()},
        {"path",t.path},{"dirty",t.dirty},{"blank",t.path.isEmpty() && t.model->blank() && !t.dirty}});
    return result;
}

QString Workspace::recovery(const Tab& t) const {
    return home.isEmpty()?QString():home+"/Recovery/"+t.id+".ghostcut";
}

void Workspace::restore() {
    if (home.isEmpty()) {automatic=false;emit preferencesChanged();emit problem("Recovery is unavailable. Save projects manually before quitting.");return;}
    QFile file(home+"/workspace.json");
    if (!file.open(QIODevice::ReadOnly)) return;
    auto session=QJsonDocument::fromJson(file.readAll()).object();
    xmlExport=session["fcpxmlExport"].toBool();
    automatic=session["autosave"].toBool(true);list=session["list"].toBool();simple=session["simple"].toBool();
    autoUpdates=session["autoCheckUpdates"].toBool(true);
    page=session["settingsPage"].toString();
    fromSkimmer=session["fromSkimmer"].toBool(true);
    overrides=session["shortcuts"].toObject().toVariantMap();
    appearance=session["theme"].toString("dark");
    for (auto r:session["recent"].toArray()) recents.append(r.toString());
    emit preferencesChanged();
    auto* blank=current;
    QStringList failed;
    int front=1;
    for (auto value:session["tabs"].toArray()) {
        auto info=value.toObject(); auto id=info["id"].toString();
        if (QUuid(id).isNull()) continue;
        auto t=makeTab(id); t.path=info["path"].toString();
        t.dirty=QFileInfo(recovery(t)).isFile();
        QString path=t.dirty?recovery(t):t.path;
        if (!path.isEmpty() && !t.model->load(path,QFileInfo(t.path.isEmpty()?path:t.path).absolutePath())) {
            failed.append(path);t.model->deleteLater();continue;
        }
        t.fingerprint=t.dirty?info["hash"].toString().toLatin1():fingerprint(t.path);
        if (id==session["active"].toString()) front=int(pages.size());
        pages.append(t);
    }
    if (pages.size()>1) {
        select(front);
        pages.removeFirst();blank->deleteLater();remember();
    }
    emit tabsChanged();
    if (!failed.isEmpty()) emit problem("Could not restore:\n"+failed.join("\n"));
}

bool Workspace::remember() {
    if (home.isEmpty()) return false;
    QJsonArray array;
    for (auto& t:pages) array.append(QJsonObject{{"path",t.path},{"id",t.id},{"hash",QString::fromLatin1(t.fingerprint)}});
    QJsonObject session{{"tabs",array},{"active",pages.at(active()).id},{"recent",QJsonArray::fromStringList(recents)},
        {"settingsPage",page},{"fromSkimmer",fromSkimmer},{"shortcuts",QJsonObject::fromVariantMap(overrides)},
        {"fcpxmlExport",xmlExport},{"autosave",automatic},{"autoCheckUpdates",autoUpdates},{"theme",appearance},{"simple",simple},{"list",list}};
    QSaveFile out(home+"/workspace.json");
    auto data=QJsonDocument(session).toJson();
    if (out.open(QIODevice::WriteOnly) && out.write(data)==data.size() && out.commit()) return true;
    emit problem("Could not save the workspace. Save your projects manually.");return false;
}

QString Workspace::combination(int key,int modifiers) const {
    if (!key || key==Qt::Key_unknown || (key>=Qt::Key_Shift && key<=Qt::Key_ScrollLock)) return {};
    return QKeySequence(QKeyCombination::fromCombined(key|modifiers)).toString(QKeySequence::PortableText);
}

void Workspace::bind(QString action,QString combo) {
    if (action.isEmpty()) overrides.clear();
    else if (combo=="default") overrides.remove(action);
    else overrides[action]=combo.isEmpty()?QStringList{}:QStringList{combo};
    settingsChanged();
}

void Workspace::settingsChanged() {emit preferencesChanged();remember();}
void Workspace::setTheme(QString v) {appearance=v;settingsChanged();}
void Workspace::setListView(bool v) {list=v;settingsChanged();}
void Workspace::setSimpleTime(bool v) {simple=v;settingsChanged();}
void Workspace::setAutoCheckUpdates(bool v) {autoUpdates=v;settingsChanged();}
void Workspace::setAutosave(bool v) {
    automatic=v; settingsChanged();
    for (auto& t:pages) if (t.dirty) t.delay->start(2000);
}

QVariantMap Workspace::view() const {return pages.at(active()).view;}
void Workspace::rememberView(QVariantMap v) {if (active()>=0) pages[active()].view=v;}

void Workspace::select(int index) {
    if (index<0 || index>=pages.size() || current==pages.at(index).model) return;
    emit switching();
    current->suspend();
    current=pages.at(index).model;
    current->resume();
    emit tabsChanged();emit switched();
    remember();
}

void Workspace::newTab() {
    int index=active()+1;
    pages.insert(index,makeTab()); select(index);
}

void Workspace::note(QString path) {
    recents.removeAll(path); recents.prepend(path);
    while (recents.size()>10) recents.removeLast();
}
void Workspace::openRecent(int index) {
    if (index>=0 && index<recents.size()) open(QUrl::fromLocalFile(recents[index]));
}
void Workspace::clearRecent() {recents.clear();emit tabsChanged();remember();}

bool Workspace::open(QUrl url) {
    if (!url.isLocalFile()) return false;
    QString path=normalized(url.toLocalFile());
    for (int i=0;i<pages.size();++i) if (same(pages[i].path,path)) {select(i);return true;}
    auto t=makeTab();
    if (!t.model->load(path,QFileInfo(path).absolutePath())) {
        emit problem(t.model->status());t.model->deleteLater();return false;
    }
    t.path=path;t.fingerprint=fingerprint(path);
    int index=active(); auto* old=current;
    bool replace=old->blank() && !old->importing() && pages[index].path.isEmpty() && !pages[index].dirty;
    pages.insert(index+1,t);note(path);select(index+1);
    if (replace) {pages.removeAt(index);old->deleteLater();emit tabsChanged();remember();}
    if (current->missing()) emit missingMedia();
    return true;
}

void Workspace::handle(const QList<QUrl>& urls) {
    QList<QUrl> media,folders;
    for (auto url:urls) {
        QFileInfo file(url.toLocalFile());
        if (file.isDir()) folders.append(url);
        else if (QStringList{"ghostcut","room","cutplay"}.contains(file.suffix().toLower())) open(url);
        else media.append(url);
    }
    if ((!folders.empty() || !media.empty()) && current->restricted()) newTab();
    for (auto url:folders) current->importFolder(url);
    if (!media.empty()) current->importFiles(media);
}

bool Workspace::saveTo(Tab& t,const QString& path) {
    for (auto& other:pages) if (other.model!=t.model && same(other.path,path)) {
        emit problem("That project is open in another tab.");return false;
    }
    if (same(path,t.path) && (t.fingerprint.isEmpty() || t.fingerprint!=fingerprint(path))) {
        emit problem("Project changed on disk. Use Save As to keep both versions.");return false;
    }
    if (!t.model->write(path,QFileInfo(path).absolutePath())) {emit problem(t.model->status());return false;}
    t.fingerprint=fingerprint(path);
    t.path=path; t.dirty=false; t.delay->stop();
    if (!home.isEmpty()) QFile::remove(recovery(t));
    emit tabsChanged();return true;
}

bool Workspace::save(QUrl url) {
    auto& t=pages[active()];
    QString path=url.isEmpty()?t.path:url.toLocalFile();
    if (path.isEmpty()) {emit needPath();return false;}
    if (!url.isEmpty() && !path.endsWith(".ghostcut",Qt::CaseInsensitive)) {
        path+=".ghostcut";
        if (QFileInfo::exists(path)) {
            emit problem("That .ghostcut file already exists. Select it explicitly to replace it.");
            closing.clear();return false;
        }
    }
    path=normalized(path);
    if (!saveTo(t,path)) {closing.clear();return false;}
    note(path);emit tabsChanged();remember();
    if (!closing.empty()) proceed();
    return true;
}

bool Workspace::flush(Tab& t) {
    if (!t.dirty) return true;
    if (automatic && !t.path.isEmpty() && !t.model->restricted() && saveTo(t,t.path)) return true;
    if (home.isEmpty()) return false;
    QString path=recovery(t);
    if (!t.model->write(path,QFileInfo(t.path.isEmpty()?path:t.path).absolutePath())) {
        emit problem(t.model->status());return false;
    }
    return true;
}

void Workspace::drop(Editor* model) {
    if (pages.size()==1) newTab();
    else if (model==current) {int i=active();select(i+1<pages.size()?i+1:i-1);}
    for (int i=0;i<pages.size();++i) if (pages[i].model==model) {
        auto t=pages.takeAt(i);t.delay->stop();
        if (!home.isEmpty()) QFile::remove(recovery(t));
        model->deleteLater();break;
    }
    emit tabsChanged();remember();
}

void Workspace::closeTab(int index,bool others) {
    if (index<0 || index>=pages.size()) return;
    quitting=false;discardOnQuit.clear();closing.clear();
    for (auto& t:pages) if ((t.model==pages.at(index).model)!=others) closing.append(t.model);
    proceed();
}

void Workspace::quit() {
    quitting=true;discardOnQuit.clear();closing={current};
    for (auto& t:pages) if (t.model!=current) closing.append(t.model);
    proceed();
}

void Workspace::proceed() {
    while (!closing.empty()) {
        auto* model=closing.first();
        if (model->exporting() || model->importing()) {
            emit problem("Wait for imports to finish and finish or cancel the export before closing.");
            closing.clear();return;
        }
        auto it=std::find_if(pages.begin(),pages.end(),[&](auto& t){return t.model==model;});
        if (it==pages.end()) {closing.removeFirst();continue;}
        if (it->dirty && automatic && !model->restricted() && (!it->path.isEmpty() || quitting)) {
            if (!flush(*it)) {select(int(it-pages.begin()));emit askSave();return;}
        }
        if (it->dirty && !(quitting && automatic && !home.isEmpty() && it->path.isEmpty() && !model->restricted())) {
            select(int(it-pages.begin()));emit askSave();return;
        }
        closing.removeFirst();
        if (!quitting) drop(model);
    }
    if (quitting) {
        if (!home.isEmpty() && !remember()) return;
        for (auto& t:pages) if (discardOnQuit.contains(t.model)) {
            t.delay->stop();
            if (!home.isEmpty()) QFile::remove(recovery(t));
        }
        emit readyToQuit();
    }
}

void Workspace::answer(QString choice) {
    if (choice=="cancel") {discardOnQuit.clear();closing.clear();return;}
    if (closing.isEmpty()) return;
    if (choice=="save") {save();return;}
    if (choice!="discard") return;
    auto* model=closing.takeFirst();
    if (quitting) {
        // Defer losing any recovery copy until every tab agreed to quit.
        discardOnQuit.append(model);
    } else drop(model);
    proceed();
}

void Workspace::copyClips(bool cut) {
    auto board=current->copy();
    if (board.clips.empty()) return;
    clipboard=std::move(board);
    if (cut) current->action("Delete",0);
}

int Workspace::pasteClips(int frame) {return current->paste(clipboard,frame);}
