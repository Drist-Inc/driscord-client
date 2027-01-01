#pragma once

#include "api/rtp_parameters.h"
#include "media/livekit_client.hpp"
#include "media/media_config.hpp"
#include <livekit_rtc.pb.h>

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace webrtc {
    class RtpReceiverInterface;
}

namespace driscord::media::livekit_config {
    struct Layer {
        std::string_view rid;
        livekit::VideoQuality quality;
        double scale;
    };

    struct Publication {
        livekit::TrackSource source;
        livekit::TrackType type;
        std::string_view codec;
        int audio_bitrate_bps;
        std::array<Layer, 3> layers;
        unsigned layer_count;
        webrtc::DegradationPreference degradation = webrtc::DegradationPreference::BALANCED;
        int camera_ceiling_bps = stream_defaults::kMaxCameraBitrateBps;
    };

    inline constexpr std::array<Publication, 4> kPublications{{
        {livekit::MICROPHONE, livekit::AUDIO, "opus", stream_defaults::kVoiceBitrateBps, {}, 0},
        {livekit::SCREEN_SHARE_AUDIO, livekit::AUDIO, "opus", stream_defaults::kSystemAudioBitrateBps, {}, 0},
        {livekit::SCREEN_SHARE,
         livekit::VIDEO,
         "AV1",
         0,
         {{{"", livekit::HIGH, 1}, {}, {}}},
         1,
         webrtc::DegradationPreference::DISABLED},
        {livekit::CAMERA,
         livekit::VIDEO,
         "VP8",
         0,
         {{{"q", livekit::LOW, 4}, {"h", livekit::MEDIUM, 2}, {"f", livekit::HIGH, 1}}},
         3},
    }};

    inline constexpr Publication kScreenPreview{livekit::CAMERA,
                                                livekit::VIDEO,
                                                "VP8",
                                                0,
                                                {{{"", livekit::HIGH, 1}, {}, {}}},
                                                1,
                                                webrtc::DegradationPreference::MAINTAIN_FRAMERATE,
                                                kRemotePreviewMaxBitrateBps};

} // namespace driscord::media::livekit_config

namespace driscord::media { namespace detail {
    class PublisherNegotiation final {
    public:
        class Offer {
            friend class PublisherNegotiation;
            unsigned serial_ = 0;
        };

        enum class AnswerResult
        {
            Ignored,
            Applied,
            NegotiateAgain,
        };

        [[nodiscard]] std::optional<unsigned> begin_offer();
        void include(Offer& publication) const;
        void mark_offer_sent(unsigned serial);
        [[nodiscard]] bool accepts_answer(unsigned serial, std::string_view sdp = {}) const;
        [[nodiscard]] std::optional<unsigned> accept_answer(unsigned wire_serial, std::string_view sdp = {});
        [[nodiscard]] bool expects_local(unsigned serial) const;
        [[nodiscard]] AnswerResult answer_applied(unsigned serial);
        [[nodiscard]] bool acknowledged(const Offer& publication) const;
        void removing(Offer& publication) const;
        void resume();
        [[nodiscard]] bool pending(unsigned serial) const;
        [[nodiscard]] bool stable() const;
        [[nodiscard]] bool started() const;

    private:
        enum class State
        {
            Stable,
            Busy,
            Again
        };
        State state_ = State::Stable;
        unsigned offered_ = 0;
        unsigned answered_ = 0;
        bool offer_sent_ = false;
        bool answer_pending_ = false;
        std::string pending_answer_sdp_;
        std::deque<std::string> applied_answer_sdps_;
    };

    class SubscriberNegotiation final {
    public:
        struct ActiveOffer {
            std::uint32_t serial = 0;
            livekit::SessionDescription offer;
        };

        void enqueue(livekit::SessionDescription offer);
        [[nodiscard]] const ActiveOffer* begin_next();
        [[nodiscard]] bool expects(std::uint32_t serial) const;
        [[nodiscard]] std::uint32_t active_wire_id() const;
        bool complete_active(std::uint32_t serial, livekit::SessionDescription answer);
        bool drop_active(std::uint32_t serial);
        void reset_in_flight();
        void reset_all();
        [[nodiscard]] bool idle() const;
        [[nodiscard]] const livekit::SessionDescription& last_offer() const;
        [[nodiscard]] const livekit::SessionDescription& last_answer() const;

