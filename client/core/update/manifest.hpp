#pragma once

#include "update/minisign.hpp"
#include "update/platform.hpp"
#include "update/version.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace driscord::update {

    struct FileEntry {
        std::string name;
        std::string sha256;
        std::int64_t size = 0;
        std::string url;
    };

    struct Manifest {
        Version version;
        std::string channel;
        std::string target;
        std::string notes;
        FileEntry file;
    };

    struct CompatibilityPolicy {
        std::uint64_t revision = 0;
        std::chrono::sys_seconds expires_at;
        std::optional<Version> minimum_version;
    };

    [[nodiscard]] std::expected<CompatibilityPolicy, std::string>
    verified_compatibility_policy(std::string_view document,
                                  std::string_view signature,
                                  std::span<const minisign::PublicKey> trusted_keys,
                                  std::string_view expected_project,
                                  std::string_view expected_api_origin,
                                  std::chrono::system_clock::time_point now);

    [[nodiscard]] std::expected<Manifest, std::string> parse_manifest(std::string_view json,
                                                                      std::string_view expected_channel,
                                                                      std::string_view expected_target,
                                                                      std::string_view archive_suffix,
                                                                      std::string_view expected_project = "driscord");

    [[nodiscard]] std::expected<Manifest, std::string>
    verified_manifest(std::string_view manifest,
                      std::string_view signature,
                      std::string_view channel,
                      std::span<const minisign::PublicKey> trusted_keys,
                      const ArtifactTarget& target,
                      std::string_view expected_project = "driscord");

} // namespace driscord::update
