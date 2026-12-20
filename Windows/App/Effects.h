#pragma once
#include "Media.h"
#include <QSize>

namespace fx {
QJsonObject defaults(const QString& group);
struct Edge {
    int lead=0,tail=0,in=0,out=0;
    bool dip=false,wipe=false;
};
std::map<int,Edge> overlaps(const gc::State& state,const std::vector<gc::Clip>& clips);
QString clock(const gc::Clip& c,double rate,bool video);
QString audio(const gc::Clip& c,const gc::State& state,const QJsonObject& effects,Edge edge);
QString video(const gc::Clip& c,double rate,QSize size,const QJsonObject& effects,Edge edge,bool hdr);
QString shadow(QString layer,QString index,QStringList& filters,QJsonObject effects,QSize size,bool hdr);
}
