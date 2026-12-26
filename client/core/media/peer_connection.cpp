#include "media/peer_connection.hpp"
#include "media/stats_parse.hpp"

#include "absl/strings/match.h"
#include "api/jsep.h"
#include "api/make_ref_counted.h"
#include "api/set_local_description_observer_interface.h"
#include "api/set_remote_description_observer_interface.h"
#include "api/stats/rtc_stats_collector_callback.h"
#include "api/transport/bitrate_settings.h"
#include "p2p/base/p2p_constants.h"
#include "p2p/base/port.h"
#include "pc/session_description.h"

#include "utils/log.hpp"

#include <algorithm>
#include <cstdlib>
#include <set>
#include <utility>

namespace {
    using namespace driscord;
    using namespace driscord::media;
    using namespace driscord::media::detail;

    bool redundant_rtcp_candidate(const webrtc::IceCandidate& candidate,
                                  const webrtc::SessionDescriptionInterface* description) {
        if (candidate.candidate().component() != webrtc::ICE_CANDIDATE_COMPONENT_RTCP || !description ||
            !description->description()) {
            return false;
        }

        const auto& session = *description->description();
        const webrtc::ContentInfo* content = nullptr;
        if (const auto mid = candidate.sdp_mid(); !mid.empty()) {
            content = session.GetContentByName(mid);
        } else {
            const auto mline = candidate.sdp_mline_index();
            if (mline >= 0 && static_cast<size_t>(mline) < session.contents().size())
                content = &session.contents()[static_cast<size_t>(mline)];
        }

        return content && content->type == webrtc::MediaProtocolType::kRtp && content->media_description()->rtcp_mux();
    }

    void remove_redundant_rtcp_candidates(webrtc::SessionDescriptionInterface& description) {
        for (size_t section = 0; section < description.number_of_mediasections(); ++section) {
            const auto* candidates = description.candidates(section);
            for (size_t index = 0; index < candidates->count();) {
                const auto* candidate = candidates->at(index);
                if (!redundant_rtcp_candidate(*candidate, &description)) {
                    ++index;
                    continue;
                }

                const webrtc::IceCandidate redundant(candidate->sdp_mid(),
                                                     candidate->sdp_mline_index(),
                                                     candidate->candidate());
                if (!description.RemoveCandidate(&redundant))
                    ++index;
            }
        }
    }

    class SetLocalDescriptionObserver : public webrtc::SetLocalDescriptionObserverInterface {
    public:
        using Callback = std::function<void(webrtc::RTCError)>;
        explicit SetLocalDescriptionObserver(Callback callback)
            : callback_(std::move(callback)) {}
        void OnSetLocalDescriptionComplete(webrtc::RTCError error) override { callback_(std::move(error)); }

    private:
        const Callback callback_;
    };

    class SetRemoteDescriptionObserver : public webrtc::SetRemoteDescriptionObserverInterface {
    public:
        using Callback = std::function<void(webrtc::RTCError)>;
        explicit SetRemoteDescriptionObserver(Callback callback)
            : callback_(std::move(callback)) {}
        void OnSetRemoteDescriptionComplete(webrtc::RTCError error) override { callback_(std::move(error)); }

    private:
        const Callback callback_;
    };

    class StatsObserver : public webrtc::RTCStatsCollectorCallback {
    public:
        using Callback = std::function<void(const webrtc::scoped_refptr<const webrtc::RTCStatsReport>&)>;
        explicit StatsObserver(Callback callback)
            : callback_(std::move(callback)) {}
        void OnStatsDelivered(const webrtc::scoped_refptr<const webrtc::RTCStatsReport>& report) override {
            callback_(report);
        }

    private:
        const Callback callback_;
    };

    MediaConnectionState to_public_connection_state(int raw_state) {
        using State = webrtc::PeerConnectionInterface::PeerConnectionState;
        switch (static_cast<State>(raw_state)) {
            case State::kNew:
                return MediaConnectionState::New;
            case State::kConnecting:
                return MediaConnectionState::Connecting;
            case State::kConnected:
                return MediaConnectionState::Connected;
            case State::kDisconnected:
                return MediaConnectionState::Disconnected;
            case State::kFailed:
                return MediaConnectionState::Failed;
            case State::kClosed:
                return MediaConnectionState::Closed;
        }
        LOG_ERROR() << "Google WebRTC: unknown connection state " << raw_state;
        return MediaConnectionState::Failed;
    }

} // namespace

namespace driscord::media::detail {

    PeerConnectionCore::PeerConnectionCore(std::string label, Callbacks callbacks)
        : label_(std::move(label))
        , callbacks_(std::move(callbacks)) {}

    PeerConnectionCore::~PeerConnectionCore() { close(); }

    void PeerConnectionCore::report_error(std::string message) const {
        if (callbacks_.on_error) {
            callbacks_.on_error(std::move(message));
        }
    }

