#include "api/directory/users.hpp"

#include <gtest/gtest.h>

namespace {

    using namespace driscord::directory;

    TEST(Users, TheNewestProfileOfTheSameAccountWins) {
        handlers::User user{.id = handlers::UserId{1}, .version = 3};
        handlers::User cached{.id = user.id, .version = 4};
        EXPECT_EQ(&newest_profile(user, nullptr), &user);
        EXPECT_EQ(&newest_profile(user, &cached), &cached);
        cached.version = 3;
        EXPECT_EQ(&newest_profile(user, &cached), &cached);
        cached.version = 2;
        EXPECT_EQ(&newest_profile(user, &cached), &user);
        cached.id = handlers::UserId{2};
        cached.version = 5;
        EXPECT_EQ(&newest_profile(user, &cached), &user);
    }

    TEST(Users, TheLabelIsTheDisplayNameElseTheUsernameElseTheFallback) {
        EXPECT_EQ(display_label("Bob", "bob", "p:1"), "Bob");
        EXPECT_EQ(display_label("", "bob", "p:1"), "bob");
        EXPECT_EQ(display_label("", "", "p:1"), "p:1");
        EXPECT_EQ(display_label("", "bob"), "bob");
        EXPECT_EQ(display_label("", ""), "");
    }

    TEST(Users, AnAvatarIsAVersionedPathUnderTheApi) {
        EXPECT_EQ(avatar_url("http://api", "/users/3/avatar?v=ab"), "http://api/users/3/avatar?v=ab");
        EXPECT_EQ(avatar_url("http://api/", "/users/3/avatar?v=ab"), "http://api/users/3/avatar?v=ab");
        EXPECT_EQ(avatar_url("http://api", "https://cdn.example/a.png"), "https://cdn.example/a.png");
        EXPECT_EQ(avatar_url("http://api", ""), "");
        EXPECT_EQ(avatar_url("http://api", "  "), "");
    }

    TEST(Users, AMaskedEmailHidesTheNameNotTheDomain) {
        EXPECT_EQ(masked_email("alice@example.test"), "*****@example.test");
        EXPECT_EQ(masked_email("иван@example.test"), "****@example.test");
        EXPECT_EQ(masked_email("@example.test"), "@example.test");
        EXPECT_EQ(masked_email("no-address"), "no-address");
        EXPECT_EQ(masked_email(""), "");
    }

    TEST(Users, ASearchMatchesTheUsernameOrTheDisplayName) {
        EXPECT_TRUE(user_matches("", "bob", "Bob"));
        EXPECT_TRUE(user_matches("   ", "bob", "Bob"));
        EXPECT_TRUE(user_matches("ob", "bob", ""));
        EXPECT_TRUE(user_matches(" car ", "c1", "carol"));
        EXPECT_TRUE(user_matches("иван", "ivan", "иван петров"));
        EXPECT_FALSE(user_matches("dave", "bob", "bob"));
        EXPECT_FALSE(user_matches("Bob", "bob", "bob"));
    }

    TEST(Users, AnAvatarColourIsTheOneTheNameAlwaysHad) {
        EXPECT_EQ(avatar_color_index("Bob", 6), 1U);
        EXPECT_EQ(avatar_color_index("Alice", 6), 4U);
        EXPECT_EQ(avatar_color_index("alice", 6), 2U);
        EXPECT_EQ(avatar_color_index("Carol", 6), 3U);
        EXPECT_EQ(avatar_color_index("p:1", 6), 5U);
        EXPECT_EQ(avatar_color_index("x", 6), 0U);
        EXPECT_EQ(avatar_color_index("Bob", 0x10000), 1429U);
        EXPECT_EQ(avatar_color_index("Bob", 4), 1429U % 4);
    }

    TEST(Users, AnAvatarColourHashesUtf16CodeUnits) {
        EXPECT_EQ(avatar_color_index("Иван", 0x10000), 43687U);
        EXPECT_EQ(avatar_color_index("Иван", 6), 1U);
        EXPECT_EQ(avatar_color_index("李雷", 0x10000), 6505U);
        EXPECT_EQ(avatar_color_index("😀", 0x10000), 3427U);
        EXPECT_EQ(avatar_color_index("😀", 6), 1U);
        EXPECT_EQ(avatar_color_index("a😀b", 0x10000), 46942U);
        EXPECT_EQ(avatar_color_index("a😀b", 6), 4U);
    }

    TEST(Users, NoNameOrNoPaletteHasNoAvatarColour) {
        EXPECT_EQ(avatar_color_index("", 6), std::nullopt);
        EXPECT_EQ(avatar_color_index("Bob", 0), std::nullopt);
    }

} // namespace
