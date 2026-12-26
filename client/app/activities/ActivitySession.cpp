#include "activities/ActivitySession.h"
#include "app/Timers.h"

#include "activities/ActivityBrowserPolicy.h"
#include "activities/authorization/BrowserSessionAuthorization.h"
#include "api/ApiClient.h"
#include "api/QtGatewaySocket.h"
#include "calls/Call.h"
#include "config.hpp"
#include "data/UserDirectory.h"
#include "media/media_config.hpp"
#include "session/AuthManager.h"
#include "storage/ActivitySettingsStore.h"
#include "storage/AudioSettingsStore.h"
#include "utils/log.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QUuid>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <utility>

#ifndef DRISCORD_ALLOW_LOCAL_ACTIVITIES
#define DRISCORD_ALLOW_LOCAL_ACTIVITIES 0
#endif

namespace {
    namespace activity = driscord::activities;
    using Phase = activity::ActivityService::Phase;
    using AudioAction = ActivityPresentation::AudioAction;
    using AudioControl = ActivityPresentation::AudioControl;

    QString text(const std::string& value) { return QString::fromStdString(value); }

    QJsonObject hostMessage(const QString& type) {
        return {{QStringLiteral("source"), QStringLiteral("driscord-activity-host")}, {QStringLiteral("type"), type}};
    }

    QString jsonText(const QJsonObject& value) {
        return QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
    }
} // namespace

activity::ActivityService::Ports makeActivityServicePorts(QObject* owner,
                                                          AuthManager* auth,
                                                          std::function<bool()> ended,
                                                          std::function<bool()> voiceReady,
                                                          Qt::TimerType timerType) {
    return {
        .token =
            [owner = QPointer<QObject>(owner), auth, ended](driscord::api::Freshness freshness,
                                                            activity::ActivityService::TokenDone done) {
                if (!owner || ended())
                    return;
                auth->withAccessToken(freshness, [owner, auth, ended, done = std::move(done)](bool ok) {
                    if (!owner || ended())
                        return;
                    const auto token = ok ? std::optional(auth->accessToken().toStdString()) : std::nullopt;
                    QTimer::singleShot(0, owner, [ended, done, token] {
                        if (!ended())
                            done(token);
                    });
                });
            },
        .wake =
            [owner = QPointer<QObject>(owner), timerType](activity::ActivityService::Clock::time_point at,
                                                          std::function<void()> wake) {
                if (!owner)
                    return;
                scheduleAt<activity::ActivityService::Clock>(owner, at, std::move(wake), timerType);
            },
        .voice_ready = std::move(voiceReady),
    };
}

ActivitySession::ActivitySession(AuthManager* auth,
                                 ApiClient* api,
                                 UserDirectory* users,
                                 const QString& apiOrigin,
                                 const QString& appId,
                                 QObject* parent,
                                 driscord::gateway::Socket* socket)
    : QObject(parent)
    , m_auth(auth)
    , m_api(api)
    , m_users(users)
    , m_apiOrigin(apiOrigin)
    , m_socket(socket ? socket : new QtGatewaySocket(this, {}, driscord::activity_config::kFrameBytes, api->route()))
    , m_presentation([this](ActivityPresentation::AudioCommand command) { return sendAudioCommand(command); })
    , m_appId(appId) {
    m_autoListen = audio_settings_store::activityAutoListen();
    m_service =
        std::make_unique<activity::ActivityService>(handlers::RestApi{*api},
                                                    *m_socket,
                                                    apiOrigin.toStdString(),
                                                    ports(),
                                                    activity::ActivityService::Listener{
                                                        .changed = [this] { onChanged(); },
                                                        .availability =
                                                            [this] {
                                                                const QPointer<ActivitySession> guard(this);
                                                                updatePreviewSource();
                                                                emit availabilityChanged();
                                                                if (!guard)
                                                                    return;
                                                                emit audioChanged();
                                                                if (!guard)
                                                                    return;
                                                                followMedia();
                                                            },
                                                        .snapshot = [this](const auto& frame) { onSnapshot(frame); },
                                                        .ack = [this](const auto& frame) { onAck(frame); },
                                                        .error = [this](const auto& frame) { onError(frame); },
                                                    });
    m_pageRequests = std::make_unique<ActivityPageRequests>(
        *m_service,
        m_auth,
        m_apiOrigin,
        ActivityPageRequests::Callbacks{
            .bridgeCurrent = [this](std::uint64_t generation) { return bridgeCurrent(generation); },
            .bridgeGeneration = [this] { return m_bridgeGeneration; },
            .navigation = [this] { return m_navigation; },
            .interactiveView = [this] { return interactiveView(); },
            .connected = [this] { return connected(); },
            .hasBridge = [this] { return m_bridge != nullptr; },
            .publish = [this](const QJsonObject& message) { publishMessage(message); },
            .publishError = [this](const QString& code,
                                   const QString& message,
                                   const std::string& requestId) { publishError(code, message, requestId); },
        });
    connect(m_pageRequests.get(), &ActivityPageRequests::runtimeStopped, this, &ActivitySession::runtimeStopped);

    m_listenerRetry.setSingleShot(true);
    connect(&m_listenerRetry, &QTimer::timeout, this, [this] {
        ++m_listenerJoinRetries;
        LOG_INFO() << "[activity] passive listener retry call=" << (m_call ? m_call->id() : 0)
                   << " attempt=" << m_listenerJoinRetries;
        m_listenerJoinAttempt.clear();
        followMedia();
    });
    connect(m_api, &ApiClient::languageChanged, this, [this] {
        if (m_bridge && bridgeCurrent(m_bridgeGeneration))
            publishContext({});
        emit changed();
    });
    connect(m_users, &UserDirectory::changed, this, [this](qint64 userId) {
        const auto& snapshot = m_service->snapshot();
        if (m_bridge && bridgeCurrent(m_bridgeGeneration) && snapshot &&
            std::ranges::any_of(snapshot->participants,
                                [userId](const auto& participant) { return participant.user_id.value == userId; }))
            publishParticipants(*snapshot);
    });
}

ActivitySession::~ActivitySession() { end(); }

QVariantMap ActivitySession::presentation() const { return m_presentation.presentation(); }
QString ActivitySession::presentationLayout() const { return m_presentation.presentationLayout(); }
QVariantMap ActivitySession::localAudio() const { return m_presentation.localAudio(); }
QVariantMap ActivitySession::localVideo() const { return m_presentation.localVideo(); }
QStringList ActivitySession::videoSourceIdentity() const { return m_presentation.videoSourceIdentity(); }
double ActivitySession::presentationPosition() const { return m_presentation.presentationPosition(); }

