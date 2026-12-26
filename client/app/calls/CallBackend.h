#pragma once
#include "api/gen/schemas.hpp"
#include "api/retry.hpp"
#include "call/enums.hpp"
#include "call/media_callbacks.hpp"
#include "call/room_events.hpp"
#include "call/state.hpp"
#include "call/viewport.hpp"
#include "media/stats.hpp"
#include "media/types.hpp"
#include <QByteArray>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>
#include <optional>

class CallBackend : public QObject {
    Q_OBJECT
public:
    explicit CallBackend(QObject* parent = nullptr);

    [[nodiscard]] virtual driscord::call::CallId
    join(handlers::ServerId server, handlers::ChannelId channel, handlers::User user) = 0;
    [[nodiscard]] driscord::call::CallId joinPrivate(handlers::User user);
    virtual void leave(driscord::call::CallId call) = 0;
    virtual void retryNow(driscord::call::CallId call) = 0;
    virtual void networkChanged(driscord::call::CallId call) = 0;
    virtual void routeChanged(driscord::call::CallId call, bool replaceTransports) = 0;
    virtual void
    setPublishingPermissions(driscord::call::CallId call, bool speak, bool video, bool stream, bool reconnect) = 0;
    virtual void
    provideToken(driscord::call::CallId call, quint64 request, const std::optional<handlers::LiveKitToken>& token) = 0;
    virtual void setChannelMedia(driscord::call::CallId call, const handlers::ChannelMedia& media) = 0;
    virtual void setWatching(driscord::call::CallId call, const QString& key, driscord::call::WatchChange change) = 0;
    virtual void setStreamPreview(driscord::call::CallId call, uint64_t owner, const QString& key) = 0;
    virtual void setActivityPreviewSources(driscord::call::CallId call, const QStringList& activities) = 0;
    virtual void
    submitActivityPreview(driscord::call::CallId call, const QString& activity, const QByteArray& jpeg) = 0;
    virtual void submitActivityVideo(driscord::call::CallId call,
                                     const QString& activity,
                                     const driscord::media::BgraVideoFrameView& frame);
    virtual void forgetActivityVideo(driscord::call::CallId call, const QString& activity);
    virtual void setRoomStreamPreview(std::optional<driscord::call::DetachedPreviewTarget> target) = 0;
    virtual void setVideoPreview(uint64_t owner, std::optional<driscord::call::DetachedPreviewTarget> target);
    virtual void setVideoSurface(driscord::call::CallId call, uint64_t owner, const QString& key);
    virtual void setPeerVideoDisabled(driscord::call::CallId call, const QString& key, bool disabled) = 0;
    virtual void stopRoomStreamPreview() = 0;
    virtual void provideRoomPreviewToken(quint64 request, const std::optional<handlers::LiveKitToken>& token) = 0;
    virtual void openStream(driscord::call::CallId call, const QString& key) = 0;
    virtual void toggleFocus(driscord::call::CallId call, driscord::call::TileKind kind, const QString& key) = 0;
    virtual void setViewport(driscord::call::CallId call, driscord::call::TileViewport viewport) = 0;
    virtual void clearFocus(driscord::call::CallId call) = 0;
    virtual void setRestoreStreamFocus(driscord::call::CallId call, bool enabled) = 0;
    virtual void playSoundboard(std::vector<int16_t> samples, float volume);
    virtual void setSoundboardVolume(float volume);
    virtual void stopSoundboard();

    [[nodiscard]] virtual float volume(const QString& key, driscord::media::Kind kind) const = 0;
    virtual void setVolume(const QString& key, driscord::media::Kind kind, float volume) = 0;
    [[nodiscard]] virtual bool muted(const QString& key, driscord::media::Kind kind) const = 0;
    virtual void setMuted(const QString& key, driscord::media::Kind kind, bool muted) = 0;
    [[nodiscard]] virtual driscord::media::ScreenStreamStats screenStats(const QString& key) const = 0;

signals:
    void stateChanged(driscord::call::CallId call,
                      const driscord::call::Phase& phase,
                      handlers::ServerId server,
                      handlers::ChannelId channel,
                      std::optional<int64_t> startedAt);
    void participantUpdated(driscord::call::CallId call, driscord::call::ParticipantView participant);
    void participantLeft(driscord::call::CallId call, std::string key);
    void watchRejected(driscord::call::CallId call, std::string key, driscord::call::WatchRejectReason reason);
    void peerVideoChanged(driscord::call::CallId call, std::string key, bool disabled);
    void speakingChanged(driscord::call::CallId call, std::vector<std::string> keys);
    void statsChanged(driscord::call::CallId call, driscord::call::CallStatsSnapshot stats);
    void focusChanged(driscord::call::CallId call, const driscord::call::Focus& focus);
    void tokenNeeded(driscord::call::CallId call, uint64_t request, driscord::api::Freshness freshness);
    void roomPreviewTokenNeeded(uint64_t request, driscord::call::DetachedPreviewTarget target);
    void activityPreviewDemandChanged(driscord::call::CallId call, const QString& activity, bool requested);
};
