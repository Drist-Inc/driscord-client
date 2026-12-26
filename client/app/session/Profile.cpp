#include "session/Profile.h"
#include "api/ApiClient.h"
#include "app/Guarded.h"
#include "app/Notices.h"
#include "data/UserDirectory.h"
#include "data/UserModels.h"
#include "session/AuthManager.h"
#include "session/FormRules.h"
#include "storage/BrowserAvatarPicker.h"
#include "storage/DocumentFiles.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QPointer>
#include <QThreadPool>
#include <algorithm>
#include <utility>

namespace {
    driscord::api::Nullable<std::string> nullableString(const QString& value) {
        return value.isEmpty() ? driscord::api::Nullable<std::string>{} : value.toStdString();
    }

    bool sameNullable(const std::optional<driscord::api::Nullable<std::string>>& pending,
                      const QString& current,
                      Qt::CaseSensitivity sensitivity = Qt::CaseSensitive) {
        if (!pending)
            return true;
        if (!*pending)
            return current.isEmpty();
        return QString::fromStdString(**pending).compare(current, sensitivity) == 0;
    }

    bool hasDetailsFields(const handlers::UserUpdate& body) {
        return body.pronouns.has_value() || body.bio.has_value();
    }

    bool hasAppearanceFields(const handlers::UserAppearanceUpdate& body) {
        return body.profile_accent.has_value() || body.avatar_frame.has_value() || body.profile_effect.has_value() ||
               body.profile_frame.has_value() || body.display_name_style.has_value() ||
               body.display_name_font.has_value() || body.display_name_color.has_value();
    }

    void mergeDetails(handlers::UserUpdate& dst, handlers::UserUpdate src) {
        if (src.pronouns)
            dst.pronouns = std::move(src.pronouns);
        if (src.bio)
            dst.bio = std::move(src.bio);
    }

    void mergeAppearance(handlers::UserAppearanceUpdate& dst, handlers::UserAppearanceUpdate src) {
        if (src.profile_accent)
            dst.profile_accent = std::move(src.profile_accent);
        if (src.avatar_frame)
            dst.avatar_frame = std::move(src.avatar_frame);
        if (src.profile_effect)
            dst.profile_effect = std::move(src.profile_effect);
        if (src.profile_frame)
            dst.profile_frame = std::move(src.profile_frame);
        if (src.display_name_style)
            dst.display_name_style = std::move(src.display_name_style);
        if (src.display_name_font)
            dst.display_name_font = std::move(src.display_name_font);
        if (src.display_name_color)
            dst.display_name_color = std::move(src.display_name_color);
    }
} // namespace

Profile::Profile(AuthManager* auth, ApiClient* api, Notices* notices, UserDirectory* users, QObject* parent)
    : QObject(parent)
    , m_auth(auth)
    , m_api(*api)
    , m_notices(notices)
    , m_users(users)
    , m_id(auth->loggedIn() ? auth->userId() : auth->restoringUserId())
    , m_emailVerificationCooldown(this, [this] { emit accountSecurityChanged(); }) {
    if (const auto* identity = auth->identity()) {
        m_users->cache().offer(*identity);
        show(*identity);
    }
    connect(m_users, &UserDirectory::changed, this, [this](qint64 id) {
        if (id != m_id || m_ended)
            return;
        if (const auto* user = m_users->cache().find(handlers::UserId{id}))
            show(*user);
    });
}

Profile::~Profile() { shutdown(false); }