    void PeerConnectionCore::description_failed(std::uint32_t id, std::string message) const {
        if (callbacks_.on_description_failed) {
            callbacks_.on_description_failed(id, std::move(message));
        }
    }

    bool PeerConnectionCore::open(webrtc::PeerConnectionFactoryInterface& factory,
                                  webrtc::Thread* signaling_thread,
                                  webrtc::PeerConnectionInterface::RTCConfiguration config,
                                  std::optional<int> start_bitrate_bps,
                                  std::unique_ptr<webrtc::PortAllocator> allocator) {
        if (started()) {
            return false;
        }
        direct_udp_.store(DirectUdp::None, std::memory_order_relaxed);
        config.sdp_semantics = webrtc::SdpSemantics::kUnifiedPlan;
        config.bundle_policy = webrtc::PeerConnectionInterface::kBundlePolicyMaxBundle;
        config.rtcp_mux_policy = webrtc::PeerConnectionInterface::kRtcpMuxPolicyRequire;
        config.media_config.video.periodic_alr_bandwidth_probing = true;

        webrtc::PeerConnectionDependencies dependencies(this);
        dependencies.allocator = std::move(allocator);
        auto result = factory.CreatePeerConnectionOrError(config, std::move(dependencies));
        if (!result.ok()) {
            report_error(rtc_error_message(label_ + " PeerConnection creation failed", result.error()));
            return false;
        }
        auto pc = result.MoveValue();
        if (start_bitrate_bps) {
            webrtc::BitrateSettings bitrate;
            bitrate.start_bitrate_bps = *start_bitrate_bps;
            if (const auto error = pc->SetBitrate(bitrate); !error.ok()) {
                report_error(label_ + " start bitrate rejected: " + error.message());
            }
        }
        std::scoped_lock lock(mutex_);
        signaling_thread_ = signaling_thread;
        pc_ = std::move(pc);
        return true;
    }

    void PeerConnectionCore::negotiate(std::uint32_t id) {
        const auto pc = current_pc();
        if (!pc) {
            return;
        }
        auto observer = webrtc::make_ref_counted<SetLocalDescriptionObserver>(
            [weak = weak_from_this(), pc, id](webrtc::RTCError error) {
                if (auto self = weak.lock()) {
                    self->on_local_description(pc, std::move(error), id);
                }
            });
        pc->SetLocalDescription(std::move(observer));
    }

    void PeerConnectionCore::on_local_description(const PeerConnectionPtr& expected,
                                                  webrtc::RTCError error,
                                                  std::uint32_t id) {
        if (!owns(expected)) {
            return;
        }
        if (!error.ok()) {
            description_failed(id, rtc_error_message("setting " + label_ + " local description failed", error));
            return;
        }
        const auto* description = expected->local_description();
        std::string sdp;
        if (!description || !description->ToString(&sdp)) {
            description_failed(id, "serializing " + label_ + " local description failed");
            return;
        }
        if (callbacks_.on_local_description) {
            callbacks_.on_local_description(std::move(sdp), id);
        }
    }

    void PeerConnectionCore::on_remote_description(const PeerConnectionPtr& expected,
                                                   webrtc::RTCError error,
                                                   std::uint32_t id) {
        if (!owns(expected)) {
            return;
        }
        if (!error.ok()) {
            description_failed(id, rtc_error_message("setting " + label_ + " remote description failed", error));
        } else if (callbacks_.on_description_applied) {
            callbacks_.on_description_applied(id);
        }
    }

    webrtc::Thread* PeerConnectionCore::started_thread() const {
        std::scoped_lock lock(mutex_);
        return pc_ ? signaling_thread_ : nullptr;
    }

    void PeerConnectionCore::apply_answer(std::string_view sdp, std::uint32_t id) {
        apply_description(webrtc::SdpType::kAnswer, sdp, id);
    }

    void PeerConnectionCore::apply_offer(std::string_view sdp, std::uint32_t id) {
        apply_description(webrtc::SdpType::kOffer, sdp, id);
    }

    void PeerConnectionCore::apply_description(webrtc::SdpType type, std::string_view sdp, std::uint32_t id) {
        webrtc::Thread* thread = started_thread();
        if (!thread) {
            report_error(label_ + " description received before session start");
            return;
        }
        webrtc::SdpParseError parse_error;
        auto description = webrtc::CreateSessionDescription(type, sdp, &parse_error);
        if (!description) {
            description_failed(id, "invalid " + label_ + " SDP: " + parse_error.description);
            return;
        }
        // This connection requires RTCP mux, so these media sections use only RTP ICE.
        remove_redundant_rtcp_candidates(*description);

        thread->PostTask([weak = weak_from_this(), description = std::move(description), id]() mutable {
            auto self = weak.lock();
            auto current = self ? self->current_pc() : nullptr;
            if (!current) {
                return;
            }
            auto observer = webrtc::make_ref_counted<SetRemoteDescriptionObserver>(
                [weak = std::weak_ptr(self), current, id](webrtc::RTCError error) {
                    if (auto owner = weak.lock()) {
                        owner->on_remote_description(current, std::move(error), id);
                    }
                });
            current->SetRemoteDescription(std::move(description), std::move(observer));
        });
    }

