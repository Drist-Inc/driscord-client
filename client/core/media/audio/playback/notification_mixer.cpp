#include "media/audio/playback/notification_mixer.hpp"

#include "api/make_ref_counted.h"
#include "modules/audio_mixer/audio_mixer_impl.h"

#include <map>
#include <mutex>
#include <utility>

namespace driscord::media::detail {
    namespace {
        // WebRTC calls the remote track's audio sink on the pulling thread, before
        // applying its output gain. A source may be reused, and SSRCs can collide
        // across peer connections, so require a fresh identification on each pull.
        thread_local uint64_t pulled_session = 0;
        thread_local uint64_t selected_session = 0;

        class SessionSource final : public webrtc::AudioMixer::Source {
        public:
            explicit SessionSource(Source& source)
                : source_(source) {}

            int Ssrc() const override { return source_.Ssrc(); }
            int PreferredSampleRate() const override { return source_.PreferredSampleRate(); }
            AudioFrameInfo GetAudioFrameWithInfo(int rate, webrtc::AudioFrame* frame) override {
                pulled_session = 0;
                const auto result = source_.GetAudioFrameWithInfo(rate, frame);
                if (result != AudioFrameInfo::kNormal || (pulled_session && pulled_session == selected_session))
                    return result;
                frame->Mute();
                return AudioFrameInfo::kMuted;
            }

        private:
            Source& source_;
        };

        class NotificationMixer : public webrtc::AudioMixer {
        public:
            NotificationMixer(std::shared_ptr<NotificationPlayer> player, std::shared_ptr<PlaybackSelection> playback)
                : player_(std::move(player))
                , playback_(std::move(playback))
                , mixer_(webrtc::AudioMixerImpl::Create()) {}

            bool AddSource(Source* source) override {
                SessionSource* wrapper;
                {
                    std::scoped_lock lock(mutex_);
                    const auto [it, added] = sources_.try_emplace(source, *source);
                    if (!added)
                        return false;
                    wrapper = &it->second;
                }
                if (mixer_->AddSource(wrapper))
                    return true;
                std::scoped_lock lock(mutex_);
                sources_.erase(source);
                return false;
            }

            void RemoveSource(Source* source) override {
                SessionSource* wrapper;
                {
                    std::scoped_lock lock(mutex_);
                    const auto it = sources_.find(source);
                    if (it == sources_.end())
                        return;
                    wrapper = &it->second;
                }
                mixer_->RemoveSource(wrapper);
                std::scoped_lock lock(mutex_);
                sources_.erase(source);
            }

            void Mix(size_t channels, webrtc::AudioFrame* frame) override {
                playback_->begin_block();
                mixer_->Mix(channels, frame);
                playback_->end_block();
                const auto samples = frame->mutable_data(frame->samples_per_channel_, frame->num_channels_);
                player_->mix(samples.data(), frame->sample_rate_hz_, frame->num_channels_);
            }

        private:
            const std::shared_ptr<NotificationPlayer> player_;
            const std::shared_ptr<PlaybackSelection> playback_;
            std::mutex mutex_;
            std::map<Source*, SessionSource> sources_;
            const webrtc::scoped_refptr<webrtc::AudioMixer> mixer_;
        };
    } // namespace

    uint64_t PlaybackSelection::new_session() { return next_.fetch_add(1, std::memory_order_relaxed); }

    void PlaybackSelection::select(uint64_t session) {
        selected_.store(session);
        // Only the control worker waits. An idle device needs no acknowledgement.
        auto mixing = Block::Mixing;
        if (block_.compare_exchange_strong(mixing, Block::Switching))
            block_.wait(Block::Switching);
    }

    void PlaybackSelection::release(uint64_t session) { selected_.compare_exchange_strong(session, 0); }

    void PlaybackSelection::begin_block() {
        block_.store(Block::Mixing);
        selected_session = selected_.load();
    }

    void PlaybackSelection::end_block() {
        selected_session = 0;
        if (block_.exchange(Block::Idle) == Block::Switching)
            block_.notify_all();
    }

    bool identify_playback_source(uint64_t session) {
        pulled_session = session;
        return selected_session == session;
    }

    webrtc::scoped_refptr<webrtc::AudioMixer> notification_mixer(std::shared_ptr<NotificationPlayer> player,
                                                                 std::shared_ptr<PlaybackSelection> playback) {
        return webrtc::make_ref_counted<NotificationMixer>(std::move(player), std::move(playback));
    }
} // namespace driscord::media::detail
