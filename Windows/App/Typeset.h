#pragma once
#include "Media.h"
#include <QJsonDocument>
#include <QVariantList>
#include <QSize>

namespace typeset {
inline std::string pack(QJsonObject object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact).toStdString();
}
inline QJsonObject unpack(const std::string& text) {
    return text.empty()?QJsonObject{}:QJsonDocument::fromJson(QByteArray::fromStdString(text)).object();
}
QJsonObject title();
QJsonObject captionStyle(const gc::State& state);
QJsonObject patch(QJsonObject base,const QVariantMap& changes);
void fixCaption(gc::State& s,QVariantMap block,QString text);
QVariantList blocks(const gc::State& state,const QList<Asset>& assets);
struct Raster {QString path;QSize size;};
Raster raster(QJsonObject style,QSize frame,QString dir);
QString captionStream(const gc::State& state,const QList<Asset>& assets,QSize frame,int frames,QString graph);
}