void Profile::show(const handlers::User& user) {
    const auto shown = m_users->shown(user);
    m_username = shown.value("username").toString();
    m_displayName = shown.value("displayName").toString();
    m_customDisplayName = shown.value("customDisplayName").toString();
    m_avatarUrl = shown.value("avatarUrl").toString();
    m_bannerUrl = shown.value("profileBannerUrl").toString();
    const auto pronouns = shown.value("pronouns").toString();
    const auto bio = shown.value("bio").toString();
    const auto accent = shown.value("appearanceAccent").toString();
    const auto frame = shown.value("avatarFrame").toString();
    const auto profileEffect = shown.value("profileEffect").toString();
    const auto profileFrame = shown.value("profileFrame").toString();
    const auto displayNameStyle = shown.value("displayNameStyle").toString();
    const auto displayNameFont = shown.value("displayNameFont").toString();
    const auto displayNameColor = shown.value("displayNameColor").toString();
    const bool newDetails = m_pronouns != pronouns || m_bio != bio || m_appearanceAccent != accent ||
                            m_avatarFrame != frame || m_profileEffect != profileEffect ||
                            m_profileFrame != profileFrame || m_displayNameStyle != displayNameStyle ||
                            m_displayNameFont != displayNameFont || m_displayNameColor != displayNameColor;
    m_pronouns = pronouns;
    m_bio = bio;
    m_appearanceAccent = accent;
    m_avatarFrame = frame;
    m_profileEffect = profileEffect;
    m_profileFrame = profileFrame;
    m_displayNameStyle = displayNameStyle;
    m_displayNameFont = displayNameFont;
    m_displayNameColor = displayNameColor;
    m_selectedServerTagId = shown.value("serverTagServerId").toInt();
    m_serverTag = shown.value("serverTag").toString();
    m_serverTagIcon = shown.value("serverTagIcon").toString();
    m_serverTagColor = shown.value("serverTagColor").toString();
    m_serverTagServerName = shown.value("serverTagServerName").toString();
    if (user.email)
        m_email = QString::fromStdString(*user.email);
    if (user.visibility) {
        m_statusAvailable = true;
        m_visibility = *user.visibility;
    }
    if (newDetails)
        emit detailsChanged();
    emit changed();
}

QString Profile::maskedEmail() const { return user_models::maskedEmail(m_email); }

bool Profile::emailVerified() const { return m_emailVerified; }

bool Profile::emailVerificationStatusLoaded() const { return m_emailVerificationStatusLoaded; }

bool Profile::emailVerificationStatusLoading() const { return m_emailVerificationStatusLoading; }

bool Profile::accountSecurityPending() const { return m_accountSecurityPending; }

bool Profile::emailVerificationCodeRequested() const { return m_emailVerificationCodeRequested; }
int Profile::emailVerificationCooldownSeconds() const { return m_emailVerificationCooldown.seconds(); }

QString Profile::accountSecurityError() const { return m_accountSecurityError; }

QString Profile::accountSecurityNotice() const { return m_accountSecurityNotice; }

QString Profile::issuedRecoveryCode() const { return m_issuedRecoveryCode; }

void Profile::refreshEmailVerification() {
    if (m_ended || !m_auth->loggedIn() || m_accountSecurityPending || m_emailVerificationStatusLoading)
        return;
    const auto request = ++m_accountSecurityRequest;
    m_emailVerificationStatusLoading = true;
    emit accountSecurityChanged();
    m_api.users_me_email_verification_get(
        handlers::UsersMeEmailVerificationGet{},
        guarded(this, [this, request](ApiResult<handlers::EmailVerificationStatus> status) {
            if (request != m_accountSecurityRequest)
                return;
            m_emailVerificationStatusLoading = false;
            if (status) {
                m_emailVerificationStatusLoaded = true;
                m_emailVerified = status->verified;
            }
            emit accountSecurityChanged();
        }));
}

void Profile::issueRecoveryCode(const QString& currentPassword) {
    if (m_ended || !m_auth->loggedIn() || m_accountSecurityPending || currentPassword.isEmpty())
        return;
    const auto request = ++m_accountSecurityRequest;
    m_emailVerificationStatusLoading = false;
    m_accountSecurityPending = true;
    m_accountSecurityError.clear();
    m_accountSecurityNotice.clear();
    m_issuedRecoveryCode.clear();
    emit accountSecurityChanged();

    m_api.users_me_recovery_code_issue(
        {.body = {.current_password = currentPassword.toStdString()}},
        guarded(this, [this, request](ApiResult<handlers::RecoveryCodeIssued> result) {
            if (request != m_accountSecurityRequest)
                return;
            m_accountSecurityPending = false;
            if (result) {
                m_issuedRecoveryCode = QString::fromStdString(result->recovery_code);
                m_accountSecurityNotice = tr("Save this code now. It will not be shown again.");
            } else if (result.error().code == "invalid_credentials") {
                m_accountSecurityError = tr("The current password is incorrect.");
            } else {
                m_accountSecurityError = Notices::errorText(result.error(), tr("Could not issue a recovery code"));
            }
            emit accountSecurityChanged();
        }));
}

