#include "window/StreamWindow.h"

#include "utils/log.hpp"
#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPlatformSurfaceEvent>
#include <QPointer>
#include <QQuickItem>
#include <QResizeEvent>
#include <QSGRenderNode>
#include <QSGRendererInterface>
#include <QScreen>
#include <QSurfaceFormat>
#include <QtMath>
#include <algorithm>
#include <limits>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
#ifdef __EMSCRIPTEN__
    QPointer<StreamWindow> browserFullscreenOwner;

    // clang-format off
    EM_JS(void, updateBrowserFullscreen, (int enabled), {
        const active = Module.driscordBrowserFullscreen;
        if (!enabled) {
            if (active) {
                active.wanted = false;
                active.exitIfFullscreen();
            }
            return;
        }
        if (active) {
            active.wanted = true;
            return;
        }
        const screen = document.getElementById("screen");
        if (!screen || !document.fullscreenEnabled || document.fullscreenElement)
            return;

        const request = {
            wanted: true,
            entered: false,
            exitIfFullscreen: () => {
                if (document.fullscreenElement === screen)
                    document.exitFullscreen().catch(() => {});
            },
        };
        const cleanup = () => {
            document.removeEventListener("fullscreenchange", onFullscreenChange);
            delete Module.driscordBrowserFullscreen;
        };
        const onFullscreenChange = () => {
            if (document.fullscreenElement === screen) {
                request.entered = true;
                return;
            }
            if (!request.entered)
                return;
            cleanup();
            if (request.wanted)
                _driscord_browser_fullscreen_exited();
        };
        Module.driscordBrowserFullscreen = request;
        document.addEventListener("fullscreenchange", onFullscreenChange);
        screen.requestFullscreen({navigationUI: "hide"}).then(() => {
            request.entered = true;
            if (!request.wanted)
                request.exitIfFullscreen();
        }, cleanup);
    });
// clang-format on
#endif

class SoftwareCornerMaskNode final : public QSGRenderNode {
public:
    explicit SoftwareCornerMaskNode(QQuickWindow* window)
        : m_window(window) {}

    void setBounds(const QRectF& bounds, qreal radius) {
        m_bounds = bounds;
        m_corners = {};
        m_corners.setFillRule(Qt::OddEvenFill);
        m_corners.addRect(bounds);
        m_corners.addRoundedRect(bounds, radius, radius);
        markDirty(QSGNode::DirtyGeometry);
    }

    void render(const RenderState* state) override {
        auto* painter = static_cast<QPainter*>(
            m_window->rendererInterface()->getResource(m_window, QSGRendererInterface::PainterResource));
        if (!painter)
            return;

        // The software damage region is already in window coordinates.
        if (const auto* clip = state->clipRegion())
            painter->setClipRegion(*clip, Qt::ReplaceClip);
        painter->setWorldTransform(matrix()->toTransform());
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setCompositionMode(QPainter::CompositionMode_DestinationOut);
        painter->fillPath(m_corners, Qt::black);
    }

    RenderingFlags flags() const override { return BoundedRectRendering; }
    QRectF rect() const override { return m_bounds; }

private:
    QQuickWindow* m_window;
    QRectF m_bounds;
    QPainterPath m_corners;
};

class SoftwareCornerMask final : public QQuickItem {
public:
    explicit SoftwareCornerMask(StreamWindow* window)
        : QQuickItem(window->contentItem())
        , m_window(window) {
        setFlag(ItemHasContents);
        setZ(std::numeric_limits<qreal>::max());
        setSize(window->size());
        connect(window, &QWindow::widthChanged, this, [this] { setWidth(m_window->width()); });
        connect(window, &QWindow::heightChanged, this, [this] { setHeight(m_window->height()); });
        connect(window, &StreamWindow::cornerRadiusChanged, this, &QQuickItem::update);
    }

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override {
        if (m_window->cornerRadius() <= 0 ||
            m_window->rendererInterface()->graphicsApi() != QSGRendererInterface::Software) {
            delete oldNode;
            return nullptr;
        }

        auto* node = static_cast<SoftwareCornerMaskNode*>(oldNode);
        if (!node)
            node = new SoftwareCornerMaskNode(m_window);
        const qreal radius = std::min(m_window->cornerRadius(), std::min(width(), height()) / 2);
        node->setBounds(boundingRect(), radius);
        return node;
    }

private:
    StreamWindow* m_window;
};

