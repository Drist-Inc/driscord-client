#include "update/manifest.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json/read.hpp>

#include <algorithm>
#include <cmath>

namespace {
    constexpr std::int64_t kMaxArchiveBytes = std::int64_t{1} << 30;
    using namespace driscord;
    using namespace driscord::update;
    using Object = rfl::Generic::Object;

    std::optional<rfl::Generic> field(const Object& object, const std::string& key) {
        auto value = object.get(key);
        return value ? std::optional(std::move(*value)) : std::nullopt;
    }

    std::string text_of(const Object& object, const std::string& key) {
        const auto value = field(object, key);
        auto text = value ? value->to_string() : rfl::error("missing");
        return text ? std::move(*text) : std::string();
    }

    bool is_one(const Object& object, const std::string& key) {
        const auto value = field(object, key);
        const auto number = value ? value->to_double() : rfl::error("missing");
        return number && *number == 1.0;
    }

    std::int64_t size_of(const Object& object, const std::string& key) {
        const auto value = field(object, key);
        if (!value) {
            return 0;
        }
        if (const auto integer = value->to_int64()) {
            return *integer;
        }
        if (const auto real = value->to_double()) {
            return std::isfinite(*real) && std::abs(*real) < 9.0e18 ? std::int64_t(*real) : -1;
        }
        return 0;
    }

    bool is_plain_file_name(std::string_view name) {
        return !name.empty() && name.front() != '.' && name.find('/') == std::string_view::npos &&
               name.find('\\') == std::string_view::npos;
    }

    bool is_relative_url(std::string_view url) {
        if (url.empty() || url.front() == '/' || url.find('\\') != std::string_view::npos ||
            url.find(':') != std::string_view::npos) {
            return false;
        }
        for (std::size_t start = 0;;) {
            const auto end = url.find('/', start);
            const auto segment = url.substr(start, end == std::string_view::npos ? url.npos : end - start);
            if (segment.empty() || segment == "..") {
                return false;
            }
            if (end == std::string_view::npos) {
                return true;
            }
            start = end + 1;
        }
    }

    bool is_sha256_hex(std::string_view text) {
        return text.size() == 64 &&
               std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
    }

    std::unexpected<std::string> rejected(std::string reason) { return std::unexpected(std::move(reason)); }

    std::optional<std::int64_t> integer_of(const Object& object, const std::string& key) {
        const auto value = field(object, key);
        if (!value)
            return std::nullopt;
        const auto result = value->to_int64();
        return result ? std::optional(*result) : std::nullopt;
    }
} // namespace

namespace driscord::update {

    std::expected<CompatibilityPolicy, std::string>
    verified_compatibility_policy(std::string_view document,
                                  std::string_view signature,
                                  std::span<const minisign::PublicKey> trusted_keys,
                                  std::string_view expected_project,
                                  std::string_view expected_api_origin,
                                  std::chrono::system_clock::time_point now) {
        if (const auto verdict = minisign::verify_detached(document, signature, trusted_keys); !verdict)
            return rejected("compatibility signature rejected: " + verdict.error());

        const auto parsed = rfl::json::read<rfl::Generic>(document);
        auto object = parsed ? parsed->to_object() : rfl::error("not JSON");
        if (!object || !is_one(*object, "schema"))
            return rejected("unsupported compatibility policy schema");
        if (expected_project.empty() || text_of(*object, "project") != expected_project ||
            expected_api_origin.empty() || text_of(*object, "api_origin") != expected_api_origin)
            return rejected("compatibility policy is for another server");

        const auto revision = integer_of(*object, "revision");
        const auto seconds = integer_of(*object, "expires_at");
        if (!revision || *revision <= 0 || !seconds || *seconds <= 0)
            return rejected("invalid compatibility revision or expiration");
        const std::chrono::sys_seconds expires_at{std::chrono::seconds{*seconds}};
        if (expires_at <= std::chrono::floor<std::chrono::seconds>(now))
            return rejected("compatibility policy expired");

        const auto minimum_field = field(*object, "minimum_version");
        const auto minimum = minimum_field ? minimum_field->to_string() : rfl::error("missing");
        if (!minimum)
            return rejected("compatibility policy has no minimum version");
        const auto version = Version::parse(*minimum);
        if (!minimum->empty() && !version)
            return rejected("invalid compatibility minimum version");
        return CompatibilityPolicy{
            .revision = static_cast<std::uint64_t>(*revision),
            .expires_at = expires_at,
            .minimum_version = version,
        };
    }