void Profile::requestEmailVerification(const QString& email, const QString& currentPassword) {
    const QString address = form_rules::trimmed(email);
    if (m_ended || !m_auth->loggedIn() || m_accountSecurityPending || m_emailVerificationCooldown.seconds() > 0 ||
        address.isEmpty() || currentPassword.isEmpty())
        return;
    const auto request = ++m_accountSecurityRequest;
    m_emailVerificationStatusLoading = false;
    m_accountSecurityPending = true;
    m_accountSecurityError.clear();
    emit accountSecurityChanged();

    m_api.users_me_email_verification_request(
        {.body = {.email = address.toStdString(), .current_password = currentPassword.toStdString()}},
        guarded(this, [this, request](ApiResult<driscord::api::NoContent> result) {
            if (request != m_accountSecurityRequest)
                return;
            m_accountSecurityPending = false;
            if (result) {
                m_emailVerificationCooldown.start(result->status == 202 ? result->retry_after.value_or(0) : 0);
                m_emailVerificationCodeRequested = true;
                m_accountSecurityNotice = tr("Enter the code sent to that email address to confirm it.");
            } else {
                m_emailVerificationCooldown.start(result.error().status == 429 ? result.error().retry_after.value_or(0)
                                                                               : 0);
                if (result.error().code == "invalid_credentials") {
                    m_accountSecurityError = tr("The current password is incorrect.");
                } else {
                    m_accountSecurityError = Notices::errorText(result.error(), tr("Could not send an email code"));
                }
            }
            emit accountSecurityChanged();
        }));
}

void Profile::confirmEmailVerification(const QString& email, const QString& code) {
    const QString address = form_rules::trimmed(email);
    if (m_ended || !m_auth->loggedIn() || m_accountSecurityPending || address.isEmpty() || code.size() != 8)
        return;
    const auto request = ++m_accountSecurityRequest;
    m_emailVerificationStatusLoading = false;
    m_accountSecurityPending = true;
    m_accountSecurityError.clear();
    m_accountSecurityNotice.clear();
    emit accountSecurityChanged();

    m_api.users_me_email_verification_confirm(
        {.body = {.email = address.toStdString(), .code = code.toStdString()}},
        guarded(this, [this, request, address](ApiResult<driscord::api::NoContent> result) {
            if (request != m_accountSecurityRequest)
                return;
            m_accountSecurityPending = false;
            if (result) {
                m_email = address;
                m_emailVerified = true;
                m_emailVerificationStatusLoaded = true;
                m_emailVerificationStatusLoading = false;
                m_emailVerificationCodeRequested = false;
                m_accountSecurityNotice = tr("Email confirmed. It can now be used to reset your password.");
                emit changed();
            } else if (result.error().code == "invalid_recovery_proof") {
                m_accountSecurityError = tr("The email or code is invalid or expired.");
            } else {
                m_accountSecurityError = Notices::errorText(result.error(), tr("Could not confirm this email"));
            }
            emit accountSecurityChanged();
        }));
}

void Profile::clearAccountSecurityMessage() {
    if (m_accountSecurityError.isEmpty() && m_accountSecurityNotice.isEmpty())
        return;
    m_accountSecurityError.clear();
    m_accountSecurityNotice.clear();
    emit accountSecurityChanged();
}

void Profile::cancelAccountSecurity() {
    ++m_accountSecurityRequest;
    m_accountSecurityPending = false;
    m_emailVerificationStatusLoading = false;
    m_accountSecurityError.clear();
    m_accountSecurityNotice.clear();
    m_issuedRecoveryCode.clear();
    emit accountSecurityChanged();
}

void Profile::clearIssuedRecoveryCode() {
    if (m_issuedRecoveryCode.isEmpty())
        return;
    m_issuedRecoveryCode.clear();
    emit accountSecurityChanged();
}

int Profile::displayNameMaxLength() { return static_cast<int>(driscord::api::kNameMaxLength); }

