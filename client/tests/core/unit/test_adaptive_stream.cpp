#include "call/policy/adaptive_stream.hpp"
#include <gtest/gtest.h>

using namespace driscord;

TEST(AdaptiveStream, GeometryPriorityDuplicatesAndRejoin) {
    std::map<std::string, livekit::UpdateTrackSettings> settings;
    int sends = 0;
    call::AdaptiveStream policy([&](auto value) {
        settings[value.track_sids(0)] = value;
        ++sends;
    });
    std::vector<media::LiveKitTrack> tracks;
    for (const auto source :
         {livekit::MICROPHONE, livekit::SCREEN_SHARE_AUDIO, livekit::SCREEN_SHARE, livekit::CAMERA}) {
        media::LiveKitTrack track;
        track.identity = "7";
        track.info.set_sid(std::to_string(source));
        track.info.set_source(source);
        track.info.set_type(source == livekit::CAMERA || source == livekit::SCREEN_SHARE ? livekit::VIDEO
                                                                                         : livekit::AUDIO);
        tracks.push_back(track);
    }
    auto value = [&](auto source) { return settings.at(std::to_string(source)); };
    policy.tracks(tracks);
    EXPECT_EQ(value(livekit::MICROPHONE).priority(), 1u);
    EXPECT_EQ(value(livekit::SCREEN_SHARE_AUDIO).priority(), 2u);
    EXPECT_FALSE(value(livekit::MICROPHONE).disabled());
    EXPECT_TRUE(value(livekit::CAMERA).disabled());
    EXPECT_TRUE(value(livekit::SCREEN_SHARE).disabled());
    policy.viewport({1, call::TileKind::Participant, "u:7", 320, 180});
    EXPECT_EQ(value(livekit::CAMERA).width(), 320u);
    EXPECT_FALSE(value(livekit::CAMERA).disabled());
    EXPECT_TRUE(value(livekit::SCREEN_SHARE).disabled());
    policy.viewport({2, call::TileKind::Participant, "u:7", 1280, 720});
    policy.viewport({1, call::TileKind::Participant, "u:7", 0, 0});
    EXPECT_EQ(value(livekit::CAMERA).width(), 1280u);
    EXPECT_EQ(value(livekit::CAMERA).height(), 720u);
    policy.speaking({"u:7"});
    EXPECT_EQ(value(livekit::CAMERA).priority(), 4u);
    policy.focus(call::StreamFocus{.key = "u:7", .phase = call::StreamFocus::Phase::Live});
    EXPECT_EQ(value(livekit::SCREEN_SHARE).priority(), 3u);
    policy.viewport({3, call::TileKind::Stream, "u:7", 1920, 1080});
    EXPECT_FALSE(value(livekit::SCREEN_SHARE).disabled());
    const auto before = sends;
    policy.viewport({3, call::TileKind::Stream, "u:7", 1920, 1080});
    policy.tracks(tracks);
    EXPECT_EQ(sends, before);
    policy.speaking({});
    policy.focus(call::NoFocus{});
    EXPECT_EQ(value(livekit::CAMERA).priority(), 5u);
    EXPECT_EQ(value(livekit::SCREEN_SHARE).priority(), 5u);
    policy.viewport({2, call::TileKind::Participant, "u:7", -1, 720});
    EXPECT_TRUE(value(livekit::CAMERA).disabled());
    policy.tracks({});
    tracks.back().info.set_sid("new-camera");
    policy.tracks(tracks);
    EXPECT_EQ(value(livekit::SCREEN_SHARE).width(), 1920u);
    EXPECT_TRUE(settings.at("new-camera").disabled());
    policy.clear();
    policy.tracks(tracks);
    EXPECT_TRUE(value(livekit::SCREEN_SHARE).disabled());
}

