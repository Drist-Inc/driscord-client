#pragma once

#include "api/gen/schemas.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace driscord::messages {

    // Typing in the open place: whether we type, as its other members are
    // told (on the first key, again while we keep typing, and withdrawn when
    // we stop or send), and who else types there, each for as long as their
    // last frame said. The owner decides which frames belong to the place.
    class Typing {
    public:
        using Clock = std::chrono::steady_clock;
        using Wake = std::function<void(Clock::time_point at, std::function<void()> wake)>;

        // `send` tells the open place whether we type; `changed` says who types changed.
        Typing(std::function<Clock::time_point()> now,
               Wake wake,
               std::function<void(bool active)> send,
               std::function<void()> changed);

        void own(bool active);
        void heard(handlers::UserId user, bool active, std::chrono::milliseconds remaining);
        // Their message, or our block of them, ends their typing.
        void stopped(handlers::UserId user);
        // A new place or a lost connection: nobody types and we no longer do,
        // with nothing sent. `announce` says so when who types was shown.
        void forget(bool announce);
        [[nodiscard]] std::vector<handlers::UserId> typists() const;

    private:
        void stop_later(std::uint64_t serial);
        void expire();

        const std::function<Clock::time_point()> now_;
        const Wake wake_;
        const std::function<void(bool)> send_;
        const std::function<void()> changed_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);

        std::map<handlers::UserId, Clock::time_point> typists_;
        std::optional<Clock::time_point> sent_;
        Clock::time_point keyed_{};
        std::uint64_t own_timer_ = 0;
        std::uint64_t generation_ = 0;
    };

} // namespace driscord::messages
