#include "api/account/session.hpp"

#include "api/gen/operations.hpp"
#include "utils/log.hpp"

#include <utility>

namespace driscord::account {

    namespace {

        bool usable(const handlers::TokenPair& pair) {
            return !pair.access_token.empty() && !pair.refresh_token.empty() && pair.user_id.value > 0;
        }

        void notify(std::vector<TokenSession::Waiter> waiters, bool ok) {
            for (auto& done : waiters) {
                done(ok);
            }
        }

        std::string_view failure_reason(const api::Failure& failure) {
            if (!failure.status) {
                for (const auto* code : {"request_timeout",
                                         "host_not_found",
                                         "connection_refused",
                                         "secure_connection_failed",
                                         "connection_failed",
                                         "client_busy"}) {
                    if (failure.code == code)
                        return code;
                }
            }
            return api::to_string(failure.fault);
        }

        bool rejected(const api::Failure& failure) {
            return (failure.status == 401 || failure.status == 403) && api::refused_credentials(failure.fault);
        }

        api::Failure malformed() { return {.fault = api::Fault::Malformed, .status = std::nullopt, .detail = {}}; }

    } // namespace

    bool StoredSession::operator==(const StoredSession&) const = default;

    TokenSession::TokenSession(handlers::RestApi& api, Storage storage, Listener listener)
        : api_(api)
        , storage_(std::move(storage))
        , listener_(std::move(listener)) {}

    void TokenSession::revoke(const std::string& access_token, const std::string& refresh_token) {
        api_.auth_logout({.body = {.refresh_token = refresh_token}},
                         [](const api::Answer<handlers::AuthLogout>&) {},
                         {.bearer_token = access_token});
    }

    void TokenSession::log_in(const handlers::LoginRequest& credentials) {
        cancel_restore();
        if (const auto id = begin(SignInKind::LogIn, credentials.username)) {
            api_.auth_login({.body = credentials}, answer<TokenAnswer>(*id));
        }
    }

    void TokenSession::register_account(const handlers::RegisterRequest& account) {
        cancel_restore();
        if (const auto id = begin(SignInKind::Register, account.username)) {
            api_.auth_register({.body = account}, answer<TokenAnswer>(*id));
        }
    }

    void TokenSession::cancel_restore() {
        if (!restoring())
            return;
        if (storage_.cancel_load)
            storage_.cancel_load();
        clear();
        listener_.pending();
    }

    void TokenSession::restore() {
        if (stage_ != Stage::Out)
            return;
        if (!storage_.load) {
            LOG_INFO() << "[auth] restore skipped reason=no_storage";
            listener_.restore_failed();
            return;
        }
        const auto id = ++request_;
        stage_ = Stage::LoadingStored;
        listener_.pending();
        storage_.load([this, alive = std::weak_ptr(alive_), id](std::optional<StoredSession> stored) {
            if (alive.expired() || request_ != id || stage_ != Stage::LoadingStored)
                return;
            if (!stored || stored->refresh_token.empty() || stored->user_id.value <= 0) {
                LOG_INFO() << "[auth] restore skipped reason=" << (stored ? "invalid_session" : "no_usable_session");
                stage_ = Stage::Out;
                listener_.pending();
                listener_.restore_failed();
                return;
            }
            if (listener_.restoring)
                listener_.restoring(*stored);
            if (alive.expired() || request_ != id || stage_ != Stage::LoadingStored)
                return;
            stage_ = Stage::Out;
            restore(stored);
        });
    }

    void TokenSession::restore(const std::optional<StoredSession>& stored) {
        if (stage_ != Stage::Out) {
            return;
        }
        if (!stored || stored->refresh_token.empty() || stored->user_id.value <= 0) {
            LOG_INFO() << "[auth] restore skipped reason=missing_or_invalid_session";
            listener_.restore_failed();
            return;
        }
        if (const auto id = begin(SignInKind::Restore, stored->username)) {
            if (*id != request_)
                return;
            user_id_ = stored->user_id;
            refresh_token_ = stored->refresh_token;
            send_refresh(true);
        }
    }