bool ActivitySession::setLocalAudioMuted(const QString& token, bool muted) {
    const auto source = m_presentation.audioSource();
    if (!source.registered || token != source.token || !m_service->media_authorized() || !m_bridge ||
        !bridgeCurrent(m_bridgeGeneration) || m_navigation.isEmpty())
        return false;
    if (!source.volume) {
        m_presentation.deferMute(muted, true);
        emit audioChanged();
        return true;
    }
    return sendAudioCommand({AudioAction::SetMuted, std::nullopt, muted});
}

bool ActivitySession::setLocalAudioVolume(const QString& token, double value) {
    const auto source = m_presentation.audioSource();
    return source.registered && token == source.token && sendAudioCommand({AudioAction::SetVolume, value, false});
}

void ActivitySession::setPresentationWindow(ActivityBridge* bridge, QWindow* window) {
    if (bridge == m_bridge && bridgeCurrent(m_bridgeGeneration))
        m_presentation.setPresentationWindow(window);
}

QString
ActivitySession::setVideoPresentation(ActivityBridge* bridge, const QString& mode, int width, int height, int fps) {
    if (bridge != m_bridge || !bridgeCurrent(m_bridgeGeneration))
        return {};
    const auto id = m_presentation.setVideoPresentation(mode, width, height, fps);
    if (!id.isEmpty())
        publishMediaDemand();
    return id;
}

bool ActivitySession::canInvokePresentation(const QString& token, const QString& mediaId) const {
    return pictureInPicture() && connected() && m_bridge && bridgeCurrent(m_bridgeGeneration) &&
           !m_navigation.isEmpty() && m_presentation.hasVisiblePresentationWindow() &&
           m_presentation.matchesPresentation(token, mediaId);
}

bool ActivitySession::invokePresentationAction(const QString& token, const QString& mediaId, const QString& actionId) {
    if (!canInvokePresentation(token, mediaId))
        return false;
    const auto command = m_presentation.buildActionCommand(token, mediaId, actionId);
    if (!command)
        return false;
    publishMessage(*command);
    return true;
}

bool ActivitySession::seekPresentation(const QString& token, const QString& mediaId, double position) {
    if (!canInvokePresentation(token, mediaId))
        return false;
    const auto command = m_presentation.buildSeekCommand(token, mediaId, position);
    if (!command)
        return false;
    publishMessage(*command);
    return true;
}

bool ActivitySession::setPresentationVolume(const QString& token, const QString& mediaId, double value, bool muted) {
    if (!canInvokePresentation(token, mediaId))
        return false;
    return sendAudioCommand({AudioAction::LegacyVolume, value, muted});
}

bool ActivitySession::sendAudioCommand(ActivityPresentation::AudioCommand command) {
    if (!m_service->media_authorized() || !m_bridge || !bridgeCurrent(m_bridgeGeneration) || m_navigation.isEmpty())
        return false;
    bool controlChanged = false;
    const auto message = m_presentation.prepareAudioCommand(command, controlChanged);
    if (!message)
        return false;
    if (controlChanged)
        emit audioChanged();
    publishMessage(*message);
    return true;
}

void ActivitySession::synchronizeLocalVolume(const QString& requestId) {
    const auto result = m_presentation.synchronizeLocalVolume(requestId, m_audioMuted, m_call != nullptr);
    if (result.persistMuted && m_call)
        audio_settings_store::saveActivityMuted(m_call->serverId(),
                                                m_call->channelId(),
                                                result.persistedMuted,
                                                m_appId);
    if (result.audioChanged)
        emit audioChanged();
}

void ActivitySession::configureRuntime(const QString& directory, bool allowUnsigned) {
    m_pageRequests->configureRuntime(directory, allowUnsigned);
}

void ActivitySession::cancelAuthorization(ActivityAuthorization::CancelReason reason) {
    m_pageRequests->cancelAuthorization(reason);
}

activity::ActivityService::Ports ActivitySession::ports() {
    return makeActivityServicePorts(
        this,
        m_auth,
        [this] { return ended(); },
        [this] { return m_call && m_call->connected(); },
        Qt::PreciseTimer);
}

void ActivitySession::setCall(Call* call) {
    if (!supported() || m_call == call || ended())
        return;
    disconnect(m_callState);
    m_pageRequests->stopRuntime();
    disconnect(m_previewDemand);
    dropBridge();
    m_call = call;
    LOG_INFO() << "[activity] follow voice call=" << (call ? call->id() : 0)
               << " channel=" << (call ? call->channelId().value : 0);
    m_listenerRetry.stop();
    m_mediaSource.clear();
    m_leftActivity.clear();
    m_listenerJoinRetries = 0;
    m_listenerJoinAttempt.clear();
    m_audioMuted = call && audio_settings_store::activityMuted(call->serverId(), call->channelId(), m_appId);
    emit audioChanged();
    setView(View::Call);
    clearError();
    if (!call) {
        m_service->clear_call();
        return;
    }
    m_callState = connect(call, &Call::stateChanged, this, [this, wasConnected = call->connected()]() mutable {
        if (ended())
            return;
        if (m_call && m_call->ended()) {
            setCall(nullptr);
            return;
        }
        const bool connected = m_call && m_call->connected();
        if (!connected) {
            m_videoRect = {};
            emit videoItemChanged();
        }
        if (connected != wasConnected) {
            wasConnected = connected;
            LOG_INFO() << "[activity] voice state call=" << (m_call ? m_call->id() : 0) << " connected=" << connected;
            if (connected) {
                m_listenerJoinAttempt.clear();
                m_listenerRetry.stop();
                m_listenerJoinRetries = 0;
                m_service->refresh();
            } else {
                m_service->suspend();
            }
        }
        emit previewRequestedChanged();
        emit changed();
        emit audioChanged();
        followMedia();
    });
    m_previewDemand =
        connect(call, &Call::activityPreviewDemandChanged, this, [this](const QString& activity, bool requested) {
            if (ended() || !joined() || activity != text(m_service->launch()->activity_id) ||
                m_previewRequested == requested)
                return;
            m_previewRequested = requested;
            emit previewRequestedChanged();
            publishMediaDemand();
            followMedia();
        });
    m_service->set_call(call->id(), call->serverId(), call->channelId());
    followMedia();
}

