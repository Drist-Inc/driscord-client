#include "media/preview_chunks.hpp"

#include "media/media_config.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace {
    using namespace driscord::media;
    using namespace driscord::media::detail;
    using namespace std::chrono_literals;

    constexpr PreviewAssembler::Clock::time_point kStarted{100s};

    template<class Integer>
    void write_big_endian(std::string& bytes, size_t offset, Integer value) {
        for (size_t index = 0; index < sizeof(Integer); ++index)
            bytes[offset + index] = static_cast<char>(value >> ((sizeof(Integer) - index - 1) * 8));
    }

    std::string chunk(uint64_t frame_id, uint32_t total, uint32_t offset, std::string_view payload) {
        std::string bytes(kPreviewChunkHeaderBytes, '\0');
        write_big_endian(bytes, 0, frame_id);
        write_big_endian(bytes, 8, total);
        write_big_endian(bytes, 12, offset);
        bytes.append(payload);
        return bytes;
    }

    std::string content(size_t size) {
        std::string bytes(size, '\0');
        for (size_t index = 0; index < size; ++index) bytes[index] = static_cast<char>(index % 256);
        return bytes;
    }
} // namespace

TEST(PreviewChunks, HeaderUsesBigEndianAndChunkPayloadsFitThePacketBudget) {
    const auto jpeg = content(kRemotePreviewChunkBytes * 2 + 123);
    constexpr uint64_t frame_id = 0x0102030405060708;
    const auto chunks = preview_chunks(jpeg, frame_id);
    ASSERT_EQ(chunks.size(), 3U);
    EXPECT_EQ(chunks[0].substr(0, 8), std::string("\1\2\3\4\5\6\7\10", 8));
    EXPECT_EQ(chunks[0].substr(8, 4), std::string("\0\0\x60\x7b", 4));
    EXPECT_EQ(chunks[0].substr(12, 4), std::string(4, '\0'));
    EXPECT_EQ(chunks[1].substr(12, 4), std::string("\0\0\x30\0", 4));
    EXPECT_EQ(chunks[2].size(), kPreviewChunkHeaderBytes + 123);
    for (const auto& bytes : chunks) EXPECT_LE(bytes.size(), kPreviewChunkHeaderBytes + kRemotePreviewChunkBytes);

    PreviewAssembler assembler;
    EXPECT_FALSE(assembler.receive(chunks[0], kStarted));
    EXPECT_FALSE(assembler.receive(chunks[1], kStarted + 20ms));
    const auto received = assembler.receive(chunks[2], kStarted + 40ms);
    ASSERT_TRUE(received);
    EXPECT_EQ(*received, jpeg);
}

TEST(PreviewChunks, EmptyOversizeAndZeroIdFramesCannotBeEncoded) {
    EXPECT_TRUE(preview_chunks({}, 1).empty());
    EXPECT_TRUE(preview_chunks("jpeg", 0).empty());
    EXPECT_TRUE(preview_chunks(std::string(kRemotePreviewJpegMaxBytes + 1, 'x'), 1).empty());
    const auto jpeg = content(kRemotePreviewJpegMaxBytes);
    const auto chunks = preview_chunks(jpeg, std::numeric_limits<uint64_t>::max());
    ASSERT_FALSE(chunks.empty());
    PreviewAssembler assembler;
    std::optional<std::string> received;
    for (const auto& bytes : chunks) received = assembler.receive(bytes, kStarted);
    ASSERT_TRUE(received);
    EXPECT_EQ(*received, jpeg);
}

TEST(PreviewAcknowledgement, RoundTripsNonzeroIdsInEightBigEndianBytes) {
    constexpr uint64_t frame_id = 0x0102030405060708;
    const auto bytes = encode_preview_ack(frame_id);
    EXPECT_EQ(bytes, std::string("\1\2\3\4\5\6\7\10", 8));
    EXPECT_EQ(decode_preview_ack(bytes), frame_id);
    EXPECT_EQ(decode_preview_ack(encode_preview_ack(1)), 1U);
    constexpr auto largest = std::numeric_limits<uint64_t>::max();
    EXPECT_EQ(decode_preview_ack(encode_preview_ack(largest)), largest);
    EXPECT_TRUE(encode_preview_ack(0).empty());
    EXPECT_FALSE(decode_preview_ack({}));
    EXPECT_FALSE(decode_preview_ack(std::string(7, '\1')));
    EXPECT_FALSE(decode_preview_ack(std::string(9, '\1')));
    EXPECT_FALSE(decode_preview_ack(std::string(8, '\0')));
}

