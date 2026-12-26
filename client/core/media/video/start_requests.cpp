#include "media/video/start_requests.hpp"

namespace driscord::media {

    uint64_t StartRequests::request() noexcept { return ++latest_; }

    uint64_t StartRequests::latest() const noexcept { return latest_; }

    bool StartRequests::overtaken(uint64_t request) const noexcept { return request != latest_; }

    std::string_view to_string(StartResult result) {
        switch (result) {
            case StartResult::Started:
                return "started";
            case StartResult::StartedWithoutAudio:
                return "started without audio";
            case StartResult::Overtaken:
                return "overtaken";
            case StartResult::NoSession:
                return "no session";
            case StartResult::Failed:
                return "failed";
        }
        LOG_ERROR() << "Start: unknown result " << static_cast<int>(result);
        return "unknown";
    }
} // namespace driscord::media
