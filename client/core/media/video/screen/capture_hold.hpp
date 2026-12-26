#pragma once

#include "media/media_config.hpp"
#include "utils/metrics.hpp"

#include <dcapture/pacing.hpp>

#include <chrono>
#include <optional>

namespace driscord::media {

    class CaptureHold {
    public:
        using Clock = utils::MetricsClock;

        static constexpr auto kStallAfter = kCaptureStallAfter;
        static constexpr auto kRetryEvery = kCaptureRetryEvery;

        explicit CaptureHold(Clock::time_point start);

        void on_live(Clock::time_point now);

        void on_hidden();

        void on_secure_desktop();

        void on_unavailable(Clock::time_point now);

        [[nodiscard]] bool paused() const;

        [[nodiscard]] bool should_probe(Clock::time_point now);

        [[nodiscard]] bool should_repeat(Clock::time_point now);

        [[nodiscard]] std::optional<Clock::time_point> next_deadline(Clock::time_point now,
                                                                     bool include_probe = true) const;

    private:
        ::dcapture::CaptureHold hold_;
    };

    class CaptureHeartbeat {
    public:
        using Clock = CaptureHold::Clock;

        CaptureHeartbeat();

        void reset();
        void on_frame(Clock::time_point now);
        [[nodiscard]] bool should_repeat(Clock::time_point now,
                                         Clock::duration next_capture = Clock::duration::zero(),
                                         bool refresh_requested = false) const;

    private:
        ::dcapture::CaptureHeartbeat heartbeat_;
    };

} // namespace driscord::media
