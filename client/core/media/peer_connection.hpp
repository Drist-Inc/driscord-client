#pragma once

#include "media/runtime.hpp"
#include "media/stats.hpp"
#include "media/types.hpp"

#include "api/media_stream_interface.h"
#include "api/peer_connection_interface.h"
#include "api/rtc_error.h"
#include "api/rtp_transceiver_interface.h"
#include "api/scoped_refptr.h"
#include "api/stats/rtc_stats_report.h"
#include "rtc_base/thread.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::media::detail {

    class PeerConnectionCore final
        : public webrtc::PeerConnectionObserver
        , public std::enable_shared_from_this<PeerConnectionCore> {
    public:
        using PeerConnectionPtr = webrtc::scoped_refptr<webrtc::PeerConnectionInterface>;

        struct Callbacks {
            std::function<void(std::string sdp, std::uint32_t id)> on_local_description;
            std::function<void(std::string candidate, std::string mid)> on_candidate;
            std::function<void(MediaConnectionState)> on_state;
            std::function<void(webrtc::PeerConnectionInterface::IceConnectionState)> on_ice_state;
            std::function<void(std::string message)> on_error;
            std::function<void(webrtc::scoped_refptr<webrtc::RtpTransceiverInterface>)> on_track;
            std::function<void(std::uint32_t id)> on_description_applied;
            std::function<void(std::uint32_t id, std::string message)> on_description_failed;
            std::function<void(webrtc::scoped_refptr<webrtc::RtpReceiverInterface>)> on_remove_track;
            std::function<void(webrtc::scoped_refptr<webrtc::DataChannelInterface>)> on_data_channel;
        };

        PeerConnectionCore(std::string label, Callbacks callbacks);
        ~PeerConnectionCore() override;

        PeerConnectionCore(const PeerConnectionCore&) = delete;
        PeerConnectionCore& operator=(const PeerConnectionCore&) = delete;

        [[nodiscard]] bool open(webrtc::PeerConnectionFactoryInterface& factory,
                                webrtc::Thread* signaling_thread,
                                webrtc::PeerConnectionInterface::RTCConfiguration config,
                                std::optional<int> start_bitrate_bps = std::nullopt,
                                std::unique_ptr<webrtc::PortAllocator> allocator = nullptr);
        void negotiate(std::uint32_t id);
        void close() noexcept;

        void apply_answer(std::string_view sdp, std::uint32_t id = 0);
        void apply_offer(std::string_view sdp, std::uint32_t id = 0);
        void add_remote_candidate(std::string_view candidate, std::string_view mid, int mline = -1);
        [[nodiscard]] bool get_stats(std::function<void(SessionStats)> callback);

        [[nodiscard]] PeerConnectionPtr current_pc() const;
        enum class DirectUdp
        {
            None,
            IPv4,
            IPv6
        };
        [[nodiscard]] DirectUdp direct_udp() const { return direct_udp_.load(std::memory_order_relaxed); }

        void OnSignalingChange(webrtc::PeerConnectionInterface::SignalingState) override {}
        void OnDataChannel(webrtc::scoped_refptr<webrtc::DataChannelInterface>) override;
        void OnIceGatheringChange(webrtc::PeerConnectionInterface::IceGatheringState) override {}
        void OnIceCandidate(const webrtc::IceCandidate* candidate) override;
        void OnIceSelectedCandidatePairChanged(const webrtc::CandidatePairChangeEvent& event) override;
        void OnIceConnectionChange(webrtc::PeerConnectionInterface::IceConnectionState state) override;
        void OnConnectionChange(webrtc::PeerConnectionInterface::PeerConnectionState state) override;
        void OnTrack(webrtc::scoped_refptr<webrtc::RtpTransceiverInterface> transceiver) override;
        void OnRemoveTrack(webrtc::scoped_refptr<webrtc::RtpReceiverInterface> receiver) override;

    private:
        void report_error(std::string message) const;
        void description_failed(std::uint32_t id, std::string message) const;
        [[nodiscard]] PeerConnectionPtr detach() noexcept;
        [[nodiscard]] bool started() const;
        [[nodiscard]] bool owns(const PeerConnectionPtr& other) const;
        [[nodiscard]] webrtc::Thread* started_thread() const;
        void on_local_description(const PeerConnectionPtr& expected, webrtc::RTCError error, std::uint32_t id);
        void on_remote_description(const PeerConnectionPtr& expected, webrtc::RTCError error, std::uint32_t id);
        void apply_description(webrtc::SdpType type, std::string_view sdp, std::uint32_t id);

        const std::string label_;
        const Callbacks callbacks_;
        std::atomic<DirectUdp> direct_udp_{DirectUdp::None};

        mutable std::mutex mutex_;
        webrtc::Thread* signaling_thread_ = nullptr;
        PeerConnectionPtr pc_;
    };

    [[nodiscard]] std::string rtc_error_message(std::string_view context, const webrtc::RTCError& error);

    [[nodiscard]] std::vector<webrtc::RtpCodecCapability>
    order_video_codecs(std::vector<webrtc::RtpCodecCapability> codecs, std::span<const std::string_view> names);

    void prefer_codecs(webrtc::PeerConnectionFactoryInterface& factory,
                       webrtc::RtpTransceiverInterface& transceiver,
                       std::span<const std::string_view> names,
                       std::string_view label);

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioTrackInterface>
    as_audio_track(const webrtc::scoped_refptr<webrtc::MediaStreamTrackInterface>& track);
    [[nodiscard]] webrtc::scoped_refptr<webrtc::VideoTrackInterface>
    as_video_track(const webrtc::scoped_refptr<webrtc::MediaStreamTrackInterface>& track);

} // namespace driscord::media::detail
