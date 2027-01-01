#pragma once

#include "media/audio/playback/sinks.hpp"
#include "media/livekit_client.hpp"
#include "media/livekit_tracks.hpp"
#include "media/peer_connection.hpp"
#include "media/preview_chunks.hpp"
#include "media/runtime_internal.hpp"
#include "media/video/screen/sharing_state.hpp"
#include "media/video/sinks.hpp"
#include "utils/delayed_worker.hpp"
#include "utils/metrics.hpp"

#include "api/data_channel_interface.h"
#include "api/rtp_transceiver_interface.h"

#include <array>
#include <atomic>
#include <compare>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace driscord::media {

    namespace detail {
        class DataChannelObserver final : public webrtc::DataChannelObserver {
        public:
            DataChannelObserver(webrtc::scoped_refptr<webrtc::DataChannelInterface> channel,
                                std::function<void()> state_changed,
                                std::function<void(std::string)> message,
                                bool trace = false);
            ~DataChannelObserver() override;
            [[nodiscard]] webrtc::DataChannelInterface& channel() const;
            void OnStateChange() override;
            void OnMessage(const webrtc::DataBuffer& buffer) override;

        private:
            const webrtc::scoped_refptr<webrtc::DataChannelInterface> channel_;
            const std::function<void()> state_changed_;
            const std::function<void(std::string)> message_;
            const bool trace_;
            uint64_t rejected_ = 0;
        };

        class StatsLog final {
        public:
            [[nodiscard]] bool due(utils::MetricsClock::time_point now) const;
            void write(const LiveKitPort::Stats& stats,
                       std::string_view connection,
                       const std::map<std::string, std::string>& publications);

        private:
            void
            implementation(const std::string& stream, const std::string& implementation, std::optional<bool> hardware);

            LiveKitPort::Stats previous_;
            utils::MetricsClock::time_point previous_at_{};
            std::map<std::string, std::string> logged_;
        };

        class PreviewTransport final {
        public:
            using Clock = utils::DelayedWorker::Clock;

            struct Key {
                std::string identity;
                std::string activity;
                auto operator<=>(const Key&) const = default;
            };

            struct Callbacks {
                std::function<void(bool)> on_preview_demand;
                std::function<void()> on_preview_snapshot_requested;
                std::function<void(const std::string&, const std::string&, const std::string&)> on_preview_frame;
                std::function<void(const std::string&, bool)> on_activity_preview_demand;
                std::function<void(const std::string&, const std::string&, const std::string&, const std::string&)>
                    on_activity_preview_frame;
                std::function<void()> on_negotiate_needed;
                std::function<void(std::string)> on_error;
            };

            using ChannelObserverFactory =
                std::function<std::unique_ptr<DataChannelObserver>(webrtc::scoped_refptr<webrtc::DataChannelInterface>,
                                                                   bool local)>;

            PreviewTransport(LiveKitClient::Mode mode, Callbacks callbacks);
            ~PreviewTransport() = default;
            PreviewTransport(const PreviewTransport&) = delete;
            PreviewTransport& operator=(const PreviewTransport&) = delete;

            void set_mode(LiveKitClient::Mode mode);

            void create_local_channels(webrtc::PeerConnectionInterface& pc, const ChannelObserverFactory& observe);
            void add_remote_channel(webrtc::scoped_refptr<webrtc::DataChannelInterface> channel,
                                    const ChannelObserverFactory& observe);
            void append_sync_data_channels(livekit::SyncState& sync) const;

            void on_channel_open(const LiveKitTracks& tracks);
            void receive_data(const std::string& bytes,
                              bool joined,
                              std::string_view participant_sid,
                              const LiveKitTracks& tracks,
                              bool can_send_screen,
                              Clock::time_point now);
            void set_preview(Key key, bool enabled, bool joined, const LiveKitTracks& tracks);
            void set_activity_sources(std::set<std::string> activities,
                                      bool joined,
                                      std::string_view participant_sid,
                                      const LiveKitTracks& tracks,
                                      Clock::time_point now);
            void submit_preview(std::string jpeg,
                                bool joined,
                                std::string_view participant_sid,
                                const LiveKitTracks& tracks,
                                Clock::time_point now);
            void submit_preview_snapshot(std::string jpeg,
                                         bool joined,
                                         std::string_view participant_sid,
                                         const LiveKitTracks& tracks,
                                         Clock::time_point now);
            void submit_activity_preview(const std::string& activity,
                                         std::string jpeg,
                                         bool joined,
                                         std::string_view participant_sid,
                                         const LiveKitTracks& tracks,
                                         Clock::time_point now);
            void stop_screen_share(bool joined,
                                   std::string_view participant_sid,
                                   const LiveKitTracks& tracks,
                                   Clock::time_point now);
            void participant_disconnected(std::string_view identity, std::string_view participant_sid);
            void update_demand(bool joined,
                               std::string_view participant_sid,
                               const LiveKitTracks& tracks,
                               Clock::time_point now);
            void
            tick(bool joined, std::string_view participant_sid, const LiveKitTracks& tracks, Clock::time_point now);
            void close();

        private:
            enum class Snapshot
            {
                None,
                Requested,
                Retry
            };

            struct Viewer {
                Clock::time_point lease;
                std::string participant_sid;
                std::vector<uint64_t> pending_frames;
                Snapshot snapshot = Snapshot::None;
            };

            struct Source {
                std::string participant_sid;
                PreviewAssembler chunks;
                uint64_t acknowledged_frame_id = 0;
            };

            struct Counters {
                uint64_t requests = 0;
                uint64_t requests_sent = 0;
                uint64_t packets = 0;
                uint64_t packet_rejections = 0;
                uint64_t image_chunks = 0;
                uint64_t image_rejections = 0;
                uint64_t frames = 0;
                uint64_t jpeg_bytes = 0;
                uint64_t ticks = 0;
            };

            [[nodiscard]] webrtc::DataChannelInterface* reliable_channel() const;
            bool send_data(std::string_view topic,
                           std::string payload,
                           const std::set<std::string>& destinations,
                           bool joined,
                           bool drop_if_pending = false);
            void request_preview(const Key& key, bool enabled, bool joined, const LiveKitTracks& tracks);
            [[nodiscard]] bool
            admitted(const Key& key, std::string_view participant_sid, const LiveKitTracks& tracks) const;
            void handle_requested(const Key& key,
                                  const livekit::UserPacket& packet,
                                  bool joined,
                                  std::string_view participant_sid,
                                  const LiveKitTracks& tracks,
                                  bool can_send_screen,
                                  Clock::time_point now);
            void handle_acknowledged(const Key& key, const livekit::UserPacket& packet);
            void handle_received(const Key& key,
                                 const livekit::UserPacket& packet,
                                 bool joined,
                                 const LiveKitTracks& tracks,
                                 Clock::time_point now);
            void submit_source(const std::string& activity,
                               std::string jpeg,
                               bool joined,
                               std::string_view participant_sid,
                               const LiveKitTracks& tracks,
                               Clock::time_point now,
                               bool snapshot_only = false);
            void log_summary() const;

            LiveKitClient::Mode mode_;
            const Callbacks callbacks_;
            std::vector<std::unique_ptr<DataChannelObserver>> local_channels_;
            std::vector<std::unique_ptr<DataChannelObserver>> remote_channels_;
            std::map<Key, Viewer> viewers_;
            std::map<Key, Source> sources_;
            uint64_t frame_id_ = 0;
            bool demand_ = false;
            std::set<std::string> activity_sources_;
            std::set<std::string> activity_demand_;
            Counters counters_;
        };
    } // namespace detail

    struct LiveKitClient::Impl {
        using Clock = utils::DelayedWorker::Clock;
        using VideoSourcePtr = webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface>;

        class Publications final {
        public:
            struct Callbacks {
                std::function<void(std::string)> on_error;
                std::function<void(const livekit::TrackInfo&)> on_published;
                std::function<void(livekit::TrackSource)> on_publish_failed;
                std::function<void()> on_screen_share_stopped;
            };

            struct PendingRequest {
                std::string cid;
                livekit::SignalRequest request;
            };

            struct PendingRequests {
                std::vector<PendingRequest> ready;
                std::optional<std::string> unsupported_screen_cid;
            };

            struct VideoPublishResult {
                bool added = false;
                std::string await_frame_cid;
                std::vector<std::pair<std::string, uint64_t>> refresh_dimensions;
            };

            enum class FrameCheck
            {
                Done,
                Retry,
                Ready,
            };

            struct StopResult {
                bool negotiate = false;
                bool send_more = false;
                bool update_readiness = false;
                std::optional<std::string> rejoin_reason;
            };

            struct PublishedResult {
                bool retry_budget = false;
                bool negotiate = false;
                bool send_more = false;
                bool update_readiness = false;
                std::optional<std::string> rejoin_reason;
                std::vector<livekit::SignalRequest> mute_requests;
            };

            explicit Publications(Callbacks callbacks);
            ~Publications() = default;
            Publications(const Publications&) = delete;
            Publications& operator=(const Publications&) = delete;

            void set_call_id(std::string call_id);

            [[nodiscard]] bool publish_audio(livekit::TrackSource source, WebRtcRuntime::Impl& runtime);
            [[nodiscard]] VideoPublishResult publish_video(livekit::TrackSource source,
                                                           VideoSourcePtr video_source,
                                                           VideoCodec codec,
                                                           int max_fps,
                                                           PublicationProfile profile,
                                                           WebRtcRuntime::Impl& runtime,
                                                           webrtc::PeerConnectionInterface* pc);
            [[nodiscard]] FrameCheck check_frame_dimensions(const std::string& cid);
            [[nodiscard]] bool
            refresh_screen_dimensions(const std::string& cid, uint64_t request, webrtc::PeerConnectionInterface* pc);
            void reissue_unacknowledged(WebRtcRuntime::Impl& runtime);
            [[nodiscard]] PendingRequests take_pending_requests(WebRtcRuntime::Impl& runtime,
                                                                ScreenCodecSupport server);
            [[nodiscard]] bool is_awaiting_ack(const std::string& cid) const;
            [[nodiscard]] bool is_requested(const std::string& cid) const;
            void expire_cancelled_unacked(const std::string& cid);
            [[nodiscard]] PublishedResult on_published(const livekit::TrackPublishedResponse& response,
                                                       WebRtcRuntime::Impl& runtime,
                                                       webrtc::PeerConnectionInterface* pc);
            [[nodiscard]] StopResult fail(const std::string& cid,
                                          std::string reason,
                                          WebRtcRuntime::Impl& runtime,
                                          webrtc::PeerConnectionInterface* pc);
            [[nodiscard]] StopResult unpublish(livekit::TrackSource source, webrtc::PeerConnectionInterface* pc);
            [[nodiscard]] StopResult on_unpublished(std::string_view track_sid, webrtc::PeerConnectionInterface* pc);
            void on_muted_by_server(const livekit::MuteTrackRequest& request, WebRtcRuntime::Impl& runtime);
            [[nodiscard]] std::vector<livekit::SignalRequest>
            set_voice_mode(handlers::VoiceMode mode, WebRtcRuntime::Impl& runtime, bool joined);
            [[nodiscard]] std::vector<livekit::SignalRequest> sync_microphone_mute(WebRtcRuntime::Impl& runtime,
                                                                                   bool joined);
            void on_dynacast(const livekit::SubscribedQualityUpdate& update,
                             WebRtcRuntime::Impl& runtime,
                             webrtc::PeerConnectionInterface* pc);
            [[nodiscard]] bool set_channel_media(handlers::ChannelMedia value, webrtc::PeerConnectionInterface* pc);
            void set_video_bitrate_mode(VideoBitrateMode mode, webrtc::PeerConnectionInterface* pc);

            void reset_publisher_budget();
            void update_screen_protection(const LiveKitPort::Stats& stats, webrtc::PeerConnectionInterface* pc);
            [[nodiscard]] auto recovery_sample() const { return screen_recovery_.last_step_sample(); }
            void retry_hardware(const LiveKitPort::Stats& stats, WebRtcRuntime::Impl& runtime);
            void update_capture_diagnostics(bool active) const;
            void clear();

            [[nodiscard]] std::optional<unsigned> begin_offer();
            void mark_offer_sent(unsigned serial);
            void resume_negotiation();
            [[nodiscard]] std::optional<unsigned> accept_answer(unsigned wire_serial, std::string_view sdp);
            [[nodiscard]] bool expects_local_description(unsigned serial) const;
            [[nodiscard]] detail::PublisherNegotiation::AnswerResult accept_applied_answer(unsigned serial);
            struct AnswerFinishResult {
                bool negotiate = false;
                bool send_more = false;
            };
            [[nodiscard]] AnswerFinishResult finish_answer(WebRtcRuntime::Impl& runtime,
                                                           webrtc::PeerConnectionInterface* pc);
            [[nodiscard]] bool offer_pending(unsigned serial) const;
            [[nodiscard]] bool negotiation_started() const;

            [[nodiscard]] std::size_t count() const;
            [[nodiscard]] bool has_live() const;
            [[nodiscard]] bool has_transceiver() const;
            [[nodiscard]] bool has_published() const;
            [[nodiscard]] bool has_published_screen() const;
            [[nodiscard]] bool ready_for_transport() const;
            [[nodiscard]] bool has_required_live(const std::set<livekit::TrackSource>& required) const;
            [[nodiscard]] handlers::VoiceMode voice_mode() const;
            [[nodiscard]] const handlers::ChannelMedia& channel_media() const;
            void append_sync_tracks(livekit::SyncState& sync) const;
            void collect_stats(SessionStats& publisher_stats, LiveKitPort::Stats& out) const;
            [[nodiscard]] std::map<std::string, std::string> sids_by_mid() const;
            void log() const;

        private:
            enum class PublicationState
            {
                Queued,
                Requested,
                Published,
                Cancelled,
                Removing
            };

            struct Publication {
                livekit::TrackSource source;
                PublicationProfile profile = PublicationProfile::Standard;
                std::string cid;
                std::string primary_cid;
                int width = 0;
                int height = 0;
                int max_fps = 0;
                VideoCodec codec = VideoCodec::Av1;
                PublicationState state = PublicationState::Queued;
                livekit::TrackInfo info;
                webrtc::scoped_refptr<webrtc::MediaStreamTrackInterface> track;
                webrtc::scoped_refptr<webrtc::RtpTransceiverInterface> transceiver;
                detail::PublisherNegotiation::Offer offer;
                VideoSourcePtr video_source;
                std::optional<livekit::SubscribedQualityUpdate> subscribed_quality;
                unsigned budget_retries = 0;
                uint64_t dimensions_request = 0;
                bool ack_pending = false;
                bool server_muted = false;
                bool fallback_attempted = false;
                std::optional<VideoCodec> fallback_codec;

                [[nodiscard]] bool live() const;
            };

            [[nodiscard]] bool publishing(livekit::TrackSource source) const;
            [[nodiscard]] std::string next_publication_cid();
            [[nodiscard]] bool create_track(Publication& publication, WebRtcRuntime::Impl& runtime);
            [[nodiscard]] bool create_video_track(Publication& publication, WebRtcRuntime::Impl& runtime);
            [[nodiscard]] static bool resolve_dimensions(Publication& publication);
            void request_backup(Publication& publication, WebRtcRuntime::Impl& runtime);
            [[nodiscard]] webrtc::RtpTransceiverInit transceiver_init(Publication& publication) const;
            [[nodiscard]] bool add_transceiver(Publication& publication,
                                               const webrtc::RtpTransceiverInit& init,
                                               WebRtcRuntime::Impl& runtime,
                                               webrtc::PeerConnectionInterface& pc);
            void stop_publication(Publication& publication,
                                  webrtc::PeerConnectionInterface* pc,
                                  bool& needs_negotiate,
                                  bool& needs_readiness,
                                  bool notify_stopped = true);
            [[nodiscard]] bool retry_hybrid_tile_fallback(Publication& publication,
                                                          WebRtcRuntime::Impl& runtime,
                                                          webrtc::PeerConnectionInterface* pc,
                                                          bool& needs_negotiate,
                                                          bool& needs_readiness);
            [[nodiscard]] bool microphone_muted() const;
            [[nodiscard]] VideoBitrateMode publication_video_bitrate_mode(livekit::TrackSource source) const;
            void apply_publication_quality(const Publication& publication,
                                           std::vector<webrtc::RtpEncodingParameters>& encodings) const;
            bool apply_video_bitrates(Publication* pending_publication = nullptr,
                                      std::vector<webrtc::RtpEncodingParameters>* pending_encodings = nullptr);
            void update_publisher_bitrate(webrtc::PeerConnectionInterface* pc);
            void apply_audio_bitrates();

            const Callbacks callbacks_;
            std::string call_id_;
            std::uint64_t next_cid_ = 0;
            std::map<std::string, Publication> entries_;
            detail::PublisherNegotiation negotiation_;
            handlers::VoiceMode voice_mode_ = handlers::VoiceMode::Active;
            VideoBitrateMode video_bitrate_mode_ = kDefaultVideoBitrateMode;
            detail::ScreenVoiceProtection screen_voice_protection_;
            detail::DualScreenProtection dual_screen_protection_;
            detail::ScreenBitrateRecovery screen_recovery_;
            std::optional<int> dual_headroom_bps_;
            std::optional<int> publisher_min_bitrate_bps_;
            int publisher_media_budget_bps_ = 0;
            int publisher_screen_bps_ = 0;
            bool publisher_protected_ = false;
            handlers::ChannelMedia channel_media_;
        };

        enum class State
        {
            Idle,
            Joining,
            Joined,
            Suspended,
            Resuming,
            Closed
        };
        struct Sound {
            double volume = 1.0;
            bool muted = false;
        };
        struct ObservedFrame {
            std::atomic<int> encoded_width{0};
            std::atomic<int> encoded_height{0};
            std::atomic<int> width{0};
            std::atomic<int> height{0};
            std::atomic<Clock::rep> at{0};
        };
        struct AudioReceiverKey {
            std::string identity;
            Kind kind;
            auto operator<=>(const AudioReceiverKey&) const = default;
        };
        struct Remote {
            webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver;
            std::optional<LiveKitTrack> track;
            // Local detach can precede WebRTC's removal notification.
            std::string screen_sid;
            uint64_t generation = 0;
            std::unique_ptr<detail::RemoteVideoSink> video;
            std::shared_ptr<detail::RemoteAudioSink> audio;
            std::shared_ptr<ObservedFrame> frame;
            std::shared_ptr<detail::ScreenPlayout> playout;
        };
        struct Peer {
            std::shared_ptr<detail::PeerConnectionCore> core;
            std::vector<livekit::TrickleRequest> candidates;
            bool described = false;
            unsigned local_candidates = 0;
            unsigned remote_candidates = 0;
        };

        Impl(std::shared_ptr<WebRtcRuntime::Impl> runtime,
             std::shared_ptr<SignalingSocket> socket,
             Callbacks callbacks,
             Mode mode,
             std::optional<CallProxy> proxy);
        ~Impl();

        template<class Method, class... Args>
        void post(Method method, Args... args) {
            worker.schedule([this, method, ... args = std::move(args)]() mutable {
                if (state != State::Closed)
                    (this->*method)(std::move(args)...);
            });
        }
        template<class Function>
        auto guard(Function function) {
            return [this, inbox = inbox, function = std::move(function)](auto... args) {
                inbox->post([this, function, ... args = std::move(args)]() mutable {
                    if (state != State::Closed)
                        function(std::move(args)...);
                });
            };
        }
        template<class Function>
        void after(Clock::duration delay, Function function) {
            worker.schedule_after(delay, [this, function = std::move(function)]() mutable {
                if (state != State::Closed)
                    function();
            });
        }

        void connect(std::string url, std::string token);
        void disconnect();
        void set_auxiliary_mode();
        void resume();
        void close();
        void error(std::string message);
        void receive(const livekit::SignalResponse& response);
        bool open_peer(livekit::SignalTarget target, const webrtc::PeerConnectionInterface::RTCConfiguration& config);
        void joined(const livekit::JoinResponse& response);
        void resumed(const livekit::ReconnectResponse& response);
        livekit::SignalRequest sync_state() const;
        void closed(const signaling::SignalClient::Closed& value);
        void lost(std::optional<int> http_status);
        bool peer_connected(livekit::SignalTarget target) const;
        void await_ready();
        void finish_ready();
        void finish_resume();
        void request_rejoin(std::string reason);
        void left(const livekit::LeaveRequest& value);

        void apply_subscriber_offer(const livekit::SessionDescription& offer);
        void start_next_subscriber_offer();
        void reset_subscriber_negotiation();
        void apply_publisher_answer(const livekit::SessionDescription& answer);
        void
        local_description(livekit::SignalTarget target, std::string sdp, std::uint32_t id, std::uint64_t generation);
        void description_applied(livekit::SignalTarget target, std::uint32_t id, std::uint64_t generation);
        void description_failed(livekit::SignalTarget target,
                                std::uint32_t id,
                                std::uint64_t generation,
                                std::string message);
        bool transport_ready() const;
        void update_readiness();
        void prefer_receive_codecs();
        void trickle(const livekit::TrickleRequest& request);
        void send_candidate(livekit::SignalTarget target, std::string candidate, std::string mid);
        void negotiate();

        void publish_audio(livekit::TrackSource source);
        void publish_video(livekit::TrackSource source,
                           VideoSourcePtr video_source,
                           VideoCodec codec,
                           int max_fps,
                           PublicationProfile profile);
        void await_frame(const std::string& cid);
        void refresh_screen_dimensions(const std::string& cid, uint64_t request);
        void publication_failed(const std::string& cid, std::string reason);
        void request_answered(const livekit::RequestResponse& response);
        void send_publications();
        void published(const livekit::TrackPublishedResponse& response);
        void unpublish(livekit::TrackSource source);
        void unpublished(const livekit::TrackUnpublishedResponse& response);
        void muted_by_server(const livekit::MuteTrackRequest& request);
        void send_voice();
        void set_voice_mode(handlers::VoiceMode mode);
        void set_audio_processing(AudioProcessingSettings settings);
        void dynacast(const livekit::SubscribedQualityUpdate& update);
        void set_video_bitrate_mode(VideoBitrateMode mode);
        void set_channel_media(handlers::ChannelMedia value);
        webrtc::PeerConnectionInterface* publisher_pc() const;

        void participants_updated(const livekit::ParticipantUpdate& update);
        void update_participants(const google::protobuf::RepeatedPtrField<livekit::ParticipantInfo>& participants,
                                 google::protobuf::RepeatedPtrField<livekit::ParticipantInfo>* accepted);
        void reconcile_subscriptions();
        void retry_screen_with_h264(std::string sid);
        void set_avoid_hybrid_tile(bool avoid);
        void apply_avoid_hybrid_tile(const Stats* current_stats = nullptr);
        [[nodiscard]] bool has_pending_screen_switch(std::string_view identity) const;
        void watch(std::string identity, bool enabled);
        void watch_video(std::string identity, bool enabled);
        void set_camera_disabled(std::string identity, bool disabled);
        void send_watching();
        void apply_settings(livekit::UpdateTrackSettings value);
        void stream_states(const livekit::StreamStateUpdate& update);
        void subscription_answered(const livekit::SubscriptionResponse& response);
        bool subscribed(const LiveKitTrack& track) const;
        void on_track(webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver);
        void attach(Remote& remote);
        void detach(Remote& remote);
        void remove_receiver(webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver);
        void apply_sound(Remote& remote);
        std::map<std::string, Sound>* sounds(Kind kind);
        void set_sound(std::string identity, Kind kind, double volume, bool muted);

        void schedule_maintenance();
        void maintain(Stats value);
        void stats(std::function<void(Stats)> callback);
        void update_screen_playout(const Remote& remote, std::string_view mid, SessionStats& subscriber);
        void log_stats(const Stats& value);

        void create_data_channels();
        std::unique_ptr<detail::DataChannelObserver>
        observe_data_channel(webrtc::scoped_refptr<webrtc::DataChannelInterface> channel, bool local);
        bool can_send_screen_preview() const;
        void preview(std::string identity, bool enabled);
        void activity_preview(std::string identity, std::string activity, bool enabled);
        void preview_tick();
        void submit_preview(std::string jpeg);
        void submit_preview_snapshot(std::string jpeg);
        void set_activity_preview_sources(std::set<std::string> activities);
        void submit_activity_preview(std::string activity, std::string jpeg);
        void set_playback(Playback playback);

        const std::shared_ptr<WebRtcRuntime::Impl> runtime;
        const uint64_t playback_session;
        std::atomic<int64_t> first_decoded_ms{0};
        std::atomic<int64_t> first_selected_ms{0};
        std::atomic<int64_t> last_selected_ms{0};
        bool logged_playback = false;
        const Callbacks callbacks;
        Mode mode;
        const std::optional<CallProxy> proxy;
        bool auxiliary_video = false;
        Playback playback = Playback::Active;
        utils::DelayedWorker worker;
        const std::shared_ptr<utils::WorkerInbox> inbox;
        signaling::SignalClient signal;
        State state = State::Idle;
        std::uint64_t signal_attempt = 0;
        bool loopback = false;
        std::string participant_sid;
        std::string voice_server_region;
        std::set<std::string> enabled_publish_codecs;

        std::array<Peer, 2> peers;
        std::uint64_t subscriber_generation = 0;
        detail::SubscriberNegotiation subscriber_negotiation;
        bool transport_connected = false;

        Publications publications;

        detail::LiveKitTracks tracks;
        std::map<std::string, detail::ScreenCodecSwitch> screen_fallbacks;
        bool avoid_hybrid_tile = false;
        std::set<std::string> subscriptions;
        std::string announced_watching;
        std::map<std::string, livekit::UpdateTrackSettings> settings;
        std::set<std::string> unsent_settings;
        livekit::ReconnectReason resume_reason = livekit::RR_UNKNOWN;
        std::uint64_t ready_serial = 0;
        std::uint64_t ready_wait = 0;
        std::uint64_t resume_serial = 0;
        std::uint64_t resume_wait = 0;
        std::map<const webrtc::RtpReceiverInterface*, Remote> remotes;
        uint64_t remote_generation = 0;
        std::map<AudioReceiverKey, std::set<const webrtc::RtpReceiverInterface*>> audio_receivers_by_key;
        std::map<std::string, Sound> voices;
        std::map<std::string, Sound> streams;

        detail::PreviewTransport preview_transport;

        std::optional<Stats> latest_stats;
        detail::StatsLog stats_log;
    };

} // namespace driscord::media
