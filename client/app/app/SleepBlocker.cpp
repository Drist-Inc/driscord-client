#include "app/SleepBlocker.h"

#include "utils/log.hpp"
#include <QMetaEnum>
#include <QSettings>
#include <utility>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>

// clang-format off
EM_JS(bool, browserScreenWakeLockAvailable, (), {
    return globalThis.isSecureContext && typeof globalThis.navigator?.wakeLock?.request === "function";
});
// clang-format on
#endif

#if defined(Q_OS_WIN)
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <IOKit/pwr_mgt/IOPMLib.h>
#elif defined(Q_OS_ANDROID)
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#elif defined(Q_OS_LINUX)
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QVariantMap>
#endif

namespace {
    constexpr auto kKeepAwakeKey = "call/keepAwake";

    SleepBlocker::KeepAwake loadKeepAwake() {
        bool known = false;
        const auto value = QMetaEnum::fromType<SleepBlocker::KeepAwake>().keyToValue(
            QSettings().value(kKeepAwakeKey).toByteArray().constData(),
            &known);
        return known ? static_cast<SleepBlocker::KeepAwake>(value) : SleepBlocker::KeepAwake::SystemAndDisplays;
    }

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    const auto kPortal = QStringLiteral("org.freedesktop.portal.Desktop");
    const auto kScreenSaver = QStringLiteral("org.freedesktop.ScreenSaver");
    const auto kReason = QStringLiteral("Driscord call");
    constexpr uint kInhibitSuspend = 4;
    constexpr uint kInhibitIdle = 8;

    void callAsync(QObject* context, const QDBusMessage& call, std::function<void(const QDBusMessage&)> done) {
        auto* watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), context);
        QObject::connect(watcher, &QDBusPendingCallWatcher::finished, context, [watcher, done = std::move(done)] {
            watcher->deleteLater();
            done(watcher->reply());
        });
    }

    std::function<void()> sendOnRelease(const QDBusMessage& undo) {
        return [undo] { QDBusConnection::sessionBus().send(undo); };
    }
#elif defined(Q_OS_ANDROID)
    void keepAndroidDisplayOn(bool enabled) {
        (void) QNativeInterface::QAndroidApplication::runOnAndroidMainThread([enabled] {
            if (!QNativeInterface::QAndroidApplication::isActivityContext())
                return;
            const QJniObject activity = QNativeInterface::QAndroidApplication::context();
            const auto window = activity.callObjectMethod("getWindow", "()Landroid/view/Window;");
            if (window.isValid())
                window.callMethod<void>(enabled ? "addFlags" : "clearFlags", "(I)V", jint(128));
        });
    }
#endif
} // namespace

SleepBlocker::SleepBlocker(QObject* parent)
    : QObject(parent)
    , m_keepAwake(loadKeepAwake()) {}

SleepBlocker::~SleepBlocker() {
    if (m_state == State::Held)
        release();
}

SleepBlocker::KeepAwake SleepBlocker::keepAwake() const { return m_keepAwake; }

bool SleepBlocker::available() const {
#if defined(__EMSCRIPTEN__)
    return browserScreenWakeLockAvailable();
#else
    return true;
#endif
}

void SleepBlocker::setKeepAwake(KeepAwake keepAwake) {
    if (keepAwake == m_keepAwake)
        return;
    m_keepAwake = keepAwake;
    QSettings().setValue(kKeepAwakeKey,
                         QString::fromLatin1(QMetaEnum::fromType<KeepAwake>().valueToKey(static_cast<int>(keepAwake))));
    emit keepAwakeChanged();
    update();
}

void SleepBlocker::setInCall(bool inCall) {
    m_inCall = inCall;
    update();
}