TEST(PreviewAssembler, CompletedFrameIdRemainsAvailableForAcknowledgementUntilReset) {
    PreviewAssembler assembler;
    EXPECT_EQ(assembler.finished_frame_id(), 0U);
    EXPECT_FALSE(assembler.receive(chunk(11, 6, 0, "abc"), kStarted));
    EXPECT_EQ(assembler.finished_frame_id(), 0U);
    const auto completed = assembler.receive(chunk(11, 6, 3, "def"), kStarted + 10ms);
    ASSERT_TRUE(completed);
    EXPECT_EQ(assembler.finished_frame_id(), 11U);
    EXPECT_EQ(decode_preview_ack(encode_preview_ack(assembler.finished_frame_id())), 11U);
    EXPECT_FALSE(assembler.receive(chunk(10, 3, 0, "old"), kStarted + 20ms));
    EXPECT_EQ(assembler.finished_frame_id(), 11U);
    ASSERT_TRUE(assembler.receive(chunk(12, 3, 0, "new"), kStarted + 30ms));
    EXPECT_EQ(assembler.finished_frame_id(), 12U);
    assembler.reset();
    EXPECT_EQ(assembler.finished_frame_id(), 0U);
}

TEST(PreviewAssembler, TerminalChunkAfterTimeoutAcknowledgesTransportWithoutDeliveringAJpeg) {
    PreviewAssembler assembler;
    EXPECT_FALSE(assembler.receive(chunk(11, 6, 0, "abc"), kStarted));
    EXPECT_EQ(assembler.finished_frame_id(), 0U);
    EXPECT_FALSE(assembler.receive(chunk(11, 6, 3, "def"), kStarted + kRemotePreviewAssemblyTimeout));
    EXPECT_EQ(assembler.finished_frame_id(), 11U);
    EXPECT_FALSE(assembler.receive(chunk(10, 6, 3, "old"), kStarted + kRemotePreviewAssemblyTimeout + 1ms));
    EXPECT_EQ(assembler.finished_frame_id(), 11U);
    EXPECT_FALSE(assembler.receive(chunk(12, 9, 0, "abc"), kStarted + kRemotePreviewAssemblyTimeout + 2ms));
    EXPECT_EQ(assembler.finished_frame_id(), 11U);
    EXPECT_FALSE(assembler.receive(chunk(12, 9, 6, "ghi"), kStarted + kRemotePreviewAssemblyTimeout + 3ms));
    EXPECT_EQ(assembler.finished_frame_id(), 12U);
    EXPECT_FALSE(assembler.receive(chunk(13, 3, 2, "too long"), kStarted + kRemotePreviewAssemblyTimeout + 4ms));
    EXPECT_EQ(assembler.finished_frame_id(), 12U);
}

TEST(PreviewAssembler, NewFrameReplacesAnIncompleteOlderFrame) {
    PreviewAssembler assembler;
    const auto old_chunks = preview_chunks(content(kRemotePreviewChunkBytes + 1), 11);
    ASSERT_EQ(old_chunks.size(), 2U);
    EXPECT_FALSE(assembler.receive(old_chunks[0], kStarted));
    EXPECT_FALSE(assembler.receive(chunk(12, 6, 0, "new"), kStarted + 10ms));
    EXPECT_FALSE(assembler.receive(old_chunks[1], kStarted + 20ms));
    const auto received = assembler.receive(chunk(12, 6, 3, "est"), kStarted + 30ms);
    ASSERT_TRUE(received);
    EXPECT_EQ(*received, "newest");
    EXPECT_FALSE(assembler.receive(old_chunks[0], kStarted + 40ms));
}

TEST(PreviewAssembler, DuplicateChunksAreIgnoredAndCompletedFramesCannotReplay) {
    PreviewAssembler assembler;
    const auto first = chunk(1, 6, 0, "abc");
    EXPECT_FALSE(assembler.receive(first, kStarted));
    EXPECT_FALSE(assembler.receive(first, kStarted + 10ms));
    const auto final = chunk(1, 6, 3, "def");
    const auto received = assembler.receive(final, kStarted + 20ms);
    ASSERT_TRUE(received);
    EXPECT_EQ(*received, "abcdef");
    EXPECT_FALSE(assembler.receive(first, kStarted + 30ms));
    EXPECT_FALSE(assembler.receive(final, kStarted + 40ms));
    EXPECT_FALSE(assembler.receive(chunk(0, 3, 0, "old"), kStarted + 50ms));
}

