#pragma once
#include <QRegularExpression>
#include "Workspace.h"
#include <QGuiApplication>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTest>
#include <QImage>
#include <QSignalSpy>

#define CHECK(x) do {if (!(x)) {qCritical()<<__LINE__<<#x; return 1;}} while(false)
using Obj=QJsonObject;
using Arr=QJsonArray;

struct Client {
    QProcess process;
    int serial=0;
    ~Client(){process.closeWriteChannel();process.waitForFinished(1500);}
    bool start(QString path,QString token) {
        process.start(path,{token});
        return process.waitForStarted();
    }
    Obj rpc(QString method,Obj args={}) {
        Obj msg{{"jsonrpc","2.0"},{"id",++serial},{"method",method},{"params",args}};
        process.write(QJsonDocument(msg).toJson(QJsonDocument::Compact)+"\n");
        if (!QTest::qWaitFor([&]{return process.canReadLine();},45000)) {
            qCritical()<<"No reply"<<method<<process.readAllStandardError();
            return {};
        }
        auto reply=QJsonDocument::fromJson(process.readLine()).object();
        if (reply["id"].toInt()!=serial) return {};
        return reply;
    }
    QJsonValue call(QString name,Obj args={},bool expectError=false) {
        auto reply=rpc("tools/call",{{"name",name},{"arguments",args}});
        auto result=reply["result"].toObject();
        auto data=result["content"].toArray().at(0).toObject()["text"].toString();
        if (!result.contains("isError") || expectError!=result["isError"].toBool()) {
            qCritical()<<"Unexpected response"<<name<<reply;
            return {};
        }
        if (expectError) return data;
        auto doc=QJsonDocument::fromJson(data.toUtf8());
        return doc.isArray()?QJsonValue(doc.array()):QJsonValue(doc.object());
    }
    QImage image(QString name,Obj args) {
        auto result=rpc("tools/call",{{"name",name},{"arguments",args}})["result"].toObject();
        auto first=result["content"].toArray().at(0).toObject();
        if (first["type"]!="image") {qCritical()<<name<<first["text"];return {};}
        return QImage::fromData(QByteArray::fromBase64(first["data"].toString().toLatin1()));
    }
    bool initialize() {
        auto hello=rpc("initialize",{{"protocolVersion","2025-03-26"}});
        process.write("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
        return hello["result"].toObject()["serverInfo"].toObject()["version"]==GHOSTCUT_VERSION
            && hello["result"].toObject()["protocolVersion"]=="2025-03-26" && rpc("ping").contains("result");
    }
};

inline QString endpoint(AgentHub* hub,QString key) {
    return QRegularExpression("ghostcut-dev-[0-9a-f]{32}").match(hub->config(key)).captured();
}
