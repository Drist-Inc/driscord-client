#include "api/messages/text.hpp"

#include "api/messages/emoji_table.hpp"
#include "api/text.hpp"
#include "utils/log.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <unordered_map>
#include <utility>

namespace driscord::messages {

    namespace {

        constexpr std::string_view kTrailing = ".,;:!?'\"";
        constexpr std::string_view kOpeners = "([{";
        constexpr std::string_view kClosers = ")]}";
        constexpr std::size_t kJumboMost = 27;
        constexpr std::string_view kEmojiSize = "20";
        constexpr std::string_view kJumboSize = "44";

        using emoji_table::Entry;

        char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

        std::size_t scheme_size(std::string_view text) {
            for (const std::string_view scheme : {"https://", "http://"}) {
                if (text.size() >= scheme.size() &&
                    std::ranges::equal(text.substr(0, scheme.size()), scheme, {}, lower))
                    return scheme.size();
            }
            return 0;
        }

        std::size_t link_size(std::string_view text) {
            const std::size_t scheme = scheme_size(text);
            if (scheme == 0)
                return 0;
            std::size_t end = scheme;
            std::array<std::ptrdiff_t, 3> unmatched{};
            while (end < text.size()) {
                const auto c = api::detail::decode(text, end);
                if (api::detail::white_space(c.value) || c.value == '<' || c.value == '>' || c.value == '"')
                    break;
                if (const auto kind = kClosers.find(text[end]); kind != std::string_view::npos)
                    ++unmatched[kind];
                if (const auto kind = kOpeners.find(text[end]); kind != std::string_view::npos)
                    --unmatched[kind];
                end += c.bytes;
            }
            while (end > scheme) {
                const char last = text[end - 1];
                if (kTrailing.find(last) == std::string_view::npos) {
                    const auto kind = kClosers.find(last);
                    if (kind == std::string_view::npos || unmatched[kind] <= 0)
                        break;
                    --unmatched[kind];
                }
                --end;
            }
            return end > scheme ? end : 0;
        }

        void escape(std::string& html, std::string_view text) {
            for (const char c : text) {
                if (c == '&')
                    html += "&amp;";
                else if (c == '<')
                    html += "&lt;";
                else if (c == '>')
                    html += "&gt;";
                else
                    html += c;
            }
        }

        void target(std::string& html, std::string_view link) {
            for (const char c : link) {
                if (c == '\'')
                    html += "%27";
                else
                    html += c;
            }
        }

        const Entry* emoji_at(std::string_view text) {
            if (text.empty())
                return nullptr;
            const auto lead = static_cast<unsigned char>(text[0]);
            if (lead < 0x80 && lead != '#' && lead != '*' && (lead < '0' || lead > '9'))
                return nullptr;
            const auto head = text.substr(0, api::detail::decode(text, 0).bytes);
            const auto [from, to] =
                std::ranges::equal_range(emoji_table::kEntries, head, {}, [size = head.size()](const Entry& entry) {
                    return entry.text.substr(0, size);
                });
            const Entry* longest = nullptr;
            for (auto entry = from; entry != to; ++entry) {
                if (text.starts_with(entry->text) && (longest == nullptr || entry->text.size() > longest->text.size()))
                    longest = &*entry;
            }
            return longest;
        }

        bool jumbo(std::string_view text) {
            std::size_t count = 0;
            for (std::size_t at = 0; at < text.size();) {
                const auto c = api::detail::decode(text, at);
                if (api::detail::white_space(c.value)) {
                    at += c.bytes;
                    continue;
                }
                const auto* emoji = emoji_at(text.substr(at));
                if (emoji == nullptr || ++count > kJumboMost)
                    return false;
                at += emoji->text.size();
            }
            return count > 0;
        }

        void picture(std::string& html, const Entry& emoji, std::string_view size) {
            html += "<img src=\"qrc:/emoji/svg/";
            html += emoji.graphic;
            html += ".svg\" width=\"";
            html += size;
            html += "\" height=\"";
            html += size;
            html += "\" align=\"middle\">";
        }

        bool digit(char c) { return c >= '0' && c <= '9'; }

