#pragma once

#include "call/enums.hpp"
#include "call/room_events.hpp"
#include "call/state.hpp"

#include <functional>
#include <string>
#include <unordered_map>
#include <variant>

namespace driscord::call {

    class FocusPolicy {
    public:
        struct Ports {
            std::function<void(const std::string&, WatchChange)> watch;
            std::function<void(const Focus&)> changed;
        };
        explicit FocusPolicy(Ports ports);

        void toggle(TileKind kind, const std::string& key);
        void open_stream(const std::string& key);
        void clear();
        void set_restore_stream_focus(bool enabled);
        void row_updated(const ParticipantView& row);
        void row_left(const std::string& key);
        void watch_changed(const std::string& key, WatchChange change);
        void watch_rejected(const std::string& key);

        [[nodiscard]] const Focus& focus() const noexcept;

    private:
        struct Row {
            bool self = false;
            Stream stream = Stream::Off;
        };

        void focus_stream(const std::string& key, const Row& row);
        void live_stream_changed(const std::string& key, Stream before, Stream now);
        void ended_stream_changed(const std::string& key, Stream now);
        void set(Focus focus);

        [[nodiscard]] bool focused_on(TileKind kind, const std::string& key) const;
        [[nodiscard]] const std::string* focused_key() const;

        const Ports ports_;
        std::unordered_map<std::string, Row> rows_;
        Focus focus_{NoFocus{}};
        bool restore_stream_focus_ = false;
        std::string stream_focus_to_restore_;
    };

} // namespace driscord::call
