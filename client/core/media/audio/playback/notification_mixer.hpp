#pragma once

#include "api/audio/audio_mixer.h"
#include "api/scoped_refptr.h"
#include "media/audio/playback/notification.hpp"

#include <atomic>
#include <cstdint>
#include <memory>

namespace driscord::media::detail {

    class PlaybackSelection final {
    public:
        [[nodiscard]] uint64_t new_session();
        void select(uint64_t session);
        void release(uint64_t session);

        void begin_block();
        void end_block();

    private:
        enum class Block
        {
            Idle,
            Mixing,
            Switching
        };
        std::atomic<Block> block_{Block::Idle};
        std::atomic<uint64_t> selected_{0};
        std::atomic<uint64_t> next_{1};
    };

    // Called synchronously by the track tap inside the native mixer's source pull.
    // Returns whether this session owns the current render block.
    bool identify_playback_source(uint64_t session);

    [[nodiscard]] webrtc::scoped_refptr<webrtc::AudioMixer>
    notification_mixer(std::shared_ptr<NotificationPlayer> player, std::shared_ptr<PlaybackSelection> playback);

} // namespace driscord::media::detail
