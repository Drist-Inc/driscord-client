#pragma once

#include "utils/log.hpp"

#include <cstdint>
#include <string_view>

namespace driscord::media {

    enum class StartResult
    {
        Started,
        StartedWithoutAudio,
        Overtaken,
        NoSession,
        Failed,
    };

    std::string_view to_string(StartResult result);

    class StartRequests final {
    public:
        [[nodiscard]] uint64_t request() noexcept;
        [[nodiscard]] uint64_t latest() const noexcept;
        [[nodiscard]] bool overtaken(uint64_t request) const noexcept;

    private:
        uint64_t latest_ = 0;
    };

} // namespace driscord::media
