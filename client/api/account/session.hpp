#pragma once

#include "api/gen/operations.hpp"
#include "api/request.hpp"
#include "api/retry.hpp"
#include "api/tokens.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::account {

    struct StoredSession {
        std::string refresh_token;
        handlers::Username username;
        handlers::UserId user_id;

        bool operator==(const StoredSession&) const;
    };

    enum class SignInKind
    {
        LogIn,
        Register,
        Restore,
    };

    enum class SignOutReason
    {
        LoggedOut,
        Expired,
        Revoked,
        Interrupted,
    };

    class TokenSession {
    public:
        using Waiter = std::function<void(bool)>;
        using TokenAnswer = api::Answer<handlers::AuthLogin>;
        using UserAnswer = api::Answer<handlers::UsersGet>;
        using StoredDone = std::function<void(std::optional<StoredSession>)>;
        struct Storage {
            std::function<void(const StoredSession&, Waiter)> save;
            std::function<void(Waiter)> clear;
            std::function<void(StoredDone)> load{};
            std::function<void()> cancel_load{};
            std::function<void(const StoredSession&, Waiter)> renew{};
        };
        struct Listener {
            std::function<void()> pending;
            std::function<void()> signed_in;
            std::function<void()> renewed;
            std::function<void(SignOutReason)> signed_out;
            std::function<void(SignInKind, const api::Failure&)> sign_in_failed;
            std::function<void()> restore_failed;
            std::function<void()> storage_failed{};
            std::function<void(const StoredSession&)> restoring{};
            std::function<bool(const api::Failure&)> refresh_rejected_for_update{};
            std::function<void(std::chrono::milliseconds, std::function<void()>)> retry_after{};
        };

        TokenSession(handlers::RestApi& api, Storage storage, Listener listener);
        TokenSession(const TokenSession&) = delete;
        TokenSession& operator=(const TokenSession&) = delete;

        void log_in(const handlers::LoginRequest& credentials);
        void register_account(const handlers::RegisterRequest& account);
        void cancel_restore();
        void restore();
        void restore(const std::optional<StoredSession>& stored);
        bool suspend();
        void log_out(bool revoke_session = true);
        void revoked();
        void refresh(Waiter waiter);
        void fresh(Waiter waiter, api::WallClock::time_point now);

        [[nodiscard]] bool signed_in() const noexcept;
        [[nodiscard]] bool refresh_deferred() const noexcept;
        [[nodiscard]] bool pending() const noexcept;
        [[nodiscard]] bool restoring() const noexcept;
        [[nodiscard]] const handlers::User* identity() const noexcept;
        [[nodiscard]] std::string_view access_token() const noexcept;

    private:
        enum class Stage
        {
            Out,
            LoadingStored,
            PersistingSignIn,
            SigningIn,
            LoadingAccount,
            Active,
            Refreshing,
            RefreshBackoff,
            RestoreBackoff,
        };

        std::optional<std::uint64_t> begin(SignInKind kind, handlers::Username username);
        void answered(std::uint64_t id, const TokenAnswer& reply);
        void answered(std::uint64_t id, const UserAnswer& reply);
        void tokens_answered(const TokenAnswer& reply);
        void persist_sign_in();
        void renew_tokens(const handlers::TokenPair& pair);
        void cancel_refresh(bool restoring);

        void send_refresh(bool restoring);
        void load_account();
        bool retry(const api::Failure& failure);
        void schedule_retry(Stage resume, std::chrono::milliseconds minimum = {});
        void clear_storage();
        void account_answered(const UserAnswer& reply);
        void refreshed(const TokenAnswer& reply);
        void clear();
        void sign_in_failed(SignInKind kind, const api::Failure& failure);
        void revoke(const std::string& access_token, const std::string& refresh_token);

        template<class Reply>
        auto answer(std::uint64_t id) {
            return [this, alive = std::weak_ptr(alive_), id](const Reply& reply) {
                if (!alive.expired()) {
                    answered(id, reply);
                }
            };
        }

        handlers::RestApi& api_;
        const Storage storage_;
        const Listener listener_;
        const std::shared_ptr<int> alive_ = std::make_shared<int>(0);
        Stage stage_ = Stage::Out;
        SignInKind sign_in_kind_ = SignInKind::LogIn;
        handlers::Username username_;
        handlers::UserId user_id_;
        handlers::User identity_;
        std::string access_token_;
        std::string refresh_token_;
        std::size_t retry_attempt_ = 0;
        std::vector<Waiter> waiters_;
        std::uint64_t request_ = 0;
    };

} // namespace driscord::account
