#include "media/video/codecs/adapter_choice.hpp"
#include "media/video/codecs/factory.hpp"

#include "api/video_codecs/h264_profile_level_id.h"
#include "api/video_codecs/sdp_video_format.h"
#include "modules/video_coding/codecs/h264/include/h264.h"

#include <gtest/gtest.h>

#include <array>

namespace driscord::media::detail { namespace {
    constexpr uint32_t kIntel = 0x8086;
    constexpr uint32_t kAmd = 0x1002;

    webrtc::SdpVideoFormat h264(webrtc::H264Profile profile, const char* mode = "1") {
        return webrtc::CreateH264Format(profile, webrtc::H264Level::kLevel3_1, mode);
    }

    TEST(HardwareH264Formats, ConstrainedBaselineAndMainAtPacketizationModeOne) {
        EXPECT_TRUE(h264_hardware_format(h264(webrtc::H264Profile::kProfileConstrainedBaseline)));
        EXPECT_TRUE(h264_hardware_format(h264(webrtc::H264Profile::kProfileMain)));
        EXPECT_FALSE(h264_hardware_format(h264(webrtc::H264Profile::kProfileMain, "0")));
        EXPECT_FALSE(h264_hardware_format(h264(webrtc::H264Profile::kProfileHigh)));
        EXPECT_FALSE(h264_hardware_format(webrtc::SdpVideoFormat("VP8")));
    }

    TEST(AdapterChoice, NothingWithoutAdapters) { EXPECT_FALSE(choose_adapter({})); }

    TEST(AdapterChoice, NvidiaWithNvencWinsOverIntel) {
        const std::array adapters{AdapterCandidate{kIntel, 1, false, true},
                                  AdapterCandidate{kNvidiaVendor, 2, true, false}};
        const auto choice = choose_adapter(adapters);
        ASSERT_TRUE(choice);
        EXPECT_EQ(choice->index, 1U);
        EXPECT_EQ(choice->backend, HardwareBackend::Nvenc);
    }

    TEST(AdapterChoice, ExplicitMediaFoundationIncludesIntegratedAndNvidiaAdapters) {
        const std::array adapters{AdapterCandidate{kNvidiaVendor, 1, true, true},
                                  AdapterCandidate{kIntel, 2, false, true}};
        auto choice = choose_adapter(adapters, HardwareBackend::MediaFoundation);
        ASSERT_TRUE(choice);
        EXPECT_EQ(choice->index, 0U);
        EXPECT_EQ(choice->backend, HardwareBackend::MediaFoundation);
        choice = choose_adapter(std::span(adapters).subspan(1), HardwareBackend::Nvenc);
        EXPECT_FALSE(choice);
        choice = choose_adapter(std::span(adapters).subspan(1), HardwareBackend::MediaFoundation);
        ASSERT_TRUE(choice);
        EXPECT_EQ(choice->backend, HardwareBackend::MediaFoundation);
    }

    TEST(AdapterChoice, IntelQuickSyncWhenOnlyIntelEncodes) {
        const std::array adapters{AdapterCandidate{kIntel, 1, false, true}};
        const auto choice = choose_adapter(adapters);
        ASSERT_TRUE(choice);
        EXPECT_EQ(choice->index, 0U);
        EXPECT_EQ(choice->backend, HardwareBackend::MediaFoundation);
    }

    TEST(AdapterChoice, NvidiaWithoutNvencFallsBackToAnotherAdapter) {
        const std::array adapters{AdapterCandidate{kNvidiaVendor, 1, false, true},
                                  AdapterCandidate{kIntel, 2, false, true}};
        const auto choice = choose_adapter(adapters);
        ASSERT_TRUE(choice);
        EXPECT_EQ(choice->index, 1U);
        EXPECT_EQ(choice->backend, HardwareBackend::MediaFoundation);
    }

    TEST(AdapterChoice, NvidiaMediaFoundationTransformIsIgnored) {
        const std::array adapters{AdapterCandidate{kNvidiaVendor, 1, false, true}};
        EXPECT_FALSE(choose_adapter(adapters));
    }

    TEST(AdapterChoice, AdaptersWithoutEncodersGiveNothing) {
        const std::array adapters{AdapterCandidate{kIntel, 1, false, false}, AdapterCandidate{kAmd, 2, false, false}};
        EXPECT_FALSE(choose_adapter(adapters));
    }

    TEST(AdapterChoice, FirstMatchingAdapterIsKept) {
        const std::array adapters{AdapterCandidate{kAmd, 1, false, true}, AdapterCandidate{kIntel, 2, false, true}};
        const auto choice = choose_adapter(adapters);
        ASSERT_TRUE(choice);
        EXPECT_EQ(choice->index, 0U);
    }
}} // namespace driscord::media::detail
