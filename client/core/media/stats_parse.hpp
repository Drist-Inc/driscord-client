#pragma once

#include "media/stats.hpp"

#include "api/stats/rtc_stats_report.h"

namespace driscord::media::detail {

    [[nodiscard]] SessionStats parse_session_stats(const webrtc::RTCStatsReport& report);

}
