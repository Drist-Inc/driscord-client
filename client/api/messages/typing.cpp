#include "api/messages/typing.hpp"

#include "config.hpp"

#include <algorithm>
#include <utility>

namespace driscord::messages {

    Typing::Typing(std::function<Clock::time_point()> now,
                   Wake wake,
                   std::function<void(bool active)> send,
                   std::function<void()> changed)
        : now_(std::move(now))
        , wake_(std::move(wake))
        , send_(std::move(send))
        , changed_(std::move(changed)) {}

    void Typing::own(bool active) {
        if (!active) {
            ++own_timer_;
            if (sent_)
                send_(false);
            sent_.reset();
            return;
        }
        const auto now = now_();
        keyed_ = now;
        if (sent_ && now - *sent_ < message_config::kTypingRefresh)
            return;
        sent_ = now;
        send_(true);
        stop_later(++own_timer_);
    }

    void Typing::stop_later(std::uint64_t serial) {
        wake_(keyed_ + message_config::kTypingTTL, [this, alive = std::weak_ptr(alive_), serial] {
            if (alive.expired() || serial != own_timer_)
                return;
            if (now_() - keyed_ >= message_config::kTypingTTL)
                own(false);
            else
                stop_later(serial);
        });
    }

    void Typing::heard(handlers::UserId user, bool active, std::chrono::milliseconds remaining) {
        if (!active || remaining <= std::chrono::milliseconds::zero()) {
            typists_.erase(user);
        } else {
            const auto until =
                now_() +
                std::min(remaining, std::chrono::duration_cast<std::chrono::milliseconds>(message_config::kTypingTTL));
            typists_[user] = until;
            wake_(until, [this, alive = std::weak_ptr(alive_), generation = generation_] {
                if (!alive.expired() && generation == generation_)
                    expire();
            });
        }
        changed_();
    }

    void Typing::expire() {
        const auto now = now_();
        if (std::erase_if(typists_, [now](const auto& entry) { return entry.second <= now; }))
            changed_();
    }

    void Typing::stopped(handlers::UserId user) {
        if (typists_.erase(user))
            changed_();
    }

    void Typing::forget(bool announce) {
        typists_.clear();
        sent_.reset();
        ++own_timer_;
        ++generation_;
        if (announce)
            changed_();
    }

    std::vector<handlers::UserId> Typing::typists() const {
        std::vector<handlers::UserId> result;
        const auto now = now_();
        for (const auto& [id, until] : typists_)
            if (until > now)
                result.push_back(id);
        return result;
    }

} // namespace driscord::messages
