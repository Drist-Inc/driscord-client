#pragma once

#include <compare>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::update {

    [[nodiscard]] std::vector<std::string_view> split(std::string_view text, char separator);

    struct Version {
        int major = 0;
        int minor = 0;
        int patch = 0;
        std::vector<std::string> prerelease;

        [[nodiscard]] static std::optional<Version> parse(std::string_view text);

        [[nodiscard]] bool is_prerelease() const;
        [[nodiscard]] std::string to_string() const;

        friend std::strong_ordering operator<=>(const Version& a, const Version& b);
        friend bool operator==(const Version& a, const Version& b);
    };

} // namespace driscord::update