        bool labelled(char c) {
            return static_cast<unsigned char>(c) >= 0x80 || (c >= 'a' && c <= 'z') || digit(c) || c == '-' ||
                   c == '.' || c == '_';
        }

        bool address(char c) { return (c >= 'a' && c <= 'f') || digit(c) || c == ':' || c == '.'; }

        bool mention_boundary(char32_t c) { return api::detail::white_space(c) || c == '(' || c == '[' || c == '{'; }

        struct Mention {
            const handlers::User* user = nullptr;
            const handlers::ServerRole* role = nullptr;
            std::size_t size = 0;
        };

        bool mention_end(std::string_view text, std::size_t end) {
            return end == text.size() || api::detail::white_space(api::detail::decode(text, end).value) ||
                   std::string_view(".,;:!?)]}").find(text[end]) != std::string_view::npos;
        }

        std::string_view mention_name(const handlers::ServerRole& role) {
            return role.name == "@everyone" ? std::string_view("everyone") : std::string_view(role.name);
        }

        Mention mention_at(std::string_view text,
                           std::span<const handlers::User> users,
                           std::span<const handlers::ServerRole> roles) {
            if (text.starts_with("<@&")) {
                const auto end = text.find('>', 3);
                if (end == std::string_view::npos)
                    return {};
                const auto id = text.substr(3, end - 3);
                for (const auto& role : roles)
                    if (role.id.value > 0 && id == std::to_string(role.id.value))
                        return {.role = &role, .size = end + 1};
                return {};
            }
            if (!text.starts_with('@'))
                return {};
            text.remove_prefix(1);
            if (text.empty())
                return {};
            const char firstChar = text[0];
            Mention longest;
            for (const auto& user : users) {
                if (!user.id || user.username.value.empty() || user.username.value[0] != firstChar ||
                    !text.starts_with(user.username.value))
                    continue;
                const auto end = user.username.value.size();
                if (!mention_end(text, end))
                    continue;
                if (end + 1 > longest.size)
                    longest = {.user = &user, .size = end + 1};
            }
            for (const auto& role : roles) {
                if (role.id.value <= 0 || role.name.empty())
                    continue;
                const auto name = mention_name(role);
                if (name.empty() || name[0] != firstChar || name.size() + 1 <= longest.size ||
                    !text.starts_with(name) || !mention_end(text, name.size()))
                    continue;
                const bool duplicate = std::ranges::any_of(roles, [&role](const auto& other) {
                    return other.id != role.id && other.name == role.name;
                });
                if (!duplicate)
                    longest = {.role = &role, .size = name.size() + 1};
            }
            return longest;
        }

        std::string_view role_label(const handlers::ServerRole& role) {
            return role.name.starts_with('@') ? std::string_view(role.name).substr(1) : std::string_view(role.name);
        }

    } // namespace

    std::optional<std::size_t> mention_start(std::string_view text) {
        std::optional<std::size_t> start;
        bool boundary = true;
        for (std::size_t at = 0; at < text.size();) {
            const auto c = api::detail::decode(text, at);
            if (c.value == '@' && boundary)
                start = at;
            if (c.value == '\n')
                start.reset();
            boundary = mention_boundary(c.value);
            at += c.bytes;
        }
        if (start && api::length(text.substr(*start + 1)) >
                         std::max(handlers::limits::kUsername.max_length, handlers::limits::kName.max_length))
            start.reset();
        return start;
    }

    bool notify(NotificationMode mode, bool mentioned) {
        switch (mode) {
            case NotificationMode::All:
                return true;
            case NotificationMode::Mentions:
                return mentioned;
            case NotificationMode::None:
                return false;
        }
        LOG_ERROR() << "[messages] an unknown notification mode" << static_cast<int>(mode);
        return false;
    }

