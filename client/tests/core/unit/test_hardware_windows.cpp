#include "media/media_config.hpp"
#include "media/video/codecs/factory.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/codecs/nvenc_api.hpp"
#include "media/video/codecs/windows/hardware_adapter.hpp"
#include "media/video/gpu/windows/d3d11_frame_buffer.hpp"

#include "api/environment/environment_factory.h"
#include "api/make_ref_counted.h"
#include "api/video_codecs/sdp_video_format.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <gtest/gtest.h>
#include <iostream>
#include <set>
#include <thread>
#include <vector>

namespace driscord::media::detail { namespace {
    constexpr const char* kMediaFoundationUnavailable = "Media Foundation unavailable";

    constexpr std::array<std::array<uint8_t, 4>, 4> kPreviewColours{
        {{0, 0, 255, 255}, {0, 255, 0, 255}, {255, 0, 0, 255}, {17, 91, 223, 255}}};

    std::expected<webrtc::scoped_refptr<D3d11FrameBuffer>, HRESULT>
    make_preview_frame(const std::shared_ptr<D3dDevice>& d3d, int width, int height) {
        auto pool = std::make_shared<D3d11TexturePool>(d3d, width, height);
        if (auto created = pool->create_slots(1); !created)
            return std::unexpected(created.error());
        auto slot = pool->acquire();
        if (!slot)
            return std::unexpected(E_FAIL);
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const size_t colour = (y >= height / 2 ? 2 : 0) + (x >= width / 2 ? 1 : 0);
                const size_t offset = (static_cast<size_t>(y) * width + x) * 4;
                std::copy(kPreviewColours[colour].begin(), kPreviewColours[colour].end(), pixels.begin() + offset);
            }
        }
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        d3d->device->GetImmediateContext(&context);
        context->UpdateSubresource(slot->texture.Get(), 0, nullptr, pixels.data(), static_cast<UINT>(width * 4), 0);
        return webrtc::make_ref_counted<D3d11FrameBuffer>(std::move(pool),
                                                          std::move(slot),
                                                          TextureView{{0, 0, width, height}, width, height});
    }

    std::expected<BgraVideoFrameView, HRESULT> collect_preview(D3d11PreviewReader& reader) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        do {
            auto ready = reader.collect();
            if (!ready)
                return std::unexpected(ready.error());
            if (*ready)
                return **ready;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        } while (std::chrono::steady_clock::now() < deadline);
        return std::unexpected(E_PENDING);
    }

    void expect_preview_colour(const BgraVideoFrameView& frame, int x, int y, size_t colour) {
        const uint8_t* pixel = frame.data + static_cast<size_t>(y) * frame.stride + x * 4;
        for (size_t channel = 0; channel < 3; ++channel)
            EXPECT_NEAR(pixel[channel], kPreviewColours[colour][channel], 1);
    }

    TEST(HardwareWindows, RgbPreviewScalesBeforeReadbackAndCollectsWithoutAnotherCapture) {
        auto nvenc = load_nvenc_api();
        auto adapter = select_hardware_adapter(nvenc ? *nvenc : nullptr);
        if (!adapter)
            GTEST_SKIP() << "Preview GPU unavailable: " << adapter.error();
        auto frame = make_preview_frame(adapter->d3d, 2560, 1440);
        ASSERT_TRUE(frame) << std::hex << frame.error();
        D3d11PreviewReader reader(adapter->d3d);
        auto empty = reader.collect();
        ASSERT_TRUE(empty);
        EXPECT_FALSE(*empty);
        auto queued = reader.poll(**frame, 1234);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        EXPECT_FALSE(*queued);
        auto ready = collect_preview(reader);
        ASSERT_TRUE(ready) << std::hex << ready.error();
        EXPECT_EQ(ready->width, kLocalPreviewMaxWidth);
        EXPECT_EQ(ready->height, kLocalPreviewMaxHeight);
        EXPECT_EQ(ready->stride, ready->width * 4);
        EXPECT_EQ(ready->timestamp_us, 1234);
        ASSERT_TRUE(ready->keep_alive);
        for (size_t colour = 0; colour < kPreviewColours.size(); ++colour) {
            const int x = ready->width * (colour % 2 ? 3 : 1) / 4;
            const int y = ready->height * (colour >= 2 ? 3 : 1) / 4;
            expect_preview_colour(*ready, x, y, colour);
        }
        auto consumed = reader.collect();
        ASSERT_TRUE(consumed);
        EXPECT_FALSE(*consumed);
    }

    TEST(HardwareWindows, RemoteRgbPreviewScalesBeforeReadbackAndSwitchesBackToLocal) {
        auto nvenc = load_nvenc_api();
        auto adapter = select_hardware_adapter(nvenc ? *nvenc : nullptr);
        if (!adapter)
            GTEST_SKIP() << "Preview GPU unavailable: " << adapter.error();
        auto frame = make_preview_frame(adapter->d3d, 2560, 1440);
        ASSERT_TRUE(frame) << std::hex << frame.error();
        D3d11PreviewReader reader(adapter->d3d);
        auto queued = reader.poll(**frame, 10, D3d11PreviewReader::Mode::Remote);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        auto remote = collect_preview(reader);
        ASSERT_TRUE(remote) << std::hex << remote.error();
        EXPECT_EQ(remote->width, kRemotePreviewMaxWidth);
        EXPECT_EQ(remote->height, kRemotePreviewMaxHeight);
        EXPECT_EQ(remote->stride, kRemotePreviewMaxWidth * 4);
        ASSERT_TRUE(remote->keep_alive);
        for (size_t colour = 0; colour < kPreviewColours.size(); ++colour) {
            const int x = remote->width * (colour % 2 ? 3 : 1) / 4;
            const int y = remote->height * (colour >= 2 ? 3 : 1) / 4;
            expect_preview_colour(*remote, x, y, colour);
        }
        queued = reader.poll(**frame, 20);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        auto local = collect_preview(reader);
        ASSERT_TRUE(local) << std::hex << local.error();
        EXPECT_EQ(local->width, kLocalPreviewMaxWidth);
        EXPECT_EQ(local->height, kLocalPreviewMaxHeight);
        queued = reader.poll(**frame, 30, D3d11PreviewReader::Mode::Remote);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        auto restored = collect_preview(reader);
        ASSERT_TRUE(restored) << std::hex << restored.error();
        EXPECT_EQ(restored->width, kRemotePreviewMaxWidth);
        EXPECT_EQ(restored->height, kRemotePreviewMaxHeight);
        expect_preview_colour(*remote, remote->width * 3 / 4, remote->height * 3 / 4, 3);
    }

    TEST(HardwareWindows, RgbPreviewHonoursCropResizeAndKeepsDeliveredPixelsOwned) {
        auto nvenc = load_nvenc_api();
        auto adapter = select_hardware_adapter(nvenc ? *nvenc : nullptr);
        if (!adapter)
            GTEST_SKIP() << "Preview GPU unavailable: " << adapter.error();
        auto frame = make_preview_frame(adapter->d3d, 2560, 1440);
        ASSERT_TRUE(frame) << std::hex << frame.error();
        auto cropped = (*frame)->CropAndScale(1280, 0, 1280, 720, 640, 360);
        ASSERT_TRUE(cropped);
        const auto* native = D3d11FrameBuffer::from(*cropped);
        ASSERT_NE(native, nullptr);
        D3d11PreviewReader reader(adapter->d3d);
        auto queued = reader.poll(*native, 10);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        auto first = collect_preview(reader);
        ASSERT_TRUE(first) << std::hex << first.error();
        EXPECT_EQ(first->width, 640);
        EXPECT_EQ(first->height, 360);
        expect_preview_colour(*first, 320, 180, 1);
        auto resized = make_preview_frame(adapter->d3d, 320, 240);
        ASSERT_TRUE(resized) << std::hex << resized.error();
        queued = reader.poll(**resized, 20);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        auto second = collect_preview(reader);
        ASSERT_TRUE(second) << std::hex << second.error();
        EXPECT_EQ(second->width, 320);
        EXPECT_EQ(second->height, 240);
        EXPECT_EQ(second->timestamp_us, 20);
        expect_preview_colour(*second, 240, 180, 3);
        expect_preview_colour(*first, 320, 180, 1);
    }

    TEST(HardwareWindows, RgbPreviewCanSwitchToSourceResolutionAndBack) {
        auto nvenc = load_nvenc_api();
        auto adapter = select_hardware_adapter(nvenc ? *nvenc : nullptr);
        if (!adapter)
            GTEST_SKIP() << "Preview GPU unavailable: " << adapter.error();
        auto frame = make_preview_frame(adapter->d3d, 2560, 1440);
        ASSERT_TRUE(frame) << std::hex << frame.error();
        D3d11PreviewReader reader(adapter->d3d);
        auto queued = reader.poll(**frame, 10);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        auto bounded = collect_preview(reader);
        ASSERT_TRUE(bounded) << std::hex << bounded.error();
        EXPECT_EQ(bounded->width, 1280);
        EXPECT_EQ(bounded->height, 720);
        queued = reader.poll(**frame, 20, D3d11PreviewReader::Mode::FullResolution);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        auto full = collect_preview(reader);
        ASSERT_TRUE(full) << std::hex << full.error();
        EXPECT_EQ(full->width, 2560);
        EXPECT_EQ(full->height, 1440);
        EXPECT_EQ(full->stride, 2560 * 4);
        EXPECT_EQ(full->timestamp_us, 20);
        expect_preview_colour(*full, 1920, 1080, 3);
        queued = reader.poll(**frame, 30);
        ASSERT_TRUE(queued) << std::hex << queued.error();
        auto restored = collect_preview(reader);
        ASSERT_TRUE(restored) << std::hex << restored.error();
        EXPECT_EQ(restored->width, 1280);
        EXPECT_EQ(restored->height, 720);
        expect_preview_colour(*restored, 960, 540, 3);
        expect_preview_colour(*full, 1920, 1080, 3);
    }

    TEST(HardwareWindows, ListsAvailableGpuEncodersAndKeepsTheCpuOption) {
        HardwareEncoding hardware([] { return load_nvenc_api(); }, builtin_offers_h264());
        const auto options = hardware.available_encoders();
        ASSERT_FALSE(options.empty());
        EXPECT_EQ(options.front().id, "auto");
        std::set<std::string> ids;
        for (const auto& option : options) {
            EXPECT_TRUE(ids.insert(option.id).second);
            EXPECT_FALSE(option.name.empty());
            if (!option.available)
                EXPECT_FALSE(option.unavailable_reason.empty());
            std::cout << option.id << " = " << option.name << '\n';
            if (!option.available)
                std::cout << "Unavailable: " << option.unavailable_reason << '\n';
        }
        hardware.set_encoder("nvenc:-9223372036854775808");
        EXPECT_FALSE(hardware.device());
        hardware.set_encoder("software");
        EXPECT_EQ(hardware.mode(), VideoEncodingMode::Software);
    }

    TEST(HardwareWindows, ProbeDegradesWithoutHardware) {
        const auto adapter = select_hardware_adapter(nullptr);
        if (!adapter && adapter.error() == kMediaFoundationUnavailable)
            GTEST_SKIP() << "mfplat does not start here: " << adapter.error();
        if (adapter) {
            EXPECT_TRUE(adapter->d3d);
            EXPECT_EQ(adapter->backend, HardwareBackend::MediaFoundation);
        } else {
            EXPECT_FALSE(adapter.error().empty());
        }
    }

    TEST(HardwareWindows, NvencOpensOverDirect3DWithoutCuda) {
        static void* opened_with;
        static int device_type;
        auto api = std::make_shared<NvencApi>();
        api->functions.nvEncOpenEncodeSessionEx = [](NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS* params, void** encoder) {
            device_type = params->deviceType;
            opened_with = params->device;
            *encoder = &opened_with;
            return NV_ENC_SUCCESS;
        };
        api->functions.nvEncDestroyEncoder = [](void*) { return NV_ENC_SUCCESS; };
        int fake_device = 0;
        NvencSession session(api);
        ASSERT_TRUE(session.open(0, &fake_device));
        EXPECT_EQ(device_type, NV_ENC_DEVICE_TYPE_DIRECTX);
        EXPECT_EQ(opened_with, &fake_device);
        EXPECT_FALSE(session.open(0, nullptr));
    }

    TEST(HardwareWindows, SwitchOffNeverTouchesTheDriver) {
        auto loads = std::make_shared<int>(0);
        auto hardware = std::make_shared<HardwareEncoding>(
            [loads]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                ++*loads;
                return std::unexpected("not used");
            },
            true);
        auto factory = create_video_encoder_factory(hardware);
        EXPECT_FALSE(factory->GetSupportedFormats().empty());
        EXPECT_EQ(hardware->screen_codec(), VideoCodec::Av1);
        EXPECT_EQ(*loads, 0);
    }

    TEST(HardwareWindows, SwitchOnFallsBackToSoftwareWithoutAnEncoderAdapter) {
        auto hardware = std::make_shared<HardwareEncoding>(
            []() -> std::expected<std::shared_ptr<NvencApi>, std::string> { return std::unexpected("no NVIDIA"); },
            true);
        hardware->set_mode(driscord::media::VideoEncodingMode::Nvenc);
        auto factory = create_video_encoder_factory(hardware);
        const auto codec = hardware->screen_codec();
        EXPECT_TRUE(codec == VideoCodec::Av1 || codec == VideoCodec::H264);
        EXPECT_NE(factory->Create(webrtc::CreateEnvironment(), webrtc::SdpVideoFormat("VP8")), nullptr);
    }
}} // namespace driscord::media::detail
