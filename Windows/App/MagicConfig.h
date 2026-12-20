#pragma once
#include <QString>
#include <QUrl>
namespace magic {
QString configPath(QString key, QString home, QString roaming, QString folder);
QString mergeConfig(QString path,QString key,QString entry,bool install);
QString executable(QString key);
QString desktop(QString key);
QString iconUrl(QString path);
bool launch(QString path);
QUrl antigravityLink(const QString& prompt);
}
