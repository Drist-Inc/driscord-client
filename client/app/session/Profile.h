#pragma once
#include "api/gen/operations.hpp"
#include "app/Timers.h"
#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

class AuthManager;
class ApiClient;
class Notices;
class QTemporaryFile;
class UserDirectory;

namespace handlers {
    struct User;
}

class Profile : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("A profile belongs to a session")
    Q_PROPERTY(int id READ id CONSTANT)
    Q_PROPERTY(QString username READ username NOTIFY changed)
    Q_PROPERTY(QString displayName READ displayName NOTIFY changed)
    Q_PROPERTY(QString customDisplayName READ customDisplayName NOTIFY changed)
    Q_PROPERTY(QString avatarUrl READ avatarUrl NOTIFY changed)
    Q_PROPERTY(QString bannerUrl READ bannerUrl NOTIFY changed)
    Q_PROPERTY(bool bannerSaving READ bannerSaving NOTIFY changed)
    Q_PROPERTY(QString pronouns READ pronouns NOTIFY detailsChanged)
    Q_PROPERTY(QString bio READ bio NOTIFY detailsChanged)
    Q_PROPERTY(QString appearanceAccent READ appearanceAccent NOTIFY detailsChanged)
    Q_PROPERTY(QString avatarFrame READ avatarFrame NOTIFY detailsChanged)
    Q_PROPERTY(QString profileEffect READ profileEffect NOTIFY detailsChanged)
    Q_PROPERTY(QString profileFrame READ profileFrame NOTIFY detailsChanged)
    Q_PROPERTY(QString displayNameStyle READ displayNameStyle NOTIFY detailsChanged)
    Q_PROPERTY(QString displayNameFont READ displayNameFont NOTIFY detailsChanged)
    Q_PROPERTY(QString displayNameColor READ displayNameColor NOTIFY detailsChanged)
    Q_PROPERTY(bool detailsSaving READ detailsSaving NOTIFY changed)
    Q_PROPERTY(int selectedServerTagId READ selectedServerTagId NOTIFY changed)
    Q_PROPERTY(QString serverTag READ serverTag NOTIFY changed)
    Q_PROPERTY(QString serverTagIcon READ serverTagIcon NOTIFY changed)
    Q_PROPERTY(QString serverTagColor READ serverTagColor NOTIFY changed)
    Q_PROPERTY(QString serverTagServerName READ serverTagServerName NOTIFY changed)
    Q_PROPERTY(bool serverTagSaving READ serverTagSaving NOTIFY changed)
    Q_PROPERTY(QString email READ email NOTIFY changed)
    Q_PROPERTY(QString maskedEmail READ maskedEmail NOTIFY changed)
    Q_PROPERTY(bool emailVerified READ emailVerified NOTIFY accountSecurityChanged)
    Q_PROPERTY(bool emailVerificationStatusLoaded READ emailVerificationStatusLoaded NOTIFY accountSecurityChanged)
    Q_PROPERTY(bool emailVerificationStatusLoading READ emailVerificationStatusLoading NOTIFY accountSecurityChanged)
    Q_PROPERTY(bool accountSecurityPending READ accountSecurityPending NOTIFY accountSecurityChanged)
    Q_PROPERTY(bool emailVerificationCodeRequested READ emailVerificationCodeRequested NOTIFY accountSecurityChanged)
    Q_PROPERTY(int emailVerificationCooldownSeconds READ emailVerificationCooldownSeconds NOTIFY accountSecurityChanged)
    Q_PROPERTY(QString accountSecurityError READ accountSecurityError NOTIFY accountSecurityChanged)
    Q_PROPERTY(QString accountSecurityNotice READ accountSecurityNotice NOTIFY accountSecurityChanged)
    Q_PROPERTY(QString issuedRecoveryCode READ issuedRecoveryCode NOTIFY accountSecurityChanged)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString statusPreference READ statusPreference NOTIFY changed)
    Q_PROPERTY(bool doNotDisturb READ doNotDisturb NOTIFY changed)
    Q_PROPERTY(bool statusSaving READ statusSaving NOTIFY changed)
    Q_PROPERTY(bool statusAvailable READ statusAvailable NOTIFY changed)
    Q_PROPERTY(bool telegramLinked READ telegramLinked NOTIFY telegramChanged)
    Q_PROPERTY(QString telegramUsername READ telegramUsername NOTIFY telegramChanged)
    Q_PROPERTY(QString telegramLinkedAt READ telegramLinkedAt NOTIFY telegramChanged)
    Q_PROPERTY(bool passwordChangePending READ passwordChangePending NOTIFY passwordChangePendingChanged)
    Q_PROPERTY(int displayNameMaxLength READ displayNameMaxLength CONSTANT)
