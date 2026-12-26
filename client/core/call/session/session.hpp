#pragma once

#include "call/enums.hpp"
#include "call/media_callbacks.hpp"
#include "call/policy/adaptive_stream.hpp"
#include "call/room_events.hpp"
#include "config.hpp"
#include "media/context.hpp"
#include "media/livekit_client.hpp"
#include "utils/delayed_worker.hpp"
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>

namespace driscord::call {
    class PeerSound;

    class Session {
    public:
        using RenderTap = call::RenderTap;
        using MediaFactory = media::LiveKitPort::Factory;
        struct Callbacks {
            std::function<void(uint64_t attempt, std::optional<int64_t> room_elapsed_ms)> on_connected;
            std::function<void(uint64_t attempt, std::optional<int> http_status)> on_disconnected;
            std::function<void(uint64_t attempt, livekit::LeaveRequest)> on_leave;
            std::function<void(ParticipantView)> on_participant_updated;
            std::function<void(std::string)> on_participant_left;
            std::function<void(std::string, WatchRejectReason)> on_watch_rejected;
            std::function<void(std::string, bool)> on_peer_video_changed;
            std::function<void(std::vector<std::string>)> on_speaking_changed;
            std::function<void(media::NotificationSound)> on_notification;
            MediaCallbacks media;
        };

        Session(utils::DelayedWorker& worker,
                Callbacks callbacks,
                RenderTap audio_tap,
                MediaFactory factory,
                std::chrono::milliseconds standby_ready_timeout = client_config::kResumeAttemptTimeout);
        ~Session();
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;
        [[nodiscard]] MediaContext& media() const;
        [[nodiscard]] uint64_t connect(const handlers::LiveKitToken& access, handlers::User self);
        [[nodiscard]] uint64_t migrate(const handlers::LiveKitToken& access, handlers::User self);
        void set_viewport(TileViewport viewport);
        void set_focus(Focus focus);
        void resume();
        void drop_transport();
        void disconnect();
        [[nodiscard]] bool connected() const;
        [[nodiscard]] std::string self_key() const;
        void watch(const std::string& key, WatchChange change);
        void set_channel_media(handlers::ChannelMedia media);
        void set_stream_preview(uint64_t owner, const std::string& key);
        void set_video_surface(uint64_t owner, const std::string& key);
        void set_peer_video_disabled(const std::string& key, bool disabled);
        void set_activity_preview_sources(std::set<std::string> activities);
        void submit_activity_preview(std::string activity, std::string jpeg);
        void submit_activity_video(const std::string& activity, const media::BgraVideoFrameView& frame);
        [[nodiscard]] PeerSound& peer_sound() const;
        void get_stats(std::function<void(media::VoiceCallStats)> callback);
        [[nodiscard]] media::ScreenStreamStats screen_stats(const std::string& key) const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace driscord::call
