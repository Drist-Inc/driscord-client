#include "media/video/gpu/frame_geometry.hpp"
#include "media/video/screen/capture_routes.hpp"

#include <array>

#include <gtest/gtest.h>

namespace driscord::media::detail { namespace {

    const TextureView kWhole{{0, 0, 3840, 2160}, 3840, 2160};

    TEST(FrameGeometry, Nv12FitIsEvenAndWithinTheLimit) {
        const auto fitted = fit_nv12_within(2561, 1441, 1920, 1080);
        EXPECT_EQ(fitted.width, 1918);
        EXPECT_EQ(fitted.height, 1080);
        const auto unlimited = fit_nv12_within(1365, 767, 0, 0);
        EXPECT_EQ(unlimited.width, 1364);
        EXPECT_EQ(unlimited.height, 766);
        const auto tiny = fit_nv12_within(1, 1, 0, 0);
        EXPECT_EQ(tiny.width, 2);
        EXPECT_EQ(tiny.height, 2);
    }

    TEST(FrameGeometry, ScalingAloneKeepsTheSourceRectangle) {
        const auto scaled = crop_and_scale(kWhole, {0, 0, 3840, 2160}, 1920, 1080);
        ASSERT_TRUE(scaled);
        EXPECT_EQ(scaled->source, kWhole.source);
        EXPECT_EQ(scaled->width, 1920);
        EXPECT_EQ(scaled->height, 1080);
    }

    TEST(FrameGeometry, ACropInScaledCoordinatesMapsBackToTheSource) {
        const auto half = crop_and_scale(kWhole, {0, 0, 3840, 2160}, 1920, 1080);
        ASSERT_TRUE(half);
        const auto corner = crop_and_scale(*half, {960, 540, 960, 540}, 480, 270);
        ASSERT_TRUE(corner);
        EXPECT_EQ(corner->source, (PixelRect{1920, 1080, 1920, 1080}));
        EXPECT_EQ(corner->width, 480);
        EXPECT_EQ(corner->height, 270);
    }

    TEST(FrameGeometry, CropsComposeFromTheirOwnOrigin) {
        const TextureView offset{{100, 50, 800, 600}, 400, 300};
        const auto cropped = crop_and_scale(offset, {200, 150, 200, 150}, 200, 150);
        ASSERT_TRUE(cropped);
        EXPECT_EQ(cropped->source, (PixelRect{500, 350, 400, 300}));
    }

    TEST(FrameGeometry, RoundingNeverEmptiesTheSourceRectangle) {
        const TextureView tiny{{0, 0, 3, 3}, 1000, 1000};
        const auto cropped = crop_and_scale(tiny, {500, 500, 1, 1}, 2, 2);
        ASSERT_TRUE(cropped);
        EXPECT_GE(cropped->source.width, 1);
        EXPECT_GE(cropped->source.height, 1);
    }

    TEST(FrameGeometry, InvalidRequestsAreRefused) {
        EXPECT_FALSE(crop_and_scale(kWhole, {0, 0, 3840, 2160}, 0, 1080));
        EXPECT_FALSE(crop_and_scale(kWhole, {0, 0, 0, 10}, 10, 10));
        EXPECT_FALSE(crop_and_scale(kWhole, {-1, 0, 10, 10}, 10, 10));
        EXPECT_FALSE(crop_and_scale(kWhole, {3800, 0, 100, 10}, 10, 10));
        EXPECT_FALSE(crop_and_scale(kWhole, {0, 2100, 10, 100}, 10, 10));
    }

    TEST(FrameGeometry, FitsWithinTheLimitKeepingTheAspectRatio) {
        const auto wide = fit_within(3840, 2160, 1280, 720);
        EXPECT_EQ(wide.width, 1280);
        EXPECT_EQ(wide.height, 720);
        const auto tall = fit_within(1000, 4000, 1280, 720);
        EXPECT_EQ(tall.width, 180);
        EXPECT_EQ(tall.height, 720);
        const auto small = fit_within(640, 360, 1280, 720);
        EXPECT_EQ(small.width, 640);
        EXPECT_EQ(small.height, 360);
    }

