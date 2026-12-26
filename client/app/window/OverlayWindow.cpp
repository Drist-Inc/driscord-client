#include "window/OverlayWindow.h"

#include <QCloseEvent>
#include <QEvent>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include <QPointer>
#include <QScreen>
#include <optional>

#ifdef DRISCORD_LAYER_SHELL
#include <LayerShellQt/Window>
#endif

#ifdef Q_OS_MACOS
void applyMacOverlayProperties(QWindow* window, bool interactive);
#endif

OverlayWindow::OverlayWindow(QWindow* parent)
    : QQuickWindow(parent) {
    applyFlags();
    connect(this, &QWindow::transientParentChanged, this, [this](QWindow* owner) {
        if (owner)
            setTransientParent(nullptr);
    });
#ifdef DRISCORD_LAYER_SHELL
    if (QGuiApplication::platformName().startsWith(QLatin1StringView("wayland"))) {
        // A wl_surface can have only one role. Install the per-window shell
        // before QML makes this window visible and Qt creates an xdg_toplevel.
        m_layerWindow = LayerShellQt::Window::get(this);
        m_layerWindow->setScope(QStringLiteral("driscord-voice-overlay"));
        m_layerWindow->setLayer(LayerShellQt::Window::LayerOverlay);
        m_layerWindow->setAnchors(
            LayerShellQt::Window::Anchors{LayerShellQt::Window::AnchorTop, LayerShellQt::Window::AnchorLeft});
        m_layerWindow->setExclusiveZone(-1);
        m_layerWindow->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
        m_layerWindow->setActivateOnShow(false);
        m_layerWindow->setCloseOnDismissed(false);
    }
#endif
    connect(this, &QWindow::screenChanged, this, [this] {
        if (m_layerWindow && m_surfaceState == SurfaceState::Created && m_roleScreen != screen()) {
            // Qt can reassign the screen while processing a native output
            // event. Retire that platform window after its event stack ends.
            QMetaObject::invokeMethod(this, [this] { setOverlayScreen(screen()); }, Qt::QueuedConnection);
            return;
        }
        applyLayerGeometry();
    });
    const auto geometryChanged = [this] {
        if (!m_layerWindow)
            emit overlayGeometryChanged();
    };
    connect(this, &QWindow::xChanged, this, geometryChanged);
    connect(this, &QWindow::yChanged, this, geometryChanged);
    connect(this, &QWindow::widthChanged, this, geometryChanged);
    connect(this, &QWindow::heightChanged, this, geometryChanged);
}

OverlayWindow::~OverlayWindow() = default;

bool OverlayWindow::interactive() const { return m_interactive; }

void OverlayWindow::setInteractive(bool interactive) {
    if (m_interactive == interactive)
        return;
    m_interactive = interactive;
    applyFlags();
#ifdef DRISCORD_LAYER_SHELL
    if (m_layerWindow)
        m_layerWindow->setKeyboardInteractivity(interactive ? LayerShellQt::Window::KeyboardInteractivityOnDemand
                                                            : LayerShellQt::Window::KeyboardInteractivityNone);
#endif
    applyNativeProperties();
    if (m_layerWindow)
        update();
    emit interactiveChanged();
}

QRect OverlayWindow::overlayGeometry() const { return m_layerWindow ? m_overlayGeometry : geometry(); }

void OverlayWindow::setOverlayGeometry(const QRect& geometry) {
    if (geometry.width() <= 0 || geometry.height() <= 0)
        return;
    const auto previous = overlayGeometry();
    m_overlayGeometry = geometry;
    setGeometry(geometry);
    applyLayerGeometry();
    if (m_layerWindow && previous != geometry)
        emit overlayGeometryChanged();
}

bool OverlayWindow::usesLayerShell() const { return m_layerWindow != nullptr; }

void OverlayWindow::activateOverlayEditor() {
    if (m_interactive && isVisible())
        requestActivate();
}

void OverlayWindow::setOverlayScreen(QScreen* target) {
    if (!target)
        return;
    if (m_surfaceState == SurfaceState::Remapping) {
        QMetaObject::invokeMethod(
            this,
            [this, target = QPointer<QScreen>(target)] { setOverlayScreen(target); },
            Qt::QueuedConnection);
        return;
    }
    // The layer-shell output is chosen when its role is created. Unlike a
    // normal desktop window, changing its coordinates cannot move it to a
    // different output.
    const bool remap = m_layerWindow && handle() && m_roleScreen != target;
    if (screen() == target && !remap) {
        applyLayerGeometry();
        return;
    }
    const bool shown = isVisible();
    if (remap) {
        m_surfaceState = SurfaceState::Remapping;
        hide();
        destroy();
    }
    setScreen(target);
    applyLayerGeometry();
    if (remap && shown)
        show();
    if (remap)
        m_surfaceState = handle() ? SurfaceState::Created : SurfaceState::Absent;
}

void OverlayWindow::applyFlags() {
    Qt::WindowFlags flags = Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::NoDropShadowWindowHint;
    if (QGuiApplication::platformName() == QLatin1StringView("xcb"))
        flags |= Qt::BypassWindowManagerHint;
    if (!m_interactive)
        flags |= Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput;
    setFlags(flags);
}

void OverlayWindow::applyLayerGeometry() {
#ifdef DRISCORD_LAYER_SHELL
    if (!m_layerWindow || !screen())
        return;
    m_layerWindow->setScreen(screen());
    if (!m_overlayGeometry.isValid())
        return;
    m_layerWindow->setDesiredSize(m_overlayGeometry.size());
    // QML constrains the HUD to the available area when Qt knows it. Layer
    // coordinates still refer to the full output, without another compositor
    // offset for panels that Qt may not include in availableGeometry().
    const auto origin = screen()->geometry().topLeft();
    m_layerWindow->setMargins(QMargins(m_overlayGeometry.x() - origin.x(), m_overlayGeometry.y() - origin.y(), 0, 0));
    // Layer state is double buffered. A position-only drag also needs a
    // surface commit when the overlay's scene has no running animations.
    update();
#endif
}

void OverlayWindow::applyNativeProperties() {
#ifdef Q_OS_MACOS
    if (handle())
        applyMacOverlayProperties(this, m_interactive);
#endif
}

bool OverlayWindow::event(QEvent* event) {
    const auto type = event->type();
    if (type == QEvent::Close) {
        static_cast<QCloseEvent*>(event)->ignore();
        emit closeRequested();
        return true;
    }
    if (type == QEvent::DeferredDelete)
        return QQuickWindow::event(event);
    const auto surfaceType = type == QEvent::PlatformSurface
                                 ? std::optional<QPlatformSurfaceEvent::SurfaceEventType>(
                                       static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType())
                                 : std::nullopt;
    QPointer<OverlayWindow> alive(this);
    const bool result = QQuickWindow::event(event);
    if (!alive)
        return result;
    if (m_layerWindow && surfaceType) {
        switch (*surfaceType) {
            case QPlatformSurfaceEvent::SurfaceCreated:
                m_roleScreen = screen();
                if (m_surfaceState != SurfaceState::Remapping)
                    m_surfaceState = SurfaceState::Created;
                break;
            case QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed:
                m_roleScreen.clear();
                if (m_surfaceState != SurfaceState::Remapping)
                    m_surfaceState = SurfaceState::Absent;
                break;
        }
    }
    if (type == QEvent::Show || surfaceType == QPlatformSurfaceEvent::SurfaceCreated)
        applyNativeProperties();
    return result;
}