    bool mentioned(std::string_view text,
                   handlers::UserId self,
                   std::span<const handlers::User> users,
                   std::span<const handlers::ServerRole> roles,
                   std::span<const handlers::RoleId> self_roles) {
        bool link_may_start = true;
        bool mention_may_start = true;
        for (std::size_t at = 0; at < text.size();) {
            if (link_may_start) {
                if (const auto size = link_size(text.substr(at))) {
                    at += size;
                    link_may_start = false;
                    mention_may_start = false;
                    continue;
                }
            }
            if (mention_may_start) {
                const auto mention = mention_at(text.substr(at), users, roles);
                if (mention.size > 0) {
                    if ((mention.user && mention.user->id == self) ||
                        (mention.role && (mention.role->is_everyone ||
                                          std::ranges::find(self_roles, mention.role->id) != self_roles.end())))
                        return true;
                    at += mention.size;
                    link_may_start = false;
                    mention_may_start = false;
                    continue;
                }
            }
            const auto c = api::detail::decode(text, at);
            link_may_start = api::detail::white_space(c.value) || c.value == '(';
            mention_may_start = mention_boundary(c.value);
            at += c.bytes;
        }
        return false;
    }

    std::string to_plain(std::string_view text, std::span<const handlers::ServerRole> roles) {
        std::string plain;
        plain.reserve(text.size());
        bool link_may_start = true;
        bool mention_may_start = true;
        for (std::size_t at = 0; at < text.size();) {
            if (link_may_start) {
                if (const auto size = link_size(text.substr(at))) {
                    plain.append(text.substr(at, size));
                    at += size;
                    link_may_start = false;
                    mention_may_start = false;
                    continue;
                }
            }
            if (mention_may_start && text.substr(at).starts_with("<@&")) {
                if (const auto mention = mention_at(text.substr(at), {}, roles); mention.role) {
                    plain += '@';
                    plain.append(role_label(*mention.role));
                    at += mention.size;
                    link_may_start = false;
                    mention_may_start = false;
                    continue;
                }
            }
            const auto c = api::detail::decode(text, at);
            plain.append(text.substr(at, c.bytes));
            link_may_start = api::detail::white_space(c.value) || c.value == '(';
            mention_may_start = mention_boundary(c.value);
            at += c.bytes;
        }
        return plain;
    }

    static std::string render_html(std::string_view text, const auto& match) {
        std::string html;
        html.reserve(text.size() + (text.find('@') == std::string_view::npos ? text.size() / 4 : 56));
        bool link_may_start = true;
        bool mention_may_start = true;
        bool space_is_hard = true;
        const auto size = jumbo(text) ? kJumboSize : kEmojiSize;
        for (std::size_t at = 0; at < text.size();) {
            if (link_may_start) {
                if (const std::size_t size = link_size(text.substr(at))) {
                    html += "<a href=\"";
                    target(html, text.substr(at, size));
                    html += "\">";
                    escape(html, text.substr(at, size));
                    html += "</a>";
                    at += size;
                    link_may_start = false;
                    mention_may_start = false;
                    space_is_hard = false;
                    continue;
                }
            }
            if (mention_may_start) {
                if (const auto mention = match(text.substr(at)); mention.size > 0) {
                    if (mention.user) {
                        html += "<a href=\"user:";
                        html += std::to_string(mention.user->id->value);
                        html += "\" style=\"text-decoration:none\">";
                        escape(html, text.substr(at, mention.size));
                    } else {
                        html += "<a href=\"role:";
                        html += std::to_string(mention.role->id.value);
                        html += "\" style=\"text-decoration:none\">@";
                        escape(html, role_label(*mention.role));
                    }
                    html += "</a>";
                    at += mention.size;
                    link_may_start = false;
                    mention_may_start = false;
                    space_is_hard = false;
                    continue;
                }
            }
            if (const auto* emoji = emoji_at(text.substr(at))) {
                picture(html, *emoji, size);
                at += emoji->text.size();
                link_may_start = false;
                mention_may_start = false;
                space_is_hard = false;
                continue;
            }
            const auto c = api::detail::decode(text, at);
            if (c.value == '\n')
                html += "<br>";
            else if (c.value == ' ')
                html += space_is_hard ? "&nbsp;" : " ";
            else
                escape(html, text.substr(at, c.bytes));
            link_may_start = api::detail::white_space(c.value) || c.value == '(';
            mention_may_start = mention_boundary(c.value);
            space_is_hard = c.value == '\n' || c.value == ' ';
            at += c.bytes;
        }
        return html;
    }

