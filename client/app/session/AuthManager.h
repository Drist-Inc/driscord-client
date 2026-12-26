#pragma once
#include "api/ApiClient.h"
#include "api/account/session.hpp"
#include "app/Timers.h"
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <functional>

class SecretStore;

class AuthManager : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(AuthManager)
    QML_UNCREATABLE("Owned by Application")
public:
    enum RecoveryFeedbackScope
    {
        NoRecoveryFeedback,
        EmailRequest,
        EmailReset,
        RecoveryCodeReset,
    };
    Q_ENUM(RecoveryFeedbackScope)

private:
    Q_PROPERTY(bool authPending READ authPending NOTIFY authPendingChanged)
    Q_PROPERTY(bool accountSwitchingAvailable READ accountSwitchingAvailable CONSTANT)
    Q_PROPERTY(QVariantList savedAccounts READ savedAccounts NOTIFY savedAccountsChanged)
    Q_PROPERTY(bool recoveryPending READ recoveryPending NOTIFY recoveryChanged)
    Q_PROPERTY(bool emailResetCodeRequested READ emailResetCodeRequested NOTIFY recoveryChanged)
    Q_PROPERTY(int emailResetCooldownSeconds READ emailResetCooldownSeconds NOTIFY recoveryChanged)
    Q_PROPERTY(bool passwordResetComplete READ passwordResetComplete NOTIFY recoveryChanged)
    Q_PROPERTY(QString recoveryError READ recoveryError NOTIFY recoveryChanged)
    Q_PROPERTY(QString recoveryNotice READ recoveryNotice NOTIFY recoveryChanged)
    Q_PROPERTY(RecoveryFeedbackScope recoveryFeedbackScope READ recoveryFeedbackScope NOTIFY recoveryChanged)
    Q_PROPERTY(QString formError READ formError NOTIFY formErrorChanged)
    Q_PROPERTY(QString storageNotice READ storageNotice NOTIFY storageNoticeChanged)
    Q_PROPERTY(int restoringUserId READ restoringUserId NOTIFY restoringIdentityChanged)
    Q_PROPERTY(QString restoringUsername READ restoringUsername NOTIFY restoringIdentityChanged)
    Q_PROPERTY(int usernameMaxLength READ usernameMaxLength CONSTANT)
    Q_PROPERTY(int emailMaxLength READ emailMaxLength CONSTANT)
    Q_PROPERTY(int inviteMaxLength READ inviteMaxLength CONSTANT)
    Q_PROPERTY(int passwordMaxBytes READ passwordMaxBytes CONSTANT)
    Q_PROPERTY(int newPasswordMinLength READ newPasswordMinLength CONSTANT)
