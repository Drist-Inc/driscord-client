#include "media/audio/playback/notification.hpp"
#include "soundboard.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {
    using driscord::media::NotificationPlayer;
    using driscord::media::NotificationSound;
    using driscord::media::Ringtone;

    std::vector<int16_t> render(NotificationSound sound, float volume = 1, int rate = 48'000, size_t channels = 1) {
        NotificationPlayer player;
        player.play(sound, volume);
        std::vector<int16_t> samples(static_cast<size_t>(rate * 2) * channels);
        player.mix(samples, rate, channels);
        return samples;
    }

    std::vector<int16_t> wavPcm(const char* name) {
        std::ifstream wav(std::string(DRISCORD_NOTIFICATION_FIXTURES_DIR) + "/" + name, std::ios::binary);
        EXPECT_TRUE(wav);
        if (!wav)
            return {};
        const auto little = [](const char* bytes, size_t count) {
            uint32_t value = 0;
            for (size_t i = 0; i < count; ++i)
                value |= static_cast<uint32_t>(static_cast<unsigned char>(bytes[i])) << (i * 8);
            return value;
        };
        std::array<char, 12> header{};
        wav.read(header.data(), header.size());
        EXPECT_EQ(wav.gcount(), 12);
        EXPECT_EQ(std::string(header.data(), 4), "RIFF");
        EXPECT_EQ(std::string(header.data() + 8, 4), "WAVE");
        bool formatSeen = false;
        std::array<char, 8> chunk{};
        while (wav.read(chunk.data(), chunk.size())) {
            const auto size = little(chunk.data() + 4, 4);
            const auto chunkName = std::string(chunk.data(), 4);
            if (chunkName == "fmt ") {
                EXPECT_GE(size, 16u);
                if (size < 16)
                    return {};
                std::array<char, 16> format{};
                wav.read(format.data(), format.size());
                EXPECT_EQ(wav.gcount(), 16);
                EXPECT_EQ(little(format.data(), 2), 1u);
                EXPECT_EQ(little(format.data() + 2, 2), 1u);
                EXPECT_EQ(little(format.data() + 4, 4), 44'100u);
                EXPECT_EQ(little(format.data() + 8, 4), 88'200u);
                EXPECT_EQ(little(format.data() + 12, 2), 2u);
                EXPECT_EQ(little(format.data() + 14, 2), 16u);
                formatSeen = true;
                wav.seekg(size - format.size() + (size % 2), std::ios::cur);
            } else if (chunkName == "data") {
                EXPECT_TRUE(formatSeen);
                EXPECT_EQ(size % 2, 0u);
                std::vector<char> bytes(size);
                wav.read(bytes.data(), bytes.size());
                EXPECT_EQ(wav.gcount(), size);
                std::vector<int16_t> pcm;
                for (size_t i = 0; i + 1 < bytes.size(); i += 2)
                    pcm.push_back(static_cast<int16_t>(little(bytes.data() + i, 2)));
                return pcm;
            } else {
                wav.seekg(static_cast<std::streamoff>(size) + (size % 2), std::ios::cur);
            }
        }
        ADD_FAILURE() << "No WAV data chunk in " << name;
        return {};
    }

    TEST(Notification, ElevenDistinctChimesEndInSilence) {
        std::vector<std::vector<int16_t>> chimes;
        for (const auto sound : {NotificationSound::ChannelJoin,
                                 NotificationSound::ChannelLeave,
                                 NotificationSound::StreamJoin,
                                 NotificationSound::StreamLeave,
                                 NotificationSound::StreamStart,
                                 NotificationSound::StreamEnd,
                                 NotificationSound::MicrophoneMute,
                                 NotificationSound::MicrophoneUnmute,
                                 NotificationSound::Deafen,
                                 NotificationSound::Undeafen,
                                 NotificationSound::Message}) {
            auto samples = render(sound);
            EXPECT_TRUE(std::ranges::any_of(samples, [](auto sample) { return sample != 0; }));
            EXPECT_EQ(samples.front(), 0);
            EXPECT_TRUE(std::all_of(samples.begin() + 91'200, samples.end(), [](auto sample) { return sample == 0; }));
            for (const auto& old : chimes) EXPECT_NE(samples, old);
            chimes.push_back(std::move(samples));
        }
    }

    TEST(Notification, VolumeScalesBothChannelsAtDifferentDeviceRates) {
        for (const int rate : {8'000, 44'100, 48'000}) {
            const auto full = render(NotificationSound::StreamJoin, 1, rate, 2);
            const auto quiet = render(NotificationSound::StreamJoin, 0.25f, rate, 2);
            for (size_t i = 0; i < full.size(); i += 2) {
                EXPECT_EQ(full[i], full[i + 1]);
                EXPECT_EQ(quiet[i], quiet[i + 1]);
                EXPECT_NEAR(quiet[i], full[i] * 0.25, 1);
            }
        }
    }

    TEST(Notification, MixingInTenMillisecondBlocksMatchesContinuousPlayout) {
        const auto expected = render(NotificationSound::StreamLeave);
        NotificationPlayer player;
        player.play(NotificationSound::StreamLeave, 1);
        std::vector<int16_t> actual(expected.size());
        for (size_t i = 0; i < actual.size(); i += 480) player.mix(std::span(actual).subspan(i, 480), 48'000, 1);
        EXPECT_EQ(actual, expected);
    }

    TEST(Notification, SilentOrInvalidVolumeDoesNotChangeVoiceAudio) {
        for (const float volume :
             {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
            NotificationPlayer player;
            player.play(NotificationSound::ChannelJoin, volume);
            std::vector<int16_t> audio(480, 1234);
            player.mix(audio, 48'000, 1);
            EXPECT_TRUE(std::ranges::all_of(audio, [](auto sample) { return sample == 1234; }));
        }
    }

    TEST(Notification, BurstsPlayOneSampleInsteadOfStackingAndClipInsteadOfOverflowing) {
        NotificationPlayer player;
        for (int i = 0; i < 100; ++i) player.play(NotificationSound::ChannelJoin, 2);
        std::vector<int16_t> audio(96'000, 30'000);
        player.mix(audio, 48'000, 1);
        EXPECT_EQ(*std::ranges::max_element(audio), std::numeric_limits<int16_t>::max());
        EXPECT_GE(*std::ranges::min_element(audio), -6000);
        EXPECT_TRUE(std::all_of(audio.begin() + 76'800, audio.end(), [](auto sample) { return sample == 30'000; }));
        NotificationPlayer single;
        single.play(NotificationSound::ChannelJoin, 2);
        std::vector<int16_t> expected(audio.size(), 30'000);
        single.mix(expected, 48'000, 1);
        EXPECT_EQ(audio, expected);
    }

    TEST(Notification, InvalidBufferShapeDoesNotConsumeTheChime) {
        NotificationPlayer player;
        player.play(NotificationSound::ChannelJoin, 1);
        std::array<int16_t, 3> invalid{1, 2, 3};
        player.mix(invalid, 0, 1);
        player.mix(invalid, 48'000, 0);
        player.mix(invalid, 48'000, 2);
        EXPECT_EQ(invalid, (std::array<int16_t, 3>{1, 2, 3}));
        std::vector<int16_t> actual(96'000);
        player.mix(actual, 48'000, 1);
        EXPECT_EQ(actual, render(NotificationSound::ChannelJoin));
    }

    TEST(Notification, LatestSoundReplacesThePreviousSound) {
        NotificationPlayer player;
        player.play(NotificationSound::StreamJoin, 1);
        std::array<int16_t, 480> first{};
        player.mix(first, 48'000, 1);
        player.play(NotificationSound::ChannelLeave, 1);
        std::vector<int16_t> actual(96'000);
        player.mix(actual, 48'000, 1);
        EXPECT_EQ(actual, render(NotificationSound::ChannelLeave));
    }

    TEST(Notification, DiscordRingtonePlaysOnlyCompletePhrasesBeforeTheInvitationDeadline) {
        const auto phrase = wavPcm("call_ringing.wav");
        ASSERT_EQ(phrase.size(), 235'140u);
        ASSERT_TRUE(std::ranges::any_of(phrase, [](auto sample) { return sample != 0; }));
        for (const auto [budget, repeats] :
             {std::pair{5331, 0}, {5332, 1}, {6000, 1}, {10'663, 1}, {10'664, 2}, {12'000, 2}, {30'000, 2}}) {
            SCOPED_TRACE(budget);
            NotificationPlayer player;
            EXPECT_EQ(player.ring(1, std::chrono::milliseconds(budget)),
                      std::chrono::milliseconds(repeats == 0   ? 0
                                                : repeats == 1 ? 5332
                                                               : 10'664));
            std::vector<int16_t> expected;
            for (int repeat = 0; repeat < repeats; ++repeat)
                expected.insert(expected.end(), phrase.begin(), phrase.end());
            expected.resize(44'100 * 13);
            std::vector<int16_t> audio(expected.size());
            player.mix(audio, 44'100, 1);
            EXPECT_EQ(audio, expected);
            EXPECT_FALSE(player.playing());
        }
    }

    TEST(Notification, OutgoingCallsLoopTheOriginalDiscordToneForTheExactRemainingDeadline) {
        const auto phrase = wavPcm("call_calling.wav");
        ASSERT_FALSE(phrase.empty());
        ASSERT_TRUE(std::ranges::any_of(phrase, [](auto sample) { return sample != 0; }));
        for (const int budget : {250, 5332, 12'000, 30'000}) {
            SCOPED_TRACE(budget);
            NotificationPlayer player;
            EXPECT_EQ(player.ring(1, std::chrono::milliseconds(budget), Ringtone::Outgoing),
                      std::chrono::milliseconds(budget));
            const auto frames = static_cast<std::size_t>(budget) * 44'100 / 1000;
            std::vector<int16_t> expected(frames + 441);
            for (std::size_t i = 0; i < frames; ++i) expected[i] = phrase[i % phrase.size()];
            std::vector<int16_t> audio(expected.size());
            player.mix(audio, 44'100, 1);
            EXPECT_EQ(audio, expected);
            EXPECT_FALSE(player.playing());
        }
    }

    TEST(Notification, ExtendingAnOutgoingDeadlineKeepsTheCurrentPcmPosition) {
        const auto phrase = wavPcm("call_calling.wav");
        ASSERT_FALSE(phrase.empty());
        NotificationPlayer player;
        player.ring(1, std::chrono::milliseconds(500), Ringtone::Outgoing);
        constexpr std::size_t played = 44'100 * 300 / 1000;
        std::vector<int16_t> beginning(played);
        player.mix(beginning, 44'100, 1);
        ASSERT_TRUE(player.playing());
        EXPECT_EQ(player.ring(1, std::chrono::milliseconds(1200), Ringtone::Outgoing), std::chrono::milliseconds(1200));
        constexpr std::size_t remaining = 44'100 * 1200 / 1000;
        std::vector<int16_t> expected(remaining + 441);
        for (std::size_t i = 0; i < remaining; ++i) expected[i] = phrase[(played + i) % phrase.size()];
        std::vector<int16_t> audio(expected.size());
        player.mix(audio, 44'100, 1);
        EXPECT_EQ(audio, expected);
        EXPECT_FALSE(player.playing());
    }

    TEST(Notification, IncomingAndOutgoingCallsReplaceOneSharedRingVoice) {
        NotificationPlayer player;
        player.ring(1, std::chrono::seconds(30), Ringtone::Outgoing);
        std::array<int16_t, 441> beginning{};
        player.mix(beginning, 44'100, 1);
        player.ring(1, std::chrono::seconds(6));
        NotificationPlayer incoming;
        incoming.ring(1, std::chrono::seconds(6));
        std::vector<int16_t> actual(44'100 * 6);
        std::vector<int16_t> expected(actual.size());
        player.mix(actual, 44'100, 1);
        incoming.mix(expected, 44'100, 1);
        EXPECT_EQ(actual, expected);
        player.ring(1, std::chrono::seconds(30), Ringtone::Outgoing);
        player.play(NotificationSound::Message, 1);
        player.stop_ringing();
        actual.assign(96'000, 0);
        player.mix(actual, 48'000, 1);
        EXPECT_EQ(actual, render(NotificationSound::Message));
    }

    TEST(Notification, CancellingMidRingPreservesAnOrdinaryNotification) {
        NotificationPlayer player;
        player.ring(1, std::chrono::seconds(12));
        std::array<int16_t, 44'100> first{};
        player.mix(first, 44'100, 1);
        ASSERT_TRUE(std::ranges::any_of(first, [](auto sample) { return sample != 0; }));
        player.play(NotificationSound::Message, 1);
        player.stop_ringing();
        std::vector<int16_t> actual(96'000);
        player.mix(actual, 48'000, 1);
        EXPECT_EQ(actual, render(NotificationSound::Message));
        EXPECT_FALSE(player.playing());
    }

    TEST(Notification, OrdinaryNotificationsDoNotReplaceTheIncomingRingtone) {
        NotificationPlayer player;
        player.ring(1, std::chrono::seconds(12));
        player.play(NotificationSound::Message, 1);
        std::vector<int16_t> audio(44'100 * 7);
        player.mix(audio, 44'100, 1);
        EXPECT_TRUE(player.playing());
        EXPECT_TRUE(std::ranges::any_of(std::span(audio).subspan(235'140), [](auto sample) { return sample != 0; }));
        player.stop_ringing();
        std::array<int16_t, 480> quiet{};
        player.mix(quiet, 48'000, 1);
        EXPECT_TRUE(std::ranges::all_of(quiet, [](auto sample) { return sample == 0; }));
    }

    TEST(Notification, RingVolumeAndCompletePhrasesUseTheExistingDeviceRate) {
        for (const int rate : {8'000, 44'100, 48'000}) {
            NotificationPlayer full;
            NotificationPlayer quiet;
            EXPECT_EQ(full.ring(1, std::chrono::seconds(6)), std::chrono::milliseconds(5332));
            quiet.ring(0.25f, std::chrono::seconds(6));
            std::vector<int16_t> loud(rate * 6);
            std::vector<int16_t> soft(rate * 6);
            full.mix(loud, rate, 1);
            quiet.mix(soft, rate, 1);
            EXPECT_TRUE(std::ranges::any_of(loud, [](auto sample) { return sample != 0; }));
            for (size_t i = 0; i < loud.size(); ++i) EXPECT_NEAR(soft[i], loud[i] * 0.25, 1);
            EXPECT_TRUE(
                std::ranges::all_of(std::span(loud).subspan(rate * 11 / 2), [](auto sample) { return sample == 0; }));
        }
    }

    TEST(Notification, TooLittleTimeForTheRingtonePreservesOrdinaryNotificationAudio) {
        NotificationPlayer player;
        player.play(NotificationSound::Message, 1);
        EXPECT_EQ(player.ring(1, std::chrono::milliseconds(5331)), std::chrono::milliseconds::zero());
        std::vector<int16_t> audio(96'000);
        player.mix(audio, 48'000, 1);
        EXPECT_EQ(audio, render(NotificationSound::Message));
        EXPECT_FALSE(player.playing());
    }

    TEST(Notification, EmbeddedSamplesAndDurationsMatchTheWavSources) {
        for (const auto& [sound, name] : {std::pair{NotificationSound::ChannelJoin, "user_join.wav"},
                                          std::pair{NotificationSound::ChannelLeave, "user_leave.wav"},
                                          std::pair{NotificationSound::StreamJoin, "stream_user_joined.wav"},
                                          std::pair{NotificationSound::StreamLeave, "stream_user_left.wav"},
                                          std::pair{NotificationSound::StreamStart, "stream_started.wav"},
                                          std::pair{NotificationSound::StreamEnd, "stream_ended.wav"},
                                          std::pair{NotificationSound::MicrophoneMute, "mute.wav"},
                                          std::pair{NotificationSound::MicrophoneUnmute, "unmute.wav"},
                                          std::pair{NotificationSound::Deafen, "deafen.wav"},
                                          std::pair{NotificationSound::Undeafen, "undeafen.wav"},
                                          std::pair{NotificationSound::Message, "message.wav"}}) {
            const auto expected = wavPcm(name);
            ASSERT_FALSE(expected.empty());
            NotificationPlayer player;
            const auto duration = player.play(sound, 1);
            EXPECT_EQ(duration.count(), (expected.size() * 1000 + 44'099) / 44'100);
            EXPECT_GT(duration.count(), 100);
            EXPECT_LT(duration.count(), 2000);
            std::vector<int16_t> actual(expected.size());
            player.mix(actual, 44'100, 1);
            EXPECT_EQ(actual, expected);
            std::array<int16_t, 441> tail{};
            player.mix(tail, 44'100, 1);
            EXPECT_TRUE(std::ranges::all_of(tail, [](auto sample) { return sample == 0; }));
        }
    }
    TEST(SoundboardMixer, OwnsPCMAndResamplesToStereoWithoutChangingNotifications) {
        NotificationPlayer player;
        player.play_soundboard({1000, 2000, 3000, 4000}, 0.5f);
        std::array<int16_t, 4> stereo{};
        player.mix(stereo, 24000, 2);
        EXPECT_EQ(stereo, (std::array<int16_t, 4>{500, 500, 1500, 1500}));
        EXPECT_FALSE(player.playing());

        player.play(NotificationSound::Message, 1);
        player.play_soundboard(std::vector<int16_t>(480, 2000), 1);
        player.stop_soundboard();
        EXPECT_TRUE(player.playing());
        std::array<int16_t, 480> output{};
        player.mix(output, 48000, 1);
        const auto reference = render(NotificationSound::Message);
        EXPECT_TRUE(std::equal(output.begin(), output.end(), reference.begin()));
    }

    TEST(SoundboardMixer, VolumeChangesAndStopAffectCurrentClip) {
        NotificationPlayer player;
        player.play_soundboard(std::vector<int16_t>(1440, 10000), 1);
        std::array<int16_t, 480> output{};
        player.set_soundboard_volume(0.25f);
        player.mix(output, 48000, 1);
        EXPECT_TRUE(std::ranges::all_of(output, [](auto sample) { return sample == 2500; }));
        output.fill(0);
        player.set_soundboard_volume(0);
        player.mix(output, 48000, 1);
        EXPECT_TRUE(std::ranges::all_of(output, [](auto sample) { return sample == 0; }));
        player.stop_soundboard();
        EXPECT_FALSE(player.playing());
    }

    TEST(SoundboardMixer, ClipsSaturateAndRejectUnboundedOrInvalidInput) {
        NotificationPlayer player;
        player.play_soundboard({30000}, 1);
        std::array<int16_t, 1> output{10000};
        player.mix(output, 48000, 1);
        EXPECT_EQ(output[0], 32767);
        player.play_soundboard(std::vector<int16_t>(driscord::soundboard::kMaxSamples + 1, 1), 1);
        EXPECT_FALSE(player.playing());
        player.play_soundboard({1}, std::numeric_limits<float>::quiet_NaN());
        EXPECT_FALSE(player.playing());
    }
} // namespace
