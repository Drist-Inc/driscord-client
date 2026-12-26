#pragma once

#include "data/UserModels.h"
#include "mocks/MockProperty.h"
#include "session/FormRules.h"

#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantMap>

class MockProfile final : public QObject {
    Q_OBJECT
    Q_PROPERTY(int id MEMBER id_ CONSTANT)
    Q_PROPERTY(QString username READ username WRITE setUsername NOTIFY changed)
    Q_PROPERTY(QString displayName READ displayName WRITE setDisplayName NOTIFY changed)
    Q_PROPERTY(QString customDisplayName READ customDisplayName WRITE setCustomDisplayName NOTIFY changed)
    Q_PROPERTY(QString avatarUrl READ avatarUrl WRITE setAvatarUrl NOTIFY changed)
    Q_PROPERTY(QString bannerUrl READ bannerUrl WRITE setBannerUrl NOTIFY changed)
    Q_PROPERTY(bool bannerSaving READ bannerSaving WRITE setBannerSaving NOTIFY changed)
    Q_PROPERTY(QString pronouns READ pronouns WRITE setPronouns NOTIFY changed)
    Q_PROPERTY(QString bio READ bio WRITE setBio NOTIFY changed)
    Q_PROPERTY(QString appearanceAccent READ appearanceAccent WRITE setAppearanceAccent NOTIFY changed)
    Q_PROPERTY(QString avatarFrame READ avatarFrame WRITE setAvatarFrame NOTIFY changed)
    Q_PROPERTY(QString profileEffect READ profileEffect WRITE setProfileEffect NOTIFY changed)
    Q_PROPERTY(QString profileFrame READ profileFrame WRITE setProfileFrame NOTIFY changed)
    Q_PROPERTY(QString displayNameStyle READ displayNameStyle WRITE setDisplayNameStyle NOTIFY changed)
    Q_PROPERTY(QString displayNameFont READ displayNameFont WRITE setDisplayNameFont NOTIFY changed)
    Q_PROPERTY(QString displayNameColor READ displayNameColor WRITE setDisplayNameColor NOTIFY changed)
    Q_PROPERTY(bool detailsSaving READ detailsSaving WRITE setDetailsSaving NOTIFY changed)
    Q_PROPERTY(int selectedServerTagId READ selectedServerTagId WRITE setSelectedServerTagId NOTIFY changed)
    Q_PROPERTY(QString serverTag READ serverTag WRITE setServerTag NOTIFY changed)
    Q_PROPERTY(QString serverTagIcon READ serverTagIcon WRITE setServerTagIcon NOTIFY changed)
    Q_PROPERTY(QString serverTagColor READ serverTagColor WRITE setServerTagColor NOTIFY changed)
    Q_PROPERTY(QString serverTagServerName READ serverTagServerName WRITE setServerTagServerName NOTIFY changed)
    Q_PROPERTY(bool serverTagSaving READ serverTagSaving WRITE setServerTagSaving NOTIFY changed)
    Q_PROPERTY(int lastSelectedServerTagId READ lastSelectedServerTagId NOTIFY callsChanged)
    Q_PROPERTY(QString email READ email WRITE setEmail NOTIFY changed)
    Q_PROPERTY(QString maskedEmail READ maskedEmail NOTIFY changed)
    Q_PROPERTY(bool emailVerified READ emailVerified WRITE setEmailVerified NOTIFY changed)
    Q_PROPERTY(bool emailVerificationStatusLoaded READ emailVerificationStatusLoaded NOTIFY accountSecurityChanged)
    Q_PROPERTY(bool emailVerificationStatusLoading READ emailVerificationStatusLoading NOTIFY accountSecurityChanged)
    Q_PROPERTY(bool accountSecurityPending READ accountSecurityPending NOTIFY accountSecurityChanged)
    Q_PROPERTY(bool emailVerificationCodeRequested READ emailVerificationCodeRequested NOTIFY accountSecurityChanged)
    Q_PROPERTY(int emailVerificationCooldownSeconds READ emailVerificationCooldownSeconds WRITE
                   setEmailVerificationCooldownSeconds NOTIFY accountSecurityChanged)
    Q_PROPERTY(bool holdEmailVerificationRequest READ holdEmailVerificationRequest WRITE setHoldEmailVerificationRequest
                   NOTIFY accountSecurityChanged)
    Q_PROPERTY(QString accountSecurityError READ accountSecurityError NOTIFY accountSecurityChanged)
    Q_PROPERTY(QString accountSecurityNotice READ accountSecurityNotice NOTIFY accountSecurityChanged)
    Q_PROPERTY(QString issuedRecoveryCode READ issuedRecoveryCode NOTIFY accountSecurityChanged)
    Q_PROPERTY(int emailVerificationRefreshes READ emailVerificationRefreshes NOTIFY callsChanged)
    Q_PROPERTY(bool passwordChangePending READ passwordChangePending WRITE setPasswordChangePending NOTIFY
                   passwordChangePendingChanged)
    Q_PROPERTY(int passwordChanges READ passwordChanges NOTIFY callsChanged)
    Q_PROPERTY(QString status READ status WRITE setStatus NOTIFY changed)
    Q_PROPERTY(QString statusPreference READ statusPreference WRITE setStatusPreference NOTIFY changed)
    Q_PROPERTY(bool doNotDisturb READ doNotDisturb NOTIFY changed)
    Q_PROPERTY(bool statusSaving READ statusSaving WRITE setStatusSaving NOTIFY changed)
    Q_PROPERTY(bool statusAvailable READ statusAvailable WRITE setStatusAvailable NOTIFY changed)
    Q_PROPERTY(bool telegramLinked READ telegramLinked WRITE setTelegramLinked NOTIFY telegramChanged)
    Q_PROPERTY(QString telegramUsername READ telegramUsername WRITE setTelegramUsername NOTIFY telegramChanged)
    Q_PROPERTY(QString telegramLinkedAt READ telegramLinkedAt WRITE setTelegramLinkedAt NOTIFY telegramChanged)
    Q_PROPERTY(int telegramRefreshes READ telegramRefreshes NOTIFY callsChanged)
    Q_PROPERTY(int telegramUnlinks READ telegramUnlinks NOTIFY callsChanged)
    Q_PROPERTY(QString lastStatus READ lastStatus NOTIFY callsChanged)
    Q_PROPERTY(int displayNameMaxLength READ displayNameMaxLength CONSTANT)
    Q_PROPERTY(int uploadAvatarCalls READ uploadAvatarCalls NOTIFY callsChanged)
    Q_PROPERTY(QString lastDisplayName READ lastDisplayName NOTIFY callsChanged)

