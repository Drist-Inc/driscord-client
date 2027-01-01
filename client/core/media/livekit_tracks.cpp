#include "media/livekit_tracks.hpp"
#include "media/peer_connection.hpp"

#include "api/rtp_receiver_interface.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cctype>
#include <cmath>
#include <limits>

namespace driscord::media {
    int max_video_bitrate_bps(int width, int height) {
        const double share = std::min(
            1.0,
            double(width) * height / (double(stream_defaults::kCameraMaxWidth) * stream_defaults::kCameraMaxHeight));
        return static_cast<int>(stream_defaults::kMaxCameraBitrateBps *
                                std::pow(share, stream_defaults::kVideoBitrateExponent));
    }

} // namespace driscord::media

namespace driscord::media::detail {
    namespace {
        std::string normalized_codec(std::string_view name) {
            std::string result(name);
            std::ranges::transform(result, result.begin(), [](unsigned char c) { return std::toupper(c); });
            return result;
        }

        std::pair<int, int>
        layer_size(const livekit_config::Publication& profile, unsigned index, int width, int height) {
            int alignment = 1;
            bool powers_of_two = true;
            for (unsigned i = 0; i < profile.layer_count; ++i) {
                const double scale = profile.layers[i].scale;
                const auto integral = static_cast<unsigned>(scale);
                if (scale != integral || !std::has_single_bit(integral)) {
                    powers_of_two = false;
                    break;
                }
                alignment = std::max(alignment, static_cast<int>(integral));
            }
            if (powers_of_two) {
                width = width / alignment * alignment;
                height = height / alignment * alignment;
            }
            const double scale = profile.layers[index].scale;
            return {std::max(2, static_cast<int>(std::round(width / scale))),
                    std::max(2, static_cast<int>(std::round(height / scale)))};
        }
    } // namespace

    bool apply_video_bitrate(const livekit_config::Publication& policy,
                             int width,
                             int height,
                             std::vector<webrtc::RtpEncodingParameters>& encodings,
                             VideoBitrateMode mode,
                             std::string_view codec,
                             const handlers::ChannelMedia& media) {
        if (codec.empty())
            codec = policy.codec;
        const auto normalized = normalized_codec(codec);
        const auto screen_codec = normalized == "H264"          ? VideoCodec::H264
                                  : normalized == "HYBRIDTILE1" ? VideoCodec::HybridTile
                                                                : VideoCodec::Av1;
        const auto& profile = policy;
        bool capped = false;
        bool changed = false;
        std::vector<std::pair<std::optional<int>, std::optional<int>>> previous;
        if (profile.source == livekit::CAMERA) {
            for (const auto& encoding : encodings)
                previous.emplace_back(encoding.min_bitrate_bps, encoding.max_bitrate_bps);
        }
        const int ceiling = screen_ceiling_bps(media);
        for (unsigned i = profile.layer_count; i-- > 0;) {
            const auto it = std::ranges::find(encodings, profile.layers[i].rid, &webrtc::RtpEncodingParameters::rid);
            if (it == encodings.end()) {
                continue;
            }
            std::optional<int> max_bitrate_bps;
            std::optional<int> min_bitrate_bps;
            if (it->active && (!capped || mode == VideoBitrateMode::Static)) {
                const auto [layer_width, layer_height] =
                    profile.source == livekit::SCREEN_SHARE
                        ? layer_size(profile, i, width, height)
                        : std::pair{static_cast<int>(width / profile.layers[i].scale),
                                    static_cast<int>(height / profile.layers[i].scale)};
                max_bitrate_bps = profile.source == livekit::SCREEN_SHARE
                                      ? std::min(max_screen_bitrate_bps(
                                                     layer_width,
                                                     layer_height,
                                                     static_cast<int>(it->max_framerate.value_or(kDefaultScreenFps)),
                                                     screen_codec),
                                                 ceiling)
                                      : max_video_bitrate_bps(layer_width, layer_height);
                capped = true;
                if (mode == VideoBitrateMode::Static && profile.source == livekit::SCREEN_SHARE)
                    min_bitrate_bps = max_bitrate_bps;
            }
            if (it->min_bitrate_bps != min_bitrate_bps) {
                it->min_bitrate_bps = min_bitrate_bps;
                changed = true;
            }
            if (it->max_bitrate_bps != max_bitrate_bps) {
                it->max_bitrate_bps = max_bitrate_bps;
                changed = true;
            }
        }
        if (profile.source == livekit::CAMERA) {
            int64_t total = 0;
            for (const auto& encoding : encodings)
                if (encoding.active)
                    total += encoding.max_bitrate_bps.value_or(0);
            if (total > profile.camera_ceiling_bps) {
                for (auto& encoding : encodings) {
                    if (encoding.active && encoding.max_bitrate_bps) {
                        encoding.max_bitrate_bps =
                            static_cast<int>(int64_t(*encoding.max_bitrate_bps) * profile.camera_ceiling_bps / total);
                    }
                }
            }
        }
        if (profile.source == livekit::CAMERA) {
            changed = false;
            for (size_t i = 0; i < encodings.size(); ++i)
                changed |= previous[i] != std::pair{encodings[i].min_bitrate_bps, encodings[i].max_bitrate_bps};
        }
        return changed;
    }

    int audio_bitrate_bps(const livekit_config::Publication& policy, const handlers::ChannelMedia& media) {
        if (policy.source == livekit::MICROPHONE && media.voice_bitrate > 0)
            return static_cast<int>(
                       std::clamp<std::int64_t>(media.voice_bitrate, kMinVoiceBitrateKbps, kMaxVoiceBitrateKbps)) *
                   1000;
        if (policy.source == livekit::SCREEN_SHARE_AUDIO && media.stream_audio_bitrate > 0)
            return static_cast<int>(std::clamp<std::int64_t>(media.stream_audio_bitrate,
                                                             kMinStreamAudioBitrateKbps,
                                                             kMaxStreamAudioBitrateKbps)) *
                   1000;
        return policy.audio_bitrate_bps;
    }