bool Profile::canSaveDisplayName(const QString& name) const {
    return m_auth->loggedIn() && form_rules::validName(name) && form_rules::trimmed(name) != m_customDisplayName;
}

void Profile::updateDisplayName(const QString& name) {
    if (!canSaveDisplayName(name))
        return;
    m_api.users_me_patch(
        handlers::UsersMePatch{
            .body = {.display_name = driscord::api::Nullable<std::string>{form_rules::trimmed(name).toStdString()}}},
        guarded(this, [this](ApiResult<handlers::User> user) {
            if (user)
                m_users->cache().offer(*user);
            else
                m_notices->show(user.error(), tr("Could not update your display name"));
        }));
}

void Profile::updateDetails(const QString& pronouns, const QString& bio) {
    if (m_ended || !m_auth->loggedIn())
        return;

    const auto trimmedPronouns = pronouns.trimmed();
    auto trimmedBio = bio.trimmed();
    trimmedBio.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    handlers::UserUpdate body{};
    if (m_detailsSaving || trimmedPronouns != m_pronouns)
        body.pronouns = nullableString(trimmedPronouns);
    if (m_detailsSaving || trimmedBio != m_bio)
        body.bio = nullableString(trimmedBio);
    if (!hasDetailsFields(body))
        return;
    saveDetails(std::move(body));
}

void Profile::setAppearanceAccent(const QString& accent) {
    if (m_ended || !m_auth->loggedIn())
        return;
    const auto value = accent.toUpper();
    if (!m_detailsSaving && value == m_appearanceAccent)
        return;
    handlers::UserAppearanceUpdate body{};
    body.profile_accent = nullableString(value);
    saveAppearance(std::move(body));
}

void Profile::setAvatarFrame(const QString& frame) { setProfileCosmetics({{QStringLiteral("avatarFrame"), frame}}); }

void Profile::setProfileCosmetics(const QVariantMap& selections) {
    if (m_ended || !m_auth->loggedIn())
        return;
    const auto changedOption =
        [this, &selections](const QString& key,
                            const QString& previous) -> std::optional<driscord::api::Nullable<std::string>> {
        const auto selected = selections.constFind(key);
        if (selected == selections.cend())
            return std::nullopt;
        const auto value = selected->toString();
        if (!m_detailsSaving && value == previous)
            return std::nullopt;
        return nullableString(value);
    };
    handlers::UserAppearanceUpdate body{};
    body.avatar_frame = changedOption(QStringLiteral("avatarFrame"), m_avatarFrame);
    body.profile_effect = changedOption(QStringLiteral("profileEffect"), m_profileEffect);
    body.profile_frame = changedOption(QStringLiteral("profileFrame"), m_profileFrame);
    body.display_name_style = changedOption(QStringLiteral("displayNameStyle"), m_displayNameStyle);
    body.display_name_font = changedOption(QStringLiteral("displayNameFont"), m_displayNameFont);
    body.display_name_color = changedOption(QStringLiteral("displayNameColor"), m_displayNameColor);
    if (!hasAppearanceFields(body))
        return;
    saveAppearance(std::move(body));
}

bool Profile::beginDetailsSave() {
    if (m_ended || !m_auth->loggedIn() || m_detailsSaving)
        return false;

    m_detailsSaving = true;
    emit changed();
    return true;
}

void Profile::dispatchDetailsSave(handlers::UserUpdate body) {
    m_api.users_me_patch(handlers::UsersMePatch{.body = std::move(body)},
                         guarded(this, [this](const ApiResult<handlers::User>& user) { finishDetailsSave(user); }));
}

void Profile::dispatchAppearanceSave(handlers::UserAppearanceUpdate body) {
    m_api.users_me_appearance_patch(
        handlers::UsersMeAppearancePatch{.body = std::move(body)},
        guarded(this, [this](const ApiResult<handlers::User>& user) { finishDetailsSave(user); }));
}

void Profile::saveDetails(handlers::UserUpdate body) {
    if (m_ended || !m_auth->loggedIn())
        return;
    if (m_detailsSaving) {
        if (!m_pendingDetails)
            m_pendingDetails = std::move(body);
        else
            mergeDetails(*m_pendingDetails, std::move(body));
        return;
    }
    if (beginDetailsSave())
        dispatchDetailsSave(std::move(body));
}

