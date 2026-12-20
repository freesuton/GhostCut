#pragma once
#include "Media.h"
#include <QSet>

struct LocalRecipe {
    QString title,look;
    QStringList subjects;
    QSet<int> sources;
    double seconds=0,shotSeconds=2;
    int width=0,height=0,shots=0;
    bool noMusic=false,noTitle=false,selected=false,adjust=false;
    static LocalRecipe parse(QString prompt,const QList<Asset>& library,const gc::State& state);
    void format(gc::State& state) const;
    void grade(gc::Clip& clip) const;
};
