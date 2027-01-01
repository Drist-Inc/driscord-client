#include "media/video/screen/stats.hpp"

#include "utils/log.hpp"
#include "utils/match.hpp"
#include "utils/metrics.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace {
    using namespace driscord;
    using namespace driscord::media;
    using TimePoint = ScreenStatsTracker::TimePoint;

    struct JitterBuffer {
        uint64_t emitted_count = 0;
        double delay_seconds = 0.0;
        double target_delay_seconds = 0.0;
    };

    // Do not report a partial total when a simulcast layer has no usable baseline.
    template<typename T>
    void accumulate(std::optional<T>& total, const std::optional<T>& value, bool first) {
        if (first || !value)
            total = value;
        else if (total)
            *total += *value;
    }

    struct Gained {
        bool measured = false;
        bool complete = true;
        bool bytes_available = false;
        bool concealed_available = false;
        bool keyframes_available = false;
        std::optional<double> jitter_ms;
        std::optional<uint64_t> freezes;
        std::optional<double> freeze_ms;
        uint64_t packets_received = 0;
        uint64_t bytes_received = 0;
        uint64_t packets_lost = 0;
        uint64_t frames_decoded = 0;
        uint64_t frames_received = 0;
        bool has_video = false;
        bool decoded_interval_available = false;
        bool received_interval_available = false;
        bool buffer_output_available = false;
        uint64_t timed_frames_decoded = 0;
        double decode_time_seconds = 0.0;
        std::optional<uint64_t> nacks;
        std::optional<uint64_t> plis;
        uint64_t frames_dropped = 0;
        uint64_t key_frames_decoded = 0;
        uint64_t concealed_samples = 0;
        JitterBuffer buffer;

        Gained& operator+=(const Gained& other) {
            bytes_available = (!measured || bytes_available) && other.bytes_available;
            concealed_available = (!measured || concealed_available) && other.concealed_available;
            keyframes_available = (!measured || keyframes_available) && other.keyframes_available;
            jitter_ms = std::max(jitter_ms, other.jitter_ms);
            accumulate(nacks, other.nacks, !measured);
            accumulate(plis, other.plis, !measured);
            accumulate(freezes, other.freezes, !measured);
            accumulate(freeze_ms, other.freeze_ms, !measured);
            measured = true;
            packets_received += other.packets_received;
            bytes_received += other.bytes_received;
            packets_lost += other.packets_lost;
            frames_decoded += other.frames_decoded;
            frames_received += other.frames_received;
            if (other.has_video) {
                decoded_interval_available =
                    (!has_video || decoded_interval_available) && other.decoded_interval_available;
                received_interval_available =
                    (!has_video || received_interval_available) && other.received_interval_available;
                buffer_output_available = (!has_video || buffer_output_available) && other.buffer_output_available;
                has_video = true;
            }
            timed_frames_decoded += other.timed_frames_decoded;
            decode_time_seconds += other.decode_time_seconds;
            frames_dropped += other.frames_dropped;
            key_frames_decoded += other.key_frames_decoded;
            concealed_samples += other.concealed_samples;
            buffer.emitted_count += other.buffer.emitted_count;
            buffer.delay_seconds += other.buffer.delay_seconds;
            buffer.target_delay_seconds += other.buffer.target_delay_seconds;
            return *this;
        }
    };

    template<typename Row, typename Field>
    auto gain(const Row& current, const Row& previous, Field field) {
        const auto now = std::invoke(field, current);
        const auto before = std::invoke(field, previous);
        return now >= before ? now - before : decltype(now){0};
    }

    Gained interval(const InboundRtpStream& current, const InboundRtpStream& previous) {
        Gained gained;
        gained.packets_received = gain(current, previous, &InboundRtpStream::packets_received);
        gained.bytes_received = gain(current, previous, &InboundRtpStream::bytes_received);
        gained.bytes_available = current.bytes_received_available && previous.bytes_received_available &&
                                 current.bytes_received >= previous.bytes_received;
        if (current.jitter_available && std::isfinite(current.jitter_seconds) && current.jitter_seconds >= 0)
            gained.jitter_ms = current.jitter_seconds * 1000.0;
        gained.packets_lost = static_cast<uint64_t>(gain(current, previous, &InboundRtpStream::packets_lost));
        if (current.nack_count_available && previous.nack_count_available && current.nack_count >= previous.nack_count)
            gained.nacks = current.nack_count - previous.nack_count;
        const auto emitted =
            monotonic_counter_delta(current.jitter_buffer_emitted_count, previous.jitter_buffer_emitted_count);
        if (emitted && *emitted > 0) {
            gained.buffer = JitterBuffer{
                .emitted_count = *emitted,
                .delay_seconds = gain(current, previous, &InboundRtpStream::jitter_buffer_delay_seconds),
                .target_delay_seconds = gain(current, previous, &InboundRtpStream::jitter_buffer_target_delay_seconds),
            };
        }
        utils::Match(
            current.media,
            [&](const InboundVideo& video) {
                gained.has_video = true;
                if (const auto* before = previous.video()) {
                    gained.frames_decoded = gain(video, *before, &InboundVideo::frames_decoded);
                    gained.decoded_interval_available = video.frames_decoded_available &&
                                                        before->frames_decoded_available &&
                                                        video.frames_decoded >= before->frames_decoded &&
                                                        current.bytes_received >= previous.bytes_received;
                    gained.received_interval_available = video.frames_received && before->frames_received &&
                                                         *video.frames_received >= *before->frames_received &&
                                                         current.bytes_received >= previous.bytes_received;
                    if (gained.received_interval_available)
                        gained.frames_received = *video.frames_received - *before->frames_received;
                    gained.buffer_output_available =
                        emitted && current.jitter_buffer_emitted_count_available &&
                        previous.jitter_buffer_emitted_count_available && current.codec == previous.codec &&
                        current.bytes_received >= previous.bytes_received &&
                        (!current.packets_received_available || !previous.packets_received_available ||
                         current.packets_received >= previous.packets_received);
                    if (gained.decoded_interval_available && video.total_decode_time_seconds &&
                        before->total_decode_time_seconds && std::isfinite(*video.total_decode_time_seconds) &&
                        std::isfinite(*before->total_decode_time_seconds) && *before->total_decode_time_seconds >= 0 &&
                        *video.total_decode_time_seconds >= *before->total_decode_time_seconds) {
                        gained.timed_frames_decoded = gained.frames_decoded;
                        gained.decode_time_seconds =
                            *video.total_decode_time_seconds - *before->total_decode_time_seconds;
                    }
                    gained.frames_dropped = gain(video, *before, &InboundVideo::frames_dropped);
                    gained.key_frames_decoded = gain(video, *before, &InboundVideo::key_frames_decoded);
                    gained.keyframes_available = video.key_frames_decoded_available &&
                                                 before->key_frames_decoded_available &&
                                                 video.key_frames_decoded >= before->key_frames_decoded;
                    const bool have_freezes = video.freeze_stats_available && before->freeze_stats_available;
                    gained.freezes = monotonic_counter_delta(video.freeze_count, before->freeze_count, have_freezes);
                    if (const auto seconds = monotonic_counter_delta(video.total_freezes_duration_seconds,
                                                                     before->total_freezes_duration_seconds,
                                                                     gained.freezes.has_value()))
                        gained.freeze_ms = *seconds * 1000.0;
                    if (video.pli_count_available && before->pli_count_available &&
                        video.pli_count >= before->pli_count)
                        gained.plis = video.pli_count - before->pli_count;
                }
            },
            [&](const InboundAudio& audio) {
                if (const auto* before = previous.audio()) {
                    gained.concealed_samples = gain(audio, *before, &InboundAudio::concealed_samples);
                    gained.concealed_available = audio.concealed_samples_available &&
                                                 before->concealed_samples_available &&
                                                 audio.concealed_samples >= before->concealed_samples;
                }
            });
        return gained;
    }

    double per_second(uint64_t count, double seconds) { return static_cast<double>(count) / seconds; }

    ScreenStreamStats::Delays delays(const JitterBuffer& buffer) {
        if (buffer.emitted_count == 0) {
            return {};
        }
        const auto emitted = static_cast<double>(buffer.emitted_count);
        return {
            .actual_ms = buffer.delay_seconds * 1000.0 / emitted,
            .target_ms = buffer.target_delay_seconds * 1000.0 / emitted,
        };
    }

    void video_interval(ScreenStreamStats::Video& result, const Gained& gained, double seconds) {
        result.packets_per_second = per_second(gained.packets_received, seconds);
        result.packets_lost_per_second = per_second(gained.packets_lost, seconds);
        if (gained.decoded_interval_available)
            result.frames_decoded_per_second = per_second(gained.frames_decoded, seconds);
        if (gained.received_interval_available)
            result.frames_received_per_second = per_second(gained.frames_received, seconds);
        if (gained.complete && gained.buffer_output_available)
            result.buffer_output_fps = per_second(gained.buffer.emitted_count, seconds);
        if (gained.nacks)
            result.nacks_per_second = per_second(*gained.nacks, seconds);
        if (gained.plis)
            result.plis_per_second = per_second(*gained.plis, seconds);
        result.frames_dropped_per_second = per_second(gained.frames_dropped, seconds);
        result.key_frames_per_second = per_second(gained.key_frames_decoded, seconds);
        result.delays = delays(gained.buffer);
        if (gained.timed_frames_decoded)
            result.decode_ms = gained.decode_time_seconds * 1000.0 / gained.timed_frames_decoded;
    }

    void voice_interval(VoiceCallStats& voice,
                        const std::vector<InboundRtpStream>& current,
                        const std::vector<InboundRtpStream>& previous,
                        double seconds) {
        if (current.empty() || current.size() != previous.size())
            return;

        std::optional<uint64_t> bytes, packets, concealed;
        std::optional<int64_t> lost;
        double jitter = 0.0;
        size_t jitter_count = 0;
        for (size_t i = 0; i < current.size(); ++i) {
            const auto& stream = current[i];
            const auto& before = previous[i];
            // RTP reports are sorted by MID. Never subtract totals across a change of speakers.
            if (stream.mid != before.mid || stream.id != before.id ||
                (stream.bytes_received_available && before.bytes_received_available &&
                 stream.bytes_received < before.bytes_received))
                return;
            accumulate(bytes,
                       monotonic_counter_delta(stream.bytes_received,
                                               before.bytes_received,
                                               stream.bytes_received_available && before.bytes_received_available),
                       i == 0);
            accumulate(packets,
                       monotonic_counter_delta(stream.packets_received,
                                               before.packets_received,
                                               stream.packets_received_available && before.packets_received_available),
                       i == 0);
            accumulate(lost,
                       monotonic_counter_delta(stream.packets_lost,
                                               before.packets_lost,
                                               stream.packets_lost_available && before.packets_lost_available),
                       i == 0);
            accumulate(concealed, incoming_audio_stats_interval(stream, &before).concealed_samples, i == 0);
            if (stream.jitter_available && std::isfinite(stream.jitter_seconds) && stream.jitter_seconds >= 0) {
                jitter += stream.jitter_seconds;
                ++jitter_count;
            }
        }
        voice.audio_interval_ms = seconds * 1000.0;
        if (bytes)
            voice.audio_kbps = per_second(*bytes, seconds) * 0.008;
        if (packets)
            voice.audio_packets_ps = per_second(*packets, seconds);
        if (lost)
            voice.audio_lost_ps = static_cast<double>(*lost) / seconds;
        if (concealed)
            voice.concealed_ps = per_second(*concealed, seconds);
        if (jitter_count)
            voice.audio_jitter_ms = jitter * 1000.0 / static_cast<double>(jitter_count);
    }

    bool stale(const std::optional<TimePoint>& sampled_at, TimePoint now) {
        return sampled_at && now - *sampled_at > ScreenStatsTracker::kStaleAfter;
    }

} // namespace