    std::optional<std::uint64_t> TokenSession::begin(SignInKind kind, handlers::Username username) {
        if (stage_ != Stage::Out) {
            return std::nullopt;
        }
        const auto id = ++request_;
        stage_ = Stage::SigningIn;
        sign_in_kind_ = kind;
        username_ = std::move(username);
        listener_.pending();
        return id;
    }

    bool TokenSession::suspend() {
        if (stage_ != Stage::Active && stage_ != Stage::RefreshBackoff)
            return false;
        log_out(false);
        return true;
    }

    void TokenSession::log_out(bool revoke_session) {
        const bool was_pending = pending();
        const bool have_tokens = !access_token_.empty() && !refresh_token_.empty();
        const auto access_token = std::move(access_token_);
        const auto refresh_token = std::move(refresh_token_);
        auto waiters = std::move(waiters_);
        clear();
        if (was_pending) {
            listener_.pending();
        }
        if (revoke_session) {
            if (have_tokens) {
                revoke(access_token, refresh_token);
            }
            clear_storage();
        }
        listener_.signed_out(SignOutReason::LoggedOut);
        notify(std::move(waiters), false);
    }

    void TokenSession::revoked() {
        const bool was_pending = stage_ == Stage::LoadingAccount || stage_ == Stage::PersistingSignIn ||
                                 (stage_ == Stage::SigningIn && sign_in_kind_ == SignInKind::Restore);
        if (!signed_in() && !was_pending && stage_ != Stage::RestoreBackoff) {
            return;
        }
        auto waiters = std::move(waiters_);
        clear();
        if (was_pending) {
            listener_.pending();
        }
        clear_storage();
        listener_.signed_out(SignOutReason::Revoked);
        notify(std::move(waiters), false);
    }

    void TokenSession::answered(std::uint64_t id, const TokenAnswer& reply) {
        if (id != request_) {
            return;
        }
        const bool restoring = stage_ == Stage::SigningIn && sign_in_kind_ == SignInKind::Restore;
        if ((restoring || stage_ == Stage::Refreshing) && !reply && reply.error().status == 426 &&
            reply.error().code == "client_update_required") {
            const auto alive = std::weak_ptr(alive_);
            const bool required =
                !listener_.refresh_rejected_for_update || listener_.refresh_rejected_for_update(reply.error());
            if (alive.expired() || request_ != id)
                return;
            if (!restoring && required)
                return log_out(false);
            return cancel_refresh(restoring);
        }
        if (stage_ == Stage::SigningIn) {
            return tokens_answered(reply);
        }
        if (stage_ == Stage::Refreshing) {
            return refreshed(reply);
        }
    }

    void TokenSession::answered(std::uint64_t id, const UserAnswer& reply) {
        if (stage_ == Stage::LoadingAccount && request_ == id) {
            account_answered(reply);
        }
    }

    void TokenSession::tokens_answered(const TokenAnswer& pair) {
        const auto kind = sign_in_kind_;
        if (!pair || !usable(*pair)) {
            if (kind == SignInKind::Restore && retry(pair ? malformed() : pair.error()))
                return;
            clear();
            listener_.pending();
            return sign_in_failed(kind, pair ? malformed() : pair.error());
        }
        if (kind == SignInKind::Restore && user_id_.value > 0 && pair->user_id != user_id_) {
            LOG_WARNING() << "[auth] restore failed stage=refresh reason=account_mismatch";
            clear_storage();
            sign_in_failed(kind, malformed());
            listener_.pending();
            return;
        }
        user_id_ = pair->user_id;
        if (kind == SignInKind::Restore)
            renew_tokens(*pair);
        else {
            access_token_ = pair->access_token;
            refresh_token_ = pair->refresh_token;
        }
        load_account();
    }

    void TokenSession::load_account() {
        const auto id = ++request_;
        stage_ = Stage::LoadingAccount;
        api_.users_get({.user_id = user_id_}, answer<UserAnswer>(id));
    }

