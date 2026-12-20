#pragma once
#include "Media.h"
#include <QJsonArray>
#include <QMap>

// Mirrors Swift SavedDocument. Keep unknown fields attached to their original
// objects, including when the timeline order changes or a clip is split.
struct Project {
    QJsonObject root;
    QMap<int,QJsonObject> lanes, originals, marks;
    QMap<int,QString> ids;
    QJsonArray folders;
    QStringList hidden;
    bool protectedEdit=false, matchAsked=false;
    QString error;

    bool read(const QString& path,const QString& base,gc::Timeline& timeline,QList<Asset>& library);
    bool write(const QString& path,const QString& base,const gc::State& state,const QList<Asset>& library);
    static QString uuid();
    static QString resolve(const QJsonObject& object,const QString& base,bool folder=false);
};