    MOCK_PROPERTY(bool, telegramLinked, setTelegramLinked, telegramChanged, false)
    MOCK_PROPERTY(QString, telegramUsername, setTelegramUsername, telegramChanged, {})
    MOCK_PROPERTY(QString, telegramLinkedAt, setTelegramLinkedAt, telegramChanged, {})
    MOCK_PROPERTY(QString, username, setUsername, changed, QStringLiteral("alice"))
    MOCK_PROPERTY(QString, displayName, setDisplayName, changed, {})
    MOCK_PROPERTY(QString, customDisplayName, setCustomDisplayName, changed, {})
    MOCK_PROPERTY(QString, avatarUrl, setAvatarUrl, changed, {})
    MOCK_PROPERTY(QString, bannerUrl, setBannerUrl, changed, {})
    MOCK_PROPERTY(bool, bannerSaving, setBannerSaving, changed, false)
    MOCK_PROPERTY(QString, pronouns, setPronouns, changed, {})
    MOCK_PROPERTY(QString, bio, setBio, changed, {})
    MOCK_PROPERTY(QString, profileEffect, setProfileEffect, changed, {})
    MOCK_PROPERTY(QString, profileFrame, setProfileFrame, changed, {})
    MOCK_PROPERTY(QString, displayNameStyle, setDisplayNameStyle, changed, {})
    MOCK_PROPERTY(QString, displayNameFont, setDisplayNameFont, changed, {})
    MOCK_PROPERTY(QString, displayNameColor, setDisplayNameColor, changed, {})
    MOCK_PROPERTY(bool, detailsSaving, setDetailsSaving, changed, false)
    MOCK_PROPERTY(int, selectedServerTagId, setSelectedServerTagId, changed, 0)
    MOCK_PROPERTY(QString, serverTag, setServerTag, changed, {})
    MOCK_PROPERTY(QString, serverTagIcon, setServerTagIcon, changed, {})
    MOCK_PROPERTY(QString, serverTagColor, setServerTagColor, changed, {})
    MOCK_PROPERTY(QString, serverTagServerName, setServerTagServerName, changed, {})
    MOCK_PROPERTY(bool, serverTagSaving, setServerTagSaving, changed, false)
    MOCK_PROPERTY(QString, email, setEmail, changed, {})
    MOCK_PROPERTY(bool, passwordChangePending, setPasswordChangePending, passwordChangePendingChanged, false)
    MOCK_PROPERTY(QString, status, setStatus, changed, QStringLiteral("online"))
    MOCK_PROPERTY(QString, statusPreference, setStatusPreference, changed, QStringLiteral("online"))
    MOCK_PROPERTY(bool, statusSaving, setStatusSaving, changed, false)
    MOCK_PROPERTY(bool, statusAvailable, setStatusAvailable, changed, true)

public:
    QString appearanceAccent() const { return appearanceAccent_; }
    QString avatarFrame() const { return avatarFrame_; }
    Q_INVOKABLE void setAppearanceAccent(const QString& value) {
        appearanceAccent_ = value;
        emit changed();
    }
    Q_INVOKABLE void setAvatarFrame(const QString& value) {
        avatarFrame_ = value;
        emit changed();
    }
    Q_INVOKABLE void setProfileCosmetics(const QVariantMap& selections) {
        if (detailsSaving_)
            return;
        const auto choose = [&selections](const QString& key, const QString& current) {
            return selections.value(key, current).toString();
        };
        avatarFrame_ = choose(QStringLiteral("avatarFrame"), avatarFrame_);
        profileEffect_ = choose(QStringLiteral("profileEffect"), profileEffect_);
        profileFrame_ = choose(QStringLiteral("profileFrame"), profileFrame_);
        displayNameStyle_ = choose(QStringLiteral("displayNameStyle"), displayNameStyle_);
        displayNameFont_ = choose(QStringLiteral("displayNameFont"), displayNameFont_);
        displayNameColor_ = choose(QStringLiteral("displayNameColor"), displayNameColor_);
        emit changed();
    }
    int telegramRefreshes() const { return telegramRefreshes_; }
    int telegramUnlinks() const { return telegramUnlinks_; }
    int uploadAvatarCalls() const { return uploadAvatarCalls_; }
    QString lastDisplayName() const { return lastDisplayName_; }
    QString lastStatus() const { return lastStatus_; }
    bool doNotDisturb() const { return statusPreference_ == QStringLiteral("dnd"); }
    int lastSelectedServerTagId() const { return lastSelectedServerTagId_; }
    QString maskedEmail() const { return user_models::maskedEmail(email_); }
    bool emailVerified() const { return emailVerified_; }
    void setEmailVerified(bool value) {
        emailVerified_ = value;
        emailVerificationStatusLoaded_ = true;
        emit changed();
        emit accountSecurityChanged();
    }
    bool emailVerificationStatusLoaded() const { return emailVerificationStatusLoaded_; }
    bool emailVerificationStatusLoading() const { return false; }
    bool accountSecurityPending() const { return accountSecurityPending_; }
    bool emailVerificationCodeRequested() const { return emailVerificationCodeRequested_; }
    int emailVerificationCooldownSeconds() const { return emailVerificationCooldownSeconds_; }
    bool holdEmailVerificationRequest() const { return holdEmailVerificationRequest_; }
    void setHoldEmailVerificationRequest(bool hold) { holdEmailVerificationRequest_ = hold; }
    void setEmailVerificationCooldownSeconds(int seconds) {
        emailVerificationCooldownSeconds_ = qMax(0, seconds);
        emit accountSecurityChanged();
    }
    QString accountSecurityError() const { return accountSecurityError_; }
    QString accountSecurityNotice() const { return accountSecurityNotice_; }
    QString issuedRecoveryCode() const { return issuedRecoveryCode_; }
    int emailVerificationRefreshes() const { return emailVerificationRefreshes_; }
    int passwordChanges() const { return passwordChanges_; }
    static int displayNameMaxLength() { return static_cast<int>(driscord::api::kNameMaxLength); }

