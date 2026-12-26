#include "window/NativeResizePump.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>

#ifdef Q_OS_WIN
#include <QAbstractNativeEventFilter>
#include <QtCore/qt_windows.h>
#include <commctrl.h>
#include <dwmapi.h>

namespace {
    LRESULT CALLBACK mainWindowResize(HWND window, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR edge) {
        switch (message) {
            case WM_SIZING:
                if (edge != wp)
                    SetWindowSubclass(window, mainWindowResize, id, wp);
                break;
            case WM_EXITSIZEMOVE:
            case WM_CANCELMODE:
                SetWindowSubclass(window, mainWindowResize, id, 0);
                break;
            case WM_NCDESTROY:
                RemoveWindowSubclass(window, mainWindowResize, id);
                break;
            case WM_SIZE:
                if (wp == SIZE_RESTORED && (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT)) {
                    // Dragging the left edge moves the window origin as well as resizing it.
                    // Present Qt's new frame before DWM can clip the stationary right edge
                    // against the next client size.
                    const auto result = DefSubclassProc(window, message, wp, lp);
                    if (GetWindowSubclass(window, mainWindowResize, id, &edge) && edge && UpdateWindow(window))
                        DwmFlush();
                    return result;
                }
                break;
        }
        return DefSubclassProc(window, message, wp, lp);
    }
} // namespace

void NativeResizePump::installMainWindowHandler(QQuickWindow& window) {
    if (QGuiApplication::platformName() == QStringLiteral("windows") &&
        !SetWindowSubclass(reinterpret_cast<HWND>(window.winId()), mainWindowResize, 0, 0))
        qWarning() << "Native resize: cannot install the main window handler";
}

class NativeResizePump::Native : public QAbstractNativeEventFilter {
public:
    explicit Native(NativeResizePump& owner)
        : m_owner(owner) {
        WNDCLASSW type{};
        type.lpfnWndProc = &Native::dispatch;
        type.hInstance = GetModuleHandleW(nullptr);
        type.lpszClassName = L"DriscordNativeResizePostedWork";
        if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            qWarning() << "Native resize: cannot register the message window" << GetLastError();
            return;
        }
        m_helper =
            CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, this);
        if (!m_helper) {
            qWarning() << "Native resize: cannot create the message window" << GetLastError();
            return;
        }
        qApp->installNativeEventFilter(this);
    }

    ~Native() override {
        qApp->removeNativeEventFilter(this);
        if (m_helper)
            DestroyWindow(m_helper);
    }

    void invalidate(bool clearTarget = false) {
        ++m_scope;
        m_phase = Phase::Idle;
        m_pending = false;
        if (clearTarget)
            m_target = nullptr;
    }

    void refreshTarget() {
        invalidate(true);
        if (m_owner.enabled() && m_owner.window())
            m_target = reinterpret_cast<HWND>(m_owner.window()->winId());
    }

    bool nativeEventFilter(const QByteArray&, void* message, qintptr*) override {
        const auto* native = static_cast<MSG*>(message);
        if (!m_target || native->hwnd != m_target)
            return false;
        switch (native->message) {
            case WM_ENTERSIZEMOVE:
                invalidate();
                m_phase = Phase::Resizing;
                break;
            case WM_EXITSIZEMOVE:
            case WM_CANCELMODE:
            case WM_CLOSE:
                invalidate();
                break;
            case WM_NCDESTROY:
                invalidate(true);
                break;
            case WM_SHOWWINDOW:
                if (!native->wParam)
                    invalidate();
                break;
            case WM_SIZE:
                if (native->wParam == SIZE_MINIMIZED) {
                    invalidate();
                    break;
                }
                [[fallthrough]];
            case WM_SIZING:
            case WM_MOVING:
                if (m_phase == Phase::Resizing && !m_pending && m_helper && m_owner.enabled() && m_owner.window()) {
                    m_pending = PostMessageW(m_helper, workMessage, m_scope, 0);
                    if (!m_pending)
                        qWarning() << "Native resize: cannot post resize work" << GetLastError();
                }
                break;
        }
        return false;
    }

private:
    enum class Phase
    {
        Idle,
        Resizing,
        Draining
    };
    static constexpr UINT workMessage = WM_APP + 37;

    static LRESULT CALLBACK dispatch(HWND window, UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        } else if (message == WM_NCDESTROY) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        }
        auto* self = reinterpret_cast<Native*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == workMessage && self) {
            self->drain(wp);
            return 0;
        }
        return DefWindowProcW(window, message, wp, lp);
    }

    void drain(quintptr scope) {
        if (scope != m_scope)
            return;
        m_pending = false;
        if (m_phase != Phase::Resizing || !m_owner.enabled() || !m_owner.window() || QCoreApplication::closingDown())
            return;
        m_phase = Phase::Draining;
        const QPointer<NativeResizePump> alive(&m_owner);
        // Qt 6.11's Windows dispatcher defers posted work while native input is
        // queued. Continuous border dragging can therefore hold the activity browser's
        // viewport updates. Dispatch this batch from our own message window,
        // after the Qt window has handled its current geometry message.
        // This does not run processEvents or dispatch native input. Qt keeps
        // control of posted-event ordering and DeferredDelete eligibility.
        QCoreApplication::sendPostedEvents(nullptr, 0);
        // Leaving the activity can destroy this helper from a posted callback.
        if (!alive)
            return;
        if (scope == m_scope && m_phase == Phase::Draining)
            m_phase = Phase::Resizing;
    }

    NativeResizePump& m_owner;
    HWND m_target = nullptr;
    HWND m_helper = nullptr;
    Phase m_phase = Phase::Idle;
    quintptr m_scope = 0;
    bool m_pending = false;
};
#else
class NativeResizePump::Native {};
#endif

NativeResizePump::NativeResizePump(QObject* parent)
    : QObject(parent) {
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() == QStringLiteral("windows"))
        m_native = std::make_unique<Native>(*this);
#endif
}

NativeResizePump::~NativeResizePump() {
    if (m_window)
        m_window->removeEventFilter(this);
}

QQuickWindow* NativeResizePump::window() const { return m_window; }

void NativeResizePump::setWindow(QQuickWindow* window) {
    if (m_window == window)
        return;
    if (m_window)
        m_window->removeEventFilter(this);
    m_window = window;
    if (m_window)
        m_window->installEventFilter(this);
#ifdef Q_OS_WIN
    if (m_native)
        m_native->refreshTarget();
#endif
    emit windowChanged();
}

bool NativeResizePump::enabled() const { return m_enabled; }

void NativeResizePump::setEnabled(bool enabled) {
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
#ifdef Q_OS_WIN
    if (m_native)
        m_native->refreshTarget();
#endif
    emit enabledChanged();
}

bool NativeResizePump::eventFilter(QObject* watched, QEvent* event) {
#ifdef Q_OS_WIN
    if (m_native && watched == m_window) {
        if (event->type() == QEvent::PlatformSurface) {
            const auto surface = static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType();
            if (surface == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
                m_native->invalidate(true);
            else
                m_native->refreshTarget();
        } else if (event->type() == QEvent::Hide) {
            m_native->invalidate();
        } else if (event->type() == QEvent::Show) {
            m_native->refreshTarget();
        }
    }
#endif
    return QObject::eventFilter(watched, event);
}
