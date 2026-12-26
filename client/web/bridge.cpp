#include "bridge.hpp"

#include "api/account/session.hpp"
#include "api/directory/directory.hpp"
#include "api/directory/users.hpp"
#include "api/validation.hpp"
#include "chat.hpp"
#include "session.hpp"
#include "voice.hpp"
#include <config.hpp>
#include <emscripten/bind.h>
#include <emscripten/val.h>

namespace driscord::web {
    namespace {
        emscripten::val account_limits() {
            auto result = emscripten::val::object();
            result.set("username", static_cast<int>(api::kUsernameMaxLength));
            result.set("name", static_cast<int>(api::kNameMaxLength));
            result.set("description", static_cast<int>(api::kDescriptionMaxLength));
            result.set("email", static_cast<int>(api::kEmailMaxLength));
            result.set("invite", static_cast<int>(api::kRegistrationInviteMaxLength));
            result.set("password", static_cast<int>(api::kPasswordMaxBytes));
            result.set("minimum", static_cast<int>(api::kNewPasswordMinLength));
            return result;
        }

        std::string account_hint(api::AccountProblem problem) {
            switch (problem) {
                case api::AccountProblem::BlankUsername:
                    return "blankUsername";
                case api::AccountProblem::LongUsername:
                    return "longUsername";
                case api::AccountProblem::InvalidEmail:
                    return "invalidEmail";
                case api::AccountProblem::LongEmail:
                    return "longEmail";
                case api::AccountProblem::ShortPassword:
                    return "shortPassword";
                case api::AccountProblem::LongPassword:
                    return "longPassword";
            }
            return {};
        }

        emscripten::val
        account_form(bool registering, std::string user, std::string email, std::string password, std::string invite) {
            const api::AccountInput input{.form = registering ? api::AccountForm::Register : api::AccountForm::LogIn,
                                          .username = user,
                                          .email = email,
                                          .password = password,
                                          .invite_code = invite};
            const auto hint = api::account_hint(input);
            auto result = emscripten::val::object();
            result.set("ready", !api::account_problem(input));
            result.set("hint", hint ? account_hint(*hint) : std::string{});
            return result;
        }

        struct Client {
            Session session;
            Voice voice{session.api(), session.account()};
            Chat chat{session.api(), session.account(), voice};

            Client() {
                session.changed = [this] {
                    if (session.account().signed_in()) {
                        chat.start();
                    } else {
                        voice.leave();
                        chat.stop();
                    }
                };
            }
        };

        Client& client() {
            static Client instance;
            return instance;
        }
    } // namespace

    void emit(const char* type, emscripten::val data) {
        emscripten::val::module_property("onUpdate")(std::string(type), data);
    }

    std::string notice_text(std::string_view action, const api::Failure* failure) {
        const auto format = emscripten::val::module_property("failureText");
        const auto limit = static_cast<unsigned>(message_config::kFileBytes / (1024 * 1024));
        if (!failure)
            return format(std::string{}, std::string{}, 0, std::string{}, std::string(action), limit).as<std::string>();
        return format(failure->code,
                      failure->message,
                      failure->status.value_or(0),
                      std::string(api::to_string(failure->fault)),
                      std::string(action),
                      limit)
            .as<std::string>();
    }