void ActivitySession::onChanged() {
    const QPointer<ActivitySession> guard(this);
    m_pageRequests->syncRuntimeContext();
    if (!m_service->launch()) {
        m_pageRequests->stopRuntime();
        dropBridge();
        if (!guard)
            return;
        if (interactiveView() || !m_call)
            setView(View::Call);
    } else if (!m_bridge || m_bridgeGeneration != m_service->generation()) {
        dropBridge();
        if (!guard || ended())
            return;
        const auto currentLaunch = m_service->launch();
        if (!currentLaunch)
            return;
        if (!trustedActivityLaunch(*currentLaunch, m_apiOrigin, DRISCORD_ALLOW_LOCAL_ACTIVITIES != 0)) {
            m_error = tr("This activity does not have a permitted application address.");
            emit errorChanged();
            if (!guard || ended())
                return;
            emit failed(m_error);
            if (!guard || ended())
                return;
            m_service->leave();
            return;
        }
        m_bridgeGeneration = m_service->generation();
        m_bridge = new ActivityBridge(this, m_bridgeGeneration, this);
        updatePreviewSource();
        emit bridgeChanged();
        if (!guard || ended())
            return;
        setView(m_presentLaunch ? View::Activity : View::Call);
    }
    if (!guard)
        return;
    emit previewRequestedChanged();
    if (!guard)
        return;
    emit changed();
    if (!guard)
        return;
    emit audioChanged();
    if (!guard || ended())
        return;
    if (m_service->phase() == Phase::Idle && canRetryListenerJoin() && !m_listenerRetry.isActive()) {
        LOG_INFO() << "[activity] schedule passive listener retry call=" << (m_call ? m_call->id() : 0)
                   << " attempt=" << m_listenerJoinRetries + 1;
        m_listenerRetry.start(driscord::activity_config::kAudioJoinRetryDelay);
    }
}

bool ActivitySession::canRetryListenerJoin() const {
    return m_service->participation() == activity::ActivityService::Participation::Listener &&
           !m_mediaSource.isEmpty() && listenerRequested() &&
           m_listenerJoinRetries < driscord::activity_config::kAudioJoinRetries && available();
}

bool ActivitySession::currentActivityWasLeft() const {
    if (!m_call || m_leftActivity.isEmpty())
        return false;
    const auto* summary = m_service->availability(m_call->serverId(), m_call->channelId(), m_appId.toStdString());
    return summary && text(summary->activity_id) == m_leftActivity;
}

bool ActivitySession::listenerRequested() const {
    if (currentActivityWasLeft())
        return false;
    return !(m_presentLaunch && m_view == View::Picker) &&
           ((audioAvailable() && audioListening()) || m_videoSurfaceRequested || m_previewRequested);
}

bool ActivitySession::autoListen() const { return m_autoListen; }

void ActivitySession::setAutoListen(bool enabled) {
    if (std::exchange(m_autoListen, enabled) == enabled)
        return;
    audio_settings_store::saveActivityAutoListen(enabled);
    m_listenerRetry.stop();
    m_listenerJoinRetries = 0;
    m_listenerJoinAttempt.clear();
    emit audioChanged();
    followMedia();
}

bool ActivitySession::audioListening() const {
    if (currentActivityWasLeft())
        return false;
    return (!m_audioMuted || m_presentation.audioControl() != AudioControl::Native || m_presentation.hasLocalAudio()) &&
           (m_autoListen ||
            (joined() && m_service->participation() == activity::ActivityService::Participation::Participant));
}

const handlers::ActivitySummary* ActivitySession::mediaSummary() const {
    if (!m_call)
        return nullptr;
    return joined() ? m_service->joined_summary()
                    : m_service->availability(m_call->serverId(), m_call->channelId(), m_appId.toStdString());
}

bool ActivitySession::audioAvailable() const {
    if (!m_call || m_call->ended())
        return false;
    const auto* summary = mediaSummary();
    return summary && summary->preview && summary->preview->audio.value_or(false);
}

bool ActivitySession::audioMuted() const { return m_presentation.audioMuted(m_audioMuted); }

bool ActivitySession::audioEnabled() const {
    if (!m_service->media_authorized() || !audioListening() || m_audioSuppressed)
        return false;
    if (m_presentation.hasLocalAudio() && !m_presentation.localAudioReady())
        return false;
    if (m_presentation.audioControl() != AudioControl::Native &&
        (m_presentation.audioControl() != AudioControl::Activity || !m_presentation.audioSource().volume))
        return false;
    if (!audioAvailable())
        return m_service->participation() == activity::ActivityService::Participation::Participant;
    const auto* summary = mediaSummary();
    return m_service->launch()->activity_id == summary->activity_id;
}

bool ActivitySession::audioSuppressed() const { return m_audioSuppressed; }
int ActivitySession::audioServerId() const { return m_call ? m_call->qmlServerId() : 0; }
int ActivitySession::audioChannelId() const { return m_call ? m_call->qmlChannelId() : 0; }

void ActivitySession::setAudioSuppressed(bool suppressed) {
    if (std::exchange(m_audioSuppressed, suppressed) != suppressed)
        emit audioChanged();
}

void ActivitySession::setAudioMuted(bool muted) {
    if (!m_call)
        return;
    const auto source = m_presentation.audioSource();
    if (source.registered) {
        setLocalAudioMuted(source.token, muted);
        return;
    }
    if (source.volume) {
        sendAudioCommand({AudioAction::LegacyVolume, std::nullopt, muted});
        return;
    }
    m_presentation.deferMute(muted, false);
    if (std::exchange(m_audioMuted, muted) == muted)
        return;
    audio_settings_store::saveActivityMuted(m_call->serverId(), m_call->channelId(), muted, m_appId);
    m_listenerRetry.stop();
    m_listenerJoinRetries = 0;
    m_listenerJoinAttempt.clear();
    emit audioChanged();
    followMedia();
}

QVariantMap ActivitySession::media() const {
    if (!m_call)
        return {};
    const auto* summary = mediaSummary();
    if (!summary)
        return {};
    return {{QStringLiteral("id"), text(summary->activity_id)},
            {QStringLiteral("title"), text(activity::preview_title(*summary, m_api->language() == "ru"))},
            {QStringLiteral("subtitle"), summary->preview ? text(summary->preview->subtitle.value_or("")) : QString{}},
            {QStringLiteral("audio"), summary->preview && summary->preview->audio.value_or(false)},
            {QStringLiteral("video"), summary->preview && summary->preview->video.value_or(false)}};
}

