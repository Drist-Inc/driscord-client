#include "media/video/camera/mode.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <vector>

namespace {

    using driscord::media::CameraMode;
    using driscord::media::CameraModeFormat;
    using driscord::media::pick_camera_mode;

    constexpr auto kRaw = CameraModeFormat::Raw;
    constexpr auto kJpeg = CameraModeFormat::Jpeg;
    constexpr auto kOther = CameraModeFormat::Other;

    std::optional<std::size_t> pick(const std::vector<CameraMode>& modes) { return pick_camera_mode(modes); }

    TEST(CameraMode, ACameraOpensRawAt720pWhenItCan) {
        EXPECT_EQ(pick({
                      {kJpeg, 1280, 720, 30},
                      {kRaw, 1920, 1080, 5},
                      {kRaw, 640, 480, 30},
                      {kRaw, 1280, 720, 10},
                      {kRaw, 1280, 720, 30},
                      {kRaw, 1280, 720, 60},
                  }),
                  4u);
    }

    TEST(CameraMode, JpegWhenRawIsTooSlow) {
        EXPECT_EQ(pick({
                      {kRaw, 1280, 720, 10},
                      {kJpeg, 1920, 1080, 30},
                      {kJpeg, 1280, 720, 30},
                      {kJpeg, 640, 360, 30},
                  }),
                  2u);
    }

    TEST(CameraMode, TheBestRawWhenNothingIsSmooth) {
        EXPECT_EQ(pick({
                      {kRaw, 640, 480, 15},
                      {kRaw, 1280, 720, 10},
                      {kRaw, 1920, 1080, 5},
                  }),
                  1u);
        EXPECT_FALSE(pick({{kRaw, 1920, 1080, 30}}));
        EXPECT_FALSE(pick({{kJpeg, 1280, 720, 15}}));
        EXPECT_FALSE(pick({{kOther, 1280, 720, 30}}));
        EXPECT_FALSE(pick({}));
    }

    TEST(CameraMode, AtOneSizeTheFasterWins) {
        EXPECT_EQ(pick({
                      {kRaw, 640, 480, 24},
                      {kRaw, 640, 480, 25},
                      {kOther, 1280, 720, 30},
                  }),
                  1u);
        EXPECT_EQ(pick({
                      {kRaw, 640, 480, 15},
                      {kRaw, 640, 480, 20},
                  }),
                  1u);
    }

} // namespace
