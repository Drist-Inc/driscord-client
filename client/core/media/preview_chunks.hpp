#pragma once

#include "utils/metrics.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::media::detail {
    inline constexpr size_t kPreviewChunkHeaderBytes = 16;

    [[nodiscard]] std::vector<std::string> preview_chunks(std::string_view jpeg, uint64_t frame_id);
    [[nodiscard]] std::string encode_preview_ack(uint64_t frame_id);
    [[nodiscard]] std::optional<uint64_t> decode_preview_ack(std::string_view bytes);

    class PreviewAssembler final {
    public:
        using Clock = utils::MetricsClock;

        [[nodiscard]] std::optional<std::string> receive(std::string_view chunk, Clock::time_point now);
        [[nodiscard]] uint64_t finished_frame_id() const { return finished_id_; }
        void reset();

    private:
        void discard();

        uint64_t newest_id_ = 0;
        uint64_t finished_id_ = 0;
        uint32_t total_ = 0;
        Clock::time_point started_at_{};
        std::string frame_;
    };
} // namespace driscord::media::detail