void Profile::saveAppearance(handlers::UserAppearanceUpdate body) {
    if (m_ended || !m_auth->loggedIn())
        return;
    if (m_detailsSaving) {
        if (!m_pendingAppearance)
            m_pendingAppearance = std::move(body);
        else
            mergeAppearance(*m_pendingAppearance, std::move(body));
        return;
    }
    if (beginDetailsSave())
        dispatchAppearanceSave(std::move(body));
}

bool Profile::flushPendingDetailsSave() {
    if (m_pendingAppearance) {
        auto body = *std::exchange(m_pendingAppearance, std::nullopt);
        if (sameNullable(body.profile_accent, m_appearanceAccent, Qt::CaseInsensitive))
            body.profile_accent.reset();
        if (sameNullable(body.avatar_frame, m_avatarFrame))
            body.avatar_frame.reset();
        if (sameNullable(body.profile_effect, m_profileEffect))
            body.profile_effect.reset();
        if (sameNullable(body.profile_frame, m_profileFrame))
            body.profile_frame.reset();
        if (sameNullable(body.display_name_style, m_displayNameStyle))
            body.display_name_style.reset();
        if (sameNullable(body.display_name_font, m_displayNameFont))
            body.display_name_font.reset();
        if (sameNullable(body.display_name_color, m_displayNameColor, Qt::CaseInsensitive))
            body.display_name_color.reset();
        if (hasAppearanceFields(body)) {
            dispatchAppearanceSave(std::move(body));
            return true;
        }
    }

    if (m_pendingDetails) {
        auto body = *std::exchange(m_pendingDetails, std::nullopt);
        if (sameNullable(body.pronouns, m_pronouns))
            body.pronouns.reset();
        if (sameNullable(body.bio, m_bio))
            body.bio.reset();
        if (hasDetailsFields(body)) {
            dispatchDetailsSave(std::move(body));
            return true;
        }
    }

    return false;
}

void Profile::finishDetailsSave(const ApiResult<handlers::User>& user) {
    if (m_ended || !m_auth->loggedIn()) {
        m_pendingDetails.reset();
        m_pendingAppearance.reset();
        return;
    }
    if (user)
        m_users->cache().offer(*user);
    else
        m_notices->show(user.error(), tr("Could not update your profile details"));
    if (flushPendingDetailsSave())
        return;
    m_detailsSaving = false;
    emit changed();
}

void Profile::updateStatus(const QString& status) {
    if (m_ended || !m_auth->loggedIn() || !m_statusAvailable || m_statusSaving)
        return;
    handlers::UserVisibility visibility;
    if (status == QStringLiteral("online"))
        visibility = handlers::UserVisibility::Online;
    else if (status == QStringLiteral("invisible"))
        visibility = handlers::UserVisibility::Invisible;
    else if (status == QStringLiteral("dnd"))
        visibility = handlers::UserVisibility::DoNotDisturb;
    else
        return;
    if (visibility == m_visibility)
        return;
    m_statusSaving = true;
    emit changed();
    m_api.users_me_patch(handlers::UsersMePatch{.body = {.visibility = visibility}},
                         guarded(this, [this](ApiResult<handlers::User> user) {
                             if (m_ended || !m_auth->loggedIn())
                                 return;
                             m_statusSaving = false;
                             if (user)
                                 m_users->cache().offer(*user);
                             else
                                 m_notices->show(user.error(), tr("Could not update your status"));
                             emit changed();
                         }));
}

void Profile::selectServerTag(int serverId) {
    if (m_ended || !m_auth->loggedIn() || m_serverTagSaving || serverId < 0 || serverId == m_selectedServerTagId)
        return;
    m_serverTagSaving = true;
    emit changed();
    m_api.users_me_patch(
        handlers::UsersMePatch{
            .body = {.server_tag_server_id =
                         serverId == 0 ? driscord::api::Nullable<handlers::ServerId>{}
                                       : driscord::api::Nullable<handlers::ServerId>{handlers::ServerId{serverId}}}},
        guarded(this, [this](ApiResult<handlers::User> user) {
            if (m_ended || !m_auth->loggedIn())
                return;
            m_serverTagSaving = false;
            if (user)
                m_users->cache().offer(*user);
            else
                m_notices->show(user.error(), tr("Could not update your server tag"));
            emit changed();
        }));
}

