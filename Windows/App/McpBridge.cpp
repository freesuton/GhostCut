#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QThread>
#include <cstdio>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

// Console-only MCP transport. stdout is reserved for newline-delimited JSON-RPC.
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    if (argc!=2 || !app.arguments()[1].startsWith("ghostcut-dev-")) return 2;
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    QLocalSocket socket;
    bool connected=false;
    for (int attempt=0;attempt<6 && !connected;++attempt) {
        if (attempt) QThread::msleep(150);
        socket.connectToServer(app.arguments()[1]);
        connected=socket.waitForConnected(500);
        if (!connected) socket.abort();
    }
    if (!connected) {
        fprintf(stderr,"Open GhostCut Dev and enable this connection in Magic.\n");
        return 1;
    }
    QByteArray line;
    for (;;) {
        const int ch=getchar();
        if (ch==EOF) return 0;
        if (ch!='\n') {
            if (line.size()>=1024*1024) return 3;
            line.append(char(ch));
            continue;
        }
        if (line.endsWith('\r')) line.chop(1);
        if (line.trimmed().isEmpty()) {line.clear();continue;}
        line+='\n';
        if (socket.state()!=QLocalSocket::ConnectedState || socket.write(line)!=line.size()) return 1;
        while (socket.bytesToWrite()) if (!socket.waitForBytesWritten()) return 1;
        line.clear();
        // Each local request gets a response line. Empty lines acknowledge notifications.
        while (!socket.canReadLine()) if (!socket.waitForReadyRead(330000)) return 1;
        auto response=socket.readLine();
        if (response.size()>1) {
            if (fwrite(response.constData(),1,response.size(),stdout)!=size_t(response.size())) return 1;
            fflush(stdout);
        }
    }
}
