#include "update/version.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <tuple>

namespace {
    constexpr std::size_t kMaxText = 64;
    constexpr std::size_t kMaxNumberDigits = 9;
    using namespace driscord;
    using namespace driscord::update;

    bool is_digit(char c) { return c >= '0' && c <= '9'; }

    bool is_identifier_char(char c) {
        return is_digit(c) || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-';
    }

    bool all_digits(std::string_view text) { return !text.empty() && std::ranges::all_of(text, is_digit); }

    std::optional<int> parse_number(std::string_view text) {
        if (!all_digits(text) || text.size() > kMaxNumberDigits || (text.size() > 1 && text.front() == '0')) {
            return std::nullopt;
        }
        int value = 0;
        std::from_chars(text.data(), text.data() + text.size(), value);
        return value;
    }

    bool is_identifier(std::string_view text) {
        if (text.empty() || !std::ranges::all_of(text, is_identifier_char)) {
            return false;
        }
        return !all_digits(text) || parse_number(text).has_value();
    }

    std::uint64_t numeric_value(std::string_view identifier) {
        std::uint64_t value = 0;
        std::from_chars(identifier.data(), identifier.data() + identifier.size(), value);
        return value;
    }
} // namespace

namespace driscord::update {

    std::vector<std::string_view> split(std::string_view text, char separator) {
        std::vector<std::string_view> parts;
        for (std::size_t start = 0;;) {
            const auto end = text.find(separator, start);
            if (end == std::string_view::npos) {
                parts.push_back(text.substr(start));
                return parts;
            }
            parts.push_back(text.substr(start, end - start));
            start = end + 1;
        }
    }

    std::optional<Version> Version::parse(std::string_view text) {
        if (text.size() > kMaxText) {
            return std::nullopt;
        }
        const auto dash = text.find('-');
        const auto numbers = split(text.substr(0, dash), '.');
        if (numbers.size() != 3) {
            return std::nullopt;
        }
        const auto major = parse_number(numbers[0]);
        const auto minor = parse_number(numbers[1]);
        const auto patch = parse_number(numbers[2]);
        if (!major || !minor || !patch) {
            return std::nullopt;
        }
        Version version{*major, *minor, *patch, {}};
        if (dash == std::string_view::npos) {
            return version;
        }
        for (const auto identifier : split(text.substr(dash + 1), '.')) {
            if (!is_identifier(identifier)) {
                return std::nullopt;
            }
            version.prerelease.emplace_back(identifier);
        }
        return version;
    }

    std::string Version::to_string() const {
        std::string text = std::to_string(major) + '.' + std::to_string(minor) + '.' + std::to_string(patch);
        for (std::size_t i = 0; i < prerelease.size(); ++i) {
            text += i == 0 ? '-' : '.';
            text += prerelease[i];
        }
        return text;
    }

    std::strong_ordering operator<=>(const Version& a, const Version& b) {
        if (const auto core = std::tie(a.major, a.minor, a.patch) <=> std::tie(b.major, b.minor, b.patch); core != 0) {
            return core;
        }
        if (a.is_prerelease() != b.is_prerelease()) {
            return a.is_prerelease() ? std::strong_ordering::less : std::strong_ordering::greater;
        }
        for (std::size_t i = 0; i < std::min(a.prerelease.size(), b.prerelease.size()); ++i) {
            const std::string_view left = a.prerelease[i];
            const std::string_view right = b.prerelease[i];
            const bool left_numeric = all_digits(left);
            const bool right_numeric = all_digits(right);
            if (left_numeric && right_numeric) {
                if (const auto order = numeric_value(left) <=> numeric_value(right); order != 0) {
                    return order;
                }
                continue;
            }
            if (left_numeric != right_numeric) {
                return left_numeric ? std::strong_ordering::less : std::strong_ordering::greater;
            }
            if (const auto order = left.compare(right); order != 0) {
                return order < 0 ? std::strong_ordering::less : std::strong_ordering::greater;
            }
        }
        return a.prerelease.size() <=> b.prerelease.size();
    }

    bool Version::is_prerelease() const { return !prerelease.empty(); }

    bool operator==(const Version& a, const Version& b) { return (a <=> b) == std::strong_ordering::equal; }
} // namespace driscord::update
