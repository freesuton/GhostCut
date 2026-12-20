#include "MagicConfig.h"
#include <QDir>
#include <QProcess>
#ifdef Q_OS_WIN
#include <QBuffer>
#include <QImage>
#include <QSettings>
#include <qt_windows.h>
#include <shellapi.h>
#endif
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QRegularExpression>

QString magic::configPath(QString key,QString home,QString roaming,QString folder) {
    if (key=="gemini") return folder+"/GhostCut-Dev.json";
    if (key=="claude" && !roaming.isEmpty()) return roaming+"/Claude/claude_desktop_config.json";
    if (key=="codex") return home+"/.codex/config.toml";
    if (key=="antigravity") return home+"/.gemini/config/mcp_config.json";
    if (key=="deepseek") return home+"/.dsh/profiles/desktop/cordis.patch.yml";
    return {};
}

namespace {
const QString conflict="Existing client settings conflict with GhostCut Dev. Use manual setup or check the file.";
QByteArray jsonPatch(QByteArray data,QString config,bool install) {
    auto doc=QJsonDocument::fromJson(data.isEmpty()?"{}":data);
    auto root=doc.object();
    if (!doc.isObject() || (root.contains("mcpServers") && !root.value("mcpServers").isObject())) throw conflict;
    auto servers=root.value("mcpServers").toObject();
    const auto row=QJsonDocument::fromJson(config.toUtf8()).object().value("mcpServers").toObject().value("ghostcut-dev");
    if (!row.isObject()) throw conflict;
    if (servers.contains("ghostcut-dev")) {
        if (servers.value("ghostcut-dev")!=row) throw conflict;
        if (install) return data;
        servers.remove("ghostcut-dev");
    } else {
        if (!install) return data;
        servers["ghostcut-dev"]=row;
    }
    root["mcpServers"]=servers;
    return QJsonDocument(root).toJson();
}

// Do not reserialize TOML or YAML. Only remove a complete block we generated.
QByteArray textPatch(QByteArray data,QString key,QString config,bool install) {
    QStringDecoder decode(QStringDecoder::Utf8);
    QString text=decode(data);
    if (decode.hasError() || text.contains(QChar::Null)) throw conflict;
    bool yaml=key=="deepseek";
    QString nl=text.contains("\r\n")?"\r\n":"\n";
    text.replace("\r\n","\n");
    QString block=config.trimmed();
    int pos=text.indexOf(block);
    if (pos>=0 && (!pos || text[pos-1]=='\n')) {
        int end=pos+block.size();
        if (end<text.size() && text[end]!='\n') throw conflict;
        auto rest=text.mid(end).split('\n');
        for (const auto& line:rest) {
            if (line.trimmed().isEmpty() || line.startsWith('#')) continue;
            if (!line.startsWith(yaml?"- ":"[")) throw conflict;
            break;
        }
        if (install) return data;
        text.remove(pos,block.size()+(end<text.size()?1:0));
        if (yaml && text.trimmed().isEmpty()) text="[]\n";
    } else {
        if (text.contains("ghostcut-dev",Qt::CaseInsensitive)) throw conflict;
        if (!install) return data;
        if (yaml) {
            bool first=true;
            for (auto line:text.split('\n')) {
                if (line.startsWith('#') || line.trimmed().isEmpty()) continue;
                if (line=="[]" && text.trimmed()=="[]") {text.clear();break;}
                if (!line.startsWith("- ") && (first || !line.startsWith(" "))) throw conflict;
                first=false;
            }
        } else if (text.contains("\"\"\"") || text.contains("'''") ||
                   text.contains(QRegularExpression(R"((?m)^\s*mcp_servers\s*=)"))) throw conflict;
        if (!text.isEmpty() && !text.endsWith('\n')) text+='\n';
        text+=block+"\n";
    }
    return text.replace("\n",nl).toUtf8();
}
}

QString magic::mergeConfig(QString path,QString key,QString entry,bool install) {
    if (path.isEmpty() || entry.isEmpty()) return "Missing client configuration.";
    if (!install && !QFile::exists(path)) return {};
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) return "Cannot create the settings folder.";
    QLockFile lock(path+".ghostcut-lock");
    if (!lock.tryLock()) return "Client configuration is busy.";
    QFile file(path);
    const bool exists=file.exists();
    if (QFileInfo(path).isSymLink() || (exists && (!file.open(QIODevice::ReadOnly) || file.size()>4194304)))
        return "Cannot safely read the client configuration.";
    const auto before=exists?file.readAll():QByteArray{};
    if (exists && file.error()!=QFile::NoError) return "Cannot read the client configuration.";
    file.close();
    QByteArray after;
    try {
        after=key=="codex" || key=="deepseek"?textPatch(before,key,entry,install):jsonPatch(before,entry,install);
    } catch (const QString& e) {return e;}
    if (before==after) return {};
    const auto backup=path+".before-ghostcut-dev";
    if (install && exists && !QFile::exists(backup) && !file.copy(backup)) return "Could not back up the original configuration.";
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || (!exists && !output.setPermissions(QFile::ReadOwner|QFile::WriteOwner))
        || output.write(after)!=after.size()) return "Could not write the client configuration.";
    if (exists!=file.exists() || (exists && (!file.open(QIODevice::ReadOnly) || file.readAll()!=before))) return conflict;
    file.close();
    if (!output.commit()) return "Could not update settings. Close the client and try again.";
    return {};
}

