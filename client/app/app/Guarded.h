#pragma once
#include <QPointer>
#include <utility>

template<typename Scope, typename Fn>
auto guarded(Scope* scope, Fn fn) {
    return [scope = QPointer<Scope>(scope), fn = std::move(fn)](auto&&... args) {
        if (scope && !scope->ended())
            fn(std::forward<decltype(args)>(args)...);
    };
}