    Q_INVOKABLE void refreshTelegram() {
        ++telegramRefreshes_;
        emit callsChanged();
    }
    Q_INVOKABLE void refreshEmailVerification() {
        ++emailVerificationRefreshes_;
        emailVerificationStatusLoaded_ = true;
        emit callsChanged();
        emit accountSecurityChanged();
    }
    Q_INVOKABLE void issueRecoveryCode(const QString&) {
        issuedRecoveryCode_ = QStringLiteral("AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
        accountSecurityNotice_ = QStringLiteral("Save this code now. It will not be shown again.");
        emit accountSecurityChanged();
    }
    Q_INVOKABLE void requestEmailVerification(const QString&, const QString&) {
        accountSecurityError_.clear();
        if (holdEmailVerificationRequest_) {
            accountSecurityPending_ = true;
            emit accountSecurityChanged();
            return;
        }
        emailVerificationCodeRequested_ = true;
        emailVerificationCooldownSeconds_ = 60;
        accountSecurityNotice_ = QStringLiteral("Enter the code sent to that email address to confirm it.");
        emit accountSecurityChanged();
    }
    Q_INVOKABLE void completeEmailVerificationRequest() {
        accountSecurityPending_ = false;
        emailVerificationCodeRequested_ = true;
        emailVerificationCooldownSeconds_ = 60;
        accountSecurityNotice_ = QStringLiteral("Enter the code sent to that email address to confirm it.");
        emit accountSecurityChanged();
    }
    Q_INVOKABLE void confirmEmailVerification(const QString& email, const QString&) {
        email_ = email;
        emailVerified_ = true;
        emailVerificationStatusLoaded_ = true;
        emailVerificationCodeRequested_ = false;
        accountSecurityNotice_ = QStringLiteral("Email confirmed.");
        emit changed();
        emit accountSecurityChanged();
    }
    Q_INVOKABLE void clearAccountSecurityMessage() {
        accountSecurityError_.clear();
        accountSecurityNotice_.clear();
        emit accountSecurityChanged();
    }
    Q_INVOKABLE void cancelAccountSecurity() {
        accountSecurityPending_ = false;
        accountSecurityError_.clear();
        accountSecurityNotice_.clear();
        issuedRecoveryCode_.clear();
        emit accountSecurityChanged();
    }
    Q_INVOKABLE void clearIssuedRecoveryCode() {
        issuedRecoveryCode_.clear();
        emit accountSecurityChanged();
    }
    Q_INVOKABLE void unlinkTelegram() {
        ++telegramUnlinks_;
        emit callsChanged();
    }
    Q_INVOKABLE QString passwordChangeHint(const QString& current, const QString& replacement) const {
        return form_rules::passwordChangeHint(current, replacement);
    }
    Q_INVOKABLE void changePassword(const QString&, const QString&) {
        ++passwordChanges_;
        setPasswordChangePending(true);
        emit callsChanged();
    }
    Q_INVOKABLE bool canSaveDisplayName(const QString& name) const {
        return form_rules::validName(name) && form_rules::trimmed(name) != customDisplayName_;
    }
    Q_INVOKABLE void updateDisplayName(const QString& name) {
        if (!canSaveDisplayName(name))
            return;
        lastDisplayName_ = form_rules::trimmed(name);
        emit callsChanged();
    }
    Q_INVOKABLE void updateStatus(const QString& status) {
        lastStatus_ = status;
        statusPreference_ = status;
        status_ = status;
        emit changed();
        emit callsChanged();
    }
    Q_INVOKABLE void updateDetails(const QString& pronouns, const QString& bio) {
        setPronouns(pronouns.trimmed());
        setBio(bio.trimmed());
    }
    Q_INVOKABLE void uploadAvatarCropped(const QUrl&, qreal, qreal, qreal) {
        ++uploadAvatarCalls_;
        emit callsChanged();
    }
    Q_INVOKABLE void uploadBanner(const QUrl& image) {
        setBannerUrl(image.toString());
        emit bannerSaved();
    }
    Q_INVOKABLE void removeBanner() {
        setBannerUrl({});
        emit bannerSaved();
    }
    Q_INVOKABLE void selectServerTag(int serverId) {
        if (serverTagSaving_ || serverId < 0 || serverId == selectedServerTagId_)
            return;
        lastSelectedServerTagId_ = serverId;
        selectedServerTagId_ = serverId;
        emit changed();
        emit callsChanged();
    }

    void reset() {
        username_ = QStringLiteral("alice");
        displayName_.clear();
        customDisplayName_.clear();
        avatarUrl_.clear();
        bannerUrl_.clear();
        bannerSaving_ = false;
        pronouns_.clear();
        bio_.clear();
        appearanceAccent_.clear();
        avatarFrame_.clear();
        profileEffect_.clear();
        profileFrame_.clear();
        displayNameStyle_.clear();
        displayNameFont_.clear();
        displayNameColor_.clear();
        detailsSaving_ = false;
        selectedServerTagId_ = 0;
        serverTag_.clear();
        serverTagIcon_.clear();
        serverTagColor_.clear();
        serverTagServerName_.clear();
        serverTagSaving_ = false;
        lastSelectedServerTagId_ = -1;
        email_.clear();
        emailVerified_ = false;
        emailVerificationStatusLoaded_ = false;
        emailVerificationCodeRequested_ = false;
        emailVerificationCooldownSeconds_ = 0;
        accountSecurityPending_ = false;
        holdEmailVerificationRequest_ = false;
        accountSecurityError_.clear();
        accountSecurityNotice_.clear();
        issuedRecoveryCode_.clear();
        setPasswordChangePending(false);
        passwordChanges_ = 0;
        status_ = QStringLiteral("online");
        statusPreference_ = QStringLiteral("online");
        statusSaving_ = false;
        statusAvailable_ = true;
        lastStatus_.clear();
        uploadAvatarCalls_ = 0;
        telegramRefreshes_ = 0;
        emailVerificationRefreshes_ = 0;
        telegramUnlinks_ = 0;
        telegramLinked_ = false;
        telegramUsername_.clear();
        telegramLinkedAt_.clear();
        lastDisplayName_.clear();
        emit telegramChanged();
        emit changed();
        emit accountSecurityChanged();
        emit callsChanged();
    }

signals:
    void changed();
    void bannerSaved();
    void telegramChanged();
    void passwordChangePendingChanged();
    void passwordChangeFailed(const QString& message);
    void passwordChangeSucceeded();
    void callsChanged();
    void accountSecurityChanged();

private:
    int id_ = 1;
    int uploadAvatarCalls_ = 0;
    int telegramRefreshes_ = 0;
    int telegramUnlinks_ = 0;
    int emailVerificationRefreshes_ = 0;
    bool emailVerified_ = false;
    bool emailVerificationStatusLoaded_ = false;
    bool emailVerificationCodeRequested_ = false;
    bool accountSecurityPending_ = false;
    bool holdEmailVerificationRequest_ = false;
    int emailVerificationCooldownSeconds_ = 0;
    QString accountSecurityError_;
    QString accountSecurityNotice_;
    QString issuedRecoveryCode_;
    int passwordChanges_ = 0;
    QString lastDisplayName_;
    QString lastStatus_;
    QString appearanceAccent_;
    QString avatarFrame_;
    int lastSelectedServerTagId_ = -1;
};