    int screen_ceiling_bps(const handlers::ChannelMedia& media) {
        if (!media.stream_max_bitrate)
            return std::numeric_limits<int>::max();
        return static_cast<int>(
                   std::clamp<std::int64_t>(*media.stream_max_bitrate, kMinStreamBitrateKbps, kMaxStreamBitrateKbps)) *
               1000;
    }

    void apply_audio_receive_delay(webrtc::RtpReceiverInterface& receiver,
                                   const LiveKitTrack* track,
                                   const handlers::ChannelMedia& media) {
        if (!track || track->info.source() != livekit::SCREEN_SHARE_AUDIO ||
            receiver.media_type() != webrtc::MediaType::AUDIO)
            return;

        std::optional<double> delay;
        if (media.stream_audio_bitrate == kMaxStreamAudioBitrateKbps)
            delay = std::chrono::duration<double>(kStereoRedMinimumPlayoutDelay).count();
        receiver.SetJitterBufferMinimumDelay(delay);
    }

    void apply_screen_playout_delay(webrtc::RtpReceiverInterface& receiver, std::chrono::milliseconds delay) {
        if (receiver.media_type() != webrtc::MediaType::VIDEO)
            return;
        std::optional<double> seconds;
        if (delay.count() > 0)
            seconds = std::chrono::duration<double>(delay).count();
        receiver.SetJitterBufferMinimumDelay(seconds);
    }

    bool limit_screen_bitrate(ScreenEncodings encodings, VideoBitrateMode mode, const handlers::ChannelMedia& media) {
        // apply_video_bitrate already caps each codec individually, including the channel limit.
        const auto [primary, h264] = encodings;
        if (!encodings.dual_active())
            return false;
        const int primary_bps = primary->max_bitrate_bps.value_or(0);
        const int h264_bps = h264->max_bitrate_bps.value_or(0);
        const int ceiling = std::min(screen_ceiling_bps(media), stream_defaults::kMaxDualCodecScreenBitrateBps);
        const int64_t total = int64_t(primary_bps) + h264_bps;
        if (total <= ceiling)
            return false;

        int h264_budget = static_cast<int>(int64_t(h264_bps) * ceiling / total);
        // The per-codec cap erodes H.264's weighting near 4K120, including slightly cropped windows.
        if (ceiling == stream_defaults::kMaxDualCodecScreenBitrateBps &&
            h264_bps == stream_defaults::kMaxScreenBitrateBps)
            h264_budget = std::max(h264_budget, stream_defaults::kScreenH264Budget4K120Bps);
        const auto apply = [mode](webrtc::RtpEncodingParameters& encoding, int budget) {
            encoding.max_bitrate_bps = budget;
            encoding.min_bitrate_bps = mode == VideoBitrateMode::Static ? std::optional<int>{budget} : std::nullopt;
        };
        apply(*primary, ceiling - h264_budget);
        apply(*h264, h264_budget);
        return true;
    }

    int ScreenEncodings::reserve_headroom() const {
        if (!dual_active())
            return 0;
        primary->min_bitrate_bps.reset();
        h264->min_bitrate_bps.reset();
        // Keep the negotiated codec split. Only trim the portion near the SFU's shared cap.
        constexpr int maximum = stream_defaults::kMaxDualCodecScreenBitrateBps;
        constexpr int ceiling = maximum - maximum / 10;
        const int backup = h264->max_bitrate_bps.value_or(0);
        const int total = primary->max_bitrate_bps.value_or(0) + backup;
        if (total <= ceiling)
            return 0;
        const int scaled = static_cast<int>(int64_t(backup) * ceiling / total);
        primary->max_bitrate_bps = ceiling - scaled;
        h264->max_bitrate_bps = scaled;
        return total - ceiling;
    }

