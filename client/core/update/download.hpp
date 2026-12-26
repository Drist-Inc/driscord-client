#pragma once

#include "update/hash.hpp"
#include "update/manifest.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>

namespace driscord::update {

    class DownloadCheck {
    public:
        explicit DownloadCheck(FileEntry file);

        [[nodiscard]] bool add(std::span<const std::uint8_t> chunk);
        [[nodiscard]] std::int64_t received() const;
        [[nodiscard]] double progress() const;
        [[nodiscard]] std::expected<void, std::string> finish();

    private:
        FileEntry file_;
        Sha256 hash_;
        std::int64_t received_ = 0;
    };

    [[nodiscard]] bool has_room_for(const std::filesystem::path& staging_dir, std::int64_t archive_bytes);

} // namespace driscord::update