void ActivitySession::followMedia() {
    if (!supported() || !m_call || ended())
        return;
    const auto phase = m_service->phase();
    const bool keepAudio = audioAvailable() && m_autoListen && (joined() || audioListening());
    if ((joined() || phase == Phase::Joining || phase == Phase::Reconnecting) &&
        m_service->participation() == activity::ActivityService::Participation::Listener && !keepAudio &&
        !m_videoSurfaceRequested && !m_previewRequested) {
        m_service->leave();
    }
    const auto* summary = m_service->availability(m_call->serverId(), m_call->channelId(), m_appId.toStdString());
    const auto& launch = m_service->launch();
    const auto source = launch ? text(launch->activity_id) : summary ? text(summary->activity_id) : QString{};
    const auto app = launch ? text(launch->app_id) : summary ? text(summary->app_id) : QString{};
    if (source != m_mediaSource) {
        m_mediaSource = source;
        m_listenerRetry.stop();
        m_listenerJoinRetries = 0;
        m_listenerJoinAttempt.clear();
    }
    if (!listenerRequested()) {
        m_listenerRetry.stop();
        m_listenerJoinRetries = 0;
        m_listenerJoinAttempt.clear();
        return;
    }
    if (source.isEmpty())
        return;
    if (!available() || (m_service->phase() != Phase::Idle && m_service->phase() != Phase::Listing))
        return;
    if (source == m_listenerJoinAttempt)
        return;
    m_listenerJoinAttempt = source;
    LOG_INFO() << "[activity] passive listener join call=" << m_call->id() << " channel=" << m_call->channelId().value
               << " attempt=" << m_listenerJoinRetries;
    chooseActivity(app, false);
}

void ActivitySession::dropBridge() {
    ++m_navigationSerial;
    const auto cleared = m_presentation.clearPresentation();
    if (cleared.presentationChanged)
        emit presentationChanged();
    m_presentation.clearLocalVideo();
    emit videoChanged();
    m_presentation.resetLocalVolume();
    emit audioChanged();
    m_presentation.clearPresentationWindow();
    m_pageRequests->cancelNavigation(ActivityAuthorization::CancelReason::BridgeChanged);
    if (pictureInPicture())
        setView(View::Call);
    disconnect(m_videoItemDestroyed);
    m_videoItem.clear();
    m_videoRect = {};
    emit videoItemChanged();
    if (m_call)
        m_call->setActivityPreviewSource(this, {});
    m_previewSource.clear();
    if (std::exchange(m_previewRequested, false))
        emit previewRequestedChanged();
    m_navigation.clear();
    m_presentation.clearMediaDemand();
    m_browserDiagnostics = 0;
    if (auto* bridge = std::exchange(m_bridge, nullptr)) {
        bridge->disarm();
        emit bridgeChanged();
        bridge->deleteLater();
    }
    emit navigationChanged();
}

void ActivitySession::open() {
    if (ended() || (!joined() && !available()))
        return;
    m_presentLaunch = true;
    prepareInteractiveView();
    if (joined()) {
        setView(View::Activity);
        return;
    }
    setView(View::Picker);
    m_service->list_apps();
}

void ActivitySession::prepareInteractiveView() {
    clearError();
    m_leftActivity.clear();
    m_listenerRetry.stop();
    m_listenerJoinRetries = 0;
    m_listenerJoinAttempt.clear();
    m_service->set_participation(activity::ActivityService::Participation::Participant);
}

void ActivitySession::choose(const QString& appId) { chooseActivity(appId, true); }

void ActivitySession::showPicker() {
    if (!available())
        return;
    clearError();
    m_presentLaunch = true;
    setView(View::Picker);
    m_service->list_apps();
}

void ActivitySession::joinForVideoSurface(const QString& appId) { chooseActivity(appId, false); }

void ActivitySession::chooseActivity(const QString& appId, bool present) {
    if (!supported() || !m_call || ended())
        return;
    if (m_appId != appId)
        return;
    if (!present && m_presentLaunch && m_view == View::Picker)
        return;
    if (!present && currentActivityWasLeft())
        return;
    if (present)
        m_leftActivity.clear();
    const auto app = appId.toStdString();
    if (const auto& launch = m_service->launch(); launch && launch->app_id == app) {
        if (present)
            open();
        return;
    }
    m_presentLaunch = present;
    clearError();
    const auto* running = m_service->availability(m_call->serverId(), m_call->channelId(), m_appId.toStdString());
    if (running && running->app_id == app) {
        m_service->join_available(app,
                                  present ? activity::ActivityService::Participation::Participant
                                          : activity::ActivityService::Participation::Listener);
        return;
    }
    if (present && available())
        m_service->join(app);
}

void ActivitySession::start(const std::vector<handlers::ActivityApp>& apps, bool present) {
    if (ended())
        return;
    m_service->set_apps(apps);
    chooseActivity(m_appId, present);
    if (present && !ended())
        setView(View::Activity);
}

QString ActivitySession::appId() const { return m_appId; }
QString ActivitySession::activityId() const { return joined() ? text(m_service->launch()->activity_id) : QString{}; }
QQuickItem* ActivitySession::videoItem() const { return m_videoItem; }
QRectF ActivitySession::videoRect() const { return m_videoRect; }
bool ActivitySession::videoSurfaceRequested() const { return m_videoSurfaceRequested; }

void ActivitySession::setVideoSurfaceRequested(bool requested) {
    if (std::exchange(m_videoSurfaceRequested, requested) == requested)
        return;
    if (!requested && !pictureInPicture()) {
        m_videoRect = {};
        emit videoItemChanged();
    }
    emit videoSurfaceRequestedChanged();
    if (!ended()) {
        publishMediaDemand();
        followMedia();
    }
}

void ActivitySession::setVideoItem(ActivityBridge* bridge, QQuickItem* item) {
    if (bridge != m_bridge || !bridgeCurrent(m_bridgeGeneration) || m_videoItem == item)
        return;
    disconnect(m_videoItemDestroyed);
    m_videoItem = item;
    m_videoRect = {};
    if (item)
        m_videoItemDestroyed = connect(item, &QObject::destroyed, this, [this] {
            m_videoItem.clear();
            m_videoRect = {};
            emit videoItemChanged();
        });
    emit videoItemChanged();
}

