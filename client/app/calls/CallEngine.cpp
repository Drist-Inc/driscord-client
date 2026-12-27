#include "calls/CallEngine.h"
#include "utils/log.hpp"
#include <QDebug>
#include <QMetaObject>
#include <QQuickWindow>
#include <QRunnable>
#include <QSGRendererInterface>

#include "app/AppConfig.h"
#include "call/controller.hpp"
#include "call/detached_preview.hpp"
#include "calls/QtSignalingSocket.h"
#include "media/AudioEngine.h"
#include "media/LocalMedia.h"
#include "media/PreviewImages.h"
#include "media/VideoSinks.h"
#include "media/audio/controls.hpp"
#include "media/context.hpp"
#include "storage/AudioSettingsStore.h"
#include "storage/VideoSettingsStore.h"
#include <QVideoFrame>
#include <atomic>
#include <mutex>

namespace {
    using ConnectionId = driscord::media::Kind;
    using driscord::call::CallController;
    using driscord::call::CallId;

    void savePeerSound(const driscord::call::PeerSound& sound, const QString& key) {
        const auto participant = driscord::parse_participant_key(key.toStdString());
        if (!participant)
            return;
        if (const auto preferences = sound.preferences_of(*participant))
            audio_settings_store::savePeer(*participant, *preferences);
    }

    QString sinkId(ConnectionId kind, const std::string& key) {
        const auto id = QString::fromStdString(key);
        switch (kind) {
            case ConnectionId::Voice:
            case ConnectionId::Screen:
            case ConnectionId::Unknown:
                return id;
            case ConnectionId::Camera:
                return VideoSinks::cameraId(id);
        }
        LOG_ERROR() << "[call] frames of an unknown kind" << static_cast<int>(kind);
        return id;
    }

    template<class Face, class Handler>
    auto toFace(CallEngine* engine, const std::unique_ptr<Face>& face, Handler handler) {
        return [engine, &face, handler](auto... args) {
            QMetaObject::invokeMethod(
                engine,
                [&face, handler, ... args = std::move(args)]() mutable {
                    if (face)
                        (face.get()->*handler)(std::move(args)...);
                },
                Qt::QueuedConnection);
        };
    }

    template<class Handler>
    auto toFace(CallEngine* engine, Handler handler) {
        return [engine, handler](auto... args) {
            QMetaObject::invokeMethod(
                engine,
                [engine, handler, ... args = std::move(args)]() mutable { (engine->*handler)(std::move(args)...); },
                Qt::QueuedConnection);
        };
    }
} // namespace

struct CallEngine::RenderAdapterRelay {
    std::atomic<bool> active{true};
    std::mutex mutex;
    CallEngine* engine = nullptr;
};