    void DualScreenProtection::update(const LiveKitPort::Stats& stats, int budget_bps) {
        const auto interrupt_interval = [this] {
            healthy_since_.reset();
            loss_seen_ = false;
        };
        // Only active screen senders have a cap. A paused backup can keep its last RTCP report.
        std::array<const OutboundRtpStream*, 2> pair{};
        size_t count = 0;
        for (const auto& stream : stats.publisher.outbound) {
            const auto binding = stats.published.find(stream.mid);
            if (binding == stats.published.end() || binding->second != livekit::SCREEN_SHARE || !stream.video() ||
                stream.max_bitrate_bps.value_or(0) <= 0)
                continue;
            if (count == pair.size())
                return interrupt_interval();
            pair[count++] = &stream;
        }
        // A missing stats snapshot cannot establish recovery. Dynacast and unpublish
        // explicitly reset protection when only one encoding remains.
        if (count != pair.size() || pair[0]->mid == pair[1]->mid || !pair[0]->remote_report_time ||
            !pair[1]->remote_report_time ||
            std::chrono::abs(*pair[0]->remote_report_time - *pair[1]->remote_report_time) > kScreenStatsStale)
            return interrupt_interval();
        if (pair[1]->mid < pair[0]->mid)
            std::swap(pair[0], pair[1]);

        for (size_t i = 0; i < pair.size(); ++i) {
            if (pair[i]->id != previous_[i].id || pair[i]->packets_sent < previous_[i].packets) {
                *this = {};
                break;
            }
        }
        // A replay of both reports is a no-op. One stale report makes the pair incomplete.
        if (previous_[0].packets && previous_[1].packets && *pair[0]->remote_report_time == previous_[0].time &&
            *pair[1]->remote_report_time == previous_[1].time)
            return;
        bool continuous = true, sending = true;
        double loss = 0.0;
        for (size_t i = 0; i < pair.size(); ++i) {
            const auto& stream = *pair[i];
            const auto& last = previous_[i];
            if (!stream.remote_fraction_lost ||
                !(*stream.remote_fraction_lost >= 0.0 && *stream.remote_fraction_lost <= 1.0) ||
                (last.packets && *stream.remote_report_time <= last.time))
                return interrupt_interval();
            const auto sent = stream.packets_sent - last.packets;
            if (!last.packets || *stream.remote_report_time - last.time > kScreenStatsStale)
                continuous = false;
            if (!sent)
                sending = false;
            loss = std::max(loss, *stream.remote_fraction_lost);
            // Stats polls can skip an RTCP interval. Include cumulative loss across the gap.
            if (sent && last.lost && stream.remote_packets_lost &&
                *stream.remote_report_time - last.time <= kScreenStatsStale) {
                const auto lost = int64_t(*stream.remote_packets_lost) - *last.lost;
                if (lost > 0 && uint64_t(lost) <= sent)
                    loss = std::max(loss, double(lost) / sent);
            }
        }
        for (size_t i = 0; i < pair.size(); ++i) {
            const auto& stream = *pair[i];
            previous_[i] = {stream.id, *stream.remote_report_time, stream.packets_sent, stream.remote_packets_lost};
        }
        if (!continuous || !sending)
            interrupt_interval();
        if (!sending)
            return;
        const auto now = std::min(previous_[0].time, previous_[1].time);
        const bool high = loss >= livekit_config::kDualScreenLossHigh;
        if (loss >= livekit_config::kDualScreenLossSevere || (high && loss_seen_))
            active_ = true;
        loss_seen_ = high;
        const auto capacity = stats.publisher.candidate_pair.available_outgoing_bitrate_bps;
        if (!active_ || loss > livekit_config::kDualScreenLossLow || (capacity && *capacity < budget_bps)) {
            healthy_since_.reset();
        } else if (!healthy_since_) {
            healthy_since_ = now;
        } else if (now - *healthy_since_ >= livekit_config::kDualScreenRecovery) {
            active_ = false;
            healthy_since_.reset();
        }
    }

    bool ScreenVoiceProtection::active() const { return active_; }

    void ScreenVoiceProtection::update(const LiveKitPort::Stats& stats, int budget_bps) {
        // Only feedback from the SFU about our microphone describes the shared uplink.
        const auto& outbound = stats.publisher.outbound;
        const auto mic = std::ranges::find_if(outbound, [&](const auto& stream) {
            const auto binding = stats.published.find(stream.mid);
            return stream.audio() && binding != stats.published.end() && binding->second == livekit::MICROPHONE;
        });
        if (mic == outbound.end() || !mic->remote_report_time || !mic->remote_fraction_lost)
            return;

        const auto now = *mic->remote_report_time;
        if (microphone_id_ != mic->id || mic->packets_sent < packets_) {
            microphone_id_ = mic->id;
            report_time_.reset();
            healthy_since_.reset();
        }
        // WebRTC keeps returning the last RTCP report between updates. Repeated
        // polls and muted intervals must not count towards recovery.
        if (report_time_ && now <= *report_time_)
            return;
        const auto sent = report_time_ ? mic->packets_sent - packets_ : mic->packets_sent;
        const bool continuous = report_time_ && now - *report_time_ <= kScreenStatsStale && sent > 0;
        const auto delay = std::chrono::duration<double>(
            continuous ? (mic->total_packet_send_delay_seconds - send_delay_seconds_) / sent : 0.0);
        packets_ = mic->packets_sent;
        send_delay_seconds_ = mic->total_packet_send_delay_seconds;
        report_time_ = now;
        // The RTCP fraction already describes a reporting interval, even on the first poll.
        const auto loss = *mic->remote_fraction_lost;
        if ((sent > 0 && loss >= livekit_config::kVoiceLossHigh) || delay >= livekit_config::kVoiceSendDelayHigh)
            active_ = true;
        if (!continuous) {
            healthy_since_.reset();
            return;
        }
        const auto capacity = stats.publisher.candidate_pair.available_outgoing_bitrate_bps;
        if (!active_ || !(loss >= 0 && loss <= livekit_config::kVoiceLossLow) || delay < std::chrono::seconds::zero() ||
            delay > livekit_config::kVoiceSendDelayLow || (capacity && *capacity < budget_bps)) {
            healthy_since_.reset();
            return;
        }
        if (!healthy_since_)
            healthy_since_ = now;
        else if (now - *healthy_since_ >= livekit_config::kVoiceRecovery) {
            active_ = false;
            healthy_since_.reset();
        }
    }

    bool ScreenBitrateRecovery::Report::healthy(const OutboundRtpStream& stream) const {
        using namespace livekit_config;
        const bool video = stream.is_video();
        if (stream.id != id || *stream.remote_report_time < time ||
            *stream.remote_report_time - time > kScreenStatsStale || stream.packets_sent <= packets ||
            (video && stream.bytes_sent <= bytes))
            return false;
        const auto sent = stream.packets_sent - packets;
        const auto average = std::chrono::duration<double>((stream.total_packet_send_delay_seconds - delay) / sent);
        if (!(average >= average.zero() && average <= (video ? kScreenRecoveryQueueLimit : kVoiceSendDelayLow)))
            return false;
        const double tolerated = sent * kDualScreenLossLow;
        if (lost && stream.remote_packets_lost && int64_t(*stream.remote_packets_lost) - *lost > tolerated)
            return false;
        return !video || !retransmissions ||
               (stream.retransmitted_packets_sent_available && stream.retransmitted_packets_sent >= *retransmissions &&
                stream.retransmitted_packets_sent - *retransmissions <= tolerated);
    }

    void ScreenBitrateRecovery::Report::save(const OutboundRtpStream& stream) {
        id = stream.id;
        time = *stream.remote_report_time;
        packets = stream.packets_sent;
        bytes = stream.bytes_sent;
        delay = stream.total_packet_send_delay_seconds;
        lost = stream.remote_packets_lost;
        if (stream.retransmitted_packets_sent_available)
            retransmissions = stream.retransmitted_packets_sent;
    }

