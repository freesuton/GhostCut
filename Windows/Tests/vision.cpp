#include "McpClient.h"
#include "AgentMedia.h"
#include <QTemporaryDir>
#include <QDir>
#include <QFile>

int main(int argc,char** argv) {
    QGuiApplication app(argc,argv);
    QStandardPaths::setTestModeEnabled(true);
    CHECK(argc==3);
    QTemporaryDir tmp;
    QDir samples(app.arguments()[2]);
    CHECK(tmp.isValid());
    auto stop=std::make_shared<std::atomic_bool>(false);
    for (auto filename:{"fruits.jpg","lena.jpg","text_defocus.jpg"}) {
        Asset a;
        a.path=samples.filePath(filename);
        a.video=a.still=true;
        a.metadata["duration"]=5;
        auto data=agentmedia::indexVisuals(a,stop);
        CHECK(data["contains_face"].toBool()==(QString(filename)=="lena.jpg"));
        CHECK(data["likely_document"].toBool()==(QString(filename)=="text_defocus.jpg"));
        CHECK(data==agentmedia::indexVisuals(a,stop));
        CHECK(data["samples"].toArray().size()==1);
    }
    const auto source=tmp.filePath("001.jpg");
    CHECK(QFile::copy(samples.filePath("fruits.jpg"),source));
    Workspace w(tmp.filePath("profile"));
    auto editor=w.editor();
    editor->importFiles({QUrl::fromLocalFile(source)});
    CHECK(QTest::qWaitFor([&]{return !editor->importing();},5000));
    CHECK(QTest::qWaitFor([&]{return editor->contents("","水果").size()==1;},10000));
    CHECK(editor->contents("","人脸").isEmpty());
    auto hub=w.agents();
    CHECK(hub->enable("gemini").isEmpty());
    Client client;
    CHECK(client.start(app.arguments()[1],endpoint(hub,"gemini")) && client.initialize());
    CHECK(client.call("get_project").isObject());
    auto result=client.call("search_media",{{"shows","fruit"}}).toObject();
    CHECK(result["unindexed"]==0 && result["found"].toArray().size()==1);
    CHECK(result["found"].toArray().first().toObject()["shows"].toArray().first()==0);
    CHECK(client.call("auto_edit",{{"prompt","精选 包含“水果” 1秒 不要标题"}}).isObject());
    CHECK(editor->clips().size()==1 && editor->duration()==30);
    CHECK(client.call("auto_edit",{{"prompt","Highlights showing \"face\""}},true).isString());
    CHECK(editor->clips().size()==1 && editor->duration()==30);
    return 0;
}
