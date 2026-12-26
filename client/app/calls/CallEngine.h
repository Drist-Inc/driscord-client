#pragma once
#include "calls/CallBackend.h"
#include <QMetaObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <memory>
#include <vector>

struct AppConfig;
class AudioEngine;
class LocalMedia;
class QQuickWindow;
class SignalingThread;
class ServerRoute;
class VideoSinks;

namespace driscord::call {
    class CallController;
    class DetachedPreviews;
} // namespace driscord::call

class CallEngine final : public CallBackend {
    Q_OBJECT
public:
    CallEngine(const AppConfig& config, QObject* parent = nullptr, std::shared_ptr<ServerRoute> route = {});
    ~CallEngine() override;

    [[nodiscard]] AudioEngine* audio() const;
    [[nodiscard]] VideoSinks* videoSinks() const;
    [[nodiscard]] LocalMedia* media() const;

    void watchRenderAdapter(QQuickWindow& window);
    void shutdown();

    [[nodiscard]] driscord::call::CallId
    join(handlers::ServerId server, handlers::ChannelId channel, handlers::User user) override;
    void leave(driscord::call::CallId call) override;
    void retryNow(driscord::call::CallId call) override;
    void networkChanged(driscord::call::CallId call) override;
    void routeChanged(driscord::call::CallId call, bool replaceTransports) override;
    void
    setPublishingPermissions(driscord::call::CallId call, bool speak, bool video, bool stream, bool reconnect) override;
    void provideToken(driscord::call::CallId call,
                      quint64 request,
                      const std::optional<handlers::LiveKitToken>& token) override;
    void setChannelMedia(driscord::call::CallId call, const handlers::ChannelMedia& media) override;
    void setWatching(driscord::call::CallId call, const QString& key, driscord::call::WatchChange change) override;
    void setStreamPreview(driscord::call::CallId call, uint64_t owner, const QString& key) override;
    void setActivityPreviewSources(driscord::call::CallId call, const QStringList& activities) override;
    void submitActivityPreview(driscord::call::CallId call, const QString& activity, const QByteArray& jpeg) override;
    void submitActivityVideo(driscord::call::CallId call,
                             const QString& activity,
                             const driscord::media::BgraVideoFrameView& frame) override;
    void forgetActivityVideo(driscord::call::CallId call, const QString& activity) override;
    void setRoomStreamPreview(std::optional<driscord::call::DetachedPreviewTarget> target) override;
    void setVideoPreview(uint64_t owner, std::optional<driscord::call::DetachedPreviewTarget> target) override;
    void setVideoSurface(driscord::call::CallId call, uint64_t owner, const QString& key) override;
    void setPeerVideoDisabled(driscord::call::CallId call, const QString& key, bool disabled) override;
    void stopRoomStreamPreview() override;
    void provideRoomPreviewToken(quint64 request, const std::optional<handlers::LiveKitToken>& token) override;
    void openStream(driscord::call::CallId call, const QString& key) override;
    void toggleFocus(driscord::call::CallId call, driscord::call::TileKind kind, const QString& key) override;
    void setViewport(driscord::call::CallId call, driscord::call::TileViewport viewport) override;
    void clearFocus(driscord::call::CallId call) override;
    void setRestoreStreamFocus(driscord::call::CallId call, bool enabled) override;
    void playSoundboard(std::vector<int16_t> samples, float volume) override;
    void setSoundboardVolume(float volume) override;
    void stopSoundboard() override;

    [[nodiscard]] float volume(const QString& key, driscord::media::Kind kind) const override;
    void setVolume(const QString& key, driscord::media::Kind kind, float volume) override;
    [[nodiscard]] bool muted(const QString& key, driscord::media::Kind kind) const override;
    void setMuted(const QString& key, driscord::media::Kind kind, bool muted) override;
    [[nodiscard]] driscord::media::ScreenStreamStats screenStats(const QString& key) const override;

private:
    struct RenderAdapterRelay;
    void schedulePeerSoundSave(const QString& key);
    void flushPeerSoundSaves();

    std::unique_ptr<VideoSinks> m_videoSinks;
    std::unique_ptr<SignalingThread> m_signalingThread;
    std::unique_ptr<driscord::call::CallController> m_controller;
    std::unique_ptr<driscord::call::DetachedPreviews> m_roomPreview;
    std::unique_ptr<AudioEngine> m_audio;
    std::unique_ptr<LocalMedia> m_media;
    std::shared_ptr<RenderAdapterRelay> m_renderRelay;
    std::vector<QMetaObject::Connection> m_renderConnections;
    driscord::call::CallId m_activityVideoCall = 0;
    QStringList m_activityVideoSources;
    QSet<QString> m_dirtyPeerSounds;
    QTimer m_peerSaveTimer{this};
};