QSize aspectSize(const QSize& proposed,
                 const QSize& minimum,
                 const QSize& maximum,
                 qreal ratio,
                 int inset,
                 Qt::Edges edges) {
    const auto minSize = minimum.expandedTo(QSize(1, 1));
    const auto maxSize = maximum.expandedTo(minSize);
    const qreal lower = std::max<qreal>(minSize.width(), std::max(1, minSize.height() - inset) * ratio);
    const qreal upper = std::min<qreal>(maxSize.width(), (maxSize.height() - inset) * ratio);
    if (lower > upper || qCeil(lower) > qFloor(upper))
        return proposed.expandedTo(minSize).boundedTo(maxSize);
    const bool horizontal = edges.testFlag(Qt::LeftEdge) || edges.testFlag(Qt::RightEdge);
    const bool vertical = edges.testFlag(Qt::TopEdge) || edges.testFlag(Qt::BottomEdge);
    const qreal width = proposed.width();
    const qreal height = std::max(1, proposed.height() - inset);
    qreal desired = width;
    if (vertical && !horizontal)
        desired = height * ratio;
    else if (vertical && horizontal)
        desired = ratio >= 1 ? (width + height / ratio) / (1 + 1 / ratio / ratio)
                             : ratio * (ratio * width + height) / (ratio * ratio + 1);
    const int constrainedWidth = qRound(std::clamp(desired, qreal(qCeil(lower)), qreal(qFloor(upper))));
    return {constrainedWidth, qRound(constrainedWidth / ratio) + inset};
}

QRect anchoredRect(const QRect& proposed, const QSize& size, Qt::Edges edges) {
    const bool horizontal = edges.testFlag(Qt::LeftEdge) || edges.testFlag(Qt::RightEdge);
    const bool vertical = edges.testFlag(Qt::TopEdge) || edges.testFlag(Qt::BottomEdge);
    const int x = !horizontal                    ? qRound(proposed.x() + (proposed.width() - size.width()) / 2.0)
                  : edges.testFlag(Qt::LeftEdge) ? proposed.x() + proposed.width() - size.width()
                                                 : proposed.x();
    const int y = !vertical                     ? qRound(proposed.y() + (proposed.height() - size.height()) / 2.0)
                  : edges.testFlag(Qt::TopEdge) ? proposed.y() + proposed.height() - size.height()
                                                : proposed.y();
    return {QPoint(x, y), size};
}
} // namespace

#ifdef __EMSCRIPTEN__
extern "C" EMSCRIPTEN_KEEPALIVE void driscord_browser_fullscreen_exited() {
    const auto owner = browserFullscreenOwner;
    browserFullscreenOwner.clear();
    if (owner)
        emit owner->browserFullscreenExited();
}
#endif

StreamWindow::StreamWindow(QWindow* parent)
    : QQuickWindow(parent) {
    // The software scenegraph cannot run the QML shader mask. Clear its
    // corners after painting the video and controls, including item grabs.
    new SoftwareCornerMask(this);
#ifdef Q_OS_WIN
    m_pointerTimer.setInterval(16);
    m_pointerTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_pointerTimer, &QTimer::timeout, this, &StreamWindow::updatePointerGeometry);
    // An alpha-capable surface selects Qt's DirectComposition path with D3D11.
    QSurfaceFormat surfaceFormat = format();
    surfaceFormat.setAlphaBufferSize(8);
    setFormat(surfaceFormat);
#endif
    connect(this, &QWindow::visibleChanged, this, &StreamWindow::fullscreenVisibleChanged);
    connect(this, &QWindow::visibilityChanged, this, [this](QWindow::Visibility visibility) {
#ifdef Q_OS_WIN
        if (visibility != QWindow::Windowed)
            stopPointerGeometry();
#endif
        if (visibility == QWindow::Windowed)
            enforceAspectRatio(Qt::RightEdge, true);
        applyCornerMask();
    });
    connect(this, &QWindow::screenChanged, this, &StreamWindow::watchAspectScreen);
    watchAspectScreen(screen());
#ifdef Q_OS_WIN
    // VideoOutput updates arrive with the source cadence. Keep video windows
    // on Qt's display cadence, as animations do in the main call.
    connect(this, &QQuickWindow::frameSwapped, this, &StreamWindow::requestPlaybackFrame, Qt::QueuedConnection);
#endif
    connect(this, &QWindow::transientParentChanged, this, [this](QWindow* owner) {
        disconnect(m_screenConnection);
        if (owner) {
            setScreen(owner->screen());
            m_screenConnection = connect(owner, &QWindow::screenChanged, this, &QWindow::setScreen);
        }
    });
}

