#include "call/policy/tile_controls.hpp"

#include "utils/log.hpp"

namespace {
    using namespace driscord;
    using namespace driscord::call;

    std::optional<TileControls> stream_controls(const ParticipantView& row) {
        const TileControls ours{.stream_stats = true, .stop_sharing = true};
        switch (row.stream) {
            case Stream::Off:
                return std::nullopt;
            case Stream::Live:
                return row.self ? ours
                                : TileControls{
                                      .watch = TileControls::Watch::Offer,
                                      .sound = TileControls::Sound::Stream,
                                      .stream_stats = true,
                                  };
            case Stream::Watched:
                return row.self ? ours
                                : TileControls{
                                      .watch = TileControls::Watch::Leave,
                                      .sound = TileControls::Sound::Stream,
                                      .stream_stats = true,
                                  };
        }
        LOG_ERROR() << "Tile controls: a stream in an unknown state " << static_cast<int>(row.stream);
        return std::nullopt;
    }
} // namespace

namespace driscord::call {

    std::optional<TileControls> tile_controls(TileKind kind, const ParticipantView& row) {
        switch (kind) {
            case TileKind::Participant:
                return TileControls{.sound = row.self ? TileControls::Sound::Own : TileControls::Sound::Voice};
            case TileKind::Stream:
                return stream_controls(row);
        }
        LOG_ERROR() << "Tile controls: a tile of unknown kind " << static_cast<int>(kind);
        return std::nullopt;
    }

} // namespace driscord::call
