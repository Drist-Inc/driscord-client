#pragma once

#include "update/install_layout.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <string>

namespace driscord::update {

    enum class Rollback
    {
        Restored,
        Incomplete,
        Untouched,
    };

    struct SwapError {
        std::string message;
        Rollback rollback = Rollback::Restored;
    };

    using SwapResult = std::expected<void, SwapError>;

    struct FileOps {
        std::function<bool(const std::filesystem::path& from, const std::filesystem::path& to)> rename;
        int retries = 2;
    };

    bool rename_file(const std::filesystem::path& from, const std::filesystem::path& to);

    [[nodiscard]] SwapResult move_tree_per_file(const std::filesystem::path& from_dir,
                                                const std::filesystem::path& to_dir,
                                                const FileOps& ops = {});

    [[nodiscard]] SwapResult apply_payload(const std::filesystem::path& root_dir,
                                           const std::filesystem::path& payload_dir,
                                           const std::filesystem::path& backup_dir,
                                           const FileOps& ops = {});

    [[nodiscard]] SwapResult apply_image_file(const std::filesystem::path& image_path,
                                              const std::filesystem::path& downloaded_path,
                                              const std::filesystem::path& backup_dir,
                                              const FileOps& ops = {});

    [[nodiscard]] std::filesystem::path backup_dir(const InstallLayout& layout);
    // What the user is told of a failed swap; when the old files could not
    // all be restored, it names where they are.
    [[nodiscard]] std::string swap_error_text(const SwapError& error, const InstallLayout& layout);
    [[nodiscard]] SwapResult
    apply_update(const InstallLayout& layout, const std::filesystem::path& staged, const FileOps& ops = {});

    void cleanup_update_dir(const std::filesystem::path& root_dir);

} // namespace driscord::update
