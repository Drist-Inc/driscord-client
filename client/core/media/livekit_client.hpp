#pragma once

#include "api/gen/schemas.hpp"
#include "media/call_proxy.hpp"
#include "media/enums.hpp"
#include "media/runtime.hpp"
#include "media/stats.hpp"
#include "media/types.hpp"
#include "signaling/signal_client.hpp"
#include "utils/metrics.hpp"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::media {

    class ScreenCapture;
    class CameraCapture;
    namespace detail {
        struct LiveKitClientTestAccess;
    }

    enum class PublicationProfile
    {
        Standard,
        ScreenPreview
    };

    struct LiveKitTrack {
        std::string participant_sid;
        std::string identity;
        livekit::TrackInfo info;
    };

    // Represents a single LiveKit room connection.
    // disconnect() is terminal: commands posted after disconnect() are ignored
    // (except take_stats(), which replies with empty Stats).
    // All native audio/video tap deliveries (on_audio, on_video) complete before
    // ~LiveKitPort() returns. Implementations must not be destroyed on their own
    // worker thread.
    class LiveKitPort {
    public:
        struct FrameSize {
            int encoded_width = 0;
            int encoded_height = 0;
            int width = 0;
            int height = 0;
            utils::MetricsClock::time_point at;
        };
        struct Stats {
            SessionStats publisher;
            SessionStats subscriber;
            std::map<std::string, LiveKitTrack> received;
            std::map<std::string, FrameSize> frames;
            std::map<std::string, livekit::TrackSource> published;
            std::optional<utils::MetricsClock::time_point> collected_at;
            std::string voice_server_region;
            std::string connection_server_name;
            std::string connection_region;
            int connection_server_index = 0;
        };
        struct Callbacks {
            std::function<void(const livekit::JoinResponse&)> on_joined;
            std::function<void()> on_ready;
            std::function<void()> on_resumed;
            std::function<void(const livekit::ParticipantUpdate&)> on_participants;
            std::function<void(std::optional<int> http_status)> on_closed;
            std::function<void(std::string)> on_token_refreshed;
            std::function<void(const livekit::LeaveRequest&)> on_leave;
            std::function<void(const livekit::ConnectionQualityUpdate&)> on_quality;
            std::function<void(const LiveKitTrack&)> on_track_removed;
            std::function<void(const LiveKitTrack&, bool paused)> on_stream_paused;
            std::function<void(const LiveKitTrack&)> on_subscription_failed;
            std::function<void(MediaConnectionState)> on_connection_state;
            std::function<void(const livekit::TrackInfo&)> on_published;
            std::function<void(livekit::TrackSource)> on_publish_failed;
            std::function<void(const std::string& message)> on_error;
            std::function<void(bool enabled)> on_preview_demand;
            std::function<void()> on_preview_snapshot_requested;
            std::function<
                void(const std::string& identity, const std::string& participant_sid, const std::string& jpeg)>
                on_preview_frame;
            std::function<void(const std::string& activity, bool enabled)> on_activity_preview_demand;
            std::function<void(const std::string& identity,
                               const std::string& participant_sid,
                               const std::string& activity,
                               const std::string& jpeg)>
                on_activity_preview_frame;
            std::function<void(const LiveKitTrack&, VideoFrameView)> on_video;
            std::function<void(const LiveKitTrack&, DecodedAudioFrameView)> on_audio;
            std::function<void()> on_hybrid_tile_fallback;
            uint64_t attempt = 0;
        };

        using Factory = std::function<std::unique_ptr<LiveKitPort>(WebRtcRuntime&, Callbacks)>;
        virtual ~LiveKitPort() = default;
        virtual void connect(std::string url, std::string token) = 0;
        virtual void disconnect() = 0;
        virtual void set_auxiliary_mode() {}
        // Standby decodes without playout. Activation waits for the current mixer
        // block before the caller drains the old session. Call off the audio thread.
        enum class Playback
        {
            Active,
            Standby,
            StandbyIPv4,
            StandbyFullIce
        };
        virtual void set_playback(Playback) {}
        [[nodiscard]] virtual Playback standby_playback() const { return Playback::StandbyFullIce; }
        [[nodiscard]] virtual bool ready_for_handoff(const std::set<livekit::TrackSource>& required) const = 0;
        [[nodiscard]] virtual bool has_pending_screen_switch(std::string_view) const { return false; }
        virtual void resume() = 0;
        virtual void publish_microphone() = 0;
        virtual void publish_screen(const ScreenCapture& capture, VideoCodec codec) = 0;
        virtual void publish_camera(const CameraCapture& capture,
                                    PublicationProfile profile = PublicationProfile::Standard) = 0;
        virtual void publish_screen_audio() = 0;
        virtual void unpublish(livekit::TrackSource source) = 0;
        virtual void set_voice_mode(handlers::VoiceMode mode) = 0;
        virtual void set_audio_processing(AudioProcessingSettings settings) = 0;
        virtual void set_video_bitrate_mode(VideoBitrateMode mode) = 0;
        virtual void set_avoid_hybrid_tile(bool) {}
        virtual void set_channel_media(handlers::ChannelMedia media) = 0;
        virtual void watch(std::string identity, bool enabled) = 0;
        virtual void watch_video(std::string, bool) {}
        virtual void set_camera_disabled(std::string identity, bool disabled) = 0;
        virtual void preview(std::string identity, bool enabled) = 0;
        virtual void submit_preview(std::string jpeg) = 0;
        virtual void submit_preview_snapshot(std::string) {}
        virtual void activity_preview(std::string identity, std::string activity, bool enabled) = 0;
        virtual void set_activity_preview_sources(std::set<std::string> activities) = 0;
        virtual void submit_activity_preview(std::string activity, std::string jpeg) = 0;
        virtual void update_track_settings(livekit::UpdateTrackSettings settings) = 0;
        virtual void set_sound(std::string identity, Kind kind, float volume, bool muted) = 0;
        virtual void take_stats(std::function<void(Stats)> callback) = 0;
    };

    class LiveKitClient final : public LiveKitPort {
    public:
        enum class Mode
        {
            Call,
            PreviewOnly
        };
        LiveKitClient(WebRtcRuntime& runtime,
                      std::shared_ptr<SignalingSocket> socket,
                      Callbacks callbacks,
                      Mode mode = Mode::Call,
                      std::optional<CallProxy> proxy = std::nullopt);
        ~LiveKitClient() override;
        LiveKitClient(const LiveKitClient&) = delete;
        LiveKitClient& operator=(const LiveKitClient&) = delete;
        void connect(std::string url, std::string token) override;
        void disconnect() override;
        void set_auxiliary_mode() override;
        void set_playback(Playback playback) override;
        [[nodiscard]] Playback standby_playback() const override;
        [[nodiscard]] bool ready_for_handoff(const std::set<livekit::TrackSource>& required) const override;
        [[nodiscard]] bool has_pending_screen_switch(std::string_view identity) const override;
        void resume() override;
        void publish_microphone() override;
        void publish_screen(const ScreenCapture& capture, VideoCodec codec) override;
        void publish_camera(const CameraCapture& capture,
                            PublicationProfile profile = PublicationProfile::Standard) override;
        void publish_screen_audio() override;
        void unpublish(livekit::TrackSource source) override;
        void set_voice_mode(handlers::VoiceMode mode) override;
        void set_audio_processing(AudioProcessingSettings settings) override;
        void set_video_bitrate_mode(VideoBitrateMode mode) override;
        void set_avoid_hybrid_tile(bool avoid) override;
        void set_channel_media(handlers::ChannelMedia media) override;
        void watch(std::string identity, bool enabled) override;
        void watch_video(std::string identity, bool enabled) override;
        void set_camera_disabled(std::string identity, bool disabled) override;
        void preview(std::string identity, bool enabled) override;
        void submit_preview(std::string jpeg) override;
        void submit_preview_snapshot(std::string jpeg) override;
        void activity_preview(std::string identity, std::string activity, bool enabled) override;
        void set_activity_preview_sources(std::set<std::string> activities) override;
        void submit_activity_preview(std::string activity, std::string jpeg) override;
        void update_track_settings(livekit::UpdateTrackSettings settings) override;
        void set_sound(std::string identity, Kind kind, float volume, bool muted) override;
        void take_stats(std::function<void(Stats)> callback) override;
        void get_stats(std::function<void(Stats)> callback);

    private:
        friend struct detail::LiveKitClientTestAccess;
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };
} // namespace driscord::media
