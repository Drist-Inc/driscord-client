#include "api/validation.hpp"

namespace driscord::api {

    std::size_t password_min_length(AccountForm form) {
        switch (form) {
            case AccountForm::LogIn:
                return kLoginPasswordMinLength;
            case AccountForm::Register:
                return kNewPasswordMinLength;
        }
        LOG_ERROR() << "Account form: unknown form " << static_cast<int>(form);
        return kNewPasswordMinLength;
    }

    std::optional<AccountProblem> password_problem(AccountForm form, std::string_view password) {
        if (password.size() > kPasswordMaxBytes) {
            return AccountProblem::LongPassword;
        }
        if (length(password) < password_min_length(form)) {
            return AccountProblem::ShortPassword;
        }
        return std::nullopt;
    }

    bool asks_registration(AccountForm form) {
        switch (form) {
            case AccountForm::LogIn:
                return false;
            case AccountForm::Register:
                return true;
        }
        LOG_ERROR() << "Account form: unknown form " << static_cast<int>(form);
        return true;
    }

    std::optional<AccountProblem> account_problem(const AccountInput& input) {
        if (const auto problem = username_problem(input.username)) {
            return problem;
        }
        if (asks_registration(input.form)) {
            if (!trimmed(input.email).empty()) {
                if (const auto problem = email_problem(input.email)) {
                    return problem;
                }
            }
        }
        return password_problem(input.form, input.password);
    }

    std::optional<AccountProblem> account_hint(const AccountInput& input) {
        if (!input.username.empty()) {
            if (const auto problem = username_problem(input.username)) {
                return problem;
            }
        }
        if (asks_registration(input.form) && !trimmed(input.email).empty()) {
            if (const auto problem = email_problem(input.email)) {
                return problem;
            }
        }
        if (!input.password.empty()) {
            return password_problem(input.form, input.password);
        }
        return std::nullopt;
    }

} // namespace driscord::api
