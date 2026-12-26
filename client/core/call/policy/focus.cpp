#include "call/policy/focus.hpp"

#include "utils/log.hpp"
#include "utils/match.hpp"

#include <utility>

namespace driscord::call {

    FocusPolicy::FocusPolicy(Ports ports)
        : ports_(std::move(ports)) {}
    const Focus& FocusPolicy::focus() const noexcept { return focus_; }

    void FocusPolicy::toggle(TileKind kind, const std::string& key) {
        const auto found = rows_.find(key);
        if (found == rows_.end()) {
            return;
        }
        if (focused_on(kind, key)) {
            return set(NoFocus{});
        }
        switch (kind) {
            case TileKind::Participant:
                return set(ParticipantFocus{.key = key});
            case TileKind::Stream:
                return focus_stream(key, found->second);
        }

        LOG_ERROR() << "FocusPolicy: a tile of unknown kind " << static_cast<int>(kind);
        return;
    }

    void FocusPolicy::open_stream(const std::string& key) {
        const auto found = rows_.find(key);
        if (found == rows_.end())
            return;
        const auto* stream = std::get_if<StreamFocus>(&focus_);
        if (stream && stream->key == key && stream->phase == StreamFocus::Phase::Live)
            return;
        focus_stream(key, found->second);
    }

    void FocusPolicy::clear() {
        stream_focus_to_restore_.clear();
        set(NoFocus{});
    }

    void FocusPolicy::set_restore_stream_focus(bool enabled) {
        restore_stream_focus_ = enabled;
        if (!enabled)
            stream_focus_to_restore_.clear();
    }

    void FocusPolicy::row_updated(const ParticipantView& row) {
        auto& known = rows_[row.key];
        const Stream before = known.stream;
        known = Row{.self = row.self, .stream = row.stream};
        if (!row.self && row.stream == Stream::Watched && row.key == stream_focus_to_restore_)
            return set(StreamFocus{.key = row.key, .phase = StreamFocus::Phase::Live});

        const auto* stream = std::get_if<StreamFocus>(&focus_);
        if (stream == nullptr || stream->key != row.key) {
            return;
        }
        if (row.self) {
            switch (row.stream) {
                case Stream::Off:
                    return set(NoFocus{});
                case Stream::Live:
                case Stream::Watched:
                    return;
            }

            LOG_ERROR() << "FocusPolicy: our stream in an unknown state " << static_cast<int>(row.stream);
            return;
        }
        switch (stream->phase) {
            case StreamFocus::Phase::Live:
                return live_stream_changed(row.key, before, row.stream);
            case StreamFocus::Phase::Ended:
                return ended_stream_changed(row.key, row.stream);
        }

        LOG_ERROR() << "FocusPolicy: a stream focused in an unknown phase " << static_cast<int>(stream->phase);
        return;
    }

    void FocusPolicy::row_left(const std::string& key) {
        const auto row = rows_.extract(key);
        const auto* focused = focused_key();
        if (focused == nullptr || *focused != key) {
            return;
        }
        if (restore_stream_focus_ && !row.empty() && !row.mapped().self && std::holds_alternative<StreamFocus>(focus_))
            stream_focus_to_restore_ = key;
        return set(NoFocus{});
    }

    void FocusPolicy::watch_changed(const std::string& key, WatchChange change) {
        if (change == WatchChange::Switch || (change == WatchChange::Leave && stream_focus_to_restore_ == key))
            stream_focus_to_restore_.clear();
        const auto* stream = std::get_if<StreamFocus>(&focus_);
        if (stream == nullptr) {
            return;
        }
        switch (change) {
            case WatchChange::Switch:
                if (stream->key != key)
                    set(NoFocus{});
                return;
            case WatchChange::Add:
            case WatchChange::Pin:
            case WatchChange::Unpin:
                return;
            case WatchChange::Leave:
                if (stream->key == key)
                    set(NoFocus{});
                return;
        }

        LOG_ERROR() << "FocusPolicy: an unknown watch change " << static_cast<int>(change);
    }

    void FocusPolicy::watch_rejected(const std::string& key) {
        if (stream_focus_to_restore_ == key)
            stream_focus_to_restore_.clear();
        const auto* stream = std::get_if<StreamFocus>(&focus_);
        if (stream == nullptr || stream->key != key) {
            return;
        }
        switch (stream->phase) {
            case StreamFocus::Phase::Live:
                return set(NoFocus{});
            case StreamFocus::Phase::Ended:
                return;
        }

        LOG_ERROR() << "FocusPolicy: a stream focused in an unknown phase " << static_cast<int>(stream->phase);
        return;
    }

    void FocusPolicy::focus_stream(const std::string& key, const Row& row) {
        if (row.stream == Stream::Off) {
            if (row.self) {
                return;
            }
            return set(StreamFocus{.key = key, .phase = StreamFocus::Phase::Ended});
        } else if (row.stream == Stream::Live) {
            set(StreamFocus{.key = key, .phase = StreamFocus::Phase::Live});
            if (!row.self) {
                ports_.watch(key, WatchChange::Switch);
            }
            return;

        } else if (row.stream == Stream::Watched) {
            return set(StreamFocus{.key = key, .phase = StreamFocus::Phase::Live});
        }

        LOG_ERROR() << "FocusPolicy: a stream in an unknown state " << static_cast<int>(row.stream);
        return;
    }

    void FocusPolicy::live_stream_changed(const std::string& key, Stream before, Stream now) {
        if (now == Stream::Off) {
            return set(StreamFocus{.key = key, .phase = StreamFocus::Phase::Ended});
        } else if (now == Stream::Live) {
            switch (before) {
                case Stream::Watched:
                    return set(NoFocus{});
                case Stream::Off:
                case Stream::Live:
                    return;
            }

            LOG_ERROR() << "FocusPolicy: a stream was in an unknown state " << static_cast<int>(before);
            return;
        } else if (now == Stream::Watched) {
            return;
        }

        LOG_ERROR() << "FocusPolicy: a stream in an unknown state " << static_cast<int>(now);
        return;
    }

    void FocusPolicy::ended_stream_changed(const std::string& key, Stream now) {
        switch (now) {
            case Stream::Off:
                return;
            case Stream::Live:
                set(StreamFocus{.key = key, .phase = StreamFocus::Phase::Live});
                ports_.watch(key, WatchChange::Add);
                return;
            case Stream::Watched:
                return set(StreamFocus{.key = key, .phase = StreamFocus::Phase::Live});
        }

        LOG_ERROR() << "FocusPolicy: a stream in an unknown state " << static_cast<int>(now);
        return;
    }

    void FocusPolicy::set(Focus focus) {
        if (!std::holds_alternative<NoFocus>(focus))
            stream_focus_to_restore_.clear();
        if (focus == focus_) {
            return;
        }
        focus_ = std::move(focus);
        ports_.changed(focus_);
    }

    bool FocusPolicy::focused_on(TileKind kind, const std::string& key) const {
        return utils::Match(
            focus_,
            [](const NoFocus&) { return false; },
            [&](const ParticipantFocus& focused) { return kind == TileKind::Participant && focused.key == key; },
            [&](const StreamFocus& focused) { return kind == TileKind::Stream && focused.key == key; });
    }

    const std::string* FocusPolicy::focused_key() const {
        return utils::Match(
            focus_,
            [](const NoFocus&) -> const std::string* { return nullptr; },
            [](const ParticipantFocus& focused) -> const std::string* { return &focused.key; },
            [](const StreamFocus& focused) -> const std::string* { return &focused.key; });
    }

} // namespace driscord::call