CallEngine::CallEngine(const AppConfig& config, QObject* parent, std::shared_ptr<ServerRoute> route)
    : CallBackend(parent)
    , m_videoSinks(std::make_unique<VideoSinks>())
    , m_signalingThread(std::make_unique<SignalingThread>(std::move(route)))
    , m_renderRelay(std::make_shared<RenderAdapterRelay>()) {
    m_renderRelay->engine = this;
    auto* sinks = m_videoSinks.get();
    m_controller = std::make_unique<CallController>(
        [this, call = QtSignalingSocket::CallRoute{}](auto& runtime, auto callbacks) mutable {
            auto socket = std::make_shared<QtSignalingSocket>(*m_signalingThread, &call);
            return std::make_unique<driscord::media::LiveKitClient>(runtime,
                                                                    socket,
                                                                    std::move(callbacks),
                                                                    driscord::media::LiveKitClient::Mode::Call,
                                                                    socket->callProxy());
        },
        CallController::Callbacks{
            .on_state_changed = toFace(this, &CallBackend::stateChanged),
            .on_participant_updated = toFace(this, &CallBackend::participantUpdated),
            .on_participant_left = toFace(this, &CallBackend::participantLeft),
            .on_watch_rejected = toFace(this, &CallBackend::watchRejected),
            .on_peer_video_changed = toFace(this, &CallBackend::peerVideoChanged),
            .on_speaking_changed = toFace(this, &CallBackend::speakingChanged),
            .on_stats_changed = toFace(this, &CallBackend::statsChanged),
            .on_focus_changed = toFace(this, &CallBackend::focusChanged),
            .on_token_needed = toFace(this, &CallBackend::tokenNeeded),
            .on_activity_preview_demand =
                [this](CallId call, const std::string& activity, bool requested) {
                    QMetaObject::invokeMethod(
                        this,
                        [this, call, activity = QString::fromStdString(activity), requested] {
                            emit activityPreviewDemandChanged(call, activity, requested);
                        },
                        Qt::QueuedConnection);
                },
            .media = {
                .on_frame =
                    [sinks](ConnectionId kind, const std::string& key, const driscord::media::VideoFrameView& frame) {
                        sinks->show(sinkId(kind, key), frame);
                    },
                .on_frame_removed = [sinks](ConnectionId kind,
                                            const std::string& key) { sinks->show(sinkId(kind, key), QVideoFrame()); },
                .sharing =
                    {
                        .on_start_finished = toFace(this, m_media, &LocalMedia::finishSharingStart),
                        .on_targets_listed = toFace(this, m_media, &LocalMedia::onTargetsListed),
                        .on_thumbnail = toFace(this, m_media, &LocalMedia::onThumbnail),
                        .on_changed = toFace(this, m_media, &LocalMedia::onSharingChanged),
                    },
                .camera =
                    {
                        .on_start_finished = toFace(this, m_media, &LocalMedia::finishCameraStart),
                        .on_changed = toFace(this, m_media, &LocalMedia::onCameraChanged),
                        .on_failed = toFace(this, m_media, &LocalMedia::cameraFailed),
                        .on_device_chosen = toFace(this, m_media, &LocalMedia::onCameraDeviceChosen),
                    },
                .audio =
                    {
                        .on_settings_changed = toFace(this, m_audio, &AudioEngine::onSettingsChanged),
                        .on_devices_listed = toFace(this, m_audio, &AudioEngine::onDevicesListed),
                        .on_device_applied = toFace(this, m_audio, &AudioEngine::onDeviceApplied),
                        .on_refused_choice_changed = toFace(this, m_audio, &AudioEngine::onRefusedChoiceChanged),
                        .on_microphone_test_changed = toFace(this, m_audio, &AudioEngine::onMicrophoneTestChanged),
                        .on_own_voice_changed = toFace(this, m_audio, &AudioEngine::onOwnVoiceChanged),
                    },
                .decode_preview = preview_images::decode,
                .encode_snapshot = preview_images::encodeSnapshot,
            },
        });

    m_roomPreview = std::make_unique<driscord::call::DetachedPreviews>(
        m_controller->media().runtime(),
        driscord::call::DetachedPreview::Callbacks{
            .on_token_needed = toFace(this, &CallBackend::roomPreviewTokenNeeded),
            .on_frame =
                [sinks](ConnectionId kind, const std::string& key, const driscord::media::VideoFrameView& frame) {
                    sinks->show(sinkId(kind, key), frame);
                },
            .on_frame_removed = [sinks](ConnectionId kind,
                                        const std::string& key) { sinks->show(sinkId(kind, key), QVideoFrame()); },
            .decode_preview = preview_images::decode,
        },
        [this](auto& runtime, auto callbacks) {
            auto socket = std::make_shared<QtSignalingSocket>(*m_signalingThread);
            return std::make_unique<driscord::media::LiveKitClient>(runtime,
                                                                    socket,
                                                                    std::move(callbacks),
                                                                    driscord::media::LiveKitClient::Mode::PreviewOnly,
                                                                    socket->callProxy());
        });

    audio_settings_store::loadPeers(m_controller->peer_sound());
    auto& audio = m_controller->media().audio();
    audio.load(audio_settings_store::load());
    m_audio = std::make_unique<AudioEngine>(audio);
    QTimer::singleShot(0, this, [this] {
        if (m_controller)
            m_controller->media().audio().refresh_devices();
    });

    auto& sharing = m_controller->media().sharing();
    m_controller->media().set_video_bitrate_mode(video_settings_store::loadBitrateMode());
    sharing.set_default_fps(config.screenFps);
    m_controller->media().set_video_encoder(video_settings_store::loadVideoEncoder().toStdString());
    sharing.set_window_capture_method(video_settings_store::loadWindowCaptureMethod());
    m_controller->media().camera().load_device(video_settings_store::loadCameraDevice().toStdString());
    m_media = std::make_unique<LocalMedia>(m_controller->media(), sinks);
    m_peerSaveTimer.setSingleShot(true);
    m_peerSaveTimer.setInterval(250);
    connect(&m_peerSaveTimer, &QTimer::timeout, this, &CallEngine::flushPeerSoundSaves);
}

void CallEngine::playSoundboard(std::vector<int16_t> samples, float volume) {
    if (m_controller)
        m_controller->media().audio().play_soundboard(std::move(samples), volume);
}

void CallEngine::setSoundboardVolume(float volume) {
    if (m_controller)
        m_controller->media().audio().set_soundboard_volume(volume);
}