namespace driscord::media {

    CallStatsTracker::CallStatsTracker(std::function<std::string(const std::string&)> peer_key)
        : peer_key_(std::move(peer_key)) {}

    void CallStatsTracker::reset_session() {
        screens_.reset_session();
        microphones_.clear();
        voice_sampled_at_.reset();
    }

    CallStatsTracker::Snapshot
    CallStatsTracker::consume(LiveKitPort::Stats stats, const std::string& self, ScreenStatsTracker::TimePoint now) {
        std::optional<SessionStats> voice_stats{stats.subscriber};
        auto& microphones = voice_stats->inbound;
        std::erase_if(microphones, [&](const auto& stream) {
            const auto track = stats.received.find(stream.mid);
            return !stream.audio() || track == stats.received.end() ||
                   track->second.info.source() != livekit::MICROPHONE;
        });
        Snapshot result;
        result.voice = summarize_voice_stats(true, voice_stats);
        if (!voice_sampled_at_ || now > *voice_sampled_at_) {
            if (voice_sampled_at_ && !stale(voice_sampled_at_, now))
                voice_interval(result.voice, microphones, microphones_, utils::seconds(now - *voice_sampled_at_));
            microphones_ = std::move(microphones);
            voice_sampled_at_ = now;
        }
        result.voice.voice_server_region = std::move(stats.voice_server_region);
        result.voice.connection_server_name = std::move(stats.connection_server_name);
        result.voice.connection_region = std::move(stats.connection_region);
        result.voice.connection_server_index = stats.connection_server_index;
        const auto sent = stats.publisher.sent<OutboundAudio>();
        result.voice.packets_sent = sent.packets_sent;
        result.voice.bytes_sent = sent.bytes_sent;
        std::set<std::string> screen_mids;
        ScreenStatsTracker::Bindings published;
        for (const auto& [mid, source] : stats.published) {
            if (source == livekit::SCREEN_SHARE)
                screen_mids.insert(mid);
            if (source == livekit::SCREEN_SHARE || source == livekit::SCREEN_SHARE_AUDIO)
                published[mid] = self;
        }
        summarize_screen_encoder(result.voice, stats.publisher, screen_mids);
        ScreenStatsTracker::Bindings bindings;
        ScreenStatsTracker::Peers watching;
        for (const auto& [mid, track] : stats.received) {
            if (track.info.source() == livekit::SCREEN_SHARE || track.info.source() == livekit::SCREEN_SHARE_AUDIO) {
                const auto key = peer_key_(track.identity);
                bindings[mid] = key;
                watching.insert(key);
            }
        }
        screens_.consume(stats.subscriber, bindings, watching, now);
        screens_.consume_published(stats.publisher, self, published, now);
        if (!self.empty())
            result.screens[self] = screens_.poll(self, now);
        for (const auto& key : watching) result.screens[key] = screens_.poll(key, now);
        for (const auto& [mid, track] : stats.received) {
            const auto frame = stats.frames.find(mid);
            const auto found = result.screens.find(peer_key_(track.identity));
            if (track.info.source() != livekit::SCREEN_SHARE || frame == stats.frames.end() ||
                found == result.screens.end() || found->second.outgoing ||
                now - frame->second.at > ScreenStatsTracker::kStaleAfter)
                continue;
            auto& video = found->second.video;
            video.width = static_cast<uint32_t>(std::max(0, frame->second.encoded_width));
            video.height = static_cast<uint32_t>(std::max(0, frame->second.encoded_height));
            video.decoded_width = static_cast<uint32_t>(std::max(0, frame->second.width));
            video.decoded_height = static_cast<uint32_t>(std::max(0, frame->second.height));
        }
        return result;
    }