void StreamWindow::setFullscreenVisible(bool visible) {
    if (!visible) {
        hide();
        return;
    }
    if (const auto* owner = transientParent())
        setScreen(owner->screen());
    showFullScreen();
    requestActivate();
}

void StreamWindow::setBrowserFullscreen(bool enabled) {
#ifdef __EMSCRIPTEN__
    if (enabled)
        browserFullscreenOwner = this;
    else if (browserFullscreenOwner != this)
        return;
    else
        browserFullscreenOwner.clear();
    updateBrowserFullscreen(enabled);
#else
    Q_UNUSED(enabled);
#endif
}

void StreamWindow::closeEvent(QCloseEvent* event) {
#ifdef Q_OS_WIN
    stopPointerGeometry();
#endif
    const QPointer<StreamWindow> guard(this);
    emit dismissed();
    if (guard)
        QQuickWindow::closeEvent(event);
}

bool StreamWindow::videoPlaying() const { return m_videoPlaying; }

bool StreamWindow::activateOnPointer() const { return m_activateOnPointer; }

void StreamWindow::setActivateOnPointer(bool activate) {
    if (m_activateOnPointer == activate)
        return;
    m_activateOnPointer = activate;
#ifdef Q_OS_WIN
    if (activate)
        stopPointerGeometry();
#endif
    emit activateOnPointerChanged();
}

bool StreamWindow::startSystemMove() {
#ifdef Q_OS_WIN
    if (!m_activateOnPointer && QGuiApplication::platformName() == QStringLiteral("windows"))
        return startPointerGeometry({});
#endif
    return QWindow::startSystemMove();
}
bool StreamWindow::startSystemResize(Qt::Edges edges) {
#ifdef Q_OS_WIN
    if (!m_activateOnPointer && QGuiApplication::platformName() == QStringLiteral("windows")) {
        if (!edges || (edges.testFlag(Qt::LeftEdge) && edges.testFlag(Qt::RightEdge)) ||
            (edges.testFlag(Qt::TopEdge) && edges.testFlag(Qt::BottomEdge)))
            return false;
        return startPointerGeometry(edges);
    }
#endif
    return QWindow::startSystemResize(edges);
}

#ifdef Q_OS_WIN
bool StreamWindow::startPointerGeometry(Qt::Edges edges) {
    stopPointerGeometry();
    if (!isVisible() || !handle() || visibility() != QWindow::Windowed)
        return false;
    const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    if (!(GetAsyncKeyState(button) & 0x8000))
        return false;
    POINT cursor{};
    RECT bounds{};
    if (!GetCursorPos(&cursor) || !GetWindowRect(reinterpret_cast<HWND>(winId()), &bounds))
        return false;
    m_pointerBounds = QRect(bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top);
    m_pointerPress = QPoint(cursor.x, cursor.y);
    m_pointerEdges = edges;
    m_pointerButton = button;
    m_pointerOperation = edges ? PointerOperation::Resize : PointerOperation::Move;
    m_pointerTimer.start();
    return true;
}

void StreamWindow::stopPointerGeometry() {
    m_pointerTimer.stop();
    m_pointerOperation = PointerOperation::Idle;
}

void StreamWindow::updatePointerGeometry() {
    if (m_pointerOperation == PointerOperation::Idle)
        return;
    if (!isVisible() || !handle() || visibility() != QWindow::Windowed) {
        stopPointerGeometry();
        return;
    }
    POINT cursor{};
    if (!GetCursorPos(&cursor)) {
        stopPointerGeometry();
        return;
    }
    const QPoint delta = QPoint(cursor.x, cursor.y) - m_pointerPress;
    auto bounds = m_pointerBounds;
    UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER;
    if (m_pointerOperation == PointerOperation::Move) {
        bounds.translate(delta);
        flags |= SWP_NOSIZE;
    } else {
        const bool left = m_pointerEdges.testFlag(Qt::LeftEdge), top = m_pointerEdges.testFlag(Qt::TopEdge);
        bounds = QRect(m_pointerBounds.x() + (left ? delta.x() : 0),
                       m_pointerBounds.y() + (top ? delta.y() : 0),
                       m_pointerBounds.width() + (left                                     ? -delta.x()
                                                  : m_pointerEdges.testFlag(Qt::RightEdge) ? delta.x()
                                                                                           : 0),
                       m_pointerBounds.height() + (top                                       ? -delta.y()
                                                   : m_pointerEdges.testFlag(Qt::BottomEdge) ? delta.y()
                                                                                             : 0));
        bounds = constrainNativeBounds(m_pointerEdges, bounds);
    }
    // Physical cursor/frame coordinates stay continuous across mixed-DPI screens.
    // Avoid the native SC_MOVE/SC_SIZE loop, which can activate an inactive PiP.
    const bool wasEnforcing = m_enforcingAspectRatio;
    m_enforcingAspectRatio = true;
    const bool moved = SetWindowPos(reinterpret_cast<HWND>(winId()),
                                    nullptr,
                                    bounds.x(),
                                    bounds.y(),
                                    bounds.width(),
                                    bounds.height(),
                                    flags);
    m_enforcingAspectRatio = wasEnforcing;
    // Apply the last delta on release before retiring the operation.
    if (!moved || !(GetAsyncKeyState(m_pointerButton) & 0x8000))
        stopPointerGeometry();
}