    void TokenSession::account_answered(const UserAnswer& user) {
        const auto kind = sign_in_kind_;
        if (!user || user->id != std::optional(user_id_)) {
            if (kind == SignInKind::Restore && !user) {
                if (retry(user.error()))
                    return;
                clear();
                listener_.pending();
                listener_.restore_failed();
                return;
            }
            if (user)
                LOG_WARNING() << "[auth] sign-in failed stage=profile reason=account_mismatch";
            const auto access = std::move(access_token_);
            const auto refresh = std::move(refresh_token_);
            clear();
            listener_.pending();
            revoke(access, refresh);
            if (kind == SignInKind::Restore)
                clear_storage();
            return sign_in_failed(kind, user ? malformed() : user.error());
        }
        identity_ = *user;
        if (kind == SignInKind::Restore) {
            stage_ = Stage::Active;
            retry_attempt_ = 0;
            listener_.pending();
            listener_.signed_in();
            return;
        }
        persist_sign_in();
    }

    void TokenSession::sign_in_failed(SignInKind kind, const api::Failure& failure) {
        clear();
        if (kind == SignInKind::LogIn || kind == SignInKind::Register) {
            listener_.sign_in_failed(kind, failure);
            return;
        } else if (kind == SignInKind::Restore) {
            if (rejected(failure)) {
                clear_storage();
            }
            listener_.restore_failed();
            return;
        }

        LOG_ERROR() << "Token session: unknown sign-in kind " << static_cast<int>(kind);
        listener_.restore_failed();
        return;
    }

    void TokenSession::refreshed(const TokenAnswer& pair) {
        if ((!pair || !usable(*pair)) && retry(pair ? malformed() : pair.error()))
            return;
        auto waiters = std::exchange(waiters_, {});
        stage_ = Stage::Active;
        if (pair && usable(*pair) && pair->user_id == identity_.id) {
            username_ = identity_.username;
            user_id_ = *identity_.id;
            retry_attempt_ = 0;
            renew_tokens(*pair);
            const auto alive = std::weak_ptr(alive_);
            const auto request = request_;
            listener_.renewed();
            notify(std::move(waiters), !alive.expired() && request_ == request && signed_in());
            return;
        }
        if ((pair && usable(*pair)) || (!pair && rejected(pair.error()))) {
            clear();
            clear_storage();
            listener_.signed_out(SignOutReason::Expired);
        }
        notify(std::move(waiters), false);
    }

    void TokenSession::refresh(Waiter waiter) {
        if (!signed_in() || stage_ == Stage::RefreshBackoff) {
            waiter(false);
            return;
        }
        waiters_.push_back(std::move(waiter));
        if (stage_ == Stage::Refreshing)
            return;
        send_refresh(false);
    }

    void TokenSession::clear_storage() {
        if (storage_.clear)
            storage_.clear([](bool ok) {
                if (!ok)
                    LOG_WARNING() << "[auth] could not remove saved session";
            });
    }

    void TokenSession::send_refresh(bool restoring) {
        stage_ = restoring ? Stage::SigningIn : Stage::Refreshing;
        handlers::AuthRefresh request{.body = {.refresh_token = refresh_token_}};
        api_.auth_refresh(request, answer<TokenAnswer>(++request_));
    }

    bool TokenSession::retry(const api::Failure& failure) {
        const bool profile = stage_ == Stage::LoadingAccount;
        const auto status = failure.status.value_or(0);
        const bool transient = failure.fault == api::Fault::Offline || failure.fault == api::Fault::ServerFailed ||
                               api::unreadable(failure.fault) || (!status && failure.code == "client_busy") ||
                               status == 408 || status == 429;
        const bool expired = profile && status == 401 && api::needs_refresh(access_token_, api::WallClock::now());
        const bool again = listener_.retry_after && (transient || expired);
        LOG_WARNING() << "[auth] stage=" << (profile ? "profile" : "refresh") << " reason=" << failure_reason(failure)
                      << " status=" << status << " retry=" << again;
        if (!again)
            return false;

        schedule_retry(expired ? Stage::SigningIn : stage_, std::chrono::seconds(failure.retry_after.value_or(0)));
        return true;
    }

