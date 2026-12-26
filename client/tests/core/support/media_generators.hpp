#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <thread>
#include <utility>
#include <vector>

namespace test_util {

    constexpr int kScreenWidth = 320;
    constexpr int kScreenHeight = 180;

    inline std::vector<int16_t>
    make_tone_frame(double frequency_hz, size_t frame_index, int amplitude = 12'000, int sample_rate_hz = 48'000) {
        const size_t samples_per_frame = static_cast<size_t>(sample_rate_hz / 100);
        std::vector<int16_t> result(samples_per_frame);
        const size_t offset = frame_index * samples_per_frame;
        for (size_t i = 0; i < samples_per_frame; ++i) {
            result[i] = static_cast<int16_t>(
                std::lround(amplitude * std::sin(2.0 * std::numbers::pi * frequency_hz *
                                                 static_cast<double>(offset + i) / sample_rate_hz)));
        }
        return result;
    }

    inline std::vector<int16_t> interleave_stereo(std::span<const int16_t> left, std::span<const int16_t> right) {
        std::vector<int16_t> result(2 * std::min(left.size(), right.size()));
        for (size_t i = 0; i < result.size() / 2; ++i) {
            result[2 * i] = left[i];
            result[2 * i + 1] = right[i];
        }
        return result;
    }

    class NoiseSource {
    public:
        explicit NoiseSource(uint32_t seed = 1)
            : rng_(seed) {}

        std::vector<int16_t> frame(double rms_dbfs, int sample_rate_hz = 48'000) {
            std::normal_distribution<double> sample(0.0, 32768.0 * std::pow(10.0, rms_dbfs / 20.0));
            std::vector<int16_t> result(static_cast<size_t>(sample_rate_hz / 100));
            for (auto& value : result) {
                value = static_cast<int16_t>(std::clamp(std::lround(sample(rng_)),
                                                        long{std::numeric_limits<int16_t>::min()},
                                                        long{std::numeric_limits<int16_t>::max()}));
            }
            return result;
        }

    private:
        std::mt19937 rng_;
    };

    class VoicedSource {
    public:
        std::vector<int16_t> frame(double peak = 8'000.0, int sample_rate_hz = 48'000) {
            constexpr double kFormants[][2] = {{700.0, 130.0}, {1'220.0, 70.0}, {2'600.0, 160.0}};
            std::vector<int16_t> result(static_cast<size_t>(sample_rate_hz / 100));
            for (auto& value : result) {
                const double t = static_cast<double>(sample_) / sample_rate_hz;
                const double pitch = 130.0 + 30.0 * std::sin(2.0 * std::numbers::pi * 1.5 * t);
                phase_ += 2.0 * std::numbers::pi * pitch / sample_rate_hz;
                double voice = 0.0;
                double weights = 0.0;
                for (int harmonic = 1; pitch * harmonic < 3'800.0; ++harmonic) {
                    const double f = pitch * harmonic;
                    double weight = 0.2;
                    for (const auto& [centre, width] : kFormants) {
                        weight += 1.0 / (1.0 + std::pow((f - centre) / width, 2.0));
                    }
                    weight /= harmonic;
                    voice += weight * std::sin(harmonic * phase_);
                    weights += weight;
                }
                const double syllable = 0.5 * (1.0 - std::cos(2.0 * std::numbers::pi * 4.0 * t));
                value = static_cast<int16_t>(std::lround(peak * syllable * voice / weights));
                ++sample_;
            }
            return result;
        }

    private:
        size_t sample_ = 0;
        double phase_ = 0.0;
    };

    class NoisySpeech {
    public:
        explicit NoisySpeech(double room_dbfs, double peak = 8'000.0)
            : room_dbfs_(room_dbfs)
            , peak_(peak) {}

        std::vector<int16_t> operator()() {
            auto frame = voice_.frame(peak_);
            const auto noise = room_.frame(room_dbfs_);
            for (size_t i = 0; i < frame.size(); ++i) {
                frame[i] = static_cast<int16_t>(frame[i] + noise[i]);
            }
            return frame;
        }

    private:
        VoicedSource voice_;
        NoiseSource room_;
        double room_dbfs_;
        double peak_;
    };

    inline std::vector<uint8_t> make_bgra_frame(int width, int height, uint8_t seed, size_t frame_index) {
        std::vector<uint8_t> result(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const size_t offset =
                    (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4;
                result[offset] = static_cast<uint8_t>(seed + (x + static_cast<int>(frame_index)) % 97);
                result[offset + 1] = static_cast<uint8_t>(seed / 2 + (y + static_cast<int>(frame_index)) % 83);
                result[offset + 2] = static_cast<uint8_t>(220 - seed / 2 + (x / 8 + y / 8) % 31);
                result[offset + 3] = 255;
            }
        }
        return result;
    }

    class FramePacer {
    public:
        static constexpr std::chrono::microseconds kFrameInterval{33'333};
        static constexpr std::chrono::milliseconds kPause{33};

        FramePacer()
            : start_us_(std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count()) {}

        [[nodiscard]] int64_t timestamp_us(size_t frame) const {
            return start_us_ + static_cast<int64_t>(frame) * kFrameInterval.count();
        }

        static void pause() { std::this_thread::sleep_for(kPause); }

        template<typename Session, typename MakeFrame, typename KeepGoing>
        size_t feed(Session& screen,
                    int width,
                    int height,
                    size_t max_frames,
                    MakeFrame&& make_frame,
                    KeepGoing&& keep_going) const {
            size_t accepted = 0;
            for (size_t frame = 0; frame < max_frames && keep_going(frame); ++frame) {
                const auto bgra = make_frame(frame);
                accepted += screen.submit_bgra_frame(bgra, width, height, width * 4, timestamp_us(frame));
                pause();
            }
            return accepted;
        }

    private:
        int64_t start_us_;
    };

    class BackgroundFeed {
    public:
        template<typename Session, typename MakeFrame>
        BackgroundFeed(Session& screen, int width, int height, MakeFrame make_frame)
            : thread_([this, &screen, width, height, make_frame = std::move(make_frame)] {
                const FramePacer pacer;
                (void)
                    pacer.feed(screen, width, height, std::numeric_limits<size_t>::max(), make_frame, [this](size_t) {
                        return running_.load();
                    });
            }) {}

        ~BackgroundFeed() { stop(); }

        BackgroundFeed(const BackgroundFeed&) = delete;
        BackgroundFeed& operator=(const BackgroundFeed&) = delete;

        void stop() {
            running_ = false;
            if (thread_.joinable()) {
                thread_.join();
            }
        }

    private:
        std::atomic<bool> running_{true};
        std::thread thread_;
    };

} // namespace test_util