    bool
    ScreenBitrateRecovery::update(const LiveKitPort::Stats& stats, int screen_bps, int budget_bps, bool require_mic) {
        using namespace livekit_config;
        const auto release = [this] {
            *this = {};
            return false;
        };
        // A forced minimum also raises the estimate. Stay below the natural recovery threshold.
        const int ceiling = std::min(screen_bps, budget_bps - budget_bps / 20);
        const auto capacity = stats.publisher.candidate_pair.available_outgoing_bitrate_bps;
        if (!stats.collected_at || ceiling <= 0 || !capacity || !std::isfinite(*capacity) || *capacity <= 0 ||
            *capacity >= budget_bps || (!minimum_bps_ && *capacity >= ceiling) ||
            *capacity < last_capacity_ * (1 - kScreenRecoveryEstimateDrop))
            return release();

        // Match every active screen sender against the caps actually applied by the publisher.
        std::array<const OutboundRtpStream*, 3> streams{};
        int64_t reported_bps = 0;
        for (const auto& stream : stats.publisher.outbound) {
            const auto binding = stats.published.find(stream.mid);
            if (binding == stats.published.end())
                continue;
            if (binding->second == livekit::MICROPHONE && stream.audio()) {
                if (streams[2])
                    return release();
                streams[2] = &stream;
            } else if (binding->second == livekit::SCREEN_SHARE && stream.video() &&
                       stream.max_bitrate_bps.value_or(0) > 0) {
                if (streams[1] || (streams[0] && streams[0]->mid == stream.mid))
                    return release();
                streams[streams[0] ? 1 : 0] = &stream;
                reported_bps += *stream.max_bitrate_bps;
            }
        }
        if (reported_bps != screen_bps || (require_mic && !streams[2]))
            return release();
        if (streams[1] && streams[1]->mid < streams[0]->mid)
            std::swap(streams[0], streams[1]);

        const auto now = *stats.collected_at;
        if (sampled_at_ && (now <= *sampled_at_ || now - *sampled_at_ > kScreenStatsStale))
            return release();
        if (const auto rtt = stats.publisher.candidate_pair.current_round_trip_time_seconds) {
            if (!std::isfinite(*rtt) || *rtt < 0 ||
                (baseline_rtt_ && std::chrono::duration<double>(*rtt - *baseline_rtt_) > kVoiceSendDelayHigh))
                return release();
            baseline_rtt_ = std::min(*rtt, baseline_rtt_.value_or(*rtt));
        }

        bool repeated = false;
        for (size_t i = 0; i < streams.size(); ++i) {
            const auto* stream = streams[i];
            const auto& last = previous_[i];
            if (!stream) {
                if (!last.id.empty())
                    return release();
                continue;
            }
            if (stream->id.empty() || !stream->remote_report_time || !stream->remote_fraction_lost ||
                !(*stream->remote_fraction_lost >= 0 && *stream->remote_fraction_lost <= kDualScreenLossLow) ||
                (stream->is_video() && !stream->bytes_sent_available) || (sampled_at_ && !last.healthy(*stream)))
                return release();
            if (sampled_at_ && *stream->remote_report_time == last.time)
                repeated = true;
        }
        const bool intermediate = minimum_bps_ > 0 && minimum_bps_ < ceiling;
        // A missing report must not extend the grace period for a slow encoder.
        if (repeated) {
            if (intermediate && intervals_ && now - window_start_ >= 2 * kScreenRecoveryStep)
                return release();
            return false;
        }
        double bits = 0;
        for (size_t i = 0; i < streams.size(); ++i) {
            if (!streams[i])
                continue;
            if (sampled_at_ && streams[i]->is_video())
                bits += 8.0 * (streams[i]->bytes_sent - previous_[i].bytes);
            previous_[i].save(*streams[i]);
        }
        const auto previous_sample = sampled_at_;
        if (!sampled_at_)
            window_start_ = now;
        else
            ++intervals_;
        sampled_at_ = now;
        last_capacity_ = *capacity;
        video_bits_ += bits;

        // Confirm growth with actual payload on the local sampling clock, never with RTCP timestamps.
        const auto elapsed = now - window_start_;
        const auto wait = intermediate   ? kScreenRecoveryStep
                          : minimum_bps_ ? kScreenRecoveryConfirm
                                         : kScreenRecoveryStart;
        if (elapsed < wait || (!intermediate && intervals_ < 2))
            return false;
        // An encoder may need one poll to apply the new rate. Check the next interval independently.
        const double latest = bits / std::chrono::duration<double>(now - *previous_sample).count();
        const double delivered = intermediate ? latest : video_bits_ / std::chrono::duration<double>(elapsed).count();
        const int base = minimum_bps_ ? minimum_bps_ : static_cast<int>(*capacity);
        const double required = std::max(base * kScreenRecoveryPayloadShare, required_bps_);
        if (delivered < required || latest < required) {
            if (intermediate && elapsed < 2 * kScreenRecoveryStep)
                return false;
            return release();
        }
        if (minimum_bps_ == ceiling)
            return true;
        const int step = std::min(static_cast<int>(base * kScreenRecoveryGrowth), kScreenRecoveryMaxStepBps);
        minimum_bps_ = std::min(ceiling, base + step);
        required_bps_ = delivered + (minimum_bps_ - base) / 3.0;
        window_start_ = now;
        intervals_ = 0;
        video_bits_ = 0;
        return false;
    }

    int64_t participant_joined_at_ms(const livekit::ParticipantInfo& participant) {
        if (participant.joined_at_ms() > 0)
            return participant.joined_at_ms();
        if (participant.joined_at() > 0 && participant.joined_at() <= std::numeric_limits<int64_t>::max() / 1000)
            return participant.joined_at() * 1000;
        return 0;
    }