    EMSCRIPTEN_BINDINGS(driscord_web) {
        using emscripten::function;
        function("restore", +[] { client().session.restore(); });
        function("suspendAccount", +[] { return client().session.account().suspend(); });
        function("accountLimits", &account_limits);
        function("accountForm", &account_form);
        function("validName", +[](std::string value) { return api::valid_name(value); });
        function(
            "canCreateServer",
            +[](std::string name, std::string description, std::string username) {
                return directory::Directory::can_create_server(name, description, username);
            });
        function(
            "canAcceptInvite",
            +[](std::string input) {
                return directory::Directory::can_accept_invite(
                    input,
                    emscripten::val::global("location")["origin"].as<std::string>());
            });
        function("maskedEmail", +[](std::string email) { return directory::masked_email(email); });
        function(
            "passwordChangeHint",
            +[](std::string current, std::string replacement) {
                if (const auto problem = api::password_problem(api::AccountForm::LogIn, current))
                    return account_hint(*problem);
                if (const auto problem = api::password_problem(api::AccountForm::Register, replacement))
                    return account_hint(*problem);
                return std::string{};
            });
        function(
            "canResetPassword",
            +[](std::string password) { return !api::password_problem(api::AccountForm::Register, password); });
        function(
            "updateProfileDetails",
            +[](std::string pronouns, std::string bio) {
                client().session.updateProfileDetails(std::move(pronouns), std::move(bio));
            });
        function("emailVerificationStatus", +[] { client().session.emailVerificationStatus(); });
        function(
            "requestEmailChange",
            +[](std::string email, std::string currentPassword) {
                client().session.requestEmailChange(std::move(email), std::move(currentPassword));
            });
        function(
            "confirmEmailChange",
            +[](std::string email, std::string code) {
                client().session.confirmEmailChange(std::move(email), std::move(code));
            });
        function(
            "login",
            +[](std::string username, std::string password) {
                client().session.login(std::move(username), std::move(password));
            });
        function("logout", +[] { client().session.logout(); });
        function(
            "registerAccount",
            +[](std::string username, std::string email, std::string password, std::string inviteCode) {
                client().session.registerAccount(std::move(username),
                                                 std::move(email),
                                                 std::move(password),
                                                 std::move(inviteCode));
            });
        function(
            "requestPasswordReset",
            +[](std::string email) { client().session.requestPasswordReset(std::move(email)); });
        function(
            "confirmPasswordReset",
            +[](std::string email, std::string code, std::string newPassword) {
                client().session.confirmPasswordReset(std::move(email), std::move(code), std::move(newPassword));
            });
        function(
            "resetPasswordWithRecoveryCode",
            +[](std::string username, std::string recoveryCode, std::string newPassword) {
                client().session.resetPasswordWithRecoveryCode(std::move(username),
                                                               std::move(recoveryCode),
                                                               std::move(newPassword));
            });
        function(
            "updateProfile",
            +[](std::string displayName, std::string visibility) {
                client().session.updateProfile(std::move(displayName), std::move(visibility));
            });
        function(
            "changePassword",
            +[](std::string currentPassword, std::string newPassword) {
                client().session.changePassword(std::move(currentPassword), std::move(newPassword));
            });
        function(
            "issueRecoveryCode",
            +[](std::string currentPassword) { client().session.issueRecoveryCode(std::move(currentPassword)); });
        function("uploadAvatar", +[](std::string png) { client().session.uploadAvatar(std::move(png)); });
        function("uploadProfileBanner", +[](std::string png) { client().session.uploadProfileBanner(std::move(png)); });
        function("removeProfileBanner", +[] { client().session.removeProfileBanner(); });
        function(
            "updateDecorations",
            +[](std::string avatarFrame,
                std::string profileEffect,
                std::string profileFrame,
                std::string displayNameStyle,
                std::string displayNameFont,
                std::string displayNameColor) {
                client().session.updateDecorations(std::move(avatarFrame),
                                                   std::move(profileEffect),
                                                   std::move(profileFrame),
                                                   std::move(displayNameStyle),
                                                   std::move(displayNameFont),
                                                   std::move(displayNameColor));
            });
        function("setProfileAccent", +[](std::string accent) { client().session.setProfileAccent(std::move(accent)); });
        function("selectServer", +[](std::string id) { client().chat.selectServer(std::move(id)); });
        function("selectChannel", +[](std::string id) { client().chat.selectChannel(std::move(id)); });
        function("older", +[] { client().chat.older(); });
        function("pickSpace", +[](emscripten::val request) { return client().chat.pickSpace(request); });
        function("send", +[](std::string text, bool with_files) { client().chat.send(std::move(text), with_files); });
        function(
            "reactionPeople",
            +[](std::string id, std::string emoji, bool load_missing) {
                return client().chat.reactionPeople(id, emoji, load_missing);
            });
        function(
            "action",
            +[](std::string name, std::string id, std::string value) {
                client().chat.action(std::move(name), std::move(id), std::move(value));
            });
        function(
            "mediaRange",
            +[](std::string id, double start, double end, emscripten::val done) {
                if (done.typeOf().as<std::string>() != "function")
                    return;
                client().chat.mediaRange(std::move(id),
                                         start,
                                         end,
                                         [done = std::move(done)](std::optional<std::string> bytes) mutable {
                                             if (!bytes) {
                                                 done(emscripten::val::null());
                                                 return;
                                             }
                                             auto data = emscripten::val::global("Uint8Array").new_(bytes->size());
                                             const auto view = emscripten::val(emscripten::typed_memory_view(
                                                 bytes->size(),
                                                 reinterpret_cast<const unsigned char*>(bytes->data())));
                                             data.call<void>("set", view);
                                             done(data);
                                         });
            });
        function(
            "uploadGif",
            +[](std::string key, std::string name, double size) {
                return client().chat.uploadGif(std::move(key), std::move(name), size);
            });
        function(
            "attach",
            +[](std::string key, std::string name, double size) {
                client().chat.attach(std::move(key), std::move(name), size);
            });
        function(
            "join",
            +[](std::string server, std::string channel) {
                client().chat.leave_call();
                client().voice.join(std::move(server), std::move(channel));
            });
        function(
            "joinSpace",
            +[](std::string server, std::string channel, std::string space, int room) {
                client().chat.leave_call();
                client().voice.join(std::move(server), std::move(channel), std::move(space), room);
            });
        function(
            "leave",
            +[] {
                client().chat.leave_call();
                client().voice.leave();
            });
    }
} // namespace driscord::web
