#include "api/query.hpp"

namespace driscord::api {

    std::optional<std::string> query_parameter(std::string_view target, std::string_view key) {
        const auto question = target.find('?');
        if (question == std::string_view::npos) {
            return std::nullopt;
        }
        auto query = target.substr(question + 1);
        while (!query.empty()) {
            const auto amp = query.find('&');
            const auto pair = query.substr(0, amp);
            const auto equal = pair.find('=');
            if (equal != std::string_view::npos && pair.substr(0, equal) == key) {
                return utils::percent_decoded(pair.substr(equal + 1));
            }
            query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        }
        return std::nullopt;
    }

    std::optional<std::string_view>
    match_path(std::string_view target, std::string_view path, std::string_view parameter) {
        target = target.substr(0, target.find('?'));
        std::optional<std::string_view> value = parameter.empty() ? std::optional(std::string_view{}) : std::nullopt;
        for (;;) {
            const auto slash = target.find('/');
            const auto pattern_slash = path.find('/');
            const auto segment = target.substr(0, slash);
            const auto pattern = path.substr(0, pattern_slash);
            if (pattern.starts_with('{') && pattern.ends_with('}')) {
                if (segment.empty())
                    return std::nullopt;
                if (pattern.substr(1, pattern.size() - 2) == parameter)
                    value = segment;
            } else if (segment != pattern) {
                return std::nullopt;
            }
            if (slash == std::string_view::npos || pattern_slash == std::string_view::npos)
                return slash == pattern_slash ? value : std::nullopt;
            target.remove_prefix(slash + 1);
            path.remove_prefix(pattern_slash + 1);
        }
    }

    std::optional<std::string> path_value(std::string_view target, std::string_view path, std::string_view parameter) {
        target = target.substr(0, target.find('?'));
        while (target.size() > 1 && target.back() == '/') {
            target.remove_suffix(1);
        }
        const std::string placeholder = "{" + std::string(parameter) + "}";
        const auto at = path.find(placeholder);
        if (at == std::string_view::npos) {
            return std::nullopt;
        }
        const auto prefix = path.substr(0, at);
        const auto suffix = path.substr(at + placeholder.size());
        if (!target.starts_with(prefix) || !target.ends_with(suffix) ||
            target.size() <= prefix.size() + suffix.size()) {
            return std::nullopt;
        }
        return std::string(target.substr(prefix.size(), target.size() - prefix.size() - suffix.size()));
    }

} // namespace driscord::api
