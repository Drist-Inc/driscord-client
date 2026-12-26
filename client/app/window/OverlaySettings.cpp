#include "window/OverlaySettings.h"
#include "window/OverlayWindow.h"

#include "utils/log.hpp"
#include <QAbstractNativeEventFilter>
#include <QEvent>
#include <QGuiApplication>
#include <QMetaEnum>
#include <QMouseEvent>
#include <QScreen>
#include <QSettings>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
    constexpr auto kEnabledKey = "overlay/enabled";
    constexpr auto kOnlySpeakingKey = "overlay/onlySpeaking";
    constexpr auto kCornerKey = "overlay/corner";
    constexpr auto kPositionKey = "overlay/position";
    constexpr auto kViewportSizeKey = "overlay/viewportSize";

#ifdef Q_OS_WIN
    class NativeOverlayEvents final : public QAbstractNativeEventFilter {
    public:
        explicit NativeOverlayEvents(std::function<void(quintptr)> finished)
            : m_finished(std::move(finished)) {}

        bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override {
            const auto* event = static_cast<MSG*>(message);
            if (event->message == WM_EXITSIZEMOVE)
                m_finished(reinterpret_cast<quintptr>(event->hwnd));
            return false;
        }

    private:
        std::function<void(quintptr)> m_finished;
    };
#endif

    QSize loadViewportSize() {
        const auto size = QSettings().value(kViewportSizeKey).toSize();
        return size.width() > 0 && size.height() > 0 ? size : QSize();
    }

    std::optional<QPointF> loadPosition() {
        const auto value = QSettings().value(kPositionKey);
        if (!value.canConvert<QPointF>())
            return std::nullopt;
        const auto position = value.toPointF();
        if (!std::isfinite(position.x()) || !std::isfinite(position.y()) || position.x() < 0 || position.x() > 1 ||
            position.y() < 0 || position.y() > 1)
            return std::nullopt;
        return position;
    }

    OverlaySettings::Corner loadCorner() {
        bool known = false;
        const auto value = QMetaEnum::fromType<OverlaySettings::Corner>().keyToValue(
            QSettings().value(kCornerKey).toByteArray().constData(),
            &known);
        return known ? static_cast<OverlaySettings::Corner>(value) : OverlaySettings::Corner::TopLeft;
    }
} // namespace

OverlaySettings::OverlaySettings(QObject* parent)
    : QObject(parent)
    , m_enabled(QSettings().value(kEnabledKey, false).toBool())
    , m_onlySpeaking(QSettings().value(kOnlySpeakingKey, false).toBool())
    , m_corner(loadCorner())
    , m_position(loadPosition())
    , m_viewportSize(loadViewportSize()) {
    auto* application = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (!application)
        return;

    connect(application, &QGuiApplication::applicationStateChanged, this, &OverlaySettings::applicationActiveChanged);
    const auto trackScreen = [this](QScreen* screen) {
        if (screen)
            connect(screen, &QScreen::availableGeometryChanged, this, &OverlaySettings::workAreasChanged);
    };
    for (auto* screen : application->screens()) trackScreen(screen);
    connect(application, &QGuiApplication::screenAdded, this, [this, trackScreen](QScreen* screen) {
        trackScreen(screen);
        emit workAreasChanged();
    });
    connect(application, &QGuiApplication::screenRemoved, this, [this] { emit workAreasChanged(); });
    connect(application, &QGuiApplication::primaryScreenChanged, this, [this] { emit workAreasChanged(); });
#ifdef Q_OS_WIN
    m_nativeEvents = std::make_unique<NativeOverlayEvents>([this](quintptr windowId) {
        if (!m_interactionWindow || m_interactionWindow->winId() != windowId)
            return;
        const auto window = m_interactionWindow;
        const auto serial = m_interactionSerial;
        QMetaObject::invokeMethod(
            this,
            [this, window, serial] {
                if (window && window == m_interactionWindow && serial == m_interactionSerial)
                    finishInteraction();
            },
            Qt::QueuedConnection);
    });
    application->installNativeEventFilter(m_nativeEvents.get());
#endif
}

OverlaySettings::~OverlaySettings() {
    finishInteraction(true);
    if (auto* application = QCoreApplication::instance(); application && m_nativeEvents)
        application->removeNativeEventFilter(m_nativeEvents.get());
}

bool OverlaySettings::enabled() const { return m_enabled; }

void OverlaySettings::setEnabled(bool enabled) {
    if (enabled == m_enabled)
        return;
    m_enabled = enabled;
    QSettings().setValue(kEnabledKey, enabled);
    emit enabledChanged();
}

bool OverlaySettings::onlySpeaking() const { return m_onlySpeaking; }

void OverlaySettings::setOnlySpeaking(bool onlySpeaking) {
    if (onlySpeaking == m_onlySpeaking)
        return;
    m_onlySpeaking = onlySpeaking;
    QSettings().setValue(kOnlySpeakingKey, onlySpeaking);
    emit onlySpeakingChanged();
}

