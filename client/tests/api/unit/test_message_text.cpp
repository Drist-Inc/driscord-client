#include "api/gen/schemas.hpp"
#include "api/messages/text.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

    using namespace driscord::messages;

    TEST(MessageHtml, MentionsMatchKnownUsersWithBoundariesAndEscapeNames) {
        const std::vector users{
            handlers::User{.id = handlers::UserId{1}, .username = handlers::Username{"anna"}},
            handlers::User{.id = handlers::UserId{2}, .username = handlers::Username{"anna smith"}},
            handlers::User{.id = handlers::UserId{3}, .username = handlers::Username{"кот"}},
            handlers::User{.id = handlers::UserId{4}, .username = handlers::Username{"<tag>&"}},
        };
        EXPECT_EQ(to_html("@anna smith, (@кот)! @anna", users),
                  "<a href=\"user:2\" style=\"text-decoration:none\">@anna smith</a>, "
                  "(<a href=\"user:3\" style=\"text-decoration:none\">@кот</a>)! "
                  "<a href=\"user:1\" style=\"text-decoration:none\">@anna</a>");
        EXPECT_EQ(to_html("@annabelle mail@anna @unknown", users), "@annabelle mail@anna @unknown");
        EXPECT_EQ(to_html("https://example.test/@anna", users),
                  "<a href=\"https://example.test/@anna\">https://example.test/@anna</a>");
        EXPECT_EQ(to_html("@<tag>&", users), "<a href=\"user:4\" style=\"text-decoration:none\">@&lt;tag&gt;&amp;</a>");
        EXPECT_EQ(to_html("@anna"), "@anna");
    }

    TEST(MessageText, MentionCompletionUsesUtf8OffsetsAndRejectsEmailAndOldLines) {
        EXPECT_EQ(mention_start("hi @anna s"), 3u);
        EXPECT_EQ(mention_start("кот @ко"), 7u);
        EXPECT_EQ(mention_start("(@"), 1u);
        EXPECT_FALSE(mention_start("mail@anna"));
        EXPECT_FALSE(mention_start("https://x/@anna"));
        EXPECT_FALSE(mention_start("@anna\ntext"));
        EXPECT_TRUE(mention_start("@" + std::string(33, 'a')));
        EXPECT_FALSE(mention_start("@" + std::string(handlers::limits::kName.max_length + 1, 'a')));
    }

    TEST(MessageHtml, RoleMentionsUseCurrentNamesAndEscapeEveryLabel) {
        const std::vector roles{
            handlers::ServerRole{.id = handlers::RoleId{10}, .name = "Team A"},
            handlers::ServerRole{.id = handlers::RoleId{11}, .name = "<img>&"},
            handlers::ServerRole{.id = handlers::RoleId{12}, .name = "@everyone", .is_everyone = true},
        };
        EXPECT_EQ(to_html("@Team A, <@&10>!", {}, roles),
                  "<a href=\"role:10\" style=\"text-decoration:none\">@Team A</a>, "
                  "<a href=\"role:10\" style=\"text-decoration:none\">@Team A</a>!");
        EXPECT_EQ(to_html("<@&11>", {}, roles),
                  "<a href=\"role:11\" style=\"text-decoration:none\">@&lt;img&gt;&amp;</a>");
        EXPECT_EQ(to_html("@everyone", {}, roles), "<a href=\"role:12\" style=\"text-decoration:none\">@everyone</a>");
        EXPECT_EQ(to_html("<@&999> @Team AB mail@Team A", {}, roles), "&lt;@&amp;999&gt; @Team AB mail@Team A");
        auto renamed = roles;
        renamed.front().name = "New name";
        EXPECT_EQ(to_html("<@&10>", {}, renamed), "<a href=\"role:10\" style=\"text-decoration:none\">@New name</a>");
        EXPECT_EQ(to_html("<@&10>"), "&lt;@&amp;10&gt;");
    }

    TEST(MessageText, PlainRoleMentionsResolveCurrentNamesAndKeepOtherTextUnchanged) {
        const std::vector roles{
            handlers::ServerRole{.id = handlers::RoleId{10}, .name = "Team A"},
            handlers::ServerRole{.id = handlers::RoleId{11}, .name = "<img>&"},
            handlers::ServerRole{.id = handlers::RoleId{12}, .name = "@everyone", .is_everyone = true},
        };
        EXPECT_EQ(to_plain("  <@&10>, (<@&11>)\n<@&12> @Team A @anna", roles),
                  "  @Team A, (@<img>&)\n@everyone @Team A @anna");
        const std::string unchanged =
            "https://example.test/<@&10> mail<@&10> mail@Team A \\<@&10> &lt;@&10&gt; <@&999> <@&010>";
        EXPECT_EQ(to_plain(unchanged, roles), unchanged);
        EXPECT_EQ(to_plain("<@&10>"), "<@&10>");
        auto renamed = roles;
        renamed.front().name = "New name";
        EXPECT_EQ(to_plain("<@&10>", renamed), "@New name");
        const std::string unicode = "Привет <@&10>! 👋";
        EXPECT_EQ(to_plain(unicode, roles), "Привет @Team A! 👋");
    }

    TEST(MessageMentions, RecipientMembershipAndTheDisplayedLongestTokenDecide) {
        const handlers::UserId self{1};
        const std::vector users{
            handlers::User{.id = self, .username = handlers::Username{"anna"}},
            handlers::User{.id = handlers::UserId{2}, .username = handlers::Username{"Team A"}},
        };
        const std::vector roles{
            handlers::ServerRole{.id = handlers::RoleId{10}, .name = "Team A"},
            handlers::ServerRole{.id = handlers::RoleId{11}, .name = "Team A Support"},
            handlers::ServerRole{.id = handlers::RoleId{12}, .name = "@everyone", .is_everyone = true},
            handlers::ServerRole{.id = handlers::RoleId{13}, .name = "Duplicated"},
            handlers::ServerRole{.id = handlers::RoleId{14}, .name = "Duplicated"},
        };
        const std::array assigned{handlers::RoleId{10}, handlers::RoleId{11}, handlers::RoleId{13}};
        EXPECT_TRUE(mentioned("hello @anna!", self, users));
        EXPECT_FALSE(mentioned("@annabelle mail@anna https://example.test/@anna", self, users));
        EXPECT_FALSE(mentioned("@Team A", self, users, roles, assigned)) << "the user wins an equal name";
        EXPECT_TRUE(mentioned("@Team A Support.", self, users, roles, assigned));
        EXPECT_TRUE(mentioned("<@&10>", self, users, roles, assigned));
        EXPECT_FALSE(mentioned("<@&10>", self, users, roles));
        EXPECT_TRUE(mentioned("@everyone", self, users, roles));
        EXPECT_FALSE(mentioned("@Duplicated", self, users, roles, assigned));
        EXPECT_TRUE(mentioned("<@&13>", self, users, roles, assigned));
        EXPECT_FALSE(mentioned("<@&14> <@&999> <@&010>", self, users, roles, assigned));
        EXPECT_FALSE(mentioned("https://example.test/<@&10> mail@Team A", self, users, roles, assigned));
        EXPECT_EQ(to_html("@Team A @Team A Support", users, roles),
                  "<a href=\"user:2\" style=\"text-decoration:none\">@Team A</a> "
                  "<a href=\"role:11\" style=\"text-decoration:none\">@Team A Support</a>");
    }

    TEST(MessageNotifications, ModeOnlyControlsWhetherAnAlertIsAllowed) {
        EXPECT_TRUE(notify(NotificationMode::All, false));
        EXPECT_TRUE(notify(NotificationMode::All, true));
        EXPECT_FALSE(notify(NotificationMode::Mentions, false));
        EXPECT_TRUE(notify(NotificationMode::Mentions, true));
        EXPECT_FALSE(notify(NotificationMode::None, false));
        EXPECT_FALSE(notify(NotificationMode::None, true));
    }

    std::string repeated(std::string_view piece, std::size_t times) {
        std::string out;
        for (std::size_t i = 0; i < times; ++i) {
            out += piece;
        }
        return out;
    }

    std::string link(std::string_view url) {
        return "<a href=\"" + std::string(url) + "\">" + std::string(url) + "</a>";
    }

    std::string emoji(std::string_view graphic, std::string_view size = "20") {
        return "<img src=\"qrc:/emoji/svg/" + std::string(graphic) + ".svg\" width=\"" + std::string(size) +
               "\" height=\"" + std::string(size) + "\" align=\"middle\">";
    }

    bool only_our_markup(std::string_view html) {
        constexpr std::string_view open = "<a href=\"";
        constexpr std::string_view picture = "<img src=\"qrc:/emoji/svg/";
        while (!html.empty()) {
            const auto at = html.find_first_of("<>");
            if (at == std::string_view::npos)
                return true;
            html.remove_prefix(at);
            if (html.starts_with("<br>")) {
                html.remove_prefix(4);
            } else if (html.starts_with("</a>")) {
                html.remove_prefix(4);
            } else if (html.starts_with(picture)) {
                html.remove_prefix(picture.size());
                const auto end = html.find_first_of("\"<>");
                if (end == std::string_view::npos ||
                    !html.substr(end).starts_with("\" width=\"20\" height=\"20\" align=\"middle\">"))
                    return false;
                html.remove_prefix(html.find('>') + 1);
            } else if (html.starts_with(open)) {
                html.remove_prefix(open.size());
                const auto end = html.find_first_of("\"<>");
                if (end == std::string_view::npos || !html.substr(end).starts_with("\">"))
                    return false;
                html.remove_prefix(end + 2);
            } else {
                return false;
            }
        }
        return true;
    }

    TEST(MessageHtml, MarkupIsEscapedEverywhere) {
        EXPECT_EQ(to_html(""), "");
        EXPECT_EQ(to_html("plain"), "plain");
        EXPECT_EQ(to_html("<img src=x onerror=1>"), "&lt;img src=x onerror=1&gt;");
        EXPECT_EQ(to_html(R"j(<a href="javascript:alert(1)">x</a>)j"),
                  R"j(&lt;a href="javascript:alert(1)"&gt;x&lt;/a&gt;)j");
        EXPECT_EQ(to_html("&amp; & &lt;"), "&amp;amp; &amp; &amp;lt;");
        EXPECT_EQ(to_html(R"(say "hi" and 'bye')"), R"(say "hi" and 'bye')");
        EXPECT_EQ(to_html("1 < 2 > 0"), "1 &lt; 2 &gt; 0");
        EXPECT_EQ(to_html("<br><b>bold</b>"), "&lt;br&gt;&lt;b&gt;bold&lt;/b&gt;");
    }

    TEST(MessageHtml, OnlyHttpAndHttpsBecomeLinks) {
        EXPECT_EQ(to_html("https://a.b/c"), link("https://a.b/c"));
        EXPECT_EQ(to_html("see http://a.b now"), "see " + link("http://a.b") + " now");
        EXPECT_EQ(to_html("HTTPS://A.B/C"), link("HTTPS://A.B/C"));
        EXPECT_EQ(to_html("HtTp://a.b"), link("HtTp://a.b"));
        EXPECT_EQ(to_html("first\nhttps://a.b"), "first<br>" + link("https://a.b"));
        EXPECT_EQ(to_html("(https://a.b"), "(" + link("https://a.b"));
        EXPECT_EQ(to_html("https://пример.рф/путь"), link("https://пример.рф/путь"));
        for (const std::string_view text : {"javascript:alert(1)",
                                            "data:text/html,x",
                                            "file:///etc/passwd",
                                            "ftp://a.b/c",
                                            "mailto:a@b.c",
                                            "www.x.y",
                                            "http://",
                                            "https://",
                                            "https://.",
                                            "https://)",
                                            "http:/a.b",
                                            "https:a.b",
                                            "xhttps://a.b",
                                            "a,https://a.b",
                                            "[https://a.b",
                                            "javascript://https://a.b"}) {
            EXPECT_EQ(to_html(text), text) << text;
        }
        EXPECT_EQ(to_html("http:// x"), "http:// x");
        EXPECT_EQ(to_html("data:text/html,<b>"), "data:text/html,&lt;b&gt;");
    }

    TEST(MessageHtml, TrailingPunctuationAndUnmatchedBracketsStayOutside) {
        EXPECT_EQ(to_html("(see https://a.b/c)."), "(see " + link("https://a.b/c") + ").");
        EXPECT_EQ(to_html("https://en.wikipedia.org/wiki/A_(b)"), link("https://en.wikipedia.org/wiki/A_(b)"));
        EXPECT_EQ(to_html("(https://en.wikipedia.org/wiki/A_(b))"),
                  "(" + link("https://en.wikipedia.org/wiki/A_(b)") + ")");
        EXPECT_EQ(to_html("https://a.b/c, https://d.e/f!"), link("https://a.b/c") + ", " + link("https://d.e/f") + "!");
        EXPECT_EQ(to_html("https://a.b/c?!..."), link("https://a.b/c") + "?!...");
        EXPECT_EQ(to_html("https://a.b/c;:"), link("https://a.b/c") + ";:");
        EXPECT_EQ(to_html("x [ https://a.b/c]"), "x [ " + link("https://a.b/c") + "]");
        EXPECT_EQ(to_html("https://a.b/[c]"), link("https://a.b/[c]"));
        EXPECT_EQ(to_html("https://a.b/{c}}"), link("https://a.b/{c}") + "}");
        EXPECT_EQ(to_html("https://a.b/c)))"), link("https://a.b/c") + ")))");
        EXPECT_EQ(to_html("https://a.b/it's'"), R"(<a href="https://a.b/it%27s">https://a.b/it's</a>')");
        EXPECT_EQ(to_html("https://a.b/c.d"), link("https://a.b/c.d"));
        EXPECT_EQ(to_html("https://a.b/" + repeated(")", 20000)), link("https://a.b/") + repeated(")", 20000));
    }

    TEST(MessageHtml, ALinkEndsAtWhitespaceAndMarkupCharacters) {
        EXPECT_EQ(to_html("https://a.b/c<b>"), link("https://a.b/c") + "&lt;b&gt;");
        EXPECT_EQ(to_html("https://a.b/c>d"), link("https://a.b/c") + "&gt;d");
        EXPECT_EQ(to_html("https://a.b/c\"onmouseover=\"x"), link("https://a.b/c") + "\"onmouseover=\"x");
        EXPECT_EQ(to_html("https://a.b/c\nnext"), link("https://a.b/c") + "<br>next");
        EXPECT_EQ(to_html("https://a.b/c\td"), link("https://a.b/c") + "\td");
        EXPECT_EQ(to_html("https://a.b/c　d"), link("https://a.b/c") + "　d");
        EXPECT_EQ(to_html("https://a.b/c https://d.e"), link("https://a.b/c") + " " + link("https://d.e"));
        EXPECT_EQ(to_html("http://<"), "http://&lt;");
    }

    TEST(MessageHtml, AnHrefIsTheAddressItselfAndAnApostropheCannotEndIt) {
        EXPECT_EQ(to_html("https://a.b/?q=it's&x=1"),
                  R"(<a href="https://a.b/?q=it%27s&x=1">https://a.b/?q=it's&amp;x=1</a>)");
        EXPECT_EQ(to_html("https://a.b/?x=&amp;"), R"(<a href="https://a.b/?x=&amp">https://a.b/?x=&amp;amp</a>;)");
    }

    TEST(MessageHtml, NewlinesAndRunsOfSpacesSurvive) {
        EXPECT_EQ(to_html("a\nb"), "a<br>b");
        EXPECT_EQ(to_html("a\n\nb"), "a<br><br>b");
        EXPECT_EQ(to_html("a b c"), "a b c");
        EXPECT_EQ(to_html("a  b"), "a &nbsp;b");
        EXPECT_EQ(to_html("a   b"), "a &nbsp;&nbsp;b");
        EXPECT_EQ(to_html(" a"), "&nbsp;a");
        EXPECT_EQ(to_html("a\n  b"), "a<br>&nbsp;&nbsp;b");
        EXPECT_EQ(to_html("a \nb"), "a <br>b");
        EXPECT_EQ(to_html("привет  мир 😀"), "привет &nbsp;мир " + emoji("1f600"));
        EXPECT_EQ(to_html("https://a.b  x"), link("https://a.b") + " &nbsp;x");
    }

    TEST(MessageHtml, NothingTypedBecomesATagOrAnAttribute) {
        for (const std::string_view text : {"https://a.b/\"><img src=x onerror=1>",
                                            "https://a.b/'onclick='alert(1)",
                                            "https://a.b/<script>alert(1)</script>",
                                            "(https://a.b/\")",
                                            "https://a.b/&quot;onclick=&quot;x",
                                            "https://\"><b>",
                                            "<a href=\"https://a.b\">x</a>",
                                            "</a><br><a href=\"x\">",
                                            "https://a.b/\n<img>",
                                            "https://a.b/>\"<",
                                            "👍<img src=\"qrc:/emoji/svg/1f44d.svg\">👍",
                                            "x 👍\"><b>"}) {
            const auto html = to_html(text);
            EXPECT_TRUE(only_our_markup(html)) << html;
        }
        EXPECT_FALSE(only_our_markup("<img>"));
        EXPECT_FALSE(only_our_markup("<a href=\"x\" onclick=\"y\">"));
        EXPECT_FALSE(only_our_markup("1 > 0"));
    }

    TEST(MessageHtml, EmojiBecomeTwemojiPicturesByTheirLongestSequence) {
        EXPECT_EQ(to_html("hi 👍"), "hi " + emoji("1f44d"));
        // A skin tone, a family and a flag are one picture each, not their parts.
        EXPECT_EQ(to_html("a 👍🏽 b"), "a " + emoji("1f44d-1f3fd") + " b");
        EXPECT_EQ(to_html("a 👨‍👩‍👧."), "a " + emoji("1f468-200d-1f469-200d-1f467") + ".");
        EXPECT_EQ(to_html("x🇺🇦🇩🇪"), "x" + emoji("1f1fa-1f1e6") + emoji("1f1e9-1f1ea"));
        // Every status draws: a heart with or without its variation selector.
        EXPECT_EQ(to_html("a ❤ ❤️"), "a " + emoji("2764") + " " + emoji("2764"));
        // A keycap needs its mark; the bare digit or sign stays text.
        EXPECT_EQ(to_html("1 1️⃣ # #️⃣"), "1 " + emoji("31-20e3") + " # " + emoji("23-20e3"));
        // As in Twemoji, ©, ® and ™ stay text unless U+FE0F asks for the emoji.
        EXPECT_EQ(to_html("© ® ™ ©️"), "© ® ™ " + emoji("a9"));
        EXPECT_EQ(to_html("a <👍>"), "a &lt;" + emoji("1f44d") + "&gt;");
    }

    TEST(MessageHtml, ALinkKeepsItsEmojiAsTyped) {
        EXPECT_EQ(to_html("see https://a.b/👍 👍"), "see " + link("https://a.b/👍") + " " + emoji("1f44d"));
        EXPECT_EQ(to_html("👍 https://a.b"), emoji("1f44d") + " " + link("https://a.b"));
    }

    TEST(MessageHtml, AFewEmojiAloneAreLarge) {
        EXPECT_EQ(to_html("👍"), emoji("1f44d", "44"));
        EXPECT_EQ(to_html(" 👍 🎉\n"), "&nbsp;" + emoji("1f44d", "44") + " " + emoji("1f389", "44") + "<br>");
        EXPECT_EQ(to_html(repeated("👍🏽", 27)), repeated(emoji("1f44d-1f3fd", "44"), 27));
        EXPECT_EQ(to_html(repeated("👍", 28)), repeated(emoji("1f44d"), 28));
        EXPECT_EQ(to_html("👍 ok"), emoji("1f44d") + " ok");
        EXPECT_EQ(to_html("👍 https://a.b"), emoji("1f44d") + " " + link("https://a.b"));
        EXPECT_EQ(to_html("  "), "&nbsp;&nbsp;");
    }

    TEST(MessageEmoji, TheGraphicOfOneWholeEmoji) {
        EXPECT_EQ(emoji_graphic("👍"), "1f44d");
        EXPECT_EQ(emoji_graphic("👍🏽"), "1f44d-1f3fd");
        EXPECT_EQ(emoji_graphic("❤"), "2764");
        EXPECT_EQ(emoji_graphic("👍👍"), "");
        EXPECT_EQ(emoji_graphic("👍 "), "");
        EXPECT_EQ(emoji_graphic("x"), "");
        EXPECT_EQ(emoji_graphic(""), "");
    }

    TEST(MessageLength, CountsTheCodePointsTheApiKeeps) {
        EXPECT_EQ(length(""), 0u);
        EXPECT_EQ(length("   \n\t"), 0u);
        EXPECT_EQ(length("  привет \n"), 6u);
        EXPECT_EQ(length("😀"), 1u);
        EXPECT_EQ(length("a b"), 3u);
        EXPECT_EQ(remaining(""), 4000);
        EXPECT_EQ(remaining("  hi  "), 3998);
        EXPECT_EQ(remaining(repeated("ж", 4000)), 0);
        EXPECT_EQ(remaining("  " + repeated("😀", 4001) + "\n"), -1);
    }

    TEST(MessageLength, SendableWithinTheLimitsAndNeverEmpty) {
        EXPECT_TRUE(sendable("hi", 0));
        EXPECT_FALSE(sendable("", 0));
        EXPECT_FALSE(sendable(" \n\t", 0));
        EXPECT_TRUE(sendable("", 1));
        EXPECT_TRUE(sendable("  ", 10));
        EXPECT_FALSE(sendable("hi", 11));
        EXPECT_FALSE(sendable("", 11));
        EXPECT_TRUE(sendable(repeated("a", 4000), 0));
        EXPECT_FALSE(sendable(repeated("a", 4001), 0));
        EXPECT_TRUE(sendable(repeated("😀", 4000), 0));
        EXPECT_FALSE(sendable(repeated("😀", 4001), 0));
        EXPECT_TRUE(sendable(" " + repeated("ж", 4000) + " \n", 0));
        EXPECT_FALSE(sendable(repeated("a", 4001), 10));
    }

    TEST(MessageLinkHost, TheHostOfAnHttpLink) {
        EXPECT_EQ(link_host("https://example.com/x"), "example.com");
        EXPECT_EQ(link_host("http://example.com"), "example.com");
        EXPECT_EQ(link_host("https://example.com@evil.test/x"), "evil.test");
        EXPECT_EQ(link_host("https://example.com:443@evil.test/x"), "evil.test");
        EXPECT_EQ(link_host("https://a@b@evil.test"), "evil.test");
        EXPECT_EQ(link_host("https://user:pass@example.com:8443/x"), "example.com");
        EXPECT_EQ(link_host("https://example.com:"), "example.com");
        EXPECT_EQ(link_host("HTTPS://EXAMPLE.COM:443/Path"), "example.com");
        EXPECT_EQ(link_host("https://Sub.Example.co.uk."), "sub.example.co.uk.");
        EXPECT_EQ(link_host("https://example.com?x=@evil.test"), "example.com");
        EXPECT_EQ(link_host("https://example.com#@evil.test"), "example.com");
        EXPECT_EQ(link_host("https://example.com/@evil.test"), "example.com");
        EXPECT_EQ(link_host("https://пример.рф/x"), "пример.рф");
        EXPECT_EQ(link_host("http://127.0.0.1:9003/"), "127.0.0.1");
        EXPECT_EQ(link_host("http://[::1]:8080/x"), "[::1]");
        EXPECT_EQ(link_host("http://[2001:DB8::1]/"), "[2001:db8::1]");
        EXPECT_EQ(link_host("http://user@[::ffff:1.2.3.4]"), "[::ffff:1.2.3.4]");
    }

    TEST(MessageLinkHost, NothingElseNamesAHost) {
        for (const std::string_view url : {"",
                                           "example.com",
                                           "www.example.com",
                                           "ftp://example.com",
                                           "javascript:alert(1)",
                                           "mailto:a@b.c",
                                           "file:///etc/passwd",
                                           "data:text/html,x",
                                           "//example.com",
                                           " https://example.com",
                                           "https://",
                                           "https:///x",
                                           "https://:80",
                                           "https://user@",
                                           "https://example.com:80a",
                                           "https://example.com:80:81",
                                           "https://exa mple.com",
                                           "https://evil.test\\@example.com",
                                           "https://example.com\\.evil.test",
                                           "https://example.com%2f.evil.test",
                                           "https://example.com<x>",
                                           "http://[::1",
                                           "http://[]",
                                           "http://[::1]x",
                                           "http://[::g]",
                                           "http://[::1%25eth0]"}) {
            EXPECT_EQ(link_host(url), std::nullopt) << url;
        }
    }

} // namespace