void CallEngine::stopSoundboard() {
    if (m_controller)
        m_controller->media().audio().stop_soundboard();
}

CallEngine::~CallEngine() { shutdown(); }

void CallEngine::watchRenderAdapter(QQuickWindow& window) {
    if (!m_controller || !m_renderRelay || !m_renderRelay->active.load(std::memory_order_acquire))
        return;
    const auto report = [relay = m_renderRelay, &window] {
        if (!relay->active.load(std::memory_order_acquire))
            return;
        auto* ri = window.rendererInterface();
        if (!ri || ri->graphicsApi() == QSGRendererInterface::Software)
            return;
        auto* rhi = static_cast<QRhi*>(ri->getResource(&window, QSGRendererInterface::RhiResource));
        const auto adapter = rhi != nullptr ? VideoSinks::renderAdapter(*rhi) : std::nullopt;
        if (!adapter || !relay->active.load(std::memory_order_acquire))
            return;
        QMetaObject::invokeMethod(
            &window,
            [relay, adapter = *adapter] {
                if (!relay->active.load(std::memory_order_acquire))
                    return;
                CallEngine* engine = nullptr;
                {
                    std::scoped_lock lock(relay->mutex);
                    engine = relay->engine;
                }
                if (engine && engine->m_controller)
                    engine->m_controller->media().set_render_adapter(adapter);
            },
            Qt::QueuedConnection);
    };
    m_renderConnections.push_back(
        connect(&window, &QQuickWindow::sceneGraphInitialized, &window, report, Qt::DirectConnection));
    if (window.rhi() != nullptr)
        window.scheduleRenderJob(QRunnable::create(report), QQuickWindow::BeforeSynchronizingStage);
}

void CallEngine::shutdown() {
    for (const auto& connection : m_renderConnections) disconnect(connection);
    m_renderConnections.clear();
    if (m_renderRelay) {
        m_renderRelay->active.store(false, std::memory_order_release);
        std::scoped_lock lock(m_renderRelay->mutex);
        m_renderRelay->engine = nullptr;
    }
    if (!m_controller)
        return;
    flushPeerSoundSaves();
    m_roomPreview.reset();
    m_media.reset();
    m_controller->shutdown();
    m_videoSinks->reset();
    m_audio.reset();
    m_controller.reset();
    m_signalingThread.reset();
}

CallId CallEngine::join(handlers::ServerId server, handlers::ChannelId channel, handlers::User user) {
    return m_controller ? m_controller->join(server, channel, std::move(user)) : 0;
}

void CallEngine::leave(CallId call) {
    if (call == m_activityVideoCall)
        setActivityPreviewSources(call, {});
    if (m_controller)
        m_controller->leave(call);
}

void CallEngine::retryNow(CallId call) {
    if (m_controller)
        m_controller->retry_now(call);
}

void CallEngine::networkChanged(CallId call) {
    if (m_controller)
        m_controller->network_changed(call);
}

void CallEngine::routeChanged(CallId call, bool replaceTransports) {
    if (m_controller)
        m_controller->route_changed(call, replaceTransports);
}

void CallEngine::setPublishingPermissions(CallId call, bool speak, bool video, bool stream, bool reconnect) {
    if (m_controller)
        m_controller->set_publishing_permissions(call, speak, video, stream, reconnect);
}

void CallEngine::provideToken(CallId call, quint64 request, const std::optional<handlers::LiveKitToken>& token) {
    if (!m_controller)
        return;
    m_controller->provide_token(call, request, token);
}

void CallEngine::setChannelMedia(CallId call, const handlers::ChannelMedia& media) {
    if (m_controller)
        m_controller->set_channel_media(call, media);
}

void CallEngine::setWatching(CallId call, const QString& key, driscord::call::WatchChange change) {
    if (m_controller)
        m_controller->watch(call, key.toStdString(), change);
}

void CallEngine::setStreamPreview(CallId call, uint64_t owner, const QString& key) {
    if (m_controller)
        m_controller->set_stream_preview(call, owner, key.toStdString());
}

void CallEngine::setActivityPreviewSources(CallId call, const QStringList& activities) {
    const auto previous = std::exchange(m_activityVideoSources, activities);
    const auto previousCall = std::exchange(m_activityVideoCall, call);
    std::set<std::string> sources;
    for (const auto& activity : activities) sources.insert(activity.toStdString());
    if (m_controller)
        m_controller->set_activity_preview_sources(call, std::move(sources));
    for (const auto& activity : previous)
        if (call != previousCall || !activities.contains(activity))
            m_videoSinks->clear(QStringLiteral("preview:activity:") + activity);
}

