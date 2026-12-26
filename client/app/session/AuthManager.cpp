#include "session/AuthManager.h"
#include "app/Notices.h"
#include "session/FormRules.h"
#include "storage/SecretStore.h"
#include "utils/log.hpp"
#include <QPointer>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <string_view>
#include <utility>

namespace {
    namespace account = driscord::account;
    namespace api = driscord::api;
    using driscord::api::AccountForm;

    QString text(std::string_view value) {
        return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
    }
} // namespace

AuthManager::AuthManager(ApiClient* api, QObject* parent)
    : AuthManager(api, account::TokenSession::Storage{}, parent) {}

AuthManager::AuthManager(ApiClient* api, SecretStore* store, QObject* parent)
    : AuthManager(api, store->storage(), parent) {
    m_secrets = store;
    connect(store, &SecretStore::accountsChanged, this, &AuthManager::setSavedAccounts);
    connect(store, &SecretStore::storageNotice, this, [this](const QString& notice) {
        if (m_storageNotice == notice)
            return;
        m_storageNotice = notice;
        emit storageNoticeChanged();
    });
    connect(store, &SecretStore::restorationAvailable, this, &AuthManager::foundStoredSession);
}

AuthManager::AuthManager(ApiClient* api, account::TokenSession::Storage storage, QObject* parent)
    : QObject(parent)
    , m_apiClient(api)
    , m_rest(*api)
    , m_session(
          m_rest,
          std::move(storage),
          {
              .pending =
                  [this] {
                      emit authPendingChanged();
                      if (m_session.restoring() && !m_session.pending())
                          emit sessionRestoreDeferred();
                  },
              .signed_in = [this] { emit authChanged(); },
              .renewed = [this] { emit accessTokenChanged(accessToken()); },
              .signed_out = [this](account::SignOutReason why) { signedOut(why); },
              .sign_in_failed = [this](account::SignInKind kind,
                                       const api::Failure& failure) { signInFailed(kind, failure); },
              .restore_failed = [this] { emit sessionRestoreFailed(); },
              .storage_failed =
                  [this] {
                      if (m_storageNotice.isEmpty()) {
                          m_storageNotice = tr("Secure storage is unavailable. This sign-in will not be remembered.");
                          emit storageNoticeChanged();
                      }
                  },
              .restoring =
                  [this](const account::StoredSession& stored) {
                      foundStoredSession(stored.user_id.value, QString::fromStdString(stored.username.value));
                  },
              .refresh_rejected_for_update =
                  [this](const api::Failure&) { return !m_refreshRejected || m_refreshRejected(); },
              .retry_after = [this](auto delay, auto retry) { QTimer::singleShot(delay, this, std::move(retry)); },
          })
    , m_emailResetCooldown(this, [this] { emit recoveryChanged(); }) {
    api->setAuthorization([this] { return accessToken(); },
                          [this](std::function<void(bool)> done) { refreshAccessToken(std::move(done)); });
}

bool AuthManager::loggedIn() const { return m_session.signed_in(); }
bool AuthManager::refreshDeferred() const { return m_session.refresh_deferred(); }
bool AuthManager::authPending() const { return m_selectingAccount || m_session.pending(); }
bool AuthManager::restoringSession() const { return m_session.restoring(); }
bool AuthManager::accountSwitchingAvailable() const { return m_secrets != nullptr; }

QVariantList AuthManager::savedAccounts() const { return m_savedAccounts; }

void AuthManager::setSavedAccounts(QVariantList accounts) {
    if (m_savedAccounts == accounts)
        return;
    m_savedAccounts = std::move(accounts);
    emit savedAccountsChanged();
}

void AuthManager::addAccount() {
    if (!accountSwitchingAvailable() || authPending())
        return;
    if (!loggedIn())
        return cancelRestore();
    if (!m_session.suspend())
        emit loginError(tr("Your session is refreshing. Try again in a moment."));
}