    TEST(FrameGeometry, SlotsAreHandedOutRoundRobinSkippingBusyOnes) {
        const std::array<bool, 4> busy{false, true, false, true};
        EXPECT_EQ(next_free_slot(busy, 0), 0U);
        EXPECT_EQ(next_free_slot(busy, 1), 2U);
        EXPECT_EQ(next_free_slot(busy, 3), 0U);
    }

    TEST(FrameGeometry, NoSlotWhenAllAreBusy) {
        const std::array<bool, 3> busy{true, true, true};
        EXPECT_FALSE(next_free_slot(busy, 0));
        EXPECT_FALSE(next_free_slot(std::span<const bool>{}, 0));
    }

    TEST(FrameGeometry, TexturesNeedADeviceAndWgc) {
        EXPECT_EQ(choose_capture_route(true, true, DesktopCaptureKind::Screen, WindowCaptureMethod::Wgc),
                  CaptureRoute::Textures);
        EXPECT_EQ(choose_capture_route(true, true, DesktopCaptureKind::Window, WindowCaptureMethod::Wgc),
                  CaptureRoute::Textures);
        EXPECT_EQ(choose_capture_route(false, true, DesktopCaptureKind::Screen, WindowCaptureMethod::Wgc),
                  CaptureRoute::Cpu);
        EXPECT_EQ(choose_capture_route(true, false, DesktopCaptureKind::Screen, WindowCaptureMethod::Wgc),
                  CaptureRoute::Cpu);
    }

    TEST(FrameGeometry, GdiWindowsAndPortalsStayOnTheCpuPath) {
        EXPECT_EQ(choose_capture_route(true, true, DesktopCaptureKind::Window, WindowCaptureMethod::Gdi),
                  CaptureRoute::Cpu);
        EXPECT_EQ(choose_capture_route(true, true, DesktopCaptureKind::Portal, WindowCaptureMethod::Wgc),
                  CaptureRoute::Cpu);
        EXPECT_EQ(choose_capture_route(true, true, DesktopCaptureKind::Screen, WindowCaptureMethod::Gdi),
                  CaptureRoute::Textures);
    }

    TEST(FrameGeometry, LocalPreviewGoesToTheGpuOnlyWhenCaptureAndRenderShareTheAdapter) {
        constexpr int64_t kAdapter = 0x0000'0001'0000'0a2bLL;
        EXPECT_EQ(choose_preview_route(PreviewMode::Bounded, kAdapter, kAdapter), PreviewRoute::Gpu);
        EXPECT_EQ(choose_preview_route(PreviewMode::FullResolution, kAdapter, kAdapter), PreviewRoute::Gpu);
        EXPECT_EQ(choose_preview_route(PreviewMode::Bounded, kAdapter, kAdapter + 1), PreviewRoute::Cpu);
        EXPECT_EQ(choose_preview_route(PreviewMode::FullResolution, kAdapter + 1, kAdapter), PreviewRoute::Cpu);
        EXPECT_EQ(choose_preview_route(PreviewMode::Bounded, kAdapter, 0), PreviewRoute::Cpu);
        EXPECT_EQ(choose_preview_route(PreviewMode::Bounded, 0, 0), PreviewRoute::Cpu);
    }

    TEST(FrameGeometry, RemotePreviewConsumersKeepTheCpuPath) {
        constexpr int64_t kAdapter = 7;
        for (const auto mode : {PreviewMode::Disabled, PreviewMode::Remote})
            EXPECT_EQ(choose_preview_route(mode, kAdapter, kAdapter), PreviewRoute::Cpu) << static_cast<int>(mode);
    }
}} // namespace driscord::media::detail
