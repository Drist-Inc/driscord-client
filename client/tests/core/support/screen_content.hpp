#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace test_util {

    class MovingNoise {
    public:
        MovingNoise(int width, int height, uint32_t seed, int detail_bits, int grain_bits);

        [[nodiscard]] std::span<const uint8_t> render(std::size_t frame_index);

    private:
        int width_;
        int height_;
        std::vector<uint32_t> texture_;
        std::vector<uint32_t> frame_;
        std::vector<uint32_t> grain_;
        uint32_t grain_mask_;
    };

    [[nodiscard]] std::vector<uint8_t>
    scrolling_text_frame(int width, int height, std::size_t frame_index, int scroll_px_per_frame = 2);

    [[nodiscard]] std::vector<uint8_t>
    sliding_blocks_frame(int width, int height, std::size_t frame_index, std::size_t slide_period = 90);

    [[nodiscard]] std::vector<uint8_t> static_terminal_frame(int width, int height, std::size_t frame_index);

    [[nodiscard]] std::vector<uint8_t> desktop_window_frame(int width, int height, std::size_t frame_index);

} // namespace test_util