TEST(AdaptiveStream, MonitorRequestFitsTheStreamAspectAcrossMultipleWindows) {
    livekit::UpdateTrackSettings latest;
    call::AdaptiveStream policy([&](auto value) { latest = std::move(value); });
    media::LiveKitTrack track;
    track.identity = "source";
    track.info.set_sid("screen");
    track.info.set_type(livekit::VIDEO);
    track.info.set_source(livekit::SCREEN_SHARE);
    track.info.set_width(3840);
    track.info.set_height(2088);
    policy.tracks({track});

    policy.viewport({1, call::TileKind::Stream, "p:source", 2560, 1440});
    EXPECT_FALSE(latest.disabled());
    EXPECT_EQ(latest.width(), 2560u);
    EXPECT_EQ(latest.height(), 1392u);

    policy.viewport({1, call::TileKind::Stream, "p:source", 3840, 2160});
    EXPECT_EQ(latest.width(), 3840u);
    EXPECT_EQ(latest.height(), 2088u);

    policy.viewport({1, call::TileKind::Stream, "p:source", 1440, 2560});
    EXPECT_EQ(latest.width(), 1440u);
    EXPECT_EQ(latest.height(), 783u);

    policy.viewport({2, call::TileKind::Stream, "p:source", 3840, 2160});
    EXPECT_EQ(latest.width(), 3840u);
    EXPECT_EQ(latest.height(), 2088u);
    policy.viewport({2, call::TileKind::Stream, "p:source", 0, 0});
    EXPECT_FALSE(latest.disabled());
    EXPECT_EQ(latest.width(), 1440u);
    EXPECT_EQ(latest.height(), 783u);
    policy.viewport({1, call::TileKind::Stream, "p:source", 0, 0});
    EXPECT_TRUE(latest.disabled());
    EXPECT_EQ(latest.width(), 0u);
    EXPECT_EQ(latest.height(), 0u);
}

TEST(AdaptiveStream, IndexesViewportsRecomputesOnlyAffectedTracksAndSuppressesUnchanged) {
    using namespace driscord::call;
    std::vector<livekit::UpdateTrackSettings> sent;
    AdaptiveStream adaptive([&](livekit::UpdateTrackSettings settings) { sent.push_back(std::move(settings)); });

    const auto make_track = [](std::string sid,
                               std::string identity,
                               livekit::TrackSource source,
                               livekit::TrackType type,
                               uint32_t width = 0,
                               uint32_t height = 0) {
        livekit::TrackInfo info;
        info.set_sid(std::move(sid));
        info.set_source(source);
        info.set_type(type);
        info.set_width(width);
        info.set_height(height);
        return driscord::media::LiveKitTrack{"PA_" + identity, std::move(identity), std::move(info)};
    };

    adaptive.tracks({
        make_track("TR_cam_1", "1", livekit::CAMERA, livekit::VIDEO, 1280, 720),
        make_track("TR_mic_1", "1", livekit::MICROPHONE, livekit::AUDIO),
        make_track("TR_cam_2", "2", livekit::CAMERA, livekit::VIDEO, 1280, 720),
        make_track("TR_scr_2", "2", livekit::SCREEN_SHARE, livekit::VIDEO, 1920, 1080),
    });
    ASSERT_EQ(sent.size(), 4u);
    sent.clear();

    // Resizing participant 1's tile must only emit an update for TR_cam_1.
    adaptive.viewport(TileViewport{.id = 10, .kind = TileKind::Participant, .key = "u:1", .width = 640, .height = 360});
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].track_sids(0), "TR_cam_1");
    EXPECT_EQ(sent[0].width(), 640u);
    EXPECT_EQ(sent[0].height(), 360u);
    EXPECT_FALSE(sent[0].disabled());
    sent.clear();

    // Identical viewport update must emit nothing.
    adaptive.viewport(TileViewport{.id = 10, .kind = TileKind::Participant, .key = "u:1", .width = 640, .height = 360});
    EXPECT_TRUE(sent.empty());

    // Moving viewport 10 to participant 2 disables TR_cam_1 and enables TR_cam_2.
    adaptive.viewport(TileViewport{.id = 10, .kind = TileKind::Participant, .key = "u:2", .width = 320, .height = 180});
    ASSERT_EQ(sent.size(), 2u);
    EXPECT_EQ(sent[0].track_sids(0), "TR_cam_1");
    EXPECT_TRUE(sent[0].disabled());
    EXPECT_EQ(sent[1].track_sids(0), "TR_cam_2");
    EXPECT_FALSE(sent[1].disabled());
    EXPECT_EQ(sent[1].width(), 320u);
    EXPECT_EQ(sent[1].height(), 180u);
    sent.clear();

    // Speaking update only affects camera priority of changed speakers.
    adaptive.speaking({"u:2"});
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].track_sids(0), "TR_cam_2");
    sent.clear();
    adaptive.speaking({"u:2"});
    EXPECT_TRUE(sent.empty());

    // Focus update only affects pinned screen share track.
    adaptive.focus(StreamFocus{.key = "u:2", .phase = StreamFocus::Phase::Live});
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_EQ(sent[0].track_sids(0), "TR_scr_2");
    sent.clear();
    adaptive.focus(StreamFocus{.key = "u:2", .phase = StreamFocus::Phase::Live});
    EXPECT_TRUE(sent.empty());
}