public:
    Profile(AuthManager* auth, ApiClient* api, Notices* notices, UserDirectory* users, QObject* parent = nullptr);
    ~Profile() override;

    int id() const;
    QString username() const;
    QString displayName() const;
    QString customDisplayName() const;
    QString avatarUrl() const;
    QString bannerUrl() const;
    bool bannerSaving() const;
    QString pronouns() const;
    QString bio() const;
    QString appearanceAccent() const;
    QString avatarFrame() const;
    QString profileEffect() const;
    QString profileFrame() const;
    QString displayNameStyle() const;
    QString displayNameFont() const;
    QString displayNameColor() const;
    bool detailsSaving() const;
    int selectedServerTagId() const;
    QString serverTag() const;
    QString serverTagIcon() const;
    QString serverTagColor() const;
    QString serverTagServerName() const;
    bool serverTagSaving() const;
    QString email() const;
    QString maskedEmail() const;
    bool emailVerified() const;
    bool emailVerificationStatusLoaded() const;
    bool emailVerificationStatusLoading() const;
    bool accountSecurityPending() const;
    bool emailVerificationCodeRequested() const;
    int emailVerificationCooldownSeconds() const;
    QString accountSecurityError() const;
    QString accountSecurityNotice() const;
    QString issuedRecoveryCode() const;
    QString status() const;
    QString statusPreference() const;
    bool doNotDisturb() const;
    bool statusSaving() const;
    bool statusAvailable() const;
    bool telegramLinked() const;
    QString telegramUsername() const;
    QString telegramLinkedAt() const;
    bool passwordChangePending() const;
    static int displayNameMaxLength();

    Q_INVOKABLE bool canSaveDisplayName(const QString& name) const;
    Q_INVOKABLE void updateDisplayName(const QString& name);
    Q_INVOKABLE void updateDetails(const QString& pronouns, const QString& bio);
    Q_INVOKABLE void setAppearanceAccent(const QString& accent);
    Q_INVOKABLE void setAvatarFrame(const QString& frame);
    Q_INVOKABLE void setProfileCosmetics(const QVariantMap& selections);
    Q_INVOKABLE void updateStatus(const QString& status);
    Q_INVOKABLE void selectServerTag(int serverId);
    Q_INVOKABLE void refreshTelegram();
    Q_INVOKABLE void refreshEmailVerification();
    Q_INVOKABLE void issueRecoveryCode(const QString& currentPassword);
    Q_INVOKABLE void requestEmailVerification(const QString& email, const QString& currentPassword);
    Q_INVOKABLE void confirmEmailVerification(const QString& email, const QString& code);
    Q_INVOKABLE void clearAccountSecurityMessage();
    Q_INVOKABLE void cancelAccountSecurity();
    Q_INVOKABLE void clearIssuedRecoveryCode();
    Q_INVOKABLE void unlinkTelegram();
    Q_INVOKABLE QString passwordChangeHint(const QString& current, const QString& replacement) const;
    Q_INVOKABLE void changePassword(const QString& current, const QString& replacement);
    Q_INVOKABLE void uploadAvatarCropped(const QUrl& image, qreal scale, qreal offsetX, qreal offsetY);
    Q_INVOKABLE void uploadBanner(const QUrl& image);
    Q_INVOKABLE void removeBanner();

    void end();
    bool ended() const;
    void setConnected(bool connected);

signals:
    void changed();
    void detailsChanged();
    void bannerSaved();
    void telegramChanged();
    void accountSecurityChanged();
    void passwordChangePendingChanged();
    void passwordChangeFailed(const QString& message);
    void passwordChangeSucceeded();

private:
    AuthManager* m_auth;
    void show(const handlers::User& user);
    bool beginDetailsSave();
    void saveDetails(handlers::UserUpdate update);
    void saveAppearance(handlers::UserAppearanceUpdate update);
    void dispatchDetailsSave(handlers::UserUpdate update);
    void dispatchAppearanceSave(handlers::UserAppearanceUpdate update);
    bool flushPendingDetailsSave();
    void finishDetailsSave(const std::expected<handlers::User, driscord::api::Failure>& user);
    void shutdown(bool notify);
    void uploadAvatar(std::uint64_t serial, const QByteArray& png, std::function<void()> uploaded);
    void uploadAvatarReel(std::uint64_t serial,
                          const QString& path,
                          qreal scale,
                          qreal offsetX,
                          qreal offsetY,
                          std::shared_ptr<QTemporaryFile> file);
    void finishBanner(const std::expected<handlers::User, driscord::api::Failure>& user, const QString& failure);

    handlers::RestApi m_api;
    Notices* m_notices;
    UserDirectory* m_users;
    const int m_id;
    QString m_username;
    QString m_displayName;
    QString m_customDisplayName;
    QString m_avatarUrl;
    QString m_bannerUrl;
    bool m_bannerSaving = false;
    QString m_pronouns;
    QString m_bio;
    QString m_appearanceAccent;
    QString m_avatarFrame;
    QString m_profileEffect;
    QString m_profileFrame;
    QString m_displayNameStyle;
    QString m_displayNameFont;
    QString m_displayNameColor;
    bool m_detailsSaving = false;
    std::optional<handlers::UserUpdate> m_pendingDetails;
    std::optional<handlers::UserAppearanceUpdate> m_pendingAppearance;
    int m_selectedServerTagId = 0;
    QString m_serverTag;
    QString m_serverTagIcon;
    QString m_serverTagColor;
    QString m_serverTagServerName;
    bool m_serverTagSaving = false;
    QString m_email;
    bool m_emailVerified = false;
    bool m_emailVerificationStatusLoaded = false;
    bool m_emailVerificationStatusLoading = false;
    bool m_accountSecurityPending = false;
    bool m_emailVerificationCodeRequested = false;
    CooldownTimer m_emailVerificationCooldown;
    QString m_accountSecurityError;
    QString m_accountSecurityNotice;
    QString m_issuedRecoveryCode;
    quint64 m_accountSecurityRequest = 0;
    std::uint64_t m_avatarUploadSerial = 0;
    handlers::UserVisibility m_visibility = handlers::UserVisibility::Online;
    bool m_connected = false;
    bool m_statusSaving = false;
    bool m_statusAvailable = false;
    bool m_telegramLinked = false;
    QString m_telegramUsername;
    QString m_telegramLinkedAt;
    bool m_passwordChangePending = false;
    bool m_ended = false;
};
