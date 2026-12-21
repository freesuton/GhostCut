#include "FrameView.h"
#include "Workspace.h"
#include <QStandardPaths>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QIcon>
#ifdef Q_OS_WIN
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QCryptographicHash>
#endif
#include <QFileInfo>

int main(int argc, char** argv) {
    QGuiApplication app(argc,argv);
    QCoreApplication::setOrganizationName("GhostCut");
    // Keep the original Qt storage identifier for existing settings and MCP sessions.
    QCoreApplication::setApplicationName("GhostCut Windows Dev");
    QGuiApplication::setApplicationDisplayName("GhostCut");
    QCoreApplication::setApplicationVersion(GHOSTCUT_VERSION);
    QGuiApplication::setWindowIcon(QIcon(":/UI/icon.png"));
    QQuickStyle::setStyle("Basic");
    qmlRegisterType<FrameView>("GhostCut",1,0,"FrameView");
    auto args=app.arguments().mid(1);
    bool temporary=args.contains("--smoke") || args.contains("--open");
    const auto home=QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QList<QUrl> files;
    if (!args.contains("--smoke"))
        for (auto arg:args) if (!arg.startsWith("--")) files.append(QUrl::fromLocalFile(QFileInfo(arg).absoluteFilePath()));
#ifdef Q_OS_WIN
    // Explorer opens files in the existing user's tab strip.
    QLocalServer server;
    if (!temporary) {
        const QString channel="GhostCutDev-"+QString::fromLatin1(QCryptographicHash::hash(home.toUtf8(),QCryptographicHash::Sha256).toHex());
        QLocalSocket other;
        other.connectToServer(channel);
        if (other.waitForConnected(500)) {
            QJsonArray paths;
            for (const auto& f:files) paths.append(f.toLocalFile());
            other.write(QJsonDocument(paths).toJson(QJsonDocument::Compact)+"\n");
            if (other.bytesToWrite() && !other.waitForBytesWritten(2000)) return 1;
            return 0;
        }
        server.setSocketOptions(QLocalServer::UserAccessOption);
        server.listen(channel);
    }
#endif
    Workspace workspace(temporary?QString():home);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextObject(&workspace);
    engine.rootContext()->setContextProperty("workspace",&workspace);
    engine.load(QUrl("qrc:/UI/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 1;
    if (app.arguments().contains("--smoke")) {
        QTimer::singleShot(700,&app,[&]{
            auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
            if (!window || !window->isVisible()) {app.exit(2);return;}
            auto args=app.arguments();
            int capture=args.indexOf("--capture");
            if (capture>=0 && !window->grabWindow().save(args.value(capture+1))) {app.exit(3);return;}
            app.exit(0);
        });
    }
#ifdef Q_OS_WIN
    QObject::connect(&server,&QLocalServer::newConnection,&workspace,[&]{
        while (auto* socket=server.nextPendingConnection()) {
            socket->setReadBufferSize(1024*1024);
            auto receive=[&,socket]{
                if (!socket->canReadLine()) return;
                QList<QUrl> urls;
                for (auto f:QJsonDocument::fromJson(socket->readLine()).array())
                    if (QFileInfo(f.toString()).exists()) urls.append(QUrl::fromLocalFile(f.toString()));
                workspace.handle(urls);
                auto* window=qobject_cast<QQuickWindow*>(engine.rootObjects().first());
                if (window->visibility()==QWindow::Minimized) window->showNormal();
                window->raise();window->requestActivate();
                socket->disconnectFromServer();
            };
            QObject::connect(socket,&QLocalSocket::disconnected,socket,&QObject::deleteLater);
            QObject::connect(socket,&QLocalSocket::readyRead,&workspace,receive);
            receive();
        }
    });
#endif
    if (!temporary) {
        workspace.restore();
        workspace.updates()->scheduleAutomatic();
    }
    workspace.handle(files);
    return app.exec();
}
