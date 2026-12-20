#pragma once
#include "Transform.h"
#include <QJsonObject>

namespace motion {
bool read(const QJsonObject& object,gc::Transform& value);
QJsonObject json(const gc::Transform& value);
QString filter(const gc::Transform& value,double rate,QString size);
}