void ActivitySession::submitVideoRect(ActivityBridge* bridge,
                                      const QString& navigation,
                                      qint64 revision,
                                      const QRectF& rect) {
    if ((!m_videoSurfaceRequested && !pictureInPicture()) || !connected() || !m_videoItem || bridge != m_bridge ||
        !bridgeCurrent(m_bridgeGeneration) || navigation.isEmpty() || navigation != m_navigation ||
        revision != previewRevision())
        return;
    QRectF bounded;
    if (std::isfinite(rect.x()) && std::isfinite(rect.y()) && std::isfinite(rect.width()) &&
        std::isfinite(rect.height()) && rect.width() > 0 && rect.height() > 0)
        bounded = rect.intersected(QRectF(0, 0, m_videoItem->width(), m_videoItem->height()));
    if (bounded == m_videoRect)
        return;
    m_videoRect = bounded;
    emit videoItemChanged();
}

void ActivitySession::setView(View view) {
    if (m_view == view)
        return;
    if (view != View::Activity && view != View::PictureInPicture)
        cancelAuthorization(ActivityAuthorization::CancelReason::ViewChanged);
    m_view = view;
    if (!pictureInPicture() && !m_videoSurfaceRequested && !m_videoRect.isEmpty()) {
        m_videoRect = {};
        emit videoItemChanged();
    }
    emit viewChanged();
    if (!ended())
        publishMediaDemand();
}

void ActivitySession::minimize() {
    m_presentLaunch = false;
    if (!pictureInPicture())
        setView(View::Call);
    followMedia();
}

void ActivitySession::leave() {
    m_leftActivity = activityId();
    if (m_leftActivity.isEmpty() && m_call) {
        const auto* summary = m_service->availability(m_call->serverId(), m_call->channelId(), m_appId.toStdString());
        if (summary)
            m_leftActivity = text(summary->activity_id);
    }
    m_pageRequests->stopRuntime();
    m_presentLaunch = false;
    m_listenerRetry.stop();
    m_listenerJoinAttempt.clear();
    dropBridge();
    setView(View::Call);
    m_service->leave();
    emit audioChanged();
}

void ActivitySession::end() {
    if (m_stopping || !m_service || m_service->phase() == Phase::Ended)
        return;
    const QPointer<ActivitySession> guard(this);
    m_stopping = true;
    ++m_navigationSerial;
    m_listenerRetry.stop();
    disconnect(m_callState);
    disconnect(m_previewDemand);
    m_pageRequests->cancelAuthorization(ActivityAuthorization::CancelReason::Shutdown);
    if (!guard)
        return;
    m_pageRequests->stopRuntime();
    if (!guard)
        return;
    dropBridge();
    if (!guard)
        return;
    m_call.clear();
    setVideoSurfaceRequested(false);
    if (!guard)
        return;
    setView(View::Call);
    if (!guard)
        return;
    m_service->end();
}

bool ActivitySession::ended() const { return m_stopping || !m_service || m_service->phase() == Phase::Ended; }

bool ActivitySession::supported() const {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return false;
#elif defined(Q_OS_WASM)
    return !QStringLiteral(DRISCORD_WEB_ACTIVITY_ORIGINS).isEmpty();
#else
    return true;
#endif
}

bool ActivitySession::available() const { return supported() && m_call && m_call->connected() && !ended(); }
bool ActivitySession::joined() const { return m_service->launch().has_value(); }
QStringList ActivitySession::browserLanguages() const { return ApiClient::preferredLanguages(m_api->language()); }
bool ActivitySession::connected() const { return m_call && m_call->connected() && m_service->phase() == Phase::Ready; }

bool ActivitySession::pending() const {
    switch (m_service->phase()) {
        case Phase::Listing:
        case Phase::Joining:
        case Phase::Connecting:
        case Phase::Reconnecting:
            return true;
        case Phase::Unavailable:
        case Phase::Idle:
        case Phase::Ready:
        case Phase::Ended:
            return false;
    }
    LOG_ERROR() << "Activity: unknown phase " << static_cast<int>(m_service->phase());
    return false;
}

ActivitySession::View ActivitySession::view() const { return m_view; }
bool ActivitySession::pictureInPicture() const { return m_view == View::PictureInPicture; }

void ActivitySession::setPictureInPicture(bool enabled) {
    if (enabled) {
        if (!supported() || !m_bridge || !bridgeCurrent(m_bridgeGeneration))
            return;
        m_presentLaunch = false;
        prepareInteractiveView();
        setView(View::PictureInPicture);
    } else if (pictureInPicture()) {
        setView(View::Call);
    }
}

bool ActivitySession::interactiveView() const { return m_view == View::Activity || pictureInPicture(); }

QVariantList ActivitySession::apps() const {
    QVariantList apps;
    const auto* current = m_service->availability(m_service->server(), m_service->channel(), m_appId.toStdString());
    for (const auto& app : m_service->apps()) {
        apps.append(QVariantMap{
            {QStringLiteral("appId"), text(app.app_id)},
            {QStringLiteral("name"), text(activity::display_name(app.name, app.name_ru, m_api->language() == "ru"))},
            {QStringLiteral("iconUrl"), activityIconUrl(text(app.icon_url.value_or("")), m_apiOrigin)},
            {QStringLiteral("running"), current && current->app_id == app.app_id},
            {QStringLiteral("participantCount"),
             current && current->app_id == app.app_id ? static_cast<int>(current->participant_count) : 0}});
    }
    return apps;
}

QString ActivitySession::appName() const {
    if (!joined())
        return {};
    const auto& launch = *m_service->launch();
    return text(activity::display_name(launch.app_name, launch.name_ru, m_api->language() == "ru"));
}
QString ActivitySession::error() const { return m_error; }
int ActivitySession::participantCount() const {
    return m_service->snapshot() ? static_cast<int>(m_service->snapshot()->participants.size()) : 0;
}
QUrl ActivitySession::browserUrl() const {
    return joined() ? QUrl(text(m_service->launch()->url), QUrl::StrictMode) : QUrl{};
}

ActivityBridge* ActivitySession::bridge() const { return m_bridge; }
ActivityAuthorization* ActivitySession::authorization() const { return m_pageRequests->authorization(); }

bool ActivitySession::allowsNavigation(const QUrl& url, bool mainFrame) const {
    return m_bridge && bridgeCurrent(m_bridgeGeneration) &&
           activityNavigationAllowed(url, *m_service->launch(), mainFrame);
}