OverlaySettings::Corner OverlaySettings::corner() const { return m_corner; }

void OverlaySettings::setCorner(Corner corner) {
    if (corner == m_corner && !m_position)
        return;

    const char* name = nullptr;
    switch (corner) {
        case Corner::TopLeft:
            name = "TopLeft";
            break;
        case Corner::TopRight:
            name = "TopRight";
            break;
        case Corner::BottomLeft:
            name = "BottomLeft";
            break;
        case Corner::BottomRight:
            name = "BottomRight";
            break;
    }
    if (!name) {
        LOG_ERROR() << "[overlay-settings] unknown corner " << static_cast<int>(corner);
        return;
    }

    const bool changed = corner != m_corner;
    m_corner = corner;
    m_position.reset();
    QSettings().setValue(kCornerKey, QString::fromLatin1(name));
    QSettings().remove(kPositionKey);
    if (changed)
        emit cornerChanged();
    emit positionChanged();
}

bool OverlaySettings::editing() const { return m_editing; }

void OverlaySettings::setEditing(bool editing) {
    if (editing == m_editing)
        return;
    if (!editing)
        finishInteraction(true);
    m_editing = editing;
    emit editingChanged();
}

QPointF OverlaySettings::position() const {
    if (m_position)
        return *m_position;
    switch (m_corner) {
        case Corner::TopLeft:
            return {0, 0};
        case Corner::TopRight:
            return {1, 0};
        case Corner::BottomLeft:
            return {0, 1};
        case Corner::BottomRight:
            return {1, 1};
    }
    LOG_ERROR() << "[overlay-settings] unknown corner " << static_cast<int>(m_corner);
    return {};
}

void OverlaySettings::setPosition(const QPointF& topLeft, const QRect& bounds, const QSize& size) {
    if (!std::isfinite(topLeft.x()) || !std::isfinite(topLeft.y()) || bounds.width() < 0 || bounds.height() < 0 ||
        size.width() < 0 || size.height() < 0)
        return;
    const auto width = std::max(0, bounds.width() - size.width());
    const auto height = std::max(0, bounds.height() - size.height());
    const QPointF position{width > 0 ? std::clamp((topLeft.x() - bounds.x()) / width, 0.0, 1.0) : 0,
                           height > 0 ? std::clamp((topLeft.y() - bounds.y()) / height, 0.0, 1.0) : 0};
    if (m_position == position)
        return;
    m_position = position;
    QSettings().setValue(kPositionKey, position);
    emit positionChanged();
}

void OverlaySettings::resetPosition() {
    if (!m_position)
        return;
    m_position.reset();
    QSettings().remove(kPositionKey);
    emit positionChanged();
}

QSize OverlaySettings::viewportSize() const { return m_viewportSize; }

void OverlaySettings::setViewportSize(const QSize& size) {
    if (size == m_viewportSize || (size != QSize() && (size.width() <= 0 || size.height() <= 0)))
        return;
    m_viewportSize = size;
    if (size == QSize())
        QSettings().remove(kViewportSizeKey);
    else
        QSettings().setValue(kViewportSizeKey, size);
    emit viewportSizeChanged();
}

bool OverlaySettings::startMove(QWindow* window, const QPointF& pointer) {
    return startInteraction(window, {}, pointer);
}

bool OverlaySettings::startResize(QWindow* window, Qt::Edges edges, const QPointF& pointer) {
    const auto horizontal = edges & (Qt::LeftEdge | Qt::RightEdge);
    const auto vertical = edges & (Qt::TopEdge | Qt::BottomEdge);
    if (!edges || horizontal == (Qt::LeftEdge | Qt::RightEdge) || vertical == (Qt::TopEdge | Qt::BottomEdge))
        return false;
    return startInteraction(window, edges, pointer);
}

bool OverlaySettings::startInteraction(QWindow* window, Qt::Edges edges, const QPointF& pointer) {
    if (!m_editing || !window || m_interaction != Interaction::Idle)
        return false;
    m_interactionWindow = window;
    ++m_interactionSerial;
    m_interaction = edges ? Interaction::NativeResize : Interaction::NativeMove;
    m_resizeEdges = edges;
    m_pointerOrigin = pointer;
    m_windowOrigin = window->geometry();
    if (const auto* overlay = qobject_cast<OverlayWindow*>(window); overlay && overlay->usesLayerShell()) {
        m_windowOrigin = overlay->overlayGeometry();
        m_pointerOrigin += QPointF(m_windowOrigin.topLeft() - window->position());
    }
    m_interactionBounds = workArea(window);
    window->installEventFilter(this);
    m_windowDestroyed = connect(window, &QObject::destroyed, this, [this] { finishInteraction(); });
#ifdef Q_OS_WIN
    if (edges ? window->startSystemResize(edges) : window->startSystemMove())
        return true;
#endif
    m_interaction = edges ? Interaction::PointerResize : Interaction::PointerMove;
    window->setMouseGrabEnabled(true);
    return true;
}

