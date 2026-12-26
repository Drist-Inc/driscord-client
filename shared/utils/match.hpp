#pragma once

#include <type_traits>
#include <utility>
#include <variant>

namespace utils {

    template<class... Fs>
    struct Overloaded : Fs... {
        using Fs::operator()...;
    };
    template<class... Fs>
    Overloaded(Fs...) -> Overloaded<Fs...>;

    template<class Variant, class... Fs>
    decltype(auto) Match(Variant&& v, Fs&&... fs) {
        Overloaded<std::decay_t<Fs>...> visitor{std::forward<Fs>(fs)...};
        return std::visit(visitor, std::forward<Variant>(v));
    }

} // namespace utils