    std::string
    to_html(std::string_view text, std::span<const handlers::User> users, std::span<const handlers::ServerRole> roles) {
        return render_html(text, [&](std::string_view rest) { return mention_at(rest, users, roles); });
    }

    HtmlMentions::HtmlMentions(std::span<const handlers::User> users, std::span<const handlers::ServerRole> roles)
        : roles_(roles) {
        names_.reserve(users.size() + roles.size());
        for (const auto& user : users)
            if (user.id && !user.username.value.empty())
                names_.push_back({.name = user.username.value, .user = &user});

        std::unordered_map<std::string_view, handlers::RoleId> unique;
        for (const auto& role : roles) {
            const auto [it, inserted] = unique.try_emplace(role.name, role.id);
            if (!inserted && it->second != role.id)
                it->second = {};
        }
        for (const auto& role : roles)
            if (role.id.value > 0 && !role.name.empty() && unique.at(role.name) == role.id)
                names_.push_back({.name = mention_name(role), .role = &role});

        // Equal names keep the first user ahead of roles, as in mention_at.
        std::ranges::stable_sort(names_, {}, &Entry::name);
        for (const auto& entry : names_) longest_ = std::max(longest_, entry.name.size());
    }

    std::string HtmlMentions::to_html(std::string_view text) const {
        return render_html(text, [this](std::string_view rest) -> Mention {
            if (!rest.starts_with('@'))
                return mention_at(rest, {}, roles_);
            rest.remove_prefix(1);
            // Names can contain spaces and punctuation. Try the longest valid boundary first.
            for (auto end = std::min(longest_, rest.size()); end > 0; --end) {
                if (!mention_end(rest, end))
                    continue;
                const auto name = rest.substr(0, end);
                const auto it = std::ranges::lower_bound(names_, name, {}, &Entry::name);
                if (it != names_.end() && it->name == name)
                    return {.user = it->user, .role = it->role, .size = end + 1};
            }
            return {};
        });
    }

    std::string_view emoji_graphic(std::string_view emoji) {
        const auto found = std::ranges::lower_bound(emoji_table::kEntries, emoji, {}, &Entry::text);
        return found != emoji_table::kEntries.end() && found->text == emoji ? found->graphic : std::string_view();
    }

    std::size_t length(std::string_view text) { return api::length(api::trimmed(text)); }

    long long remaining(std::string_view text) {
        return static_cast<long long>(handlers::limits::kMessageContent.max_length) -
               static_cast<long long>(length(text));
    }

    bool sendable(std::string_view text, std::size_t attachments) {
        const std::size_t size = length(text);
        return size <= handlers::limits::kMessageContent.max_length &&
               attachments <= handlers::limits::kMessageCreateAttachmentIds.max_items && (size > 0 || attachments > 0);
    }

    std::optional<std::string> link_host(std::string_view url) {
        const std::size_t scheme = scheme_size(url);
        if (scheme == 0)
            return std::nullopt;
        std::string_view host = url.substr(scheme, url.find_first_of("/?#", scheme) - scheme);
        if (host.find('\\') != std::string_view::npos)
            return std::nullopt;
        if (const auto at = host.rfind('@'); at != std::string_view::npos)
            host.remove_prefix(at + 1);
        const bool literal = host.starts_with('[');
        std::string_view port;
        if (const auto end = literal ? host.find(']') : host.find(':'); end != std::string_view::npos) {
            const std::size_t size = literal ? end + 1 : end;
            port = host.substr(size);
            host = host.substr(0, size);
        } else if (literal) {
            return std::nullopt;
        }
        if (!port.empty() && (port.front() != ':' || !std::ranges::all_of(port.substr(1), digit)))
            return std::nullopt;
        std::string name;
        std::ranges::transform(host, std::back_inserter(name), lower);
        const bool valid =
            literal ? name.size() > 2 && std::ranges::all_of(std::string_view(name).substr(1, name.size() - 2), address)
                    : !name.empty() && std::ranges::all_of(name, labelled);
        return valid ? std::optional(std::move(name)) : std::nullopt;
    }

} // namespace driscord::messages
