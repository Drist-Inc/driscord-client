#include "call/policy/focus.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace driscord::call {

    void PrintTo(const NoFocus&, std::ostream* os) { *os << "NoFocus"; }

    void PrintTo(const ParticipantFocus& focus, std::ostream* os) { *os << "ParticipantFocus{" << focus.key << "}"; }

    void PrintTo(const StreamFocus& focus, std::ostream* os) {
        *os << "StreamFocus{" << focus.key << ", phase=" << static_cast<int>(focus.phase) << "}";
    }

} // namespace driscord::call

namespace {

    using driscord::call::Focus;
    using driscord::call::FocusPolicy;
    using driscord::call::NoFocus;
    using driscord::call::ParticipantFocus;
    using driscord::call::ParticipantView;
    using driscord::call::Stream;
    using driscord::call::StreamFocus;
    using driscord::call::TileKind;
    using driscord::call::WatchChange;
    using Watch = std::pair<std::string, WatchChange>;
    using Entry = std::variant<Focus, Watch>;
    using Calls = std::vector<Entry>;

    struct FocusScenario {
        Calls calls;
        FocusPolicy service{{
            .watch = [this](const std::string& key, WatchChange change) { calls.emplace_back(Watch{key, change}); },
            .changed = [this](const Focus& focus) { calls.emplace_back(focus); },
        }};
        auto take() { return std::exchange(calls, {}); }
    };
    using Phase = StreamFocus::Phase;

    ParticipantView row(const std::string& key, Stream stream = Stream::Off, bool self = false) {
        return ParticipantView{
            .key = key,
            .user = {.id = std::nullopt, .username = handlers::Username{key}},
            .stream = stream,
            .self = self,
        };
    }

    Entry shown(Focus focus) { return focus; }

    StreamFocus stream(const std::string& key, Phase phase = Phase::Live) {
        return StreamFocus{.key = key, .phase = phase};
    }

    Entry watch(const std::string& key, WatchChange change = WatchChange::Switch) { return Watch{key, change}; }

