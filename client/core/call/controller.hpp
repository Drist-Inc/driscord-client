#pragma once

#include "api/gen/schemas.hpp"
#include "call/enums.hpp"
#include "call/media_callbacks.hpp"
#include "call/peer_sound.hpp"
#include "call/policy/adaptive_stream.hpp"
#include "call/room_events.hpp"
#include "call/state.hpp"
#include "media/livekit_client.hpp"
#include "media/types.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>

class MediaContext;

namespace driscord::call {

    class CallController {
    public:
        struct Callbacks {
            std::function<void(CallId, const Phase&, handlers::ServerId, handlers::ChannelId, std::optional<int64_t>)>
                on_state_changed{};
            std::function<void(CallId, ParticipantView)> on_participant_updated{};
            std::function<void(CallId, std::string)> on_participant_left{};
            std::function<void(CallId, std::string, driscord::call::WatchRejectReason)> on_watch_rejected{};
            std::function<void(CallId, std::string, bool)> on_peer_video_changed{};
            std::function<void(CallId, std::vector<std::string>)> on_speaking_changed{};
            std::function<void(CallId, CallStatsSnapshot)> on_stats_changed{};
            std::function<void(CallId, const Focus&)> on_focus_changed{};
            std::function<void(CallId, uint64_t, api::Freshness)> on_token_needed{};
            std::function<void(CallId, std::string, bool)> on_activity_preview_demand{};
            MediaCallbacks media{};
        };

        CallController(media::LiveKitPort::Factory factory,
                       Callbacks callbacks,
                       CallDelays delays = {},
                       CallJitter jitter = {},
                       RenderTap voice_audio_tap = {});
        ~CallController();

        CallController(const CallController&) = delete;
        CallController& operator=(const CallController&) = delete;

        void shutdown();

        [[nodiscard]] MediaContext& media() const;

        [[nodiscard]] CallId join(handlers::ServerId server, handlers::ChannelId channel, handlers::User self);
        void leave(CallId call);
        void retry_now(CallId call);
        void network_changed(CallId call);
        void route_changed(CallId call, bool replace_transports);
        void set_publishing_permissions(CallId call, bool speak, bool video, bool stream, bool reconnect);
        void provide_token(CallId call, uint64_t request, std::optional<handlers::LiveKitToken> token);
        void watch(CallId call, std::string key, WatchChange change);
        void set_channel_media(CallId call, handlers::ChannelMedia media);
        void set_stream_preview(CallId call, uint64_t owner, std::string key);
        void set_video_surface(CallId call, uint64_t owner, std::string key);
        void set_peer_video_disabled(CallId call, std::string key, bool disabled);
        void set_activity_preview_sources(CallId call, std::set<std::string> activities);
        void submit_activity_preview(CallId call, std::string activity, std::string jpeg);
        void submit_activity_video(CallId call, std::string activity, media::BgraVideoFrameView frame);
        void open_stream(CallId call, std::string key);
        void toggle_focus(CallId call, TileKind kind, std::string key);
        void clear_focus(CallId call);
        void set_restore_stream_focus(CallId call, bool enabled);
        void set_viewport(CallId call, TileViewport viewport);

        [[nodiscard]] PeerSound& peer_sound() const;
        [[nodiscard]] media::ScreenStreamStats screen_stats(const std::string& key) const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace driscord::call
