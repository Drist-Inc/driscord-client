#pragma once

#include "session/FormRules.h"

#include <QObject>
#include <QString>
#include <QVariantList>

class MockAuthManager final : public QObject {
    Q_OBJECT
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
    Q_PROPERTY(int loginCalls READ loginCalls NOTIFY callsChanged)
    Q_PROPERTY(int registrationCalls READ registrationCalls NOTIFY callsChanged)
    Q_PROPERTY(QString lastUsername READ lastUsername NOTIFY callsChanged)
    Q_PROPERTY(QString lastEmail READ lastEmail NOTIFY callsChanged)
    Q_PROPERTY(QString lastPassword READ lastPassword NOTIFY callsChanged)
    Q_PROPERTY(QString lastInvite READ lastInvite NOTIFY callsChanged)
    Q_PROPERTY(QString formError MEMBER formError_ NOTIFY formErrorChanged)
    Q_PROPERTY(bool accountSwitchingAvailable MEMBER accountSwitchingAvailable NOTIFY savedAccountsChanged)
    Q_PROPERTY(QVariantList savedAccounts MEMBER savedAccounts NOTIFY savedAccountsChanged)
    Q_PROPERTY(bool authPending READ authPending WRITE setAuthPending NOTIFY authPendingChanged)
    Q_PROPERTY(bool recoveryPending READ recoveryPending NOTIFY recoveryChanged)
    Q_PROPERTY(bool emailResetCodeRequested READ emailResetCodeRequested NOTIFY recoveryChanged)
    Q_PROPERTY(int emailResetCooldownSeconds READ emailResetCooldownSeconds WRITE setEmailResetCooldownSeconds NOTIFY
                   recoveryChanged)
    Q_PROPERTY(
        bool holdEmailResetRequest READ holdEmailResetRequest WRITE setHoldEmailResetRequest NOTIFY recoveryChanged)
    Q_PROPERTY(bool passwordResetComplete READ passwordResetComplete NOTIFY recoveryChanged)
    Q_PROPERTY(QString recoveryError READ recoveryError NOTIFY recoveryChanged)
    Q_PROPERTY(QString recoveryNotice READ recoveryNotice NOTIFY recoveryChanged)
    Q_PROPERTY(RecoveryFeedbackScope recoveryFeedbackScope READ recoveryFeedbackScope NOTIFY recoveryChanged)
    Q_PROPERTY(int usernameMaxLength READ usernameMaxLength CONSTANT)
    Q_PROPERTY(int emailMaxLength READ emailMaxLength CONSTANT)
    Q_PROPERTY(int inviteMaxLength READ inviteMaxLength CONSTANT)
    Q_PROPERTY(int passwordMaxBytes READ passwordMaxBytes CONSTANT)
    Q_PROPERTY(int newPasswordMinLength READ newPasswordMinLength CONSTANT)

public:
    static int usernameMaxLength() { return static_cast<int>(driscord::api::kUsernameMaxLength); }
    static int emailMaxLength() { return static_cast<int>(driscord::api::kEmailMaxLength); }
    static int inviteMaxLength() { return static_cast<int>(driscord::api::kRegistrationInviteMaxLength); }
    static int passwordMaxBytes() { return static_cast<int>(driscord::api::kPasswordMaxBytes); }
    static int newPasswordMinLength() { return static_cast<int>(driscord::api::kNewPasswordMinLength); }
    Q_INVOKABLE bool canLogIn(const QString& username, const QString& password) const {
        return form_rules::accountReady(driscord::api::AccountForm::LogIn, username, {}, password, {});
    }
    Q_INVOKABLE bool canResetPassword(const QString& password) const {
        return !driscord::api::password_problem(driscord::api::AccountForm::Register, password.toStdString())
                    .has_value();
    }
    Q_INVOKABLE bool
    canRegister(const QString& username, const QString& email, const QString& password, const QString& invite) const {
        return form_rules::accountReady(driscord::api::AccountForm::Register, username, email, password, invite);
    }
    Q_INVOKABLE QString loginHint(const QString& username, const QString& password) const {
        return form_rules::accountHint(driscord::api::AccountForm::LogIn, username, {}, password, {});
    }
    Q_INVOKABLE QString registrationHint(const QString& username,
                                         const QString& email,
                                         const QString& password,
                                         const QString& invite) const {
        return form_rules::accountHint(driscord::api::AccountForm::Register, username, email, password, invite);
    }

    int loginCalls() const { return loginCalls_; }
    int registrationCalls() const { return registrationCalls_; }
    QString lastUsername() const { return lastUsername_; }
    QString lastEmail() const { return lastEmail_; }
    QString lastPassword() const { return lastPassword_; }
    QString lastInvite() const { return lastInvite_; }
    bool accountSwitchingAvailable = false;
    QVariantList savedAccounts;
    Q_INVOKABLE void addAccount() {}
    Q_INVOKABLE void switchAccount(qint64 userId) { switchedAccountId_ = userId; }
    Q_INVOKABLE qint64 switchedAccountId() const { return switchedAccountId_; }
    bool authPending() const { return authPending_; }
    bool recoveryPending() const { return recoveryPending_; }
    bool emailResetCodeRequested() const { return emailResetCodeRequested_; }
    int emailResetCooldownSeconds() const { return emailResetCooldownSeconds_; }
    bool passwordResetComplete() const { return passwordResetComplete_; }
    QString recoveryError() const { return recoveryError_; }
    QString recoveryNotice() const { return recoveryNotice_; }
    RecoveryFeedbackScope recoveryFeedbackScope() const { return recoveryFeedbackScope_; }

