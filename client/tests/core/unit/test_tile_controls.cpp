#include "call/policy/tile_controls.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <ostream>
#include <string>

namespace driscord::call {

    void PrintTo(const TileControls& controls, std::ostream* os) {
        *os << "TileControls{watch=" << static_cast<int>(controls.watch)
            << ", sound=" << static_cast<int>(controls.sound) << ", stream_stats=" << controls.stream_stats
            << ", stop_sharing=" << controls.stop_sharing << "}";
    }

} // namespace driscord::call

namespace {

    using driscord::call::ParticipantView;
    using driscord::call::Stream;
    using driscord::call::tile_controls;
    using driscord::call::TileControls;
    using driscord::call::TileKind;
    using Sound = TileControls::Sound;
    using Watch = TileControls::Watch;

    TEST(TileControls, AStreamIsWatchedOnlyWhileItIsOn) {
        using driscord::call::stream_of;
        using driscord::call::streaming;
        using driscord::call::watched;
        EXPECT_EQ(stream_of(false, false), Stream::Off);
        EXPECT_EQ(stream_of(false, true), Stream::Off);
        EXPECT_EQ(stream_of(true, false), Stream::Live);
        EXPECT_EQ(stream_of(true, true), Stream::Watched);
        EXPECT_FALSE(streaming(Stream::Off));
        EXPECT_TRUE(streaming(Stream::Live));
        EXPECT_TRUE(streaming(Stream::Watched));
        EXPECT_FALSE(watched(Stream::Off));
        EXPECT_FALSE(watched(Stream::Live));
        EXPECT_TRUE(watched(Stream::Watched));
    }

    ParticipantView row(Stream stream, bool self = false) {
        return ParticipantView{
            .key = self ? "n:me" : "n:bob",
            .user = {.id = std::nullopt, .username = handlers::Username{self ? "me" : "bob"}},
            .stream = stream,
            .self = self,
        };
    }

    TEST(TileControls, AParticipantsTileIsTheirVoice) {
        for (const auto stream : {Stream::Off, Stream::Live, Stream::Watched}) {
            EXPECT_EQ(tile_controls(TileKind::Participant, row(stream)), TileControls{.sound = Sound::Voice});
            EXPECT_EQ(tile_controls(TileKind::Participant, row(stream, true)), TileControls{.sound = Sound::Own});
        }
    }

    TEST(TileControls, AnothersStreamIsWatchedOrLeft) {
        EXPECT_EQ(tile_controls(TileKind::Stream, row(Stream::Live)),
                  (TileControls{.watch = Watch::Offer, .sound = Sound::Stream, .stream_stats = true}));
        EXPECT_EQ(tile_controls(TileKind::Stream, row(Stream::Watched)),
                  (TileControls{.watch = Watch::Leave, .sound = Sound::Stream, .stream_stats = true}));
    }

    TEST(TileControls, OurStreamIsStopped) {
        EXPECT_EQ(tile_controls(TileKind::Stream, row(Stream::Live, true)),
                  (TileControls{.stream_stats = true, .stop_sharing = true}));
        EXPECT_EQ(tile_controls(TileKind::Stream, row(Stream::Watched, true)),
                  (TileControls{.stream_stats = true, .stop_sharing = true}));
    }

    TEST(TileControls, AStoppedStreamHasNone) {
        EXPECT_EQ(tile_controls(TileKind::Stream, row(Stream::Off)), std::nullopt);
        EXPECT_EQ(tile_controls(TileKind::Stream, row(Stream::Off, true)), std::nullopt);
    }

} // namespace
