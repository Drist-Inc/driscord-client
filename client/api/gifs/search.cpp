#include "api/gifs/search.hpp"

#include "utils/log.hpp"

#include <utility>

namespace driscord::gifs {

    namespace {

        std::string trimmed(std::string text) {
            constexpr std::string_view kBlank = " \t\r\n";
            const auto begin = text.find_first_not_of(kBlank);
            if (begin == std::string::npos)
                return {};
            return text.substr(begin, text.find_last_not_of(kBlank) - begin + 1);
        }

    } // namespace

    Search::Search(std::unique_ptr<Provider> provider, Fetch fetch, std::function<void()> changed)
        : provider_(std::move(provider))
        , fetch_(std::move(fetch))
        , changed_(std::move(changed)) {}

    void Search::find(std::string query) {
        if (ended_)
            return;
        query = trimmed(std::move(query));
        if (query == query_ && !failed_first())
            return;
        query_ = std::move(query);
        found_.clear();
        page_ = 0;
        more_ = false;
        if (!query_.empty())
            return ask(1);
        // An answer in flight belongs to the old query.
        ++request_;
        state_ = State::Empty;
        changed_();
    }

    void Search::more() {
        if (!ended_ && more_available() && state_ != State::LoadingMore)
            ask(page_ + 1);
    }

    void Search::ask(int page) {
        state_ = page == 1 ? State::Loading : State::LoadingMore;
        const auto request = ++request_;
        changed_();
        if (ended_ || request != request_)
            return;
        fetch_(request, provider_->search_url(query_, page));
    }

    void Search::fetched(std::uint64_t request, std::expected<std::string, Failure> body) {
        if (ended_ || request != request_)
            return;
        switch (state_) {
            case State::Loading:
            case State::LoadingMore:
                break;
            case State::Empty:
            case State::Shown:
            case State::Limited:
            case State::Unavailable:
                return;
        }
        auto page = body ? provider_->read(*body) : std::expected<Page, Failure>(std::unexpected(body.error()));
        if (!page) {
            LOG_WARNING() << "GIF search failed: " << page.error().reason;
            state_ = failed(page.error().fault);
            changed_();
            return;
        }
        ++page_;
        more_ = page->more && !page->found.empty();
        for (auto& found : page->found) found_.push_back(std::move(found));
        state_ = State::Shown;
        changed_();
    }

    void Search::end() {
        if (ended_)
            return;
        ended_ = true;
        ++request_;
        state_ = State::Empty;
        query_.clear();
        found_.clear();
        page_ = 0;
        more_ = false;
    }

    Search::State Search::failed(Fault fault) {
        switch (fault) {
            case Fault::Limited:
                return State::Limited;
            case Fault::Unavailable:
                return State::Unavailable;
        }
        LOG_ERROR() << "GIF search: unknown fault " << static_cast<int>(fault);
        return State::Unavailable;
    }

    bool Search::failed_first() const noexcept {
        return (state_ == State::Limited || state_ == State::Unavailable) && found_.empty();
    }

    Search::State Search::state() const noexcept { return state_; }

    const std::string& Search::query() const noexcept { return query_; }

    const std::vector<Found>& Search::found() const noexcept { return found_; }

    bool Search::more_available() const noexcept {
        switch (state_) {
            case State::Shown:
                return more_;
            case State::LoadingMore:
                return true;
            // A later page that failed is asked again by scrolling.
            case State::Limited:
            case State::Unavailable:
                return !found_.empty();
            case State::Empty:
            case State::Loading:
                return false;
        }
        LOG_ERROR() << "GIF search: unknown state " << static_cast<int>(state_);
        return false;
    }

} // namespace driscord::gifs