bool ActivitySession::acceptNavigation(const QUrl& url, bool mainFrame) {
    if (!allowsNavigation(url, mainFrame))
        return false;
    if (!mainFrame)
        return true;

    const QPointer<ActivitySession> guard(this);
    const auto generation = m_bridgeGeneration;
    const QPointer<ActivityBridge> bridge(m_bridge);
    const auto navigationSerial = ++m_navigationSerial;
    const auto stillValid = [&] {
        return guard && bridge && m_bridge == bridge && m_navigationSerial == navigationSerial &&
               bridgeCurrent(generation) && m_service->launch().has_value();
    };

    m_pageRequests->cancelNavigation(ActivityAuthorization::CancelReason::NavigationChanged);
    if (!stillValid())
        return false;

    bridge->disarm();
    m_navigation.clear();
    m_service->cancel_commands("navigation_changed", "The application page changed.");
    if (!stillValid())
        return false;

    const auto cleared = m_presentation.clearPresentation();
    m_presentation.clearLocalVideo();
    m_presentation.resetLocalVolume();
    if (cleared.presentationChanged) {
        emit presentationChanged();
        if (!stillValid())
            return false;
    }
    emit videoChanged();
    if (!stillValid())
        return false;
    emit audioChanged();
    if (!stillValid())
        return false;

    m_videoRect = {};
    emit videoItemChanged();
    if (!stillValid())
        return false;

    m_navigation = QUuid::createUuid().toString(QUuid::WithoutBraces);
    bridge->setNavigation(m_navigation, text(m_service->launch()->origin));
    emit navigationChanged();
    return stillValid();
}

bool ActivitySession::allowFullscreen(const QUrl& origin, ActivityBridge* bridge) const {
    return m_bridge && bridge == m_bridge && bridgeCurrent(m_bridgeGeneration) && !m_navigation.isEmpty() &&
           activityFullscreenAllowed(origin, *m_service->launch());
}

bool ActivitySession::allowExternalOpen(const QUrl& url, ActivityBridge* bridge) const {
    return canUseBrowserCapabilities(bridge) && url.isValid() && url.scheme() == QLatin1StringView("https") &&
           !url.host().isEmpty() && url.userInfo().isEmpty() &&
           !url.authority(QUrl::FullyEncoded).contains(QLatin1Char('@'));
}

bool ActivitySession::canUseBrowserCapabilities(ActivityBridge* bridge) const {
    return interactiveView() && m_bridge && bridge == m_bridge && bridgeCurrent(m_bridgeGeneration) &&
           !m_navigation.isEmpty();
}

void ActivitySession::browserConsoleMessage(int level, const QString& message, int line, const QString& source) {
    if (level < 1 || !m_bridge || !bridgeCurrent(m_bridgeGeneration) ||
        m_browserDiagnostics >= driscord::activity_config::kBrowserDiagnostics)
        return;
    ++m_browserDiagnostics;
    LOG_WARNING() << "[activity] browser diagnostic " << level << " " << activityDiagnosticText(source).toStdString()
                  << ":" << line << " " << activityDiagnosticText(message).toStdString();
}

void ActivitySession::browserFailed() {
    if (!joined())
        return;
    m_error = tr("The activity page could not be loaded.");
    emit errorChanged();
    emit failed(m_error);
    dropBridge();
    setView(View::Call);
    m_service->leave();
}

bool ActivitySession::bridgeCurrent(std::uint64_t generation) const {
    return m_call && !m_call->ended() && m_service->call() == m_call->id() && joined() &&
           generation == m_service->generation() && generation == m_bridgeGeneration && !ended();
}

void ActivitySession::clearError() {
    if (m_error.isEmpty())
        return;
    m_error.clear();
    emit errorChanged();
}

void ActivitySession::publishMessage(const QJsonObject& message) {
    if (m_bridge)
        m_bridge->publish(jsonText(message));
}

void ActivitySession::publishContext(const std::string& requestId) {
    if (!m_bridge || !joined())
        return;
    const auto& launch = *m_service->launch();
    auto message = hostMessage(QStringLiteral("context"));
    message.insert(QStringLiteral("requestId"), text(requestId));
    QJsonObject context{{QStringLiteral("appId"), text(launch.app_id)},
                        {QStringLiteral("activityId"), text(launch.activity_id)},
                        {QStringLiteral("serverId"), static_cast<qint64>(m_service->server().value)},
                        {QStringLiteral("channelId"), static_cast<qint64>(m_service->channel().value)},
                        {QStringLiteral("userId"), m_auth->userId()},
                        {QStringLiteral("locale"), m_api->language()},
                        {QStringLiteral("sdkVersion"), static_cast<int>(launch.sdk_version)}};
    context.insert(
        QStringLiteral("capabilities"),
        QJsonObject{{QStringLiteral("runtime"), true},
                    {QStringLiteral("localAudioControl"), true},
                    {QStringLiteral("localVideoSource"), true},
                    {QStringLiteral("audioActivationNotice"), true},
                    {QStringLiteral("localPresentation"), true},
                    {QStringLiteral("pictureInPictureLayouts"), true},
                    {QStringLiteral("localVisualPresentation"), true},
                    {QStringLiteral("cefPresentation"), true},
                    {QStringLiteral("pictureInPicture"), supported()},
                    {QStringLiteral("authorization"), true},
                    {QStringLiteral("resourceAuthorization"), true},
                    {QStringLiteral("browserSessionAuthorization"), BrowserSessionAuthorization::supported()},
                    {QStringLiteral("serverAuthorization"), BrowserSessionAuthorization::supported()}});
    context.insert(QStringLiteral("mediaDemand"),
                   m_presentation.mediaDemandPayload(interactiveView(), m_videoSurfaceRequested, m_previewRequested));
    message.insert(QStringLiteral("context"), context);
    publishMessage(message);
}

void ActivitySession::publishMediaDemand() {
    if (!m_bridge || !bridgeCurrent(m_bridgeGeneration))
        return;
    if (const auto message =
            m_presentation.takeMediaDemandMessage(interactiveView(), m_videoSurfaceRequested, m_previewRequested))
        publishMessage(*message);
}

void ActivitySession::publishSnapshot(const handlers::ActivitySnapshotFrame& snapshot, const std::string& requestId) {
    if (!m_bridge)
        return;
    auto state = hostMessage(QStringLiteral("state"));
    if (!requestId.empty())
        state.insert(QStringLiteral("requestId"), text(requestId));
    state.insert(QStringLiteral("state"),
                 QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(snapshot.state))).object());
    state.insert(QStringLiteral("revision"), static_cast<qint64>(snapshot.revision));
    state.insert(QStringLiteral("serverTimeMs"), static_cast<qint64>(snapshot.server_time_ms));
    publishMessage(state);
    publishParticipants(snapshot);
}