    private:
        std::uint32_t serial_ = 0;
        std::optional<ActiveOffer> active_;
        std::deque<livekit::SessionDescription> pending_;
        livekit::SessionDescription last_offer_;
        livekit::SessionDescription last_answer_;
    };

    bool is_preview_identity(std::string_view identity);
    bool valid_preview_activity(std::string_view activity);
    bool preview_identity_targets(std::string_view identity,
                                  std::string_view participant_sid,
                                  std::string_view activity = {});
    const livekit_config::Publication* publication_policy(livekit::TrackSource source,
                                                          PublicationProfile profile = PublicationProfile::Standard);
    std::string_view publication_codec(livekit::TrackSource source, VideoCodec screen_codec);
    livekit::AddTrackRequest publication_request(livekit::TrackSource source,
                                                 const std::string& cid,
                                                 int width,
                                                 int height,
                                                 VideoCodec screen_codec = VideoCodec::Av1,
                                                 bool h264_backup = false,
                                                 PublicationProfile profile = PublicationProfile::Standard);
    livekit::AddTrackRequest
    publication_backup_request(const std::string& sid, const std::string& cid, int width, int height);
    bool subscribed_codec_requested(const livekit::SubscribedQualityUpdate& update, std::string_view codec);
    std::vector<webrtc::RtpEncodingParameters>
    publication_encodings(livekit::TrackSource source,
                          int width,
                          int height,
                          VideoBitrateMode mode = kDefaultVideoBitrateMode,
                          int max_fps = kDefaultScreenFps,
                          VideoCodec screen_codec = VideoCodec::Av1,
                          const handlers::ChannelMedia& media = {},
                          PublicationProfile profile = PublicationProfile::Standard);
    int audio_bitrate_bps(const livekit_config::Publication& policy, const handlers::ChannelMedia& media);
    void apply_audio_receive_delay(webrtc::RtpReceiverInterface& receiver,
                                   const LiveKitTrack* track,
                                   const handlers::ChannelMedia& media);
    void apply_screen_playout_delay(webrtc::RtpReceiverInterface& receiver, std::chrono::milliseconds delay);
    int screen_ceiling_bps(const handlers::ChannelMedia& media);
    bool apply_video_bitrate(const livekit_config::Publication& policy,
                             int width,
                             int height,
                             std::vector<webrtc::RtpEncodingParameters>& encodings,
                             VideoBitrateMode mode,
                             std::string_view codec = {},
                             const handlers::ChannelMedia& media = {});
    struct ScreenEncodings {
        webrtc::RtpEncodingParameters* primary = nullptr;
        webrtc::RtpEncodingParameters* h264 = nullptr;

        [[nodiscard]] bool dual_active() const { return primary && h264 && primary->active && h264->active; }
        [[nodiscard]] int reserve_headroom() const;
    };
    bool
    limit_screen_bitrate(ScreenEncodings encodings, VideoBitrateMode mode, const handlers::ChannelMedia& media = {});
    class DualScreenProtection final {
    public:
        void update(const LiveKitPort::Stats& stats, int budget_bps);
        [[nodiscard]] bool active() const { return active_; }

    private:
        struct Report {
            std::string id;
            std::chrono::microseconds time{};
            uint64_t packets = 0;
            std::optional<int32_t> lost;
        };
        std::array<Report, 2> previous_{};
        std::optional<std::chrono::microseconds> healthy_since_;
        bool loss_seen_ = false;
        bool active_ = false;
    };
    class ScreenVoiceProtection final {
    public:
        void update(const LiveKitPort::Stats& stats, int budget_bps);
        [[nodiscard]] bool active() const;

    private:
        std::string microphone_id_;
        std::optional<std::chrono::microseconds> report_time_;
        std::optional<std::chrono::microseconds> healthy_since_;
        uint64_t packets_ = 0;
        double send_delay_seconds_ = 0;
        bool active_ = false;
    };

    // Temporary transport minimum while the screen senders still have no minimum.
    class ScreenBitrateRecovery final {
    public:
        [[nodiscard]] bool update(const LiveKitPort::Stats& stats, int screen_bps, int budget_bps, bool require_mic);
        [[nodiscard]] int minimum_bps() const { return minimum_bps_; }
        [[nodiscard]] auto last_step_sample() const { return minimum_bps_ ? sampled_at_ : std::nullopt; }

