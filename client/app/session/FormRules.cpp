#include "session/FormRules.h"
#include "utils/log.hpp"
#include <QCoreApplication>
#include <QDebug>
#include <optional>
#include <string>
#include <string_view>

namespace {
    namespace api = driscord::api;

    enum class Fields
    {
        All,
        TypedIn,
    };

    std::optional<api::AccountProblem> problemOf(Fields fields,
                                                 api::AccountForm form,
                                                 const QString& username,
                                                 const QString& email,
                                                 const QString& password,
                                                 const QString& invite) {
        const std::string user = username.toStdString();
        const std::string address = email.toStdString();
        const std::string secret = password.toStdString();
        const std::string code = invite.toStdString();
        const api::AccountInput input{.form = form,
                                      .username = user,
                                      .email = address,
                                      .password = secret,
                                      .invite_code = code};
        switch (fields) {
            case Fields::All:
                return api::account_problem(input);
            case Fields::TypedIn:
                return api::account_hint(input);
        }
        LOG_ERROR() << "[auth] unknown fields to check" << static_cast<int>(fields);
        return api::account_problem(input);
    }

    QString wording(api::AccountForm form, api::AccountProblem problem) {
        switch (problem) {
            case api::AccountProblem::BlankUsername:
                return QCoreApplication::translate("AuthManager", "The username cannot be blank.");
            case api::AccountProblem::LongUsername:
                return QCoreApplication::translate("AuthManager", "The username is too long: at most %1 characters.")
                    .arg(api::kUsernameMaxLength);
            case api::AccountProblem::InvalidEmail:
                return QCoreApplication::translate("AuthManager", "Enter a valid email address.");
            case api::AccountProblem::LongEmail:
                return QCoreApplication::translate("AuthManager",
                                                   "The email address is too long: at most %1 characters.")
                    .arg(api::kEmailMaxLength);
            case api::AccountProblem::ShortPassword:
                return QCoreApplication::translate("AuthManager", "The password must be at least %1 characters.")
                    .arg(api::password_min_length(form));
            case api::AccountProblem::LongPassword:
                return QCoreApplication::translate("AuthManager", "The password is too long: at most %1 bytes.")
                    .arg(api::kPasswordMaxBytes);
        }
        LOG_ERROR() << "[auth] unknown account problem" << static_cast<int>(problem);
        return {};
    }
} // namespace

namespace form_rules {

    QString trimmed(const QString& text) {
        const std::string value = text.toStdString();
        const std::string_view stripped = driscord::api::trimmed(value);
        return QString::fromUtf8(stripped.data(), static_cast<qsizetype>(stripped.size()));
    }

    bool accountReady(api::AccountForm form,
                      const QString& username,
                      const QString& email,
                      const QString& password,
                      const QString& invite) {
        return !problemOf(Fields::All, form, username, email, password, invite).has_value();
    }

    QString accountHint(api::AccountForm form,
                        const QString& username,
                        const QString& email,
                        const QString& password,
                        const QString& invite) {
        const auto problem = problemOf(Fields::TypedIn, form, username, email, password, invite);
        return problem ? wording(form, *problem) : QString();
    }

    bool validName(const QString& name) { return api::valid_name(name.toStdString()); }

    QString passwordChangeHint(const QString& current, const QString& replacement) {
        if (const auto problem = api::password_problem(api::AccountForm::LogIn, current.toStdString()))
            return wording(api::AccountForm::LogIn, *problem);
        if (const auto problem = api::password_problem(api::AccountForm::Register, replacement.toStdString()))
            return wording(api::AccountForm::Register, *problem);
        return {};
    }

} // namespace form_rules