TEST(PreviewAssembler, MissingFirstChunkAndGapsAbandonTheFrame) {
    PreviewAssembler assembler;
    EXPECT_FALSE(assembler.receive(chunk(1, 6, 3, "def"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, 6, 0, "abc"), kStarted + 1ms));
    EXPECT_FALSE(assembler.receive(chunk(2, 9, 0, "abc"), kStarted + 2ms));
    EXPECT_FALSE(assembler.receive(chunk(2, 9, 6, "ghi"), kStarted + 3ms));
    EXPECT_FALSE(assembler.receive(chunk(2, 9, 3, "def"), kStarted + 4ms));
    EXPECT_FALSE(assembler.receive(chunk(2, 9, 6, "ghi"), kStarted + 5ms));
    const auto received = assembler.receive(chunk(3, 3, 0, "new"), kStarted + 6ms);
    ASSERT_TRUE(received);
    EXPECT_EQ(*received, "new");
}

TEST(PreviewAssembler, NewFrameWithMissingFirstChunkDiscardsTheOldPartialFrame) {
    PreviewAssembler assembler;
    EXPECT_FALSE(assembler.receive(chunk(1, 6, 0, "abc"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(2, 6, 3, "def"), kStarted + 10ms));
    EXPECT_FALSE(assembler.receive(chunk(1, 6, 3, "def"), kStarted + 20ms));
    EXPECT_FALSE(assembler.receive(chunk(2, 6, 0, "abc"), kStarted + 30ms));
    EXPECT_TRUE(assembler.receive(chunk(3, 3, 0, "new"), kStarted + 40ms));
}

TEST(PreviewAssembler, MalformedSizesOffsetsAndOversizePayloadsAreRejected) {
    PreviewAssembler assembler;
    EXPECT_FALSE(assembler.receive({}, kStarted));
    EXPECT_FALSE(assembler.receive(std::string(kPreviewChunkHeaderBytes - 1, 'x'), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, 1, 0, {}), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, 0, 0, "x"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, static_cast<uint32_t>(kRemotePreviewJpegMaxBytes + 1), 0, "x"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, std::numeric_limits<uint32_t>::max(), 0, "x"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, 1, std::numeric_limits<uint32_t>::max(), "x"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, 3, 3, "x"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, 3, 2, "xy"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1,
                                         static_cast<uint32_t>(kRemotePreviewChunkBytes + 1),
                                         0,
                                         std::string(kRemotePreviewChunkBytes + 1, 'x')),
                                   kStarted));
    // Invalid headers must not reserve a frame ID or its declared allocation.
    const auto received = assembler.receive(chunk(1, 3, 0, "ok!"), kStarted);
    ASSERT_TRUE(received);
    EXPECT_EQ(*received, "ok!");
}

TEST(PreviewAssembler, ChangingTheTotalSizeAbandonsThePartialFrame) {
    PreviewAssembler assembler;
    EXPECT_FALSE(assembler.receive(chunk(1, 6, 0, "abc"), kStarted));
    EXPECT_FALSE(assembler.receive(chunk(1, 7, 3, "defg"), kStarted + 10ms));
    EXPECT_FALSE(assembler.receive(chunk(1, 6, 3, "def"), kStarted + 20ms));
    EXPECT_TRUE(assembler.receive(chunk(2, 3, 0, "new"), kStarted + 30ms));
}

TEST(PreviewAssembler, DeadlineRunsFromTheFirstChunkAndDuplicatesDoNotExtendIt) {
    PreviewAssembler assembler;
    const auto first = chunk(1, 6, 0, "abc");
    EXPECT_FALSE(assembler.receive(first, kStarted));
    EXPECT_FALSE(assembler.receive(first, kStarted + kRemotePreviewAssemblyTimeout - 1ms));
    EXPECT_FALSE(assembler.receive(chunk(1, 6, 3, "def"), kStarted + kRemotePreviewAssemblyTimeout));
    EXPECT_FALSE(assembler.receive(first, kStarted + kRemotePreviewAssemblyTimeout + 1ms));
    EXPECT_FALSE(assembler.receive(chunk(2, 6, 0, "abc"), kStarted + kRemotePreviewAssemblyTimeout + 2ms));
    const auto received = assembler.receive(chunk(2, 6, 3, "def"), kStarted + kRemotePreviewAssemblyTimeout * 2 + 1ms);
    ASSERT_TRUE(received);
    EXPECT_EQ(*received, "abcdef");
}

TEST(PreviewAssembler, ResetAllowsFrameIdsToRestartAfterReconnectOrUnpreview) {
    PreviewAssembler assembler;
    EXPECT_FALSE(assembler.receive(chunk(100, 6, 0, "abc"), kStarted));
    assembler.reset();
    const auto received = assembler.receive(chunk(1, 3, 0, "new"), kStarted + 10ms);
    ASSERT_TRUE(received);
    EXPECT_EQ(*received, "new");
    EXPECT_FALSE(assembler.receive(chunk(100, 6, 3, "def"), kStarted + 20ms));
}
