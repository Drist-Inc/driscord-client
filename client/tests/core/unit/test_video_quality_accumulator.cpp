#include "video_quality.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <vector>

namespace {

    using namespace std::chrono_literals;

    constexpr int kWidth = 320;
    constexpr int kHeight = 180;

    TEST(VideoQualityAccumulator, IdentityPlaybackScoresCleanly) {
        test_util::ReferenceFrameStore references(200);
        const auto base = std::chrono::steady_clock::now();
        std::vector<test_util::I420Frame> frames;
        for (uint32_t i = 0; i < 60; ++i) {
            auto frame = test_util::marked_frame(kWidth, kHeight, i);
            references.add(i, frame, base + i * 33'333us);
            frames.push_back(std::move(frame));
        }

        test_util::VideoQualityAccumulator accumulator(references, kWidth, kHeight);
        for (uint32_t i = 0; i < 60; ++i) {
            accumulator.on_decoded(frames[i].view(), base + i * 33'333us + 40ms);
        }
        const auto report = accumulator.report();
        EXPECT_EQ(report.compared_frames, 60u);
        EXPECT_EQ(report.undecodable_markers, 0u);
        EXPECT_DOUBLE_EQ(report.psnr_mean, test_util::kPsnrCapDb);
        EXPECT_GT(report.ssim_min, 0.999);
        EXPECT_EQ(report.dropped_frames, 0u);
        ASSERT_EQ(report.e2e_delay_ms.size(), 60u);
        EXPECT_NEAR(report.e2e_delay_ms.front(), 40.0, 0.5);
    }

    TEST(VideoQualityAccumulator, CountsDroppedIndexSpan) {
        test_util::ReferenceFrameStore references(200);
        const auto base = std::chrono::steady_clock::now();
        std::vector<test_util::I420Frame> frames;
        for (uint32_t i = 0; i < 90; ++i) {
            auto frame = test_util::marked_frame(kWidth, kHeight, i);
            references.add(i, frame, base + i * 33'333us);
            frames.push_back(std::move(frame));
        }

        test_util::VideoQualityAccumulator accumulator(references, kWidth, kHeight);
        for (uint32_t i = 0; i < 90; ++i) {
            if (i >= 30 && i < 40) {
                continue;
            }
            accumulator.on_decoded(frames[i].view(), base + i * 33'333us);
        }
        const auto report = accumulator.report();
        EXPECT_EQ(report.compared_frames, 80u);
        EXPECT_EQ(report.dropped_frames, 10u);
    }

    TEST(VideoQualityAccumulator, DegradedPixelsLowerPsnrNotIdentity) {
        test_util::ReferenceFrameStore references(10);
        const auto base = std::chrono::steady_clock::now();
        auto pristine = test_util::marked_frame(kWidth, kHeight, 3);
        references.add(3, pristine, base);

        auto degraded = pristine;
        for (size_t i = kWidth * 70; i + 1 < degraded.y.size(); i += 2) {
            degraded.y[i] = static_cast<uint8_t>((degraded.y[i] + degraded.y[i + 1]) / 2);
            degraded.y[i + 1] = degraded.y[i];
        }
        test_util::VideoQualityAccumulator accumulator(references, kWidth, kHeight);
        accumulator.on_decoded(degraded.view(), base + 50ms);
        const auto report = accumulator.report();
        EXPECT_EQ(report.compared_frames, 1u);
        EXPECT_LT(report.psnr_mean, test_util::kPsnrCapDb);
        EXPECT_GT(report.psnr_mean, 20.0);
        EXPECT_LT(report.ssim_mean, 1.0);
        EXPECT_LT(report.content_psnr_min, test_util::kPsnrCapDb);
    }

} // namespace
