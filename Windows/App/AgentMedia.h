#pragma once
#include "Media.h"
#include <QMap>
#include <atomic>
#include <memory>

// Only copies of source metadata cross to a worker. The editor stays on its GUI thread.
namespace agentmedia {
using Cancel=std::shared_ptr<std::atomic_bool>;
struct Result {
    QString error;
    QJsonArray content;
    QJsonObject value;
    QMap<int,QJsonObject> analysis;
};
QJsonObject indexVisuals(const Asset& asset,Cancel cancel);
QJsonArray matches(const QJsonObject& index,const QStringList& words);
Result run(QString name,QJsonObject args,QMap<int,Asset> assets,Cancel cancel);
}