    bool participant_is_older_connection(const livekit::ParticipantInfo& candidate,
                                         const livekit::ParticipantInfo& current) {
        return participant_joined_at_ms(candidate) < participant_joined_at_ms(current);
    }

    const livekit_config::Publication* publication_policy(livekit::TrackSource source, PublicationProfile profile) {
        if (source == livekit::CAMERA && profile == PublicationProfile::ScreenPreview)
            return &livekit_config::kScreenPreview;
        const auto it = std::ranges::find(livekit_config::kPublications, source, &livekit_config::Publication::source);
        return it == livekit_config::kPublications.end() ? nullptr : &*it;
    }

    std::string_view publication_codec(livekit::TrackSource source, VideoCodec screen_codec) {
        const auto* policy = publication_policy(source);
        if (!policy) {
            return {};
        }
        if (source == livekit::SCREEN_SHARE) {
            switch (screen_codec) {
                case VideoCodec::Av1:
                    return "AV1";
                case VideoCodec::H264:
                    return "H264";
                case VideoCodec::HybridTile:
                    return "HYBRIDTILE1";
            }
        }
        return policy->codec;
    }

    livekit::AddTrackRequest publication_request(livekit::TrackSource source,
                                                 const std::string& cid,
                                                 int width,
                                                 int height,
                                                 VideoCodec screen_codec,
                                                 bool h264_backup,
                                                 PublicationProfile publication_profile) {
        livekit::AddTrackRequest request;
        const auto* policy = publication_policy(source, publication_profile);
        if (!policy) {
            return request;
        }
        request.set_cid(cid);
        request.set_name(cid);
        request.set_source(source);
        request.set_type(policy->type);
        request.set_width(width);
        request.set_height(height);
        request.set_disable_dtx(false);
        request.set_stereo(source == livekit::SCREEN_SHARE_AUDIO);
        if (source == livekit::SCREEN_SHARE_AUDIO) {
            request.add_audio_features(livekit::TF_NO_DTX);
            request.add_audio_features(livekit::TF_STEREO);
            request.set_disable_dtx(true);
        }
        if (policy->type == livekit::VIDEO) {
            const auto& profile = *policy;
            auto* codec = request.add_simulcast_codecs();
            codec->set_codec(std::string(publication_codec(source, screen_codec)));
            codec->set_cid(cid);
            codec->set_video_layer_mode(livekit::VideoLayer::ONE_SPATIAL_LAYER_PER_STREAM);
            for (unsigned i = 0; i < profile.layer_count; ++i) {
                const auto& layer = profile.layers[i];
                const auto [layer_width, layer_height] = layer_size(profile, i, width, height);
                auto* wire = request.add_layers();
                wire->set_quality(layer.quality);
                wire->set_rid(std::string(layer.rid));
                wire->set_spatial_layer(i);
                wire->set_width(layer_width);
                wire->set_height(layer_height);
                *codec->add_layers() = *wire;
            }
            if (source == livekit::SCREEN_SHARE &&
                (screen_codec == VideoCodec::Av1 || screen_codec == VideoCodec::HybridTile) && h264_backup) {
                request.set_backup_codec_policy(livekit::BackupCodecPolicy::SIMULCAST);
                auto* backup = request.add_simulcast_codecs();
                backup->set_codec("H264");
                backup->set_video_layer_mode(livekit::VideoLayer::ONE_SPATIAL_LAYER_PER_STREAM);
                *backup->mutable_layers() = request.layers();
            }
        }
        return request;
    }

    livekit::AddTrackRequest
    publication_backup_request(const std::string& sid, const std::string& cid, int width, int height) {
        auto request = publication_request(livekit::SCREEN_SHARE, cid, width, height, VideoCodec::H264);
        request.set_sid(sid);
        return request;
    }

    bool subscribed_codec_requested(const livekit::SubscribedQualityUpdate& update, std::string_view codec) {
        const auto wanted = normalized_codec(codec);
        return std::ranges::any_of(update.subscribed_codecs(), [&](const auto& subscribed) {
            return normalized_codec(subscribed.codec()) == wanted &&
                   std::ranges::any_of(subscribed.qualities(), [](const auto& quality) { return quality.enabled(); });
        });
    }

    std::vector<webrtc::RtpEncodingParameters> publication_encodings(livekit::TrackSource source,
                                                                     int width,
                                                                     int height,
                                                                     VideoBitrateMode mode,
                                                                     int max_fps,
                                                                     VideoCodec screen_codec,
                                                                     const handlers::ChannelMedia& media,
                                                                     PublicationProfile publication_profile) {
        const auto* policy = publication_policy(source, publication_profile);
        if (!policy) {
            return {};
        }
        const auto& profile = *policy;
        std::vector<webrtc::RtpEncodingParameters> encodings(std::max(1u, profile.layer_count));
        for (unsigned i = 0; i < encodings.size(); ++i) {
            auto& encoding = encodings[i];
            if (source == livekit::SCREEN_SHARE || (source == livekit::CAMERA && max_fps > 0))
                encoding.max_framerate = max_fps;
            if (policy->type == livekit::AUDIO) {
                encoding.max_bitrate_bps = audio_bitrate_bps(*policy, media);
            }
            if (profile.layer_count) {
                const auto& layer = profile.layers[i];
                if (!layer.rid.empty()) {
                    encoding.rid = layer.rid;
                    encoding.scale_resolution_down_by = layer.scale;
                }
                encoding.scalability_mode = "L1T1";
            }
        }
        apply_video_bitrate(*policy, width, height, encodings, mode, publication_codec(source, screen_codec), media);
        return encodings;
    }