    ScreenStreamStats::Video
    screen_receive_video_stats(const InboundRtpStream& current, const InboundRtpStream* previous, double seconds) {
        const auto* video = current.video();
        if (!video)
            return {};
        ScreenStreamStats::Video result;
        result.decoder = video->decoder_implementation;
        result.decoder_hardware = video->power_efficient_decoder;
        result.codec = current.codec;
        result.width = video->frame_width;
        result.height = video->frame_height;
        result.fps = video->frames_per_second;
        if (previous && previous->video() && previous->mid == current.mid && previous->id == current.id &&
            seconds > 0 && std::isfinite(seconds))
            video_interval(result, interval(current, *previous), seconds);
        return result;
    }

    void ScreenStatsTracker::reset_session() { cache_by_peer_.clear(); }

    ScreenStreamStats ScreenStatsTracker::poll(std::string_view peer_id, TimePoint now) const {
        const auto cached = cache_by_peer_.find(std::string(peer_id));
        const bool fresh = cached != cache_by_peer_.end() && !stale(cached->second.sampled_at, now);
        return fresh ? cached->second.stats : ScreenStreamStats{};
    }

    void ScreenStatsTracker::consume(const SessionStats& stats,
                                     const Bindings& bindings,
                                     const Peers& watched,
                                     TimePoint now) {
        for (const auto& peer : watched) {
            update_peer(peer, stats, bindings, now, cache_by_peer_[peer]);
        }
    }

