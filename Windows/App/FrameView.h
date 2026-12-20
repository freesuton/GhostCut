#pragma once
#include <QPainter>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QVideoFrame>
#include <QVideoSink>

// VideoOutput uses the GPU scene graph. Keep a CPU frame for paused seeks and
// for the software scene graph used by headless tests and low-end machines.
class FrameView : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(qint64 timestamp READ timestamp NOTIFY timestampChanged)
    Q_PROPERTY(QVideoSink* sink READ sink WRITE setSink NOTIFY sinkChanged)
public:
    explicit FrameView(QQuickItem* parent=nullptr) : QQuickPaintedItem(parent) {
        connect(this,&QQuickItem::visibleChanged,this,&FrameView::refresh);
    }
    qint64 timestamp() const {return pts;}
    QVideoSink* sink() const {return video;}
    void setSink(QVideoSink* value) {
        if (video==value) return;
        if (video) disconnect(video,nullptr,this,nullptr);
        video=value;
        if (video) connect(video,&QVideoSink::videoFrameChanged,this,&FrameView::refresh);
        emit sinkChanged();
        refresh();
    }
    void paint(QPainter* p) override {
        if (image.isNull()) return;
        auto size=QSizeF(image.size()).scaled(boundingRect().size(),Qt::KeepAspectRatio);
        QRectF target(QPointF(),size);
        target.moveCenter(boundingRect().center());
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        p->drawImage(target,image);
    }
signals:
    void sinkChanged();
    void timestampChanged();
private:
    QPointer<QVideoSink> video;
    QImage image;
    qint64 pts=-1,renderedPts=-2;
    void refresh() {
        const auto frame=video?video->videoFrame():QVideoFrame();
        const qint64 nextPts=frame.startTime();
        if (pts!=nextPts) {pts=nextPts;emit timestampChanged();}
        if (!isVisible()) { image={}; renderedPts=-2; return; }
        if (!frame.isValid()) { image={}; renderedPts=-2; update(); return; }
        if (renderedPts==nextPts && !image.isNull()) return;
        image=frame.toImage();
        renderedPts=nextPts;
        update();
    }
};
