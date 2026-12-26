#include "media/video/codecs/factory.hpp"
#include "media/video/codecs/hardware_encoding.hpp"

#include "api/environment/environment_factory.h"
#include "api/video_codecs/builtin_video_decoder_factory.h"

#include <gtest/gtest.h>

#include <chrono>
#include <map>
#include <mutex>
#include <thread>

namespace {
    using namespace driscord::media::detail;

    std::shared_ptr<HardwareEncoding> unavailable_hardware(int& probes) {
        return std::make_shared<HardwareEncoding>(
            [&probes]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                ++probes;
                return std::unexpected("test GPU unavailable");
            },
            builtin_offers_h264());
    }

    struct DecodeProbes {
        std::mutex mutex;
        std::map<int64_t, int> calls;
        DecodeSupport support;

        int count(int64_t luid) {
            std::scoped_lock lock(mutex);
            return calls[luid];
        }
    };

    std::shared_ptr<HardwareEncoding> probed_hardware(int& encoder_probes, DecodeProbes& decode) {
        return std::make_shared<HardwareEncoding>(
            [&encoder_probes]() -> std::expected<std::shared_ptr<NvencApi>, std::string> {
                ++encoder_probes;
                return std::unexpected("test GPU unavailable");
            },
            builtin_offers_h264(),
            [&decode](int64_t luid) {
                std::scoped_lock lock(decode.mutex);
                ++decode.calls[luid];
                return decode.support;
            });
    }

    TEST(DecoderFactory, H264ReceivePreferenceUsesDecoderCapabilities) {
        EXPECT_TRUE(prefers_h264_receive(false, true));
        EXPECT_FALSE(prefers_h264_receive(true, true));
        EXPECT_FALSE(prefers_h264_receive(true, false));
        EXPECT_FALSE(prefers_h264_receive(false, false));
    }

    TEST(DecoderFactory, SoftwareSelectionNeverProbesTheRenderAdapterDecoder) {
        int encoder_probes = 0;
        DecodeProbes decode;
        decode.support = {.av1 = true, .h264 = true};
        auto hardware = probed_hardware(encoder_probes, decode);
        hardware->set_encoder("software");
        EXPECT_EQ(hardware->decode_support(), DecodeSupport{});
        hardware->set_render_adapter(7);
        EXPECT_EQ(hardware->decode_support(), DecodeSupport{});
        EXPECT_EQ(decode.count(0) + decode.count(7), 0);
        EXPECT_EQ(encoder_probes, 0);
    }

    TEST(DecoderFactory, DecodeSupportIsProbedOncePerRenderAdapter) {
        int encoder_probes = 0;
        DecodeProbes decode;
        decode.support = {.av1 = false, .h264 = true};
        auto hardware = probed_hardware(encoder_probes, decode);
        hardware->set_encoder("auto");
        EXPECT_EQ(hardware->decode_support(), (DecodeSupport{.av1 = false, .h264 = true}));
        EXPECT_EQ(hardware->decode_support(), (DecodeSupport{.av1 = false, .h264 = true}));
        EXPECT_EQ(decode.count(0), 1);
        hardware->set_render_adapter(42);
        EXPECT_EQ(hardware->render_adapter(), 42);
        EXPECT_EQ(hardware->decode_support(), (DecodeSupport{.av1 = false, .h264 = true}));
        EXPECT_EQ(decode.count(42), 1);
        hardware->set_render_adapter(0);
        EXPECT_EQ(hardware->decode_support(), (DecodeSupport{.av1 = false, .h264 = true}));
        EXPECT_EQ(decode.count(0), 1);
        EXPECT_EQ(encoder_probes, 0);
    }

    TEST(DecoderFactory, RenderAdapterChangePrewarmsTheDecodeProbe) {
        int encoder_probes = 0;
        DecodeProbes decode;
        auto hardware = probed_hardware(encoder_probes, decode);
        hardware->set_encoder("nvenc");
        hardware->set_render_adapter(9);
        for (int attempt = 0; attempt < 200 && decode.count(9) == 0; ++attempt)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        EXPECT_EQ(decode.count(9), 1);
        EXPECT_EQ(hardware->decode_support(), DecodeSupport{});
        EXPECT_EQ(decode.count(9), 1);
    }

    TEST(DecoderFactory, ReceivePreferenceFollowsRenderAdapterDecodeSupport) {
        int encoder_probes = 0;
        DecodeProbes decode;
        decode.support = {.av1 = false, .h264 = true};
        auto hardware = probed_hardware(encoder_probes, decode);
        hardware->set_encoder("auto");
        EXPECT_TRUE(prefers_h264_receive(*hardware));
        DecodeProbes av1;
        av1.support = {.av1 = true, .h264 = true};
        auto both = probed_hardware(encoder_probes, av1);
        both->set_encoder("auto");
        EXPECT_FALSE(prefers_h264_receive(*both));
        hardware->set_encoder("software");
        EXPECT_FALSE(prefers_h264_receive(*hardware));
        EXPECT_EQ(encoder_probes, 0);
    }

    TEST(DecoderFactory, PowerEfficiencyFollowsRenderAdapterDecodeSupport) {
        int encoder_probes = 0;
        DecodeProbes decode;
        decode.support = {.av1 = false, .h264 = true};
        auto hardware = probed_hardware(encoder_probes, decode);
        hardware->set_encoder("auto");
        auto factory = create_video_decoder_factory(hardware);
        EXPECT_TRUE(factory->QueryCodecSupport(webrtc::SdpVideoFormat("H264"), false, std::nullopt).is_power_efficient);
        EXPECT_FALSE(factory->QueryCodecSupport(webrtc::SdpVideoFormat("H264"), true, std::nullopt).is_power_efficient);
        EXPECT_FALSE(factory->QueryCodecSupport(webrtc::SdpVideoFormat("AV1"), false, std::nullopt).is_power_efficient);
        decode.support = {.av1 = true, .h264 = false};
        auto av1 = probed_hardware(encoder_probes, decode);
        av1->set_encoder("auto");
        factory = create_video_decoder_factory(av1);
        EXPECT_TRUE(
            factory->QueryCodecSupport(webrtc::SdpVideoFormat::AV1Profile0(), false, std::nullopt).is_power_efficient);
        EXPECT_FALSE(
            factory->QueryCodecSupport(webrtc::SdpVideoFormat::AV1Profile1(), false, std::nullopt).is_power_efficient);
        EXPECT_EQ(encoder_probes, 0);
    }

    TEST(DecoderFactory, NoRenderAdapterDecoderKeepsSoftwareDecodersAndFormats) {
        int encoder_probes = 0;
        DecodeProbes decode;
        auto hardware = probed_hardware(encoder_probes, decode);
        hardware->set_encoder("auto");
        auto factory = create_video_decoder_factory(hardware);
        auto builtin = webrtc::CreateBuiltinVideoDecoderFactory();
        auto expected_formats = builtin->GetSupportedFormats();
        if (std::ranges::any_of(expected_formats, [](const auto& f) { return f.name == "H264"; }))
            expected_formats.emplace_back("HYBRIDTILE1");
        EXPECT_EQ(factory->GetSupportedFormats(), expected_formats);
        const webrtc::SdpVideoFormat av1("AV1");
        EXPECT_FALSE(factory->QueryCodecSupport(av1, false, std::nullopt).is_power_efficient);
        auto decoder = factory->Create(webrtc::CreateEnvironment(), av1);
        ASSERT_NE(decoder, nullptr);
        webrtc::VideoDecoder::Settings settings;
        settings.set_codec_type(webrtc::kVideoCodecAV1);
        ASSERT_TRUE(decoder->Configure(settings));
        EXPECT_FALSE(decoder->GetDecoderInfo().is_hardware_accelerated);
        EXPECT_EQ(decode.count(0), 1);
        EXPECT_EQ(decoder->Release(), 0);
    }

