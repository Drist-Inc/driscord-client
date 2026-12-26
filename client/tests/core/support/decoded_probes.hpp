#pragma once

#include "wait_helpers.hpp"

#include "media/types.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace test_util {

    struct ToneObservation {
        size_t frames = 0;
        size_t non_silent_samples = 0;
        int sample_rate_hz = 0;
        size_t channels = 0;
        size_t positive_crossings = 0;
        size_t analyzed_samples = 0;
        int last_polarity = 0;

        [[nodiscard]] double estimated_frequency_hz() const {
            return analyzed_samples == 0 ? 0.0
                                         : static_cast<double>(positive_crossings) * sample_rate_hz /
                                               static_cast<double>(analyzed_samples);
        }

        void add(const driscord::media::DecodedAudioFrameView& frame, size_t non_silent) {
            ++frames;
            non_silent_samples += non_silent;
            sample_rate_hz = frame.sample_rate_hz;
            channels = frame.channels;
            for (size_t i = 0; i < frame.samples.size(); i += frame.channels) {
                const int sample = frame.samples[i];
                int polarity = last_polarity;
                if (sample > 500) {
                    polarity = 1;
                } else if (sample < -500) {
                    polarity = -1;
                }
                if (last_polarity < 0 && polarity > 0) {
                    ++positive_crossings;
                }
                last_polarity = polarity;
                ++analyzed_samples;
            }
        }
    };

    class DecodedToneProbe {
    public:
        void observe(std::string_view mid, const driscord::media::DecodedAudioFrameView& frame) {
            const auto non_silent =
                static_cast<size_t>(std::count_if(frame.samples.begin(), frame.samples.end(), [](int16_t sample) {
                    return std::abs(static_cast<int>(sample)) > 100;
                }));
            if (non_silent == 0) {
                return;
            }
            {
                std::scoped_lock lock(mutex_);
                total_.add(frame, non_silent);
                by_mid_[std::string(mid)].add(frame, non_silent);
            }
            changed_.notify_all();
        }

        bool wait_for_frames(size_t minimum, std::chrono::milliseconds timeout = kDefaultTimeout) {
            std::unique_lock lock(mutex_);
            return changed_.wait_for(lock, timeout, [&] { return total_.frames >= minimum; });
        }

        bool
        wait_for_active_mids(size_t count, size_t minimum_frames, std::chrono::milliseconds timeout = kDefaultTimeout) {
            std::unique_lock lock(mutex_);
            return changed_.wait_for(lock, timeout, [&] {
                return static_cast<size_t>(
                           std::count_if(by_mid_.begin(), by_mid_.end(), [minimum_frames](const auto& item) {
                               return item.second.frames >= minimum_frames;
                           })) >= count;
            });
        }

        [[nodiscard]] ToneObservation total() const {
            std::scoped_lock lock(mutex_);
            return total_;
        }

        [[nodiscard]] std::map<std::string, ToneObservation> by_mid() const {
            std::scoped_lock lock(mutex_);
            return by_mid_;
        }

    private:
        mutable std::mutex mutex_;
        std::condition_variable changed_;
        ToneObservation total_;
        std::map<std::string, ToneObservation> by_mid_;
    };

    class DecodedLevelProbe {
    public:
        void observe(std::string_view mid, const driscord::media::DecodedAudioFrameView& frame) {
            double energy = 0.0;
            bool audible = false;
            for (const int16_t sample : frame.samples) {
                energy += static_cast<double>(sample) * sample;
                audible = audible || std::abs(static_cast<int>(sample)) > 100;
            }
            std::scoped_lock lock(mutex_);
            auto& level = by_mid_[std::string(mid)];
            level.energy += energy;
            level.samples += frame.samples.size();
            level.audible_frames += audible ? 1 : 0;
        }

        void reset() {
            std::scoped_lock lock(mutex_);
            by_mid_.clear();
        }

        [[nodiscard]] double rms_dbfs(const std::string& mid) const {
            std::scoped_lock lock(mutex_);
            const auto it = by_mid_.find(mid);
            if (it == by_mid_.end() || it->second.energy <= 0.0) {
                return -100.0;
            }
            const double rms = std::sqrt(it->second.energy / static_cast<double>(it->second.samples));
            return std::max(-100.0, 20.0 * std::log10(rms / 32768.0));
        }

        [[nodiscard]] size_t audible_frames(const std::string& mid) const {
            std::scoped_lock lock(mutex_);
            const auto it = by_mid_.find(mid);
            return it == by_mid_.end() ? 0 : it->second.audible_frames;
        }

    private:
        struct Level {
            double energy = 0.0;
            size_t samples = 0;
            size_t audible_frames = 0;
        };

        mutable std::mutex mutex_;
        std::map<std::string, Level> by_mid_;
    };

    class DecodedChannelLevelProbe {
    public:
        void observe(std::string_view mid, const driscord::media::DecodedAudioFrameView& frame) {
            if (frame.channels == 0) {
                return;
            }
            std::scoped_lock lock(mutex_);
            auto& stream = by_mid_[std::string(mid)];
            stream.channels = frame.channels;
            if (stream.energy.size() < frame.channels) {
                stream.energy.resize(frame.channels, 0.0);
            }
            for (size_t i = 0; i < frame.samples.size(); ++i) {
                const double sample = frame.samples[i];
                stream.energy[i % frame.channels] += sample * sample;
            }
            stream.samples_per_channel += frame.samples.size() / frame.channels;
        }

        void reset() {
            std::scoped_lock lock(mutex_);
            by_mid_.clear();
        }

        [[nodiscard]] std::string loudest_mid() const {
            std::scoped_lock lock(mutex_);
            std::string loudest;
            double loudest_energy = 0.0;
            for (const auto& [mid, stream] : by_mid_) {
                if (!stream.energy.empty() && stream.energy[0] > loudest_energy) {
                    loudest = mid;
                    loudest_energy = stream.energy[0];
                }
            }
            return loudest;
        }

        [[nodiscard]] size_t channels(const std::string& mid) const {
            std::scoped_lock lock(mutex_);
            const auto it = by_mid_.find(mid);
            return it == by_mid_.end() ? 0 : it->second.channels;
        }

        [[nodiscard]] double rms_dbfs(const std::string& mid, size_t channel) const {
            std::scoped_lock lock(mutex_);
            const auto it = by_mid_.find(mid);
            if (it == by_mid_.end() || channel >= it->second.energy.size() || it->second.energy[channel] <= 0.0 ||
                it->second.samples_per_channel == 0) {
                return -100.0;
            }
            const double rms =
                std::sqrt(it->second.energy[channel] / static_cast<double>(it->second.samples_per_channel));
            return std::max(-100.0, 20.0 * std::log10(rms / 32768.0));
        }

    private:
        struct Stream {
            size_t channels = 0;
            std::vector<double> energy;
            size_t samples_per_channel = 0;
        };

        mutable std::mutex mutex_;
        std::map<std::string, Stream> by_mid_;
    };

    class DecodedFrameCounter {
    public:
        void observe(const driscord::media::DecodedVideoFrameView& frame) {
            if (frame.width <= 0 || frame.height <= 0 || frame.y == nullptr) {
                return;
            }
            {
                std::scoped_lock lock(mutex_);
                ++frames_;
            }
            changed_.notify_all();
        }

        [[nodiscard]] size_t frames() const {
            std::scoped_lock lock(mutex_);
            return frames_;
        }

        bool wait_for_frames(size_t minimum, std::chrono::milliseconds timeout) {
            std::unique_lock lock(mutex_);
            return changed_.wait_for(lock, timeout, [&] { return frames_ >= minimum; });
        }

    private:
        mutable std::mutex mutex_;
        std::condition_variable changed_;
        size_t frames_ = 0;
    };

} // namespace test_util