QRect StreamWindow::constrainNativeBounds(Qt::Edges edges, const QRect& proposed) const {
    RECT frame{}, client{};
    const auto window = reinterpret_cast<HWND>(winId());
    if (!GetWindowRect(window, &frame) || !GetClientRect(window, &client))
        return proposed;
    const QSize decoration(frame.right - frame.left - client.right + client.left,
                           frame.bottom - frame.top - client.bottom + client.top);
    const qreal scale = devicePixelRatio();
    const QSize minimum(qCeil(minimumWidth() * scale), qCeil(minimumHeight() * scale));
    QSize maximum(qFloor(maximumWidth() * scale), qFloor(maximumHeight() * scale));
    RECT target{proposed.x(), proposed.y(), proposed.x() + proposed.width(), proposed.y() + proposed.height()};
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (GetMonitorInfoW(MonitorFromRect(&target, MONITOR_DEFAULTTONEAREST), &monitor))
        maximum = maximum.boundedTo(
            QSize(monitor.rcWork.right - monitor.rcWork.left, monitor.rcWork.bottom - monitor.rcWork.top) - decoration);
    const auto content =
        m_contentAspectRatio > 0
            ? aspectSize(proposed.size() - decoration,
                         minimum,
                         maximum,
                         m_contentAspectRatio,
                         qRound(m_contentHeightInset * scale),
                         edges)
            : (proposed.size() - decoration).expandedTo(minimum).boundedTo(maximum.expandedTo(minimum));
    return anchoredRect(proposed, content + decoration, edges);
}
#endif

void StreamWindow::resizeFromEdges(Qt::Edges edges, const QRect& proposed) {
    if (!edges || visibility() == QWindow::FullScreen || visibility() == QWindow::Maximized)
        return;
    const auto size = m_contentAspectRatio > 0
                          ? aspectSize(proposed.size(),
                                       minimumSize(),
                                       maximumAspectSize(),
                                       m_contentAspectRatio,
                                       m_contentHeightInset,
                                       edges)
                          : proposed.size().expandedTo(minimumSize()).boundedTo(maximumAspectSize());
    m_enforcingAspectRatio = true;
    setGeometry(anchoredRect(proposed, size, edges));
    m_enforcingAspectRatio = false;
}

qreal StreamWindow::contentAspectRatio() const { return m_contentAspectRatio; }
void StreamWindow::setContentAspectRatio(qreal ratio) {
    if (!qIsFinite(ratio) || ratio < 0)
        ratio = 0;
    if (qFuzzyCompare(m_contentAspectRatio, ratio))
        return;
    m_contentAspectRatio = ratio;
    emit contentAspectRatioChanged();
    enforceAspectRatio(Qt::RightEdge, true);
}
int StreamWindow::contentHeightInset() const { return m_contentHeightInset; }
void StreamWindow::setContentHeightInset(int inset) {
    inset = std::max(0, inset);
    if (m_contentHeightInset == inset)
        return;
    m_contentHeightInset = inset;
    emit contentHeightInsetChanged();
    enforceAspectRatio(Qt::RightEdge, true);
}

QSize StreamWindow::maximumAspectSize() const {
    const auto margins = frameMargins();
    auto maximum = maximumSize();
    if (screen())
        maximum = maximum.boundedTo(screen()->availableGeometry().size() -
                                    QSize(margins.left() + margins.right(), margins.top() + margins.bottom()));
    return maximum.expandedTo(minimumSize().expandedTo(QSize(1, 1)));
}