void Profile::refreshTelegram() {
    if (m_ended || !m_auth->loggedIn())
        return;
    m_api.users_me_telegram_get(
        handlers::UsersMeTelegramGet{},
        guarded(this, [this](ApiResult<handlers::TelegramAccount> account) {
            if (account) {
                const auto linked =
                    QDateTime::fromString(QString::fromStdString(account->linked_at), Qt::ISODateWithMs);
                m_telegramLinked = true;
                m_telegramUsername = account->username ? QString::fromStdString(*account->username) : QString();
                m_telegramLinkedAt = linked.isValid()
                                         ? QLocale().toString(linked.toLocalTime().date(), QLocale::ShortFormat)
                                         : QString();
            } else if (account.error().status == 404) {
                m_telegramLinked = false;
                m_telegramUsername.clear();
                m_telegramLinkedAt.clear();
            } else {
                return;
            }
            emit telegramChanged();
        }));
}

void Profile::unlinkTelegram() {
    if (m_ended || !m_auth->loggedIn())
        return;
    m_api.users_me_telegram_delete(handlers::UsersMeTelegramDelete{},
                                   guarded(this, [this](ApiResult<driscord::api::NoContent> done) {
                                       if (!done) {
                                           m_notices->show(done.error(), tr("Could not unlink Telegram"));
                                           return;
                                       }
                                       m_telegramLinked = false;
                                       m_telegramUsername.clear();
                                       m_telegramLinkedAt.clear();
                                       emit telegramChanged();
                                   }));
}

bool Profile::telegramLinked() const { return m_telegramLinked; }

QString Profile::telegramUsername() const { return m_telegramUsername; }

QString Profile::telegramLinkedAt() const { return m_telegramLinkedAt; }

bool Profile::passwordChangePending() const { return m_passwordChangePending; }

QString Profile::passwordChangeHint(const QString& current, const QString& replacement) const {
    return form_rules::passwordChangeHint(current, replacement);
}

void Profile::changePassword(const QString& current, const QString& replacement) {
    if (m_ended || !m_auth->loggedIn() || m_passwordChangePending ||
        !passwordChangeHint(current, replacement).isEmpty())
        return;

    m_passwordChangePending = true;
    emit passwordChangePendingChanged();
    m_api.auth_change_password(
        {.body = {.current_password = current.toStdString(), .new_password = replacement.toStdString()}},
        guarded(this, [this](ApiResult<driscord::api::NoContent> result) {
            m_passwordChangePending = false;
            emit passwordChangePendingChanged();
            if (!result) {
                emit passwordChangeFailed(Notices::errorText(result.error()));
                return;
            }
            refreshTelegram();
            emit passwordChangeSucceeded();
        }));
}

void Profile::uploadAvatarCropped(const QUrl& image, qreal scale, qreal offsetX, qreal offsetY) {
    if (m_ended || !m_auth->loggedIn())
        return;
    const auto serial = ++m_avatarUploadSerial;
    const auto path = document_files::path(image);
    const QString name = path.value_or(m_avatarUrl);
    user_models::cropAvatar(
        image,
        scale,
        offsetX,
        offsetY,
        [this](user_models::AvatarBytes taken) {
            m_api.users_avatar_get(handlers::UsersAvatarGet{.user_id = handlers::UserId{m_id}},
                                   guarded(this, [taken = std::move(taken)](ApiResult<driscord::api::Binary> avatar) {
                                       taken(avatar ? QByteArray::fromStdString(avatar->bytes) : QByteArray());
                                   }));
        },
        guarded(this,
                [this, serial, name, path, scale, offsetX, offsetY, file = BrowserAvatarPicker::retain(image)](
                    const user_models::AvatarPng& png) {
                    if (m_ended || !m_auth->loggedIn() || m_avatarUploadSerial != serial)
                        return;
                    if (!png) {
                        m_notices->show(user_models::avatarImageErrorText(png.error(), name));
                        return;
                    }
                    // An animated file also gives a reel. It belongs to the picture, so
                    // it follows once the picture is in place.
                    std::function<void()> animate;
                    if (path) {
                        animate = [this, serial, path = *path, scale, offsetX, offsetY, file] {
                            uploadAvatarReel(serial, path, scale, offsetX, offsetY, file);
                        };
                    }
                    uploadAvatar(serial, *png, std::move(animate));
                }));
}

