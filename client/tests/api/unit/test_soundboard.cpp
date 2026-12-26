#include "api/soundboard/service.hpp"
#include "fake_api.hpp"
#include "soundboard.hpp"
#include "utils/timestamp.hpp"
#include <fmt/chrono.h>
#include <gtest/gtest.h>

namespace {
    TEST(SoundboardPopup, CoversTheClipWithAMinimumForShortSounds) {
        using driscord::soundboard::popup_duration_ms;
        EXPECT_EQ(popup_duration_ms("AAA="), 2200);
        // Three seconds of silence, then one extra PCM16 sample.
        std::string clip(3 * 48000 * 2 / 3 * 4, 'A');
        EXPECT_EQ(popup_duration_ms(clip), 3000);
        clip += "AAA=";
        EXPECT_EQ(popup_duration_ms(clip), 3001);
    }

    class SoundboardTest : public testing::Test {
    protected:
        test_support::FakeApi api;
        int played = 0;
        int stopped = 0;
        int failed = 0;
        driscord::soundboard::Service board{handlers::RestApi{api},
                                            {
                                                .changed = [] {},
                                                .failed = [this](const auto&) { ++failed; },
                                                .play = [this](const auto&, auto) { ++played; },
                                                .stop = [this] { ++stopped; },
                                            }};
        void SetUp() override { board.set_call(handlers::ServerId{1}, handlers::ChannelId{10}); }
        handlers::SoundboardPlayedFrame event(const std::string& expiry = "2099-01-01T00:00:00Z") {
            return {.id = std::string(32, 'a'),
                    .server_id = handlers::ServerId{1},
                    .channel_id = handlers::ChannelId{10},
                    .user_id = handlers::UserId{2},
                    .sound_id = 7,
                    .expires_at = expiry};
        }
        handlers::SoundboardPlayedFrame currentEvent() {
            return event(fmt::format("{:%Y-%m-%dT%H:%M:%SZ}",
                                     fmt::gmtime(std::chrono::system_clock::to_time_t(std::chrono::system_clock::now() +
                                                                                      std::chrono::seconds(4)))));
        }
    };

    TEST_F(SoundboardTest, LeavingRejectsLatePreviewAndListReplies) {
        board.refresh();
        board.preview(7);
        board.leave();
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        api.answer(handlers::SoundboardList{1}, {{.id = 7, .name = "late", .samples = 1}});
        EXPECT_EQ(played, 0);
        EXPECT_TRUE(board.sounds().empty());
        EXPECT_FALSE(board.busy());
    }

    TEST_F(SoundboardTest, StopRejectsPendingClipWithoutStoppingLibraryRefresh) {
        board.refresh();
        board.preview(7);
        board.stop();
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        api.answer(handlers::SoundboardList{1}, {{.id = 7, .name = "clip", .samples = 1}});
        EXPECT_EQ(played, 0);
        ASSERT_EQ(board.sounds().size(), 1u);
    }

    TEST_F(SoundboardTest, PreviewDoesNotSendPlaybackCommand) {
        board.preview(7);
        EXPECT_EQ(api.count(handlers::SoundboardPlay{1, 10, 7}), 0u);
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        EXPECT_EQ(played, 1);
        board.play(7);
        EXPECT_EQ(api.count(handlers::SoundboardPlay{1, 10, 7}), 1u);
    }

    TEST_F(SoundboardTest, ForeignExpiredAndFarFutureEventsDoNotDownload) {
        auto frame = event("2000-01-01T00:00:00Z");
        board.receive(frame);
        frame = event();
        board.receive(frame);
        frame.channel_id = handlers::ChannelId{11};
        board.receive(frame);
        EXPECT_EQ(api.count(handlers::SoundboardGet{1, 7}), 0u);
    }

    TEST_F(SoundboardTest, DuplicateEventsDownloadOnlyOnce) {
        const auto expiry = fmt::format("{:%Y-%m-%dT%H:%M:%SZ}",
                                        fmt::gmtime(std::chrono::system_clock::to_time_t(
                                            std::chrono::system_clock::now() + std::chrono::seconds(4))));
        const auto frame = event(expiry);
        board.receive(frame);
        board.receive(frame);
        EXPECT_EQ(api.count(handlers::SoundboardGet{1, 7}), 1u);
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        EXPECT_EQ(played, 1);
    }

    TEST_F(SoundboardTest, SwitchingToAnotherCallInSameServerRejectsPendingAudio) {
        board.preview(7);
        board.set_call(handlers::ServerId{1}, handlers::ChannelId{11});
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        EXPECT_EQ(played, 0);
    }

    TEST_F(SoundboardTest, MutedUsersDoNotDownloadUntilUnmuted) {
        const auto frame = currentEvent();
        board.set_user_muted(frame.user_id, true);
        EXPECT_TRUE(board.user_muted(frame.user_id));
        board.receive(frame);
        EXPECT_EQ(api.count(handlers::SoundboardGet{1, 7}), 0u);

        board.set_user_muted(frame.user_id, false);
        EXPECT_FALSE(board.user_muted(frame.user_id));
        board.receive(frame);
        EXPECT_EQ(api.count(handlers::SoundboardGet{1, 7}), 1u);
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        EXPECT_EQ(played, 1);
    }

    TEST_F(SoundboardTest, MutingInvalidatesPendingUserAudioEvenAfterUnmuting) {
        const auto frame = currentEvent();
        board.receive(frame);
        board.set_user_muted(frame.user_id, true);
        board.set_user_muted(frame.user_id, false);
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        EXPECT_EQ(played, 0);
        EXPECT_EQ(failed, 0);
    }

    TEST_F(SoundboardTest, MutingAnotherUserKeepsPendingAudio) {
        board.receive(currentEvent());
        const auto stops = stopped;
        board.set_user_muted(handlers::UserId{3}, true);
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        EXPECT_EQ(played, 1);
        EXPECT_EQ(stopped, stops);
    }

    TEST_F(SoundboardTest, UserMutesSurviveChangingCallsAndDoNotMutePreviews) {
        board.set_user_muted(handlers::UserId{2}, true);
        board.set_call(handlers::ServerId{1}, handlers::ChannelId{11});
        EXPECT_TRUE(board.user_muted(handlers::UserId{2}));
        board.preview(7);
        api.answer(handlers::SoundboardGet{1, 7}, {.pcm = "AAA="});
        EXPECT_EQ(played, 1);
    }

    TEST(Soundboard, ReentrantLeaveDuringSetCallDoesNotRestoreCall) {
        test_support::FakeApi api;
        driscord::soundboard::Service* owner = nullptr;
        bool leave_on_change = false;
        driscord::soundboard::Service service(handlers::RestApi{api},
                                              {
                                                  .changed =
                                                      [&] {
                                                          if (std::exchange(leave_on_change, false))
                                                              owner->leave();
                                                      },
                                                  .failed = {},
                                                  .play = {},
                                                  .stop = {},
                                              });
        owner = &service;

        leave_on_change = true;
        service.set_call(handlers::ServerId{1}, handlers::ChannelId{10});
        service.refresh();
        service.preview(7);
        EXPECT_EQ(api.count(handlers::SoundboardList{1}), 0u);
        EXPECT_EQ(api.count(handlers::SoundboardGet{1, 7}), 0u);
    }
} // namespace