    void TokenSession::schedule_retry(Stage resume, std::chrono::milliseconds minimum) {
        const auto id = ++request_;
        const bool active = signed_in();
        stage_ = active ? Stage::RefreshBackoff : Stage::RestoreBackoff;
        const auto delay = std::max(api::backoff_delay(retry_attempt_++), minimum);
        listener_.retry_after(delay, [this, alive = std::weak_ptr(alive_), id, active, resume] {
            if (alive.expired() || request_ != id)
                return;
            stage_ = resume;
            if (!active) {
                listener_.pending();
                if (alive.expired() || request_ != id)
                    return;
            }
            if (resume == Stage::LoadingAccount)
                load_account();
            else
                send_refresh(!active);
        });
        if (active)
            notify(std::exchange(waiters_, {}), false);
        else
            listener_.pending();
    }

    void TokenSession::cancel_refresh(bool restoring) {
        if (restoring) {
            clear();
            listener_.pending();
            listener_.restore_failed();
            return;
        }
        stage_ = Stage::Active;
        notify(std::exchange(waiters_, {}), false);
    }

    void TokenSession::renew_tokens(const handlers::TokenPair& pair) {
        access_token_ = pair.access_token;
        if (refresh_token_ == pair.refresh_token)
            return;
        refresh_token_ = pair.refresh_token;
        const auto& save = storage_.renew ? storage_.renew : storage_.save;
        if (save)
            save({.refresh_token = refresh_token_, .username = username_, .user_id = user_id_}, [](bool ok) {
                if (!ok)
                    LOG_WARNING() << "[auth] refresh persistence failed";
            });
    }

    void TokenSession::persist_sign_in() {
        const auto id = ++request_;
        stage_ = Stage::PersistingSignIn;
        auto saved = [this, alive = std::weak_ptr(alive_), id](bool ok) {
            if (alive.expired() || request_ != id)
                return;
            if (!ok) {
                LOG_WARNING() << "[auth] session persistence failed reason=storage_write";
                if (listener_.storage_failed)
                    listener_.storage_failed();
                if (alive.expired() || request_ != id)
                    return;
            }
            retry_attempt_ = 0;
            stage_ = Stage::Active;
            listener_.pending();
            listener_.signed_in();
        };
        if (storage_.save)
            storage_.save({.refresh_token = refresh_token_, .username = username_, .user_id = user_id_},
                          std::move(saved));
        else
            saved(false);
    }

    void TokenSession::fresh(Waiter waiter, api::WallClock::time_point now) {
        if (!signed_in()) {
            waiter(false);
            return;
        }
        if (api::needs_refresh(access_token_, now)) {
            return refresh(std::move(waiter));
        }
        waiter(true);
    }

    bool TokenSession::refresh_deferred() const noexcept { return stage_ == Stage::RefreshBackoff; }

    bool TokenSession::signed_in() const noexcept {
        return stage_ == Stage::Active || stage_ == Stage::Refreshing || stage_ == Stage::RefreshBackoff;
    }

    bool TokenSession::pending() const noexcept {
        return stage_ == Stage::LoadingStored || stage_ == Stage::SigningIn || stage_ == Stage::PersistingSignIn ||
               stage_ == Stage::LoadingAccount;
    }

    bool TokenSession::restoring() const noexcept {
        return stage_ == Stage::LoadingStored || stage_ == Stage::RestoreBackoff ||
               (sign_in_kind_ == SignInKind::Restore && pending());
    }

    const handlers::User* TokenSession::identity() const noexcept { return signed_in() ? &identity_ : nullptr; }

    std::string_view TokenSession::access_token() const noexcept {
        return signed_in() || stage_ == Stage::LoadingAccount ? access_token_ : std::string_view{};
    }

    void TokenSession::clear() {
        ++request_;
        stage_ = Stage::Out;
        username_ = {};
        user_id_ = {};
        identity_ = {};
        access_token_.clear();
        refresh_token_.clear();

        retry_attempt_ = 0;
        waiters_.clear();
    }

} // namespace driscord::account