void AuthManager::switchAccount(qint64 id) {
    if (!accountSwitchingAvailable() || id <= 0 || id == userId() || authPending() ||
        (m_updateBlocked && m_updateBlocked()))
        return;
    m_selectingAccount = true;
    cancelRestore();
    if (loggedIn() && !m_session.suspend()) {
        m_selectingAccount = false;
        emit loginError(tr("Your session is refreshing. Try again in a moment."));
        return;
    }
    emit authPendingChanged();
    auto done = [self = QPointer(this)](bool selected) {
        if (!self)
            return;
        self->m_selectingAccount = false;
        emit self->authPendingChanged();
        if (!selected)
            emit self->loginError(tr("Could not switch accounts."));
        self->tryRestoreSession();
    };
    m_secrets->selectAccount(id, std::move(done));
}
bool AuthManager::recoveryPending() const { return m_recoveryPending; }
bool AuthManager::emailResetCodeRequested() const { return m_emailResetCodeRequested; }
int AuthManager::emailResetCooldownSeconds() const { return m_emailResetCooldown.seconds(); }
bool AuthManager::passwordResetComplete() const { return m_passwordResetComplete; }
QString AuthManager::recoveryError() const { return m_recoveryError; }
QString AuthManager::recoveryNotice() const { return m_recoveryNotice; }
AuthManager::RecoveryFeedbackScope AuthManager::recoveryFeedbackScope() const { return m_recoveryFeedbackScope; }

QString AuthManager::accessToken() const { return text(m_session.access_token()); }

QString AuthManager::username() const {
    const auto* identity = m_session.identity();
    return identity ? QString::fromStdString(identity->username.value) : QString();
}

int AuthManager::userId() const {
    const auto* identity = m_session.identity();
    return identity && identity->id ? static_cast<int>(identity->id->value) : 0;
}

int AuthManager::usernameMaxLength() { return static_cast<int>(driscord::api::kUsernameMaxLength); }
int AuthManager::emailMaxLength() { return static_cast<int>(driscord::api::kEmailMaxLength); }
int AuthManager::inviteMaxLength() { return static_cast<int>(driscord::api::kRegistrationInviteMaxLength); }
int AuthManager::passwordMaxBytes() { return static_cast<int>(driscord::api::kPasswordMaxBytes); }
int AuthManager::newPasswordMinLength() { return static_cast<int>(driscord::api::kNewPasswordMinLength); }

bool AuthManager::canLogIn(const QString& username, const QString& password) const {
    return form_rules::accountReady(AccountForm::LogIn, username, {}, password, {});
}

bool AuthManager::canResetPassword(const QString& password) const {
    return !api::password_problem(AccountForm::Register, password.toStdString()).has_value();
}

bool AuthManager::canRegister(const QString& username,
                              const QString& email,
                              const QString& password,
                              const QString& invite) const {
    return form_rules::accountReady(AccountForm::Register, username, email, password, invite);
}

QString AuthManager::loginHint(const QString& username, const QString& password) const {
    return form_rules::accountHint(AccountForm::LogIn, username, {}, password, {});
}

QString AuthManager::registrationHint(const QString& username,
                                      const QString& email,
                                      const QString& password,
                                      const QString& invite) const {
    return form_rules::accountHint(AccountForm::Register, username, email, password, invite);
}

void AuthManager::login(const QString& username, const QString& password) {
    if ((m_updateBlocked && m_updateBlocked()) || m_selectingAccount || !canLogIn(username, password))
        return;
    cancelRestore();
    auto submit = [this, username, password] {
        if (m_selectingAccount)
            return;
        clearFormError();
        m_session.log_in({
            .username = handlers::Username{form_rules::trimmed(username).toStdString()},
            .password = password.toStdString(),
        });
    };
    if (m_updateAdmission)
        m_updateAdmission(std::move(submit));
    else
        submit();
}

void AuthManager::requestEmailPasswordReset(const QString& email) {
    const QString address = form_rules::trimmed(email);
    if (address.isEmpty() || m_recoveryPending || m_emailResetCooldown.seconds() > 0)
        return;

    const auto request = ++m_recoveryRequest;
    m_recoveryPending = true;
    m_passwordResetComplete = false;
    m_recoveryFeedbackScope = EmailRequest;
    m_recoveryError.clear();
    emit recoveryChanged();

    m_rest.auth_password_reset_email_request(
        {.body = {.email = address.toStdString()}},
        [self = QPointer<AuthManager>(this),
         request](const api::Answer<handlers::AuthPasswordResetEmailRequest>& result) {
            if (!self || self->m_recoveryRequest != request)
                return;
            self->m_recoveryPending = false;
            if (result) {
                self->m_emailResetCooldown.start(result->status == 202 ? result->retry_after.value_or(0) : 0);
                self->m_emailResetCodeRequested = true;
                self->m_recoveryNotice = tr("If that address is verified, a reset code will be sent.");
            } else {
                self->m_emailResetCooldown.start(result.error().status == 429 ? result.error().retry_after.value_or(0)
                                                                              : 0);
                self->m_recoveryError = Notices::errorText(result.error(), tr("Could not request a password reset"));
            }
            emit self->recoveryChanged();
        });
}

