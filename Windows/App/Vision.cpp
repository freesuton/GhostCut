#include "Vision.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QPainter>
#include <onnxruntime_cxx_api.h>
#include <array>
#include <cmath>
#include <numeric>

namespace {
QString path(QString file) {return QCoreApplication::applicationDirPath()+"/vision/"+file;}
struct Tag {
    QString label,aliases;
    std::array<float,512> vector;
};

class Models {
    Ort::Env env{ORT_LOGGING_LEVEL_ERROR,"GhostCut vision"};
    Ort::Session image{nullptr},face{nullptr};
    Ort::MemoryInfo mem=Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,OrtMemTypeDefault);
    std::vector<Tag> tags;

    Ort::Value input(const QImage& rgb,std::vector<float>& pixels,bool clip) {
        const int size=rgb.width(),stride=size*size;
        pixels.resize(3*stride);
        constexpr float mean[]={.48145466f,.4578275f,.40821073f},sd[]={.26862954f,.26130258f,.27577711f};
        for (int y=0;y<size;++y) {
            const auto* p=rgb.constScanLine(y);
            for (int x=0;x<size;++x,p+=3) for (int c=0;c<3;++c)
                pixels[c*stride+y*size+x]=clip?(p[c]/255.f-mean[c])/sd[c]:p[2-c];
        }
        int64_t shape[]={1,3,size,size};
        return Ort::Value::CreateTensor<float>(mem,pixels.data(),pixels.size(),shape,4);
    }

    bool hasFace(const QImage& src) {
        // YuNet requires an aspect-preserving BGR image and three feature scales.
        QImage rgb(640,640,QImage::Format_RGB888);
        rgb.fill(Qt::black);
        auto size=src.size().scaled(rgb.size(),Qt::KeepAspectRatio);
        QPainter painter(&rgb);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRect((640-size.width())/2,(640-size.height())/2,size.width(),size.height()),src);
        painter.end();
        std::vector<float> pixels;
        auto tensor=input(rgb,pixels,false);
        const char* in[]={"input"};
        const char* out[]={"cls_8","cls_16","cls_32","obj_8","obj_16","obj_32"};
        auto maps=face.Run(Ort::RunOptions{},in,&tensor,1,out,6);
        for (int i=0;i<3;++i) {
            auto n=maps[i].GetTensorTypeAndShapeInfo().GetElementCount();
            if (maps[i+3].GetTensorTypeAndShapeInfo().GetElementCount()!=n) throw QString("Invalid face model.");
            auto cls=maps[i].GetTensorData<float>(),obj=maps[i+3].GetTensorData<float>();
            for (size_t j=0;j<n;++j)
                if (std::clamp(cls[j],0.f,1.f)*std::clamp(obj[j],0.f,1.f)>.75f*.75f) return true;
        }
        return false;
    }
public:
    Models() {
        Ort::SessionOptions opt;
        opt.SetIntraOpNumThreads(2);
        opt.SetInterOpNumThreads(1);
        opt.AddConfigEntry("session.intra_op.allow_spinning","0");
        image=Ort::Session(env,QFileInfo(path("vision.onnx")).filesystemFilePath().c_str(),opt);
        face=Ort::Session(env,QFileInfo(path("face.onnx")).filesystemFilePath().c_str(),opt);
        QFile file(path("labels.json"));
        if (file.open(QIODevice::ReadOnly)) for (auto entry:QJsonDocument::fromJson(file.readAll()).array()) {
            auto row=entry.toObject();
            Tag t{row["label"].toString(),row["aliases"].toString(),{}};
            auto vec=row["vector"].toArray();
            if (vec.size()!=512 || t.label.isEmpty()) throw QString("Invalid visual search labels.");
            for (int i=0;i<512;++i) t.vector[i]=float(vec[i].toDouble());
            tags.push_back(t);
        }
        if (tags.empty()) throw QString("Visual search labels unavailable.");
    }

    QJsonObject describe(const QImage& src) {
        auto scaled=src.scaled(224,224,Qt::KeepAspectRatioByExpanding,Qt::SmoothTransformation);
        auto crop=scaled.copy((scaled.width()-224)/2,(scaled.height()-224)/2,224,224);
        std::vector<float> pixels;
        auto tensor=input(crop.convertToFormat(QImage::Format_RGB888),pixels,true);
        const char* in[]={"pixel_values"};
        const char* out[]={"image_embeds"};
        auto result=image.Run(Ort::RunOptions{},in,&tensor,1,out,1);
        if (result[0].GetTensorTypeAndShapeInfo().GetElementCount()!=512) throw QString("Invalid scene model.");
        auto v=result[0].GetTensorData<float>();
        double norm=std::sqrt(std::inner_product(v,v+512,v,0.));
        std::vector<std::pair<double,int>> rank;
        if (norm>0) for (int i=0;i<int(tags.size());++i)
            rank.emplace_back(std::inner_product(v,v+512,tags[i].vector.begin(),0.)/norm,i);
        std::sort(rank.rbegin(),rank.rend());
        QStringList labels;
        bool document=false;
        for (auto [similarity,i]:rank) {
            if (labels.size()>=2 || similarity<.19 || similarity<rank.front().first-.012) break;
            const auto& tag=tags[i];
            labels<<tag.label+" "+tag.aliases;
            document|=tag.aliases.contains("document");
        }
        bool portrait=hasFace(src);
        if (portrait) labels<<"face people 人脸 人物";
        return {{"tags",QJsonArray::fromStringList(labels)},{"face",portrait},{"document",document}};
    }
};
}

QJsonObject vision::describe(const QImage& image) {
    // Share one bounded CPU session across all tabs and MCP connections.
    static QMutex mutex;
    QMutexLocker lock(&mutex);
    try {
        static Models models;
        return models.describe(image);
    } catch (const Ort::Exception&) {throw QString("Offline visual models unavailable or incompatible.");}
}
