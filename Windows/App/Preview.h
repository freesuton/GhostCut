#pragma once
#include "Media.h"

namespace preview {
struct Part {
    int begin=0,end=0;
    std::vector<gc::Clip> clips;
};
struct DirectPlan {
    QUrl source;
    int inFrame=0;
    int durationFrames=0;
    double audioGain=1.0;
    bool audioMuted=false;
};
DirectPlan directPlan(const gc::State& state,const QList<Asset>& assets);
QUrl directSource(const gc::State& state,const QList<Asset>& assets);
QList<Part> partition(const gc::State& state,const QList<Asset>& assets);
QString fingerprint(const QStringList& args,const QString& graph);
bool manifest(const QList<Part>& parts,const QStringList& files,double rate,const QString& list);
QStringList join(const QList<Part>& parts,const QStringList& files,double rate,const QString& list,const QString& output);
}
