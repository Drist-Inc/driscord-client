#pragma once
#include "call/peer_sound.hpp"

#include "calls/CallBackend.h"
#include <QHash>
#include <QList>
#include <QMetaEnum>
#include <QMetaObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace test_support {

    class FakeCallBackend final : public CallBackend {
    public:
        using CallId = driscord::call::CallId;
        using ConnectionId = driscord::media::Kind;

        explicit FakeCallBackend(QObject* parent = nullptr)
            : CallBackend(parent) {
            connect(this, &CallBackend::roomPreviewTokenNeeded, this, [this](auto request, const auto& target) {
                const auto source = previewSource(target);
                if (previewLeased(source))
                    m_previewRequests.insert_or_assign(request, source);
            });
        }

        struct Join {
            handlers::ServerId serverId;
            handlers::ChannelId channelId;
            handlers::User user;
        };

        QStringList log;
        QStringList mediaLog;
        std::optional<handlers::LiveKitToken> access;
        std::optional<driscord::call::DetachedPreviewTarget> roomPreviewTarget;
        QHash<quint64, driscord::call::DetachedPreviewTarget> videoPreviews;
        std::optional<handlers::LiveKitToken> roomPreviewAccess;
        uint64_t roomPreviewRequest = 0;
        QString activityPreviewSource;
        QStringList activityPreviewSources;
        QByteArray activityPreviewFrame;
        QString activityPreviewFrameSource;
        QList<Join> joins;
        driscord::media::ScreenStreamStats screenStatsValue;
        mutable QStringList screenStatsAsked;
        std::vector<int16_t> soundboardSamples;
        float soundboardVolume = 0;
        int soundboardPlays = 0;
        int soundboardStops = 0;
        void playSoundboard(std::vector<int16_t> samples, float volume) override {
            soundboardSamples = std::move(samples);
            soundboardVolume = volume;
            ++soundboardPlays;
        }
        void setSoundboardVolume(float volume) override { soundboardVolume = volume; }
        void stopSoundboard() override {
            ++soundboardStops;
            soundboardSamples.clear();
        }

        CallId join(handlers::ServerId server, handlers::ChannelId channel, handlers::User user) override {
            if (m_active && !m_ended.contains(*m_active))
                finish(*m_active, driscord::call::EndReason::Left);
            const CallId call = ++m_lastCall;
            m_active = call;
            m_places.insert(call, {server, channel});
            joins.append({server, channel, std::move(user)});
            log << QStringLiteral("join:%1:%2").arg(QString::number(call), QString::number(channel.value));
            simulateState(call, driscord::call::Connecting{});
            return call;
        }
        void leave(CallId call) override {
            log << QStringLiteral("leave:%1").arg(QString::number(call));
            if (!m_ended.contains(call))
                finish(call, driscord::call::EndReason::Left);
        }
        void retryNow(CallId call) override { log << QStringLiteral("retryNow:%1").arg(QString::number(call)); }
        void networkChanged(CallId call) override {
            log << QStringLiteral("networkChanged:%1").arg(QString::number(call));
        }
        void routeChanged(CallId call, bool replaceTransports) override {
            log << (replaceTransports ? QStringLiteral("proxyChanged:%1") : QStringLiteral("routeChanged:%1"))
                       .arg(QString::number(call));
        }
        struct Permissions {
            CallId call;
            bool speak;
            bool video;
            bool stream;
            bool reconnect;
        };
        QList<Permissions> publishingPermissions;
        void setPublishingPermissions(CallId call, bool speak, bool video, bool stream, bool reconnect) override {
            publishingPermissions.append({call, speak, video, stream, reconnect});
        }
        void provideToken(CallId call, quint64 request, const std::optional<handlers::LiveKitToken>& token) override {
            access = token;
            log << QStringLiteral("token:%1:%2:%3")
                       .arg(QString::number(call),
                            QString::number(request),
                            token ? QString::fromStdString(token->token) : QStringLiteral("none"));
        }
        void setChannelMedia(CallId call, const handlers::ChannelMedia& media) override {
            mediaLog << QStringLiteral("media:%1:%2:%3:%4:%5:%6")
                            .arg(call)
                            .arg(media.voice_bitrate)
                            .arg(media.stream_audio_bitrate)
                            .arg(media.stream_max_bitrate.value_or(0))
                            .arg(media.stream_max_height.value_or(0))
                            .arg(media.stream_max_fps.value_or(0));
        }
        void setWatching(CallId call, const QString& key, driscord::call::WatchChange change) override {
            const char* name = "Unknown";
            switch (change) {
                case driscord::call::WatchChange::Switch:
                    name = "Switch";
                    break;
                case driscord::call::WatchChange::Add:
                    name = "Add";
                    break;
                case driscord::call::WatchChange::Leave:
                    name = "Leave";
                    break;
                case driscord::call::WatchChange::Pin:
                    name = "Pin";
                    break;
                case driscord::call::WatchChange::Unpin:
                    name = "Unpin";
                    break;
            }
            log << QStringLiteral("watch:%1:%2:%3").arg(QString::number(call), key, QLatin1String(name));
        }
        void setStreamPreview(CallId call, uint64_t owner, const QString& key) override {
            log << QStringLiteral("preview:%1:%2:%3").arg(QString::number(call), QString::number(owner), key);
        }
        void setPeerVideoDisabled(CallId call, const QString& key, bool disabled) override {
            log << QStringLiteral("peerVideo:%1:%2:%3").arg(call).arg(key).arg(disabled);
            send(&CallBackend::peerVideoChanged, call, key.toStdString(), disabled);
        }
        void setActivityPreviewSources(CallId, const QStringList& activities) override {
            activityPreviewSources = activities;
            activityPreviewSource = activities.isEmpty() ? QString{} : activities.front();
        }
        void submitActivityPreview(CallId, const QString& activity, const QByteArray& jpeg) override {
            activityPreviewFrameSource = activity;
            activityPreviewFrame = jpeg;
        }
        void submitActivityVideo(CallId,
                                 const QString& activity,
                                 const driscord::media::BgraVideoFrameView& frame) override {
            activityPreviewFrameSource = activity;
            activityRawFrame = frame;
        }
        driscord::media::BgraVideoFrameView activityRawFrame;
        void setRoomStreamPreview(std::optional<driscord::call::DetachedPreviewTarget> target) override {
            roomPreviewTarget = std::move(target);
            forgetReleasedPreviewRequests();
            log << QStringLiteral("roomPreview:%1")
                       .arg(roomPreviewTarget ? QString::fromStdString(roomPreviewTarget->peer.value) : QString());
        }
        void setVideoPreview(uint64_t owner, std::optional<driscord::call::DetachedPreviewTarget> target) override {
            if (target)
                videoPreviews.insert(owner, std::move(*target));
            else
                videoPreviews.remove(owner);
            forgetReleasedPreviewRequests();
        }
        void provideRoomPreviewToken(quint64 request, const std::optional<handlers::LiveKitToken>& token) override {
            const auto found = m_previewRequests.find(request);
            if (found == m_previewRequests.end() || !previewLeased(found->second))
                return;
            m_previewRequests.erase(found);
            roomPreviewRequest = request;
            roomPreviewAccess = token;
        }
        void stopRoomStreamPreview() override {
            roomPreviewTarget.reset();
            roomPreviewAccess.reset();
            forgetReleasedPreviewRequests();
            ++roomPreviewStops;
        }
        int roomPreviewStops = 0;
        void openStream(CallId call, const QString& key) override {
            log << QStringLiteral("openStream:%1:%2").arg(QString::number(call), key);
        }
        void toggleFocus(CallId call, driscord::call::TileKind kind, const QString& key) override {
            const char* name = "Unknown";
            switch (kind) {
                case driscord::call::TileKind::Participant:
                    name = "Participant";
                    break;
                case driscord::call::TileKind::Stream:
                    name = "Stream";
                    break;
            }
            log << QStringLiteral("focus:%1:%2:%3").arg(QString::number(call), QLatin1String(name), key);
        }
        void setViewport(CallId, driscord::call::TileViewport viewport) override {
            viewports.push_back(std::move(viewport));
        }
        std::vector<driscord::call::TileViewport> viewports;
        void clearFocus(CallId call) override { log << QStringLiteral("unfocus:%1").arg(QString::number(call)); }
        void setRestoreStreamFocus(CallId call, bool enabled) override {
            log << QStringLiteral("restoreStreamFocus:%1:%2").arg(QString::number(call), QString::number(enabled));
        }

        float volume(const QString& key, ConnectionId kind) const override {
            return m_sound.volume(key.toStdString(), kind);
        }
        void setVolume(const QString& key, ConnectionId kind, float volume) override {
            m_sound.set_volume(key.toStdString(), kind, volume);
        }
        bool muted(const QString& key, ConnectionId kind) const override {
            return m_sound.muted(key.toStdString(), kind);
        }
        void setMuted(const QString& key, ConnectionId kind, bool muted) override {
            m_sound.set_muted(key.toStdString(), kind, muted);
        }
        driscord::media::ScreenStreamStats screenStats(const QString& key) const override {
            screenStatsAsked << key;
            return screenStatsValue;
        }

        template<typename Handler, typename... Args>
        void send(Handler handler, Args... args) {
            QMetaObject::invokeMethod(
                this,
                [this, handler, ... args = std::move(args)]() mutable { (this->*handler)(std::move(args)...); },
                Qt::QueuedConnection);
        }

        void
        simulateState(CallId call, driscord::call::Phase phase, std::optional<int64_t> roomStartedAtMs = std::nullopt) {
            const auto place = m_places.value(call);
            send(&CallBackend::stateChanged, call, std::move(phase), place.first, place.second, roomStartedAtMs);
        }
        void simulateConnected(CallId call, std::optional<int64_t> roomStartedAtMs = std::nullopt) {
            simulateState(call, driscord::call::Connected{}, roomStartedAtMs);
        }
        void simulateEnded(CallId call, driscord::call::EndReason why) { finish(call, why); }

        void simulateRow(CallId call, driscord::call::ParticipantView row) {
            if (row.peer_id.empty())
                row.peer_id = row.key;
            send(&CallBackend::participantUpdated, call, std::move(row));
        }
        void simulatePeer(CallId call,
                          const std::string& key,
                          const std::string& username = {},
                          int64_t userId = 0,
                          handlers::VoiceMode voice = handlers::VoiceMode::Active,
                          driscord::call::Stream stream = driscord::call::Stream::Off,
                          bool camera = false) {
            simulateRow(call,
                        driscord::call::ParticipantView{
                            .key = key,
                            .user =
                                handlers::User{
                                    .id = userId > 0 ? std::optional(handlers::UserId{userId}) : std::nullopt,
                                    .username = handlers::Username{username},
                                },
                            .voice = voice,
                            .stream = stream,
                            .camera = camera,
                            .self = false,
                        });
        }
        void simulateSelf(CallId call,
                          const std::string& key = "u:42",
                          handlers::VoiceMode voice = handlers::VoiceMode::Active,
                          driscord::call::Stream stream = driscord::call::Stream::Off,
                          bool camera = false) {
            simulateRow(call,
                        driscord::call::ParticipantView{
                            .key = key,
                            .user = handlers::User{.id = handlers::UserId{42}, .username = handlers::Username{"alice"}},
                            .voice = voice,
                            .stream = stream,
                            .camera = camera,
                            .self = true,
                        });
        }
        void simulateLeft(CallId call, const std::string& key) { send(&CallBackend::participantLeft, call, key); }
        void simulateWatchRejected(CallId call, const std::string& key, driscord::call::WatchRejectReason reason) {
            send(&CallBackend::watchRejected, call, key, reason);
        }
        void simulateFocus(CallId call, driscord::call::Focus focus) {
            send(&CallBackend::focusChanged, call, std::move(focus));
        }
        void simulateSpeaking(CallId call, std::vector<std::string> keys) {
            send(&CallBackend::speakingChanged, call, std::move(keys));
        }
        void simulateStats(CallId call, driscord::call::CallStatsSnapshot stats) {
            send(&CallBackend::statsChanged, call, std::move(stats));
        }
        void simulateTokenNeeded(CallId call, uint64_t request, driscord::api::Freshness freshness) {
            send(&CallBackend::tokenNeeded, call, request, freshness);
        }

    private:
        using PreviewSource = std::tuple<int64_t, int64_t, int64_t, std::string, std::string, int64_t, int, int>;

        static PreviewSource previewSource(const driscord::call::DetachedPreviewTarget& target) {
            return {target.server.value,
                    target.channel.value,
                    target.user.value,
                    target.peer.value,
                    target.activity,
                    target.space_channel_id,
                    target.space_room_id,
                    target.space_floor};
        }

        bool previewLeased(const PreviewSource& source) const {
            if (roomPreviewTarget && previewSource(*roomPreviewTarget) == source)
                return true;
            for (const auto& target : videoPreviews)
                if (previewSource(target) == source)
                    return true;
            return false;
        }

        void forgetReleasedPreviewRequests() {
            std::erase_if(m_previewRequests, [this](const auto& entry) { return !previewLeased(entry.second); });
        }

        void finish(CallId call, driscord::call::EndReason why) {
            m_ended.insert(call);
            simulateState(call, driscord::call::Ended{.why = why});
        }

        CallId m_lastCall = 0;
        std::optional<CallId> m_active;
        QSet<CallId> m_ended;
        QHash<CallId, std::pair<handlers::ServerId, handlers::ChannelId>> m_places;
        std::map<uint64_t, PreviewSource> m_previewRequests;
        driscord::call::PeerSound m_sound;
    };

} // namespace test_support
