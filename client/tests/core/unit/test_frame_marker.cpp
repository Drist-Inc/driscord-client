#include "frame_marker.hpp"
#include "video_quality.hpp"

#include "libyuv/scale.h"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

    constexpr int kWidth = 320;
    constexpr int kHeight = 180;

    TEST(FrameMarker, RoundTripsThroughI420) {
        for (const uint32_t index : {0u, 1u, 255u, 12'345u, 65'535u}) {
            const auto frame = test_util::marked_frame(kWidth, kHeight, index);
            const auto marker = test_util::decode_frame_marker(frame.view(), kWidth, kHeight);
            ASSERT_TRUE(marker.has_value()) << "index " << index;
            EXPECT_EQ(marker->frame_index, index);
        }
    }

    TEST(FrameMarker, SurvivesAHalfResolutionDownscale) {
        const uint32_t index = 4'242;
        const auto full = test_util::marked_frame(kWidth, kHeight, index);

        test_util::I420Frame half;
        half.width = kWidth / 2;
        half.height = kHeight / 2;
        half.y.resize(static_cast<size_t>(half.width) * half.height);
        const size_t chroma = static_cast<size_t>((half.width + 1) / 2) * static_cast<size_t>((half.height + 1) / 2);
        half.u.resize(chroma);
        half.v.resize(chroma);
        libyuv::I420Scale(full.y.data(),
                          full.y_stride(),
                          full.u.data(),
                          full.chroma_stride(),
                          full.v.data(),
                          full.chroma_stride(),
                          full.width,
                          full.height,
                          half.y.data(),
                          half.y_stride(),
                          half.u.data(),
                          half.chroma_stride(),
                          half.v.data(),
                          half.chroma_stride(),
                          half.width,
                          half.height,
                          libyuv::kFilterBilinear);

        const auto marker = test_util::decode_frame_marker(half.view(), kWidth, kHeight);
        ASSERT_TRUE(marker.has_value());
        EXPECT_EQ(marker->frame_index, index);
    }

} // namespace