void StreamWindow::watchAspectScreen(QScreen* screen) {
    disconnect(m_availableGeometryConnection);
    if (screen)
        m_availableGeometryConnection = connect(screen, &QScreen::availableGeometryChanged, this, [this] {
            enforceAspectRatio(Qt::RightEdge, true);
        });
    enforceAspectRatio(Qt::RightEdge, true);
}

void StreamWindow::enforceAspectRatio(Qt::Edges edges, bool fitToScreen) {
    if (!(m_contentAspectRatio > 0) || m_enforcingAspectRatio || visibility() == QWindow::FullScreen ||
        visibility() == QWindow::Maximized || visibility() == QWindow::Minimized)
        return;
    const auto constrained =
        aspectSize(size(), minimumSize(), maximumAspectSize(), m_contentAspectRatio, m_contentHeightInset, edges);
    m_enforcingAspectRatio = true;
    if (constrained != size())
        resize(constrained);
    if (fitToScreen && isVisible() && screen()) {
        const auto available = screen()->availableGeometry();
        const auto frame = frameGeometry();
        const int x = std::clamp(frame.x(),
                                 available.x(),
                                 std::max(available.x(), available.x() + available.width() - frame.width()));
        const int y = std::clamp(frame.y(),
                                 available.y(),
                                 std::max(available.y(), available.y() + available.height() - frame.height()));
        if (frame.topLeft() != QPoint(x, y))
            setPosition(position() + QPoint(x, y) - frame.topLeft());
    }
    m_enforcingAspectRatio = false;
}

void StreamWindow::resizeEvent(QResizeEvent* event) {
    QQuickWindow::resizeEvent(event);
    applyCornerMask();
    if (!(m_contentAspectRatio > 0) || m_enforcingAspectRatio)
        return;
    const auto maximum = maximumAspectSize();
    const bool withinBounds = width() >= minimumWidth() && height() >= minimumHeight() && width() <= maximum.width() &&
                              height() <= maximum.height();
    if (withinBounds && qAbs(width() / m_contentAspectRatio - (height() - m_contentHeightInset)) <= 0.5)
        return;
#ifdef Q_OS_WIN
    RECT client{};
    if (withinBounds && handle() && GetClientRect(reinterpret_cast<HWND>(winId()), &client) &&
        qAbs((client.right - client.left) / m_contentAspectRatio + qRound(m_contentHeightInset * devicePixelRatio()) -
             (client.bottom - client.top)) <= 1)
        return;
#endif
    const bool widthChanged = event->oldSize().width() != event->size().width();
    const bool heightChanged = event->oldSize().height() != event->size().height();
    enforceAspectRatio(!event->oldSize().isValid() || !heightChanged ? Qt::Edges(Qt::RightEdge)
                       : !widthChanged                               ? Qt::Edges(Qt::BottomEdge)
                                                                     : Qt::Edges(Qt::RightEdge | Qt::BottomEdge));
}

bool StreamWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result) {
#ifdef Q_OS_WIN
    const auto* native = static_cast<MSG*>(message);
    if (native->message == WM_MOUSEACTIVATE && !m_activateOnPointer) {
        // Keep a foreground game active, but still deliver the pointer event
        // to the drag area or media controls. Explicit activation remains valid.
        if (result)
            *result = MA_NOACTIVATE;
        return true;
    }
    if (native->message == WM_SIZING && m_contentAspectRatio > 0 && visibility() != QWindow::FullScreen &&
        visibility() != QWindow::Maximized && visibility() != QWindow::Minimized) {
        Qt::Edges edges;
        switch (native->wParam) {
            case WMSZ_LEFT:
                edges = Qt::LeftEdge;
                break;
            case WMSZ_RIGHT:
                edges = Qt::RightEdge;
                break;
            case WMSZ_TOP:
                edges = Qt::TopEdge;
                break;
            case WMSZ_BOTTOM:
                edges = Qt::BottomEdge;
                break;
            case WMSZ_TOPLEFT:
                edges = Qt::TopEdge | Qt::LeftEdge;
                break;
            case WMSZ_TOPRIGHT:
                edges = Qt::TopEdge | Qt::RightEdge;
                break;
            case WMSZ_BOTTOMLEFT:
                edges = Qt::BottomEdge | Qt::LeftEdge;
                break;
            case WMSZ_BOTTOMRIGHT:
                edges = Qt::BottomEdge | Qt::RightEdge;
                break;
        }
        if (edges) {
            auto* bounds = reinterpret_cast<RECT*>(native->lParam);
            const auto constrained = constrainNativeBounds(
                edges,
                QRect(bounds->left, bounds->top, bounds->right - bounds->left, bounds->bottom - bounds->top));
            bounds->left = constrained.x();
            bounds->top = constrained.y();
            bounds->right = constrained.x() + constrained.width();
            bounds->bottom = constrained.y() + constrained.height();
            if (result)
                *result = TRUE;
            return true;
        }
    }
#endif
    return QQuickWindow::nativeEvent(type, message, result);
}

