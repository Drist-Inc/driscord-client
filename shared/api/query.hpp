#pragma once

#include "api/gen_support.hpp"
#include "utils/url.hpp"

#include <algorithm>
#include <charconv>
#include <vector>

namespace driscord::api {

    [[nodiscard]] std::optional<std::string> query_parameter(std::string_view target, std::string_view key);

    template<class T>
    [[nodiscard]] std::optional<T> query_scalar(std::string_view value) {
        if constexpr (std::same_as<T, bool>) {
            if (value == "true") {
                return true;
            }
            if (value == "false") {
                return false;
            }
            return std::nullopt;
        } else if constexpr (std::same_as<T, std::string>) {
            return std::string(value);
        } else if constexpr (std::integral<T>) {
            T number{};
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
            return error == std::errc{} && end == value.data() + value.size() ? std::optional(number) : std::nullopt;
        } else if constexpr (std::is_enum_v<T>) {
            return from_string<T>(value);
        } else {
            const auto inner = query_scalar<decltype(T{}.value)>(value);
            return inner ? std::optional(T{*inner}) : std::nullopt;
        }
    }

    template<class T>
    [[nodiscard]] std::optional<T> query_value(std::string_view target, std::string_view key) {
        const auto value = query_parameter(target, key);
        if (!value) {
            return std::nullopt;
        }
        if constexpr (requires(T list) { list.emplace_back(); }) {
            T items;
            std::string_view rest = *value;
            while (!rest.empty()) {
                const auto comma = rest.find(',');
                auto item = rest.substr(0, comma);
                const auto begin = item.find_first_not_of(" \t");
                if (begin != std::string_view::npos) {
                    item = item.substr(begin, item.find_last_not_of(" \t") - begin + 1);
                    if (const auto parsed = query_scalar<typename T::value_type>(item)) {
                        items.push_back(*parsed);
                    }
                }
                rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
            }
            return items;
        } else {
            return query_scalar<T>(*value);
        }
    }

    template<class T>
    [[nodiscard]] std::string query_text(const T& value) {
        if constexpr (std::same_as<T, bool>) {
            return value ? "true" : "false";
        } else if constexpr (std::is_enum_v<T>) {
            return std::string(to_string(value));
        } else if constexpr (std::integral<T>) {
            return std::to_string(value);
        } else if constexpr (requires { value.value; }) {
            return query_text(value.value);
        } else if constexpr (requires(T list) { list.emplace_back(); }) {
            std::string text;
            for (const auto& item : value) {
                if (!text.empty()) {
                    text += ',';
                }
                text += query_text(item);
            }
            return text;
        } else {
            return std::string(value);
        }
    }

    template<class T>
    void append_query(std::string& target, std::string_view key, const T& value) {
        target += target.find('?') == std::string::npos ? '?' : '&';
        target += key;
        target += '=';
        target += utils::percent_encoded(query_text(value));
    }

    [[nodiscard]] std::optional<std::string_view>
    match_path(std::string_view target, std::string_view path, std::string_view parameter = {});

    [[nodiscard]] std::optional<std::string>
    path_value(std::string_view target, std::string_view path, std::string_view parameter);

} // namespace driscord::api