    TEST(FocusPolicy, AParticipantIsToggled) {
        FocusScenario policy;
        policy.service.toggle(TileKind::Participant, "n:bob");
        EXPECT_EQ(policy.take(), Calls{});
        EXPECT_EQ(policy.service.focus(), Focus{NoFocus{}});

        policy.service.row_updated(row("n:bob"));
        EXPECT_EQ(policy.take(), Calls{});
        policy.service.toggle(TileKind::Participant, "n:bob");
        EXPECT_EQ(policy.take(), Calls{shown(ParticipantFocus{"n:bob"})});
        EXPECT_EQ(policy.service.focus(), Focus{ParticipantFocus{"n:bob"}});
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), Calls{}) << "the tile follows its row";
        policy.service.toggle(TileKind::Participant, "n:bob");
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});
        policy.service.clear();
        EXPECT_EQ(policy.take(), Calls{}) << "only a change is published";
    }

    TEST(FocusPolicy, EnlargingAStreamWatchesIt) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Live));
        (void) policy.take();
        policy.service.row_updated(row("n:carol", Stream::Watched));
        (void) policy.take();
        policy.service.toggle(TileKind::Participant, "n:bob");
        (void) policy.take();

        policy.service.toggle(TileKind::Stream, "n:bob");
        EXPECT_EQ(policy.take(), (Calls{shown(stream("n:bob")), watch("n:bob")}));
        policy.service.toggle(TileKind::Stream, "n:carol");
        EXPECT_EQ(policy.take(), Calls{shown(stream("n:carol"))});
        policy.service.toggle(TileKind::Stream, "n:carol");
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});
    }

    TEST(FocusPolicy, OpeningAStreamKeepsExistingFocusAndUpgradesParticipantFocus) {
        FocusScenario policy;
        policy.service.open_stream("n:missing");
        EXPECT_EQ(policy.take(), Calls{});
        policy.service.row_updated(row("n:bob", Stream::Live));
        policy.service.row_updated(row("n:carol", Stream::Watched));
        policy.service.toggle(TileKind::Participant, "n:bob");
        (void) policy.take();
        policy.service.open_stream("n:bob");
        EXPECT_EQ(policy.take(), (Calls{shown(stream("n:bob")), watch("n:bob")}));
        policy.service.open_stream("n:bob");
        EXPECT_EQ(policy.take(), Calls{});
        EXPECT_EQ(policy.service.focus(), Focus{stream("n:bob")});
        policy.service.row_updated(row("n:bob", Stream::Watched));
        policy.service.open_stream("n:bob");
        EXPECT_EQ(policy.take(), Calls{});
        policy.service.open_stream("n:carol");
        EXPECT_EQ(policy.take(), Calls{shown(stream("n:carol"))});
        policy.service.open_stream("n:carol");
        EXPECT_EQ(policy.take(), Calls{});
        policy.service.row_updated(row("n:carol", Stream::Off));
        EXPECT_EQ(policy.take(), Calls{shown(stream("n:carol", Phase::Ended))});
        policy.service.open_stream("n:carol");
        EXPECT_EQ(policy.take(), Calls{});
    }

    TEST(FocusPolicy, OurOwnStreamGoesWhenItStops) {
        FocusScenario policy;
        policy.service.row_updated(row("n:me", Stream::Off, true));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:me");
        EXPECT_EQ(policy.take(), Calls{});

        policy.service.row_updated(row("n:me", Stream::Live, true));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:me");
        EXPECT_EQ(policy.take(), Calls{shown(stream("n:me"))});
        policy.service.row_updated(row("n:me", Stream::Off, true));
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});
    }

    TEST(FocusPolicy, AnEndedStreamThatReturnsIsWatchedWithoutSwitchingOtherStreams) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Live));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:bob");
        (void) policy.take();
        policy.service.row_updated(row("n:bob", Stream::Watched));
        EXPECT_EQ(policy.take(), Calls{});

        policy.service.row_updated(row("n:bob", Stream::Off));
        EXPECT_EQ(policy.take(), Calls{shown(stream("n:bob", Phase::Ended))});
        policy.service.row_updated(row("n:bob", Stream::Off));
        EXPECT_EQ(policy.take(), Calls{});
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), (Calls{shown(stream("n:bob")), watch("n:bob", WatchChange::Add)}));
        EXPECT_EQ(policy.service.focus(), Focus{stream("n:bob")});
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), Calls{}) << "a pending watch is not requested again";
        policy.service.row_updated(row("n:bob", Stream::Watched));
        EXPECT_EQ(policy.take(), Calls{});

        policy.service.row_updated(row("n:bob", Stream::Off));
        (void) policy.take();
        policy.service.row_updated(row("n:bob", Stream::Watched));
        EXPECT_EQ(policy.take(), Calls{shown(stream("n:bob"))});
    }

    TEST(FocusPolicy, AnEndedStreamClosedIsNotWatchedAgain) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Watched));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:bob");
        (void) policy.take();
        policy.service.row_updated(row("n:bob", Stream::Off));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:bob");
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), Calls{});
    }

    TEST(FocusPolicy, AStreamThatIsOffIsEnlargedEnded) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob"));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:bob");
        EXPECT_EQ(policy.take(), Calls{shown(stream("n:bob", Phase::Ended))});
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), (Calls{shown(stream("n:bob")), watch("n:bob", WatchChange::Add)}));
    }

    TEST(FocusPolicy, AWatchLeftWhileStreamingCloses) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Watched));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:bob");
        (void) policy.take();
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});
    }

    TEST(FocusPolicy, SwitchingOrLeavingCancelsStreamResumptionBeforeOrAfterItEnds) {
        for (const auto phase : {Stream::Watched, Stream::Off}) {
            for (const auto& change : {Watch{"n:carol", WatchChange::Switch}, Watch{"n:bob", WatchChange::Leave}}) {
                FocusScenario policy;
                policy.service.row_updated(row("n:bob", Stream::Watched));
                policy.service.row_updated(row("n:carol", Stream::Live));
                policy.service.open_stream("n:bob");
                policy.service.row_updated(row("n:bob", phase));
                (void) policy.take();

                policy.service.watch_changed(change.first, change.second);
                EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});
                policy.service.row_updated(row("n:bob", Stream::Off));
                policy.service.row_updated(row("n:bob", Stream::Live));
                EXPECT_EQ(policy.take(), Calls{});
                EXPECT_EQ(policy.service.focus(), Focus{NoFocus{}});
            }
        }
    }

    TEST(FocusPolicy, WatchingAlongsideAndLeavingAnotherStreamKeepResumption) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Watched));
        policy.service.open_stream("n:bob");
        policy.service.row_updated(row("n:bob", Stream::Off));
        (void) policy.take();

        policy.service.watch_changed("n:carol", WatchChange::Add);
        policy.service.row_updated(row("n:carol", Stream::Watched));
        policy.service.watch_changed("n:carol", WatchChange::Leave);
        EXPECT_EQ(policy.take(), Calls{});
        EXPECT_EQ(policy.service.focus(), Focus{stream("n:bob", Phase::Ended)});
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), (Calls{shown(stream("n:bob")), watch("n:bob", WatchChange::Add)}));
    }

    TEST(FocusPolicy, ChangingTheFocusedTileCancelsResumption) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Watched));
        policy.service.row_updated(row("n:carol"));
        policy.service.open_stream("n:bob");
        policy.service.row_updated(row("n:bob", Stream::Off));
        (void) policy.take();
        policy.service.toggle(TileKind::Participant, "n:carol");
        EXPECT_EQ(policy.take(), Calls{shown(ParticipantFocus{"n:carol"})});
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), Calls{});
    }

    TEST(FocusPolicy, AWatchOnItsWayKeepsTheTile) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Live));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:bob");
        (void) policy.take();
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), Calls{});
        EXPECT_EQ(policy.service.focus(), Focus{stream("n:bob")});
        policy.service.row_updated(row("n:bob", Stream::Watched));
        EXPECT_EQ(policy.take(), Calls{});
        policy.service.row_updated(row("n:bob", Stream::Live));
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});
    }

    TEST(FocusPolicy, ARefusalCloses) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Live));
        (void) policy.take();
        policy.service.row_updated(row("n:carol", Stream::Live));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:bob");
        (void) policy.take();
        policy.service.watch_rejected("n:carol");
        EXPECT_EQ(policy.take(), Calls{});
        policy.service.watch_rejected("n:bob");
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});

        policy.service.toggle(TileKind::Participant, "n:carol");
        (void) policy.take();
        policy.service.watch_rejected("n:carol");
        EXPECT_EQ(policy.take(), Calls{}) << "a participant's tile has no watch";

        policy.service.toggle(TileKind::Stream, "n:bob");
        (void) policy.take();
        policy.service.row_updated(row("n:bob", Stream::Off));
        (void) policy.take();
        policy.service.watch_rejected("n:bob");
        EXPECT_EQ(policy.take(), Calls{}) << "an ended one waits for its return all the same";
        EXPECT_EQ(policy.service.focus(), Focus{stream("n:bob", Phase::Ended)});
    }

    TEST(FocusPolicy, LeavingTheCallCloses) {
        FocusScenario policy;
        policy.service.row_updated(row("n:bob", Stream::Live));
        (void) policy.take();
        policy.service.row_updated(row("n:carol"));
        (void) policy.take();
        policy.service.toggle(TileKind::Participant, "n:bob");
        (void) policy.take();
        policy.service.row_left("n:carol");
        EXPECT_EQ(policy.take(), Calls{});
        policy.service.row_left("n:bob");
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})});
        policy.service.toggle(TileKind::Participant, "n:bob");
        EXPECT_EQ(policy.take(), Calls{}) << "nobody left to enlarge";

        policy.service.row_updated(row("n:bob", Stream::Live));
        (void) policy.take();
        policy.service.toggle(TileKind::Stream, "n:bob");
        (void) policy.take();
        policy.service.row_updated(row("n:bob", Stream::Off));
        (void) policy.take();
        policy.service.row_left("n:bob");
        EXPECT_EQ(policy.take(), Calls{shown(NoFocus{})}) << "nothing to wait for";
    }

    TEST(FocusPolicy, FullscreenFocusReturnsOnlyWhenTheSameStreamIsWatchedAgain) {
        FocusScenario policy;
        policy.service.set_restore_stream_focus(true);
        policy.service.row_updated(row("u:42", Stream::Watched));
        policy.service.open_stream("u:42");
        ASSERT_EQ(policy.take(), Calls{shown(stream("u:42"))});

        policy.service.row_left("u:42");
        ASSERT_EQ(policy.take(), Calls{shown(NoFocus{})});
        policy.service.row_updated(row("u:43", Stream::Watched));
        policy.service.row_updated(row("u:42", Stream::Off));
        policy.service.row_updated(row("u:42", Stream::Live));
        EXPECT_EQ(policy.take(), Calls{});

        policy.service.row_updated(row("u:42", Stream::Watched));
        EXPECT_EQ(policy.take(), Calls{shown(stream("u:42"))});
        policy.service.row_updated(row("u:42", Stream::Watched));
        EXPECT_EQ(policy.take(), Calls{});
    }

    TEST(FocusPolicy, ManualActionsCancelPendingFullscreenFocus) {
        using Cancel = void (*)(FocusPolicy&);
        const std::pair<const char*, Cancel> cancellations[] = {
            {"exit fullscreen", [](FocusPolicy& focus) { focus.set_restore_stream_focus(false); }},
            {"clear focus", [](FocusPolicy& focus) { focus.clear(); }},
            {"leave stream", [](FocusPolicy& focus) { focus.watch_changed("u:42", WatchChange::Leave); }},
            {"switch stream", [](FocusPolicy& focus) { focus.watch_changed("u:43", WatchChange::Switch); }},
            {"choose tile", [](FocusPolicy& focus) { focus.toggle(TileKind::Participant, "u:43"); }},
        };
        for (const auto& [action, cancel] : cancellations) {
            SCOPED_TRACE(action);
            FocusScenario policy;
            policy.service.set_restore_stream_focus(true);
            policy.service.row_updated(row("u:42", Stream::Watched));
            policy.service.row_updated(row("u:43"));
            policy.service.open_stream("u:42");
            policy.service.row_left("u:42");
            cancel(policy.service);
            (void) policy.take();
            policy.service.row_updated(row("u:42", Stream::Watched));
            EXPECT_EQ(policy.take(), Calls{});
        }
    }

} // namespace