    void ScreenStatsTracker::consume_published(const SessionStats& stats,
                                               const std::string& self,
                                               const Bindings& published,
                                               TimePoint now) {
        if (self.empty())
            return;
        if (published.empty()) {
            cache_by_peer_.erase(self);
            return;
        }
        auto& cache = cache_by_peer_[self];
        if (stale(cache.sampled_at, now))
            cache = Cache{};
        if (cache.sampled_at && now <= *cache.sampled_at)
            return;
        const double seconds = cache.sampled_at ? utils::seconds(now - *cache.sampled_at) : 0.0;
        ScreenStreamStats measured{.outgoing = true};
        auto& report = measured.interval;
        bool have_video = false, have_audio = false;
        std::vector<OutboundRtpStream> streams;
        uint64_t bytes = 0, encoded = 0;
        double encode_time = 0.0;
        bool have_encoder = false, hardware = true;
        std::set<std::string> codec_names, encoder_names;
        for (const auto& stream : stats.outbound) {
            const auto binding = published.find(stream.mid);
            if (binding == published.end() || binding->second != self)
                continue;
            streams.push_back(stream);
            const auto before = std::ranges::find_if(cache.outbound, [&](const auto& previous) {
                return previous.mid == stream.mid && previous.rid == stream.rid && previous.id == stream.id;
            });
            const bool interval_available = seconds > 0 && before != cache.outbound.end();
            const auto delta = outgoing_stats_interval(stream, interval_available ? &*before : nullptr, seconds);
            if (delta.measured)
                report.seconds = seconds;
            if (stream.is_video()) {
                accumulate(report.video_kbps, delta.actual_kbps, !have_video);
                accumulate(report.nacks, delta.nacks, !have_video);
                accumulate(report.plis, delta.plis, !have_video);
                accumulate(report.keyframes, delta.key_frames_encoded, !have_video);
                have_video = true;
            } else {
                accumulate(report.audio_kbps, delta.actual_kbps, !have_audio);
                have_audio = true;
            }
            const auto packets = interval_available ? gain(stream, *before, &OutboundRtpStream::packets_sent) : 0;
            if (interval_available)
                bytes += gain(stream, *before, &OutboundRtpStream::bytes_sent);
            const auto* video = stream.video();
            if (!video) {
                if (interval_available)
                    measured.audio.packets_per_second += per_second(packets, seconds);
                continue;
            }
            const auto* previous_video = interval_available ? before->video() : nullptr;
            if (static_cast<uint64_t>(video->source_width) * video->source_height >=
                static_cast<uint64_t>(measured.video.source_width) * measured.video.source_height) {
                measured.video.source_width = video->source_width;
                measured.video.source_height = video->source_height;
                measured.video.source_fps = video->source_frames_per_second;
            }
            const auto frames = previous_video ? gain(*video, *previous_video, &OutboundVideo::frames_encoded) : 0;
            const auto sent = previous_video ? gain(*video, *previous_video, &OutboundVideo::frames_sent) : 0;
            const bool active =
                video->frames_per_second > 0 || frames || sent || (!cache.sampled_at && video->frames_encoded > 0);
            if (!active)
                continue;
            if (!stream.codec.empty())
                codec_names.insert(stream.codec);
            measured.video.transmitting = measured.video.transmitting || video->frames_per_second > 0 || frames || sent;
            if (!video->encoder_implementation.empty()) {
                encoder_names.insert(video->encoder_implementation);
                have_encoder = true;
            }
            hardware = hardware && !video->encoder_implementation.empty() && video->power_efficient_encoder;
            if (stream.target_bitrate_bps)
                measured.video.target_kbps += *stream.target_bitrate_bps / 1000.0;
            if (static_cast<uint64_t>(video->frame_width) * video->frame_height >=
                static_cast<uint64_t>(measured.video.width) * measured.video.height) {
                measured.video.width = video->frame_width;
                measured.video.height = video->frame_height;
                measured.video.fps = video->frames_per_second;
                measured.video.layer = stream.rid;
                measured.video.limitation = video->quality_limitation_reason;
            }
            if (previous_video) {
                encoded += frames;
                encode_time += gain(*video, *previous_video, &OutboundVideo::total_encode_time_seconds);
                measured.video.packets_per_second += per_second(packets, seconds);
                measured.video.key_frames_per_second +=
                    per_second(gain(*video, *previous_video, &OutboundVideo::key_frames_encoded), seconds);
                measured.video.frames_encoded_per_second =
                    std::max(measured.video.frames_encoded_per_second, per_second(frames, seconds));
                measured.video.frames_sent_per_second =
                    std::max(measured.video.frames_sent_per_second, per_second(sent, seconds));
            }
        }
        for (const auto& name : codec_names) {
            if (!measured.video.codec.empty())
                measured.video.codec += "; ";
            measured.video.codec += name;
        }
        for (const auto& name : encoder_names) {
            if (!measured.video.encoder.empty())
                measured.video.encoder += "; ";
            measured.video.encoder += name;
        }
        measured.video.encoder_hardware = have_encoder && hardware;
        measured.video.encode_ms = encoded ? encode_time * 1000.0 / static_cast<double>(encoded) : 0.0;
        measured.measured_kbps =
            seconds > 0 ? static_cast<int>(std::lround(static_cast<double>(bytes) * 8.0 / seconds / 1000.0)) : 0;
        cache.stats = std::move(measured);
        cache.outbound = std::move(streams);
        cache.sampled_at = now;
    }