    std::expected<Manifest, std::string> parse_manifest(std::string_view json,
                                                        std::string_view expected_channel,
                                                        std::string_view expected_target,
                                                        std::string_view archive_suffix,
                                                        std::string_view expected_project) {
        const auto parsed = rfl::json::read<rfl::Generic>(json);
        auto root = parsed ? parsed->to_object() : rfl::error("not JSON");
        if (!root) {
            return rejected("manifest is not a JSON object");
        }
        const Object& document = *root;
        if (!is_one(document, "schema")) {
            return rejected("unsupported manifest schema");
        }
        if (text_of(document, "project") != expected_project) {
            return rejected("manifest is for another project");
        }
        auto channel = text_of(document, "channel");
        if (channel != expected_channel) {
            return rejected("manifest channel '" + channel + "' does not match '" + std::string(expected_channel) +
                            "'");
        }
        auto target = text_of(document, "target");
        if (target != expected_target) {
            return rejected("manifest target '" + target + "' does not match '" + std::string(expected_target) + "'");
        }
        auto version = Version::parse(text_of(document, "version"));
        if (!version) {
            return rejected("manifest version is not a version");
        }

        const auto files_field = field(document, "files");
        const auto files = files_field ? files_field->to_array() : rfl::error("missing");
        if (files) {
            for (const auto& value : *files) {
                const auto object = value.to_object();
                if (!object) {
                    continue;
                }
                const Object& entry = *object;
                FileEntry file{
                    .name = text_of(entry, "name"),
                    .sha256 = text_of(entry, "sha256"),
                    .size = size_of(entry, "size"),
                    .url = text_of(entry, "url"),
                };
                if (!file.name.ends_with(archive_suffix)) {
                    continue;
                }
                if (!is_plain_file_name(file.name)) {
                    return rejected("file '" + file.name + "' has a name with a path");
                }
                if (!is_sha256_hex(file.sha256)) {
                    return rejected("file '" + file.name + "' has no valid sha256");
                }
                if (file.size <= 0 || file.size > kMaxArchiveBytes) {
                    return rejected("file '" + file.name + "' has an implausible size");
                }
                if (!is_relative_url(file.url)) {
                    return rejected("file '" + file.name + "' has a non-relative url");
                }
                return Manifest{
                    .version = std::move(*version),
                    .channel = std::move(channel),
                    .target = std::move(target),
                    .notes = text_of(document, "notes"),
                    .file = std::move(file),
                };
            }
        }
        return rejected("manifest carries no '" + std::string(archive_suffix) + "' archive");
    }

    std::expected<Manifest, std::string> verified_manifest(std::string_view manifest,
                                                           std::string_view signature,
                                                           std::string_view channel,
                                                           std::span<const minisign::PublicKey> trusted_keys,
                                                           const ArtifactTarget& target,
                                                           std::string_view expected_project) {
        if (const auto verdict = minisign::verify_detached(manifest, signature, trusted_keys); !verdict) {
            return std::unexpected("manifest signature rejected: " + verdict.error());
        }
        auto parsed =
            parse_manifest(manifest, channel, target.manifest_target, target.archive_suffix, expected_project);
        if (!parsed) {
            return std::unexpected("manifest rejected: " + parsed.error());
        }
        return parsed;
    }

} // namespace driscord::update
