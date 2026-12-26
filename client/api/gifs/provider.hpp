#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace driscord::gifs {

    // One file of a found GIF; its sides are 0 when the provider omits them.
    struct Media {
        std::string url;
        int width = 0;
        int height = 0;

        bool operator==(const Media&) const = default;
    };

    // A found GIF: a still for its tile, a small clip to play there, and the
    // clip a message shares, all loaded straight from the provider.
    struct Found {
        std::string id;
        std::string title;
        Media still;
        Media motion;
        Media shared;

        bool operator==(const Found&) const = default;
    };

    struct Page {
        std::vector<Found> found;
        bool more = false;
    };

    // Why a search got no page. The providers do not document their errors,
    // so anything but a recognisable rate limit counts as the provider being
    // unavailable (no connection, a timeout, a 5xx, a refused key, a reply we
    // cannot read).
    enum class Fault
    {
        Unavailable,
        Limited,
    };

    struct Failure {
        Fault fault = Fault::Unavailable;
        std::string reason;
    };

    // The failure of an HTTP exchange; status 0 when no reply came.
    [[nodiscard]] Failure http_failure(int status, std::string reason);

    // A GIF search engine: it spells a search as a relative backend API path
    // and reads the reply. Media still loads straight from the provider's CDN.
    class Provider {
    public:
        virtual ~Provider() = default;

        [[nodiscard]] virtual std::string search_url(std::string_view query, int page) const = 0;
        [[nodiscard]] virtual std::expected<Page, Failure> read(std::string_view body) const = 0;
    };

    // KLIPY GIF search proxied through the Driscord API (/users/me/gifs/search).
    // The locale is an ISO 3166 alpha-2 country code, empty when unknown.
    class Klipy final : public Provider {
    public:
        explicit Klipy(std::string locale = {});

        [[nodiscard]] std::string search_url(std::string_view query, int page) const override;
        [[nodiscard]] std::expected<Page, Failure> read(std::string_view body) const override;

    private:
        std::string locale_;
    };

    enum class LinkedKind
    {
        Movie,
        Picture,
    };

    // A message that is only a link to a provider's GIF, shown in place. The
    // URL it plays is the provider's, unaltered; a fragment of ours, items
    // joined by `&`, adds `<width>x<height>` to keep its frame stable before
    // the media loads and `still=<image>` for a small picture of it (a file
    // name beside the clip, or a URL of the provider elsewhere). The server
    // cuts a reply's excerpt at 200 characters, so the link stays short.
    struct Linked {
        std::string url;
        LinkedKind kind = LinkedKind::Movie;
        int width = 0;
        int height = 0;
        // The still's full URL, or empty.
        std::string still;

        bool operator==(const Linked&) const = default;
    };

    [[nodiscard]] std::optional<Linked> linked(std::string_view text);

    // The message text that shares a found GIF.
    [[nodiscard]] std::string link_text(const Found& found);

} // namespace driscord::gifs
