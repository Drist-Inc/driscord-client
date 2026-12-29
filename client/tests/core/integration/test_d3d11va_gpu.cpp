#include "decode_test_frames.hpp"
#include "media/media_config.hpp"
#include "media/types.hpp"
#include "media/video/codecs/ffmpeg_decoder.hpp"
#include "media/video/codecs/hardware_encoding.hpp"
#include "media/video/gpu/frame_reader.hpp"
#include "media/video/gpu/windows/d3d11_device.hpp"
#include "media/video/gpu/windows/d3d11_frame_buffer.hpp"
#include "media/video/gpu/windows/d3d11_shared_frames.hpp"

#include "api/make_ref_counted.h"
#include "modules/video_coding/include/video_error_codes.h"

#include <d3d11_4.h>
#include <wrl/client.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using namespace test_util;
    using Microsoft::WRL::ComPtr;

    TEST(D3d11Device, AutomaticSelectionFindsAUsableAdapter) {
        if (enumerate_d3d_devices().empty())
            GTEST_SKIP() << "D3D11VA GPU unavailable: no hardware video device";
        EXPECT_TRUE(create_d3d_device(0));
    }

    ID3D11Texture2D* texture_of(const GpuFrameRead& read) {
        return reinterpret_cast<ID3D11Texture2D*>(static_cast<uintptr_t>(read.textures()[0]));
    }

    std::optional<int> luma(ID3D11Device& device, ID3D11Texture2D& texture, int x, int y) {
        D3D11_TEXTURE2D_DESC desc{};
        texture.GetDesc(&desc);
        auto staging = create_nv12_texture(device,
                                           static_cast<int>(desc.Width),
                                           static_cast<int>(desc.Height),
                                           D3D11_USAGE_STAGING,
                                           0,
                                           D3D11_CPU_ACCESS_READ);
        if (!staging)
            return std::nullopt;
        ComPtr<ID3D11DeviceContext> context;
        device.GetImmediateContext(&context);
        context->CopyResource(staging->Get(), &texture);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging->Get(), 0, D3D11_MAP_READ, 0, &mapped)))
            return std::nullopt;
        const int value = static_cast<const uint8_t*>(mapped.pData)[static_cast<size_t>(y) * mapped.RowPitch + x];
        context->Unmap(staging->Get(), 0);
        return value;
    }

    constexpr std::array<std::array<uint8_t, 4>, 4> kQuadrants{
        {{0, 0, 255, 255}, {0, 255, 0, 255}, {255, 0, 0, 255}, {17, 91, 223, 255}}};

    int studio_luma(const std::array<uint8_t, 4>& bgra) {
        return static_cast<int>(
            std::lround(16.0 + 219.0 * (0.2126 * bgra[2] + 0.7152 * bgra[1] + 0.0722 * bgra[0]) / 255.0));
    }

    webrtc::scoped_refptr<D3d11FrameBuffer>
    quadrant_frame(const std::shared_ptr<D3dDevice>& d3d, int width, int height) {
        auto pool = std::make_shared<D3d11TexturePool>(d3d, width, height);
        if (!pool->create_slots(1))
            return nullptr;
        auto slot = pool->acquire();
        if (!slot)
            return nullptr;
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto& colour = kQuadrants[(y >= height / 2 ? 2 : 0) + (x >= width / 2 ? 1 : 0)];
                std::ranges::copy(colour, pixels.begin() + (static_cast<ptrdiff_t>(y) * width + x) * 4);
            }
        }
        ComPtr<ID3D11DeviceContext> context;
        d3d->device->GetImmediateContext(&context);
        context->UpdateSubresource(slot->texture.Get(), 0, nullptr, pixels.data(), static_cast<UINT>(width * 4), 0);
        return webrtc::make_ref_counted<D3d11FrameBuffer>(std::move(pool),
                                                          std::move(slot),
                                                          TextureView{{0, 0, width, height}, width, height});
    }

    class D3d11vaGpu : public testing::TestWithParam<VideoCodec> {
    protected:
        void SetUp() override {
            api = load_ffmpeg_api();
            if (!api)
                GTEST_SKIP() << "D3D11VA GPU unavailable: FFmpeg libraries are missing";
            support = hardware_decode_support(0);
            if (!(GetParam() == VideoCodec::Av1 ? support.av1 : support.h264))
                GTEST_SKIP() << "D3D11VA GPU unavailable: adapter 0 cannot decode " << codec_name();
        }

        const char* codec_name() const { return GetParam() == VideoCodec::Av1 ? "AV1" : "H264"; }

        std::vector<webrtc::EncodedImage> encode(int width, int height, int count) const {
            return test_util::encode(GetParam(), width, height, count);
        }

        std::unique_ptr<webrtc::VideoDecoder> decoder() {
            auto created = create_ffmpeg_decoder(api, GetParam(), create_decode_frames(api, 0));
            if (!created)
                return nullptr;
            webrtc::VideoDecoder::Settings settings;
            settings.set_codec_type(GetParam() == VideoCodec::Av1 ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecH264);
            return created->Configure(settings) ? std::move(created) : nullptr;
        }

        std::shared_ptr<const FfmpegApi> api;
        DecodeSupport support;
    };

    TEST_P(D3d11vaGpu, ProbeReportsTheRenderAdapterDecoder) {
        EXPECT_TRUE(support.h264);
        auto hardware = std::make_shared<HardwareEncoding>([] { return load_nvenc_api(); },
                                                           true,
                                                           [](int64_t luid) { return hardware_decode_support(luid); });
        hardware->set_encoder("auto");
        EXPECT_EQ(hardware->decode_support(), support);
    }

    TEST_P(D3d11vaGpu, DecodesPixelsTimestampsAndColourWithoutReadback) {
        std::vector<std::array<int, 2>> sizes{{1920, 1080}};
        if (GetParam() == VideoCodec::Av1) {
            sizes.push_back({1366, 768});
            sizes.push_back({1365, 767});
        }
        for (const auto& [width, height] : sizes) {
            SCOPED_TRACE(testing::Message() << width << "x" << height);
            const auto images = encode(width, height, 30);
            if (images.empty())
                GTEST_SKIP() << "D3D11VA GPU unavailable: the SDK has no " << codec_name() << " encoder";
            auto decoding = decoder();
            ASSERT_TRUE(decoding);
            EXPECT_EQ(decoding->GetDecoderInfo().implementation_name, "D3D11VA");
            DecodedSink sink;
            ASSERT_EQ(decoding->RegisterDecodeCompleteCallback(&sink), WEBRTC_VIDEO_CODEC_OK);
            for (const auto& image : images) {
                ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
                ASSERT_TRUE(sink.last);
                const auto& frame = *sink.last;
                EXPECT_EQ(frame.rtp_timestamp(), image.RtpTimestamp());
                EXPECT_EQ(frame.ntp_time_ms(), image.NtpTimeMs());
                EXPECT_EQ(frame.width(), width);
                EXPECT_EQ(frame.height(), height);
                EXPECT_TRUE(frame.color_space());
                const auto view = view_of(frame);
                ASSERT_TRUE(view.frame);
                EXPECT_EQ(view.texture_width(), (width + 1) & ~1);
                expect_bands(frame);
                ASSERT_FALSE(HasFailure());
            }
            EXPECT_EQ(sink.count, static_cast<int>(images.size()));
        }
    }

    TEST_P(D3d11vaGpu, ResolutionChangesKeepTheHardwareDecoder) {
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        decoding->RegisterDecodeCompleteCallback(&sink);
        auto device = create_d3d_device(0);
        ASSERT_TRUE(device);
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        auto reader = GpuFrameReader::create(device.Get(), context.Get());
        ASSERT_TRUE(reader);
        std::optional<GpuVideoFrameView> full_hd;
        std::optional<DecodedVideoFrameView> previous_pixels;
        for (const auto size : {std::array{640, 480}, std::array{1920, 1080}, std::array{640, 480}}) {
            SCOPED_TRACE(testing::Message() << size[0] << "x" << size[1]);
            const auto images = encode(size[0], size[1], 4);
            if (images.empty())
                GTEST_SKIP() << "D3D11VA GPU unavailable: the SDK has no " << codec_name() << " encoder";
            ASSERT_TRUE(images.front().IsKey());
            for (const auto& image : images) {
                ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
                ASSERT_TRUE(sink.last);
                EXPECT_EQ(sink.last->width(), size[0]);
                EXPECT_EQ(sink.last->height(), size[1]);
                expect_bands(*sink.last);
                const auto read = reader->read(view_of(*sink.last));
                ASSERT_TRUE(read);
                D3D11_TEXTURE2D_DESC desc{};
                texture_of(*read)->GetDesc(&desc);
                EXPECT_EQ(desc.Width, static_cast<UINT>(size[0]));
                EXPECT_EQ(desc.Height, static_cast<UINT>(size[1]));
                const auto sampled = luma(*device.Get(), *texture_of(*read), size[0] / 2, size[1] / 8);
                ASSERT_TRUE(sampled);
                EXPECT_NEAR(*sampled, top_of(sink.last->rtp_timestamp()), 8);
                ASSERT_FALSE(HasFailure());
            }
            if (size[0] == 1920) {
                full_hd = view_of(*sink.last);
                previous_pixels = read_back(*full_hd);
                ASSERT_TRUE(previous_pixels);
                ASSERT_EQ(previous_pixels->width, 1920);
                ASSERT_EQ(previous_pixels->height, 1080);
            } else if (full_hd) {
                const auto current_pixels = read_back(view_of(*sink.last));
                const auto retained_pixels = read_back(*full_hd);
                ASSERT_TRUE(current_pixels);
                ASSERT_TRUE(retained_pixels);
                EXPECT_EQ(current_pixels->width, size[0]);
                ASSERT_EQ(retained_pixels->width, 1920);
                ASSERT_EQ(retained_pixels->height, 1080);
                const size_t sample = 135 * static_cast<size_t>(retained_pixels->y_stride) + 960;
                EXPECT_EQ(retained_pixels->y[sample], previous_pixels->y[sample]);
            }
        }
        EXPECT_EQ(sink.count, 12);
        EXPECT_EQ(decoding->GetDecoderInfo().implementation_name, "D3D11VA");
    }

    TEST_P(D3d11vaGpu, ResolutionChangesWithoutRtpDimensionsKeepHardwareOutput) {
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        ASSERT_EQ(decoding->RegisterDecodeCompleteCallback(&sink), WEBRTC_VIDEO_CODEC_OK);
        int expected = 0;
        for (const auto size : {std::array{640, 480}, std::array{1920, 1080}, std::array{640, 480}}) {
            auto images = encode(size[0], size[1], 2);
            if (images.empty())
                GTEST_SKIP() << "D3D11VA GPU unavailable: the SDK has no " << codec_name() << " encoder";
            ASSERT_TRUE(images.front().IsKey());
            for (auto& image : images) {
                image._encodedWidth = 0;
                image._encodedHeight = 0;
                ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
                ASSERT_EQ(sink.count, ++expected);
                ASSERT_TRUE(sink.last);
                EXPECT_EQ(sink.last->rtp_timestamp(), image.RtpTimestamp());
                EXPECT_EQ(sink.last->width(), size[0]);
                EXPECT_EQ(sink.last->height(), size[1]);
                EXPECT_TRUE(view_of(*sink.last).frame);
            }
        }
    }

    TEST_P(D3d11vaGpu, SecondDeviceSamplesTheSharedTexture) {
        const auto images = encode(1920, 1080, 4);
        if (images.empty())
            GTEST_SKIP() << "D3D11VA GPU unavailable: the SDK has no " << codec_name() << " encoder";
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        decoding->RegisterDecodeCompleteCallback(&sink);
        auto device = create_d3d_device(0);
        ASSERT_TRUE(device);
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        auto reader = GpuFrameReader::create(device.Get(), context.Get());
        ASSERT_TRUE(reader);
        for (const auto& image : images) {
            ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
            const auto view = view_of(*sink.last);
            const auto cpu = read_back(view);
            ASSERT_TRUE(cpu);
            EXPECT_EQ(cpu->width, 1920);
            EXPECT_EQ(cpu->height, 1080);
            const auto read = reader->read(view);
            ASSERT_TRUE(read);
            EXPECT_EQ(read->textures()[0], read->textures()[1]);
            for (const auto [x, y] : std::array<std::array<int, 2>, 3>{{{960, 135}, {960, 945}, {17, 3}}}) {
                const auto sampled = luma(*device.Get(), *texture_of(*read), x, y);
                ASSERT_TRUE(sampled);
                EXPECT_EQ(*sampled, cpu->y[static_cast<size_t>(y) * cpu->y_stride + x]);
            }
        }
    }

    TEST_P(D3d11vaGpu, FullRingDropsFramesAndRecoversWithCorrectPixelsAfterReaderMarks) {
        const auto images = encode(1280, 720, 40);
        if (images.empty())
            GTEST_SKIP() << "D3D11VA GPU unavailable: the SDK has no " << codec_name() << " encoder";
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        decoding->RegisterDecodeCompleteCallback(&sink);
        auto device = create_d3d_device(0);
        ASSERT_TRUE(device);
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(&context);
        auto reader = GpuFrameReader::create(device.Get(), context.Get());
        ASSERT_TRUE(reader);
        ASSERT_GT(images.size(), kDecodedTextureRing + 1);
        sink.hold = true;
        size_t next = 0;
        for (; next < kDecodedTextureRing; ++next) ASSERT_EQ(decoding->Decode(images[next], 0), WEBRTC_VIDEO_CODEC_OK);
        EXPECT_EQ(decoding->Decode(images[next++], 0), WEBRTC_VIDEO_CODEC_NO_OUTPUT);
        for (const auto& frame : sink.held) ASSERT_TRUE(reader->read(view_of(frame)));
        sink.held.clear();
        sink.hold = false;
        for (; next < images.size(); ++next) {
            ASSERT_EQ(decoding->Decode(images[next], 0), WEBRTC_VIDEO_CODEC_OK);
            auto read = reader->read(view_of(*sink.last));
            ASSERT_TRUE(read);
            const auto sampled = luma(*device.Get(), *texture_of(*read), 640, 90);
            read.reset();
            ASSERT_TRUE(sampled);
            EXPECT_NEAR(*sampled, top_of(sink.last->rtp_timestamp()), 8);
        }
    }

    TEST_P(D3d11vaGpu, FramesOutliveTheDecoder) {
        const auto images = encode(1920, 1080, 3);
        if (images.empty())
            GTEST_SKIP() << "D3D11VA GPU unavailable: the SDK has no " << codec_name() << " encoder";
        DecodedSink sink;
        sink.hold = true;
        {
            auto decoding = decoder();
            ASSERT_TRUE(decoding);
            decoding->RegisterDecodeCompleteCallback(&sink);
            for (const auto& image : images) ASSERT_EQ(decoding->Decode(image, 0), WEBRTC_VIDEO_CODEC_OK);
        }
        ASSERT_EQ(sink.held.size(), images.size());
        for (const auto& frame : sink.held) expect_bands(frame);
    }

    TEST_P(D3d11vaGpu, TwoRenderThreadsReadTheSameFrames) {
        const auto images = encode(1920, 1080, 24);
        if (images.empty())
            GTEST_SKIP() << "D3D11VA GPU unavailable: the SDK has no " << codec_name() << " encoder";
        auto decoding = decoder();
        ASSERT_TRUE(decoding);
        DecodedSink sink;
        decoding->RegisterDecodeCompleteCallback(&sink);
        const auto read = [](const std::vector<webrtc::VideoFrame>& frames, int& matched) {
            auto device = create_d3d_device(0);
            if (!device)
                return;
            ComPtr<ID3D11DeviceContext> context;
            device->GetImmediateContext(&context);
            auto reader = GpuFrameReader::create(device.Get(), context.Get());
            if (!reader)
                return;
            for (const auto& frame : frames) {
                auto read = reader->read(view_of(frame));
                if (!read)
                    return;
                const auto sampled = luma(*device.Get(), *texture_of(*read), 960, 135);
                read.reset();
                if (sampled && std::abs(*sampled - top_of(frame.rtp_timestamp())) <= 8)
                    ++matched;
            }
        };
        for (size_t batch = 0; batch + 8 <= images.size(); batch += 8) {
            sink.hold = true;
            for (size_t index = batch; index < batch + 8; ++index)
                ASSERT_EQ(decoding->Decode(images[index], 0), WEBRTC_VIDEO_CODEC_OK);
            int first = 0;
            int second = 0;
            {
                std::jthread one(read, std::cref(sink.held), std::ref(first));
                std::jthread two(read, std::cref(sink.held), std::ref(second));
            }
            EXPECT_EQ(first, 8);
            EXPECT_EQ(second, 8);
            sink.held.clear();
        }
    }

    TEST(D3d11PreviewGpu, LocalPreviewIsDrawnIntoASharedSlotThatTheRendererSamples) {
        auto d3d = std::make_shared<D3dDevice>();
        d3d->device = create_d3d_device(0);
        if (!d3d->device || !create_render_frames(*d3d->device.Get()))
            GTEST_SKIP() << "D3D11VA GPU unavailable: adapter 0 has no shared NV12 render targets";
        auto renderer = create_d3d_device(0);
        ASSERT_TRUE(renderer);
        ComPtr<ID3D11DeviceContext> context;
        renderer->GetImmediateContext(&context);
        auto reader = GpuFrameReader::create(renderer.Get(), context.Get());
        if (!reader)
            GTEST_SKIP() << "D3D11VA GPU unavailable: adapter 0 has no shared fences";
        D3d11PreviewReader preview(d3d);
        struct Case {
            int source_width;
            int source_height;
            D3d11PreviewReader::Mode mode;
            int width;
            int height;
        };
        for (const auto& [source_width, source_height, mode, width, height] :
             {Case{2560, 1440, D3d11PreviewReader::Mode::Bounded, kLocalPreviewMaxWidth, kLocalPreviewMaxHeight},
              Case{1365, 767, D3d11PreviewReader::Mode::FullResolution, 1365, 767}}) {
            SCOPED_TRACE(testing::Message() << source_width << "x" << source_height);
            const auto source = quadrant_frame(d3d, source_width, source_height);
            ASSERT_TRUE(source);
            const auto drawn = preview.draw(*source, 4321, mode);
            ASSERT_TRUE(drawn) << std::hex << drawn.error();
            ASSERT_TRUE(*drawn);
            const auto& view = **drawn;
            ASSERT_TRUE(view.frame);
            EXPECT_EQ(view.width, width);
            EXPECT_EQ(view.height, height);
            EXPECT_EQ(view.texture_width(), (width + 1) & ~1);
            EXPECT_EQ(view.timestamp_us, 4321);
            EXPECT_EQ(view.color, VideoColor::Bt709Limited);
            const auto cpu = read_back(view);
            ASSERT_TRUE(cpu);
            const auto read = reader->read(view);
            ASSERT_TRUE(read);
            for (size_t quadrant = 0; quadrant < kQuadrants.size(); ++quadrant) {
                const int x = width * (quadrant % 2 ? 3 : 1) / 4;
                const int y = height * (quadrant >= 2 ? 3 : 1) / 4;
                const int expected = cpu->y[static_cast<size_t>(y) * cpu->y_stride + x];
                EXPECT_NEAR(expected, studio_luma(kQuadrants[quadrant]), 4) << quadrant;
                const auto sampled = luma(*renderer.Get(), *texture_of(*read), x, y);
                ASSERT_TRUE(sampled);
                EXPECT_EQ(*sampled, expected) << quadrant;
            }
        }
    }

    TEST(D3d11PreviewGpu, AFullPreviewRingDropsAFrameAndRecovers) {
        auto d3d = std::make_shared<D3dDevice>();
        d3d->device = create_d3d_device(0);
        if (!d3d->device || !create_render_frames(*d3d->device.Get()))
            GTEST_SKIP() << "D3D11VA GPU unavailable: adapter 0 has no shared NV12 render targets";
        const auto source = quadrant_frame(d3d, 1920, 1080);
        ASSERT_TRUE(source);
        D3d11PreviewReader preview(d3d);
        std::vector<GpuVideoFrameView> held;
        for (size_t index = 0; index < kDecodedTextureRing; ++index) {
            auto drawn = preview.draw(*source, static_cast<int64_t>(index), D3d11PreviewReader::Mode::Bounded);
            ASSERT_TRUE(drawn) << std::hex << drawn.error();
            ASSERT_TRUE(*drawn);
            held.push_back(std::move(**drawn));
        }
        const auto dropped = preview.draw(*source, 100, D3d11PreviewReader::Mode::Bounded);
        ASSERT_TRUE(dropped);
        EXPECT_FALSE(*dropped);
        held.clear();
        for (int64_t index = 0; index < 2 * static_cast<int64_t>(kDecodedTextureRing); ++index) {
            const auto drawn = preview.draw(*source, 200 + index, D3d11PreviewReader::Mode::Bounded);
            ASSERT_TRUE(drawn) << std::hex << drawn.error();
            ASSERT_TRUE(*drawn);
            const auto cpu = read_back(**drawn);
            ASSERT_TRUE(cpu);
            EXPECT_NEAR(
                cpu->y[static_cast<size_t>(kLocalPreviewMaxHeight / 4) * cpu->y_stride + kLocalPreviewMaxWidth / 4],
                studio_luma(kQuadrants[0]),
                4);
        }
    }

    TEST(D3d11PreviewGpu, PendingRendererReadsDoNotBlockTheProducerOrReuseTheirTexture) {
        struct Unblock {
            ComPtr<ID3D11DeviceContext4> context;
            ComPtr<ID3D11Fence> fence;
            ~Unblock() {
                context->Signal(fence.Get(), 1);
                context->Flush();
            }
        };
        for (const bool destroy_reader : {false, true}) {
            SCOPED_TRACE(testing::Message() << "destroy_reader=" << destroy_reader);
            auto producer = create_d3d_device(0);
            auto renderer = create_d3d_device(0);
            auto control = create_d3d_device(0);
            auto frames = producer ? create_render_frames(*producer.Get()) : nullptr;
            if (!frames || !renderer || !control)
                GTEST_SKIP() << "D3D11VA GPU unavailable: adapter 0 has no shared NV12 render targets";
            ComPtr<ID3D11Device5> producer5;
            ComPtr<ID3D11Device5> renderer5;
            ComPtr<ID3D11Device5> control5;
            ComPtr<ID3D11DeviceContext> producer_context;
            ComPtr<ID3D11DeviceContext> renderer_context;
            ComPtr<ID3D11DeviceContext> control_context;
            producer->GetImmediateContext(&producer_context);
            renderer->GetImmediateContext(&renderer_context);
            control->GetImmediateContext(&control_context);
            ComPtr<ID3D11DeviceContext4> producer4;
            ComPtr<ID3D11DeviceContext4> renderer4;
            ComPtr<ID3D11DeviceContext4> control4;
            ASSERT_HRESULT_SUCCEEDED(producer.As(&producer5));
            ASSERT_HRESULT_SUCCEEDED(renderer.As(&renderer5));
            ASSERT_HRESULT_SUCCEEDED(control.As(&control5));
            ASSERT_HRESULT_SUCCEEDED(producer_context.As(&producer4));
            ASSERT_HRESULT_SUCCEEDED(renderer_context.As(&renderer4));
            ASSERT_HRESULT_SUCCEEDED(control_context.As(&control4));
            ComPtr<ID3D11Fence> blocker;
            ComPtr<ID3D11Fence> renderer_blocker;
            ComPtr<ID3D11Fence> probe;
            ComPtr<ID3D11Fence> drain;
            ASSERT_HRESULT_SUCCEEDED(control5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&blocker)));
            HANDLE blocker_handle = nullptr;
            ASSERT_HRESULT_SUCCEEDED(blocker->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &blocker_handle));
            const std::unique_ptr<void, decltype(&CloseHandle)> shared_blocker(blocker_handle, &CloseHandle);
            ASSERT_HRESULT_SUCCEEDED(renderer5->OpenSharedFence(shared_blocker.get(), IID_PPV_ARGS(&renderer_blocker)));
            ASSERT_HRESULT_SUCCEEDED(producer5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&probe)));
            ASSERT_HRESULT_SUCCEEDED(renderer5->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&drain)));
            const std::unique_ptr<void, decltype(&CloseHandle)> completed(CreateEventW(nullptr, FALSE, FALSE, nullptr),
                                                                          &CloseHandle);
            const std::unique_ptr<void, decltype(&CloseHandle)> drained(CreateEventW(nullptr, FALSE, FALSE, nullptr),
                                                                        &CloseHandle);
            ASSERT_TRUE(completed);
            ASSERT_TRUE(drained);
            auto reader = GpuFrameReader::create(renderer.Get(), renderer_context.Get());
            ASSERT_TRUE(reader);
            ID3D11Texture2D* first_texture = nullptr;
            auto first = render_frame(*frames, 64, 64, [&](ID3D11Texture2D& target) {
                first_texture = &target;
                return S_OK;
            });
            ASSERT_TRUE(first);
            ASSERT_TRUE(*first);
            GpuVideoFrameView view{.frame = *first, .width = 64, .height = 64};
            ASSERT_HRESULT_SUCCEEDED(renderer4->Wait(renderer_blocker.Get(), 1));
            const Unblock unblock{control4, blocker};
            auto read = reader->read(view);
            ASSERT_TRUE(read);
            read.reset();
            view.frame.reset();
            first->reset();
            if (destroy_reader)
                reader.reset();
            ID3D11Texture2D* next_texture = nullptr;
            auto next = render_frame(*frames, 64, 64, [&](ID3D11Texture2D& target) {
                next_texture = &target;
                return S_OK;
            });
            ASSERT_TRUE(next);
            ASSERT_TRUE(*next);
            EXPECT_NE(next_texture, first_texture);
            if (!destroy_reader) {
                view.frame = *next;
                read = reader->read(view);
                ASSERT_TRUE(read);
                read.reset();
                view.frame.reset();
                next->reset();
                for (size_t index = 2; index < kDecodedTextureRing; ++index) {
                    auto pending = render_frame(*frames, 64, 64, [](ID3D11Texture2D&) { return S_OK; });
                    ASSERT_TRUE(pending);
                    ASSERT_TRUE(*pending);
                    view.frame = *pending;
                    read = reader->read(view);
                    ASSERT_TRUE(read);
                    read.reset();
                    view.frame.reset();
                    pending->reset();
                }
                const auto full = render_frame(*frames, 64, 64, [](ID3D11Texture2D&) { return S_OK; });
                ASSERT_TRUE(full);
                EXPECT_FALSE(*full);
            }
            ASSERT_HRESULT_SUCCEEDED(producer4->Signal(probe.Get(), 1));
            producer4->Flush();
            ASSERT_HRESULT_SUCCEEDED(probe->SetEventOnCompletion(1, completed.get()));
            EXPECT_EQ(WaitForSingleObject(completed.get(), 1000), WAIT_OBJECT_0);
            ASSERT_HRESULT_SUCCEEDED(renderer4->Signal(drain.Get(), 1));
            renderer4->Flush();
            ASSERT_HRESULT_SUCCEEDED(drain->SetEventOnCompletion(1, drained.get()));
            ASSERT_HRESULT_SUCCEEDED(control4->Signal(blocker.Get(), 1));
            control4->Flush();
            EXPECT_EQ(WaitForSingleObject(drained.get(), 1000), WAIT_OBJECT_0);
            ASSERT_HRESULT_SUCCEEDED(probe->SetEventOnCompletion(1, completed.get()));
            EXPECT_EQ(WaitForSingleObject(completed.get(), 1000), WAIT_OBJECT_0);
            ID3D11Texture2D* recovered_texture = nullptr;
            const auto recovered = render_frame(*frames, 64, 64, [&](ID3D11Texture2D& target) {
                recovered_texture = &target;
                return S_OK;
            });
            ASSERT_TRUE(recovered);
            ASSERT_TRUE(*recovered);
            EXPECT_EQ(recovered_texture, first_texture);
        }
    }

    INSTANTIATE_TEST_SUITE_P(Codecs,
                             D3d11vaGpu,
                             testing::Values(VideoCodec::Av1, VideoCodec::H264),
                             [](const testing::TestParamInfo<VideoCodec>& info) {
                                 return std::string(info.param == VideoCodec::Av1 ? "Av1" : "H264");
                             });
} // namespace
