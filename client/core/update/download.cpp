#include "update/download.hpp"

#include <system_error>

namespace driscord::update {

    DownloadCheck::DownloadCheck(FileEntry file)
        : file_(std::move(file)) {}

    bool DownloadCheck::add(std::span<const std::uint8_t> chunk) {
        hash_.update(chunk);
        received_ += static_cast<std::int64_t>(chunk.size());
        return received_ <= file_.size;
    }

    double DownloadCheck::progress() const {
        return file_.size > 0 ? static_cast<double>(received_) / static_cast<double>(file_.size) : 0.0;
    }

    std::expected<void, std::string> DownloadCheck::finish() {
        if (received_ != file_.size) {
            return std::unexpected(std::string("download size mismatch"));
        }
        if (hash_.hex_digest() != file_.sha256) {
            return std::unexpected(std::string("download sha256 mismatch"));
        }
        return {};
    }

    bool has_room_for(const std::filesystem::path& staging_dir, std::int64_t archive_bytes) {
        std::error_code error;
        const auto space = std::filesystem::space(staging_dir, error);
        if (error) {
            return true;
        }
        return space.available >= 2 * static_cast<std::uintmax_t>(archive_bytes);
    }

    std::int64_t DownloadCheck::received() const { return received_; }

} // namespace driscord::update