    void PeerConnectionCore::add_remote_candidate(std::string_view candidate, std::string_view mid, int mline) {
        webrtc::Thread* thread = started_thread();
        if (!thread) {
            report_error(label_ + " ICE candidate received before session start");
            return;
        }
        webrtc::SdpParseError parse_error;
        auto parsed = std::unique_ptr<webrtc::IceCandidate>(
            webrtc::CreateIceCandidate(mid, mline, std::string(candidate), &parse_error));
        if (!parsed) {
            report_error("invalid " + label_ + " ICE candidate: " + parse_error.description);
            return;
        }
        thread->PostTask([weak = weak_from_this(), parsed = std::move(parsed)]() mutable {
            auto self = weak.lock();
            auto current = self ? self->current_pc() : nullptr;
            if (!current) {
                return;
            }
            if (redundant_rtcp_candidate(*parsed, current->remote_description())) {
                return;
            }
            current->AddIceCandidate(std::move(parsed), [weak = std::weak_ptr(self), current](webrtc::RTCError error) {
                auto owner = weak.lock();
                if (owner && owner->owns(current) && !error.ok()) {
                    owner->report_error(rtc_error_message("adding " + owner->label_ + " ICE candidate failed", error));
                }
            });
        });
    }

    bool PeerConnectionCore::get_stats(std::function<void(SessionStats)> callback) {
        webrtc::Thread* thread = started_thread();
        if (!callback || !thread) {
            return false;
        }
        thread->PostTask([weak = weak_from_this(), callback = std::move(callback)]() mutable {
            auto self = weak.lock();
            auto current = self ? self->current_pc() : nullptr;
            if (!current) {
                callback({});
                return;
            }
            auto observer = webrtc::make_ref_counted<StatsObserver>(
                [weak = std::weak_ptr(self), current, callback = std::move(callback)](
                    const webrtc::scoped_refptr<const webrtc::RTCStatsReport>& report) {
                    if (auto owner = weak.lock(); owner && owner->owns(current) && report) {
                        callback(parse_session_stats(*report));
                    } else {
                        callback({});
                    }
                });
            current->GetStats(observer.get());
        });
        return true;
    }

    void PeerConnectionCore::close() noexcept {
        if (auto pc = detach()) {
            pc->Close();
        }
    }

    PeerConnectionCore::PeerConnectionPtr PeerConnectionCore::detach() noexcept {
        std::scoped_lock lock(mutex_);
        return std::move(pc_);
    }

    bool PeerConnectionCore::started() const {
        std::scoped_lock lock(mutex_);
        return pc_ != nullptr;
    }

    PeerConnectionCore::PeerConnectionPtr PeerConnectionCore::current_pc() const {
        std::scoped_lock lock(mutex_);
        return pc_;
    }

    bool PeerConnectionCore::owns(const PeerConnectionPtr& other) const {
        std::scoped_lock lock(mutex_);
        return pc_ && pc_ == other;
    }

    void PeerConnectionCore::OnIceCandidate(const webrtc::IceCandidate* candidate) {
        if (!started() || !candidate || !callbacks_.on_candidate) {
            return;
        }
        callbacks_.on_candidate(candidate->ToString(), candidate->sdp_mid());
    }

    void PeerConnectionCore::OnIceSelectedCandidatePairChanged(const webrtc::CandidatePairChangeEvent& event) {
        const auto& local = event.selected_candidate_pair.local_candidate();
        auto route = DirectUdp::None;
        if (local.protocol() == "udp" && !local.is_relay()) {
            if (local.address().family() == AF_INET)
                route = DirectUdp::IPv4;
            else if (local.address().family() == AF_INET6)
                route = DirectUdp::IPv6;
        }
        direct_udp_.store(route, std::memory_order_relaxed);
    }

    void PeerConnectionCore::OnIceConnectionChange(webrtc::PeerConnectionInterface::IceConnectionState state) {
        if (callbacks_.on_ice_state) {
            callbacks_.on_ice_state(state);
        }
    }

    void PeerConnectionCore::OnConnectionChange(webrtc::PeerConnectionInterface::PeerConnectionState state) {
        if (callbacks_.on_state) {
            callbacks_.on_state(to_public_connection_state(static_cast<int>(state)));
        }
    }