void SleepBlocker::update() {
    const auto wanted = m_inCall ? m_keepAwake : KeepAwake::Off;
    switch (m_state) {
        case State::Off:
            if (wanted == KeepAwake::Off)
                return;
            m_requested = wanted;
            return hold();
        case State::Requesting:
            return;
        case State::Held:
            if (wanted == m_requested)
                return;
            release();
            return update();
    }
    LOG_ERROR() << "[sleep-blocker] unknown state " << static_cast<int>(m_state);
}

void SleepBlocker::held(std::function<void()> release) {
    m_state = State::Held;
    m_release = std::move(release);
    update();
}

void SleepBlocker::failed(const QString& why) {
    m_state = State::Off;
    LOG_WARNING() << "[sleep-blocker] cannot keep the computer awake: " << why.toStdString();
}

void SleepBlocker::release() {
    m_state = State::Off;
    std::exchange(m_release, {})();
}

#if defined(Q_OS_WIN)
void SleepBlocker::hold() {
    const EXECUTION_STATE displays = m_requested == KeepAwake::SystemAndDisplays ? ES_DISPLAY_REQUIRED : 0;
    if (!SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | displays))
        return failed(QStringLiteral("SetThreadExecutionState error %1").arg(GetLastError()));
    held([] { SetThreadExecutionState(ES_CONTINUOUS); });
}
#elif defined(Q_OS_MACOS)
void SleepBlocker::hold() {
    const auto type = m_requested == KeepAwake::SystemAndDisplays ? kIOPMAssertionTypePreventUserIdleDisplaySleep
                                                                  : kIOPMAssertionTypePreventUserIdleSystemSleep;
    IOPMAssertionID id = kIOPMNullAssertionID;
    const auto created = IOPMAssertionCreateWithName(type, kIOPMAssertionLevelOn, CFSTR("Driscord call"), &id);
    if (created != kIOReturnSuccess)
        return failed(QStringLiteral("IOPMAssertionCreateWithName error %1").arg(created));
    held([id] { IOPMAssertionRelease(id); });
}
#elif defined(Q_OS_ANDROID)
void SleepBlocker::hold() {
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    const auto serviceName = QJniObject::fromString(QStringLiteral("power"));
    const auto power =
        context.callObjectMethod("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", serviceName.object());
    if (!power.isValid())
        return failed(QStringLiteral("Android power manager is unavailable"));
    const auto tag = QJniObject::fromString(QStringLiteral("Driscord:Call"));
    const auto lock = power.callObjectMethod("newWakeLock",
                                             "(ILjava/lang/String;)Landroid/os/PowerManager$WakeLock;",
                                             jint(1),
                                             tag.object());
    QJniEnvironment environment;
    if (environment.checkAndClearExceptions() || !lock.isValid())
        return failed(QStringLiteral("Android wake lock is unavailable"));
    lock.callMethod<void>("setReferenceCounted", "(Z)V", jboolean(false));
    lock.callMethod<void>("acquire", "()V");
    if (environment.checkAndClearExceptions())
        return failed(QStringLiteral("Android wake lock was denied"));
    const bool displays = m_requested == KeepAwake::SystemAndDisplays;
    if (displays)
        keepAndroidDisplayOn(true);
    held([lock, displays] {
        lock.callMethod<void>("release", "()V");
        if (displays)
            keepAndroidDisplayOn(false);
    });
}
#elif defined(Q_OS_LINUX)
void SleepBlocker::hold() {
    m_state = State::Requesting;
    const bool displays = m_requested == KeepAwake::SystemAndDisplays;
    auto portal = QDBusMessage::createMethodCall(kPortal,
                                                 QStringLiteral("/org/freedesktop/portal/desktop"),
                                                 QStringLiteral("org.freedesktop.portal.Inhibit"),
                                                 QStringLiteral("Inhibit"));
    portal << QString() << (kInhibitSuspend | (displays ? kInhibitIdle : 0U))
           << QVariantMap{{QStringLiteral("reason"), kReason}};
    callAsync(this, portal, [this, displays](const QDBusMessage& reply) {
        if (reply.type() == QDBusMessage::ReplyMessage)
            return held(
                sendOnRelease(QDBusMessage::createMethodCall(kPortal,
                                                             reply.arguments().value(0).value<QDBusObjectPath>().path(),
                                                             QStringLiteral("org.freedesktop.portal.Request"),
                                                             QStringLiteral("Close"))));
        if (!displays)
            return failed(QStringLiteral("portal: %1").arg(reply.errorMessage()));
        auto saver = QDBusMessage::createMethodCall(kScreenSaver,
                                                    QStringLiteral("/org/freedesktop/ScreenSaver"),
                                                    kScreenSaver,
                                                    QStringLiteral("Inhibit"));
        saver << QStringLiteral("Driscord") << kReason;
        callAsync(this, saver, [this, portalError = reply.errorMessage()](const QDBusMessage& cookie) {
            if (cookie.type() != QDBusMessage::ReplyMessage)
                return failed(QStringLiteral("portal: %1; screensaver: %2").arg(portalError, cookie.errorMessage()));
            auto undo = QDBusMessage::createMethodCall(kScreenSaver,
                                                       QStringLiteral("/org/freedesktop/ScreenSaver"),
                                                       kScreenSaver,
                                                       QStringLiteral("UnInhibit"));
            undo << cookie.arguments().value(0);
            held(sendOnRelease(undo));
        });
    });
}
#elif defined(__EMSCRIPTEN__)
// clang-format off
EM_JS(void, setBrowserScreenWakeLockWanted, (int wanted), {
    const key = Symbol.for("driscord.screenWakeLock");
    let state = globalThis[key];
    if (!state) {
        state = {wanted: false, generation: 0, requesting: false, sentinel: null, pageHidden: false};
        globalThis[key] = state;
        const visible = () => document.visibilityState === "visible" && !state.pageHidden;
        const reconcile = async () => {
            const generation = ++state.generation;
            if (!state.wanted || !visible()) {
                const sentinel = state.sentinel;
                state.sentinel = null;
                if (sentinel) {
                    try { await sentinel.release(); }
                    catch (error) { console.warn("[sleep-blocker] failed to release screen wake lock", error); }
                }
                return;
            }
            if (state.sentinel || state.requesting) return;
            if (!navigator.wakeLock || !navigator.wakeLock.request) {
                if (!state.warnedUnavailable) {
                    state.warnedUnavailable = true;
                    console.warn("[sleep-blocker] this browser does not support the Screen Wake Lock API");
                }
                return;
            }
            state.requesting = true;
            try {
                const sentinel = await navigator.wakeLock.request("screen");
                if (generation !== state.generation || !state.wanted || !visible()) {
                    await sentinel.release();
                    return;
                }
                state.sentinel = sentinel;
                sentinel.addEventListener("release", () => {
                    if (state.sentinel !== sentinel) return;
                    state.sentinel = null;
                }, {once: true});
            } catch (error) {
                console.warn("[sleep-blocker] screen wake lock request failed", error);
            } finally {
                state.requesting = false;
                if (!state.sentinel && state.wanted && visible() && generation !== state.generation)
                    queueMicrotask(reconcile);
            }
        };
        state.reconcile = reconcile;
        document.addEventListener("visibilitychange", reconcile);
        window.addEventListener("pageshow", () => {
            state.pageHidden = false;
            reconcile();
        });
        window.addEventListener("pagehide", () => {
            state.pageHidden = true;
            reconcile();
        });
    }
    state.wanted = wanted !== 0;
    state.reconcile();
});
// clang-format on

void SleepBlocker::hold() {
    if (m_requested != KeepAwake::SystemAndDisplays || !available())
        return;
    setBrowserScreenWakeLockWanted(1);
    held([] { setBrowserScreenWakeLockWanted(0); });
}
#else
void SleepBlocker::hold() { failed(QStringLiteral("unsupported platform")); }
#endif