void Profile::uploadAvatar(std::uint64_t serial, const QByteArray& png, std::function<void()> uploaded) {
    if (m_ended || !m_auth->loggedIn() || m_avatarUploadSerial != serial)
        return;
    m_api.users_me_avatar_put(
        handlers::UsersMeAvatarPut{
            .file = {.name = "avatar.png", .bytes = png.toStdString(), .mime_type = "image/png"}},
        guarded(this, [this, serial, uploaded = std::move(uploaded)](ApiResult<handlers::User> user) {
            if (m_ended || !m_auth->loggedIn() || m_avatarUploadSerial != serial)
                return;
            if (!user) {
                m_notices->show(user.error(), tr("Could not upload the avatar"));
                return;
            }
            m_users->cache().offer(*user);
            if (uploaded)
                uploaded();
        }));
}

void Profile::uploadAvatarReel(std::uint64_t serial,
                               const QString& path,
                               qreal scale,
                               qreal offsetX,
                               qreal offsetY,
                               std::shared_ptr<QTemporaryFile> file) {
    if (m_ended || !m_auth->loggedIn() || m_avatarUploadSerial != serial)
        return;
    user_models::renderAvatarReel(
        path,
        scale,
        offsetX,
        offsetY,
        guarded(this, [this, serial, file = std::move(file)](const std::optional<user_models::AvatarReel>& reel) {
            // The renderer opens the staged browser file on a worker.
            static_cast<void>(file);
            if (m_ended || !m_auth->loggedIn() || m_avatarUploadSerial != serial || !reel)
                return;
            m_api.users_me_avatar_animation_put(
                handlers::UsersMeAvatarAnimationPut{
                    .frames = reel->frames,
                    .fps = reel->fps,
                    .file = {.name = "avatar.jpg", .bytes = reel->jpeg.toStdString(), .mime_type = "image/jpeg"}},
                guarded(this, [this, serial](ApiResult<handlers::User> user) {
                    if (m_ended || !m_auth->loggedIn() || m_avatarUploadSerial != serial)
                        return;
                    if (user)
                        m_users->cache().offer(*user);
                    else
                        m_notices->show(user.error(), tr("Could not upload the avatar animation"));
                }));
        }));
}

void Profile::uploadBanner(const QUrl& image) {
    const auto path = document_files::path(image);
    if (!path || m_ended || !m_auth->loggedIn() || m_bannerSaving)
        return;

    m_bannerSaving = true;
    emit changed();
    auto send =
        guarded(this, [this, file = BrowserAvatarPicker::retain(image)](const QByteArray& bytes, const QString& mime) {
            // Keep the staged browser file alive while the worker reads it.
            static_cast<void>(file);
            if (bytes.isEmpty()) {
                m_bannerSaving = false;
                m_notices->show(tr("Could not read the banner image"));
                emit changed();
                return;
            }
            m_api.users_me_profile_banner_put(
                handlers::UsersMeProfileBannerPut{
                    .file = {.name = "banner", .bytes = bytes.toStdString(), .mime_type = mime.toStdString()},
                },
                guarded(this, [this](ApiResult<handlers::User> user) {
                    finishBanner(user, tr("Could not upload the banner image"));
                }));
        });
    QThreadPool::globalInstance()->start([path = *path, send = std::move(send)] {
        auto [bytes, mime] = user_models::readAppearanceImage(path);
        if (auto* app = QCoreApplication::instance())
            QMetaObject::invokeMethod(
                app,
                [send, bytes = std::move(bytes), mime = std::move(mime)] { send(bytes, mime); },
                Qt::QueuedConnection);
    });
}

