#include "media/preview_chunks.hpp"

#include "media/media_config.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace driscord::media::detail {
    namespace {
        template<class Integer>
        void append_big_endian(std::string& destination, Integer value) {
            for (size_t remaining = sizeof(Integer); remaining > 0; --remaining)
                destination.push_back(static_cast<char>(value >> ((remaining - 1) * 8)));
        }

        template<class Integer>
        Integer read_big_endian(std::string_view bytes) {
            Integer value = 0;
            for (const char byte : bytes) value = static_cast<Integer>((value << 8) | static_cast<unsigned char>(byte));
            return value;
        }
    } // namespace

    std::vector<std::string> preview_chunks(std::string_view jpeg, uint64_t frame_id) {
        static_assert(kRemotePreviewJpegMaxBytes <= std::numeric_limits<uint32_t>::max());
        if (!frame_id || jpeg.empty() || jpeg.size() > kRemotePreviewJpegMaxBytes)
            return {};

        std::vector<std::string> chunks;
        chunks.reserve((jpeg.size() + kRemotePreviewChunkBytes - 1) / kRemotePreviewChunkBytes);
        for (size_t offset = 0; offset < jpeg.size(); offset += kRemotePreviewChunkBytes) {
            const auto payload = jpeg.substr(offset, kRemotePreviewChunkBytes);
            std::string chunk;
            chunk.reserve(kPreviewChunkHeaderBytes + payload.size());
            append_big_endian(chunk, frame_id);
            append_big_endian(chunk, static_cast<uint32_t>(jpeg.size()));
            append_big_endian(chunk, static_cast<uint32_t>(offset));
            chunk.append(payload);
            chunks.push_back(std::move(chunk));
        }
        return chunks;
    }

    std::string encode_preview_ack(uint64_t frame_id) {
        if (!frame_id)
            return {};
        std::string bytes;
        bytes.reserve(sizeof(frame_id));
        append_big_endian(bytes, frame_id);
        return bytes;
    }

    std::optional<uint64_t> decode_preview_ack(std::string_view bytes) {
        if (bytes.size() != sizeof(uint64_t))
            return std::nullopt;
        const auto frame_id = read_big_endian<uint64_t>(bytes);
        return frame_id ? std::optional<uint64_t>{frame_id} : std::nullopt;
    }

    void PreviewAssembler::discard() {
        total_ = 0;
        started_at_ = {};
        std::string{}.swap(frame_);
    }

    void PreviewAssembler::reset() {
        discard();
        newest_id_ = 0;
        finished_id_ = 0;
    }

    std::optional<std::string> PreviewAssembler::receive(std::string_view chunk, Clock::time_point now) {
        if (total_ && now - started_at_ >= kRemotePreviewAssemblyTimeout)
            discard();
        if (chunk.size() <= kPreviewChunkHeaderBytes ||
            chunk.size() - kPreviewChunkHeaderBytes > kRemotePreviewChunkBytes)
            return std::nullopt;

        const auto frame_id = read_big_endian<uint64_t>(chunk.substr(0, 8));
        const auto total = read_big_endian<uint32_t>(chunk.substr(8, 4));
        const auto offset = read_big_endian<uint32_t>(chunk.substr(12, 4));
        const auto payload = chunk.substr(kPreviewChunkHeaderBytes);
        if (!frame_id || !total || total > kRemotePreviewJpegMaxBytes || offset >= total ||
            payload.size() > static_cast<size_t>(total - offset))
            return std::nullopt;
        // A finished transport frame releases the sender's window even after
        // assembly timed out or discarded a missing chunk.
        if (payload.size() == static_cast<size_t>(total - offset))
            finished_id_ = std::max(finished_id_, frame_id);
        if (frame_id < newest_id_)
            return std::nullopt;

        if (frame_id > newest_id_) {
            discard();
            newest_id_ = frame_id;
            if (offset != 0)
                return std::nullopt;
            total_ = total;
            started_at_ = now;
            frame_.reserve(total);
        } else if (!total_) {
            return std::nullopt;
        }

        if (total != total_ || offset > frame_.size()) {
            discard();
            return std::nullopt;
        }
        // Ignore duplicates without extending the original assembly deadline.
        if (offset < frame_.size())
            return std::nullopt;
        frame_.append(payload);
        if (frame_.size() != total_)
            return std::nullopt;

        auto completed = std::move(frame_);
        discard();
        return completed;
    }
} // namespace driscord::media::detail
