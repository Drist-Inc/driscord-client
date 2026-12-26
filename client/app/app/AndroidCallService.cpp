#include "app/AndroidCallService.h"

#include "calls/Call.h"
#include "media/AudioEngine.h"
#include "media/LocalMedia.h"
#include "session/Session.h"
#include <QtGlobal>

#ifdef Q_OS_ANDROID
#include "utils/log.hpp"
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QRandomGenerator>
#include <android/log.h>
#include <functional>
#include <mutex>

namespace {
    constexpr auto kService = "org/driscord/client/CallService";
    std::mutex actionMutex;
    QObject* actionReceiver = nullptr;
    AndroidCallService* actionOwner = nullptr;
    std::function<void(int, qint64)> actionHandler;

    void checkJavaCall() {
        QJniEnvironment environment;
        if (environment.checkAndClearExceptions())
            LOG_WARNING() << "[android] could not update the call service";
    }

    void stopService() {
        const auto context = QNativeInterface::QAndroidApplication::context();
        QJniObject::callStaticMethod<void>(kService, "stop", "(Landroid/content/Context;)V", context.object());
        checkJavaCall();
    }
} // namespace

extern "C" Q_DECL_EXPORT void JNICALL Java_org_driscord_client_CallService_nativeAction(JNIEnv*,
                                                                                        jclass,
                                                                                        jint action,
                                                                                        jlong token) {
    // shutdown unregisters before QCoreApplication is destroyed. The mutex
    // keeps invocation and unregistering ordered across Android/Qt threads.
    const std::lock_guard lock(actionMutex);
    if (actionReceiver == nullptr)
        return;
    QMetaObject::invokeMethod(
        actionReceiver,
        [handler = actionHandler, action, token] { handler(action, token); },
        Qt::QueuedConnection);
}
#endif

AndroidCallService::AndroidCallService(AudioEngine* audio, LocalMedia* media, QObject* parent)
    : QObject(parent)
#ifdef Q_OS_ANDROID
    , m_audio(audio)
    , m_media(media)
#endif
{
#ifdef Q_OS_ANDROID
    const QPointer<AndroidCallService> guard(this);
    {
        const std::lock_guard lock(actionMutex);
        actionOwner = this;
        actionReceiver = QCoreApplication::instance();
        actionHandler = [guard](int action, qint64 token) {
            if (guard)
                guard->dispatch(action, token);
        };
    }
    connect(audio, &AudioEngine::ownVoiceChanged, this, &AndroidCallService::sync);
    connect(media, &LocalMedia::cameraChanged, this, &AndroidCallService::sync);
#else
    Q_UNUSED(audio);
    Q_UNUSED(media);
#endif
}

AndroidCallService::~AndroidCallService() { stop(); }

void AndroidCallService::setSession(Session* session) {
#ifdef Q_OS_ANDROID
    if (m_stopped)
        return;
    disconnect(m_sessionChanged);
    disconnect(m_sessionDestroyed);
    m_session = session;
    if (session != nullptr) {
        m_sessionChanged = connect(session, &Session::callChanged, this, &AndroidCallService::followCall);
        m_sessionDestroyed = connect(session, &QObject::destroyed, this, &AndroidCallService::followCall);
    }
    followCall();
#else
    Q_UNUSED(session);
#endif
}

void AndroidCallService::followCall() {
#ifdef Q_OS_ANDROID
    auto* call = m_session ? m_session->call() : nullptr;
    if (call != m_call) {
        for (const auto& connection : m_callConnections) disconnect(connection);
        m_call = call;
        m_token = call ? static_cast<qint64>(QRandomGenerator::global()->generate64() | 1) : 0;
        if (call != nullptr) {
            m_callConnections = {
                connect(call, &Call::namesChanged, this, &AndroidCallService::sync),
                connect(call, &Call::stateChanged, this, &AndroidCallService::sync),
                connect(call, &Call::permissionsChanged, this, &AndroidCallService::sync),
                connect(call, &QObject::destroyed, this, &AndroidCallService::sync),
            };
        }
    }
    sync();
#endif
}

void AndroidCallService::sync() {
#ifdef Q_OS_ANDROID
    if (m_stopped)
        return;
    if (!m_session || !m_call || m_call->ended()) {
        stopService();
        return;
    }
    const auto context = QNativeInterface::QAndroidApplication::context();
    const auto server = QJniObject::fromString(m_call->serverName());
    const auto channel = QJniObject::fromString(m_call->channelName());
    const auto voice = m_audio->voice();
    QJniObject::callStaticMethod<void>(kService,
                                       "update",
                                       "(Landroid/content/Context;JLjava/lang/String;Ljava/lang/String;IZZZZ)V",
                                       context.object(),
                                       static_cast<jlong>(m_token),
                                       server.object<jstring>(),
                                       channel.object<jstring>(),
                                       static_cast<jint>(m_call->state()),
                                       static_cast<jboolean>(voice != VoiceMode::Active),
                                       static_cast<jboolean>(voice == VoiceMode::Deafened),
                                       static_cast<jboolean>(m_media->cameraOn()),
                                       static_cast<jboolean>(m_call->canSpeak()));
    checkJavaCall();
#endif
}

void AndroidCallService::dispatch(int action, qint64 token) {
#ifdef Q_OS_ANDROID
    if (m_stopped || !m_session || !m_call || m_call->ended() || token != m_token)
        return;
    __android_log_print(ANDROID_LOG_INFO, "DriscordCall", "event=qt_action code=%d", action);
    switch (action) {
        case ToggleMute:
            if (m_call->canSpeak())
                m_audio->toggleMute();
            return;
        case ToggleDeafen:
            m_audio->toggleDeafen();
            return;
        case Disconnect:
            m_session->leaveCall();
            return;
        case OpenCall:
            m_session->showCallChannel();
            emit showRequested();
            return;
        default:
            return;
    }
#else
    Q_UNUSED(action);
    Q_UNUSED(token);
#endif
}

bool AndroidCallService::backgroundCall() {
#ifdef Q_OS_ANDROID
    if (!m_stopped && m_session && m_call && !m_call->ended()) {
        const auto context = QNativeInterface::QAndroidApplication::context();
        QJniObject::callStaticMethod<void>(kService, "background", "(Landroid/content/Context;)V", context.object());
        checkJavaCall();
        return true;
    }
#endif
    return false;
}

void AndroidCallService::stop() {
    if (m_stopped)
        return;
    m_stopped = true;
#ifdef Q_OS_ANDROID
    {
        const std::lock_guard lock(actionMutex);
        if (actionOwner == this) {
            actionReceiver = nullptr;
            actionOwner = nullptr;
            actionHandler = {};
        }
    }
    disconnect(m_sessionChanged);
    disconnect(m_sessionDestroyed);
    for (const auto& connection : m_callConnections) disconnect(connection);
    m_session.clear();
    m_call.clear();
    stopService();
#endif
}
