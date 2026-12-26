#pragma once

#include "api/gen/operations.hpp"
#include "api/retry.hpp"
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace driscord::soundboard {
    class Service {
    public:
        struct Listener {
            std::function<void()> changed;
            std::function<void(const api::Failure&)> failed;
            std::function<void(const std::string&, handlers::UserId)> play;
            std::function<void()> stop;
        };
        Service(handlers::RestApi rest, Listener listener);
        ~Service();
        void set_call(handlers::ServerId server, handlers::ChannelId channel);
        void leave();
        void refresh();
        void upload(std::string name, std::string pcm);
        void remove(std::int64_t id);
        void play(std::int64_t id);
        void preview(std::int64_t id);
        void receive(const handlers::SoundboardPlayedFrame& frame);
        void stop();
        [[nodiscard]] bool user_muted(handlers::UserId user) const;
        void set_user_muted(handlers::UserId user, bool muted);
        [[nodiscard]] bool busy() const;
        [[nodiscard]] const std::vector<handlers::SoundboardSound>& sounds() const;

    private:
        enum class Phase
        {
            Idle,
            Loading,
            Mutating
        };
        void fetch(std::int64_t id, handlers::UserId user, std::chrono::system_clock::time_point expiry);
        void changed();
        void failed(const api::Failure& failure);
        handlers::RestApi rest_;
        const Listener listener_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        handlers::ServerId server_{};
        handlers::ChannelId channel_{};
        Phase phase_ = Phase::Idle;
        std::uint64_t generation_ = 0;
        std::uint64_t clip_request_ = 0;
        handlers::UserId pending_user_{};
        std::set<handlers::UserId> muted_users_;
        std::vector<handlers::SoundboardSound> sounds_;
        std::map<std::string, std::chrono::system_clock::time_point> received_;
    };
} // namespace driscord::soundboard