void ActivitySession::publishParticipants(const handlers::ActivitySnapshotFrame& snapshot) {
    if (!m_bridge)
        return;
    QJsonArray participants;
    for (const auto& participant : snapshot.participants) {
        QJsonObject user{{QStringLiteral("userId"), static_cast<qint64>(participant.user_id.value)}};
        if (const auto* profile = m_users->cache().find(participant.user_id)) {
            const auto& name = profile->display_name && !profile->display_name->empty() ? *profile->display_name
                                                                                        : profile->username.value;
            user.insert(QStringLiteral("displayName"), QString::fromStdString(name));
            // Activities use the public picture without the QML animation fragment.
            if (profile->avatar_url) {
                const auto picture = m_users->avatarUrl(QString::fromStdString(*profile->avatar_url));
                const auto avatar = activityParticipantAvatar(picture, participant.user_id, m_apiOrigin);
                if (!avatar.isEmpty())
                    user.insert(QStringLiteral("avatarUrl"), avatar);
            }
        } else {
            m_users->cache().want(participant.user_id);
        }
        participants.append(user);
    }
    auto users = hostMessage(QStringLiteral("participants"));
    users.insert(QStringLiteral("participants"), participants);
    publishMessage(users);
}

void ActivitySession::onSnapshot(const handlers::ActivitySnapshotFrame& snapshot) {
    clearError();
    publishMediaDemand();
    publishSnapshot(snapshot);
}

void ActivitySession::onAck(const handlers::ActivityAckFrame& ack) {
    if (!m_bridge)
        return;
    auto message = hostMessage(QStringLiteral("ack"));
    message.insert(QStringLiteral("requestId"), text(ack.request_id));
    message.insert(QStringLiteral("revision"), static_cast<qint64>(ack.revision));
    publishMessage(message);
}

void ActivitySession::publishError(const QString& code, const QString& message, const std::string& requestId) {
    if (!m_bridge)
        return;
    auto frame = hostMessage(QStringLiteral("error"));
    frame.insert(QStringLiteral("code"), code);
    frame.insert(QStringLiteral("message"), message);
    if (!requestId.empty())
        frame.insert(QStringLiteral("requestId"), text(requestId));
    publishMessage(frame);
}

void ActivitySession::onError(const handlers::ActivityErrorFrame& error) {
    if (!error.request_id && error.code == "join_failed" && !joined() && !m_presentLaunch &&
        (m_service->phase() == Phase::Joining || m_service->phase() == Phase::Reconnecting) && canRetryListenerJoin())
        return;
    publishError(text(error.code), text(error.message), error.request_id.value_or(std::string{}));
    if (!error.request_id) {
        m_error = text(error.message);
        emit errorChanged();
        if (!joined())
            emit failed(m_error);
    }
}

void ActivitySession::appRequest(std::uint64_t generation, const activity::AppRequest& request) {
    if (!bridgeCurrent(generation))
        return;
    switch (request.kind) {
        case activity::RequestKind::GetContext:
            return publishContext(request.request_id);
        case activity::RequestKind::ReadState:
            if (m_service->snapshot())
                return publishSnapshot(*m_service->snapshot(), request.request_id);
            return publishError(QStringLiteral("not_ready"), tr("The activity is connecting."), request.request_id);
        case activity::RequestKind::RequestPictureInPicture: {
            if (!supported() || !canUseBrowserCapabilities(m_bridge))
                return publishError(QStringLiteral("picture_in_picture_unavailable"),
                                    tr("Picture in picture is unavailable."),
                                    request.request_id);
            const QPointer<ActivitySession> guard(this);
            const auto* bridge = m_bridge;
            emit pictureInPictureRequested();
            if (!guard || m_bridge != bridge || !bridgeCurrent(generation))
                return;
            if (!pictureInPicture())
                return publishError(QStringLiteral("picture_in_picture_unavailable"),
                                    tr("Picture in picture is unavailable."),
                                    request.request_id);
            auto message = hostMessage(QStringLiteral("ack"));
            message.insert(QStringLiteral("requestId"), text(request.request_id));
            publishMessage(message);
            return;
        }
        case activity::RequestKind::RequestAudio:
            if (connected() && interactiveView() &&
                (audioSuppressed() || (!m_presentation.hasLocalAudio() &&
                                       m_presentation.audioControl() != AudioControl::Activity && audioMuted())))
                emit audioEnableBlocked();
            return;
        case activity::RequestKind::PublishVideo: {
            if (!request.payload || m_navigation.isEmpty())
                return;
            const auto state =
                QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(*request.payload)));
            const auto update = state.isObject() ? m_presentation.updateLocalVideo(state.object())
                                                 : ActivityPresentation::VideoUpdate{};
            if (!update.valid)
                publishError(QStringLiteral("invalid_video"),
                             tr("The activity controls are invalid."),
                             request.request_id);
            else if (update.changed)
                emit videoChanged();
            return;
        }
        case activity::RequestKind::PublishAudio: {
            if (!request.payload || m_navigation.isEmpty())
                return;
            const auto state =
                QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(*request.payload)));
            const auto update = state.isObject() ? m_presentation.updateLocalAudio(state.object())
                                                 : ActivityPresentation::AudioUpdate{};
            if (!update.valid) {
                publishError(QStringLiteral("invalid_audio"),
                             tr("The activity controls are invalid."),
                             request.request_id);
            } else if (update.changed) {
                if (!update.requestId.isEmpty() || m_presentation.audioSource().volume)
                    synchronizeLocalVolume(update.requestId);
                emit audioChanged();
            }
            return;
        }
        case activity::RequestKind::PublishPresentation: {
            if (!request.payload || m_navigation.isEmpty())
                return;
            const auto descriptor =
                QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(*request.payload)));
            const auto update = descriptor.isObject() ? m_presentation.updatePresentation(descriptor.object())
                                                      : ActivityPresentation::PresentationUpdate{};
            if (!update.valid) {
                publishError(QStringLiteral("invalid_presentation"),
                             tr("The activity controls are invalid."),
                             request.request_id);
                return;
            }
            if (!m_presentation.hasLocalAudio())
                synchronizeLocalVolume(update.volumeRequestId);
            if (update.presentationChanged)
                emit presentationChanged();
            if (update.videoChanged)
                emit videoChanged();
            if (update.audioChanged)
                emit audioChanged();
            return;
        }
        case activity::RequestKind::ReadSettings:
        case activity::RequestKind::WriteSettings: {
            const auto appId = text(m_service->launch()->app_id);
            if (request.kind == activity::RequestKind::WriteSettings) {
                if (!request.payload)
                    return publishError(QStringLiteral("invalid_settings"),
                                        tr("The activity settings are invalid."),
                                        request.request_id);
                const auto document =
                    QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(*request.payload)));
                if (!document.isObject())
                    return publishError(QStringLiteral("invalid_settings"),
                                        tr("The activity settings are invalid."),
                                        request.request_id);
                const auto saved = activity_settings_store::save(appId, document.object());
                if (!saved)
                    return publishError(text(saved.error()),
                                        tr("The activity settings could not be saved."),
                                        request.request_id);
            }
            const auto settings = activity_settings_store::load(appId);
            if (!settings)
                return publishError(text(settings.error()),
                                    tr("The activity settings could not be loaded."),
                                    request.request_id);
            auto message = hostMessage(QStringLiteral("settings"));
            message.insert(QStringLiteral("requestId"), text(request.request_id));
            message.insert(QStringLiteral("settings"), *settings);
            publishMessage(message);
            return;
        }
        case activity::RequestKind::SendCommand: {
            if (!request.payload)
                return;
            if (!m_call->connected())
                return publishError(QStringLiteral("voice_reconnecting"),
                                    tr("The voice channel is reconnecting."),
                                    request.request_id);
            const auto sent = m_service->send_command(generation, request.request_id, *request.payload);
            if (!sent)
                publishError(text(sent.error()), tr("The activity command could not be sent."), request.request_id);
            return;
        }
        case activity::RequestKind::OpenAuthorization: {
            if (!request.payload)
                return publishError(QStringLiteral("not_ready"),
                                    tr("Open the activity before signing in."),
                                    request.request_id);
            const auto descriptor =
                QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(*request.payload))).object();
            return m_pageRequests->openAuthorization(generation, request.request_id, descriptor);
        }
        case activity::RequestKind::RuntimeRequest: {
            if (!request.payload || m_navigation.isEmpty())
                return publishError(QStringLiteral("not_ready"), tr("The activity is connecting."), request.request_id);
            const auto call =
                QJsonDocument::fromJson(QByteArray::fromStdString(driscord::api::write(*request.payload))).object();
            if (call.value(QStringLiteral("params")).toObject().contains(QStringLiteral("callbackUrl")))
                return publishError(QStringLiteral("runtime_invalid_request"),
                                    tr("Callback URLs are supplied only by the private authorization browser."),
                                    request.request_id);
            return m_pageRequests->requestRuntime(text(request.request_id),
                                                  call,
                                                  ActivityPageRequests::RuntimeReply::Request);
        }
    }
    LOG_ERROR() << "Activity: unknown SDK request " << static_cast<int>(request.kind);
}

