#pragma once
#include "Effects.h"
#include <QThread>
#include <QQueue>
#include <functional>

namespace gc {
struct CameraPath { QJsonObject data; };
}
namespace analysis {
struct Request {
    bool video=false;
    int id=0,asset=0;
    QString source,uid,key;
    qint64 first=0,last=0; // forward source interval, 48 kHz clock
    double fps=0,aspect=0,lockedZoom=0;
    QJsonObject settings,existing;
    bool adjust=false,force=false;
    bool cancelled=false;
    QString agent;
};
class Job final : public QThread {
    Q_OBJECT
public:
    Request request;
    bool cacheHit=false;
    QString error;
    QJsonObject result;
    explicit Job(Request r,QObject* parent):QThread(parent),request(std::move(r)) {}
    void run() override;
signals:
    void progressed(int percent);
};
using Bytes=std::function<void(const QByteArray&)>;
void execute(QString program,QStringList args,Bytes consume);
bool load(gc::Clip& clip,QJsonObject obj,QString kind);
void save(const gc::Clip& clip,QJsonObject& obj);
QVariantMap summary(const gc::Clip& clip,double rate);
Request interval(const gc::Clip& clip,const Asset& asset,double rate,fx::Edge edge={});
QString stem(const Request& request,QString mode,qint64& origin);
QList<Request> pending(const gc::State& state,const QList<Asset>& assets);
QJsonObject stabilize(const Request& request,std::function<void(int)> report,bool& cacheHit);
QJsonObject motionProfile(const QJsonObject& motion);
QVariantMap strengthKey(const gc::Clip& clip,double rate,int frame);
QVariantList projection(const gc::Clip& clip,double rate,double aspect,int delta);
QString warp(const gc::Clip& clip,double rate,double aspect,int lead,int frames);
}
