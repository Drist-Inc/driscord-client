#include "call/session/roster.hpp"
#include <gtest/gtest.h>

TEST(ParticipantRoster, ScreenViewersTrackEachPeerAndIgnoreMalformedOrUnrelatedPresence) {
    driscord::ParticipantRoster roster;
    livekit::JoinResponse join;
    join.mutable_participant()->set_sid("self");
    join.mutable_participant()->set_identity("1");
    auto* peer = join.add_other_participants();
    peer->set_sid("alice");
    peer->set_identity("42");
    peer->set_version(1);
    (*peer->mutable_attributes())["watching"] = R"(["1","12"])";
    roster.reset(join);
    EXPECT_EQ(roster.screen_viewers("1"), (std::set<std::string>{"u:42"}));

    livekit::ParticipantInfo bob;
    bob.set_sid("bob");
    bob.set_identity("43");
    bob.set_version(1);
    (*bob.mutable_attributes())["watching"] = R"(["1"])";
    roster.update(bob);
    EXPECT_EQ(roster.screen_viewers("1"), (std::set<std::string>{"u:42", "u:43"}));
    peer->set_version(2);
    (*peer->mutable_attributes())["watching"] = R"(["12"])";
    roster.update(*peer);
    EXPECT_EQ(roster.screen_viewers("1"), (std::set<std::string>{"u:43"}));
    bob.set_version(2);
    bob.set_state(livekit::ParticipantInfo::DISCONNECTED);
    roster.update(bob);
    EXPECT_TRUE(roster.screen_viewers("1").empty());
    for (const auto* value : {"", "not json", "{}", "[1]", "null", R"(["12"])"}) {
        peer->set_version(peer->version() + 1);
        (*peer->mutable_attributes())["watching"] = value;
        roster.update(*peer);
        EXPECT_TRUE(roster.screen_viewers("1").empty()) << value;
    }
    roster.clear();
    EXPECT_TRUE(roster.screen_viewers("1").empty());
}

TEST(ParticipantRoster, IdentityVersionsVoicePauseAndReplacement) {
    driscord::ParticipantRoster roster;
    livekit::JoinResponse join;
    join.mutable_participant()->set_identity("1");
    join.mutable_participant()->set_sid("self");
    auto* peer = join.add_other_participants();
    peer->set_identity("42");
    peer->set_sid("peer");
    peer->set_version(2);
    peer->set_name("untrusted");
    (*peer->mutable_attributes())["voice"] = "deafened";
    auto* mic = peer->add_tracks();
    mic->set_source(livekit::MICROPHONE);
    mic->set_muted(true);
    auto* screen = peer->add_tracks();
    screen->set_source(livekit::SCREEN_SHARE);
    screen->set_sid("screen");
    roster.reset(join);
    auto rows = roster.rows({"42"});
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[1].key, "u:42");
    EXPECT_EQ(rows[0].peer_id, "self");
    EXPECT_EQ(rows[1].peer_id, "peer");
    EXPECT_EQ(rows[1].user.id, handlers::UserId{42});
    EXPECT_TRUE(rows[1].user.username.value.empty());
    EXPECT_EQ(rows[1].voice, handlers::VoiceMode::Deafened);
    EXPECT_EQ(rows[1].stream, driscord::call::Stream::Watched);
    EXPECT_EQ(rows[1].viewers, (std::vector<std::string>{"u:1"}));
    EXPECT_TRUE(roster.rows({})[1].viewers.empty());
    roster.stream_state("peer", "screen", true);
    roster.quality("peer", livekit::POOR);
    EXPECT_TRUE(roster.rows({})[1].screen_paused);
    EXPECT_EQ(roster.rows({})[1].connection_quality, livekit::POOR);
    roster.stream_state("peer", "screen", false);
    EXPECT_FALSE(roster.rows({})[1].screen_paused);
    peer->set_version(3);
    peer->clear_attributes();
    roster.update(*peer);
    EXPECT_EQ(roster.rows({})[1].voice, handlers::VoiceMode::Muted);
    auto replacement = *peer;
    replacement.set_sid("new");
    replacement.set_joined_at(peer->joined_at());
    roster.update(replacement);
    peer->set_version(4);
    roster.update(*peer);
    EXPECT_EQ(roster.key_of("new"), "u:42");
    EXPECT_EQ(roster.rows({})[1].peer_id, "new");
    EXPECT_FALSE(roster.key_of("peer"));
    peer->set_state(livekit::ParticipantInfo::DISCONNECTED);
    roster.update(*peer);
    EXPECT_EQ(roster.rows({}).size(), 2u);
    EXPECT_EQ(roster.key_of("new"), "u:42");
    EXPECT_FALSE(roster.key_of("peer"));
    replacement.set_state(livekit::ParticipantInfo::DISCONNECTED);
    roster.update(replacement);
    EXPECT_EQ(roster.rows({}).size(), 1u);
    peer->set_state(livekit::ParticipantInfo::ACTIVE);
    peer->set_version(5);
    roster.update(*peer);
    EXPECT_EQ(roster.rows({}).size(), 1u);
}