void AuthManager::confirmEmailPasswordReset(const QString& email, const QString& code, const QString& password) {
    const QString address = form_rules::trimmed(email);
    if (address.isEmpty() || code.size() != 8 || !canResetPassword(password) || m_recoveryPending)
        return;

    const auto request = ++m_recoveryRequest;
    m_recoveryPending = true;
    m_recoveryFeedbackScope = EmailReset;
    m_recoveryError.clear();
    m_recoveryNotice.clear();
    emit recoveryChanged();

    m_rest.auth_password_reset_email_confirm(
        {.body = {.email = address.toStdString(), .code = code.toStdString(), .new_password = password.toStdString()}},
        [self = QPointer<AuthManager>(this), request](const auto& result) {
            if (!self || self->m_recoveryRequest != request)
                return;
            self->m_recoveryPending = false;
            if (result) {
                self->m_passwordResetComplete = true;
                self->m_recoveryNotice = tr("Your password was reset. Sign in with your new password.");
            } else if (result.error().code == "invalid_recovery_proof") {
                self->m_recoveryError = tr("The email or code is invalid or expired.");
            } else {
                self->m_recoveryError = Notices::errorText(result.error(), tr("Could not reset your password"));
            }
            emit self->recoveryChanged();
        });
}

void AuthManager::resetPasswordWithRecoveryCode(const QString& username,
                                                const QString& recoveryCode,
                                                const QString& password) {
    QString normalizedCode = recoveryCode;
    normalizedCode.remove(QLatin1Char(' '));
    normalizedCode.remove(QLatin1Char('-'));
    normalizedCode = normalizedCode.toUpper();
    const QString normalizedUsername = form_rules::trimmed(username);
    if (normalizedUsername.isEmpty() || (normalizedCode.size() != 26 && normalizedCode.size() != 32) ||
        !canResetPassword(password) || m_recoveryPending)
        return;

    const auto request = ++m_recoveryRequest;
    m_recoveryPending = true;
    m_passwordResetComplete = false;
    m_recoveryFeedbackScope = RecoveryCodeReset;
    m_recoveryError.clear();
    m_recoveryNotice.clear();
    emit recoveryChanged();

    m_rest.auth_password_reset_recovery_code(
        {.body = {.username = handlers::Username{normalizedUsername.toStdString()},
                  .recovery_code = normalizedCode.toStdString(),
                  .new_password = password.toStdString()}},
        [self = QPointer<AuthManager>(this), request](const auto& result) {
            if (!self || self->m_recoveryRequest != request)
                return;
            self->m_recoveryPending = false;
            if (result) {
                self->m_passwordResetComplete = true;
                self->m_recoveryNotice = tr("Your password was reset. Sign in with your new password.");
            } else if (result.error().code == "invalid_recovery_proof") {
                self->m_recoveryError = tr("The username or recovery code is invalid or expired.");
            } else {
                self->m_recoveryError = Notices::errorText(result.error(), tr("Could not reset your password"));
            }
            emit self->recoveryChanged();
        });
}

void AuthManager::cancelPasswordRecovery() {
    ++m_recoveryRequest;
    m_recoveryPending = false;
    m_passwordResetComplete = false;
    m_recoveryError.clear();
    m_recoveryNotice.clear();
    m_recoveryFeedbackScope = NoRecoveryFeedback;
    emit recoveryChanged();
}

void AuthManager::registerUser(const QString& username,
                               const QString& email,
                               const QString& password,
                               const QString& invite) {
    if ((m_updateBlocked && m_updateBlocked()) || m_selectingAccount || !canRegister(username, email, password, invite))
        return;
    cancelRestore();
    auto submit = [this, username, email, password, invite] {
        if (m_selectingAccount)
            return;
        clearFormError();
        const QString address = form_rules::trimmed(email);
        const QString code = form_rules::trimmed(invite);
        handlers::RegisterRequest request{
            .username = handlers::Username{form_rules::trimmed(username).toStdString()},
            .email = address.isEmpty() ? std::nullopt : std::optional<std::string>(address.toStdString()),
            .password = password.toStdString(),
        };
        if (!code.isEmpty())
            request.invite_code = code.toStdString();
        m_session.register_account(request);
    };
    if (m_updateAdmission)
        m_updateAdmission(std::move(submit));
    else
        submit();
}

