#pragma once

#include "api/gen/schemas.hpp"
#include "api/text.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string_view>

namespace driscord::api {

    inline constexpr std::size_t kUsernameMaxLength = handlers::limits::kUsername.max_length;
    inline constexpr std::size_t kEmailMaxLength = handlers::limits::kEmail.max_length;
    inline constexpr std::size_t kLoginPasswordMinLength = handlers::limits::kPassword.min_length;
    inline constexpr std::size_t kNewPasswordMinLength = handlers::limits::kNewPassword.min_length;
    inline constexpr std::size_t kPasswordMaxBytes = handlers::limits::kPassword.max_utf8_bytes;
    inline constexpr std::size_t kNameMaxLength = handlers::limits::kName.max_length;
    inline constexpr std::size_t kDescriptionMaxLength = handlers::limits::kDescription.max_length;
    inline constexpr std::size_t kInviteCodeMinLength = handlers::limits::kInviteCode.min_length;
    inline constexpr std::size_t kInviteCodeMaxLength = handlers::limits::kInviteCode.max_length;
    inline constexpr std::size_t kRegistrationInviteMaxLength = handlers::limits::kRegisterRequestInviteCode.max_length;
    inline constexpr std::size_t kUserQueryMaxLength = handlers::limits::kUserFilterQuery.max_length;

    static_assert(handlers::limits::kPassword.max_utf8_bytes == handlers::limits::kNewPassword.max_utf8_bytes);

    enum class AccountForm
    {
        LogIn,
        Register,
    };

    enum class AccountProblem
    {
        BlankUsername,
        LongUsername,
        InvalidEmail,
        LongEmail,
        ShortPassword,
        LongPassword,
    };

    struct AccountInput {
        AccountForm form = AccountForm::LogIn;
        std::string_view username{};
        std::string_view email{};
        std::string_view password{};
        std::string_view invite_code{};
    };

    [[nodiscard]] constexpr std::optional<AccountProblem> username_problem(std::string_view username) noexcept {
        const std::size_t size = length(trimmed(username));
        if (size == 0) {
            return AccountProblem::BlankUsername;
        }
        if (size > kUsernameMaxLength) {
            return AccountProblem::LongUsername;
        }
        return std::nullopt;
    }

    [[nodiscard]] constexpr std::optional<AccountProblem> email_problem(std::string_view email) noexcept {
        const std::string_view address = trimmed(email);
        if (length(address) > kEmailMaxLength) {
            return AccountProblem::LongEmail;
        }
        for (std::size_t at = 0; at < address.size();) {
            const auto c = detail::decode(address, at);
            if (detail::white_space(c.value)) {
                return AccountProblem::InvalidEmail;
            }
            at += c.bytes;
        }
        const std::size_t sign = address.find('@');
        if (sign == 0 || sign == std::string_view::npos) {
            return AccountProblem::InvalidEmail;
        }
        const std::string_view domain = address.substr(sign + 1);
        const std::size_t dot = domain.find('.', 1);
        if (domain.find('@') != std::string_view::npos || dot == std::string_view::npos || dot + 1 >= domain.size()) {
            return AccountProblem::InvalidEmail;
        }
        return std::nullopt;
    }

    [[nodiscard]] std::size_t password_min_length(AccountForm form);

    [[nodiscard]] std::optional<AccountProblem> password_problem(AccountForm form, std::string_view password);

    [[nodiscard]] bool asks_registration(AccountForm form);

    [[nodiscard]] std::optional<AccountProblem> account_problem(const AccountInput& input);

    [[nodiscard]] std::optional<AccountProblem> account_hint(const AccountInput& input);

    [[nodiscard]] constexpr bool valid_name(std::string_view name) noexcept {
        const std::size_t size = length(trimmed(name));
        return size > 0 && size <= kNameMaxLength;
    }

    [[nodiscard]] constexpr bool valid_description(std::string_view description) noexcept {
        return length(trimmed(description)) <= kDescriptionMaxLength;
    }

    [[nodiscard]] constexpr bool valid_invite_code(std::string_view code) noexcept {
        const std::string_view value = trimmed(code);
        const auto letter_or_digit = [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        };
        return value.size() >= kInviteCodeMinLength && value.size() <= kInviteCodeMaxLength &&
               std::ranges::all_of(value, letter_or_digit);
    }

} // namespace driscord::api