    void PeerConnectionCore::OnTrack(webrtc::scoped_refptr<webrtc::RtpTransceiverInterface> transceiver) {
        if (!started() || !transceiver || !callbacks_.on_track) {
            return;
        }
        callbacks_.on_track(std::move(transceiver));
    }

    void PeerConnectionCore::OnRemoveTrack(webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver) {
        if (started() && callbacks_.on_remove_track) {
            callbacks_.on_remove_track(std::move(receiver));
        }
    }

    void PeerConnectionCore::OnDataChannel(webrtc::scoped_refptr<webrtc::DataChannelInterface> channel) {
        if (started() && callbacks_.on_data_channel)
            callbacks_.on_data_channel(std::move(channel));
    }

    std::string rtc_error_message(std::string_view context, const webrtc::RTCError& error) {
        std::string message(context);
        message += ": ";
        message += error.message();
        return message;
    }

    namespace {
        std::string codec_parameter(const webrtc::RtpCodecCapability& codec, const std::string& key) {
            const auto it = codec.parameters.find(key);
            return it == codec.parameters.end() ? std::string() : it->second;
        }

        bool h264_mode_zero(const webrtc::RtpCodecCapability& codec) {
            return codec.name == "H264" && codec_parameter(codec, "packetization-mode") != "1";
        }

        size_t h264_profile_rank(const webrtc::RtpCodecCapability& codec) {
            if (codec.name != "H264") {
                return 0;
            }
            const auto profile = codec_parameter(codec, "profile-level-id");
            if (profile.starts_with("4d")) {
                return 0;
            }
            if (profile.starts_with("42")) {
                return profile.size() >= 4 && (std::stoul(profile.substr(2, 2), nullptr, 16) & 0x40) ? 1 : 2;
            }
            return 3;
        }
    } // namespace

    std::vector<webrtc::RtpCodecCapability> order_video_codecs(std::vector<webrtc::RtpCodecCapability> codecs,
                                                               std::span<const std::string_view> names) {
        const bool allow_hybrid_tile = std::ranges::any_of(names, [](std::string_view name) {
            return absl::EqualsIgnoreCase(name, "HYBRIDTILE1");
        });
        std::set<int> dropped;
        for (const auto& codec : codecs) {
            const bool drop_hybrid = !allow_hybrid_tile && absl::EqualsIgnoreCase(codec.name, "HYBRIDTILE1");
            if ((h264_mode_zero(codec) || drop_hybrid) && codec.preferred_payload_type) {
                dropped.insert(*codec.preferred_payload_type);
            }
        }
        std::erase_if(codecs, [&](const webrtc::RtpCodecCapability& codec) {
            if (h264_mode_zero(codec)) {
                return true;
            }
            if (!allow_hybrid_tile && absl::EqualsIgnoreCase(codec.name, "HYBRIDTILE1")) {
                return true;
            }
            if (codec.name != "rtx") {
                return false;
            }
            const auto apt = codec_parameter(codec, "apt");
            return !apt.empty() && dropped.contains(std::atoi(apt.c_str()));
        });
        const auto rank = [&](const webrtc::RtpCodecCapability& codec) {
            return std::pair{static_cast<size_t>(std::find(names.begin(), names.end(), codec.name) - names.begin()),
                             h264_profile_rank(codec)};
        };
        std::stable_sort(codecs.begin(), codecs.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
        return codecs;
    }

    void prefer_codecs(webrtc::PeerConnectionFactoryInterface& factory,
                       webrtc::RtpTransceiverInterface& transceiver,
                       std::span<const std::string_view> names,
                       std::string_view label) {
        auto codecs = order_video_codecs(factory.GetRtpSenderCapabilities(webrtc::MediaType::VIDEO).codecs, names);
        if (const auto error = transceiver.SetCodecPreferences(codecs); !error.ok()) {
            LOG_WARNING() << rtc_error_message(std::string(label) + " video codec preference failed, keeping defaults",
                                               error);
        }
    }

    webrtc::scoped_refptr<webrtc::AudioTrackInterface>
    as_audio_track(const webrtc::scoped_refptr<webrtc::MediaStreamTrackInterface>& track) {
        if (!track || track->kind() != webrtc::MediaStreamTrackInterface::kAudioKind) {
            return nullptr;
        }
        return webrtc::scoped_refptr<webrtc::AudioTrackInterface>(
            static_cast<webrtc::AudioTrackInterface*>(track.get()));
    }

    webrtc::scoped_refptr<webrtc::VideoTrackInterface>
    as_video_track(const webrtc::scoped_refptr<webrtc::MediaStreamTrackInterface>& track) {
        if (!track || track->kind() != webrtc::MediaStreamTrackInterface::kVideoKind) {
            return nullptr;
        }
        return webrtc::scoped_refptr<webrtc::VideoTrackInterface>(
            static_cast<webrtc::VideoTrackInterface*>(track.get()));
    }

} // namespace driscord::media::detail