void OverlaySettings::finishInteraction(bool cancel) {
    if (m_interaction == Interaction::Idle)
        return;
    const auto interaction = std::exchange(m_interaction, Interaction::Idle);
    ++m_interactionSerial;
    const auto window = std::exchange(m_interactionWindow, {});
    disconnect(m_windowDestroyed);
    if (window) {
        window->removeEventFilter(this);
#ifdef Q_OS_WIN
        if (cancel && (interaction == Interaction::NativeMove || interaction == Interaction::NativeResize))
            SendMessage(reinterpret_cast<HWND>(window->winId()), WM_CANCELMODE, 0, 0);
#else
        Q_UNUSED(cancel);
#endif
        if (interaction == Interaction::PointerMove || interaction == Interaction::PointerResize)
            window->setMouseGrabEnabled(false);
    }
    emit interactionFinished(window);
}

bool OverlaySettings::eventFilter(QObject* watched, QEvent* event) {
    if (watched != m_interactionWindow)
        return QObject::eventFilter(watched, event);
    const bool pointer = m_interaction == Interaction::PointerMove || m_interaction == Interaction::PointerResize;
    if (pointer && event->type() == QEvent::MouseMove) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const auto* overlay = qobject_cast<OverlayWindow*>(m_interactionWindow);
        const auto position = overlay && overlay->usesLayerShell()
                                  ? mouse->position() + overlay->overlayGeometry().topLeft()
                                  : mouse->globalPosition();
        movePointer(position);
    } else if (pointer && event->type() == QEvent::MouseButtonRelease &&
               static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton)
        finishInteraction();
    else if (event->type() == QEvent::Hide || event->type() == QEvent::Close ||
             (pointer && event->type() == QEvent::WindowDeactivate))
        finishInteraction(true);
    return QObject::eventFilter(watched, event);
}

void OverlaySettings::movePointer(const QPointF& position) {
    if (!m_interactionWindow)
        return;
    const QPoint delta = (position - m_pointerOrigin).toPoint();
    QRect geometry = m_windowOrigin;
    const auto right = m_interactionBounds.x() + m_interactionBounds.width();
    const auto bottom = m_interactionBounds.y() + m_interactionBounds.height();
    if (m_interaction == Interaction::PointerMove) {
        geometry.moveTo(std::clamp(geometry.x() + delta.x(),
                                   m_interactionBounds.x(),
                                   std::max(m_interactionBounds.x(), right - geometry.width())),
                        std::clamp(geometry.y() + delta.y(),
                                   m_interactionBounds.y(),
                                   std::max(m_interactionBounds.y(), bottom - geometry.height())));
    } else {
        const auto minWidth = m_interactionWindow->minimumWidth();
        const auto minHeight = m_interactionWindow->minimumHeight();
        const auto maxWidth = m_interactionWindow->maximumWidth();
        const auto maxHeight = m_interactionWindow->maximumHeight();
        if (m_resizeEdges.testFlag(Qt::LeftEdge)) {
            const int fixedRight = geometry.x() + geometry.width();
            const int left = std::clamp(geometry.x() + delta.x(),
                                        std::max(m_interactionBounds.x(), fixedRight - maxWidth),
                                        fixedRight - minWidth);
            geometry.setX(left);
        } else if (m_resizeEdges.testFlag(Qt::RightEdge)) {
            geometry.setWidth(std::clamp(geometry.width() + delta.x(),
                                         minWidth,
                                         std::max(minWidth, std::min(maxWidth, right - geometry.x()))));
        }
        if (m_resizeEdges.testFlag(Qt::TopEdge)) {
            const int fixedBottom = geometry.y() + geometry.height();
            const int top = std::clamp(geometry.y() + delta.y(),
                                       std::max(m_interactionBounds.y(), fixedBottom - maxHeight),
                                       fixedBottom - minHeight);
            geometry.setY(top);
        } else if (m_resizeEdges.testFlag(Qt::BottomEdge)) {
            geometry.setHeight(std::clamp(geometry.height() + delta.y(),
                                          minHeight,
                                          std::max(minHeight, std::min(maxHeight, bottom - geometry.y()))));
        }
    }
    if (auto* overlay = qobject_cast<OverlayWindow*>(m_interactionWindow))
        overlay->setOverlayGeometry(geometry);
    else
        m_interactionWindow->setGeometry(geometry);
}

bool OverlaySettings::applicationActive() const { return QGuiApplication::applicationState() == Qt::ApplicationActive; }

QRect OverlaySettings::workArea(QWindow* window) {
    const auto* screen = window && window->screen() ? window->screen() : QGuiApplication::primaryScreen();
    return screen ? screen->availableGeometry() : QRect();
}

void OverlaySettings::matchScreen(QWindow* window, QWindow* owner) {
    if (!window)
        return;
    auto* screen = owner && owner->screen() ? owner->screen() : QGuiApplication::primaryScreen();
    if (auto* overlay = qobject_cast<OverlayWindow*>(window))
        overlay->setOverlayScreen(screen);
    else if (screen)
        window->setScreen(screen);
}