void ActivitySession::replaceAvailability(const std::vector<handlers::ActivityUpdateFrame>& entries) {
    m_service->replace_availability(entries);
}

void ActivitySession::updateAvailability(const handlers::ActivityUpdateFrame& entry) {
    m_service->update_availability(entry);
}

void ActivitySession::updatePreviewSource() {
    QString source;
    if (m_bridge && joined() && m_call) {
        const auto* summary = mediaSummary();
        if (summary && summary->activity_id == m_service->launch()->activity_id && summary->preview &&
            summary->preview->video.value_or(false))
            source = text(summary->activity_id);
    }
    if (source == m_previewSource)
        return;
    m_previewSource = source;
    m_previewRequested = false;
    if (m_call)
        m_call->setActivityPreviewSource(this, source);
    emit previewRequestedChanged();
}

bool ActivitySession::previewRequested() const {
    return m_previewRequested && !m_previewSource.isEmpty() && connected();
}

void ActivitySession::forgetVideoFrames(ActivityBridge* bridge, const QString& navigation) {
    if (m_call && bridge == m_bridge && bridgeCurrent(m_bridgeGeneration) && navigation == m_navigation)
        m_call->forgetActivityVideo(activityId());
}

void ActivitySession::submitVideoFrame(ActivityBridge* bridge,
                                       const QString& navigation,
                                       qint64 revision,
                                       const driscord::media::BgraVideoFrameView& frame) {
    using namespace driscord::media;
    if ((!previewRequested() && !videoSurfaceRequested() && !pictureInPicture()) || !m_call || !connected() ||
        bridge != m_bridge || !bridgeCurrent(m_bridgeGeneration) || navigation.isEmpty() ||
        navigation != m_navigation || revision != previewRevision())
        return;

    if (frame.data &&
        (!frame.keep_alive || frame.width <= 0 || frame.height <= 0 || frame.width > kActivityVideoMaxSide ||
         frame.height > kActivityVideoMaxSide || std::int64_t(frame.width) * frame.height > kActivityVideoMaxPixels ||
         frame.stride != frame.width * 4))
        return;

    m_call->submitActivityVideo(activityId(), frame);
}

int ActivitySession::previewInterval() const {
    return (1000 + driscord::media::kRemotePreviewMaxFps - 1) / driscord::media::kRemotePreviewMaxFps;
}
QString ActivitySession::previewNavigation() const { return m_navigation; }
qint64 ActivitySession::previewRevision() const { return m_service->snapshot() ? m_service->snapshot()->revision : 0; }

QString ActivitySession::previewScript() const {
    using namespace driscord::media;
    return activityPreviewCaptureSource(kRemotePreviewMaxWidth, kRemotePreviewMaxHeight, kRemotePreviewJpegQuality);
}

void ActivitySession::submitPreview(ActivityBridge* bridge,
                                    const QString& navigation,
                                    qint64 revision,
                                    const QString& image) {
    using namespace driscord::media;
    static const QString prefix = QStringLiteral("data:image/jpeg;base64,");
    if (!previewRequested() || !m_call || bridge != m_bridge || !bridgeCurrent(m_bridgeGeneration) ||
        navigation.isEmpty() || navigation != m_navigation || revision != previewRevision() ||
        !image.startsWith(prefix) ||
        image.size() > static_cast<qsizetype>(prefix.size() + (kRemotePreviewJpegMaxBytes + 2) / 3 * 4))
        return;
    const auto jpeg =
        QByteArray::fromBase64(image.sliced(prefix.size()).toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (jpeg.size() < 2 || jpeg.size() > static_cast<qsizetype>(kRemotePreviewJpegMaxBytes) ||
        static_cast<unsigned char>(jpeg[0]) != 0xff || static_cast<unsigned char>(jpeg[1]) != 0xd8)
        return;
    m_call->submitActivityPreview(text(m_service->launch()->activity_id), jpeg);
}
