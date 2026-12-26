#include "media/audio/devices/diagnostics.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace {
    using driscord::media::detail::describe_audio_endpoint_format;
    using driscord::media::detail::parse_audio_endpoint_format;

    constexpr std::array<std::uint8_t, 18> mono_pcm{
        0x01,
        0x00,
        0x01,
        0x00,
        0x80,
        0x3e,
        0x00,
        0x00,
        0x00,
        0x7d,
        0x00,
        0x00,
        0x02,
        0x00,
        0x10,
        0x00,
        0x00,
        0x00,
    };
    constexpr std::array<std::uint8_t, 40> stereo_float{
        0xfe, 0xff, 0x02, 0x00, 0x80, 0xbb, 0x00, 0x00, 0x00, 0xdc, 0x05, 0x00, 0x08, 0x00,
        0x20, 0x00, 0x16, 0x00, 0x20, 0x00, 0x03, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71,
    };

    TEST(AudioDiagnostics, ReadsLittleEndianMonoEngineFormatWithoutOpeningADevice) {
        const auto format = parse_audio_endpoint_format(std::as_bytes(std::span(mono_pcm)));
        ASSERT_TRUE(format);
        EXPECT_EQ(format->tag, 1);
        EXPECT_EQ(format->channels, 1);
        EXPECT_EQ(format->sample_rate, 16000u);
        EXPECT_EQ(format->bytes_per_second, 32000u);
        EXPECT_EQ(format->block_align, 2);
        EXPECT_EQ(format->bits_per_sample, 16);
        EXPECT_FALSE(format->subtype);
    }

    TEST(AudioDiagnostics, DistinguishesExtensibleStereoFloatAndItsChannelMask) {
        const auto format = parse_audio_endpoint_format(std::as_bytes(std::span(stereo_float)));
        ASSERT_TRUE(format);
        EXPECT_EQ(format->tag, 0xfffe);
        EXPECT_EQ(format->channels, 2);
        EXPECT_EQ(format->sample_rate, 48000u);
        EXPECT_EQ(format->bytes_per_second, 384000u);
        EXPECT_EQ(format->bits_per_sample, 32);
        EXPECT_EQ(format->valid_bits, 32);
        EXPECT_EQ(format->channel_mask, 3u);
        ASSERT_TRUE(format->subtype);
        EXPECT_EQ(format->subtype->front(), std::byte{3});
        const auto text = describe_audio_endpoint_format(*format);
        EXPECT_NE(text.find("channels=2"), std::string::npos);
        EXPECT_NE(text.find("rate=48000"), std::string::npos);
        EXPECT_NE(text.find("channel_mask=0x3"), std::string::npos);
    }

    TEST(AudioDiagnostics, RejectsTruncatedAndInconsistentPropertyBlobs) {
        const auto bytes = std::as_bytes(std::span(stereo_float));
        for (std::size_t count = 0; count < stereo_float.size(); ++count)
            EXPECT_FALSE(parse_audio_endpoint_format(bytes.first(count))) << count;
        auto invalid = stereo_float;
        invalid[16] = 0xff;
        invalid[17] = 0xff;
        EXPECT_FALSE(parse_audio_endpoint_format(std::as_bytes(std::span(invalid))));
        invalid = stereo_float;
        invalid[16] = 4;
        EXPECT_FALSE(parse_audio_endpoint_format(std::as_bytes(std::span(invalid))));
    }

    TEST(AudioDiagnostics, AcceptsTheSixteenBytePcmFormButNotAHalfPresentExtensionLength) {
        const auto bytes = std::as_bytes(std::span(mono_pcm));
        EXPECT_TRUE(parse_audio_endpoint_format(bytes.first(16)));
        EXPECT_FALSE(parse_audio_endpoint_format(bytes.first(17)));
    }
} // namespace