    void setAuthPending(bool value) {
        if (authPending_ == value)
            return;
        authPending_ = value;
        emit authPendingChanged();
    }

    void setEmailResetCooldownSeconds(int seconds) {
        emailResetCooldownSeconds_ = qMax(0, seconds);
        emit recoveryChanged();
    }
    bool holdEmailResetRequest() const { return holdEmailResetRequest_; }
    void setHoldEmailResetRequest(bool hold) { holdEmailResetRequest_ = hold; }

    Q_INVOKABLE void login(const QString& username, const QString& password) {
        ++loginCalls_;
        lastUsername_ = username;
        lastPassword_ = password;
        emit callsChanged();
    }

    Q_INVOKABLE void
    registerUser(const QString& username, const QString& email, const QString& password, const QString& invite) {
        ++registrationCalls_;
        lastUsername_ = username;
        lastEmail_ = email;
        lastPassword_ = password;
        lastInvite_ = invite;
        emit callsChanged();
    }

    Q_INVOKABLE void clearFormError() {
        formError_.clear();
        emit formErrorChanged();
    }

    Q_INVOKABLE void requestEmailPasswordReset(const QString&) {
        recoveryFeedbackScope_ = EmailRequest;
        recoveryError_.clear();
        if (holdEmailResetRequest_) {
            recoveryPending_ = true;
            emit recoveryChanged();
            return;
        }
        emailResetCodeRequested_ = true;
        recoveryNotice_ = QStringLiteral("If that address is verified, a reset code will be sent.");
        emailResetCooldownSeconds_ = 60;
        emit recoveryChanged();
    }
    Q_INVOKABLE void completeEmailResetRequest() {
        recoveryPending_ = false;
        emailResetCodeRequested_ = true;
        emailResetCooldownSeconds_ = 60;
        recoveryNotice_ = QStringLiteral("If that address is verified, a reset code will be sent.");
        emit recoveryChanged();
    }
    Q_INVOKABLE void confirmEmailPasswordReset(const QString&, const QString&, const QString&) {
        passwordResetComplete_ = true;
        recoveryFeedbackScope_ = EmailReset;
        recoveryNotice_ = QStringLiteral("Your password was reset. Sign in with your new password.");
        emit recoveryChanged();
    }
    Q_INVOKABLE void resetPasswordWithRecoveryCode(const QString&, const QString&, const QString&) {
        passwordResetComplete_ = true;
        recoveryFeedbackScope_ = RecoveryCodeReset;
        recoveryNotice_ = QStringLiteral("Your password was reset. Sign in with your new password.");
        emit recoveryChanged();
    }
    Q_INVOKABLE void cancelPasswordRecovery() {
        recoveryPending_ = false;
        passwordResetComplete_ = false;
        recoveryError_.clear();
        recoveryNotice_.clear();
        recoveryFeedbackScope_ = NoRecoveryFeedback;
        emit recoveryChanged();
    }

    void reset() {
        clearFormError();
        loginCalls_ = 0;
        registrationCalls_ = 0;
        lastUsername_.clear();
        lastEmail_.clear();
        lastPassword_.clear();
        lastInvite_.clear();
        authPending_ = false;
        emailResetCodeRequested_ = false;
        passwordResetComplete_ = false;
        recoveryPending_ = false;
        holdEmailResetRequest_ = false;
        recoveryError_.clear();
        recoveryNotice_.clear();
        recoveryFeedbackScope_ = NoRecoveryFeedback;
        emailResetCooldownSeconds_ = 0;
        emit callsChanged();
        emit authPendingChanged();
    }

signals:
    void formErrorChanged();
    void registrationInviteRequired();
    void callsChanged();
    void authPendingChanged();
    void savedAccountsChanged();
    void recoveryChanged();

private:
    QString formError_;
    int loginCalls_ = 0;
    int registrationCalls_ = 0;
    QString lastUsername_;
    QString lastEmail_;
    QString lastPassword_;
    QString lastInvite_;
    qint64 switchedAccountId_ = 0;
    bool authPending_ = false;
    bool emailResetCodeRequested_ = false;
    bool recoveryPending_ = false;
    bool holdEmailResetRequest_ = false;
    bool passwordResetComplete_ = false;
    QString recoveryError_;
    QString recoveryNotice_;
    RecoveryFeedbackScope recoveryFeedbackScope_ = NoRecoveryFeedback;
    int emailResetCooldownSeconds_ = 0;
};