    void ScreenStatsTracker::update_peer(const std::string& peer_id,
                                         const SessionStats& stats,
                                         const Bindings& bindings,
                                         TimePoint now,
                                         Cache& cache) {
        if (stale(cache.sampled_at, now)) {
            cache = Cache{};
        }
        if (cache.sampled_at && now <= *cache.sampled_at) {
            return;
        }

        std::vector<InboundRtpStream> streams;
        Gained video;
        Gained audio;
        for (const auto& inbound : stats.inbound) {
            const auto binding = bindings.find(inbound.mid);
            if (binding == bindings.end() || binding->second != peer_id) {
                continue;
            }
            streams.push_back(inbound);
            const auto previous = std::ranges::find_if(cache.streams, [&](const auto& before) {
                return before.mid == inbound.mid && before.id == inbound.id;
            });
            auto& kind = inbound.is_video() ? video : audio;
            if (previous == cache.streams.end() || previous->is_video() != inbound.is_video()) {
                kind.complete = false;
                continue;
            }
            if (inbound.bytes_received_available && previous->bytes_received_available &&
                inbound.bytes_received < previous->bytes_received)
                kind.complete = false;
            kind += interval(inbound, *previous);
        }

        if (streams.empty()) {
            cache = Cache{};
            return;
        }

        const InboundRtpStream* picture = nullptr;
        for (const auto& stream : streams) {
            const auto* decoded = stream.video();
            if (!decoded)
                continue;
            const bool active = decoded->frames_per_second > 0;
            const bool selected_active = picture && picture->video()->frames_per_second > 0;
            if (!picture || (active && !selected_active) ||
                (active == selected_active &&
                 static_cast<uint64_t>(decoded->frame_width) * decoded->frame_height >=
                     static_cast<uint64_t>(picture->video()->frame_width) * picture->video()->frame_height)) {
                picture = &stream;
            }
        }
        ScreenStreamStats::Video metadata;
        if (picture)
            metadata = screen_receive_video_stats(*picture, nullptr, 0);
        if (video.buffer_output_available && std::ranges::count_if(streams, &InboundRtpStream::is_video) !=
                                                 std::ranges::count_if(cache.streams, &InboundRtpStream::is_video))
            video.buffer_output_available = false;
        const auto previous_at = std::exchange(cache.sampled_at, now);
        cache.streams = std::move(streams);
        if (!previous_at) {
            cache.stats = ScreenStreamStats{};
            cache.stats.video = std::move(metadata);
            return;
        }

        const double seconds = utils::seconds(now - *previous_at);
        ScreenStreamStats measured{
            .measured_kbps = static_cast<int>(
                std::llround(per_second(video.bytes_received + audio.bytes_received, seconds) * 8.0 / 1000.0)),
            .video = std::move(metadata),
            .audio =
                {
                    .packets_per_second = per_second(audio.packets_received, seconds),
                    .packets_lost_per_second = per_second(audio.packets_lost, seconds),
                    .concealed_samples_per_second = per_second(audio.concealed_samples, seconds),
                    .delays = delays(audio.buffer),
                },
            .history = std::move(cache.stats.history),
        };
        auto& report = measured.interval;
        if (video.complete && video.measured) {
            report.seconds = seconds;
            if (video.bytes_available)
                report.video_kbps = per_second(video.bytes_received, seconds) * 0.008;
            report.video_jitter_ms = video.jitter_ms;
            report.nacks = video.nacks;
            report.plis = video.plis;
            if (video.keyframes_available)
                report.keyframes = video.key_frames_decoded;
            report.freezes = video.freezes;
            report.freeze_ms = video.freeze_ms;
        }
        if (audio.complete && audio.measured) {
            report.seconds = seconds;
            if (audio.bytes_available)
                report.audio_kbps = per_second(audio.bytes_received, seconds) * 0.008;
            report.audio_jitter_ms = audio.jitter_ms;
            if (audio.concealed_available)
                report.concealed_per_second = measured.audio.concealed_samples_per_second;
        }
        video_interval(measured.video, video, seconds);
        measured.history.push_back({.video = measured.video.delays, .audio = measured.audio.delays});
        if (measured.history.size() > ScreenStreamStats::kHistory) {
            measured.history.erase(measured.history.begin(),
                                   measured.history.end() - static_cast<std::ptrdiff_t>(ScreenStreamStats::kHistory));
        }
        cache.stats = std::move(measured);
    }

} // namespace driscord::media