    bool apply_dynacast(const livekit::SubscribedQualityUpdate& update,
                        const livekit_config::Publication& policy,
                        std::vector<webrtc::RtpEncodingParameters>& encodings,
                        std::string_view wanted_codec) {
        if (wanted_codec.empty()) {
            wanted_codec = policy.codec;
        }
        const auto subscribed = std::ranges::find_if(update.subscribed_codecs(), [&](const auto& codec) {
            return normalized_codec(codec.codec()) == normalized_codec(wanted_codec);
        });
        if (subscribed == update.subscribed_codecs().end()) {
            return false;
        }
        const auto* qualities = &subscribed->qualities();
        bool changed = false;
        const auto& profile = policy;
        for (auto& encoding : encodings) {
            if (profile.layer_count == 1) {
                if (encoding.rid == profile.layers[0].rid) {
                    const bool active =
                        std::ranges::any_of(*qualities, [](const auto& quality) { return quality.enabled(); });
                    if (encoding.active != active) {
                        encoding.active = active;
                        changed = true;
                    }
                }
                continue;
            }
            for (unsigned i = 0; i < profile.layer_count; ++i) {
                if (encoding.rid != profile.layers[i].rid) {
                    continue;
                }
                for (const auto& quality : *qualities) {
                    if (quality.quality() == profile.layers[i].quality && encoding.active != quality.enabled()) {
                        encoding.active = quality.enabled();
                        changed = true;
                    }
                }
            }
        }
        return changed;
    }

    bool is_preview_identity(std::string_view identity) { return identity.starts_with("preview:"); }

    bool valid_preview_activity(std::string_view activity) {
        return !activity.empty() && activity.size() <= kRemotePreviewActivityMaxIdBytes &&
               std::ranges::all_of(activity, [](char c) {
                   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                          c == '_';
               });
    }

    bool
    preview_identity_targets(std::string_view identity, std::string_view participant_sid, std::string_view activity) {
        if (!is_preview_identity(identity) || participant_sid.empty())
            return false;
        const auto suffix = identity.substr(std::string_view("preview:").size());
        const auto delimiter = suffix.find(':');
        if (delimiter == std::string_view::npos || suffix.substr(0, delimiter) != participant_sid)
            return false;
        const auto remainder = suffix.substr(delimiter + 1);
        const auto activity_delimiter = remainder.find(':');
        if (activity.empty() ? activity_delimiter != std::string_view::npos
                             : !valid_preview_activity(activity) || activity_delimiter == std::string_view::npos ||
                                   remainder.substr(activity_delimiter + 1) != activity)
            return false;
        const auto nonce = remainder.substr(0, activity_delimiter);
        return nonce.size() == 32 && std::ranges::all_of(nonce, [](char digit) {
                   return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f');
               });
    }

    std::optional<unsigned> PublisherNegotiation::begin_offer() {
        if (state_ != State::Stable) {
            state_ = State::Again;
            return std::nullopt;
        }
        state_ = State::Busy;
        offer_sent_ = false;
        answer_pending_ = false;
        pending_answer_sdp_.clear();
        return ++offered_;
    }

    void PublisherNegotiation::include(Offer& publication) const {
        if (!publication.serial_)
            publication.serial_ = offered_;
    }

    void PublisherNegotiation::mark_offer_sent(unsigned serial) {
        if (expects_local(serial) && !answer_pending_) {
            offer_sent_ = true;
        }
    }

    bool PublisherNegotiation::accepts_answer(unsigned serial, std::string_view sdp) const {
        if (state_ == State::Stable || !offer_sent_ || answer_pending_) {
            return false;
        }
        if (serial != 0) {
            return serial == offered_;
        }
        return sdp.empty() || std::ranges::find(applied_answer_sdps_, sdp) == applied_answer_sdps_.end();
    }

    std::optional<unsigned> PublisherNegotiation::accept_answer(unsigned wire_serial, std::string_view sdp) {
        if (!accepts_answer(wire_serial, sdp)) {
            return std::nullopt;
        }
        answer_pending_ = true;
        pending_answer_sdp_.assign(sdp);
        return offered_;
    }

    bool PublisherNegotiation::expects_local(unsigned serial) const {
        return state_ != State::Stable && serial != 0 && serial == offered_;
    }

    PublisherNegotiation::AnswerResult PublisherNegotiation::answer_applied(unsigned serial) {
        constexpr std::size_t kMaxRememberedAnswers = 32;
        if (!expects_local(serial) || !answer_pending_) {
            return AnswerResult::Ignored;
        }
        answered_ = offered_;
        if (!pending_answer_sdp_.empty()) {
            if (std::ranges::find(applied_answer_sdps_, pending_answer_sdp_) == applied_answer_sdps_.end()) {
                if (applied_answer_sdps_.size() >= kMaxRememberedAnswers) {
                    applied_answer_sdps_.pop_front();
                }
                applied_answer_sdps_.push_back(std::move(pending_answer_sdp_));
            }
        }
        pending_answer_sdp_.clear();
        offer_sent_ = false;
        answer_pending_ = false;
        const bool again = state_ == State::Again;
        state_ = State::Stable;
        return again ? AnswerResult::NegotiateAgain : AnswerResult::Applied;
    }

    bool PublisherNegotiation::acknowledged(const Offer& publication) const {
        return publication.serial_ && publication.serial_ <= answered_;
    }

    void PublisherNegotiation::removing(Offer& publication) const { publication.serial_ = 0; }
    void PublisherNegotiation::resume() {
        state_ = State::Stable;
        offer_sent_ = false;
        answer_pending_ = false;
        pending_answer_sdp_.clear();
    }
    bool PublisherNegotiation::pending(unsigned serial) const { return offered_ == serial && answered_ < serial; }
    bool PublisherNegotiation::stable() const { return state_ == State::Stable; }
    bool PublisherNegotiation::started() const { return offered_ != 0; }

    void SubscriberNegotiation::enqueue(livekit::SessionDescription offer) { pending_.push_back(std::move(offer)); }

