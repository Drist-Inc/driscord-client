#include "api/validation.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

    using namespace driscord::api;

    std::string repeated(std::string_view piece, std::size_t times) {
        std::string out;
        for (std::size_t i = 0; i < times; ++i) {
            out += piece;
        }
        return out;
    }

    TEST(ApiText, StripsUnicodeWhiteSpaceAndCountsCharacters) {
        EXPECT_EQ(trimmed("  alice \t\n"), "alice");
        EXPECT_EQ(trimmed(" 　bob "), "bob");
        EXPECT_EQ(trimmed("a b"), "a b");
        EXPECT_EQ(trimmed("   "), "");
        EXPECT_EQ(trimmed("алиса "), "алиса");
        EXPECT_EQ(length("alice"), 5U);
        EXPECT_EQ(length("алиса"), 5U);
        EXPECT_EQ(length("😀"), 1U);
        EXPECT_EQ(length(""), 0U);
        EXPECT_EQ(length("\xff\xfe"), 2U);
        EXPECT_EQ(length("a\xe2\x82"), 3U);
        EXPECT_EQ(trimmed("x\xe2\x80"), "x\xe2\x80");
    }

    TEST(AccountRules, AUsernameIsStrippedAndUpTo32Characters) {
        EXPECT_EQ(username_problem(""), AccountProblem::BlankUsername);
        EXPECT_EQ(username_problem("   "), AccountProblem::BlankUsername);
        EXPECT_EQ(username_problem("  alice  "), std::nullopt);
        EXPECT_EQ(username_problem(repeated("ж", kUsernameMaxLength)), std::nullopt);
        EXPECT_EQ(username_problem(repeated("a", kUsernameMaxLength + 1)), AccountProblem::LongUsername);
    }

    TEST(AccountRules, AnEmailNeedsAnAddressShape) {
        EXPECT_EQ(email_problem("user@example.test"), std::nullopt);
        EXPECT_EQ(email_problem("  user@example.test  "), std::nullopt);
        EXPECT_EQ(email_problem("not-an-email"), AccountProblem::InvalidEmail);
        EXPECT_EQ(email_problem("alice@localhost"), AccountProblem::InvalidEmail);
        EXPECT_EQ(email_problem("@example.test"), AccountProblem::InvalidEmail);
        EXPECT_EQ(email_problem("a@b@example.test"), AccountProblem::InvalidEmail);
        EXPECT_EQ(email_problem("a b@example.test"), AccountProblem::InvalidEmail);
        EXPECT_EQ(email_problem("a@.test"), AccountProblem::InvalidEmail);
        EXPECT_EQ(email_problem("a@example."), AccountProblem::InvalidEmail);
        EXPECT_EQ(email_problem(""), AccountProblem::InvalidEmail);
        EXPECT_EQ(email_problem(repeated("a", kEmailMaxLength) + "@example.test"), AccountProblem::LongEmail);
    }

    TEST(AccountRules, APasswordIsMeasuredInCharactersAndBytes) {
        EXPECT_EQ(password_problem(AccountForm::LogIn, "x"), std::nullopt);
        EXPECT_EQ(password_problem(AccountForm::LogIn, ""), AccountProblem::ShortPassword);
        EXPECT_EQ(password_problem(AccountForm::Register, "abcde"), AccountProblem::ShortPassword);
        EXPECT_EQ(password_problem(AccountForm::Register, "secret"), std::nullopt);
        EXPECT_EQ(password_problem(AccountForm::Register, repeated("😀", 6)), std::nullopt);
        EXPECT_EQ(password_problem(AccountForm::Register, repeated("😀", 18)), std::nullopt);
        EXPECT_EQ(password_problem(AccountForm::Register, repeated("😀", 19)), AccountProblem::LongPassword);
        EXPECT_EQ(password_problem(AccountForm::LogIn, repeated("a", kPasswordMaxBytes + 1)),
                  AccountProblem::LongPassword);
        EXPECT_EQ(password_problem(AccountForm::Register, "      "), std::nullopt);
    }

    TEST(AccountRules, TheFormIsCheckedInItsOrderAndInviteIsOptional) {
        EXPECT_EQ(account_problem({.form = AccountForm::LogIn, .username = "alice", .password = "x"}), std::nullopt);
        EXPECT_EQ(account_problem({.form = AccountForm::LogIn, .username = " ", .password = ""}),
                  AccountProblem::BlankUsername);
        EXPECT_EQ(account_problem({.form = AccountForm::LogIn, .username = "alice"}), AccountProblem::ShortPassword);
        EXPECT_EQ(account_problem({.form = AccountForm::Register, .username = "alice", .password = "secret"}),
                  std::nullopt);
        EXPECT_EQ(account_problem({
                      .form = AccountForm::Register,
                      .username = "alice",
                      .password = "secret",
                      .invite_code = " invite ",
                  }),
                  std::nullopt);
        EXPECT_EQ(account_problem({
                      .form = AccountForm::Register,
                      .username = "alice",
                      .email = "alice@localhost",
                      .password = "secret",
                      .invite_code = "invite",
                  }),
                  AccountProblem::InvalidEmail);
        EXPECT_EQ(account_problem({
                      .form = AccountForm::Register,
                      .username = "alice",
                      .email = "alice@example.test",
                      .password = "secret",
                      .invite_code = "invite",
                  }),
                  std::nullopt);
    }

    TEST(AccountRules, TheHintSkipsFieldsNotTypedIn) {
        EXPECT_EQ(account_hint({.form = AccountForm::Register}), std::nullopt);
        EXPECT_EQ(account_hint({.form = AccountForm::LogIn, .password = "abc"}), std::nullopt);
        EXPECT_EQ(account_hint({.form = AccountForm::Register, .password = "abc"}), AccountProblem::ShortPassword);
        EXPECT_EQ(account_hint({.form = AccountForm::Register, .username = "   ", .password = "abc"}),
                  AccountProblem::BlankUsername);
        EXPECT_EQ(account_hint({.form = AccountForm::Register, .username = "alice", .email = "alice@localhost"}),
                  AccountProblem::InvalidEmail);
        EXPECT_EQ(account_hint({.form = AccountForm::LogIn, .username = "alice", .email = "x"}), std::nullopt);
    }

    TEST(DirectoryRules, NamesAreStrippedAndUpTo64Characters) {
        EXPECT_TRUE(valid_name("Team"));
        EXPECT_TRUE(valid_name("  Team  "));
        EXPECT_TRUE(valid_name(repeated("я", kNameMaxLength)));
        EXPECT_FALSE(valid_name(""));
        EXPECT_FALSE(valid_name(" \t "));
        EXPECT_FALSE(valid_name(repeated("a", kNameMaxLength + 1)));
    }

    TEST(DirectoryRules, ADescriptionMayBeEmpty) {
        EXPECT_TRUE(valid_description(""));
        EXPECT_TRUE(valid_description(repeated("a", kDescriptionMaxLength) + "  "));
        EXPECT_FALSE(valid_description(repeated("a", kDescriptionMaxLength + 1)));
    }

    TEST(DirectoryRules, AnInviteCodeIsLettersAndDigits) {
        EXPECT_TRUE(valid_invite_code("aB3dE6gH"));
        EXPECT_TRUE(valid_invite_code("  aB3dE6gH\n"));
        EXPECT_FALSE(valid_invite_code(""));
        EXPECT_FALSE(valid_invite_code("   "));
        EXPECT_FALSE(valid_invite_code("abc-123"));
        EXPECT_FALSE(valid_invite_code("abc 123"));
        EXPECT_FALSE(valid_invite_code("abc123")) << "shorter than the API makes them";
        EXPECT_FALSE(valid_invite_code("кодкод"));
        EXPECT_TRUE(valid_invite_code(repeated("a", kInviteCodeMaxLength)));
        EXPECT_FALSE(valid_invite_code(repeated("a", kInviteCodeMaxLength + 1)));
    }

} // namespace
