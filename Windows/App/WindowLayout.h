#pragma once
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QWindow>
#include <memory>

// One main window per workspace. Never store desktop state inside a project file.
class WindowLayout final : public QObject {
    Q_OBJECT
public:
    WindowLayout(const QString& home, bool dev, QObject* parent=nullptr);
    Q_INVOKABLE void attach(QWindow* window);
    Q_INVOKABLE QVariant read(const QString& key, const QVariant& fallback) const;
    Q_INVOKABLE void write(const QString& key, const QVariant& value);
    static QRect fitted(QRect relative, QRect area, QSize minimum);
private:
    std::unique_ptr<QSettings> settings;
    QPointer<QWindow> view;
    QTimer delay, displayDelay;
    QString configuration;
    bool applying=false, pending=false;
    void watch(QScreen*);
    void displaysChanged();
    void restore(bool initial);
    void save();
    bool eventFilter(QObject*,QEvent*) override;
};