    private:
        using Clock = utils::MetricsClock;
        struct Report {
            [[nodiscard]] bool healthy(const OutboundRtpStream& stream) const;
            void save(const OutboundRtpStream& stream);
            std::string id;
            std::chrono::microseconds time{};
            uint64_t packets = 0;
            uint64_t bytes = 0;
            double delay = 0;
            std::optional<int32_t> lost;
            std::optional<uint64_t> retransmissions;
        };
        std::array<Report, 3> previous_{};
        std::optional<Clock::time_point> sampled_at_;
        Clock::time_point window_start_{};
        unsigned intervals_ = 0;
        double video_bits_ = 0;
        double required_bps_ = 0;
        std::optional<double> baseline_rtt_;
        double last_capacity_ = 0;
        int minimum_bps_ = 0;
    };
    [[nodiscard]] int64_t participant_joined_at_ms(const livekit::ParticipantInfo& participant);
    [[nodiscard]] bool participant_is_older_connection(const livekit::ParticipantInfo& candidate,
                                                       const livekit::ParticipantInfo& current);
    bool apply_dynacast(const livekit::SubscribedQualityUpdate& update,
                        const livekit_config::Publication& policy,
                        std::vector<webrtc::RtpEncodingParameters>& encodings,
                        std::string_view codec = {});

    // At most one H.264 attempt per publication. A silent backup returns to HybridTile.
    class ScreenCodecSwitch final {
    public:
        using Clock = utils::MetricsClock;
        explicit ScreenCodecSwitch(Clock::time_point now);
        [[nodiscard]] static ScreenCodecSwitch inherited_h264(Clock::time_point now, uint64_t min_receiver_gen = 0);
        [[nodiscard]] bool removing() const;
        [[nodiscard]] bool use_h264() const;
        [[nodiscard]] bool settled() const;
        [[nodiscard]] bool is_replacement_receiver(uint64_t receiver_gen) const;
        [[nodiscard]] bool frame_after_start(Clock::time_point at) const;
        void receiver_removed();
        bool answered(Clock::time_point now, uint64_t min_receiver_gen = 0);
        bool reject_h264(Clock::time_point now, bool has_receiver = true);
        void resumed(Clock::time_point now);
        bool update(Clock::time_point now, bool visible, bool confirmed_h264, bool has_receiver = true);

    private:
        enum class Phase
        {
            Removing,
            Removed,
            Starting,
            Settled
        };
        ScreenCodecSwitch(Phase phase, VideoCodec target, Clock::time_point now, uint64_t min_receiver_gen = 0);
        Phase phase_ = Phase::Removing;
        VideoCodec target_ = VideoCodec::H264;
        uint64_t min_receiver_gen_ = 0;
        Clock::time_point started_at_{};
        Clock::time_point deadline_;
    };

    struct ReceiveCodecPolicy {
        std::optional<VideoCodec> preferred_receive_codec;
        bool prefer_h264_for_av1 = false;
        bool can_hybrid_tile = false;
        bool avoid_hybrid_tile = false;
    };

    [[nodiscard]] bool same_mime_type(std::string_view a, std::string_view b);
    [[nodiscard]] bool screen_advertises_codec(const LiveKitTrack* track, std::string_view mime);
    [[nodiscard]] std::vector<webrtc::RtpCodecCapability>
    select_receive_video_codecs(const std::vector<webrtc::RtpCodecCapability>& capabilities,
                                const LiveKitTrack* track,
                                const ScreenCodecSwitch* fallback,
                                const ReceiveCodecPolicy& policy);

    class LiveKitTracks final {
    public:
        bool update(const livekit::ParticipantInfo& participant, std::string_view self_sid);
        void watch(std::string identity, bool enabled);
        void watch_video(std::string identity, bool enabled);
        void set_camera_disabled(std::string identity, bool disabled);
        bool active(const std::string& identity) const;
        bool active(const std::string& identity, const std::string& participant_sid) const;
        bool streaming(const std::string& identity) const;
        bool watched(const LiveKitTrack& track) const;
        bool wanted(const LiveKitTrack& track) const;
        const LiveKitTrack* find(const std::string& sid) const;
        const LiveKitTrack* resolve(std::span<const std::string> streams, const std::string& track_id) const;
        const std::map<std::string, LiveKitTrack>& all() const;

    private:
        std::map<std::string, livekit::ParticipantInfo> participants_;
        std::map<std::string, std::string> identities_;
        std::map<std::string, LiveKitTrack> tracks_;
        std::set<std::string> watched_;
        std::set<std::string> video_watched_;
        std::set<std::string> disabled_cameras_;
    };
}} // namespace driscord::media::detail