void AuthManager::logout() {
    clearFormError();
    m_restoringUserId = 0;
    m_restoringUsername.clear();
    emit restoringIdentityChanged();
    m_session.log_out();
}

void AuthManager::sessionRevoked() { m_session.revoked(); }

void AuthManager::tryRestoreSession() {
    if (m_updateBlocked && m_updateBlocked())
        return;
    m_restoreAnnouncement = RestoreAnnouncement::None;
    m_session.restore();
}

void AuthManager::setUpdateAdmission(std::function<bool()> blocked,
                                     std::function<void(std::function<void()>)> admit,
                                     std::function<bool()> refreshRejected) {
    m_updateBlocked = std::move(blocked);
    m_updateAdmission = std::move(admit);
    m_refreshRejected = std::move(refreshRejected);
}

void AuthManager::foundStoredSession(qint64 id, const QString& username) {
    if (!m_session.restoring() || id <= 0)
        return;
    if (m_restoringUserId != id || m_restoringUsername != username) {
        m_restoringUserId = static_cast<int>(id);
        m_restoringUsername = username;
        emit restoringIdentityChanged();
    }
    if (m_restoreAnnouncement == RestoreAnnouncement::None) {
        m_restoreAnnouncement = RestoreAnnouncement::Available;
        emit restorationAvailable();
    }
}
void AuthManager::cancelRestore() {
    if (loggedIn() || (!m_session.restoring() && !m_restoringUserId))
        return;
    m_session.cancel_restore();
    if (m_restoringUserId > 0) {
        m_restoringUserId = 0;
        m_restoringUsername.clear();
        emit restoringIdentityChanged();
        // Drop the cached view before another account can be restored.
        emit authChanged();
    }
}

QString AuthManager::storageNotice() const { return m_storageNotice; }
int AuthManager::restoringUserId() const { return m_restoringUserId; }
QString AuthManager::restoringUsername() const { return m_restoringUsername; }

void AuthManager::refreshAccessToken(std::function<void(bool)> done) { m_session.refresh(std::move(done)); }

void AuthManager::withFreshAccessToken(std::function<void(bool)> ready) {
    m_session.fresh(std::move(ready), api::WallClock::now());
}

void AuthManager::withAccessToken(api::Freshness freshness, std::function<void(bool)> ready) {
    switch (freshness) {
        case api::Freshness::Fresh:
            withFreshAccessToken(std::move(ready));
            return;
        case api::Freshness::Renewed:
            refreshAccessToken(std::move(ready));
            return;
    }
    LOG_ERROR() << "[auth] a token of unknown freshness asked for " << static_cast<int>(freshness);
    ready(false);
}

QString AuthManager::formError() const { return m_formError; }

void AuthManager::clearFormError() {
    if (m_formError.isEmpty())
        return;
    m_formError.clear();
    emit formErrorChanged();
}

void AuthManager::signInFailed(account::SignInKind kind, const api::Failure& failure) {
    if (kind == account::SignInKind::Restore) {
        emit sessionRestoreFailed();
        return;
    }
    QString message = Notices::errorText(failure);
    if (kind == account::SignInKind::LogIn && failure.fault == api::Fault::Unauthorized && failure.message.empty())
        message = tr("Wrong username or password.");
    if (failure.fault == api::Fault::Unauthorized || failure.fault == api::Fault::Forbidden ||
        failure.fault == api::Fault::Conflict || failure.fault == api::Fault::Refused) {
        m_formError = message;
        emit formErrorChanged();
    }
    if (kind == account::SignInKind::Register && failure.status == 403 && failure.code == "invite_required")
        emit registrationInviteRequired();
    emit loginError(message);
}

void AuthManager::signedOut(account::SignOutReason why) {
    m_apiClient->invalidateAuthorization();
    clearFormError();
    m_restoringUserId = 0;
    m_restoringUsername.clear();
    emit restoringIdentityChanged();
    emit authChanged();
    switch (why) {
        case account::SignOutReason::LoggedOut:
            return;
        case account::SignOutReason::Expired:
            emit loginError(tr("Your session expired. Please sign in again."));
            return;
        case account::SignOutReason::Interrupted:
            emit loginError(tr("The session refresh did not finish. Please sign in again."));
            return;
        case account::SignOutReason::Revoked:
            emit loginError(tr("Your session was ended. Please sign in again."));
            return;
    }
    LOG_ERROR() << "[auth] signed out for an unknown reason" << static_cast<int>(why);
}

