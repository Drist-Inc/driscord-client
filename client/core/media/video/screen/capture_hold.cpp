#include "media/video/screen/capture_hold.hpp"

namespace driscord::media {
    static_assert(std::is_same_v<CaptureHold::Clock, ::dcapture::Clock>,
                  "CaptureHold::Clock must match dcapture::Clock");

    CaptureHold::CaptureHold(Clock::time_point start)
        : hold_(start, kStallAfter, kRetryEvery) {}

    void CaptureHold::on_live(Clock::time_point now) { hold_.on_live(now); }

    void CaptureHold::on_hidden() { hold_.on_hidden(); }

    void CaptureHold::on_secure_desktop() { hold_.on_secure_desktop(); }

    void CaptureHold::on_unavailable(Clock::time_point now) { hold_.on_unavailable(now); }

    bool CaptureHold::paused() const { return hold_.paused(); }

    bool CaptureHold::should_probe(Clock::time_point now) { return hold_.should_probe(now); }

    bool CaptureHold::should_repeat(Clock::time_point now) { return hold_.should_repeat(now); }

    std::optional<CaptureHold::Clock::time_point> CaptureHold::next_deadline(Clock::time_point now,
                                                                             bool include_probe) const {
        return hold_.next_deadline(now, include_probe);
    }

    CaptureHeartbeat::CaptureHeartbeat()
        : heartbeat_(kCaptureIdleRepeatEvery) {}

    void CaptureHeartbeat::reset() { heartbeat_.reset(); }

    void CaptureHeartbeat::on_frame(Clock::time_point now) { heartbeat_.on_frame(now); }

    bool
    CaptureHeartbeat::should_repeat(Clock::time_point now, Clock::duration next_capture, bool refresh_requested) const {
        return heartbeat_.should_repeat(now, next_capture, refresh_requested);
    }

} // namespace driscord::media
