#include "WindowLayout.h"
#include <QCryptographicHash>
#include <QGuiApplication>
#include <QScreen>

namespace {
QString displayID(QScreen* screen) {
    // Use the monitor serial when available, since Windows can renumber display ports.
    const auto serial=screen->serialNumber();
    const auto id=screen->manufacturer()+'|'+screen->model()+'|'+(serial.isEmpty()?screen->name():serial);
    return QString::fromLatin1(QCryptographicHash::hash(id.toUtf8(),QCryptographicHash::Sha256).toHex());
}
QString configurationKey() {
    QStringList ids;
    for (auto* screen:QGuiApplication::screens()) ids.append(displayID(screen));
    ids.sort();
    return "windows/"+ids.join('-');
}
}

WindowLayout::WindowLayout(const QString& home,bool dev,QObject* parent):QObject(parent) {
    if (home.isEmpty()) return;
    settings=std::make_unique<QSettings>(home+(dev?"/layout-dev.ini":"/layout.ini"),QSettings::IniFormat);
    delay.setSingleShot(true);
    displayDelay.setSingleShot(true);
    connect(&delay,&QTimer::timeout,this,&WindowLayout::save);
    connect(&displayDelay,&QTimer::timeout,this,[this]{restore(false);});
}

QVariant WindowLayout::read(const QString& key,const QVariant& fallback) const {
    auto value=settings?settings->value("panels/"+key,fallback):fallback;
    // INI files can return strings for previously persisted booleans and numbers.
    if (!value.convert(fallback.metaType())) return fallback;
    return value;
}

void WindowLayout::write(const QString& key,const QVariant& value) {
    if (settings) settings->setValue("panels/"+key,value);
}

QRect WindowLayout::fitted(QRect relative,QRect area,QSize minimum) {
    const auto size=relative.size().expandedTo(minimum).boundedTo(area.size());
    return {area.x()+qBound(0,relative.x(),area.width()-size.width()),
            area.y()+qBound(0,relative.y(),area.height()-size.height()),size.width(),size.height()};
}

void WindowLayout::watch(QScreen* screen) {
    connect(screen,&QScreen::availableGeometryChanged,this,&WindowLayout::displaysChanged);
    connect(screen,&QScreen::geometryChanged,this,&WindowLayout::displaysChanged);
}

void WindowLayout::displaysChanged() {
    pending=true;
    delay.stop();
    displayDelay.start(400);
}

void WindowLayout::attach(QWindow* window) {
    if (!window || window==view) return;
    view=window;
    if (!settings) { view->show(); return; }
    for (auto* screen:QGuiApplication::screens()) watch(screen);
    connect(qGuiApp,&QGuiApplication::screenAdded,this,[this](QScreen* s){watch(s);displaysChanged();});
    connect(qGuiApp,&QGuiApplication::screenRemoved,this,&WindowLayout::displaysChanged);
    connect(qGuiApp,&QGuiApplication::aboutToQuit,this,&WindowLayout::save);
    view->installEventFilter(this);
    restore(true);
}

bool WindowLayout::eventFilter(QObject* object,QEvent* event) {
    if (object==view && !applying) {
        switch (event->type()) {
        case QEvent::Close:
        case QEvent::Hide: save(); break;
        case QEvent::WindowStateChange:
            if (pending) displaysChanged();
            [[fallthrough]];
        case QEvent::Move:
        case QEvent::Resize:
            if (!pending) delay.start(200);
            break;
        default: break;
        }
    }
    return false;
}

void WindowLayout::save() {
    if (!view || !view->screen() || applying || pending || configuration!=configurationKey() ||
        view->windowStates() & (Qt::WindowFullScreen|Qt::WindowMinimized)) return;
    const auto screen=view->screen();
    const auto area=screen->availableGeometry();
    const bool maximized=view->windowStates().testFlag(Qt::WindowMaximized);
    auto record=settings->value(configuration).toMap();
    const auto id=displayID(screen);
    if (record["screen"]!=id) record.clear();
    record["screen"]=id;
    record["maximized"]=maximized;
    // Store the normal client size and the top-left corner of the outer frame.
    if (!maximized || !record.contains("rect")) {
        const QRect r(view->framePosition()-area.topLeft(),view->size());
        if (r.isEmpty()) return;
        record["rect"]=r;
    }
    settings->setValue(configuration,record);
    settings->setValue("last",record);
    settings->sync();
}

void WindowLayout::restore(bool initial) {
    if (!view || (!initial && (view->windowStates() & (Qt::WindowFullScreen|Qt::WindowMinimized)))) return;
    applying=true;
    pending=false;
    configuration=configurationKey();
    const auto saved=settings->value(configuration,settings->value("last")).toMap();
    auto* screen=QGuiApplication::primaryScreen();
    for (auto* candidate:QGuiApplication::screens()) {
        if (displayID(candidate)==saved["screen"].toString()) {screen=candidate;break;}
    }
    auto rect=saved["rect"].toRect();
    if (screen && rect.isValid()) {
        if (!initial && view->windowState()==Qt::WindowMaximized) view->showNormal();
        view->setScreen(screen);
        view->create();
        const auto margins=view->frameMargins();
        const auto area=screen->availableGeometry().adjusted(0,0,-margins.left()-margins.right(),-margins.top()-margins.bottom());
        const auto result=fitted(rect,area,view->minimumSize());
        view->resize(result.size());
        view->setFramePosition(result.topLeft());
        if (saved["maximized"].toBool()) view->showMaximized();
    }
    if (initial && !view->isVisible()) view->show();
    applying=false;
    delay.start(200);
}