#if !defined(__APPLE__)
    TEST(DecoderFactory, RenderAdapterWithoutDecodeFramesKeepsTheSoftwareDecoder) {
        constexpr int64_t kMissingAdapter = 0x7fff'ffff'0000'0001;
        int encoder_probes = 0;
        DecodeProbes decode;
        decode.support = {.av1 = true, .h264 = true};
        auto hardware = probed_hardware(encoder_probes, decode);
        hardware->set_encoder("auto");
        hardware->set_render_adapter(kMissingAdapter);
        auto factory = create_video_decoder_factory(hardware);
        const webrtc::SdpVideoFormat av1("AV1");
        EXPECT_TRUE(factory->QueryCodecSupport(av1, false, std::nullopt).is_power_efficient);
        auto decoder = factory->Create(webrtc::CreateEnvironment(), av1);
        ASSERT_NE(decoder, nullptr);
        webrtc::VideoDecoder::Settings settings;
        settings.set_codec_type(webrtc::kVideoCodecAV1);
        ASSERT_TRUE(decoder->Configure(settings));
        EXPECT_FALSE(decoder->GetDecoderInfo().is_hardware_accelerated);
        EXPECT_EQ(decoder->GetDecoderInfo().implementation_name, "dav1d");
        EXPECT_EQ(decode.count(kMissingAdapter), 1);
        EXPECT_EQ(decoder->Release(), 0);
    }
