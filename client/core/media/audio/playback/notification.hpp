#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <vector>

namespace driscord::media {

    enum class NotificationSound
    {
        ChannelJoin,
        ChannelLeave,
        StreamJoin,
        StreamLeave,
        StreamStart,
        StreamEnd,
        MicrophoneMute,
        MicrophoneUnmute,
        Deafen,
        Undeafen,
        Message,
    };

    enum class Ringtone
    {
        Incoming,
        Outgoing,
    };

    class NotificationPlayer final {
    public:
        std::chrono::milliseconds play(NotificationSound sound, float volume);
        std::chrono::milliseconds
        ring(float volume, std::chrono::milliseconds duration, Ringtone tone = Ringtone::Incoming);
        void stop_ringing();
        void play_soundboard(std::vector<int16_t> samples, float volume);
        void set_soundboard_volume(float volume);
        void stop_soundboard();
        void mix(std::span<int16_t> samples, int sample_rate_hz, size_t channels);
        [[nodiscard]] bool playing() const;

    private:
        std::mutex mutex_;
        std::atomic<bool> playing_{false};
        std::span<const int16_t> clip_;
        double position_ = 0;
        float volume_ = 0;
        std::span<const int16_t> ring_clip_;
        double ring_position_ = 0;
        double ring_end_ = 0;
        float ring_volume_ = 0;
        std::vector<int16_t> soundboard_;
        double soundboard_position_ = 0;
        float soundboard_volume_ = 1;
    };

} // namespace driscord::media
