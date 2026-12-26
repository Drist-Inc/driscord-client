#pragma once

#include <QObject>
#include <QPointer>
#include <QQuickWindow>
#include <QtQml/qqmlregistration.h>
#include <memory>

class NativeResizePump : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickWindow* window READ window WRITE setWindow NOTIFY windowChanged REQUIRED)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)

public:
    explicit NativeResizePump(QObject* parent = nullptr);
    ~NativeResizePump() override;
    QQuickWindow* window() const;
    void setWindow(QQuickWindow* window);
    bool enabled() const;
    void setEnabled(bool enabled);

#ifdef Q_OS_WIN
    static void installMainWindowHandler(QQuickWindow& window);
#endif

signals:
    void windowChanged();
    void enabledChanged();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    class Native;
    std::unique_ptr<Native> m_native;
    QPointer<QQuickWindow> m_window;
    bool m_enabled = false;
};
