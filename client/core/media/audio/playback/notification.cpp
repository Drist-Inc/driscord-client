#include "media/audio/playback/notification.hpp"
#include "config.hpp"
#include "notification_samples.hpp"
#include "soundboard.hpp"
#include "utils/log.hpp"

#include <sysaudio/pcm.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace driscord::media {
    namespace {
        std::span<const int16_t> samples(NotificationSound sound) {
            switch (sound) {
                case NotificationSound::ChannelJoin:
                    return detail::kUserJoin;
                case NotificationSound::ChannelLeave:
                    return detail::kUserLeave;
                case NotificationSound::StreamJoin:
                    return detail::kStreamUserJoined;
                case NotificationSound::StreamLeave:
                    return detail::kStreamUserLeft;
                case NotificationSound::StreamStart:
                    return detail::kStreamStarted;
                case NotificationSound::StreamEnd:
                    return detail::kStreamEnded;
                case NotificationSound::MicrophoneMute:
                    return detail::kMute;
                case NotificationSound::MicrophoneUnmute:
                    return detail::kUnmute;
                case NotificationSound::Deafen:
                    return detail::kDeafen;
                case NotificationSound::Undeafen:
                    return detail::kUndeafen;
                case NotificationSound::Message:
                    return detail::kMessage;
            }
            LOG_ERROR() << "Unknown notification sound " << static_cast<int>(sound);
            return {};
        }

    } // namespace

    std::chrono::milliseconds NotificationPlayer::play(NotificationSound sound, float volume) {
        if (!std::isfinite(volume) || volume <= 0)
            return {};
        const auto clip = samples(sound);
        std::scoped_lock lock(mutex_);
        clip_ = clip;
        position_ = 0;
        volume_ = std::min(volume, 2.0f);
        playing_.store(!clip.empty() || ring_position_ < ring_end_ || soundboard_position_ < soundboard_.size(),
                       std::memory_order_release);
        return std::chrono::milliseconds((clip.size() * 1000 + detail::kNotificationSampleRateHz - 1) /
                                         detail::kNotificationSampleRateHz);
    }

    std::chrono::milliseconds
    NotificationPlayer::ring(float volume, std::chrono::milliseconds duration, Ringtone tone) {
        if (!std::isfinite(volume) || volume <= 0 || duration <= std::chrono::milliseconds::zero()) {
            stop_ringing();
            return {};
        }
        std::span<const int16_t> clip;
        std::int64_t frames = 0;
        switch (tone) {
            case Ringtone::Incoming: {
                const auto limit =
                    std::chrono::duration_cast<std::chrono::milliseconds>(client_config::kIncomingCallRingTimeout);
                duration = std::min(duration, limit);
                clip = detail::kCallRinging;
                const auto phrase = static_cast<std::int64_t>(clip.size());
                const auto repeats =
                    std::min<std::int64_t>(2, duration.count() * detail::kNotificationSampleRateHz / 1000 / phrase);
                frames = repeats * phrase;
                break;
            }
            case Ringtone::Outgoing:
                duration = std::min(duration, std::chrono::milliseconds(std::numeric_limits<int>::max()));
                clip = detail::kCallCalling;
                frames = duration.count() * detail::kNotificationSampleRateHz / 1000;
                break;
        }
        if (clip.empty()) {
            LOG_ERROR() << "Unknown ringtone " << static_cast<int>(tone);
            stop_ringing();
            return {};
        }
        if (frames == 0) {
            stop_ringing();
            return {};
        }
        std::scoped_lock lock(mutex_);
        const bool continuing =
            tone == Ringtone::Outgoing && ring_clip_.data() == clip.data() && ring_position_ < ring_end_;
        if (!continuing)
            ring_position_ = 0;
        ring_clip_ = clip;
        ring_end_ = ring_position_ + static_cast<double>(frames);
        ring_volume_ = std::min(volume, 2.0f);
        playing_.store(true, std::memory_order_release);
        return std::chrono::milliseconds((frames * 1000 + detail::kNotificationSampleRateHz - 1) /
                                         detail::kNotificationSampleRateHz);
    }

    void NotificationPlayer::stop_ringing() {
        std::scoped_lock lock(mutex_);
        ring_end_ = 0;
        playing_.store(position_ < clip_.size() || soundboard_position_ < soundboard_.size(),
                       std::memory_order_release);
    }

    bool NotificationPlayer::playing() const { return playing_.load(std::memory_order_acquire); }

    void NotificationPlayer::play_soundboard(std::vector<int16_t> samples, float volume) {
        if (samples.empty() || samples.size() > soundboard::kMaxSamples || !std::isfinite(volume) || volume <= 0)
            return;
        std::scoped_lock lock(mutex_);
        soundboard_ = std::move(samples);
        soundboard_position_ = 0;
        soundboard_volume_ = std::clamp(volume, 0.0f, 2.0f);
        playing_.store(true, std::memory_order_release);
    }

    void NotificationPlayer::set_soundboard_volume(float volume) {
        std::scoped_lock lock(mutex_);
        soundboard_volume_ = std::isfinite(volume) ? std::clamp(volume, 0.0f, 2.0f) : 0;
    }

    void NotificationPlayer::stop_soundboard() {
        std::scoped_lock lock(mutex_);
        soundboard_.clear();
        soundboard_position_ = 0;
        playing_.store(position_ < clip_.size() || ring_position_ < ring_end_, std::memory_order_release);
    }

    void NotificationPlayer::mix(std::span<int16_t> output, int sample_rate_hz, size_t channels) {
        if (!playing_.load(std::memory_order_acquire) || sample_rate_hz <= 0 || channels == 0 ||
            output.size() % channels != 0)
            return;
        std::scoped_lock lock(mutex_);
        const bool has_soundboard = soundboard_position_ < soundboard_.size();
        const bool has_clip = position_ < clip_.size();
        const bool has_ring = ring_position_ < ring_end_;

        // Fast path: 1:1 mono mixing without resampling via SIMD sysaudio::mix_add_s16.
        if (channels == 1) {
            if (has_soundboard && !has_clip && !has_ring && sample_rate_hz == soundboard::kSampleRate &&
                soundboard_position_ == std::floor(soundboard_position_)) {
                const auto pos = static_cast<size_t>(soundboard_position_);
                const size_t count = std::min(output.size(), soundboard_.size() - pos);
                sysaudio::mix_add_s16(output.first(count),
                                      std::span<const int16_t>(soundboard_).subspan(pos, count),
                                      soundboard_volume_);
                soundboard_position_ += static_cast<double>(count);
                playing_.store(soundboard_position_ < soundboard_.size(), std::memory_order_release);
                return;
            }
            if (has_clip && !has_soundboard && !has_ring && sample_rate_hz == detail::kNotificationSampleRateHz &&
                position_ == std::floor(position_)) {
                const auto pos = static_cast<size_t>(position_);
                const size_t count = std::min(output.size(), clip_.size() - pos);
                sysaudio::mix_add_s16(output.first(count), clip_.subspan(pos, count), volume_);
                position_ += static_cast<double>(count);
                if (position_ >= clip_.size()) {
                    clip_ = {};
                }
                playing_.store(position_ < clip_.size(), std::memory_order_release);
                return;
            }
        }

        const double step = static_cast<double>(detail::kNotificationSampleRateHz) / sample_rate_hz;
        const double soundboard_step = static_cast<double>(soundboard::kSampleRate) / sample_rate_hz;
        for (size_t frame = 0; frame < output.size() / channels; ++frame) {
            double mixed = 0;
            if (soundboard_position_ < soundboard_.size()) {
                const auto index = static_cast<size_t>(soundboard_position_);
                const auto next = std::min(index + 1, soundboard_.size() - 1);
                const double fraction = soundboard_position_ - static_cast<double>(index);
                mixed +=
                    (soundboard_[index] + (soundboard_[next] - soundboard_[index]) * fraction) * soundboard_volume_;
                soundboard_position_ += soundboard_step;
            }
            if (position_ < clip_.size()) {
                const auto index = static_cast<size_t>(position_);
                const auto next = std::min(index + 1, clip_.size() - 1);
                const double fraction = position_ - static_cast<double>(index);
                mixed += (clip_[index] + (clip_[next] - clip_[index]) * fraction) * volume_;
                position_ += step;
            }
            if (ring_position_ < ring_end_) {
                const auto clip = ring_clip_;
                const auto at = static_cast<size_t>(ring_position_);
                const auto index = at % clip.size();
                const auto next = (index + 1) % clip.size();
                const double fraction = ring_position_ - static_cast<double>(at);
                mixed += (clip[index] + (clip[next] - clip[index]) * fraction) * ring_volume_;
                ring_position_ += step;
            }
            for (size_t channel = 0; channel < channels; ++channel) {
                auto& sample = output[frame * channels + channel];
                sample = static_cast<int16_t>(std::clamp(std::lround(sample + mixed),
                                                         static_cast<long>(std::numeric_limits<int16_t>::min()),
                                                         static_cast<long>(std::numeric_limits<int16_t>::max())));
            }
        }
        if (position_ >= clip_.size()) {
            clip_ = {};
        }
        playing_.store(position_ < clip_.size() || ring_position_ < ring_end_ ||
                           soundboard_position_ < soundboard_.size(),
                       std::memory_order_release);
    }
} // namespace driscord::media
