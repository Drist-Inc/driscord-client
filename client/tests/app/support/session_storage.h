#pragma once

#include "api/account/session.hpp"

#include <QCoreApplication>
#include <QMap>
#include <QTimer>

namespace session_storage {
    inline std::optional<driscord::account::StoredSession>& current() {
        static QMap<QString, std::optional<driscord::account::StoredSession>> sessions;
        return sessions[QCoreApplication::applicationName()];
    }
    inline void save(const driscord::account::StoredSession& session) { current() = session; }
    inline std::optional<driscord::account::StoredSession> load() { return current(); }
    inline void clear() { current().reset(); }
    inline driscord::account::TokenSession::Storage port() {
        return {
            .save =
                [](const auto& value, auto done) {
                    save(value);
                    QTimer::singleShot(0, [done = std::move(done)] { done(true); });
                },
            .clear =
                [](auto done) {
                    clear();
                    QTimer::singleShot(0, [done = std::move(done)] { done(true); });
                },
            .load =
                [](auto done) {
                    auto value = load();
                    QTimer::singleShot(0, [done = std::move(done), value = std::move(value)] { done(value); });
                },
        };
    }
} // namespace session_storage