void Profile::removeBanner() {
    if (m_ended || !m_auth->loggedIn() || m_bannerSaving || m_bannerUrl.isEmpty())
        return;

    m_bannerSaving = true;
    emit changed();
    m_api.users_me_profile_banner_delete(handlers::UsersMeProfileBannerDelete{},
                                         guarded(this, [this](ApiResult<handlers::User> user) {
                                             finishBanner(user, tr("Could not remove the banner image"));
                                         }));
}

void Profile::finishBanner(const ApiResult<handlers::User>& user, const QString& failure) {
    m_bannerSaving = false;
    if (user) {
        m_users->cache().offer(*user);
        emit bannerSaved();
    } else {
        m_notices->show(user.error(), failure);
    }
    emit changed();
}

int Profile::id() const { return m_id; }

QString Profile::username() const { return m_username; }

QString Profile::displayName() const { return m_displayName; }

QString Profile::customDisplayName() const { return m_customDisplayName; }

QString Profile::avatarUrl() const { return m_avatarUrl; }

QString Profile::bannerUrl() const { return m_bannerUrl; }

bool Profile::bannerSaving() const { return m_bannerSaving; }

QString Profile::pronouns() const { return m_pronouns; }

QString Profile::bio() const { return m_bio; }

QString Profile::appearanceAccent() const { return m_appearanceAccent; }

QString Profile::avatarFrame() const { return m_avatarFrame; }

QString Profile::profileEffect() const { return m_profileEffect; }

QString Profile::profileFrame() const { return m_profileFrame; }

QString Profile::displayNameStyle() const { return m_displayNameStyle; }

QString Profile::displayNameFont() const { return m_displayNameFont; }

QString Profile::displayNameColor() const { return m_displayNameColor; }

bool Profile::detailsSaving() const { return m_detailsSaving; }

int Profile::selectedServerTagId() const { return m_selectedServerTagId; }

QString Profile::serverTag() const { return m_serverTag; }

QString Profile::serverTagIcon() const { return m_serverTagIcon; }

QString Profile::serverTagColor() const { return m_serverTagColor; }

QString Profile::serverTagServerName() const { return m_serverTagServerName; }

bool Profile::serverTagSaving() const { return m_serverTagSaving; }

QString Profile::email() const { return m_email; }

QString Profile::status() const {
    if (!m_connected)
        return QStringLiteral("offline");
    if (!m_statusAvailable)
        return QStringLiteral("unknown");
    switch (m_visibility) {
        case handlers::UserVisibility::Unknown:
            return QStringLiteral("unknown");
        case handlers::UserVisibility::Online:
            return QStringLiteral("online");
        case handlers::UserVisibility::Invisible:
            return QStringLiteral("invisible");
        case handlers::UserVisibility::DoNotDisturb:
            return QStringLiteral("dnd");
    }
    LOG_ERROR() << "Profile: unknown visibility " << static_cast<int>(m_visibility);
    return QStringLiteral("unknown");
}

QString Profile::statusPreference() const {
    switch (m_visibility) {
        case handlers::UserVisibility::Unknown:
            return QStringLiteral("online");
        case handlers::UserVisibility::Online:
            return QStringLiteral("online");
        case handlers::UserVisibility::Invisible:
            return QStringLiteral("invisible");
        case handlers::UserVisibility::DoNotDisturb:
            return QStringLiteral("dnd");
    }
    LOG_ERROR() << "Profile: unknown visibility " << static_cast<int>(m_visibility);
    return QStringLiteral("online");
}

bool Profile::doNotDisturb() const { return m_visibility == handlers::UserVisibility::DoNotDisturb; }

bool Profile::statusSaving() const { return m_statusSaving; }

bool Profile::statusAvailable() const { return m_statusAvailable; }

void Profile::setConnected(bool connected) {
    if (m_ended || m_connected == connected)
        return;
    m_connected = connected;
    emit changed();
}

void Profile::shutdown(bool notify) {
    if (m_ended)
        return;
    if (notify)
        setConnected(false);
    else
        m_connected = false;
    m_ended = true;
    m_emailVerificationCooldown.start(0);
    m_pendingDetails.reset();
    m_pendingAppearance.reset();
    ++m_accountSecurityRequest;
    ++m_avatarUploadSerial;
    m_issuedRecoveryCode.clear();
}

void Profile::end() { shutdown(true); }

bool Profile::ended() const { return m_ended; }
