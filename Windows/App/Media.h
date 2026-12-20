#pragma once
#include "Timeline.h"
#include <QProcess>
#include <QJsonObject>
#include <QJsonArray>
#include <QStringList>
#include <QUrl>
#include <optional>

struct Asset {
    QString path, name;
    QUrl thumbnail, waveform, strip;
    int frames = 0;
    QJsonObject metadata;
    QJsonObject visuals; // Ephemeral index, separate from the project document.
    QJsonArray words;
    bool missing=false, generated=false;
    bool video = false, audio = false, still = false;
};
namespace media {
bool validCube(QString path);
QString gradeFilter(QJsonObject fx,QString transfer,bool hdr,const QString& graph);
bool fcpxml(const gc::State& state,const QList<Asset>& assets,const QString& path,bool rangeOnly);
QString tool(QString name);
std::optional<double> meanLevelDB(const QString& path,double startSec,double durationSec);
double standardRate(double rate);
Asset probe(const QString& path, const QByteArray& json);
QStringList render(const gc::State& state, const QList<Asset>& assets, bool preview,
                   const QString& graphPath, const QString& output,bool rangeOnly=false,QVariantMap options={},int partFrames=0,const QString& manifest={});
}
