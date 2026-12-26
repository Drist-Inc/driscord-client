#pragma once

#include "api/gifs/provider.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace driscord::gifs {

    // The GIF panel's search. The provider limits requests, so a query is
    // asked only when submitted, and the query already shown is not asked
    // again; scrolling asks for the next page. An empty query returns to the
    // saved GIFs without asking. A newer query or page makes an older answer
    // stale. Fetches answer asynchronously through fetched().
    class Search {
    public:
        enum class State
        {
            Empty,
            Loading,
            Shown,
            LoadingMore,
            // The provider's rate limit was reached, or it could not answer.
            // GIFs already found stay; the failed page is asked again by
            // scrolling, a first page by submitting the query again.
            Limited,
            Unavailable,
        };

        using Fetch = std::function<void(std::uint64_t request, std::string url)>;

        Search(std::unique_ptr<Provider> provider, Fetch fetch, std::function<void()> changed);

        void find(std::string query);
        void more();
        void fetched(std::uint64_t request, std::expected<std::string, Failure> body);
        void end();

        [[nodiscard]] State state() const noexcept;
        [[nodiscard]] const std::string& query() const noexcept;
        [[nodiscard]] const std::vector<Found>& found() const noexcept;
        [[nodiscard]] bool more_available() const noexcept;

    private:
        void ask(int page);
        [[nodiscard]] static State failed(Fault fault);
        [[nodiscard]] bool failed_first() const noexcept;

        const std::unique_ptr<Provider> provider_;
        const Fetch fetch_;
        const std::function<void()> changed_;

        State state_ = State::Empty;
        std::string query_;
        std::vector<Found> found_;
        int page_ = 0;
        bool more_ = false;
        bool ended_ = false;
        std::uint64_t request_ = 0;
    };

} // namespace driscord::gifs