public:
    explicit AuthManager(ApiClient* api, QObject* parent = nullptr);
    AuthManager(ApiClient* api, SecretStore* store, QObject* parent = nullptr);
    AuthManager(ApiClient* api, driscord::account::TokenSession::Storage storage, QObject* parent = nullptr);
    QString storageNotice() const;
    int restoringUserId() const;
    QString restoringUsername() const;

    bool loggedIn() const;
    bool refreshDeferred() const;
    QString username() const;
    QString accessToken() const;
    int userId() const;
    const handlers::User* identity() const;
    bool authPending() const;
    bool restoringSession() const;
    bool accountSwitchingAvailable() const;
    QVariantList savedAccounts() const;
    Q_INVOKABLE void addAccount();
    Q_INVOKABLE void switchAccount(qint64 id);
    bool recoveryPending() const;
    bool emailResetCodeRequested() const;
    int emailResetCooldownSeconds() const;
    bool passwordResetComplete() const;
    QString recoveryError() const;
    QString recoveryNotice() const;
    RecoveryFeedbackScope recoveryFeedbackScope() const;
    QString formError() const;
    Q_INVOKABLE void clearFormError();

    static int usernameMaxLength();
    static int emailMaxLength();
    static int inviteMaxLength();
    static int passwordMaxBytes();
    static int newPasswordMinLength();
    Q_INVOKABLE bool canLogIn(const QString& username, const QString& password) const;
    Q_INVOKABLE bool canResetPassword(const QString& password) const;
    Q_INVOKABLE bool
    canRegister(const QString& username, const QString& email, const QString& password, const QString& invite) const;
    Q_INVOKABLE QString loginHint(const QString& username, const QString& password) const;
    Q_INVOKABLE QString registrationHint(const QString& username,
                                         const QString& email,
                                         const QString& password,
                                         const QString& invite) const;

    Q_INVOKABLE void login(const QString& username, const QString& password);
    Q_INVOKABLE void requestEmailPasswordReset(const QString& email);
    Q_INVOKABLE void confirmEmailPasswordReset(const QString& email, const QString& code, const QString& password);
    Q_INVOKABLE void
    resetPasswordWithRecoveryCode(const QString& username, const QString& recoveryCode, const QString& password);
    Q_INVOKABLE void cancelPasswordRecovery();
    Q_INVOKABLE void
    registerUser(const QString& username, const QString& email, const QString& password, const QString& invite);
    Q_INVOKABLE void logout();
    void sessionRevoked();

    void tryRestoreSession();
    void cancelRestore();
    void setUpdateAdmission(std::function<bool()> blocked,
                            std::function<void(std::function<void()>)> admit,
                            std::function<bool()> refreshRejected);

    void refreshAccessToken(std::function<void(bool refreshed)> done);
    void withFreshAccessToken(std::function<void(bool fresh)> ready);
    void withAccessToken(driscord::api::Freshness freshness, std::function<void(bool)> ready);

    void liveKitToken(handlers::ServerId server,
                      handlers::ChannelId channel,
                      driscord::api::Freshness freshness,
                      std::function<void(std::optional<handlers::LiveKitToken>)> ready);
    void spaceLiveKitToken(handlers::ServerId server,
                           handlers::ChannelId channel,
                           int room,
                           driscord::api::Freshness freshness,
                           std::function<void(std::optional<handlers::LiveKitToken>)> ready);
    void liveKitPreviewToken(handlers::ServerId server,
                             handlers::ChannelId channel,
                             handlers::LiveKitPreviewRequest target,
                             std::function<void(std::optional<handlers::LiveKitToken>)> ready);
    void spaceLiveKitPreviewToken(handlers::ServerId server,
                                  handlers::ChannelId channel,
                                  int room,
                                  handlers::LiveKitPreviewRequest target,
                                  std::function<void(std::optional<handlers::LiveKitToken>)> ready);
    void liveKitToken(handlers::ConversationId conversation,
                      handlers::PrivateCallId call,
                      driscord::api::Freshness freshness,
                      std::function<void(std::optional<handlers::LiveKitToken>)> ready);

signals:
    void authChanged();
    void accessTokenChanged(const QString& token);
    void loginError(const QString& message);
    void registrationInviteRequired();
    void formErrorChanged();
    void sessionRestoreFailed();
    void sessionRestoreDeferred();
    void authPendingChanged();
    void savedAccountsChanged();
    void recoveryChanged();
    void storageNoticeChanged();
    void restorationAvailable();
    void restoringIdentityChanged();

private:
    enum class RestoreAnnouncement
    {
        None,
        Available
    };
    void foundStoredSession(qint64 id, const QString& username);
    void signInFailed(driscord::account::SignInKind kind, const driscord::api::Failure& failure);
    void signedOut(driscord::account::SignOutReason why);
    void setSavedAccounts(QVariantList accounts);
    template<class Op>
    void
    fetchLiveKitToken(driscord::api::Freshness freshness,
                      void (handlers::RestApi::*method)(const Op&, driscord::api::Done<Op>, driscord::api::SendOptions),
                      Op op,
                      std::function<void(std::optional<handlers::LiveKitToken>)> ready);

    ApiClient* m_apiClient;
    handlers::RestApi m_rest;
    driscord::account::TokenSession m_session;
    SecretStore* m_secrets = nullptr;
    QVariantList m_savedAccounts;
    bool m_selectingAccount = false;
    std::function<bool()> m_updateBlocked;
    std::function<void(std::function<void()>)> m_updateAdmission;
    std::function<bool()> m_refreshRejected;
    RestoreAnnouncement m_restoreAnnouncement = RestoreAnnouncement::None;
    QString m_storageNotice;
    QString m_formError;
    QString m_restoringUsername;
    int m_restoringUserId = 0;
    bool m_recoveryPending = false;
    bool m_emailResetCodeRequested = false;
    bool m_passwordResetComplete = false;
    QString m_recoveryError;
    QString m_recoveryNotice;
    RecoveryFeedbackScope m_recoveryFeedbackScope = NoRecoveryFeedback;
    quint64 m_recoveryRequest = 0;
    CooldownTimer m_emailResetCooldown;
};
