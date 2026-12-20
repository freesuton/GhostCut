#include "Editor.h"
#include "Typeset.h"
#include <QGuiApplication>
#include <QStandardPaths>
#include <QImage>
#include <QThread>
#include <QElapsedTimer>
#include <QDir>
#include <cstdlib>
#include <iostream>
#define CHECK(x) do { if (!(x)) { std::cerr << __LINE__ << " failed " << #x << "\n"; std::exit(1); } } while(false)
template<class F> void waitFor(F predicate) {
    QElapsedTimer t;t.start();
    while (!predicate()) {
        QCoreApplication::processEvents();
        CHECK(t.elapsed()<90000);
        QThread::msleep(10);
    }
}
int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir temp;
    gc::State chinese;
    gc::Clip sample;sample.asset=0;sample.track=-1;sample.captioned=true;sample.length=60;
    chinese.clips.push_back(sample);
    Asset voice;
    voice.words=QJsonArray{QJsonObject{{"start",0},{"end",.2},{"text","你"}},QJsonObject{{"start",.2},{"end",.4},{"text","好"}}};
    CHECK(typeset::blocks(chinese,{voice}).first().toMap()["text"]=="你好");
    Editor e;
    QObject::connect(&e,&Editor::statusChanged,[&]{std::cout<<e.status().toStdString()<<std::endl;});
    QObject::connect(&e,&Editor::problem,[&](QString msg){std::cerr<<msg.toStdString()<<std::endl;});
    e.frameSize(480,270);
    CHECK(e.addTitle(0)==0);
    auto id=e.clips()[0].toMap()["id"].toInt();
    CHECK(e.duration()==150);
    e.setTitle(id,{{"string","你好\nGhostCut"},{"outline.on",true},{"shadow.on",true},{"color",QColor("#defefe")},{"size",140}});
    CHECK(e.addTitle(0)==0 && e.addTitle(0)==150);
    e.action("Undo",0);e.action("Undo",0);
    CHECK(e.duration()==150 && e.clips().size()==1);
    auto doc=temp.filePath("title.ghostcut");
    CHECK(e.write(doc,temp.path()));
    Editor opened;CHECK(opened.load(doc,temp.path()) && !opened.restricted());
    CHECK(opened.clips()[0].toMap()["title"].toMap()["string"]=="你好\nGhostCut");
    waitFor([&]{return !e.preparing();});
    QString output=temp.filePath("title.mp4");
    e.exportTo(QUrl::fromLocalFile(output));
    waitFor([&]{return !e.exporting();});
    auto illuminated=[](QString path,double seconds) {
        QProcess p;p.start(media::tool("ffmpeg"),{"-v","error","-ss",QString::number(seconds),"-i",path,"-frames:v","1","-f","rawvideo","-pix_fmt","gray","pipe:1"});
        CHECK(p.waitForFinished(15000) && p.exitCode()==0);
        auto bytes=p.readAllStandardOutput();CHECK(bytes.size()==480*270);
        return std::count_if(bytes.begin(),bytes.end(),[](unsigned char c){return c>100;});
    };
    CHECK(illuminated(e.preview().toLocalFile(),1)>300 && illuminated(output,1)>300);
    if(argc>1) {
        auto src=temp.filePath("speech.wav");
        CHECK(QFile::copy(app.arguments()[1],src));
        Editor t;t.frameSize(480,270);
        QObject::connect(&t,&Editor::statusChanged,[&]{std::cout<<t.status().toStdString()<<std::endl;});
        QObject::connect(&t,&Editor::problem,[&](QString msg){std::cerr<<msg.toStdString()<<std::endl;});
        t.importFiles({QUrl::fromLocalFile(src)});
        waitFor([&]{return !t.importing();});
        CHECK(t.add(0,0,1,0) && t.canCaption());
        t.toggleCaptions();CHECK(t.transcribing());t.cancelSpeech();CHECK(!t.transcribing() && t.captions().empty());
        t.toggleCaptions();
        waitFor([&]{return !t.transcribing() && !t.preparing();});
        CHECK(t.captions().size()>=3 && t.allCaptioned());
        auto first=t.captions()[0].toMap();std::cout<<first["text"].toString().toStdString()<<std::endl;
        t.setCaptionText(first["key"].toString(),"字幕测试");
        t.setCaptionStyle({{"size",92},{"highlight",true},{"reveal",true}});
        CHECK(t.captions()[0].toMap()["text"]=="字幕测试");
        int start=t.captions()[0].toMap()["start"].toInt();
        auto audio=t.clips()[0].toMap()["id"].toInt();
        t.drag(audio,0,30,0,0,true);
        CHECK(t.captions()[0].toMap()["start"].toInt()==start+30);
        t.drag(audio,-1,5,0,0,true);
        CHECK(t.captions()[0].toMap()["start"].toInt()==std::max(start+30,35));
        waitFor([&]{return !t.preparing();});
        CHECK(illuminated(t.preview().toLocalFile(),(start+36)/30.)>40);
        QString subtitled=temp.filePath("captions.mp4");
        t.exportTo(QUrl::fromLocalFile(subtitled));
        waitFor([&]{return !t.exporting();});
        CHECK(illuminated(subtitled,0)==0 && illuminated(subtitled,(start+36)/30.)>40);
        CHECK(t.write(doc,temp.path()));
        Editor copy;CHECK(copy.load(doc,temp.path()) && !copy.restricted());
        CHECK(copy.captions().first().toMap()["text"]=="字幕测试");
        t.toggleCaptions();CHECK(t.captions().empty());
        t.action("Undo",0);CHECK(!t.captions().empty());
    }
    std::cout<<"Typesetting OK\n";
}