const handlers::User* AuthManager::identity() const { return m_session.identity(); }

template<class Op>
void AuthManager::fetchLiveKitToken(api::Freshness freshness,
                                    void (handlers::RestApi::*method)(const Op&, api::Done<Op>, api::SendOptions),
                                    Op op,
                                    std::function<void(std::optional<handlers::LiveKitToken>)> ready) {
    withAccessToken(
        freshness,
        [self = QPointer<AuthManager>(this), method, op = std::move(op), ready = std::move(ready)](bool ok) mutable {
            if (!self)
                return;
            if (!ok) {
                ready(std::nullopt);
                return;
            }
            (self->m_rest.*method)(op,
                                   [ready = std::move(ready)](auto result) {
                                       ready(result ? std::optional(std::move(*result)) : std::nullopt);
                                   },
                                   {});
        });
}

void AuthManager::liveKitToken(handlers::ServerId server,
                               handlers::ChannelId channel,
                               api::Freshness freshness,
                               std::function<void(std::optional<handlers::LiveKitToken>)> ready) {
    fetchLiveKitToken(freshness,
                      &handlers::RestApi::livekit_token,
                      handlers::LivekitToken{server, channel},
                      std::move(ready));
}

void AuthManager::liveKitToken(handlers::ConversationId conversation,
                               handlers::PrivateCallId call,
                               api::Freshness freshness,
                               std::function<void(std::optional<handlers::LiveKitToken>)> ready) {
    fetchLiveKitToken(freshness,
                      &handlers::RestApi::conversation_call_token,
                      handlers::ConversationCallToken{conversation, call},
                      std::move(ready));
}

void AuthManager::spaceLiveKitToken(handlers::ServerId server,
                                    handlers::ChannelId channel,
                                    int room,
                                    api::Freshness freshness,
                                    std::function<void(std::optional<handlers::LiveKitToken>)> ready) {
    if (room <= 0) {
        ready(std::nullopt);
        return;
    }
    fetchLiveKitToken(freshness,
                      &handlers::RestApi::space_room_token,
                      handlers::SpaceRoomToken{server, channel, room},
                      std::move(ready));
}

void AuthManager::liveKitPreviewToken(handlers::ServerId server,
                                      handlers::ChannelId channel,
                                      handlers::LiveKitPreviewRequest target,
                                      std::function<void(std::optional<handlers::LiveKitToken>)> ready) {
    const auto started = std::chrono::steady_clock::now();
    LOG_INFO() << "[preview] event=token_requested server=" << server.value << " channel=" << channel.value
               << " user=" << target.target_user_id.value;
    withAccessToken(api::Freshness::Fresh,
                    [self = QPointer<AuthManager>(this),
                     server,
                     channel,
                     started,
                     target = std::move(target),
                     ready = std::move(ready)](bool ok) mutable {
                        if (!self)
                            return;
                        if (!ok) {
                            LOG_WARNING() << "[preview] token unavailable before request server=" << server.value
                                          << " channel=" << channel.value << " user=" << target.target_user_id.value;
                            ready(std::nullopt);
                            return;
                        }
                        self->m_rest.livekit_preview_token(
                            {server, channel, target},
                            [ready, server, channel, target, started](auto result) {
                                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                                         std::chrono::steady_clock::now() - started)
                                                         .count();
                                LOG_INFO() << "[preview] event=token_finished server=" << server.value
                                           << " channel=" << channel.value << " user=" << target.target_user_id.value
                                           << " elapsed_ms=" << elapsed << " success=" << result.has_value();
                                if (!result)
                                    LOG_WARNING()
                                        << "[preview] token request failed server=" << server.value
                                        << " channel=" << channel.value << " user=" << target.target_user_id.value
                                        << " http_status=" << result.error().status.value_or(0)
                                        << " fault=" << api::to_string(result.error().fault);
                                ready(result ? std::optional(std::move(*result)) : std::nullopt);
                            });
                    });
}

void AuthManager::spaceLiveKitPreviewToken(handlers::ServerId server,
                                           handlers::ChannelId channel,
                                           int room,
                                           handlers::LiveKitPreviewRequest target,
                                           std::function<void(std::optional<handlers::LiveKitToken>)> ready) {
    fetchLiveKitToken(api::Freshness::Fresh,
                      &handlers::RestApi::space_room_preview_token,
                      handlers::SpaceRoomPreviewToken{server, channel, room, std::move(target)},
                      std::move(ready));
}