void CallEngine::submitActivityPreview(CallId call, const QString& activity, const QByteArray& jpeg) {
    if (m_controller)
        m_controller->submit_activity_preview(call, activity.toStdString(), jpeg.toStdString());
}

void CallEngine::submitActivityVideo(CallId call,
                                     const QString& activity,
                                     const driscord::media::BgraVideoFrameView& frame) {
    if (!m_controller || call != m_activityVideoCall || !m_activityVideoSources.contains(activity))
        return;

    if (!frame.data) {
        m_videoSinks->clear(QStringLiteral("preview:activity:") + activity);
        return;
    }
    const auto retained = frame;
    m_videoSinks->hold(QStringLiteral("preview:activity:") + activity, retained);
    m_controller->submit_activity_video(call, activity.toStdString(), retained);
}
void CallEngine::forgetActivityVideo(CallId call, const QString& activity) {
    if (call == m_activityVideoCall)
        m_videoSinks->forget(QStringLiteral("preview:activity:") + activity);
}

void CallEngine::setRoomStreamPreview(std::optional<driscord::call::DetachedPreviewTarget> target) {
    setVideoPreview(0, std::move(target));
}

void CallEngine::setVideoPreview(uint64_t owner, std::optional<driscord::call::DetachedPreviewTarget> target) {
    if (m_roomPreview)
        m_roomPreview->set_target(owner, std::move(target));
}

void CallEngine::setVideoSurface(CallId call, uint64_t owner, const QString& key) {
    if (m_controller)
        m_controller->set_video_surface(call, owner, key.toStdString());
}
void CallEngine::setPeerVideoDisabled(CallId call, const QString& key, bool disabled) {
    if (m_controller)
        m_controller->set_peer_video_disabled(call, key.toStdString(), disabled);
}

void CallEngine::stopRoomStreamPreview() {
    if (m_roomPreview)
        m_roomPreview->stop(0);
}

void CallEngine::provideRoomPreviewToken(quint64 request, const std::optional<handlers::LiveKitToken>& token) {
    if (m_roomPreview)
        m_roomPreview->provide_token(request, token);
}

void CallEngine::openStream(CallId call, const QString& key) {
    if (m_controller)
        m_controller->open_stream(call, key.toStdString());
}

void CallEngine::toggleFocus(CallId call, driscord::call::TileKind kind, const QString& key) {
    if (m_controller)
        m_controller->toggle_focus(call, kind, key.toStdString());
}

void CallEngine::setViewport(CallId call, driscord::call::TileViewport viewport) {
    if (m_controller)
        m_controller->set_viewport(call, std::move(viewport));
}

void CallEngine::clearFocus(CallId call) {
    if (m_controller)
        m_controller->clear_focus(call);
}

void CallEngine::setRestoreStreamFocus(CallId call, bool enabled) {
    if (m_controller)
        m_controller->set_restore_stream_focus(call, enabled);
}

float CallEngine::volume(const QString& key, ConnectionId kind) const {
    return m_controller ? m_controller->peer_sound().volume(key.toStdString(), kind) : 1.0F;
}

void CallEngine::schedulePeerSoundSave(const QString& key) {
    m_dirtyPeerSounds.insert(key);
    m_peerSaveTimer.start();
}

void CallEngine::flushPeerSoundSaves() {
    m_peerSaveTimer.stop();
    if (!m_controller || m_dirtyPeerSounds.isEmpty()) {
        m_dirtyPeerSounds.clear();
        return;
    }
    const auto dirty = std::exchange(m_dirtyPeerSounds, {});
    for (const auto& key : dirty) savePeerSound(m_controller->peer_sound(), key);
}

void CallEngine::setVolume(const QString& key, ConnectionId kind, float volume) {
    if (m_controller) {
        m_controller->peer_sound().set_volume(key.toStdString(), kind, volume);
        schedulePeerSoundSave(key);
    }
}

bool CallEngine::muted(const QString& key, ConnectionId kind) const {
    return m_controller && m_controller->peer_sound().muted(key.toStdString(), kind);
}

void CallEngine::setMuted(const QString& key, ConnectionId kind, bool muted) {
    if (m_controller) {
        m_controller->peer_sound().set_muted(key.toStdString(), kind, muted);
        schedulePeerSoundSave(key);
    }
}

driscord::media::ScreenStreamStats CallEngine::screenStats(const QString& key) const {
    return m_controller ? m_controller->screen_stats(key.toStdString()) : driscord::media::ScreenStreamStats{};
}

AudioEngine* CallEngine::audio() const { return m_audio.get(); }

VideoSinks* CallEngine::videoSinks() const { return m_videoSinks.get(); }

LocalMedia* CallEngine::media() const { return m_media.get(); }
