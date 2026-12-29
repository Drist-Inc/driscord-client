#pragma once

#include "media/audio/system/capture.hpp"
#include "media/media_config.hpp"

#include "api/audio/echo_control.h"
#include "utils/delayed_worker.hpp"
#include "utils/metrics.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace driscord::media::detail {

    class EchoReference final {
    public:
        using Clock = utils::MetricsClock;
        using Frame = std::array<int16_t, kFramesPer10ms * kSystemAudioChannels>;
        struct Snapshot {
            Snapshot();

            bool available = false;
            bool muted = false;
            uint64_t epoch = 0;
            uint64_t capture_epoch = 0;
            uint64_t cursor = 0;
            std::vector<Frame> frames;
        };

        bool submit(std::span<const int16_t> samples, Clock::time_point now = Clock::now());
        void read(Snapshot& snapshot, Clock::time_point now = Clock::now()) const;
        void reset();
        bool set_enabled(bool enabled);
        void set_muted(bool muted);
        bool enabled() const;

    private:
        struct Entry {
            Clock::time_point at;
            Frame samples;
        };
        mutable std::mutex mutex_;
        std::array<Entry, kEchoReferenceFrames> frames_{};
        size_t used_ = 0;
        uint64_t serial_ = 0;
        uint64_t epoch_ = 0;
        uint64_t capture_epoch_ = 0;
        bool muted_ = false;
        std::atomic<bool> enabled_{true};
    };

    std::unique_ptr<webrtc::EchoControlFactory> make_echo_control_factory(std::shared_ptr<EchoReference> reference,
                                                                          bool respect_mute);

    class EchoReferenceCapture final {
    public:
        EchoReferenceCapture(std::shared_ptr<EchoReference> reference,
                             bool follows_output_changes,
                             std::function<std::unique_ptr<SystemAudioCapture>()> capture_factory = {});
        ~EchoReferenceCapture();
        void update(std::optional<std::string> output_device, bool reopen = false);
        void refresh(std::optional<std::string> output_device);

    private:
        void open(uint64_t request, const std::string& output_device);
        struct Request {
            std::mutex mutex;
            uint64_t serial = 0;
        };
        const std::shared_ptr<EchoReference> reference_;
        const std::shared_ptr<Request> request_;
        const bool follows_output_changes_;
        const std::function<std::unique_ptr<SystemAudioCapture>()> capture_factory_;
        utils::DelayedWorker worker_;
        std::unique_ptr<SystemAudioCapture> capture_;
        std::optional<std::string> output_device_;
    };

} // namespace driscord::media::detail