#endif

    TEST(DecoderFactory, SoftwareSelectionDoesNotProbeGpuOrAdvertiseHardware) {
        int probes = 0;
        auto hardware = unavailable_hardware(probes);
        EXPECT_FALSE(prefers_h264_receive(*hardware));
        auto factory = create_video_decoder_factory(hardware);
        auto builtin = webrtc::CreateBuiltinVideoDecoderFactory();
        auto expected_formats = builtin->GetSupportedFormats();
        if (std::ranges::any_of(expected_formats, [](const auto& f) { return f.name == "H264"; }))
            expected_formats.emplace_back("HYBRIDTILE1");
        EXPECT_EQ(factory->GetSupportedFormats(), expected_formats);
        const webrtc::SdpVideoFormat av1("AV1");
        const auto support = factory->QueryCodecSupport(av1, false, std::nullopt);
        EXPECT_TRUE(support.is_supported);
        EXPECT_FALSE(support.is_power_efficient);
        auto decoder = factory->Create(webrtc::CreateEnvironment(), av1);
        ASSERT_NE(decoder, nullptr);
        webrtc::VideoDecoder::Settings settings;
        settings.set_codec_type(webrtc::kVideoCodecAV1);
        ASSERT_TRUE(decoder->Configure(settings));
        EXPECT_FALSE(decoder->GetDecoderInfo().is_hardware_accelerated);
        EXPECT_EQ(decoder->GetDecoderInfo().implementation_name, "dav1d");
        EXPECT_EQ(probes, 0);
        EXPECT_EQ(decoder->Release(), 0);
    }

    TEST(DecoderFactory, SelectedGpuEncoderIsNotProbedForDecoding) {
        int probes = 0;
        auto hardware = unavailable_hardware(probes);
        hardware->set_encoder("nvenc");
        EXPECT_FALSE(prefers_h264_receive(*hardware));
        auto factory = create_video_decoder_factory(hardware);
        const webrtc::SdpVideoFormat av1("AV1");
        EXPECT_FALSE(factory->QueryCodecSupport(av1, false, std::nullopt).is_power_efficient);
        auto decoder = factory->Create(webrtc::CreateEnvironment(), av1);
        ASSERT_NE(decoder, nullptr);
        webrtc::VideoDecoder::Settings settings;
        settings.set_codec_type(webrtc::kVideoCodecAV1);
        ASSERT_TRUE(decoder->Configure(settings));
        EXPECT_FALSE(decoder->GetDecoderInfo().is_hardware_accelerated);
        EXPECT_EQ(probes, 0);
        EXPECT_EQ(decoder->Release(), 0);
    }

    TEST(DecoderFactory, UnknownFormatDoesNotProbeOrCreateDecoder) {
        int probes = 0;
        auto hardware = unavailable_hardware(probes);
        hardware->set_encoder("nvenc");
        auto factory = create_video_decoder_factory(hardware);
        const webrtc::SdpVideoFormat unknown("unknown-codec");
        EXPECT_FALSE(factory->QueryCodecSupport(unknown, false, std::nullopt).is_supported);
        EXPECT_EQ(factory->Create(webrtc::CreateEnvironment(), unknown), nullptr);
        EXPECT_EQ(probes, 0);
    }
} // namespace