QString magic::executable(QString key) {
    if (key!="claude" && key!="codex") return {};
    QStringList dirs{QDir::homePath()+"/.local/bin"};
    for (const auto& dir:qEnvironmentVariable("PATH").split(QDir::listSeparator(),Qt::SkipEmptyParts))
        if (QDir::isAbsolutePath(dir) && QDir(dir)!=QDir::current()) dirs.append(dir);
#ifdef Q_OS_WIN
    const QString arch="x86_64-pc-windows-msvc";
    QString base=QDir::fromNativeSeparators(qEnvironmentVariable("APPDATA"))+"/npm/node_modules/@openai/codex/";
    for (auto prefix:{base,base+"node_modules/@openai/codex-win32-x64/"})
        dirs.append(prefix+"vendor/"+arch+"/codex");
    return QStandardPaths::findExecutable(key+".exe",dirs);
#else
    return QStandardPaths::findExecutable(key,dirs);
#endif
}

QUrl magic::antigravityLink(const QString& prompt) {
    return QUrl::fromEncoded("antigravity://open?prompt="+QUrl::toPercentEncoding(prompt));
}

QString magic::desktop(QString key) {
#ifdef Q_OS_WIN
    const auto local=QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA"));
    const auto programs=QDir::fromNativeSeparators(qEnvironmentVariable("ProgramFiles"));
    QString title;
    if (key=="antigravity") title="Antigravity";
    if (key=="claude") title="Claude";
    if (key=="codex") title="ChatGPT";
    if (key=="gemini") title="Gemini";
    if (key=="deepseek") title="DeepSeek";
    if (title.isEmpty()) return {};
    QStringList names{title};
    if (key=="deepseek") names={"DeepSeek Harness","deepseek-harness","DeepSeek"};
    if (key=="gemini") names<<"Google Gemini";
    if (key=="antigravity") names<<"Google Antigravity";
    // Custom installers can register an absolute path outside Program Files.
    for (const auto& app:names) {
        for (QString hive:{"HKEY_CURRENT_USER","HKEY_LOCAL_MACHINE"}) {
            QSettings registration(hive+"\\Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\"+app+".exe",QSettings::NativeFormat);
            auto file=QDir::fromNativeSeparators(registration.value(".").toString().trimmed());
            if (file.startsWith('"') && file.endsWith('"')) file=file.mid(1,file.size()-2);
            QFileInfo info(file);
            if (info.isAbsolute() && info.isFile() && info.suffix().compare("exe",Qt::CaseInsensitive)==0) return file;
        }
        for (auto parent:{local+"/Programs",local,programs}) {
            if (parent.isEmpty() || parent=="/Programs") continue;
            const auto file=parent+"/"+app+"/"+app+".exe";
            if (QFileInfo(file).isFile()) return file;
        }
        for (const auto& folder:QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation)) {
            for (const auto& sub:QStringList{"",app+"/","Google/","Chrome Apps/","Edge Apps/"}) {
                auto link=folder+"/"+sub+app+".lnk";
                if (QFileInfo(link).isFile()) return link;
            }
        }
    }
#else
    Q_UNUSED(key)
#endif
    return {};
}

QString magic::iconUrl(QString path) {
#ifdef Q_OS_WIN
    if (path.isEmpty()) return {};
    SHFILEINFOW info{};
    auto native=QDir::toNativeSeparators(path).toStdWString();
    if (!SHGetFileInfoW(native.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON) || !info.hIcon) return {};
    auto image=QImage::fromHICON(info.hIcon);
    DestroyIcon(info.hIcon);
    QBuffer buffer;
    if (buffer.open(QIODevice::WriteOnly) && image.save(&buffer,"PNG"))
        return "data:image/png;base64,"+QString::fromLatin1(buffer.data().toBase64());
#else
    Q_UNUSED(path)
#endif
    return {};
}

bool magic::launch(QString path) {
#ifdef Q_OS_WIN
    if (QFileInfo(path).suffix().compare("lnk",Qt::CaseInsensitive)==0) {
        auto native=QDir::toNativeSeparators(path).toStdWString();
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",native.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
    }
#endif
    return QProcess::startDetached(path,{},QFileInfo(path).absolutePath());
}
