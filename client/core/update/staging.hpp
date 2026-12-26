#pragma once

#include "update/install_layout.hpp"
#include "update/platform.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace driscord::update {

    [[nodiscard]] std::string display_path(const std::filesystem::path& path);
    [[nodiscard]] std::string
    apply_hint(Artifact artifact, InstallLayout::Kind kind, bool in_install_dir, const std::string& staging);
    [[nodiscard]] bool make_directories(const std::filesystem::path& dir);
    [[nodiscard]] bool can_write_in(const std::filesystem::path& dir);

    [[nodiscard]] std::expected<void, std::string> prepare_download(const std::filesystem::path& part,
                                                                    std::int64_t size);
    [[nodiscard]] std::expected<void, std::string> finalize_download(const std::filesystem::path& part,
                                                                     const std::filesystem::path& file);
    [[nodiscard]] std::expected<void, std::string> stage_image(const std::filesystem::path& image);
    [[nodiscard]] std::expected<void, std::string> stage_installer(const std::filesystem::path& installer);
    [[nodiscard]] std::string windows_installer_arguments(std::int64_t wait_pid,
                                                          const std::filesystem::path& install_dir);
    [[nodiscard]] std::string
    windows_setup_base_url(std::string_view base_url, std::string_view project, std::string_view setup_project);
    [[nodiscard]] std::expected<void, std::string> prepare_payload(const std::filesystem::path& payload_dir);
    [[nodiscard]] std::expected<void, std::string> check_payload(const std::filesystem::path& payload_dir);

} // namespace driscord::update
