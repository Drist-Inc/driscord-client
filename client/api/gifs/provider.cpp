#include "api/gifs/provider.hpp"

#include "config.hpp"
#include "utils/url.hpp"

#include <rfl/json/read.hpp>

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace driscord::gifs {

    // KLIPY's reply, in the part we read; reflect-cpp needs types with linkage.
    namespace klipy_wire {

        struct KlipyFile {
            std::string url;
            std::optional<int> width;
            std::optional<int> height;
        };

        struct KlipySize {
            std::optional<KlipyFile> jpg;
            std::optional<KlipyFile> mp4;
        };

        struct KlipyFiles {
            std::optional<KlipySize> hd;
            std::optional<KlipySize> md;
            std::optional<KlipySize> sm;
            std::optional<KlipySize> xs;
        };

        struct KlipyItem {
            std::string slug;
            std::optional<std::string> title;
            std::optional<KlipyFiles> file;
        };

        struct KlipyPage {
            std::vector<KlipyItem> data;
            std::optional<bool> has_next;
        };

        struct KlipyReply {
            bool result = false;
            std::optional<KlipyPage> data;
        };

    } // namespace klipy_wire

    namespace {

        using namespace klipy_wire;

        Media media(const std::optional<KlipyFile>& file) {
            if (!file || file->url.empty())
                return {};
            return {.url = file->url, .width = file->width.value_or(0), .height = file->height.value_or(0)};
        }

        // The first size, in the order given, that has the format.
        template<class Pick>
        Media first(std::initializer_list<const std::optional<KlipySize>*> sizes, Pick pick) {
            for (const auto* size : sizes) {
                if (!*size)
                    continue;
                if (auto found = media(pick(**size)); !found.url.empty())
                    return found;
            }
            return {};
        }

        std::optional<int> side(std::string_view digits) {
            int value = 0;
            const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
            if (error != std::errc{} || end != digits.data() + digits.size() || value < 1 ||
                value > gif_config::kLinkedMaxSide)
                return std::nullopt;
            return value;
        }

        char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

        // An error reply that speaks of a limit or of too many requests.
        bool mentions_limit(std::string_view body) {
            std::string text(body.substr(0, 4096));
            std::ranges::transform(text, text.begin(), lower);
            return text.find("limit") != std::string::npos || text.find("too many") != std::string::npos;
        }

        bool ends_with(std::string_view text, std::string_view suffix) {
            return text.size() >= suffix.size() &&
                   std::ranges::equal(text.substr(text.size() - suffix.size()), suffix, [](char a, char b) {
                       return (a >= 'A' && a <= 'Z' ? a - 'A' + 'a' : a) == b;
                   });
        }

    } // namespace

    Failure http_failure(int status, std::string reason) {
        constexpr int kTooManyRequests = 429;
        const bool limited = status == kTooManyRequests || (status >= 400 && status < 500 && mentions_limit(reason));
        return {.fault = limited ? Fault::Limited : Fault::Unavailable,
                .reason = status > 0 ? "HTTP " + std::to_string(status) + ": " + reason : std::move(reason)};
    }

    Klipy::Klipy(std::string locale)
        : locale_(std::move(locale)) {}

    std::string Klipy::search_url(std::string_view query, int page) const {
        std::string url = "/users/me/gifs/search?q=" + utils::percent_encoded(query) + "&page=" + std::to_string(page);
        if (!locale_.empty())
            url += "&locale=" + utils::percent_encoded(locale_);
        return url;
    }

    std::expected<Page, Failure> Klipy::read(std::string_view body) const {
        const auto reply = rfl::json::read<KlipyReply>(body);
        if (!reply)
            return std::unexpected(Failure{Fault::Unavailable, "unreadable reply: " + reply.error().what()});
        if (!reply->result || !reply->data)
            return std::unexpected(
                Failure{mentions_limit(body) ? Fault::Limited : Fault::Unavailable, "the search was refused"});
        Page page{.found = {}, .more = reply->data->has_next.value_or(false)};
        for (const auto& item : reply->data->data) {
            if (!item.file)
                continue;
            const auto& files = *item.file;
            Found found{
                .id = item.slug,
                .title = item.title.value_or(std::string()),
                .still = first({&files.sm, &files.xs, &files.md}, [](const KlipySize& size) { return size.jpg; }),
                .motion = first({&files.sm, &files.xs, &files.md}, [](const KlipySize& size) { return size.mp4; }),
                .shared = first({&files.md, &files.hd, &files.sm}, [](const KlipySize& size) { return size.mp4; }),
            };
            // Nothing to play or share: the tile would stay blank.
            if (found.motion.url.empty() || found.shared.url.empty())
                continue;
            page.found.push_back(std::move(found));
        }
        return page;
    }

    namespace {

        constexpr std::string_view kScheme = "https://";
        constexpr std::string_view kStill = "still=";

        // The path of a URL on one of the provider's media hosts, without its query.
        std::optional<std::string_view> provider_path(std::string_view url) {
            if (!url.starts_with(kScheme))
                return std::nullopt;
            const auto rest = url.substr(kScheme.size());
            const auto slash = rest.find('/');
            if (slash == std::string_view::npos ||
                std::ranges::find(gif_config::kLinkedHosts, rest.substr(0, slash)) == gif_config::kLinkedHosts.end())
                return std::nullopt;
            return rest.substr(slash, rest.find('?', slash) - slash);
        }

        bool picture(std::string_view path) {
            return ends_with(path, ".jpg") || ends_with(path, ".jpeg") || ends_with(path, ".png") ||
                   ends_with(path, ".webp") || ends_with(path, ".gif");
        }

        // The folder of a URL, with its last slash.
        std::string_view folder(std::string_view url) { return url.substr(0, url.rfind('/') + 1); }

        // A still beside the clip is named alone; one elsewhere needs its URL.
        std::optional<std::string> still_url(std::string_view clip, std::string_view still) {
            if (still.starts_with(kScheme)) {
                const auto path = provider_path(still);
                return path && picture(*path) ? std::optional(std::string(still)) : std::nullopt;
            }
            if (still.empty() || still.find_first_of("/?#&") != std::string_view::npos || still.starts_with('.') ||
                !picture(still))
                return std::nullopt;
            return std::string(folder(clip)) + std::string(still);
        }

    } // namespace

    std::optional<Linked> linked(std::string_view text) {
        constexpr std::string_view kBlank = " \t\r\n";
        const auto begin = text.find_first_not_of(kBlank);
        if (begin == std::string_view::npos)
            return std::nullopt;
        text = text.substr(begin, text.find_last_not_of(kBlank) - begin + 1);
        if (text.find_first_of(kBlank) != std::string_view::npos)
            return std::nullopt;

        Linked linked;
        const auto hash = text.find('#');
        const auto url = text.substr(0, hash);
        const auto path = provider_path(url);
        if (!path)
            return std::nullopt;
        if (ends_with(*path, ".mp4"))
            linked.kind = LinkedKind::Movie;
        else if (ends_with(*path, ".gif") || ends_with(*path, ".webp"))
            linked.kind = LinkedKind::Picture;
        else
            return std::nullopt;
        linked.url = std::string(url);
        if (hash == std::string_view::npos)
            return linked;

        auto items = text.substr(hash + 1);
        while (true) {
            const auto amp = items.find('&');
            const auto item = items.substr(0, amp);
            if (item.starts_with(kStill)) {
                auto still = still_url(url, item.substr(kStill.size()));
                if (!still || !linked.still.empty())
                    return std::nullopt;
                linked.still = std::move(*still);
            } else {
                const auto cross = item.find('x');
                const auto width = cross == std::string_view::npos ? std::nullopt : side(item.substr(0, cross));
                const auto height = cross == std::string_view::npos ? std::nullopt : side(item.substr(cross + 1));
                if (!width || !height || linked.width > 0)
                    return std::nullopt;
                linked.width = *width;
                linked.height = *height;
            }
            if (amp == std::string_view::npos)
                return linked;
            items = items.substr(amp + 1);
        }
    }

    std::string link_text(const Found& found) {
        std::vector<std::string> items;
        if (found.shared.width > 0 && found.shared.height > 0)
            items.push_back(std::to_string(found.shared.width) + "x" + std::to_string(found.shared.height));
        if (const auto& still = found.still.url; provider_path(still) && picture(*provider_path(still)))
            items.push_back(std::string(kStill) +
                            (folder(still) == folder(found.shared.url) ? still.substr(folder(still).size()) : still));
        std::string text = found.shared.url;
        for (std::size_t at = 0; at < items.size(); ++at) text += (at == 0 ? "#" : "&") + items[at];
        return text;
    }

} // namespace driscord::gifs
