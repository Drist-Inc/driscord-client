#pragma once

#include "api/gen/operations.hpp"
#include "api/retry.hpp"
#include <expected>

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace driscord::messages {

    enum class History
    {
        Idle,
        Loading,
        Failed,
    };

    void newest_first(std::vector<handlers::Message>& messages);

    class Discovery {
    public:
        using Answered = std::function<void(const std::expected<handlers::MessagePage, api::Failure>& page)>;
        using Browse = std::function<bool(const handlers::MessageBrowse& body, Answered answered)>;

        Discovery(Browse browse, std::function<void()> changed, std::function<void(const api::Failure&)> failed);

        void search(std::string query);
        void more_results();
        void refresh_pins(bool more = false);
        void received(const handlers::Message& message);
        void read(const std::function<void(handlers::Message&)>& update);
        void deleted(handlers::MessageId message);
        void reset();

        [[nodiscard]] const std::vector<handlers::Message>& results() const noexcept;
        [[nodiscard]] const std::vector<handlers::Message>& pins() const noexcept;
        [[nodiscard]] History searching() const noexcept;
        [[nodiscard]] History loading_pins() const noexcept;
        [[nodiscard]] bool more_results_available() const noexcept;
        [[nodiscard]] bool more_pins_available() const noexcept;

    private:
        struct Listed {
            std::vector<handlers::Message> messages;
            History state = History::Idle;
            bool more = false;
            std::uint64_t request = 0;
            std::map<handlers::MessageId, std::optional<handlers::Message>> updates;
        };

        void browse(bool pins, bool more);
        void answered(bool pins,
                      bool more,
                      std::uint64_t request,
                      const std::expected<handlers::MessagePage, api::Failure>& page);
        static void note(Listed& listed, handlers::MessageId id, const std::optional<handlers::Message>& update);

        const Browse browse_;
        const std::function<void()> changed_;
        const std::function<void(const api::Failure&)> failed_;

        Listed search_;
        Listed pins_;
        std::string query_;
        std::uint64_t asked_ = 0;
    };

} // namespace driscord::messages
