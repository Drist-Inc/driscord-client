#pragma once

#include <compare>
#include <cstddef>
#include <functional>
#include <string>

namespace driscord {

    template<typename Tag, typename T = std::string>
    struct Id {
        T value{};

        friend auto operator<=>(const Id&, const Id&) = default;
    };

} // namespace driscord

template<typename Tag, typename T>
struct std::hash<driscord::Id<Tag, T>> {
    std::size_t operator()(const driscord::Id<Tag, T>& id) const noexcept { return std::hash<T>{}(id.value); }
};