    const SubscriberNegotiation::ActiveOffer* SubscriberNegotiation::begin_next() {
        if (active_ || pending_.empty()) {
            return nullptr;
        }
        active_ = ActiveOffer{
            .serial = ++serial_,
            .offer = std::move(pending_.front()),
        };
        pending_.pop_front();
        return &*active_;
    }

    bool SubscriberNegotiation::expects(std::uint32_t serial) const { return active_ && active_->serial == serial; }

    std::uint32_t SubscriberNegotiation::active_wire_id() const { return active_ ? active_->offer.id() : 0; }

    bool SubscriberNegotiation::complete_active(std::uint32_t serial, livekit::SessionDescription answer) {
        if (!expects(serial)) {
            return false;
        }
        last_offer_ = std::move(active_->offer);
        last_answer_ = std::move(answer);
        active_.reset();
        return true;
    }

    bool SubscriberNegotiation::drop_active(std::uint32_t serial) {
        if (!expects(serial)) {
            return false;
        }
        active_.reset();
        return true;
    }

    void SubscriberNegotiation::reset_in_flight() {
        active_.reset();
        pending_.clear();
    }

    void SubscriberNegotiation::reset_all() {
        reset_in_flight();
        last_offer_.Clear();
        last_answer_.Clear();
    }

    bool SubscriberNegotiation::idle() const { return !active_ && pending_.empty(); }

    const livekit::SessionDescription& SubscriberNegotiation::last_offer() const { return last_offer_; }

    const livekit::SessionDescription& SubscriberNegotiation::last_answer() const { return last_answer_; }

    ScreenCodecSwitch::ScreenCodecSwitch(Clock::time_point now)
        : ScreenCodecSwitch(Phase::Removing, VideoCodec::H264, now, 0) {}

    ScreenCodecSwitch::ScreenCodecSwitch(Phase phase,
                                         VideoCodec target,
                                         Clock::time_point now,
                                         uint64_t min_receiver_gen)
        : phase_(phase)
        , target_(target)
        , min_receiver_gen_(min_receiver_gen)
        , started_at_(now)
        , deadline_(now + livekit_config::kNegotiationTimeout) {}

    ScreenCodecSwitch ScreenCodecSwitch::inherited_h264(Clock::time_point now, uint64_t min_receiver_gen) {
        return ScreenCodecSwitch(Phase::Starting, VideoCodec::H264, now, min_receiver_gen);
    }

    bool ScreenCodecSwitch::removing() const { return phase_ == Phase::Removing || phase_ == Phase::Removed; }
    bool ScreenCodecSwitch::use_h264() const { return !removing() && target_ == VideoCodec::H264; }
    bool ScreenCodecSwitch::settled() const { return phase_ == Phase::Settled; }
    bool ScreenCodecSwitch::is_replacement_receiver(uint64_t receiver_gen) const {
        return phase_ == Phase::Starting && receiver_gen > min_receiver_gen_;
    }
    bool ScreenCodecSwitch::frame_after_start(Clock::time_point at) const {
        return phase_ == Phase::Starting && at >= started_at_;
    }

    void ScreenCodecSwitch::receiver_removed() {
        if (phase_ == Phase::Removing)
            phase_ = Phase::Removed;
    }

    bool ScreenCodecSwitch::answered(Clock::time_point now, uint64_t min_receiver_gen) {
        if (phase_ != Phase::Removed)
            return false;
        if (target_ == VideoCodec::H264) {
            phase_ = Phase::Starting;
            min_receiver_gen_ = min_receiver_gen;
            started_at_ = now;
        } else {
            phase_ = Phase::Settled;
        }
        deadline_ = now + livekit_config::kNegotiationTimeout;
        return true;
    }

    bool ScreenCodecSwitch::reject_h264(Clock::time_point now, bool has_receiver) {
        if (!use_h264())
            return false;
        target_ = VideoCodec::HybridTile;
        phase_ = has_receiver ? Phase::Removing : Phase::Settled;
        deadline_ = now + livekit_config::kNegotiationTimeout;
        return true;
    }

    void ScreenCodecSwitch::resumed(Clock::time_point now) {
        if (removing()) {
            target_ = VideoCodec::HybridTile;
            phase_ = Phase::Settled;
        }
        deadline_ = now + livekit_config::kNegotiationTimeout;
    }

    bool ScreenCodecSwitch::update(Clock::time_point now, bool visible, bool confirmed_h264, bool has_receiver) {
        if (settled())
            return false;
        if (phase_ == Phase::Starting) {
            if (confirmed_h264) {
                phase_ = Phase::Settled;
                return false;
            }
            if (!visible)
                deadline_ = now + livekit_config::kNegotiationTimeout;
            return now >= deadline_ && reject_h264(now, has_receiver);
        }
        if (now < deadline_)
            return false;
        // A missing removal notification must never leave the screen unsubscribed.
        resumed(now);
        return true;
    }

    bool same_mime_type(std::string_view a, std::string_view b) {
        return std::ranges::equal(a, b, [](unsigned char x, unsigned char y) {
            return std::tolower(x) == std::tolower(y);
        });
    }

    bool screen_advertises_codec(const LiveKitTrack* track, std::string_view mime) {
        return track && track->info.source() == livekit::SCREEN_SHARE &&
               std::ranges::any_of(track->info.codecs(),
                                   [&](const auto& codec) { return same_mime_type(codec.mime_type(), mime); });
    }

