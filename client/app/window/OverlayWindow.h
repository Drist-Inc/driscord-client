#pragma once

#include <QPointer>
#include <QQuickWindow>
#include <QRect>
#include <QtQml/qqmlregistration.h>

namespace LayerShellQt {
    class Window;
}

class OverlayWindow : public QQuickWindow {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool interactive READ interactive WRITE setInteractive NOTIFY interactiveChanged)
    Q_PROPERTY(QRect overlayGeometry READ overlayGeometry WRITE setOverlayGeometry NOTIFY overlayGeometryChanged)

public:
    explicit OverlayWindow(QWindow* parent = nullptr);
    ~OverlayWindow() override;

    bool interactive() const;
    void setInteractive(bool interactive);
    QRect overlayGeometry() const;
    void setOverlayGeometry(const QRect& geometry);
    void setOverlayScreen(QScreen* screen);
    bool usesLayerShell() const;
    Q_INVOKABLE void activateOverlayEditor();

signals:
    void closeRequested();
    void interactiveChanged();
    void overlayGeometryChanged();

protected:
    bool event(QEvent* event) override;

private:
    enum class SurfaceState
    {
        Absent,
        Created,
        Remapping,
    };
    void applyFlags();
    void applyLayerGeometry();
    void applyNativeProperties();

    bool m_interactive = false;
    QRect m_overlayGeometry;
    LayerShellQt::Window* m_layerWindow = nullptr;
    SurfaceState m_surfaceState = SurfaceState::Absent;
    QPointer<QScreen> m_roleScreen;
};
