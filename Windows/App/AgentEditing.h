#pragma once
#include "Media.h"

namespace agentedit {
QJsonObject transformFields();
QJsonObject effectFields();
void transform(gc::Clip&,const QJsonObject&,double rate);
void effects(gc::State&,int id,const QList<Asset>&,const QJsonObject&);
void describe(const gc::Clip&,QJsonObject&);
}