    std::vector<webrtc::RtpCodecCapability>
    select_receive_video_codecs(const std::vector<webrtc::RtpCodecCapability>& capabilities,
                                const LiveKitTrack* track,
                                const ScreenCodecSwitch* fallback,
                                const ReceiveCodecPolicy& policy) {
        const bool force_h264 = policy.preferred_receive_codec && *policy.preferred_receive_codec == VideoCodec::H264;
        const bool advertises_h264 = screen_advertises_codec(track, "video/H264");
        const bool advertises_hybrid = screen_advertises_codec(track, "video/HYBRIDTILE1");
        const bool advertises_av1 = screen_advertises_codec(track, "video/AV1");
        const bool fallback_h264 = fallback && fallback->use_h264();
        const bool inherited_h264 =
            !fallback && !policy.preferred_receive_codec && policy.avoid_hybrid_tile && advertises_hybrid;
        const bool want_h264 = force_h264 || (!policy.preferred_receive_codec && (fallback_h264 || inherited_h264)) ||
                               (!policy.preferred_receive_codec && policy.prefer_h264_for_av1 && advertises_av1);

        if (want_h264 && advertises_h264) {
            auto filtered = capabilities;
            std::erase_if(filtered, [](const auto& codec) {
                return codec.name != "H264" && codec.name != "rtx" && codec.name != "red" && codec.name != "ulpfec" &&
                       codec.name != "flexfec-03";
            });
            filtered = order_video_codecs(std::move(filtered), std::array<std::string_view, 1>{"H264"});
            if (std::ranges::any_of(filtered, [](const auto& codec) { return codec.name == "H264"; }))
                return filtered;
        }
        if (!force_h264 && policy.can_hybrid_tile && advertises_hybrid) {
            return order_video_codecs(capabilities, std::array<std::string_view, 2>{"HYBRIDTILE1", "H264"});
        }
        return order_video_codecs(capabilities, {});
    }

    bool LiveKitTracks::update(const livekit::ParticipantInfo& participant, std::string_view self_sid) {
        if (participant.sid().empty() || participant.identity().empty() ||
            is_preview_identity(participant.identity())) {
            return false;
        }
        const auto old = participants_.find(participant.sid());
        if (old != participants_.end() &&
            (old->second.identity() != participant.identity() || old->second.version() > participant.version() ||
             (old->second.state() == livekit::ParticipantInfo::DISCONNECTED &&
              participant.state() != livekit::ParticipantInfo::DISCONNECTED))) {
            return false;
        }
        if (participant.state() != livekit::ParticipantInfo::DISCONNECTED) {
            const auto identity = identities_.find(participant.identity());
            if (identity != identities_.end() && identity->second != participant.sid()) {
                auto& previous = participants_.at(identity->second);
                if (participant_is_older_connection(participant, previous))
                    return false;
                previous.set_state(livekit::ParticipantInfo::DISCONNECTED);
                std::erase_if(tracks_,
                              [&](const auto& entry) { return entry.second.participant_sid == previous.sid(); });
            }
            identities_[participant.identity()] = participant.sid();
        }
        participants_[participant.sid()] = participant;
        std::erase_if(tracks_, [&](const auto& entry) { return entry.second.participant_sid == participant.sid(); });
        if (participant.state() == livekit::ParticipantInfo::DISCONNECTED || participant.sid() == self_sid) {
            return true;
        }
        for (const auto& track : participant.tracks()) {
            if (!track.sid().empty() && publication_policy(track.source())) {
                tracks_.insert_or_assign(track.sid(), LiveKitTrack{participant.sid(), participant.identity(), track});
            }
        }
        return true;
    }

    void LiveKitTracks::watch(std::string identity, bool enabled) {
        if (enabled) {
            watched_.insert(std::move(identity));
        } else {
            watched_.erase(identity);
        }
    }

    bool LiveKitTracks::active(const std::string& identity) const {
        const auto current = identities_.find(identity);
        return current != identities_.end() && active(identity, current->second);
    }

    void LiveKitTracks::watch_video(std::string identity, bool enabled) {
        if (enabled)
            video_watched_.insert(std::move(identity));
        else
            video_watched_.erase(identity);
    }

    void LiveKitTracks::set_camera_disabled(std::string identity, bool disabled) {
        if (disabled)
            disabled_cameras_.insert(std::move(identity));
        else
            disabled_cameras_.erase(identity);
    }

    bool LiveKitTracks::streaming(const std::string& identity) const {
        return active(identity) && std::ranges::any_of(tracks_, [&](const auto& entry) {
                   return entry.second.identity == identity && entry.second.info.source() == livekit::SCREEN_SHARE;
               });
    }

    bool LiveKitTracks::active(const std::string& identity, const std::string& participant_sid) const {
        const auto current = identities_.find(identity);
        if (current == identities_.end() || current->second != participant_sid)
            return false;
        const auto participant = participants_.find(participant_sid);
        return participant != participants_.end() && participant->second.identity() == identity &&
               participant->second.state() == livekit::ParticipantInfo::ACTIVE;
    }

    bool LiveKitTracks::watched(const LiveKitTrack& track) const { return watched_.contains(track.identity); }

    bool LiveKitTracks::wanted(const LiveKitTrack& track) const {
        if (track.info.source() == livekit::CAMERA)
            return !disabled_cameras_.contains(track.identity);
        return track.info.source() == livekit::MICROPHONE || watched(track) ||
               (track.info.source() == livekit::SCREEN_SHARE && video_watched_.contains(track.identity));
    }

    const LiveKitTrack* LiveKitTracks::find(const std::string& sid) const {
        const auto it = tracks_.find(sid);
        return it == tracks_.end() ? nullptr : &it->second;
    }

    const LiveKitTrack* LiveKitTracks::resolve(std::span<const std::string> streams,
                                               const std::string& track_id) const {
        for (const auto& stream : streams) {
            const auto separator = stream.find('|');
            const std::string participant = stream.substr(0, separator);
            const auto* track = find(separator == std::string::npos ? track_id : stream.substr(separator + 1));
            if (track && track->participant_sid == participant) {
                return track;
            }
        }
        return nullptr;
    }

    const std::map<std::string, LiveKitTrack>& LiveKitTracks::all() const { return tracks_; }
} // namespace driscord::media::detail
