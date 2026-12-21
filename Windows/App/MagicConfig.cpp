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
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QRegularExpression>

QString magic::configPath(QString key,QString home,QString roaming,QString folder) {
    if (key=="gemini") {
        const auto legacy=folder+"/GhostCut-Dev.json";
        return QFileInfo::exists(legacy) ? legacy : folder+"/GhostCut.json";
    }
    if (key=="claude" && !roaming.isEmpty()) return roaming+"/Claude/claude_desktop_config.json";
    if (key=="codex") return home+"/.codex/config.toml";
    if (key=="antigravity") return home+"/.gemini/config/mcp_config.json";
    if (key=="deepseek") return home+"/.dsh/profiles/desktop/cordis.patch.yml";
    return {};
}

namespace {
const QString conflict="Existing client settings conflict with GhostCut. Use manual setup or check the file.";
QByteArray stripBom(QByteArray data) {
    if (data.startsWith("\xEF\xBB\xBF")) data.remove(0,3);
    return data;
}
QString endpointOf(const QString& config) {
    return QRegularExpression("ghostcut-dev-[0-9a-f]{32}").match(config).captured();
}
QByteArray jsonPatch(QByteArray data,QString config,bool install) {
    const auto clean=stripBom(data);
    auto doc=QJsonDocument::fromJson(clean.isEmpty()?QByteArrayLiteral("{}"):clean);
    auto root=doc.object();
    if (!doc.isObject() || (root.contains("mcpServers") && !root.value("mcpServers").isObject())) throw conflict;
    auto servers=root.value("mcpServers").toObject();
    const auto row=QJsonDocument::fromJson(config.toUtf8()).object().value("mcpServers").toObject().value("ghostcut-dev");
    if (!row.isObject()) throw conflict;
    if (servers.contains("ghostcut-dev")) {
        const auto existing=servers.value("ghostcut-dev");
        const auto sameToken=existing.isObject() && !row.toObject().value("args").toArray().isEmpty() &&
            existing.toObject().value("args")==row.toObject().value("args");
        if (existing!=row && !sameToken) throw conflict;
        if (install) {
            if (existing==row && data==clean) return data;
            servers["ghostcut-dev"]=row;
        } else {
            servers.remove("ghostcut-dev");
        }
    } else {
        if (!install) return data;
        servers["ghostcut-dev"]=row;
    }
    root["mcpServers"]=servers;
    return QJsonDocument(root).toJson();
}

// Do not reserialize TOML or YAML. Only replace or remove a complete block owned by our unique endpoint token.
QByteArray textPatch(QByteArray data,QString key,QString config,bool install) {
    const auto clean=stripBom(data);
    QStringDecoder decode(QStringDecoder::Utf8);
    QString text=decode(clean);
    if (decode.hasError() || text.contains(QChar::Null)) throw conflict;
    bool yaml=key=="deepseek";
    QString nl=text.contains("\r\n")?"\r\n":"\n";
    text.replace("\r\n","\n");
    QString block=config.trimmed();
    const auto token=endpointOf(block);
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
        if (install && data==clean) return data;
        if (install) return text.replace("\n",nl).toUtf8();
        text.remove(pos,block.size()+(end<text.size()?1:0));
        if (yaml && text.trimmed().isEmpty()) text="[]\n";
        return text.replace("\n",nl).toUtf8();
    }
    // Recover cleanly when GhostCut moved directories or upgraded its own managed block with the same endpoint token.
    if (!token.isEmpty() && text.contains(token)) {
        auto lines=text.split('\n');
        const bool hadTrailingNewline=!lines.isEmpty() && lines.last().isEmpty();
        if (hadTrailingNewline) lines.removeLast();
        int start=-1,end=-1;
        if (yaml) {
            for (int i=0;i<lines.size();++i) {
                if (!lines[i].startsWith("- ")) continue;
                int j=i+1;
                while (j<lines.size() && !lines[j].startsWith("- ")) ++j;
                const auto chunk=lines.mid(i,j-i).join('\n');
                if (chunk.contains(token) && chunk.contains("id: mcp-server-ghostcut-dev") &&
                    chunk.contains("serverName: ghostcut-dev")) {start=i;end=j;break;}
            }
        } else {
            static const QSet<QString> managedKeys{"command","args","startup_timeout_sec","tool_timeout_sec"};
            for (int i=0;i<lines.size();++i) {
                if (lines[i].trimmed()!="[mcp_servers.ghostcut-dev]") continue;
                int j=i+1;
                while (j<lines.size() && !lines[j].trimmed().startsWith('[')) ++j;
                bool owned=false,safe=true;
                for (int k=i+1;k<j;++k) {
                    const auto trimmed=lines[k].trimmed();
                    if (trimmed.isEmpty() || trimmed.startsWith('#')) continue;
                    const auto lhs=trimmed.section('=',0,0).trimmed();
                    if (!managedKeys.contains(lhs)) {safe=false;break;}
                    if (trimmed.contains(token)) owned=true;
                }
                if (safe && owned) {start=i;end=j;break;}
            }
        }
        if (start>=0) {
            int trimEnd=end;
            while (trimEnd>start && lines[trimEnd-1].trimmed().isEmpty()) --trimEnd;
            auto replacement=install?block.split('\n'):QStringList{};
            lines.erase(lines.begin()+start,lines.begin()+trimEnd);
            for (int k=0;k<replacement.size();++k) lines.insert(start+k,replacement[k]);
            QString rebuilt=lines.join('\n');
            if (!rebuilt.isEmpty() && (hadTrailingNewline || install)) rebuilt+='\n';
            if (yaml && rebuilt.trimmed().isEmpty()) rebuilt="[]\n";
            if (!install && rebuilt.contains("ghostcut-dev",Qt::CaseInsensitive)) throw conflict;
            return rebuilt.replace("\n",nl).toUtf8();
        }
    }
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
