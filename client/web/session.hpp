#pragma once

#include <functional>
#include <memory>
#include <string>

namespace handlers {
    class RestApi;
}

namespace driscord::account {
    class TokenSession;
}

namespace driscord::web {

    class Session {
    public:
        Session();
        ~Session();
        Session(const Session&) = delete;
        Session& operator=(const Session&) = delete;

        void login(std::string username, std::string password);
        void registerAccount(std::string username, std::string email, std::string password, std::string inviteCode);
        void requestPasswordReset(std::string email);
        void confirmPasswordReset(std::string email, std::string code, std::string newPassword);
        void resetPasswordWithRecoveryCode(std::string username, std::string recoveryCode, std::string newPassword);
        void updateProfile(std::string displayName, std::string visibility);
        void updateProfileDetails(std::string pronouns, std::string bio);
        void emailVerificationStatus();
        void requestEmailChange(std::string email, std::string currentPassword);
        void confirmEmailChange(std::string email, std::string code);
        void changePassword(std::string currentPassword, std::string newPassword);
        void issueRecoveryCode(std::string currentPassword);
        void uploadAvatar(std::string pngBase64);
        void updateDecorations(std::string avatarFrame,
                               std::string profileEffect,
                               std::string profileFrame,
                               std::string displayNameStyle,
                               std::string displayNameFont,
                               std::string displayNameColor);
        void setProfileAccent(std::string accent);
        void uploadProfileBanner(std::string pngBase64);
        void removeProfileBanner();
        void logout();
        void restore();
        handlers::RestApi& api();
        account::TokenSession& account();

        std::function<void()> changed;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace driscord::web