void StreamWindow::setVideoPlaying(bool playing) {
    if (m_videoPlaying == playing)
        return;
    m_videoPlaying = playing;
    emit videoPlayingChanged();
    if (playing)
        requestPlaybackFrame();
}

qreal StreamWindow::cornerRadius() const { return m_cornerRadius; }
void StreamWindow::setCornerRadius(qreal radius) {
    radius = qIsFinite(radius) ? std::max(qreal(0), radius) : 0;
    if (m_cornerRadius == radius)
        return;
    m_cornerRadius = radius;
    applyCornerMask();
    emit cornerRadiusChanged();
}

void StreamWindow::applyCornerMask() {
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() != QStringLiteral("windows"))
        return;
    if (m_cornerRadius <= 0 || visibility() == QWindow::FullScreen || visibility() == QWindow::Maximized) {
        if (!mask().isEmpty())
            setMask({});
        return;
    }
    // Back up the scenegraph's antialiased mask at the HWND boundary, without
    // another video render pass. Keep the native region one logical pixel
    // outside that edge so it does not trim the antialias fringe.
    const qreal radius = std::max(qreal(0), std::min(m_cornerRadius, std::min(width(), height()) / 2.0) - 1);
    QPainterPath outline;
    outline.addRoundedRect(QRectF(QPointF(), QSizeF(size())), radius, radius);
    const QRegion region(outline.toFillPolygon().toPolygon());
    if (mask() != region)
        setMask(region);
#endif
}

void StreamWindow::requestPlaybackFrame() {
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() != QStringLiteral("windows") || !m_videoPlaying || !isVisible() ||
        !isExposed() || requestedFormat().swapInterval() <= 0 || qEnvironmentVariableIsSet("QSG_NO_VSYNC"))
        return;
    const auto graphicsApi = rendererInterface()->graphicsApi();
    if (graphicsApi == QSGRendererInterface::Unknown || graphicsApi == QSGRendererInterface::Software)
        return;
    update();
#endif
}

bool StreamWindow::excludeFromCapture() const { return m_excludeFromCapture; }

void StreamWindow::setExcludeFromCapture(bool excluded) {
    if (m_excludeFromCapture == excluded)
        return;
    m_excludeFromCapture = excluded;
    if (isVisible())
        applyCaptureExclusion();
    emit excludeFromCaptureChanged();
}

bool StreamWindow::event(QEvent* event) {
    const auto type = event->type();
    if (type == QEvent::DeferredDelete)
        return QQuickWindow::event(event);
    const bool surfaceCreated =
        type == QEvent::PlatformSurface &&
        static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceCreated;
#ifdef Q_OS_WIN
    if (type == QEvent::Hide ||
        (type == QEvent::PlatformSurface && static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType() ==
                                                QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed))
        stopPointerGeometry();
#endif
    if (type == QEvent::Show)
        enforceAspectRatio(Qt::RightEdge, true);
    QPointer<StreamWindow> alive(this);
    const bool handled = QQuickWindow::event(event);
    if (!alive)
        return handled;
    if (type == QEvent::DevicePixelRatioChange)
        enforceAspectRatio(Qt::RightEdge, true);
    if (type == QEvent::DevicePixelRatioChange || type == QEvent::Show || surfaceCreated)
        applyCornerMask();
    if (type == QEvent::Show || surfaceCreated)
        applyCaptureExclusion();
    return handled;
}

void StreamWindow::applyCaptureExclusion() {
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() != QStringLiteral("windows"))
        return;
    if (!SetWindowDisplayAffinity(reinterpret_cast<HWND>(winId()),
                                  m_excludeFromCapture ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE))
        LOG_WARNING() << "Stream window: cannot update capture exclusion, Windows error " << GetLastError();
#endif
}
