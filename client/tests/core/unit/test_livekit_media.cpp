#include "api/audio/builtin_audio_processing_builder.h"
#include "api/audio_codecs/opus/audio_encoder_opus.h"
#include "api/create_modular_peer_connection_factory.h"
#include "api/enable_media_with_defaults.h"
#include "api/environment/environment_factory.h"
#include "api/jsep.h"
#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"
#include "environment.hpp"
#include "headless_audio.hpp"
#include "media/audio/devices/sysaudio_adm.hpp"
#include "media/audio/playback/notification_mixer.hpp"
#include "media/audio/playback/sinks.hpp"
#include "media/livekit_client_internal.hpp"
#include "media/livekit_tracks.hpp"
#include "media/peer_connection.hpp"
#include "media/runtime_internal.hpp"
#include "media/video/screen/capture.hpp"
#include "media/video/sinks.hpp"
#include "media_generators.hpp"
#include "p2p/base/port.h"
#ifdef DRISCORD_WEBRTC_OPUS_DRED
#include "api/audio/audio_frame.h"
#include "api/audio_codecs/audio_decoder_factory_template.h"
#include "api/audio_codecs/opus/audio_decoder_opus.h"
#include "api/neteq/default_neteq_factory.h"
#include "api/rtp_headers.h"
#include "modules/audio_coding/codecs/opus/audio_encoder_opus.h"
#include "system_wrappers/include/clock.h"
#endif
#include "modules/audio_coding/codecs/red/audio_encoder_copy_red.h"
#include "modules/congestion_controller/goog_cc/loss_based_bwe_v2.h"
#include "rtc_base/ssl_adapter.h"
#ifdef _WIN32
#include "rtc_base/win32_socket_init.h"
#endif
#include "video/config/encoder_stream_factory.h"
#include "wait_helpers.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <future>
#include <gtest/gtest.h>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <ranges>
#include <sstream>
#include <tuple>

namespace {
    using namespace driscord::media;
    using namespace std::chrono_literals;

    TEST(MigrationMixer, SelectsOneSessionPerBlockEvenWithCollidingSsrcAndLateRemoval) {
        class Source final : public webrtc::AudioMixer::Source {
        public:
            Source(uint64_t session, int16_t sample)
                : session(session)
                , sample(sample) {}

            int Ssrc() const override { return 7; }
            int PreferredSampleRate() const override { return 48'000; }
            AudioFrameInfo GetAudioFrameWithInfo(int rate, webrtc::AudioFrame* frame) override {
                ++pulls;
                frame->SetSampleRateAndChannelSize(rate);
                if (right) {
                    frame->SetLayoutAndNumChannels(webrtc::CHANNEL_LAYOUT_STEREO, 2);
                    auto data = frame->mutable_data(frame->samples_per_channel(), 2);
                    for (size_t i = 0; i < frame->samples_per_channel(); ++i) {
                        data[2 * i] = sample;
                        data[2 * i + 1] = *right;
                    }
                } else {
                    frame->SetLayoutAndNumChannels(webrtc::CHANNEL_LAYOUT_MONO, 1);
                    std::fill_n(frame->mutable_data(), frame->samples_per_channel(), sample);
                }
                if (session)
                    detail::identify_playback_source(session);
                if (on_pull)
                    on_pull();
                return AudioFrameInfo::kNormal;
            }

            uint64_t session;
            int16_t sample;
            std::optional<int16_t> right;
            int pulls = 0;
            std::function<void()> on_pull;
        };

        auto selection = std::make_shared<detail::PlaybackSelection>();
        auto sounds = std::make_shared<NotificationPlayer>();
        const auto a = selection->new_session();
        const auto b = selection->new_session();
        Source voice(a, 1000), screen(a, 2000), standby(b, -4000);
        auto mixer = detail::notification_mixer(sounds, selection);
        ASSERT_TRUE(mixer->AddSource(&voice));
        ASSERT_TRUE(mixer->AddSource(&screen));
        ASSERT_TRUE(mixer->AddSource(&standby));
        webrtc::AudioFrame frame;
        auto mix = [&] {
            mixer->Mix(1, &frame);
            return frame.data()[frame.samples_per_channel() - 1];
        };

        selection->select(a);
        voice.on_pull = [&] { selection->release(a); };
        EXPECT_NEAR(mix(), 3000, 5);
        EXPECT_EQ(mix(), 0);
        sounds->play_soundboard(std::vector<int16_t>(480, 700), 1);
        EXPECT_EQ(mix(), 700);
        selection->select(b);
        EXPECT_NEAR(mix(), -4000, 5);
        EXPECT_EQ(voice.pulls, 4);
        EXPECT_EQ(screen.pulls, 4);
        EXPECT_EQ(standby.pulls, 4);

        // A watched stereo screen must keep its channels when voice is upmixed.
        voice.on_pull = {};
        screen.right = -2000;
        selection->select(a);
        mixer->Mix(2, &frame);
        ASSERT_EQ(frame.num_channels(), 2U);
        ASSERT_EQ(frame.samples_per_channel(), kFramesPer10ms);
        EXPECT_NEAR(frame.data()[2 * kFramesPer10ms - 2], 3000, 5);
        EXPECT_NEAR(frame.data()[2 * kFramesPer10ms - 1], -1000, 5);

        mixer->RemoveSource(&voice);
        mixer->RemoveSource(&screen);
        selection->select(b);
        standby.session = 0;
        EXPECT_EQ(mix(), 0) << "A detached track must not inherit its previous binding";
        mixer->RemoveSource(&standby);
    }

    bool dynacast(const livekit::SubscribedQualityUpdate& update,
                  const livekit_config::Publication& policy,
                  int width,
                  int height,
                  std::vector<webrtc::RtpEncodingParameters>& encodings,
                  VideoBitrateMode mode = kDefaultVideoBitrateMode,
                  std::string_view codec = {},
                  const handlers::ChannelMedia& media = {}) {
        const bool toggled = detail::apply_dynacast(update, policy, encodings, codec);
        return detail::apply_video_bitrate(policy, width, height, encodings, mode, codec, media) || toggled;
    }

    livekit::ParticipantInfo participant() {
        livekit::ParticipantInfo result;
        result.set_sid("PA_alice");
        result.set_identity("alice");
        result.set_version(1);
        result.set_state(livekit::ParticipantInfo::ACTIVE);
        for (const auto& policy : livekit_config::kPublications) {
            auto* track = result.add_tracks();
            track->set_sid("TR_" + std::to_string(policy.source));
            track->set_type(policy.type);
            track->set_source(policy.source);
        }
        return result;
    }

    TEST(PublisherNegotiation, CoalescesOffersAndKeepsRemovalPendingUntilItsAnswer) {
        detail::PublisherNegotiation negotiation;
        detail::PublisherNegotiation::Offer publication;
        EXPECT_FALSE(negotiation.started());
        EXPECT_FALSE(negotiation.accepts_answer(0));
        EXPECT_FALSE(negotiation.acknowledged(publication));
        const auto first = negotiation.begin_offer();
        ASSERT_TRUE(first);
        negotiation.include(publication);
        EXPECT_TRUE(negotiation.started());
        EXPECT_TRUE(negotiation.pending(*first));
        // Answers are rejected until the local offer has been sent.
        EXPECT_FALSE(negotiation.accepts_answer(*first));
        EXPECT_FALSE(negotiation.accept_answer(*first));
        negotiation.mark_offer_sent(*first);
        EXPECT_TRUE(negotiation.accepts_answer(*first));
        EXPECT_TRUE(negotiation.accepts_answer(0));
        EXPECT_FALSE(negotiation.accepts_answer(*first + 1));
        // Accepting an answer consumes the slot so a duplicate answer before completion is rejected.
        EXPECT_EQ(negotiation.accept_answer(*first, "v=0\r\nanswer-1"), first);
        EXPECT_FALSE(negotiation.accepts_answer(*first));
        EXPECT_FALSE(negotiation.accept_answer(*first, "v=0\r\nanswer-1"));
        EXPECT_FALSE(negotiation.accept_answer(0, "v=0\r\nanswer-1"));
        EXPECT_FALSE(negotiation.begin_offer());
        EXPECT_FALSE(negotiation.begin_offer());
        EXPECT_EQ(negotiation.answer_applied(*first + 1), detail::PublisherNegotiation::AnswerResult::Ignored);
        EXPECT_EQ(negotiation.answer_applied(*first), detail::PublisherNegotiation::AnswerResult::NegotiateAgain);
        EXPECT_TRUE(negotiation.acknowledged(publication));
        EXPECT_FALSE(negotiation.pending(*first));
        EXPECT_FALSE(negotiation.accepts_answer(*first));

        negotiation.removing(publication);
        EXPECT_FALSE(negotiation.acknowledged(publication));
        const auto removal = negotiation.begin_offer();
        ASSERT_TRUE(removal);
        EXPECT_GT(*removal, *first);
        negotiation.include(publication);
        negotiation.mark_offer_sent(*removal);
        EXPECT_FALSE(negotiation.acknowledged(publication));
        EXPECT_FALSE(negotiation.accepts_answer(*first));
        // A delayed wire-id-0 copy of answer-1 must not be accepted for the next offer,
        // while a distinct wire-id-0 answer for removal is accepted.
        EXPECT_FALSE(negotiation.accepts_answer(0, "v=0\r\nanswer-1"));
        EXPECT_FALSE(negotiation.accept_answer(0, "v=0\r\nanswer-1"));
        EXPECT_EQ(negotiation.accept_answer(0, "v=0\r\nanswer-2"), removal);
        EXPECT_EQ(negotiation.answer_applied(*first), detail::PublisherNegotiation::AnswerResult::Ignored);
        EXPECT_EQ(negotiation.answer_applied(*removal), detail::PublisherNegotiation::AnswerResult::Applied);
        EXPECT_TRUE(negotiation.acknowledged(publication));
    }

    TEST(PublisherNegotiation, ResumeRetainsPublicationHistoryAndSupersedesThePendingAnswer) {
        detail::PublisherNegotiation negotiation;
        detail::PublisherNegotiation::Offer publication;
        const auto first = negotiation.begin_offer();
        ASSERT_TRUE(first);
        negotiation.include(publication);
        negotiation.mark_offer_sent(*first);
        const auto accepted_wire_zero = negotiation.accept_answer(0, "v=0\r\npre-resume");
        ASSERT_EQ(accepted_wire_zero, first);
        EXPECT_FALSE(negotiation.accept_answer(0, "v=0\r\npre-resume"));
        EXPECT_FALSE(negotiation.begin_offer());
        negotiation.resume();
        EXPECT_FALSE(negotiation.accepts_answer(*first));
        EXPECT_FALSE(negotiation.expects_local(*accepted_wire_zero));
        EXPECT_EQ(negotiation.answer_applied(*accepted_wire_zero), detail::PublisherNegotiation::AnswerResult::Ignored);
        const auto resumed = negotiation.begin_offer();
        ASSERT_TRUE(resumed);
        EXPECT_GT(*resumed, *first);
        negotiation.include(publication);
        negotiation.mark_offer_sent(*resumed);
        EXPECT_FALSE(negotiation.pending(*first));
        EXPECT_FALSE(negotiation.accepts_answer(*first));
        EXPECT_FALSE(negotiation.expects_local(*accepted_wire_zero));
        EXPECT_EQ(negotiation.answer_applied(*accepted_wire_zero), detail::PublisherNegotiation::AnswerResult::Ignored);
        EXPECT_FALSE(negotiation.stable());
        EXPECT_FALSE(negotiation.acknowledged(publication));
        EXPECT_TRUE(negotiation.accepts_answer(*resumed));
        EXPECT_EQ(negotiation.accept_answer(*resumed, "v=0\r\npost-resume"), resumed);
        EXPECT_TRUE(negotiation.expects_local(*resumed));
        EXPECT_EQ(negotiation.answer_applied(*resumed), detail::PublisherNegotiation::AnswerResult::Applied);
        EXPECT_TRUE(negotiation.acknowledged(publication));
    }

    TEST(PublisherNegotiation, WireZeroRejectsEarlierAppliedAnswersAcrossSubsequentNegotiations) {
        detail::PublisherNegotiation negotiation;
        const auto offer1 = negotiation.begin_offer();
        ASSERT_TRUE(offer1);
        negotiation.mark_offer_sent(*offer1);
        ASSERT_EQ(negotiation.accept_answer(0, "v=0\r\nanswer-A"), offer1);
        EXPECT_EQ(negotiation.answer_applied(*offer1), detail::PublisherNegotiation::AnswerResult::Applied);

        const auto offer2 = negotiation.begin_offer();
        ASSERT_TRUE(offer2);
        negotiation.mark_offer_sent(*offer2);
        EXPECT_FALSE(negotiation.accept_answer(0, "v=0\r\nanswer-A"));
        ASSERT_EQ(negotiation.accept_answer(0, "v=0\r\nanswer-B"), offer2);
        EXPECT_EQ(negotiation.answer_applied(*offer2), detail::PublisherNegotiation::AnswerResult::Applied);

        const auto offer3 = negotiation.begin_offer();
        ASSERT_TRUE(offer3);
        negotiation.mark_offer_sent(*offer3);
        // Delayed wire-zero copy of earlier answer A (not just B) must be rejected.
        EXPECT_FALSE(negotiation.accepts_answer(0, "v=0\r\nanswer-A"));
        EXPECT_FALSE(negotiation.accept_answer(0, "v=0\r\nanswer-A"));
        EXPECT_FALSE(negotiation.accept_answer(0, "v=0\r\nanswer-B"));
        ASSERT_EQ(negotiation.accept_answer(0, "v=0\r\nanswer-C"), offer3);
        EXPECT_EQ(negotiation.answer_applied(*offer3), detail::PublisherNegotiation::AnswerResult::Applied);
    }

    TEST(SubscriberNegotiation, ResetRejectsDelayedSuccessAndFailureAcrossRepeatedWireIdZero) {
        detail::SubscriberNegotiation negotiation;
        auto make_desc = [](std::string_view type, std::string_view sdp, std::uint32_t id = 0) {
            livekit::SessionDescription desc;
            desc.set_type(std::string(type));
            desc.set_sdp(std::string(sdp));
            desc.set_id(id);
            return desc;
        };

        negotiation.enqueue(make_desc("offer", "offer-1", 0));
        const auto* first = negotiation.begin_next();
        ASSERT_NE(first, nullptr);
        const std::uint32_t serial1 = first->serial;
        EXPECT_TRUE(negotiation.expects(serial1));
        EXPECT_TRUE(negotiation.complete_active(serial1, make_desc("answer", "answer-1", 0)));
        EXPECT_TRUE(negotiation.idle());

        // Start offer 2 (wire id 0) and queue offer 3 behind it, then reset in-flight state as on disconnect/resume.
        negotiation.enqueue(make_desc("offer", "offer-2", 0));
        negotiation.enqueue(make_desc("offer", "offer-3", 0));
        const auto* second = negotiation.begin_next();
        ASSERT_NE(second, nullptr);
        const std::uint32_t serial2 = second->serial;
        EXPECT_GT(serial2, serial1);
        EXPECT_TRUE(negotiation.expects(serial2));

        negotiation.reset_in_flight();
        EXPECT_TRUE(negotiation.idle());
        EXPECT_FALSE(negotiation.expects(serial2));
        EXPECT_FALSE(negotiation.complete_active(serial2, make_desc("answer", "stale-answer-2", 0)));
        EXPECT_FALSE(negotiation.drop_active(serial2));
        // SyncState pair remains the last completed (offer-1, answer-1).
        EXPECT_EQ(negotiation.last_offer().sdp(), "offer-1");
        EXPECT_EQ(negotiation.last_answer().sdp(), "answer-1");

        // Start replacement offer 4 after resume with the SAME wire id 0; its local serial must differ from serial2,
        // and any delayed completion or failure callback carrying serial2 must remain rejected.
        negotiation.enqueue(make_desc("offer", "offer-4", 0));
        const auto* replacement = negotiation.begin_next();
        ASSERT_NE(replacement, nullptr);
        const std::uint32_t serial4 = replacement->serial;
        EXPECT_GT(serial4, serial2);
        EXPECT_FALSE(negotiation.expects(serial2));
        EXPECT_FALSE(negotiation.complete_active(serial2, make_desc("answer", "stale-answer-2", 0)));
        EXPECT_FALSE(negotiation.drop_active(serial2));
        EXPECT_TRUE(negotiation.expects(serial4));
        EXPECT_EQ(negotiation.active_wire_id(), 0u);
        EXPECT_TRUE(negotiation.complete_active(serial4, make_desc("answer", "answer-4", 0)));
        EXPECT_EQ(negotiation.last_offer().sdp(), "offer-4");
        EXPECT_EQ(negotiation.last_answer().sdp(), "answer-4");
    }

    TEST(LiveKitTracks, PreviewNamespaceOnlyAdmitsTheBoundSourceAndNeverCreatesMediaTracks) {
        const std::string identity = "preview:PA_alice:0123456789abcdef0123456789abcdef";
        EXPECT_TRUE(detail::preview_identity_targets(identity, "PA_alice"));
        EXPECT_FALSE(detail::preview_identity_targets(identity, "PA_other"));
        EXPECT_FALSE(detail::preview_identity_targets(identity + "a", "PA_alice"));
        EXPECT_FALSE(detail::preview_identity_targets("preview:PA_alice:wrong", "PA_alice"));
        EXPECT_FALSE(detail::preview_identity_targets("alice", "PA_alice"));
        auto auxiliary = participant();
        auxiliary.set_identity(identity);
        detail::LiveKitTracks tracks;
        tracks.update(auxiliary, "PA_me");
        EXPECT_TRUE(tracks.all().empty());
        EXPECT_FALSE(tracks.active(identity));
        EXPECT_FALSE(tracks.streaming(identity));
    }

    TEST(PreviewTransport, RequestsOneSnapshotPerDetachedScreenViewerLeaseAfterDemand) {
        std::vector<std::string> events;
        detail::PreviewTransport transport(
            LiveKitClient::Mode::Call,
            {.on_preview_demand = [&](bool on) { events.emplace_back(on ? "on" : "off"); },
             .on_preview_snapshot_requested = [&] { events.emplace_back("snapshot"); }});
        detail::LiveKitTracks tracks;
        tracks.update(participant(), "PA_pub");
        auto now = detail::PreviewTransport::Clock::now();
        const auto request = [&](const std::string& identity,
                                 const std::string& sid,
                                 bool can_send = true,
                                 const std::string& activity = {}) {
            livekit::DataPacket packet;
            packet.set_participant_identity(identity);
            auto* user = packet.mutable_user();
            user->set_participant_sid(sid);
            user->set_topic("driscord.preview.request.v2" + activity);
            user->set_payload("\1");
            transport.receive_data(packet.SerializeAsString(), true, "PA_pub", tracks, can_send, now);
        };
        const std::string first = "preview:PA_pub:0123456789abcdef0123456789abcdef";
        const std::string second = "preview:PA_pub:0123456789abcdef0123456789abcdee";
        request("preview:PA_other:0123456789abcdef0123456789abcdef", "PA_wrong");
        request(first, "");
        request(first, "PA_one", false);
        transport.set_activity_sources({"game"}, true, "PA_pub", tracks, now);
        request(first + ":game", "PA_game", true, ":game");
        EXPECT_TRUE(events.empty());
        request(first, "PA_one");
        request(first, "PA_one");
        request("alice", "PA_alice");
        request(second, "PA_two");
        EXPECT_EQ(events, (std::vector<std::string>{"on", "snapshot", "snapshot"}));
        events.clear();

        // The channel is not open yet. Neither a tick nor a lease renewal should spin up the encoder again.
        transport.submit_preview_snapshot("frame", true, "PA_pub", tracks, now);
        now += 1s;
        transport.tick(true, "PA_pub", tracks, now);
        request(first, "PA_one");
        EXPECT_TRUE(events.empty());
        request(first, "PA_replaced");
        transport.participant_disconnected(first, "PA_one");
        request(first, "PA_replaced");
        EXPECT_EQ(events, (std::vector<std::string>{"snapshot"}));
        events.clear();

        // A renewal arriving at expiry can precede the usual cleanup tick.
        now += livekit_config::kPreviewLease;
        request(first, "PA_replaced");
        EXPECT_EQ(events, (std::vector<std::string>{"snapshot"}));
        transport.stop_screen_share(true, "PA_pub", tracks, now);
        transport.submit_preview_snapshot("late", true, "PA_pub", tracks, now);
        EXPECT_EQ(events, (std::vector<std::string>{"snapshot", "off"}));
    }

    TEST(LiveKitTracks, SnapshotsVersionsMuteDisconnectAndPackedMsid) {
        detail::LiveKitTracks tracks;
        auto alice = participant();
        tracks.update(alice, "PA_me");
        ASSERT_EQ(tracks.all().size(), 4u);
        const std::string sid = alice.tracks(0).sid();
        const std::array streams{"PA_alice|" + sid};
        ASSERT_NE(tracks.resolve(streams, "stale-reused-track-id"), nullptr);
        EXPECT_EQ(tracks.resolve(streams, "stale-reused-track-id")->identity, "alice");
        EXPECT_EQ(tracks.resolve(std::array{std::string("PA_other|") + sid}, sid), nullptr);
        EXPECT_EQ(tracks.resolve(std::array{std::string("PA_alice|TR_missing")}, sid), nullptr);
        ASSERT_NE(tracks.resolve(std::array{std::string("PA_alice")}, sid), nullptr);
        alice.set_version(2);
        alice.mutable_tracks(0)->set_muted(true);
        alice.mutable_tracks()->RemoveLast();
        tracks.update(alice, "PA_me");
        EXPECT_EQ(tracks.all().size(), 3u);
        EXPECT_TRUE(tracks.find(sid)->info.muted());
        tracks.update(participant(), "PA_me");
        EXPECT_EQ(tracks.all().size(), 3u);
        EXPECT_FALSE(tracks.update(participant(), "PA_me"));
        alice.set_version(3);
        alice.set_state(livekit::ParticipantInfo::DISCONNECTED);
        EXPECT_TRUE(tracks.update(alice, "PA_me"));
        EXPECT_FALSE(tracks.update(participant(), "PA_me"));
        alice.set_version(4);
        alice.set_state(livekit::ParticipantInfo::ACTIVE);
        EXPECT_FALSE(tracks.update(alice, "PA_me"));
        EXPECT_TRUE(tracks.all().empty());
        auto self = participant();
        self.set_sid("PA_me");
        self.set_identity("me");
        EXPECT_TRUE(tracks.update(self, "PA_me"));
        EXPECT_TRUE(tracks.all().empty());
        EXPECT_TRUE(tracks.active("me"));
    }

    TEST(LiveKitTracks, ActivityPreviewIdentityBindsOneSourceAndRequiresTheCurrentParticipantSid) {
        const std::string identity = "preview:PA_alice:0123456789abcdef0123456789abcdef";
        const auto activity = identity + ":activity_a";
        EXPECT_TRUE(detail::preview_identity_targets(activity, "PA_alice", "activity_a"));
        EXPECT_FALSE(detail::preview_identity_targets(activity, "PA_alice"));
        EXPECT_FALSE(detail::preview_identity_targets(identity, "PA_alice", "activity_a"));
        EXPECT_FALSE(detail::preview_identity_targets(activity, "PA_alice", "activity_b"));
        EXPECT_FALSE(detail::preview_identity_targets(activity, "PA_other", "activity_a"));
        EXPECT_FALSE(detail::preview_identity_targets(activity + ":extra", "PA_alice", "activity_a:extra"));
        EXPECT_FALSE(detail::valid_preview_activity({}));
        EXPECT_FALSE(detail::valid_preview_activity(std::string(65, 'a')));
        EXPECT_TRUE(detail::valid_preview_activity(std::string(64, 'a')));
        EXPECT_FALSE(detail::valid_preview_activity("activity:a"));
        EXPECT_FALSE(detail::valid_preview_activity("activity.a"));
        auto alice = participant();
        alice.clear_tracks();
        detail::LiveKitTracks tracks;
        ASSERT_TRUE(tracks.update(alice, "PA_me"));
        EXPECT_TRUE(tracks.active("alice", "PA_alice"));
        EXPECT_FALSE(tracks.streaming("alice"));
        EXPECT_FALSE(tracks.active("alice", "PA_old"));
        alice.set_version(2);
        alice.set_state(livekit::ParticipantInfo::DISCONNECTED);
        ASSERT_TRUE(tracks.update(alice, "PA_me"));
        EXPECT_FALSE(tracks.active("alice", "PA_alice"));
    }

    TEST(ScreenCodecSwitch, OnlyTheRemovalAnswerStartsH264AndOneFrameConfirmsIt) {
        using Switch = detail::ScreenCodecSwitch;
        const Switch::Clock::time_point start{};
        Switch fallback(start);
        EXPECT_TRUE(fallback.removing());
        EXPECT_FALSE(fallback.answered(start));
        EXPECT_FALSE(fallback.use_h264());
        fallback.receiver_removed();
        EXPECT_TRUE(fallback.removing());
        EXPECT_TRUE(fallback.answered(start));
        EXPECT_FALSE(fallback.removing());
        EXPECT_TRUE(fallback.use_h264());
        EXPECT_FALSE(fallback.update(start, true, true));
        EXPECT_TRUE(fallback.settled());
        EXPECT_FALSE(fallback.update(start + 2 * livekit_config::kNegotiationTimeout, true, false));
        EXPECT_TRUE(fallback.use_h264());
    }

    TEST(ScreenCodecSwitch, SilentBackupReturnsToHybridOnceAndIgnoresHiddenTime) {
        using Switch = detail::ScreenCodecSwitch;
        const Switch::Clock::time_point start{};
        const auto timeout = livekit_config::kNegotiationTimeout;
        Switch fallback(start);
        fallback.receiver_removed();
        ASSERT_TRUE(fallback.answered(start));
        EXPECT_FALSE(fallback.update(start + timeout, false, false));
        EXPECT_FALSE(fallback.update(start + timeout, true, false));
        EXPECT_TRUE(fallback.update(start + 2 * timeout, true, false));
        EXPECT_TRUE(fallback.removing());
        fallback.receiver_removed();
        EXPECT_TRUE(fallback.answered(start + 2 * timeout));
        EXPECT_FALSE(fallback.use_h264());
        EXPECT_TRUE(fallback.settled());
        EXPECT_FALSE(fallback.update(start + 4 * timeout, true, false));
    }

    TEST(ScreenCodecSwitch, CodecRejectionRetriesOnlyTheBackupSubscription) {
        using Switch = detail::ScreenCodecSwitch;
        const Switch::Clock::time_point start{};
        Switch fallback(start);
        EXPECT_FALSE(fallback.reject_h264(start));
        fallback.receiver_removed();
        ASSERT_TRUE(fallback.answered(start));
        ASSERT_TRUE(fallback.reject_h264(start));
        EXPECT_TRUE(fallback.removing());
        fallback.receiver_removed();
        EXPECT_TRUE(fallback.answered(start));
        EXPECT_FALSE(fallback.use_h264());
        EXPECT_FALSE(fallback.reject_h264(start));
    }

    TEST(ScreenCodecSwitch, MissingRemovalOrResumeCannotBlockSubscription) {
        using Switch = detail::ScreenCodecSwitch;
        const Switch::Clock::time_point start{};
        for (const bool resume : {true, false}) {
            Switch fallback(start);
            if (resume)
                fallback.resumed(start);
            else
                EXPECT_TRUE(fallback.update(start + livekit_config::kNegotiationTimeout, false, false));
            EXPECT_FALSE(fallback.removing());
            EXPECT_FALSE(fallback.use_h264());
            fallback.receiver_removed();
            EXPECT_FALSE(fallback.answered(start));
        }
    }

    TEST(ScreenCodecSwitch, CodecRejectionBeforeReceiverCreationRollsBackImmediately) {
        using Switch = detail::ScreenCodecSwitch;
        const Switch::Clock::time_point start{};
        // Overload switch after removal answer, rejected before a replacement receiver exists.
        Switch switched(start);
        switched.receiver_removed();
        ASSERT_TRUE(switched.answered(start));
        ASSERT_TRUE(switched.reject_h264(start, /*has_receiver=*/false));
        EXPECT_FALSE(switched.removing());
        EXPECT_FALSE(switched.use_h264());
        EXPECT_TRUE(switched.settled());

        // Inherited H.264 subscription rejected before receiver creation rolls back immediately.
        Switch inherited = Switch::inherited_h264(start);
        EXPECT_FALSE(inherited.removing());
        EXPECT_TRUE(inherited.use_h264());
        EXPECT_FALSE(inherited.settled());
        ASSERT_TRUE(inherited.reject_h264(start, /*has_receiver=*/false));
        EXPECT_FALSE(inherited.removing());
        EXPECT_FALSE(inherited.use_h264());
        EXPECT_TRUE(inherited.settled());
    }

    TEST(ScreenCodecSwitch, StaleOrUnconfirmedFramesCannotSettleH264) {
        using Switch = detail::ScreenCodecSwitch;
        const Switch::Clock::time_point start{10s};
        const auto timeout = livekit_config::kNegotiationTimeout;
        Switch fallback(start);
        fallback.receiver_removed();
        ASSERT_TRUE(fallback.answered(start + 1s, /*min_receiver_gen=*/5));
        EXPECT_FALSE(fallback.is_replacement_receiver(4));
        EXPECT_FALSE(fallback.is_replacement_receiver(5));
        EXPECT_TRUE(fallback.is_replacement_receiver(6));
        EXPECT_FALSE(fallback.frame_after_start(start));
        EXPECT_TRUE(fallback.frame_after_start(start + 1s));
        EXPECT_TRUE(fallback.frame_after_start(start + 2s));
        // Unconfirmed HYBRIDTILE1 frames must never settle H.264; timeout rolls back.
        EXPECT_FALSE(fallback.update(start + 1s + timeout / 2, true, /*confirmed_h264=*/false, true));
        EXPECT_FALSE(fallback.settled());
        EXPECT_TRUE(fallback.update(start + 1s + timeout, true, /*confirmed_h264=*/false, true));
        EXPECT_TRUE(fallback.removing());
        EXPECT_FALSE(fallback.use_h264());
    }

    TEST(ReceiveCodecPolicy, AvoidHybridTileIsolatesHybridScreensHonorsRollbackAndGuardsModeZeroH264) {
        auto make_codec = [](const char* name, int pt, std::map<std::string, std::string> params = {}) {
            webrtc::RtpCodecCapability codec;
            codec.kind = webrtc::MediaType::VIDEO;
            codec.name = name;
            codec.preferred_payload_type = pt;
            codec.parameters = std::move(params);
            return codec;
        };
        auto make_screen = [](const char* sid, std::initializer_list<const char*> mimes) {
            LiveKitTrack track;
            track.participant_sid = "PA_alice";
            track.identity = "alice";
            track.info.set_sid(sid);
            track.info.set_type(livekit::VIDEO);
            track.info.set_source(livekit::SCREEN_SHARE);
            for (const char* mime : mimes) track.info.add_codecs()->set_mime_type(mime);
            return track;
        };

        const std::vector<webrtc::RtpCodecCapability> caps{
            make_codec("AV1", 96),
            make_codec("H264", 98, {{"packetization-mode", "1"}, {"profile-level-id", "42e01f"}}),
            make_codec("rtx", 99, {{"apt", "98"}}),
            make_codec("HYBRIDTILE1", 102),
        };
        const detail::ReceiveCodecPolicy policy{
            .preferred_receive_codec = std::nullopt,
            .prefer_h264_for_av1 = false,
            .can_hybrid_tile = true,
            .avoid_hybrid_tile = true,
        };

        // Screen B (HYBRIDTILE1 + H264) inherits H.264 while avoid_hybrid_tile is true.
        const auto screen_b = make_screen("TR_B", {"video/HYBRIDTILE1", "video/H264"});
        auto inherited = detail::ScreenCodecSwitch::inherited_h264({});
        const auto b_h264 = detail::select_receive_video_codecs(caps, &screen_b, &inherited, policy);
        ASSERT_FALSE(b_h264.empty());
        EXPECT_EQ(b_h264.front().name, "H264");
        EXPECT_TRUE(std::ranges::none_of(b_h264, [](const auto& c) { return c.name == "HYBRIDTILE1"; }));

        // Per-publication rollback on Screen B overrides call-wide avoid_hybrid_tile.
        ASSERT_TRUE(inherited.reject_h264({}, /*has_receiver=*/false));
        const auto b_rolled_back = detail::select_receive_video_codecs(caps, &screen_b, &inherited, policy);
        ASSERT_FALSE(b_rolled_back.empty());
        EXPECT_EQ(b_rolled_back.front().name, "HYBRIDTILE1");

        // Unrelated AV1 + H264 Screen C is NOT forced to H.264 by avoid_hybrid_tile.
        const auto screen_c = make_screen("TR_C", {"video/AV1", "video/H264"});
        const auto c_codecs = detail::select_receive_video_codecs(caps, &screen_c, nullptr, policy);
        ASSERT_FALSE(c_codecs.empty());
        EXPECT_EQ(c_codecs.front().name, "AV1");

        // Mode-0-only H.264 capabilities are stripped by order_video_codecs; never emit an H.264-less filtered list.
        const std::vector<webrtc::RtpCodecCapability> mode0_only_caps{
            make_codec("H264", 98, {{"packetization-mode", "0"}, {"profile-level-id", "42e01f"}}),
            make_codec("rtx", 99, {{"apt", "98"}}),
            make_codec("red", 100),
            make_codec("HYBRIDTILE1", 102),
        };
        auto active_switch = detail::ScreenCodecSwitch::inherited_h264({});
        const auto fallback_caps =
            detail::select_receive_video_codecs(mode0_only_caps, &screen_b, &active_switch, policy);
        ASSERT_FALSE(fallback_caps.empty());
        EXPECT_EQ(fallback_caps.front().name, "HYBRIDTILE1");
    }

    TEST(LiveKitTracks, WatchFollowsTheIdentityAcrossConnectionsAndIncludesFutureScreenAudio) {
        detail::LiveKitTracks tracks;
        tracks.watch("alice", true);
        tracks.update(participant(), "PA_me");
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_TRUE(tracks.wanted(track));
        }
        tracks.watch("alice", false);
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_EQ(tracks.wanted(track),
                      track.info.source() == livekit::MICROPHONE || track.info.source() == livekit::CAMERA);
        }
        tracks.watch("alice", true);
        auto next = participant();
        next.set_sid("PA_next");
        tracks.update(next, "PA_me");
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_TRUE(tracks.wanted(track));
        }
    }

    TEST(LiveKitTracks, DisabledCameraOverridesWatchAndSurvivesReplacementWithoutAffectingOtherSources) {
        detail::LiveKitTracks tracks;
        tracks.set_camera_disabled("alice", true);
        tracks.watch("alice", true);
        tracks.watch_video("alice", true);
        auto alice = participant();
        ASSERT_TRUE(tracks.update(alice, "PA_me"));
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_EQ(tracks.wanted(track), track.info.source() != livekit::CAMERA);
        }

        alice.set_sid("PA_next");
        for (auto& track : *alice.mutable_tracks()) track.set_sid("next_" + track.sid());
        ASSERT_TRUE(tracks.update(alice, "PA_me"));
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_EQ(tracks.wanted(track), track.info.source() != livekit::CAMERA);
        }

        tracks.set_camera_disabled("alice", false);
        for (const auto& [sid, track] : tracks.all()) EXPECT_TRUE(tracks.wanted(track));
    }

    TEST(LiveKitTracks, ReplacingTheParticipantSidRetiresOldTracksAndPreservesWatch) {
        for (const int64_t joined_at : {10, 20}) {
            SCOPED_TRACE(joined_at);
            detail::LiveKitTracks tracks;
            auto old = participant();
            old.set_joined_at(10);
            old.set_version(50);
            ASSERT_TRUE(tracks.update(old, "PA_me"));
            tracks.watch("alice", true);

            auto next = participant();
            next.set_sid("PA_next");
            next.set_joined_at(joined_at);
            for (auto& track : *next.mutable_tracks()) track.set_sid("next_" + track.sid());
            ASSERT_TRUE(tracks.update(next, "PA_me"));

            EXPECT_EQ(tracks.all().size(), next.tracks_size());
            EXPECT_FALSE(tracks.active("alice", old.sid()));
            EXPECT_TRUE(tracks.active("alice", next.sid()));
            EXPECT_TRUE(tracks.streaming("alice"));
            for (const auto& track : old.tracks()) {
                EXPECT_EQ(tracks.find(track.sid()), nullptr);
                EXPECT_EQ(tracks.resolve(std::array{old.sid() + "|" + track.sid()}, track.sid()), nullptr);
            }
            for (const auto& track : next.tracks()) {
                const auto* current = tracks.find(track.sid());
                ASSERT_NE(current, nullptr);
                EXPECT_TRUE(tracks.wanted(*current));
                EXPECT_TRUE(tracks.watched(*current));
            }

            old.set_version(100);
            EXPECT_FALSE(tracks.update(old, "PA_me"));
            old.set_state(livekit::ParticipantInfo::DISCONNECTED);
            EXPECT_TRUE(tracks.update(old, "PA_me"));
            EXPECT_EQ(tracks.all().size(), next.tracks_size());
            EXPECT_TRUE(tracks.active("alice", next.sid()));
            for (const auto& track : next.tracks()) EXPECT_TRUE(tracks.wanted(*tracks.find(track.sid())));
        }
    }

    TEST(LiveKitTracks, OlderConnectionCannotReplaceTheLatestIdentityEvenAfterItDisconnects) {
        detail::LiveKitTracks tracks;
        auto latest = participant();
        latest.set_sid("PA_latest");
        latest.set_joined_at(20);
        for (auto& track : *latest.mutable_tracks()) track.set_sid("latest_" + track.sid());
        ASSERT_TRUE(tracks.update(latest, "PA_me"));
        tracks.watch("alice", true);

        auto old = participant();
        old.set_joined_at(10);
        old.set_version(100);
        EXPECT_FALSE(tracks.update(old, "PA_me"));
        EXPECT_EQ(tracks.all().size(), latest.tracks_size());
        EXPECT_FALSE(tracks.active("alice", old.sid()));
        for (const auto& track : old.tracks()) EXPECT_EQ(tracks.find(track.sid()), nullptr);

        latest.set_version(2);
        latest.set_state(livekit::ParticipantInfo::DISCONNECTED);
        ASSERT_TRUE(tracks.update(latest, "PA_me"));
        EXPECT_FALSE(tracks.update(old, "PA_me"));
        EXPECT_TRUE(tracks.all().empty());
        EXPECT_FALSE(tracks.active("alice"));
    }

    TEST(LiveKitTracks, VideoWatchNeverSubscribesScreenAudioAndNormalWatchRemainsIndependent) {
        detail::LiveKitTracks tracks;
        tracks.update(participant(), "PA_me");
        tracks.watch_video("alice", true);
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_EQ(tracks.wanted(track), track.info.source() != livekit::SCREEN_SHARE_AUDIO);
            EXPECT_FALSE(tracks.watched(track));
        }
        tracks.watch("alice", true);
        for (const auto& [sid, track] : tracks.all()) EXPECT_TRUE(tracks.wanted(track));
        tracks.watch_video("alice", false);
        for (const auto& [sid, track] : tracks.all()) EXPECT_TRUE(tracks.wanted(track));
        tracks.watch("alice", false);
        for (const auto& [sid, track] : tracks.all())
            EXPECT_EQ(tracks.wanted(track),
                      track.info.source() == livekit::MICROPHONE || track.info.source() == livekit::CAMERA);
    }

    TEST(LiveKitTracks, VideoWatchRetainsIntentUntilPublicationAndDoesNotRestoreReleasedIntent) {
        detail::LiveKitTracks tracks;
        tracks.watch_video("alice", true);
        tracks.watch_video("released", true);
        tracks.watch_video("released", false);
        auto alice = participant();
        alice.clear_tracks();
        ASSERT_TRUE(tracks.update(alice, "PA_me"));
        EXPECT_TRUE(tracks.all().empty());
        alice = participant();
        alice.set_version(2);
        ASSERT_TRUE(tracks.update(alice, "PA_me"));
        auto released = participant();
        released.set_identity("released");
        released.set_sid("PA_released");
        for (auto& track : *released.mutable_tracks()) track.set_sid("released_" + track.sid());
        ASSERT_TRUE(tracks.update(released, "PA_me"));
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_EQ(tracks.wanted(track),
                      track.info.source() == livekit::MICROPHONE || track.info.source() == livekit::CAMERA ||
                          (track.identity == "alice" && track.info.source() == livekit::SCREEN_SHARE));
            EXPECT_FALSE(tracks.watched(track));
        }
    }

    TEST(LiveKitTracks, ScreenPresenceDoesNotSubscribeWithoutWatch) {
        detail::LiveKitTracks tracks;
        tracks.update(participant(), "PA_me");
        EXPECT_TRUE(tracks.active("alice"));
        EXPECT_TRUE(tracks.streaming("alice"));
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_EQ(tracks.wanted(track),
                      track.info.source() == livekit::MICROPHONE || track.info.source() == livekit::CAMERA);
            EXPECT_FALSE(tracks.watched(track));
        }
        tracks.watch("alice", true);
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_TRUE(tracks.wanted(track));
            EXPECT_TRUE(tracks.watched(track));
        }
        tracks.watch("alice", false);
        auto next = participant();
        next.set_sid("PA_next");
        tracks.update(next, "PA_me");
        for (const auto& [sid, track] : tracks.all()) {
            EXPECT_EQ(tracks.wanted(track),
                      track.info.source() == livekit::MICROPHONE || track.info.source() == livekit::CAMERA);
            EXPECT_FALSE(tracks.watched(track));
        }
    }

    TEST(LiveKitLayers, ScreenPreviewKeepsOneCappedVp8EncodingAcrossQualityChanges) {
        constexpr auto profile = PublicationProfile::ScreenPreview;
        const auto& policy = *detail::publication_policy(livekit::CAMERA, profile);
        EXPECT_EQ(policy.degradation, webrtc::DegradationPreference::MAINTAIN_FRAMERATE);
        const auto request =
            detail::publication_request(livekit::CAMERA, "preview", 960, 540, VideoCodec::Av1, true, profile);
        ASSERT_EQ(request.simulcast_codecs_size(), 1);
        EXPECT_EQ(request.simulcast_codecs(0).codec(), "VP8");
        ASSERT_EQ(request.layers_size(), 1);
        EXPECT_TRUE(request.layers(0).rid().empty());
        EXPECT_EQ(request.layers(0).width(), 960u);
        EXPECT_EQ(request.layers(0).height(), 540u);
        for (auto mode : {VideoBitrateMode::Static, VideoBitrateMode::Adaptive}) {
            auto encodings = detail::publication_encodings(livekit::CAMERA,
                                                           960,
                                                           540,
                                                           mode,
                                                           kRemotePreviewMaxFps,
                                                           VideoCodec::Av1,
                                                           {},
                                                           profile);
            ASSERT_EQ(encodings.size(), 1u);
            const auto& stream = encodings.front();
            EXPECT_TRUE(stream.rid.empty());
            EXPECT_EQ(stream.max_framerate, 15);
            EXPECT_EQ(stream.max_bitrate_bps, 700'000);
            EXPECT_FALSE(stream.min_bitrate_bps);
            livekit::SubscribedQualityUpdate update;
            auto* codec = update.add_subscribed_codecs();
            codec->set_codec("vp8");
            auto* low = codec->add_qualities();
            low->set_quality(livekit::LOW);
            EXPECT_TRUE(dynacast(update, policy, 960, 540, encodings, mode));
            EXPECT_FALSE(stream.active);
            low->set_enabled(true);
            EXPECT_TRUE(dynacast(update, policy, 960, 540, encodings, mode));
            EXPECT_TRUE(stream.active);
            EXPECT_EQ(stream.max_bitrate_bps, kRemotePreviewMaxBitrateBps);
            EXPECT_FALSE(stream.min_bitrate_bps);
        }
    }

    TEST(LiveKitLayers, ScreenUsesOneFullResolutionEncodingForAnyRequestedQuality) {
        const auto request = detail::publication_request(livekit::SCREEN_SHARE, "screen", 2560, 1440);
        ASSERT_EQ(request.layers_size(), 1);
        EXPECT_EQ(request.simulcast_codecs(0).codec(), "AV1");
        EXPECT_EQ(request.simulcast_codecs(0).video_layer_mode(), livekit::VideoLayer::ONE_SPATIAL_LAYER_PER_STREAM);
        const auto& layer = request.layers(0);
        EXPECT_TRUE(layer.rid().empty());
        EXPECT_EQ(layer.width(), 2560u);
        EXPECT_EQ(layer.height(), 1440u);
        EXPECT_EQ(layer.quality(), livekit::HIGH);
        EXPECT_EQ(layer.spatial_layer(), 0);
        EXPECT_EQ(layer.bitrate(), 0u);
        auto encodings = detail::publication_encodings(livekit::SCREEN_SHARE, 2560, 1440, VideoBitrateMode::Adaptive);
        ASSERT_EQ(encodings.size(), 1u);
        EXPECT_TRUE(encodings[0].rid.empty());
        EXPECT_FALSE(encodings[0].scale_resolution_down_by.has_value());
        EXPECT_EQ(encodings[0].scalability_mode, "L1T1");
        EXPECT_EQ(encodings[0].max_framerate, kDefaultScreenFps);
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        livekit::SubscribedQualityUpdate update;
        auto* codec = update.add_subscribed_codecs();
        codec->set_codec("av1");
        for (const auto quality : {livekit::LOW, livekit::MEDIUM, livekit::HIGH}) {
            auto* entry = codec->add_qualities();
            entry->set_quality(quality);
            entry->set_enabled(false);
        }
        EXPECT_TRUE(dynacast(update, policy, 2560, 1440, encodings, VideoBitrateMode::Adaptive));
        EXPECT_FALSE(encodings[0].active);
        EXPECT_FALSE(encodings[0].max_bitrate_bps.has_value());
        for (auto& quality : *codec->mutable_qualities()) {
            SCOPED_TRACE(quality.quality());
            quality.set_enabled(true);
            EXPECT_TRUE(dynacast(update, policy, 2560, 1440, encodings, VideoBitrateMode::Adaptive));
            EXPECT_TRUE(encodings[0].active);
            EXPECT_EQ(encodings[0].max_bitrate_bps,
                      max_screen_bitrate_bps(2560, 1440, kDefaultScreenFps, VideoCodec::Av1));
            EXPECT_FALSE(dynacast(update, policy, 2560, 1440, encodings, VideoBitrateMode::Adaptive));
            quality.set_enabled(false);
            EXPECT_TRUE(dynacast(update, policy, 2560, 1440, encodings, VideoBitrateMode::Adaptive));
        }
        codec->set_codec("vp8");
        codec->mutable_qualities(0)->set_enabled(true);
        EXPECT_FALSE(dynacast(update, policy, 2560, 1440, encodings, VideoBitrateMode::Adaptive));
        EXPECT_FALSE(encodings[0].active);
        const auto camera = detail::publication_encodings(livekit::CAMERA, 1280, 720);
        ASSERT_EQ(camera.size(), 3u);
        EXPECT_EQ(camera[0].rid, "q");
        EXPECT_EQ(camera[1].rid, "h");
        EXPECT_EQ(camera[2].rid, "f");
        const auto voice = detail::publication_request(livekit::MICROPHONE, "voice", 0, 0);
        EXPECT_FALSE(voice.disable_dtx());
        const auto sound = detail::publication_request(livekit::SCREEN_SHARE_AUDIO, "sound", 0, 0);
        EXPECT_TRUE(sound.stereo());
    }

    TEST(LiveKitRuntime, MicrophoneProcessingOutlivesAMutedNeighbourStream) {
        struct Counter final : webrtc::CustomProcessing {
            int calls = 0;
            void Initialize(int, int) override {}
            void Process(webrtc::AudioBuffer*) override { ++calls; }
            std::string ToString() const override { return "counter"; }
        };
        auto counter = std::make_unique<Counter>();
        auto* processed = counter.get();
        webrtc::BuiltinAudioProcessingBuilder builder;
        builder.SetCapturePostProcessing(std::move(counter));
        const auto apm = builder.Build(detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks));
        apm->set_output_will_be_muted(true);
        const webrtc::StreamConfig stream(48000, 1);
        std::vector<int16_t> frame(480, 1000);
        for (int i = 0; i < 10; ++i) {
            ASSERT_EQ(apm->ProcessStream(frame.data(), stream, stream, frame.data()),
                      webrtc::AudioProcessing::kNoError);
        }
        EXPECT_EQ(processed->calls, 10);
    }

    TEST(LiveKitLayers, H264ScreenRequestAndDynacastUseTheH264Name) {
        const auto request = detail::publication_request(livekit::SCREEN_SHARE, "screen", 2560, 1440, VideoCodec::H264);
        EXPECT_EQ(request.simulcast_codecs(0).codec(), "H264");
        EXPECT_EQ(request.layers_size(), 1);
        EXPECT_EQ(detail::publication_request(livekit::CAMERA, "camera", 1280, 720, VideoCodec::H264)
                      .simulcast_codecs(0)
                      .codec(),
                  "VP8");
        auto encodings = detail::publication_encodings(livekit::SCREEN_SHARE,
                                                       2560,
                                                       1440,
                                                       kDefaultVideoBitrateMode,
                                                       kDefaultScreenFps,
                                                       VideoCodec::H264);
        livekit::SubscribedQualityUpdate update;
        auto* codec = update.add_subscribed_codecs();
        codec->set_codec("h264");
        auto* low = codec->add_qualities();
        low->set_quality(livekit::LOW);
        low->set_enabled(false);
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        const auto name = detail::publication_codec(livekit::SCREEN_SHARE, VideoCodec::H264);
        EXPECT_TRUE(dynacast(update, policy, 2560, 1440, encodings, VideoBitrateMode::Adaptive, name));
        EXPECT_FALSE(encodings[0].active);
        EXPECT_FALSE(dynacast(update, policy, 2560, 1440, encodings));
        low->set_enabled(true);
        EXPECT_TRUE(dynacast(update, policy, 2560, 1440, encodings, VideoBitrateMode::Adaptive, name));
        EXPECT_EQ(encodings[0].max_bitrate_bps,
                  max_screen_bitrate_bps(2560, 1440, kDefaultScreenFps, VideoCodec::H264));
    }

    TEST(LiveKitLayers, Av1ScreenAdvertisesH264BackupWithoutPublishingAnotherTrack) {
        const auto request =
            detail::publication_request(livekit::SCREEN_SHARE, "screen-av1", 3840, 2088, VideoCodec::Av1, true);
        EXPECT_EQ(request.cid(), "screen-av1");
        EXPECT_TRUE(request.sid().empty());
        EXPECT_EQ(request.backup_codec_policy(), livekit::BackupCodecPolicy::SIMULCAST);
        ASSERT_EQ(request.simulcast_codecs_size(), 2);
        const auto& main = request.simulcast_codecs(0);
        const auto& backup = request.simulcast_codecs(1);
        EXPECT_EQ(main.codec(), "AV1");
        EXPECT_EQ(main.cid(), "screen-av1");
        EXPECT_EQ(backup.codec(), "H264");
        EXPECT_TRUE(backup.cid().empty());
        EXPECT_EQ(backup.video_layer_mode(), livekit::VideoLayer::ONE_SPATIAL_LAYER_PER_STREAM);
        ASSERT_EQ(request.layers_size(), 1);
        ASSERT_EQ(backup.layers_size(), 1);
        for (int i = 0; i < request.layers_size(); ++i) {
            EXPECT_EQ(backup.layers(i).SerializeAsString(), main.layers(i).SerializeAsString());
            EXPECT_EQ(backup.layers(i).SerializeAsString(), request.layers(i).SerializeAsString());
        }
        EXPECT_TRUE(backup.layers(0).rid().empty());
        EXPECT_EQ(backup.layers(0).quality(), livekit::HIGH);
        EXPECT_EQ(backup.layers(0).spatial_layer(), 0);
        EXPECT_EQ(backup.layers(0).width(), 3840u);
        EXPECT_EQ(backup.layers(0).height(), 2088u);
    }

    TEST(LiveKitLayers, H264PrimaryAndOtherSourcesDoNotAdvertiseBackupCodecs) {
        for (const auto [source, codec, name] : {std::tuple{livekit::SCREEN_SHARE, VideoCodec::H264, "H264"},
                                                 std::tuple{livekit::CAMERA, VideoCodec::Av1, "VP8"},
                                                 std::tuple{livekit::CAMERA, VideoCodec::H264, "VP8"}}) {
            const auto request = detail::publication_request(source, "main", 1920, 1080, codec, true);
            ASSERT_EQ(request.simulcast_codecs_size(), 1);
            EXPECT_EQ(request.simulcast_codecs(0).codec(), name);
            EXPECT_EQ(request.simulcast_codecs(0).cid(), "main");
        }
        EXPECT_EQ(detail::publication_request(livekit::SCREEN_SHARE, "main", 1920, 1080).simulcast_codecs_size(), 1);
        EXPECT_EQ(detail::publication_request(livekit::MICROPHONE, "voice", 0, 0, VideoCodec::Av1, true)
                      .simulcast_codecs_size(),
                  0);
    }

    TEST(LiveKitLayers, AdditionalH264PublicationKeepsLogicalSidAndHasItsOwnCid) {
        const auto request = detail::publication_backup_request("TR_screen", "screen-h264", 3840, 2088);
        EXPECT_EQ(request.sid(), "TR_screen");
        EXPECT_EQ(request.cid(), "screen-h264");
        EXPECT_EQ(request.source(), livekit::SCREEN_SHARE);
        EXPECT_EQ(request.type(), livekit::VIDEO);
        EXPECT_EQ(request.width(), 3840u);
        EXPECT_EQ(request.height(), 2088u);
        ASSERT_EQ(request.simulcast_codecs_size(), 1);
        EXPECT_EQ(request.simulcast_codecs(0).codec(), "H264");
        EXPECT_EQ(request.simulcast_codecs(0).cid(), "screen-h264");
        ASSERT_EQ(request.layers_size(), 1);
        EXPECT_TRUE(request.layers(0).rid().empty());
        EXPECT_EQ(request.layers(0).quality(), livekit::HIGH);
        EXPECT_EQ(request.layers(0).spatial_layer(), 0);
        EXPECT_EQ(request.layers(0).width(), 3840u);
        EXPECT_EQ(request.layers(0).height(), 2088u);
    }

    TEST(LiveKitLayers, BackupDemandRequiresExplicitCodecAndStopsIndependentlyOfAv1) {
        livekit::SubscribedQualityUpdate legacy;
        legacy.add_subscribed_qualities()->set_enabled(true);
        EXPECT_FALSE(detail::subscribed_codec_requested(legacy, "H264"));
        livekit::SubscribedQualityUpdate update;
        auto* main = update.add_subscribed_codecs();
        main->set_codec("av1");
        main->add_qualities()->set_enabled(true);
        EXPECT_FALSE(detail::subscribed_codec_requested(update, "H264"));
        auto* backup = update.add_subscribed_codecs();
        backup->set_codec("h264");
        for (const auto quality : {livekit::LOW, livekit::MEDIUM, livekit::HIGH}) {
            auto* entry = backup->add_qualities();
            entry->set_quality(quality);
            entry->set_enabled(quality == livekit::MEDIUM);
        }
        EXPECT_TRUE(detail::subscribed_codec_requested(update, "H264"));
        EXPECT_FALSE(detail::subscribed_codec_requested(update, "VP8"));
        auto encodings = detail::publication_encodings(livekit::SCREEN_SHARE,
                                                       3840,
                                                       2088,
                                                       VideoBitrateMode::Adaptive,
                                                       kDefaultScreenFps,
                                                       VideoCodec::H264);
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        ASSERT_EQ(encodings.size(), 1u);
        EXPECT_FALSE(dynacast(update, policy, 3840, 2088, encodings, VideoBitrateMode::Adaptive, "h264"));
        EXPECT_TRUE(encodings[0].active);
        EXPECT_EQ(encodings[0].max_bitrate_bps,
                  max_screen_bitrate_bps(3840, 2088, kDefaultScreenFps, VideoCodec::H264));
        for (auto& quality : *backup->mutable_qualities()) {
            quality.set_enabled(false);
        }
        EXPECT_FALSE(detail::subscribed_codec_requested(update, "H264"));
        EXPECT_TRUE(detail::subscribed_codec_requested(update, "AV1"));
        EXPECT_TRUE(dynacast(update, policy, 3840, 2088, encodings, VideoBitrateMode::Adaptive, "H264"));
        for (const auto& encoding : encodings) {
            EXPECT_FALSE(encoding.active);
            EXPECT_FALSE(encoding.max_bitrate_bps.has_value());
        }
    }

    TEST(LiveKitLayers, NativeScreenResolutionAndBudgetArePreservedByASingleEncoding) {
        const std::array cases{std::pair{3840, 2160},
                               std::pair{3840, 2088},
                               std::pair{2560, 1440},
                               std::pair{2560, 1392},
                               std::pair{1440, 2560},
                               std::pair{1920, 1080},
                               std::pair{1080, 1920},
                               std::pair{1280, 720},
                               std::pair{854, 480}};
        const auto environment = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        auto factory = webrtc::make_ref_counted<webrtc::EncoderStreamFactory>(webrtc::VideoEncoder::EncoderInfo{});
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        for (const auto codec : {VideoCodec::Av1, VideoCodec::H264}) {
            for (const auto [width, height] : cases) {
                for (const auto mode : {VideoBitrateMode::Adaptive, VideoBitrateMode::Static}) {
                    SCOPED_TRACE(testing::Message() << width << "x" << height << " codec=" << static_cast<int>(codec)
                                                    << " mode=" << static_cast<int>(mode));
                    const auto request =
                        detail::publication_request(livekit::SCREEN_SHARE, "screen", width, height, codec);
                    auto encodings =
                        detail::publication_encodings(livekit::SCREEN_SHARE, width, height, mode, 120, codec);
                    ASSERT_EQ(request.layers_size(), 1);
                    ASSERT_EQ(encodings.size(), 1u);
                    const auto& wire = request.layers(0);
                    EXPECT_EQ(wire.width(), width);
                    EXPECT_EQ(wire.height(), height);
                    EXPECT_EQ(wire.quality(), livekit::HIGH);
                    EXPECT_TRUE(wire.rid().empty());
                    EXPECT_EQ(wire.spatial_layer(), 0);
                    EXPECT_EQ(request.simulcast_codecs(0).layers(0).SerializeAsString(), wire.SerializeAsString());
                    EXPECT_TRUE(encodings[0].rid.empty());
                    EXPECT_FALSE(encodings[0].scale_resolution_down_by.has_value());
                    EXPECT_EQ(encodings[0].max_framerate, 120);
                    webrtc::VideoEncoderConfig config;
                    config.codec_type = codec == VideoCodec::Av1 ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecH264;
                    config.content_type = webrtc::VideoEncoderConfig::ContentType::kScreen;
                    config.number_of_streams = 1;
                    config.simulcast_layers.resize(1);
                    auto& layer = config.simulcast_layers[0];
                    layer.active = encodings[0].active;
                    layer.scale_resolution_down_by = encodings[0].scale_resolution_down_by.value_or(1.0);
                    layer.max_bitrate_bps = encodings[0].max_bitrate_bps.value_or(-1);
                    layer.min_bitrate_bps = encodings[0].min_bitrate_bps.value_or(-1);
                    layer.max_framerate = encodings[0].max_framerate.value_or(-1);
                    layer.scalability_mode = webrtc::ScalabilityMode::kL1T1;
                    const auto streams =
                        factory->CreateEncoderStreams(environment.field_trials(), width, height, config);
                    ASSERT_EQ(streams.size(), 1u);
                    EXPECT_EQ(streams[0].width, width);
                    EXPECT_EQ(streams[0].height, height);
                    EXPECT_EQ(streams[0].max_framerate, 120);
                    EXPECT_EQ(streams[0].max_bitrate_bps, max_screen_bitrate_bps(width, height, 120, codec));
                    livekit::SubscribedQualityUpdate update;
                    auto* subscribed = update.add_subscribed_codecs();
                    subscribed->set_codec(std::string(detail::publication_codec(livekit::SCREEN_SHARE, codec)));
                    for (const auto quality : {livekit::LOW, livekit::MEDIUM, livekit::HIGH}) {
                        auto* entry = subscribed->add_qualities();
                        entry->set_quality(quality);
                        entry->set_enabled(false);
                    }
                    const auto apply = [&] {
                        return dynacast(update,
                                        policy,
                                        width,
                                        height,
                                        encodings,
                                        mode,
                                        detail::publication_codec(livekit::SCREEN_SHARE, codec));
                    };
                    EXPECT_TRUE(apply());
                    EXPECT_FALSE(encodings[0].active);
                    EXPECT_FALSE(encodings[0].max_bitrate_bps.has_value());
                    for (auto& requested : *subscribed->mutable_qualities()) {
                        requested.set_enabled(true);
                        EXPECT_TRUE(apply());
                        EXPECT_TRUE(encodings[0].active);
                        EXPECT_EQ(encodings[0].max_bitrate_bps, max_screen_bitrate_bps(width, height, 120, codec));
                        EXPECT_EQ(encodings[0].min_bitrate_bps.has_value(), mode == VideoBitrateMode::Static);
                        EXPECT_FALSE(apply());
                        requested.set_enabled(false);
                        EXPECT_TRUE(apply());
                    }
                }
            }
        }
    }

    TEST(LiveKitLayers, H264PreferenceOrdersProfilesAndDropsPacketizationModeZero) {
        const auto h264 = [](const char* profile, const char* mode, int payload) {
            webrtc::RtpCodecCapability codec;
            codec.kind = webrtc::MediaType::VIDEO;
            codec.name = "H264";
            codec.clock_rate = 90000;
            codec.preferred_payload_type = payload;
            codec.parameters = {{"profile-level-id", profile},
                                {"packetization-mode", mode},
                                {"level-asymmetry-allowed", "1"}};
            return codec;
        };
        const auto named = [](const char* name, int payload) {
            webrtc::RtpCodecCapability codec;
            codec.kind = webrtc::MediaType::VIDEO;
            codec.name = name;
            codec.clock_rate = 90000;
            codec.preferred_payload_type = payload;
            return codec;
        };
        auto rtx = named("rtx", 100);
        rtx.parameters = {{"apt", "99"}};
        auto kept_rtx = named("rtx", 102);
        kept_rtx.parameters = {{"apt", "98"}};
        const std::vector input{named("VP8", 96),
                                named("AV1", 97),
                                h264("42e01f", "1", 98),
                                h264("42e01f", "0", 99),
                                rtx,
                                kept_rtx,
                                h264("42001f", "1", 101),
                                h264("4d001f", "1", 103)};
        const std::array<std::string_view, 1> names{"H264"};
        const auto ordered = detail::order_video_codecs(input, names);
        ASSERT_EQ(ordered.size(), 6u);
        EXPECT_EQ(ordered[0].parameters.at("profile-level-id"), "4d001f");
        EXPECT_EQ(ordered[1].parameters.at("profile-level-id"), "42e01f");
        EXPECT_EQ(ordered[2].parameters.at("profile-level-id"), "42001f");
        for (const auto& codec : ordered) {
            if (codec.name == "H264")
                EXPECT_EQ(codec.parameters.at("packetization-mode"), "1");
            EXPECT_NE(codec.preferred_payload_type, 100);
        }
        EXPECT_EQ(ordered[3].name, "VP8");
        const std::array<std::string_view, 1> av1{"AV1"};
        const auto av1_first = detail::order_video_codecs(input, av1);
        EXPECT_EQ(av1_first[0].name, "AV1");
    }

    TEST(LiveKitAudio, OpusBundleCompatibilityKeepsPerTrackAudioPolicyAndLegacyEnvironment) {
        constexpr std::string_view trial = "WebRTC-SdpBundlePayloadTypeCollisionCheck";
        const auto legacy = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Device);
        const auto environment = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        EXPECT_TRUE(environment.field_trials().IsDisabled(trial));
        EXPECT_EQ(legacy.field_trials().Lookup(trial), webrtc::CreateEnvironment().field_trials().Lookup(trial));
        const auto voice = detail::publication_request(livekit::MICROPHONE, "voice", 0, 0);
        const auto screen = detail::publication_request(livekit::SCREEN_SHARE_AUDIO, "screen-audio", 0, 0);
        EXPECT_FALSE(voice.disable_dtx());
        EXPECT_FALSE(voice.stereo());
        EXPECT_TRUE(screen.disable_dtx());
        EXPECT_TRUE(screen.stereo());
    }

    TEST(LiveKitAudio, TracksRuntimeAsksForDoubleRedAndKeepsTheRelaxedLossEstimatorEnabled) {
        const auto environment = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        EXPECT_EQ(environment.field_trials().Lookup("WebRTC-Audio-Red-For-Opus"), "Enabled-2");
        EXPECT_FALSE(environment.field_trials().Lookup("WebRTC-Bwe-LossBasedBweV2").empty());
        EXPECT_TRUE(webrtc::LossBasedBweV2(&environment.field_trials()).IsEnabled());
    }

    TEST(LiveKitAudio, TracksEnableFullStereoRedHistory) {
        constexpr std::string_view trial = "WebRTC-Audio-StereoFullRed";
        const auto tracks = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        const auto device = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Device);
        EXPECT_TRUE(tracks.field_trials().IsEnabled(trial));
        EXPECT_EQ(device.field_trials().Lookup(trial), webrtc::CreateEnvironment().field_trials().Lookup(trial));
    }

    TEST(LiveKitRuntime, TracksEnableLowLatencyScreenPacing) {
        constexpr std::string_view trial = "WebRTC-LowLatencyScreenPacing";
        const auto tracks = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        const auto device = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Device);
        EXPECT_TRUE(tracks.field_trials().IsEnabled(trial));
        EXPECT_EQ(device.field_trials().Lookup(trial), webrtc::CreateEnvironment().field_trials().Lookup(trial));
    }

    TEST(LiveKitAudio, TracksRuntimeDisablesFrameDropper) {
        constexpr std::string_view trial = "WebRTC-FrameDropper";
        const auto tracks = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        const auto device = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Device);
        EXPECT_TRUE(tracks.field_trials().IsDisabled(trial));
        EXPECT_EQ(tracks.field_trials().Lookup(trial), "Disabled");
        EXPECT_EQ(device.field_trials().Lookup(trial), webrtc::CreateEnvironment().field_trials().Lookup(trial));
    }

    TEST(LiveKitAudio, AdaptiveStereoRedPreservesOpusAndRestoresProtectionOnLoss) {
        const test_util::ScopedEnv experiment("DRISCORD_EXPERIMENTAL_ADAPTIVE_RED", "1");
        const auto env = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        const webrtc::SdpAudioFormat format{"opus", 48000, 2, {{"stereo", "1"}, {"ptime", "10"}}};
        auto opus = webrtc::AudioEncoderOpus::SdpToConfig(format).value();
        opus.bitrate_bps = 384000;
        webrtc::AudioEncoderCopyRed::Config config;
        config.payload_type = 63;
        config.stereo_full_history = true;
        config.speech_encoder = webrtc::AudioEncoderOpus::MakeAudioEncoder(env, opus, {.payload_type = 111});
        webrtc::AudioEncoderCopyRed red(std::move(config), env.field_trials());
        auto reference = webrtc::AudioEncoderOpus::MakeAudioEncoder(env, opus, {.payload_type = 111});
        reference->SetFrameLengthOverride(10);
        red.OnReceivedOverhead(80);
        reference->OnReceivedOverhead(80);
        unsigned reduced = 0, restored = 0;
        for (unsigned tick = 0; tick < 350; ++tick) {
            if (tick && tick % 50 == 0) {
                const auto loss = tick == 300 ? 0.01f : 0.0f;
                red.OnReceivedUplinkPacketLossFraction(loss);
                reference->OnReceivedUplinkPacketLossFraction(loss);
            }
            const auto samples = test_util::interleave_stereo(test_util::make_tone_frame(440, tick),
                                                              test_util::make_tone_frame(880, tick));
            webrtc::Buffer original, packet;
            reference->Encode(tick * 480, samples, &original);
            const auto sent = red.Encode(tick * 480, samples, &packet);
            ASSERT_FALSE(original.empty());
            ASSERT_GE(packet.size(), original.size());
            ASSERT_TRUE(std::ranges::equal(original, std::span<const uint8_t>(packet).last(original.size())));
            if (!sent.redundant.empty()) {
                if (tick >= 300)
                    ++restored;
                else if (tick >= 250)
                    ++reduced;
            }
        }
        EXPECT_GE(reduced, 20u);
        EXPECT_LE(reduced, 25u);
        EXPECT_GT(restored, 45u);
    }

    TEST(LiveKitAudio, StereoAt384RepeatsAnExactTenMillisecondFrameAfterFortyMilliseconds) {
        const auto env = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        const auto opus = [&](int bitrate) {
            const webrtc::SdpAudioFormat format{"opus", 48000, 2, {{"stereo", "1"}, {"ptime", "20"}}};
            auto config = webrtc::AudioEncoderOpus::SdpToConfig(format).value();
            config.bitrate_bps = bitrate;
            return webrtc::AudioEncoderOpus::MakeAudioEncoder(env, config, {.payload_type = 111});
        };
        auto reference = opus(120000);
        webrtc::AudioEncoderCopyRed::Config config;
        config.payload_type = 63;
        config.speech_encoder = opus(120000);
        config.stereo_full_history = true;
        webrtc::AudioEncoderCopyRed red(std::move(config), env.field_trials());
        red.OnReceivedOverhead(80);
        reference->OnReceivedOverhead(80);

        std::map<uint32_t, std::vector<uint8_t>> originals;
        unsigned protected_packets = 0, high_rate_packets = 0, low_rate_packets = 0;
        for (unsigned tick = 0; tick < 100; ++tick) {
            if (tick == 21 || tick == 81) {
                // At tick 21 one half of a 20-ms primary is already buffered.
                const int bitrate = tick == 21 ? 384000 : 120000;
                red.OnReceivedTargetAudioBitrate(bitrate);
                reference->OnReceivedTargetAudioBitrate(bitrate);
                reference->SetFrameLengthOverride(tick == 21 ? std::optional<int>(10) : std::nullopt);
                ASSERT_EQ(red.GetTargetBitrate(), bitrate);
            }
            const auto samples = test_util::interleave_stereo(test_util::make_tone_frame(440, tick),
                                                              test_util::make_tone_frame(880, tick));
            webrtc::Buffer original, packet;
            const auto frame = reference->Encode(tick * 480, samples, &original);
            const auto sent = red.Encode(tick * 480, samples, &packet);
            ASSERT_EQ(original.empty(), packet.empty());
            if (original.empty())
                continue;
            ASSERT_EQ(sent.encoded_timestamp, frame.encoded_timestamp);
            ASSERT_GE(packet.size(), original.size());
            const std::span<const uint8_t> payload(packet);
            EXPECT_TRUE(std::ranges::equal(original, payload.last(original.size())));
            originals.emplace(frame.encoded_timestamp, std::vector<uint8_t>(original.begin(), original.end()));
            if (tick >= 24 && tick < 80)
                ++high_rate_packets;
            if (tick >= 84)
                ++low_rate_packets;
            if (tick >= 30 && tick < 80 && !sent.redundant.empty()) {
                ASSERT_EQ(sent.redundant.size(), 2U);
                ASSERT_GE(payload.size(), 5U);
                ASSERT_NE(payload[0] & 0x80, 0);
                const unsigned delta = (unsigned(payload[1]) << 6) | (payload[2] >> 2);
                ASSERT_EQ(delta, 1920U);
                const unsigned bytes = ((payload[2] & 3U) << 8) | payload[3];
                ASSERT_EQ(bytes + 5 + original.size(), payload.size());
                const auto& expected = originals.at(frame.encoded_timestamp - delta);
                EXPECT_TRUE(std::ranges::equal(expected, payload.subspan(5, bytes)));
                EXPECT_LE(payload.size() + 80, 1200U);
                ++protected_packets;
            }
        }
        EXPECT_EQ(high_rate_packets, 56U);
        EXPECT_EQ(low_rate_packets, 8U);
        EXPECT_GT(protected_packets, 45U);
    }

#ifdef DRISCORD_WEBRTC_OPUS_DRED
    TEST(LiveKitAudio, MissingMonoVoiceCanBeRepairedAtTheOriginalStereoPlayoutTime) {
        const test_util::ScopedEnv enable_repair("DRISCORD_OPUS_DRED", std::nullopt);
        const auto tracks = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        const test_util::ScopedEnv disable_repair("DRISCORD_OPUS_DRED", "0");
        const auto fallback = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        webrtc::SimulatedClock clock(webrtc::Timestamp::Seconds(1));
        const auto make_receiver = [&](const webrtc::Environment& runtime) {
            return webrtc::DefaultNetEqFactory().Create(webrtc::CreateEnvironment(&runtime.field_trials(), &clock),
                                                        webrtc::NetEq::Config{},
                                                        webrtc::CreateAudioDecoderFactory<webrtc::AudioDecoderOpus>());
        };
        auto reference = make_receiver(fallback);
        auto receiver = make_receiver(tracks);
        const webrtc::SdpAudioFormat stereo{"opus", 48000, 2, {{"stereo", "1"}, {"useinbandfec", "1"}}};
        for (const auto neteq : {reference.get(), receiver.get()}) ASSERT_TRUE(neteq->RegisterPayloadType(111, stereo));

        const webrtc::SdpAudioFormat mono{"opus", 48000, 2, {{"useinbandfec", "1"}}};
        auto config = webrtc::AudioEncoderOpus::SdpToConfig(mono).value();
        config.bitrate_bps = 384000;
        const webrtc::AudioEncoderFactory::Options options{.payload_type = 111, .codec_pair_id = std::nullopt};
        auto encoder = webrtc::AudioEncoderOpus::MakeAudioEncoder(tracks, config, options);
        ASSERT_EQ(encoder->NumChannels(), 1u);
        uint16_t sequence = 0;
        bool changed_in_gap = false;
        for (unsigned tick = 0; tick < 250; ++tick) {
            webrtc::Buffer packet;
            const auto info = encoder->Encode(tick * kFramesPer10ms, test_util::make_tone_frame(230, tick), &packet);
            if (!packet.empty()) {
                webrtc::RTPHeader header{};
                header.payloadType = 111;
                header.sequenceNumber = sequence++;
                header.timestamp = info.encoded_timestamp;
                header.ssrc = 1234;
                if (tick < 101 || tick > 105) {
                    for (const auto neteq : {reference.get(), receiver.get()})
                        ASSERT_EQ(neteq->InsertPacket(header, packet, clock.CurrentTime()), webrtc::NetEq::kOK);
                }
            }
            webrtc::AudioFrame original, actual;
            ASSERT_EQ(reference->GetAudio(&original), webrtc::NetEq::kOK);
            ASSERT_EQ(receiver->GetAudio(&actual), webrtc::NetEq::kOK);
            ASSERT_EQ(receiver->GetPlayoutTimestamp(), reference->GetPlayoutTimestamp());
            ASSERT_EQ(actual.timestamp_, original.timestamp_);
            ASSERT_EQ(actual.num_channels(), original.num_channels());
            ASSERT_EQ(actual.samples_per_channel(), original.samples_per_channel());
            const size_t n = original.samples_per_channel() * original.num_channels();
            const bool same = std::equal(actual.data(), actual.data() + n, original.data());
            if (tick < 101 || tick > 120)
                EXPECT_TRUE(same) << tick;
            else
                changed_in_gap |= !same;
            clock.AdvanceTimeMilliseconds(10);
        }
        EXPECT_GT(reference->GetLifetimeStatistics().concealed_samples, 0u);
        EXPECT_TRUE(changed_in_gap);
    }

    TEST(LiveKitAudio, TracksRuntimeEnablesDredForMonoVoiceByDefault) {
        {
            const test_util::ScopedEnv dred("DRISCORD_OPUS_DRED", std::nullopt);
            const auto env = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
            const webrtc::AudioEncoderOpusImpl voice(env, {}, 111);
            webrtc::AudioEncoderOpusConfig stereo;
            stereo.num_channels = 2;
            const webrtc::AudioEncoderOpusImpl screen_audio(env, stereo, 111);
            EXPECT_TRUE(voice.dred_enabled());
            EXPECT_FALSE(screen_audio.dred_enabled());
        }
        {
            const test_util::ScopedEnv dred("DRISCORD_OPUS_DRED", "0");
            const auto env = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
            const webrtc::AudioEncoderOpusImpl voice(env, {}, 111);
            EXPECT_FALSE(voice.dred_enabled());
        }
    }
#endif

    TEST(LiveKitLayers, SingleScreenAndTopCameraEncodingHaveTheFullResolutionBudget) {
        const auto legacy = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Device);
        const auto environment = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        EXPECT_TRUE(environment.field_trials().IsDisabled("WebRTC-LegacySimulcastLayerLimit"));
        EXPECT_FALSE(legacy.field_trials().IsDisabled("WebRTC-LegacySimulcastLayerLimit"));
        EXPECT_FALSE(webrtc::CreateEnvironment().field_trials().IsDisabled("WebRTC-LegacySimulcastLayerLimit"));
        for (const auto [source, width, height] : {std::tuple{livekit::SCREEN_SHARE, 2560, 1440},
                                                   std::tuple{livekit::SCREEN_SHARE, 3840, 2160},
                                                   std::tuple{livekit::SCREEN_SHARE, 3840, 2088},
                                                   std::tuple{livekit::CAMERA, 1280, 720},
                                                   std::tuple{livekit::SCREEN_SHARE, 854, 480},
                                                   std::tuple{livekit::CAMERA, 1283, 723},
                                                   std::tuple{livekit::SCREEN_SHARE, 320, 180},
                                                   std::tuple{livekit::SCREEN_SHARE, 640, 360},
                                                   std::tuple{livekit::CAMERA, 320, 180},
                                                   std::tuple{livekit::CAMERA, 640, 360}}) {
            SCOPED_TRACE(::testing::Message() << source << " " << width << "x" << height);
            const auto request = detail::publication_request(source, "video", width, height);
            const auto encodings = detail::publication_encodings(source, width, height, VideoBitrateMode::Adaptive);
            const bool screen = source == livekit::SCREEN_SHARE;
            const int ceiling = screen ? max_screen_bitrate_bps(width, height, kDefaultScreenFps, VideoCodec::Av1)
                                       : max_video_bitrate_bps(width, height);
            const std::vector<std::string> rids =
                screen ? std::vector<std::string>{""} : std::vector<std::string>{"q", "h", "f"};
            ASSERT_EQ(encodings.size(), rids.size());
            webrtc::VideoEncoderConfig config;
            config.codec_type = source == livekit::SCREEN_SHARE ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecVP8;
            config.content_type = source == livekit::SCREEN_SHARE
                                      ? webrtc::VideoEncoderConfig::ContentType::kScreen
                                      : webrtc::VideoEncoderConfig::ContentType::kRealtimeVideo;
            EXPECT_FALSE(config.legacy_conference_mode);
            config.number_of_streams = encodings.size();
            config.simulcast_layers.resize(encodings.size());
            ASSERT_EQ(request.layers_size(), encodings.size());
            for (size_t i = 0; i < encodings.size(); ++i) {
                const auto& encoding = encodings[i];
                EXPECT_EQ(encoding.rid, rids[i]);
                EXPECT_EQ(request.layers(i).rid(), rids[i]);
                const double scale = static_cast<double>(1 << (encodings.size() - i - 1));
                if (screen)
                    EXPECT_FALSE(encoding.scale_resolution_down_by.has_value());
                else
                    EXPECT_EQ(encoding.scale_resolution_down_by, scale);
                EXPECT_EQ(encoding.max_framerate, kDefaultScreenFps);
                EXPECT_FALSE(encoding.min_bitrate_bps.has_value());
                const int alignment = screen ? 2 : 4;
                EXPECT_EQ(request.layers(i).width(), std::round((width / alignment * alignment) / scale));
                EXPECT_EQ(request.layers(i).height(), std::round((height / alignment * alignment) / scale));
                EXPECT_EQ(request.layers(i).bitrate(), 0u);
                EXPECT_EQ(request.simulcast_codecs(0).layers(i).bitrate(), 0u);
                if (i + 1 == encodings.size()) {
                    EXPECT_EQ(encoding.max_bitrate_bps, ceiling);
                } else {
                    EXPECT_FALSE(encoding.max_bitrate_bps.has_value());
                }
                auto& layer = config.simulcast_layers[i];
                layer.active = encoding.active;
                layer.scale_resolution_down_by = encoding.scale_resolution_down_by.value_or(1.0);
                layer.max_bitrate_bps = encoding.max_bitrate_bps.value_or(-1);
                layer.max_framerate = encoding.max_framerate.value_or(-1);
                layer.scalability_mode = webrtc::ScalabilityMode::kL1T1;
            }
            auto factory = webrtc::make_ref_counted<webrtc::EncoderStreamFactory>(webrtc::VideoEncoder::EncoderInfo{});
            const auto streams = factory->CreateEncoderStreams(environment.field_trials(), width, height, config);
            ASSERT_EQ(streams.size(), encodings.size());
            EXPECT_EQ(streams.back().max_bitrate_bps, ceiling);
            for (size_t i = 0; i < streams.size(); ++i) {
                EXPECT_EQ(streams[i].width, request.layers(i).width());
                EXPECT_EQ(streams[i].height, request.layers(i).height());
                EXPECT_GT(streams[i].max_framerate, 5);
                if (i + 1 < streams.size()) {
                    EXPECT_GT(streams[i].max_bitrate_bps, 0);
                    EXPECT_LT(streams[i].max_bitrate_bps, ceiling);
                }
            }
            const auto small = factory->CreateEncoderStreams(legacy.field_trials(), 320, 180, config);
            ASSERT_EQ(small.size(), 1u);
            EXPECT_EQ(small[0].scale_resolution_down_by, encodings[0].scale_resolution_down_by.value_or(1.0));
        }
    }

    TEST(LiveKitLayers, StaticBitrateFixesScreenButLetsCameraAdapt) {
        for (const auto source : {livekit::SCREEN_SHARE, livekit::CAMERA}) {
            SCOPED_TRACE(source);
            const auto& policy = *detail::publication_policy(source);
            auto encodings = detail::publication_encodings(source, 1920, 1080);
            webrtc::VideoEncoderConfig config;
            config.codec_type = source == livekit::SCREEN_SHARE ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecVP8;
            config.content_type = source == livekit::SCREEN_SHARE
                                      ? webrtc::VideoEncoderConfig::ContentType::kScreen
                                      : webrtc::VideoEncoderConfig::ContentType::kRealtimeVideo;
            config.number_of_streams = encodings.size();
            config.simulcast_layers.resize(encodings.size());
            const auto request = detail::publication_request(source, "video", 1920, 1080);
            int64_t camera_total = 0;
            if (source == livekit::CAMERA)
                for (int i = 0; i < request.layers_size(); ++i)
                    camera_total += max_video_bitrate_bps(request.layers(i).width(), request.layers(i).height());
            for (size_t i = 0; i < encodings.size(); ++i) {
                const int raw_bitrate =
                    source == livekit::SCREEN_SHARE
                        ? max_screen_bitrate_bps(request.layers(i).width(),
                                                 request.layers(i).height(),
                                                 kDefaultScreenFps,
                                                 VideoCodec::Av1)
                        : max_video_bitrate_bps(request.layers(i).width(), request.layers(i).height());
                const int bitrate =
                    source == livekit::CAMERA && camera_total > stream_defaults::kMaxCameraBitrateBps
                        ? static_cast<int>(int64_t(raw_bitrate) * stream_defaults::kMaxCameraBitrateBps / camera_total)
                        : raw_bitrate;
                EXPECT_EQ(encodings[i].min_bitrate_bps,
                          source == livekit::SCREEN_SHARE ? std::optional<int>{bitrate} : std::nullopt);
                EXPECT_EQ(encodings[i].max_bitrate_bps, bitrate);
                auto& layer = config.simulcast_layers[i];
                layer.active = encodings[i].active;
                layer.scale_resolution_down_by = encodings[i].scale_resolution_down_by.value_or(1.0);
                layer.min_bitrate_bps = encodings[i].min_bitrate_bps.value_or(0);
                layer.max_bitrate_bps = *encodings[i].max_bitrate_bps;
                layer.scalability_mode = webrtc::ScalabilityMode::kL1T1;
            }
            const auto environment = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
            auto factory = webrtc::make_ref_counted<webrtc::EncoderStreamFactory>(webrtc::VideoEncoder::EncoderInfo{});
            const auto streams = factory->CreateEncoderStreams(environment.field_trials(), 1920, 1080, config);
            ASSERT_EQ(streams.size(), encodings.size());
            for (size_t i = 0; i < streams.size(); ++i) {
                if (source == livekit::SCREEN_SHARE)
                    EXPECT_EQ(streams[i].min_bitrate_bps, encodings[i].min_bitrate_bps);
                else
                    EXPECT_LT(streams[i].min_bitrate_bps, streams[i].max_bitrate_bps);
                EXPECT_EQ(streams[i].max_bitrate_bps, encodings[i].max_bitrate_bps);
            }
            EXPECT_FALSE(detail::apply_video_bitrate(policy, 1920, 1080, encodings, VideoBitrateMode::Static));
            std::ranges::reverse(encodings);
            livekit::SubscribedQualityUpdate update;
            auto* subscribed = update.add_subscribed_codecs();
            subscribed->set_codec(source == livekit::SCREEN_SHARE ? "av1" : "vp8");
            for (int i = 0; i < request.layers_size(); ++i) {
                auto* quality = subscribed->add_qualities();
                quality->set_quality(request.layers(i).quality());
                quality->set_enabled(source == livekit::CAMERA && i == 0);
            }
            EXPECT_TRUE(dynacast(update, policy, 1920, 1080, encodings, VideoBitrateMode::Static));
            if (source == livekit::SCREEN_SHARE) {
                EXPECT_FALSE(encodings[0].active);
                EXPECT_FALSE(encodings[0].min_bitrate_bps.has_value());
                EXPECT_FALSE(encodings[0].max_bitrate_bps.has_value());
                subscribed->mutable_qualities(0)->set_quality(livekit::LOW);
                subscribed->mutable_qualities(0)->set_enabled(true);
                EXPECT_TRUE(dynacast(update, policy, 1920, 1080, encodings, VideoBitrateMode::Static));
            }
            for (const auto& encoding : encodings) {
                if (source == livekit::SCREEN_SHARE || encoding.rid == "q") {
                    EXPECT_TRUE(encoding.active);
                    if (source == livekit::SCREEN_SHARE)
                        EXPECT_EQ(encoding.min_bitrate_bps, encoding.max_bitrate_bps);
                    else
                        EXPECT_FALSE(encoding.min_bitrate_bps.has_value());
                } else {
                    EXPECT_FALSE(encoding.active);
                    EXPECT_FALSE(encoding.min_bitrate_bps.has_value());
                    EXPECT_FALSE(encoding.max_bitrate_bps.has_value());
                }
            }
            EXPECT_EQ(detail::apply_video_bitrate(policy, 1920, 1080, encodings, VideoBitrateMode::Adaptive),
                      source == livekit::SCREEN_SHARE);
            for (const auto& encoding : encodings) EXPECT_FALSE(encoding.min_bitrate_bps.has_value());
            for (auto& quality : *subscribed->mutable_qualities()) quality.set_enabled(true);
            EXPECT_EQ(dynacast(update, policy, 1920, 1080, encodings, VideoBitrateMode::Adaptive),
                      source == livekit::CAMERA);
            const auto restored = detail::publication_encodings(source, 1920, 1080, VideoBitrateMode::Adaptive);
            std::ranges::reverse(encodings);
            for (size_t i = 0; i < encodings.size(); ++i) {
                EXPECT_EQ(encodings[i].min_bitrate_bps, restored[i].min_bitrate_bps);
                EXPECT_EQ(encodings[i].max_bitrate_bps, restored[i].max_bitrate_bps);
                EXPECT_EQ(encodings[i].active, restored[i].active);
            }
        }
        for (const auto source : {livekit::MICROPHONE, livekit::SCREEN_SHARE_AUDIO}) {
            const auto adaptive = detail::publication_encodings(source, 0, 0, VideoBitrateMode::Adaptive);
            const auto fixed = detail::publication_encodings(source, 0, 0, VideoBitrateMode::Static);
            ASSERT_EQ(fixed.size(), 1u);
            EXPECT_FALSE(fixed.front().min_bitrate_bps.has_value());
            EXPECT_EQ(fixed.front().max_bitrate_bps, adaptive.front().max_bitrate_bps);
        }
    }

    TEST(LiveKitLayers, ScreenBudgetUsesCodecResolutionAndFrameRateWithBoundedInputs) {
        EXPECT_EQ(max_screen_bitrate_bps(3840, 2160, 120, VideoCodec::Av1), 30'000'000);
        EXPECT_EQ(max_screen_bitrate_bps(3840, 2160, 120, VideoCodec::H264), 30'000'000);
        EXPECT_EQ(max_screen_bitrate_bps(3840, 2160, 60, VideoCodec::Av1), 17'838'106);
        EXPECT_EQ(max_screen_bitrate_bps(3840, 2160, 60, VideoCodec::H264), 29'730'177);
        EXPECT_EQ(max_screen_bitrate_bps(1920, 1080, 120, VideoCodec::Av1), 10'606'601);
        EXPECT_EQ(max_screen_bitrate_bps(1920, 1080, 120, VideoCodec::H264), 17'677'669);
        EXPECT_EQ(max_screen_bitrate_bps(1280, 720, 60, VideoCodec::Av1), 3'432'945);
        EXPECT_EQ(max_screen_bitrate_bps(1280, 720, 60, VideoCodec::H264), 5'721'575);
        for (const auto codec : {VideoCodec::Av1, VideoCodec::H264}) {
            SCOPED_TRACE(static_cast<int>(codec));
            EXPECT_EQ(max_screen_bitrate_bps(3840, 2160, kMaxScreenFps, codec), 30'000'000);
            EXPECT_EQ(max_screen_bitrate_bps(2160, 3840, 120, codec), max_screen_bitrate_bps(3840, 2160, 120, codec));
            EXPECT_EQ(max_screen_bitrate_bps(1080, 1920, 60, codec), max_screen_bitrate_bps(1920, 1080, 60, codec));
            EXPECT_LT(max_screen_bitrate_bps(3840, 2088, 30, codec), max_screen_bitrate_bps(3840, 2160, 30, codec));
            EXPECT_EQ(max_screen_bitrate_bps(7680, 4320, 120, codec), max_screen_bitrate_bps(3840, 2160, 120, codec));
            EXPECT_EQ(max_screen_bitrate_bps(3840, 2160, kMaxScreenFps + 1, codec),
                      max_screen_bitrate_bps(3840, 2160, kMaxScreenFps, codec));
            EXPECT_GT(max_screen_bitrate_bps(640, 360, 1, codec), 0);
            for (const auto [width, height, fps] : {std::tuple{0, 2160, 120},
                                                    std::tuple{3840, 0, 120},
                                                    std::tuple{-3840, 2160, 120},
                                                    std::tuple{3840, -2160, 120},
                                                    std::tuple{-3840, -2160, 120},
                                                    std::tuple{3840, 2160, 0},
                                                    std::tuple{3840, 2160, -120}}) {
                EXPECT_EQ(max_screen_bitrate_bps(width, height, fps, codec), 0);
            }
            int previous_resolution = 0;
            for (const auto& resolution : stream_defaults::kScreenResolutions | std::views::reverse) {
                const int budget = max_screen_bitrate_bps(resolution.width, resolution.height, 120, codec);
                EXPECT_GT(budget, previous_resolution);
                previous_resolution = budget;
                int previous_frame_rate = 0;
                for (const int fps : stream_defaults::kScreenFrameRates | std::views::reverse) {
                    const int frame_rate_budget =
                        max_screen_bitrate_bps(resolution.width, resolution.height, fps, codec);
                    EXPECT_GE(frame_rate_budget, previous_frame_rate);
                    EXPECT_LE(frame_rate_budget, 30'000'000);
                    previous_frame_rate = frame_rate_budget;
                }
            }
        }
        for (const auto& resolution : stream_defaults::kScreenResolutions) {
            for (const int fps : stream_defaults::kScreenFrameRates) {
                EXPECT_GE(max_screen_bitrate_bps(resolution.width, resolution.height, fps, VideoCodec::H264),
                          max_screen_bitrate_bps(resolution.width, resolution.height, fps, VideoCodec::Av1));
            }
        }
    }

    TEST(LiveKitLayers, ScreenBudgetsAndFrameRatesSurviveDynacastAndBitrateChangesForEveryPreset) {
        const auto environment = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
        auto factory = webrtc::make_ref_counted<webrtc::EncoderStreamFactory>(webrtc::VideoEncoder::EncoderInfo{});
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        for (const auto codec : {VideoCodec::Av1, VideoCodec::H264}) {
            const auto name = detail::publication_codec(livekit::SCREEN_SHARE, codec);
            for (const auto& resolution : stream_defaults::kScreenResolutions) {
                const int width = resolution.width;
                const int height = resolution.height;
                for (const auto mode : {VideoBitrateMode::Static, VideoBitrateMode::Adaptive}) {
                    for (const int fps : stream_defaults::kScreenFrameRates) {
                        SCOPED_TRACE(::testing::Message() << name << " " << width << "x" << height << " fps=" << fps
                                                          << " mode=" << static_cast<int>(mode));
                        const int budget = max_screen_bitrate_bps(width, height, fps, codec);
                        EXPECT_LE(budget, 30'000'000);
                        auto encodings =
                            detail::publication_encodings(livekit::SCREEN_SHARE, width, height, mode, fps, codec);
                        ASSERT_EQ(encodings.size(), 1u);
                        const auto check = [&](VideoBitrateMode current_mode, bool active) {
                            const auto& encoding = encodings.front();
                            EXPECT_EQ(encoding.active, active);
                            EXPECT_EQ(encoding.max_framerate, fps);
                            EXPECT_EQ(encoding.max_bitrate_bps, active ? std::optional<int>{budget} : std::nullopt);
                            EXPECT_EQ(encoding.min_bitrate_bps,
                                      active && current_mode == VideoBitrateMode::Static ? std::optional<int>{budget}
                                                                                         : std::nullopt);
                            webrtc::VideoEncoderConfig config;
                            config.codec_type =
                                codec == VideoCodec::Av1 ? webrtc::kVideoCodecAV1 : webrtc::kVideoCodecH264;
                            config.content_type = webrtc::VideoEncoderConfig::ContentType::kScreen;
                            config.number_of_streams = 1;
                            config.simulcast_layers.resize(1);
                            auto& layer = config.simulcast_layers.front();
                            layer.active = active;
                            layer.scale_resolution_down_by = encoding.scale_resolution_down_by.value_or(1.0);
                            layer.scalability_mode = webrtc::ScalabilityMode::kL1T1;
                            layer.min_bitrate_bps = encoding.min_bitrate_bps.value_or(-1);
                            layer.max_bitrate_bps = encoding.max_bitrate_bps.value_or(-1);
                            layer.max_framerate = encoding.max_framerate.value_or(-1);
                            const auto streams =
                                factory->CreateEncoderStreams(environment.field_trials(), width, height, config);
                            ASSERT_EQ(streams.size(), 1u);
                            EXPECT_EQ(streams.front().max_framerate, fps);
                            if (active)
                                EXPECT_EQ(streams.front().max_bitrate_bps, budget);
                        };
                        check(mode, true);
                        livekit::SubscribedQualityUpdate update;
                        auto* subscribed = update.add_subscribed_codecs();
                        subscribed->set_codec(codec == VideoCodec::H264 ? "h264" : "av1");
                        auto* quality = subscribed->add_qualities();
                        quality->set_quality(livekit::LOW);
                        quality->set_enabled(false);
                        EXPECT_TRUE(dynacast(update, policy, width, height, encodings, mode, name));
                        check(mode, false);
                        quality->set_enabled(true);
                        EXPECT_TRUE(dynacast(update, policy, width, height, encodings, mode, name));
                        check(mode, true);
                        EXPECT_FALSE(dynacast(update, policy, width, height, encodings, mode, name));
                        const auto other_mode =
                            mode == VideoBitrateMode::Static ? VideoBitrateMode::Adaptive : VideoBitrateMode::Static;
                        EXPECT_TRUE(detail::apply_video_bitrate(policy, width, height, encodings, other_mode, name));
                        check(other_mode, true);
                        EXPECT_TRUE(detail::apply_video_bitrate(policy, width, height, encodings, mode, name));
                        check(mode, true);
                    }
                }
            }
        }
    }

    TEST(LiveKitLayers, ScreenBudgetRecalculationUsesEncodingFrameRateAndCodecWithoutChangingCameraOrAudio) {
        const auto& screen_policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        auto screen = detail::publication_encodings(livekit::SCREEN_SHARE, 3840, 2160, VideoBitrateMode::Adaptive, 30);
        screen.front().max_framerate = 120;
        EXPECT_TRUE(detail::apply_video_bitrate(screen_policy, 3840, 2160, screen, VideoBitrateMode::Adaptive));
        EXPECT_EQ(screen.front().max_bitrate_bps, 30'000'000);
        screen.front().max_framerate = 60;
        EXPECT_TRUE(detail::apply_video_bitrate(screen_policy, 3840, 2160, screen, VideoBitrateMode::Adaptive, "h264"));
        EXPECT_EQ(screen.front().max_bitrate_bps, 29'730'177);
        screen.front().max_framerate.reset();
        EXPECT_FALSE(
            detail::apply_video_bitrate(screen_policy, 3840, 2160, screen, VideoBitrateMode::Adaptive, "h264"));
        EXPECT_EQ(screen.front().max_bitrate_bps, 29'730'177);
        const auto& camera_policy = *detail::publication_policy(livekit::CAMERA);
        auto camera = detail::publication_encodings(livekit::CAMERA,
                                                    1280,
                                                    720,
                                                    VideoBitrateMode::Adaptive,
                                                    120,
                                                    VideoCodec::H264);
        EXPECT_FALSE(detail::apply_video_bitrate(camera_policy, 1280, 720, camera, VideoBitrateMode::Adaptive, "VP8"));
        ASSERT_EQ(camera.size(), 3u);
        EXPECT_EQ(camera.back().max_bitrate_bps, stream_defaults::kMaxCameraBitrateBps);
        for (const auto& encoding : camera) EXPECT_EQ(encoding.max_framerate, 120);
        for (const auto [source, budget] :
             {std::pair{livekit::MICROPHONE, 64'000}, std::pair{livekit::SCREEN_SHARE_AUDIO, 128'000}}) {
            const auto audio =
                detail::publication_encodings(source, 3840, 2160, VideoBitrateMode::Static, 120, VideoCodec::H264);
            ASSERT_EQ(audio.size(), 1u);
            EXPECT_EQ(audio.front().max_bitrate_bps, budget);
            EXPECT_FALSE(audio.front().min_bitrate_bps.has_value());
            EXPECT_FALSE(audio.front().max_framerate.has_value());
        }
    }

    TEST(LiveKitChannelMedia, AudioBitratesFollowTheChannelWithinRangeAndDefaultWithoutIt) {
        const auto& voice = *detail::publication_policy(livekit::MICROPHONE);
        const auto& sound = *detail::publication_policy(livekit::SCREEN_SHARE_AUDIO);
        EXPECT_EQ(detail::audio_bitrate_bps(voice, {}), stream_defaults::kVoiceBitrateBps);
        EXPECT_EQ(detail::audio_bitrate_bps(sound, {}), stream_defaults::kSystemAudioBitrateBps);
        const handlers::ChannelMedia media{.voice_bitrate = 40, .stream_audio_bitrate = 192};
        EXPECT_EQ(detail::audio_bitrate_bps(voice, media), 40'000);
        EXPECT_EQ(detail::audio_bitrate_bps(sound, media), 192'000);
        EXPECT_EQ(detail::audio_bitrate_bps(voice, {.voice_bitrate = 1000}), 384'000);
        EXPECT_EQ(detail::audio_bitrate_bps(sound, {.stream_audio_bitrate = 1}), 32'000);
        const auto microphone = detail::publication_encodings(livekit::MICROPHONE,
                                                              0,
                                                              0,
                                                              VideoBitrateMode::Static,
                                                              60,
                                                              VideoCodec::Av1,
                                                              media);
        ASSERT_EQ(microphone.size(), 1u);
        EXPECT_EQ(microphone[0].max_bitrate_bps, 40'000);
        const auto stereo = detail::publication_encodings(livekit::SCREEN_SHARE_AUDIO,
                                                          0,
                                                          0,
                                                          VideoBitrateMode::Static,
                                                          60,
                                                          VideoCodec::Av1,
                                                          media);
        ASSERT_EQ(stereo.size(), 1u);
        EXPECT_EQ(stereo[0].max_bitrate_bps, 192'000);
        EXPECT_EQ(detail::publication_request(livekit::MICROPHONE, "voice", 0, 0).disable_dtx(), false);
    }

    TEST(LiveKitChannelMedia, StreamCeilingCapsTheScreenBudgetLiveAndAutomaticRestoresIt) {
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        for (const auto mode : {VideoBitrateMode::Static, VideoBitrateMode::Adaptive}) {
            for (const auto codec : {VideoCodec::Av1, VideoCodec::H264}) {
                SCOPED_TRACE(::testing::Message() << static_cast<int>(mode) << " " << static_cast<int>(codec));
                const auto name = detail::publication_codec(livekit::SCREEN_SHARE, codec);
                auto encodings = detail::publication_encodings(livekit::SCREEN_SHARE, 3840, 2160, mode, 60, codec);
                const auto automatic = encodings[0].max_bitrate_bps;
                ASSERT_GT(automatic.value_or(0), 4'000'000);
                const handlers::ChannelMedia capped{.voice_bitrate = 64,
                                                    .stream_audio_bitrate = 128,
                                                    .stream_max_bitrate = 4000};
                const auto fresh =
                    detail::publication_encodings(livekit::SCREEN_SHARE, 3840, 2160, mode, 60, codec, capped);
                EXPECT_EQ(fresh[0].max_bitrate_bps, 4'000'000);
                EXPECT_EQ(fresh[0].min_bitrate_bps.has_value(), mode == VideoBitrateMode::Static);
                EXPECT_TRUE(detail::apply_video_bitrate(policy, 3840, 2160, encodings, mode, name, capped));
                EXPECT_EQ(encodings[0].max_bitrate_bps, 4'000'000);
                EXPECT_FALSE(detail::apply_video_bitrate(policy, 3840, 2160, encodings, mode, name, capped));
                const detail::ScreenEncodings group = codec == VideoCodec::Av1
                                                          ? detail::ScreenEncodings{.primary = &encodings[0]}
                                                          : detail::ScreenEncodings{.h264 = &encodings[0]};
                EXPECT_FALSE(detail::limit_screen_bitrate(group, mode));
                EXPECT_EQ(encodings[0].max_bitrate_bps, 4'000'000);
                const handlers::ChannelMedia loose{.stream_max_bitrate = 24000};
                EXPECT_TRUE(detail::apply_video_bitrate(policy, 3840, 2160, encodings, mode, name, loose));
                EXPECT_EQ(encodings[0].max_bitrate_bps, std::min(*automatic, 24'000'000));
                EXPECT_TRUE(detail::apply_video_bitrate(policy, 3840, 2160, encodings, mode, name, capped));
                EXPECT_TRUE(detail::apply_video_bitrate(policy, 3840, 2160, encodings, mode, name));
                EXPECT_EQ(encodings[0].max_bitrate_bps, automatic);
                EXPECT_EQ(detail::screen_ceiling_bps({.stream_max_bitrate = 1}), 500'000);
                EXPECT_EQ(detail::screen_ceiling_bps({.stream_max_bitrate = 24000}), 24'000'000);
                EXPECT_EQ(detail::screen_ceiling_bps({.stream_max_bitrate = 30000}), 30'000'000);
                EXPECT_EQ(detail::screen_ceiling_bps({.stream_max_bitrate = 30001}), 30'000'000);
                EXPECT_EQ(detail::screen_ceiling_bps({}), std::numeric_limits<int>::max());
            }
        }
    }

    class AudioDelayReceiver : public webrtc::RtpReceiverInterface {
    public:
        explicit AudioDelayReceiver(webrtc::MediaType type)
            : type_(type) {}
        webrtc::scoped_refptr<webrtc::MediaStreamTrackInterface> track() const override { return nullptr; }
        webrtc::MediaType media_type() const override { return type_; }
        std::string id() const override { return "audio-delay-test"; }
        webrtc::RtpParameters GetParameters() const override { return {}; }
        void SetObserver(webrtc::RtpReceiverObserverInterface*) override {}
        void SetJitterBufferMinimumDelay(std::optional<double> seconds) override { delays.push_back(seconds); }

        std::vector<std::optional<double>> delays;

    private:
        const webrtc::MediaType type_;
    };

    TEST(LiveKitMedia, ScreenPlayoutUsesSecondsAndReleasesTheReceiverOnReset) {
        const auto video = webrtc::make_ref_counted<AudioDelayReceiver>(webrtc::MediaType::VIDEO);
        const auto audio = webrtc::make_ref_counted<AudioDelayReceiver>(webrtc::MediaType::AUDIO);
        detail::apply_screen_playout_delay(*video, 60ms);
        detail::apply_screen_playout_delay(*video, 80ms);
        detail::apply_screen_playout_delay(*video, 0ms);
        detail::apply_screen_playout_delay(*audio, 60ms);
        EXPECT_TRUE(audio->delays.empty());
        EXPECT_EQ(video->delays, (std::vector<std::optional<double>>{0.060, 0.080, std::nullopt}));
    }

    TEST(LiveKitMedia, ScreenAudioReceiverRestoresDefaultDelayWhen384KbpsChanges) {
        const auto receiver = webrtc::make_ref_counted<AudioDelayReceiver>(webrtc::MediaType::AUDIO);
        LiveKitTrack screen_audio;
        screen_audio.info.set_source(livekit::SCREEN_SHARE_AUDIO);
        screen_audio.info.set_type(livekit::AUDIO);

        detail::apply_audio_receive_delay(*receiver, nullptr, {.stream_audio_bitrate = 384});
        EXPECT_TRUE(receiver->delays.empty());
        detail::apply_audio_receive_delay(*receiver, &screen_audio, {.stream_audio_bitrate = 384});
        detail::apply_audio_receive_delay(*receiver, &screen_audio, {.stream_audio_bitrate = 173});
        detail::apply_audio_receive_delay(*receiver, &screen_audio, {.stream_audio_bitrate = 384});
        detail::apply_audio_receive_delay(*receiver, &screen_audio, {});
        EXPECT_EQ(receiver->delays, (std::vector<std::optional<double>>{0.080, std::nullopt, 0.080, std::nullopt}));

        const auto reconnected = webrtc::make_ref_counted<AudioDelayReceiver>(webrtc::MediaType::AUDIO);
        detail::apply_audio_receive_delay(*reconnected, &screen_audio, {.stream_audio_bitrate = 384});
        EXPECT_EQ(reconnected->delays, (std::vector<std::optional<double>>{0.080}));
    }

    TEST(LiveKitMedia, ScreenAudioReceiverDelayDoesNotChangeMicrophonesOrVideo) {
        for (const auto type : {webrtc::MediaType::AUDIO, webrtc::MediaType::VIDEO}) {
            const auto receiver = webrtc::make_ref_counted<AudioDelayReceiver>(type);
            for (const auto source : {livekit::MICROPHONE, livekit::CAMERA, livekit::SCREEN_SHARE}) {
                LiveKitTrack track;
                track.info.set_source(source);
                detail::apply_audio_receive_delay(*receiver,
                                                  &track,
                                                  {.voice_bitrate = 384, .stream_audio_bitrate = 384});
            }
            if (type == webrtc::MediaType::VIDEO) {
                LiveKitTrack track;
                track.info.set_source(livekit::SCREEN_SHARE_AUDIO);
                detail::apply_audio_receive_delay(*receiver, &track, {.stream_audio_bitrate = 384});
            }
            EXPECT_TRUE(receiver->delays.empty());
        }
    }

    class Socket final : public SignalingSocket {
    public:
        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override {
            std::scoped_lock lock(mutex);
            urls.push_back(url);
            tokens.push_back(token);
            current = std::move(handlers);
            return {};
        }
        bool send(const std::string& payload) override {
            livekit::SignalRequest request;
            EXPECT_TRUE(request.ParseFromString(payload));
            std::scoped_lock lock(mutex);
            sent.push_back(std::move(request));
            return true;
        }
        void close() override {}
        void receive(const livekit::SignalResponse& response) {
            Handlers handlers;
            {
                std::scoped_lock lock(mutex);
                handlers = current;
            }
            handlers.on_binary(response.SerializeAsString());
        }
        bool wait_open(size_t count) {
            return test_util::wait_until([&] {
                std::scoped_lock lock(mutex);
                return urls.size() >= count;
            });
        }
        std::vector<livekit::SignalRequest> requests() {
            std::scoped_lock lock(mutex);
            return sent;
        }
        std::mutex mutex;
        Handlers current;
        std::vector<std::string> urls, tokens;
        std::vector<livekit::SignalRequest> sent;
    };

    TEST(LiveKitMedia, SubscriberReadinessHasABoundedWaitWithoutDelayingSubscriptionsOrPublications) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<unsigned> joined{0}, ready{0}, rejoin{0};
        LiveKitClient client(runtime,
                             socket,
                             {.on_joined = [&](const auto&) { ++joined; },
                              .on_ready = [&] { ++ready; },
                              .on_leave =
                                  [&](const livekit::LeaveRequest& leave) {
                                      EXPECT_EQ(leave.action(), livekit::LeaveRequest::RECONNECT);
                                      EXPECT_EQ(leave.reason(), livekit::STATE_MISMATCH);
                                      ++rejoin;
                                  }});
        client.publish_microphone();
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        auto* join = response.mutable_join();
        join->mutable_participant()->set_sid("PA_me");
        join->set_subscriber_primary(true);
        *join->add_other_participants() = participant();
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return joined == 1; }));
        ASSERT_TRUE(test_util::wait_until([&] {
            const auto sent = socket->requests();
            return std::ranges::any_of(sent, [](const auto& request) { return request.has_add_track(); });
        }));
        const auto sent = socket->requests();
        const auto subscription = std::ranges::find_if(sent, [](const auto& request) {
            return request.has_subscription() && request.subscription().subscribe();
        });
        const auto publication =
            std::ranges::find_if(sent, [](const auto& request) { return request.has_add_track(); });
        ASSERT_NE(subscription, sent.end());
        EXPECT_LT(subscription, publication);
        EXPECT_EQ(ready.load(), 0u);
        EXPECT_EQ(rejoin.load(), 0u);
        client.unpublish(livekit::MICROPHONE);
        ASSERT_TRUE(test_util::wait_until([&] { return rejoin == 1; }, livekit_config::kNegotiationTimeout + 3s));
        EXPECT_EQ(ready.load(), 0u);
    }

    TEST(LiveKitMedia, AudioSenderParametersSupport384KbpsAtPublicationAndDuringLiveChanges) {
        for (const auto source : {livekit::MICROPHONE, livekit::SCREEN_SHARE_AUDIO}) {
            SCOPED_TRACE(static_cast<int>(source));
            auto config = test_util::headless_audio_runtime();
            config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
            WebRtcRuntime runtime(config);
            auto socket = std::make_shared<Socket>();
            std::atomic<unsigned> errors{0};
            LiveKitClient::Callbacks callbacks;
            callbacks.on_error = [&](const std::string& message) {
                ADD_FAILURE() << message;
                ++errors;
            };
            LiveKitClient client(runtime, socket, callbacks);
            client.set_channel_media({.voice_bitrate = 384, .stream_audio_bitrate = 384});
            client.connect("ws://localhost:7880", "token");
            ASSERT_TRUE(socket->wait_open(1));
            livekit::SignalResponse response;
            response.mutable_join()->mutable_participant()->set_sid("PA_me");
            response.mutable_join()->set_subscriber_primary(true);
            socket->receive(response);
            if (source == livekit::MICROPHONE)
                client.publish_microphone();
            else
                client.publish_screen_audio();
            ASSERT_TRUE(test_util::wait_until([&] {
                return std::ranges::any_of(socket->requests(),
                                           [](const auto& request) { return request.has_add_track(); });
            }));
            const auto requests = socket->requests();
            const auto request =
                std::ranges::find_if(requests, [](const auto& value) { return value.has_add_track(); });
            ASSERT_EQ(request->add_track().source(), source);
            response.Clear();
            response.mutable_track_published()->set_cid(request->add_track().cid());
            auto* track = response.mutable_track_published()->mutable_track();
            track->set_sid("TR_audio");
            track->set_source(source);
            track->set_type(livekit::AUDIO);
            socket->receive(response);
            ASSERT_TRUE(test_util::wait_until([&] {
                return std::ranges::any_of(socket->requests(), [](const auto& value) { return value.has_offer(); });
            }));

            WebRtcRuntime answer_runtime(config);
            auto answer_socket = std::make_shared<Socket>();
            LiveKitClient answerer(answer_runtime,
                                   answer_socket,
                                   std::move(callbacks),
                                   LiveKitClient::Mode::PreviewOnly);
            answerer.connect("ws://localhost:7880", "answer-token");
            ASSERT_TRUE(answer_socket->wait_open(1));
            response.Clear();
            response.mutable_join()->mutable_participant()->set_sid("PA_answer");
            response.mutable_join()->set_subscriber_primary(true);
            answer_socket->receive(response);
            const auto offers = socket->requests();
            const auto offer = std::ranges::find_if(offers, [](const auto& value) { return value.has_offer(); });
            response.Clear();
            *response.mutable_offer() = offer->offer();
            answer_socket->receive(response);
            ASSERT_TRUE(test_util::wait_until([&] {
                return std::ranges::any_of(answer_socket->requests(),
                                           [](const auto& value) { return value.has_answer(); });
            }));
            const auto answers = answer_socket->requests();
            const auto answer = std::ranges::find_if(answers, [](const auto& value) { return value.has_answer(); });
            response.Clear();
            *response.mutable_answer() = answer->answer();
            socket->receive(response);

            const auto sender_bitrate = [&]() -> std::optional<int> {
                auto done = std::make_shared<std::promise<LiveKitPort::Stats>>();
                auto future = done->get_future();
                client.get_stats([done](auto stats) { done->set_value(std::move(stats)); });
                if (future.wait_for(5s) != std::future_status::ready)
                    return std::nullopt;
                const auto stats = future.get();
                const auto audio = stats.publisher.find_outbound<OutboundAudio>();
                return audio ? audio->max_bitrate_bps : std::nullopt;
            };
            ASSERT_TRUE(test_util::wait_until([&] { return sender_bitrate().has_value(); }));
            EXPECT_EQ(sender_bitrate(), 384'000);
            client.set_channel_media({.voice_bitrate = 91, .stream_audio_bitrate = 173});
            EXPECT_EQ(sender_bitrate(), source == livekit::MICROPHONE ? 91'000 : 173'000);
            client.set_channel_media({.voice_bitrate = 1000, .stream_audio_bitrate = 1000});
            EXPECT_EQ(sender_bitrate(), 384'000);
            client.set_channel_media({.voice_bitrate = std::numeric_limits<std::int64_t>::max(),
                                      .stream_audio_bitrate = std::numeric_limits<std::int64_t>::max()});
            EXPECT_EQ(sender_bitrate(), 384'000);
            client.set_channel_media({.voice_bitrate = 1, .stream_audio_bitrate = 1});
            EXPECT_EQ(sender_bitrate(), source == livekit::MICROPHONE ? 8'000 : 32'000);
            client.set_channel_media({});
            EXPECT_EQ(sender_bitrate(), source == livekit::MICROPHONE ? 64'000 : 128'000);
            EXPECT_EQ(errors.load(), 0U);
        }
    }

    TEST(LiveKitMedia, ScreenOfferDoesNotEnableConferenceMode) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        LiveKitClient client(runtime, socket, {});
        ScreenCapture capture(runtime, {});
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_me");
        response.mutable_join()->set_subscriber_primary(true);
        socket->receive(response);
        const std::vector<uint8_t> frame(64 * 36 * 4);
        (void) capture.submit_bgra_frame(frame, 64, 36, 64 * 4, 1'000'000);
        client.publish_screen(capture, VideoCodec::Av1);
        ASSERT_TRUE(test_util::wait_until([&] {
            const auto all = socket->requests();
            return std::ranges::any_of(all, [](const auto& r) { return r.has_add_track(); });
        }));
        const auto all = socket->requests();
        const auto request = std::ranges::find_if(all, [](const auto& r) { return r.has_add_track(); });
        response.Clear();
        response.mutable_track_published()->set_cid(request->add_track().cid());
        response.mutable_track_published()->mutable_track()->set_sid("TR_screen");
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] {
            const auto sent = socket->requests();
            return std::ranges::any_of(sent, [](const auto& r) { return r.has_offer(); });
        }));
        for (const auto& sent : socket->requests()) {
            if (!sent.has_offer()) {
                continue;
            }
            EXPECT_NE(sent.offer().sdp().find("m=video"), std::string::npos);
            EXPECT_EQ(sent.offer().sdp().find("a=x-google-flag:conference"), std::string::npos);
        }
    }

    TEST(LiveKitMedia, UpdatedScreenDimensionsChangeTheLiveSenderBudgetWithoutRepublishing) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<unsigned> errors{0};
        LiveKitClient::Callbacks callbacks;
        callbacks.on_error = [&](const std::string& message) {
            ADD_FAILURE() << message;
            ++errors;
        };
        LiveKitClient client(runtime, socket, callbacks);
        ScreenCapture capture(runtime, {});
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_me");
        response.mutable_join()->set_subscriber_primary(true);
        socket->receive(response);
        const std::vector<uint8_t> frame(1280 * 720 * 4);
        (void) capture.submit_bgra_frame(frame, 1280, 720, 1280 * 4, 1'000'000);
        client.publish_screen(capture, VideoCodec::Av1);
        const auto added = [&] {
            std::vector<livekit::AddTrackRequest> result;
            for (const auto& request : socket->requests())
                if (request.has_add_track())
                    result.push_back(request.add_track());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return added().size() == 1; }));
        capture.stop();
        client.publish_screen(capture, VideoCodec::Av1);
        const std::vector<uint8_t> before_ack(960 * 540 * 4);
        (void) capture.submit_bgra_frame(before_ack, 960, 540, 960 * 4, 1'500'000);
        response.Clear();
        response.mutable_track_published()->set_cid(added().front().cid());
        auto* track = response.mutable_track_published()->mutable_track();
        track->set_sid("TR_screen");
        track->set_source(livekit::SCREEN_SHARE);
        track->set_type(livekit::VIDEO);
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] {
            return std::ranges::any_of(socket->requests(), [](const auto& request) { return request.has_offer(); });
        }));

        WebRtcRuntime answer_runtime(config);
        auto answer_socket = std::make_shared<Socket>();
        LiveKitClient answerer(answer_runtime, answer_socket, std::move(callbacks), LiveKitClient::Mode::PreviewOnly);
        answerer.connect("ws://localhost:7880", "answer-token");
        ASSERT_TRUE(answer_socket->wait_open(1));
        response.Clear();
        response.mutable_join()->mutable_participant()->set_sid("PA_answer");
        response.mutable_join()->set_subscriber_primary(true);
        answer_socket->receive(response);
        const auto requests = socket->requests();
        const auto offer = std::ranges::find_if(requests, [](const auto& request) { return request.has_offer(); });
        response.Clear();
        *response.mutable_offer() = offer->offer();
        answer_socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] {
            return std::ranges::any_of(answer_socket->requests(),
                                       [](const auto& request) { return request.has_answer(); });
        }));
        const auto answers = answer_socket->requests();
        const auto answer = std::ranges::find_if(answers, [](const auto& request) { return request.has_answer(); });
        response.Clear();
        *response.mutable_answer() = answer->answer();
        socket->receive(response);

        const auto sender = [&]() -> std::optional<OutboundRtpStream> {
            auto done = std::make_shared<std::promise<LiveKitPort::Stats>>();
            auto future = done->get_future();
            client.get_stats([done](auto stats) { done->set_value(std::move(stats)); });
            if (future.wait_for(5s) != std::future_status::ready)
                return std::nullopt;
            const auto stats = future.get();
            const auto* video = stats.publisher.find_outbound<OutboundVideo>();
            return video ? std::optional{*video} : std::nullopt;
        };
        const auto pending_budget = max_screen_bitrate_bps(960, 540, kDefaultScreenFps, VideoCodec::Av1);
        ASSERT_TRUE(test_util::wait_until([&] {
            const auto current = sender();
            return current && current->max_bitrate_bps == pending_budget;
        }));
        const auto previous = *sender();
        EXPECT_EQ(previous.max_bitrate_bps, pending_budget);
        capture.stop();
        client.publish_screen(capture, VideoCodec::Av1);
        EXPECT_EQ(sender()->max_bitrate_bps, previous.max_bitrate_bps);
        const std::vector<uint8_t> larger(1920 * 1080 * 4);
        (void) capture.submit_bgra_frame(larger, 1920, 1080, 1920 * 4, 2'000'000);
        const auto expected = max_screen_bitrate_bps(1920, 1080, kDefaultScreenFps, VideoCodec::Av1);
        ASSERT_TRUE(test_util::wait_until([&] {
            const auto current = sender();
            return current && current->max_bitrate_bps == expected;
        }));
        const auto updated = *sender();
        EXPECT_EQ(updated.mid, previous.mid);
        EXPECT_EQ(updated.id, previous.id);
        EXPECT_EQ(added().size(), 1u);
        EXPECT_EQ(std::ranges::count_if(socket->requests(), [](const auto& request) { return request.has_offer(); }),
                  1);
        EXPECT_EQ(errors.load(), 0u);
    }

    TEST(LiveKitMedia, ScreenPreviewIsSilentAndDoesNotCancelAnActiveWatch) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        LiveKitClient client(runtime, socket, {});
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        auto* join = response.mutable_join();
        join->mutable_participant()->set_sid("PA_me");
        join->set_subscriber_primary(true);
        *join->add_other_participants() = participant();
        socket->receive(response);
        const auto subscriptions = [&] {
            std::vector<livekit::UpdateSubscription> result;
            for (const auto& request : socket->requests())
                if (request.has_subscription())
                    result.push_back(request.subscription());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return subscriptions().size() == 1; }));
        client.preview("alice", true);
        client.set_voice_mode(handlers::VoiceMode::Muted);
        ASSERT_TRUE(test_util::wait_until([&] {
            return std::ranges::any_of(socket->requests(), [](const auto& request) {
                const auto& attributes = request.update_metadata().attributes();
                const auto voice = attributes.find("voice");
                return request.has_update_metadata() && voice != attributes.end() &&
                       voice->second == handlers::to_string(handlers::VoiceMode::Muted);
            });
        }));
        EXPECT_EQ(subscriptions().size(), 1U);
        for (const auto& request : socket->requests()) {
            if (!request.has_update_metadata())
                continue;
            const auto watching = request.update_metadata().attributes().find("watching");
            if (watching != request.update_metadata().attributes().end())
                EXPECT_EQ(watching->second, "[]");
        }
        client.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until([&] { return subscriptions().size() == 2; }));
        const auto audio = subscriptions().back();
        EXPECT_TRUE(audio.subscribe());
        ASSERT_EQ(audio.track_sids_size(), 2);
        EXPECT_EQ(std::set<std::string>(audio.track_sids().begin(), audio.track_sids().end()),
                  (std::set<std::string>{"TR_3", "TR_4"}));
        client.preview("alice", false);
        client.watch("alice", false);
        ASSERT_TRUE(test_util::wait_until([&] { return subscriptions().size() >= 3; }));
        const auto all = subscriptions();
        ASSERT_EQ(all.size(), 3U);
        EXPECT_FALSE(all.back().subscribe());
        EXPECT_EQ(all.back().track_sids_size(), 2);
    }

    TEST(LiveKitMedia, DisabledCameraUnsubscribesOnlyCameraAndCanBeEnabledDuringAnActiveScreenWatch) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        LiveKitClient client(runtime, socket, {});
        client.set_camera_disabled("alice", true);
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        auto* join = response.mutable_join();
        join->mutable_participant()->set_sid("PA_me");
        join->set_subscriber_primary(true);
        const auto alice = participant();
        *join->add_other_participants() = alice;
        socket->receive(response);
        const auto subscriptions = [&] {
            std::vector<livekit::UpdateSubscription> result;
            for (const auto& request : socket->requests())
                if (request.has_subscription())
                    result.push_back(request.subscription());
            return result;
        };
        const auto tracks_for = [&](livekit::TrackSource source) {
            std::set<std::string> result;
            for (const auto& track : alice.tracks())
                if (track.source() == source)
                    result.insert(track.sid());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return subscriptions().size() == 1; }));
        auto subscription = subscriptions().back();
        EXPECT_TRUE(subscription.subscribe());
        EXPECT_EQ(std::set<std::string>(subscription.track_sids().begin(), subscription.track_sids().end()),
                  tracks_for(livekit::MICROPHONE));

        client.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until([&] { return subscriptions().size() == 2; }));
        subscription = subscriptions().back();
        EXPECT_TRUE(subscription.subscribe());
        auto screens = tracks_for(livekit::SCREEN_SHARE);
        screens.merge(tracks_for(livekit::SCREEN_SHARE_AUDIO));
        EXPECT_EQ(std::set<std::string>(subscription.track_sids().begin(), subscription.track_sids().end()), screens);

        client.set_camera_disabled("alice", false);
        ASSERT_TRUE(test_util::wait_until([&] { return subscriptions().size() == 3; }));
        subscription = subscriptions().back();
        EXPECT_TRUE(subscription.subscribe());
        EXPECT_EQ(std::set<std::string>(subscription.track_sids().begin(), subscription.track_sids().end()),
                  tracks_for(livekit::CAMERA));

        client.set_camera_disabled("alice", true);
        ASSERT_TRUE(test_util::wait_until([&] { return subscriptions().size() == 4; }));
        subscription = subscriptions().back();
        EXPECT_FALSE(subscription.subscribe());
        EXPECT_EQ(std::set<std::string>(subscription.track_sids().begin(), subscription.track_sids().end()),
                  tracks_for(livekit::CAMERA));
    }

    TEST(LiveKitMedia, PreviewRetriesWaitForTheDataTransportWithoutRenegotiating) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<unsigned> errors{0};
        LiveKitClient::Callbacks callbacks;
        callbacks.on_error = [&](const std::string& message) {
            ADD_FAILURE() << message;
            ++errors;
        };
        LiveKitClient client(runtime, socket, std::move(callbacks), LiveKitClient::Mode::PreviewOnly);
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        auto* join = response.mutable_join();
        join->mutable_participant()->set_sid("PA_me");
        join->set_subscriber_primary(true);
        *join->add_other_participants() = participant();
        socket->receive(response);
        client.preview("alice", true);
        const auto offers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& request : socket->requests())
                if (request.has_offer())
                    result.push_back(request.offer());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 1; }));
        const auto started = std::chrono::steady_clock::now();
        ASSERT_TRUE(test_util::wait_until(
            [&] { return std::chrono::steady_clock::now() - started >= livekit_config::kPreviewRenewInterval + 100ms; },
            livekit_config::kPreviewRenewInterval + 1s));
        std::string answer = offers().front().sdp();
        const auto setup = answer.find("a=setup:actpass");
        ASSERT_NE(setup, std::string::npos);
        answer.replace(setup, std::string_view("a=setup:actpass").size(), "a=setup:active");
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(std::move(answer));
        socket->receive(response);
        EXPECT_FALSE(
            test_util::wait_until([&] { return offers().size() > 1; }, livekit_config::kPreviewRenewInterval + 100ms));
        EXPECT_EQ(errors.load(), 0U);
        EXPECT_FALSE(runtime.sessions_open());
    }

    TEST(LiveKitMedia, FinalTrickleKeepsItsCandidateAndIgnoresAnEmptyCompletion) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::mutex errors_mutex;
        std::vector<std::string> errors;
        LiveKitClient::Callbacks callbacks;
        callbacks.on_error = [&](const std::string& message) {
            std::scoped_lock lock(errors_mutex);
            errors.push_back(message);
        };
        LiveKitClient client(runtime, socket, std::move(callbacks), LiveKitClient::Mode::PreviewOnly);
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        auto* join = response.mutable_join();
        join->mutable_participant()->set_sid("PA_me");
        join->set_subscriber_primary(true);
        *join->add_other_participants() = participant();
        socket->receive(response);
        client.preview("alice", true);
        std::string answer;
        ASSERT_TRUE(test_util::wait_until([&] {
            for (const auto& request : socket->requests()) {
                if (request.has_offer()) {
                    answer = request.offer().sdp();
                    return true;
                }
            }
            return false;
        }));

        response.Clear();
        auto* trickle = response.mutable_trickle();
        trickle->set_target(livekit::PUBLISHER);
        trickle->set_final(true);
        socket->receive(response);
        trickle->set_candidateinit(R"({"candidate":""})");
        socket->receive(response);
        // A final message may still carry the last candidate. An unknown MID
        // makes native validation observable after the queued answer is applied.
        trickle->set_candidateinit(
            R"({"candidate":"candidate:1 1 tcp 2122260223 127.0.0.1 9 typ host tcptype passive","sdpMid":"not-negotiated"})");
        socket->receive(response);
        EXPECT_FALSE(test_util::wait_until(
            [&] {
                std::scoped_lock lock(errors_mutex);
                return !errors.empty();
            },
            100ms));

        const auto setup = answer.find("a=setup:actpass");
        ASSERT_NE(setup, std::string::npos);
        answer.replace(setup, std::string_view("a=setup:actpass").size(), "a=setup:active");
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(std::move(answer));
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] {
            std::scoped_lock lock(errors_mutex);
            return !errors.empty();
        }));
        std::scoped_lock lock(errors_mutex);
        ASSERT_EQ(errors.size(), 1U);
        EXPECT_TRUE(errors.front().starts_with("adding LiveKit publisher ICE candidate failed"));
    }

    class PeerConnectionIce : public testing::Test {
    protected:
        void SetUp() override {
#ifdef _WIN32
            ASSERT_EQ(winsock.error(), 0);
#endif
            ASSERT_TRUE(webrtc::InitializeSSL());
            network = webrtc::Thread::CreateWithSocketServer();
            signaling = webrtc::Thread::Create();
            ASSERT_TRUE(network && signaling);
            ASSERT_TRUE(network->Start());
            ASSERT_TRUE(signaling->Start());

            webrtc::PeerConnectionFactoryDependencies dependencies;
            dependencies.network_thread = network.get();
            dependencies.signaling_thread = signaling.get();
            dependencies.socket_factory = network->socketserver();
            dependencies.env = detail::make_runtime_environment(WebRtcRuntimeConfig::AudioRouting::Tracks);
            dependencies.adm = network->BlockingCall([] { return detail::make_dummy_audio_device(); });
            ASSERT_TRUE(dependencies.adm);
            webrtc::EnableMediaWithDefaults(dependencies);
            factory = webrtc::CreateModularPeerConnectionFactory(std::move(dependencies));
            ASSERT_TRUE(factory);
            webrtc::PeerConnectionFactoryInterface::Options options;
            options.network_ignore_mask &= ~webrtc::ADAPTER_TYPE_LOOPBACK;
            factory->SetOptions(options);
        }

        void TearDown() override {
            for (const auto& peer : peers) peer->close();
            peers.clear();
            factory = nullptr;
            signaling.reset();
            network.reset();
            webrtc::CleanupSSL();
        }

        std::shared_ptr<detail::PeerConnectionCore> make_peer() {
            detail::PeerConnectionCore::Callbacks callbacks;
            callbacks.on_local_description = [&](std::string sdp, std::uint32_t) { descriptions.push(std::move(sdp)); };
            callbacks.on_description_applied = [&](std::uint32_t) { ++applied; };
            callbacks.on_error = [&](std::string message) { errors.push(std::move(message)); };
            callbacks.on_description_failed = [&](std::uint32_t, std::string message) {
                errors.push(std::move(message));
            };
            auto peer = std::make_shared<detail::PeerConnectionCore>("ICE test", std::move(callbacks));
            EXPECT_TRUE(peer->open(*factory, signaling.get(), {}));
            peers.push_back(peer);
            return peer;
        }

        std::vector<int> remote_components(const std::shared_ptr<detail::PeerConnectionCore>& peer) {
            return signaling->BlockingCall([&] {
                std::vector<int> result;
                const auto* remote = peer->current_pc()->remote_description();
                if (remote) {
                    for (size_t section = 0; section < remote->number_of_mediasections(); ++section)
                        for (const auto& candidate : remote->candidates(section)->candidates())
                            result.push_back(candidate->candidate().component());
                }
                return result;
            });
        }

#ifdef _WIN32
        // The standalone test has no Qt application to initialize Winsock.
        webrtc::WinsockInitializer winsock;
#endif
        std::unique_ptr<webrtc::Thread> network, signaling;
        webrtc::scoped_refptr<webrtc::PeerConnectionFactoryInterface> factory;
        std::vector<std::shared_ptr<detail::PeerConnectionCore>> peers;
        test_util::EventCollector<std::string> descriptions, errors;
        std::atomic<unsigned> applied{0};
    };

    TEST_F(PeerConnectionIce, RtcpMuxDiscardsOnlyRtcpCandidatesFromOffersAnswersAndTrickle) {
        const auto offerer = make_peer();
        const auto answerer = make_peer();
        ASSERT_TRUE(offerer->current_pc()->AddTransceiver(webrtc::MediaType::AUDIO).ok());
        offerer->negotiate(1);
        ASSERT_TRUE(descriptions.wait_for_count(1));
        const auto with_candidates = [](const std::string& native_sdp) {
            std::istringstream lines(native_sdp);
            std::string sdp;
            for (std::string line; std::getline(lines, line);)
                if (!line.starts_with("a=candidate:"))
                    sdp += line + '\n';
            // Equal RTP/RTCP addresses also prove removal keeps the RTP component.
            sdp += "a=candidate:1 1 udp 2122260223 192.0.2.1 5000 typ host\r\n"
                   "a=candidate:2 2 udp 2122260222 192.0.2.1 5000 typ host\r\n"
                   "a=candidate:3 1 tcp 2122260223 192.0.2.1 5001 typ host tcptype passive\r\n"
                   "a=candidate:4 2 tcp 2122260222 192.0.2.1 5001 typ host tcptype passive\r\n";
            return sdp;
        };
        const auto offer = with_candidates(descriptions.snapshot().front());
        answerer->apply_offer(offer);
        ASSERT_TRUE(test_util::wait_until([&] { return applied == 1; }));
        EXPECT_EQ(remote_components(answerer), (std::vector<int>{1, 1}));
        answerer->negotiate(1);
        ASSERT_TRUE(descriptions.wait_for_count(2));
        offerer->apply_answer(with_candidates(descriptions.snapshot().back()));
        ASSERT_TRUE(test_util::wait_until([&] { return applied == 2; }));
        EXPECT_EQ(remote_components(offerer), (std::vector<int>{1, 1}));

        const auto mid = signaling->BlockingCall(
            [&] { return answerer->current_pc()->remote_description()->candidates(0)->at(0)->sdp_mid(); });
        for (const auto candidate : {
                 "candidate:5 1 udp 2122260223 192.0.2.1 5002 typ host",
                 "candidate:6 2 udp 2122260222 192.0.2.1 5002 typ host",
                 "candidate:7 1 tcp 2122260223 192.0.2.1 5003 typ host tcptype passive",
                 "candidate:8 2 tcp 2122260222 192.0.2.1 5003 typ host tcptype passive",
             })
            answerer->add_remote_candidate(candidate, mid);
        answerer->add_remote_candidate("candidate:9 2 udp 2122260222 192.0.2.1 5004 typ host", "", 0);
        answerer->add_remote_candidate("candidate:13 2 udp 2122260222 192.0.2.1 5010 typ host", mid, 99);
        EXPECT_EQ(remote_components(answerer), (std::vector<int>{1, 1, 1, 1}));
        EXPECT_TRUE(errors.snapshot().empty());

        answerer->add_remote_candidate("candidate:10 2 udp 2122260222 192.0.2.1 5006 typ host", "unknown", 0);
        answerer->add_remote_candidate("candidate:11 2 udp 2122260222 192.0.2.1 5008 typ host", "", 99);
        answerer->add_remote_candidate("candidate:12 2 udp", mid);
        ASSERT_TRUE(errors.wait_for_count(3));
        const auto failures = errors.snapshot();
        EXPECT_EQ(std::ranges::count_if(
                      failures,
                      [](const auto& message) { return message.starts_with("adding ICE test ICE candidate failed"); }),
                  2);
        EXPECT_EQ(std::ranges::count_if(
                      failures,
                      [](const auto& message) { return message.starts_with("invalid ICE test ICE candidate"); }),
                  1);

        auto non_mux_offer = offer;
        const auto mux = non_mux_offer.find("a=rtcp-mux\r\n");
        ASSERT_NE(mux, std::string::npos);
        non_mux_offer.erase(mux, std::string_view("a=rtcp-mux\r\n").size());
        make_peer()->apply_offer(non_mux_offer);
        ASSERT_TRUE(errors.wait_for_count(4));
        EXPECT_TRUE(errors.snapshot().back().starts_with("setting ICE test remote description failed"));
    }

    TEST_F(PeerConnectionIce, DescriptionFailureCarriesLocalSerialIdForSyncAndAsyncErrors) {
        const auto offerer = make_peer();
        ASSERT_TRUE(offerer->current_pc()->AddTransceiver(webrtc::MediaType::AUDIO).ok());
        offerer->negotiate(1);
        ASSERT_TRUE(descriptions.wait_for_count(1));
        const std::string valid_offer_sdp = descriptions.snapshot().front();

        struct FailureState {
            std::mutex mutex;
            std::vector<std::pair<std::uint32_t, std::string>> failures;
        };
        auto state = std::make_shared<FailureState>();
        detail::PeerConnectionCore::Callbacks callbacks;
        callbacks.on_description_failed = [state](std::uint32_t id, std::string message) {
            std::scoped_lock lock(state->mutex);
            state->failures.emplace_back(id, std::move(message));
        };
        auto peer = std::make_shared<detail::PeerConnectionCore>("serial failure test", std::move(callbacks));
        ASSERT_TRUE(peer->open(*factory, signaling.get(), {}));
        peers.push_back(peer);

        // 1. Parse error path carries local serial 42.
        peer->apply_offer("invalid-sdp", 42);
        // 2. Async WebRTC SetRemoteDescription error (applying an answer in stable state) carries local serial 99.
        std::string wrong_state_answer = valid_offer_sdp;
        for (size_t pos = 0; (pos = wrong_state_answer.find("a=setup:actpass", pos)) != std::string::npos;) {
            wrong_state_answer.replace(pos, std::string_view("a=setup:actpass").size(), "a=setup:active");
        }
        peer->apply_answer(wrong_state_answer, 99);

        ASSERT_TRUE(test_util::wait_until([&] {
            std::scoped_lock lock(state->mutex);
            return state->failures.size() == 2;
        }));
        std::scoped_lock lock(state->mutex);
        EXPECT_EQ(state->failures[0].first, 42u);
        EXPECT_FALSE(state->failures[0].second.empty());
        EXPECT_EQ(state->failures[1].first, 99u);
        EXPECT_FALSE(state->failures[1].second.empty());
    }

    TEST(PeerConnectionCoreCallbacks, TracksTheSelectedUdpFamilyAndClearsItOnRelayOrTcp) {
        using Route = detail::PeerConnectionCore::DirectUdp;
        detail::PeerConnectionCore peer("handoff route", {});
        EXPECT_EQ(peer.direct_udp(), Route::None);
        webrtc::CandidatePairChangeEvent event{};
        auto& local = event.selected_candidate_pair.local;
        local.set_type(webrtc::IceCandidateType::kHost);
        local.set_protocol("udp");
        local.set_address(webrtc::SocketAddress("127.0.0.1", 5001));
        peer.OnIceSelectedCandidatePairChanged(event);
        EXPECT_EQ(peer.direct_udp(), Route::IPv4);
        local.set_address(webrtc::SocketAddress("::1", 5001));
        peer.OnIceSelectedCandidatePairChanged(event);
        EXPECT_EQ(peer.direct_udp(), Route::IPv6);
        local.set_type(webrtc::IceCandidateType::kRelay);
        peer.OnIceSelectedCandidatePairChanged(event);
        EXPECT_EQ(peer.direct_udp(), Route::None);
        local.set_type(webrtc::IceCandidateType::kHost);
        local.set_protocol("tcp");
        peer.OnIceSelectedCandidatePairChanged(event);
        EXPECT_EQ(peer.direct_udp(), Route::None);
    }

    TEST(PeerConnectionCoreCallbacks, ForwardsIceConnectionStateChanges) {
        std::vector<webrtc::PeerConnectionInterface::IceConnectionState> observed;
        detail::PeerConnectionCore::Callbacks callbacks;
        callbacks.on_ice_state = [&](webrtc::PeerConnectionInterface::IceConnectionState state) {
            observed.push_back(state);
        };
        auto peer = std::make_shared<detail::PeerConnectionCore>("ICE state test", std::move(callbacks));

        peer->OnIceConnectionChange(webrtc::PeerConnectionInterface::kIceConnectionChecking);
        peer->OnIceConnectionChange(webrtc::PeerConnectionInterface::kIceConnectionConnected);
        peer->OnIceConnectionChange(webrtc::PeerConnectionInterface::kIceConnectionCompleted);

        EXPECT_EQ(observed,
                  (std::vector<webrtc::PeerConnectionInterface::IceConnectionState>{
                      webrtc::PeerConnectionInterface::kIceConnectionChecking,
                      webrtc::PeerConnectionInterface::kIceConnectionConnected,
                      webrtc::PeerConnectionInterface::kIceConnectionCompleted,
                  }));
    }

    TEST(LiveKitMedia, FakeSignalSubscriptionsEventsPublicationAndRefreshToken) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<bool> alice_paused{false};
        std::atomic<bool> quality{false};
        LiveKitClient::Callbacks callbacks;
        callbacks.on_stream_paused = [&](const LiveKitTrack& track, bool paused) {
            if (track.identity == "alice" && paused)
                alice_paused = true;
        };
        callbacks.on_quality = [&](const livekit::ConnectionQualityUpdate&) { quality = true; };
        LiveKitClient client(runtime, socket, std::move(callbacks));
        client.connect("ws://localhost:7880", "initial-token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        auto* join = response.mutable_join();
        join->mutable_participant()->set_sid("PA_me");
        join->set_subscriber_primary(true);
        *join->add_other_participants() = participant();
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return socket->requests().size() >= 3; }));
        auto requests = socket->requests();
        auto subscription = std::ranges::find_if(requests, [](const auto& r) { return r.has_subscription(); });
        ASSERT_NE(subscription, requests.end());
        EXPECT_EQ(subscription->subscription().track_sids_size(), 2);
        EXPECT_TRUE(std::ranges::none_of(requests, [](const auto& r) { return r.has_offer(); }));
        client.watch("alice", true);
        ASSERT_TRUE(test_util::wait_until([&] {
            auto all = socket->requests();
            return std::ranges::count_if(all, [](const auto& r) { return r.has_subscription(); }) == 2;
        }));
        const auto watching = [&](const std::string& value) {
            const auto all = socket->requests();
            return std::ranges::any_of(all, [&](const auto& r) {
                if (!r.has_update_metadata())
                    return false;
                const auto& attributes = r.update_metadata().attributes();
                const auto it = attributes.find("watching");
                return it != attributes.end() && it->second == value;
            });
        };
        ASSERT_TRUE(test_util::wait_until([&] { return watching(R"(["alice"])"); }));
        client.watch("alice", false);
        ASSERT_TRUE(test_util::wait_until([&] {
            const auto all = socket->requests();
            return std::ranges::any_of(all, [](const auto& r) {
                return r.has_subscription() && !r.subscription().subscribe();
            });
        }));
        ASSERT_TRUE(test_util::wait_until([&] {
            const auto all = socket->requests();
            for (auto it = all.rbegin(); it != all.rend(); ++it) {
                if (!it->has_update_metadata())
                    continue;
                const auto value = it->update_metadata().attributes().find("watching");
                if (value != it->update_metadata().attributes().end())
                    return value->second == "[]";
            }
            return false;
        }));
        client.watch("alice", true);
        response.Clear();
        auto* state = response.mutable_stream_state_update()->add_stream_states();
        state->set_participant_sid("PA_alice");
        state->set_track_sid("TR_3");
        state->set_state(livekit::PAUSED);
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return alice_paused.load(); }));
        client.publish_microphone();
        ASSERT_TRUE(test_util::wait_until([&] {
            auto all = socket->requests();
            return std::ranges::any_of(all, [](const auto& r) { return r.has_add_track(); });
        }));
        requests = socket->requests();
        const auto add = std::ranges::find_if(requests, [](const auto& r) { return r.has_add_track(); })->add_track();
        EXPECT_TRUE(std::ranges::none_of(requests, [](const auto& r) { return r.has_offer(); }));
        response.Clear();
        response.mutable_track_published()->set_cid(add.cid());
        response.mutable_track_published()->mutable_track()->set_sid("TR_mic");
        response.mutable_track_published()->mutable_track()->set_source(livekit::MICROPHONE);
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] {
            auto all = socket->requests();
            return std::ranges::any_of(all, [](const auto& r) { return r.has_offer(); });
        }));
        client.set_voice_mode(handlers::VoiceMode::Muted);
        ASSERT_TRUE(test_util::wait_until([&] {
            auto all = socket->requests();
            return std::ranges::any_of(all, [](const auto& r) {
                return r.has_mute() && r.mute().sid() == "TR_mic" && r.mute().muted();
            });
        }));
        response.Clear();
        response.set_refresh_token("refreshed-token");
        socket->receive(response);
        response.Clear();
        response.mutable_connection_quality()->add_updates()->set_participant_sid("PA_alice");
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return quality.load(); }));
        client.resume();
        ASSERT_TRUE(socket->wait_open(2));
        {
            std::scoped_lock lock(socket->mutex);
            EXPECT_EQ(socket->tokens.back(), "refreshed-token");
            EXPECT_NE(socket->urls.back().find("reconnect=1"), std::string::npos);
        }
    }
    TEST(LiveKitMedia, FastPublishAndPublisherPrimaryNegotiateBeforePublications) {
        for (const bool subscriber_primary : {false, true}) {
            auto config = test_util::headless_audio_runtime();
            config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
            WebRtcRuntime runtime(config);
            auto socket = std::make_shared<Socket>();
            LiveKitClient client(runtime, socket, {});
            client.connect("ws://localhost:7880", "token");
            ASSERT_TRUE(socket->wait_open(1));
            livekit::SignalResponse response;
            response.mutable_join()->mutable_participant()->set_sid("PA_me");
            response.mutable_join()->set_subscriber_primary(subscriber_primary);
            response.mutable_join()->set_fast_publish(subscriber_primary);
            socket->receive(response);
            ASSERT_TRUE(test_util::wait_until([&] {
                const auto all = socket->requests();
                return std::ranges::any_of(all, [](const auto& r) { return r.has_offer(); });
            }));
            EXPECT_TRUE(runtime.sessions_open());
            auto completed = std::make_shared<std::promise<void>>();
            auto future = completed->get_future();
            client.get_stats([completed](auto) { completed->set_value(); });
            client.disconnect();
            EXPECT_EQ(future.wait_for(5s), std::future_status::ready);
            ASSERT_TRUE(test_util::wait_until([&] { return !runtime.sessions_open(); }));
        }
    }

    TEST(LiveKitMedia, TracksFactoryAcceptsBundledOpusWithDifferentStereoParameters) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        LiveKitClient publisher(runtime, socket, {});
        publisher.publish_microphone();
        publisher.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_publisher");
        response.mutable_join()->set_subscriber_primary(true);
        socket->receive(response);
        livekit::AddTrackRequest publication;
        ASSERT_TRUE(test_util::wait_until([&] {
            for (const auto& request : socket->requests()) {
                if (request.has_add_track()) {
                    publication = request.add_track();
                    return true;
                }
            }
            return false;
        }));
        response.Clear();
        response.mutable_track_published()->set_cid(publication.cid());
        response.mutable_track_published()->mutable_track()->set_sid("TR_microphone");
        response.mutable_track_published()->mutable_track()->set_source(livekit::MICROPHONE);
        socket->receive(response);
        std::string offer;
        ASSERT_TRUE(test_util::wait_until([&] {
            for (const auto& request : socket->requests()) {
                if (request.has_offer()) {
                    offer = request.offer().sdp();
                    return true;
                }
            }
            return false;
        }));

        // Reuse native ICE, DTLS and codec attributes for a second bundled audio
        // section, with its own MID and without duplicate track IDs or SSRCs.
        const auto audio_start = offer.find("m=audio ");
        ASSERT_NE(audio_start, std::string::npos);
        const auto audio_end = offer.find("\r\nm=", audio_start);
        std::istringstream audio_lines(
            offer.substr(audio_start, audio_end == std::string::npos ? audio_end : audio_end + 2 - audio_start));
        std::string duplicate;
        for (std::string line; std::getline(audio_lines, line);) {
            if (!line.starts_with("a=ssrc") && !line.starts_with("a=msid:"))
                duplicate += line + '\n';
        }
        const auto mid_start = duplicate.find("a=mid:");
        ASSERT_NE(mid_start, std::string::npos);
        const auto mid_end = duplicate.find("\r\n", mid_start);
        ASSERT_NE(mid_end, std::string::npos);
        duplicate.replace(mid_start + 6, mid_end - mid_start - 6, "screen-audio");
        ASSERT_NE(duplicate.find("a=rtpmap:111 opus/48000/2"), std::string::npos);
        const auto bundle_start = offer.find("a=group:BUNDLE ");
        ASSERT_NE(bundle_start, std::string::npos);
        const auto bundle_end = offer.find("\r\n", bundle_start);
        ASSERT_NE(bundle_end, std::string::npos);
        offer.insert(bundle_end, " screen-audio");
        const auto duplicate_start = offer.size();
        offer += duplicate;

        for (const bool mixed_stereo : {false, true}) {
            SCOPED_TRACE(mixed_stereo);
            auto incoming = offer;
            if (mixed_stereo) {
                const auto stereo = incoming.find(";stereo=1", duplicate_start);
                ASSERT_NE(stereo, std::string::npos);
                incoming.erase(stereo, std::string_view(";stereo=1").size());
            }
            auto answer_socket = std::make_shared<Socket>();
            std::atomic<unsigned> failures{0};
            LiveKitClient::Callbacks callbacks;
            callbacks.on_leave = [&](const livekit::LeaveRequest&) { ++failures; };
            callbacks.on_error = [&](const std::string& message) {
                ADD_FAILURE() << message;
                ++failures;
            };
            LiveKitClient answerer(runtime, answer_socket, std::move(callbacks), LiveKitClient::Mode::PreviewOnly);
            answerer.connect("ws://localhost:7880", "answer-token");
            ASSERT_TRUE(answer_socket->wait_open(1));
            response.Clear();
            response.mutable_join()->mutable_participant()->set_sid("PA_answerer");
            response.mutable_join()->set_subscriber_primary(true);
            answer_socket->receive(response);
            response.Clear();
            response.mutable_offer()->set_type("offer");
            response.mutable_offer()->set_sdp(std::move(incoming));
            answer_socket->receive(response);
            const auto answered = [&] {
                return std::ranges::any_of(answer_socket->requests(),
                                           [](const auto& request) { return request.has_answer(); });
            };
            ASSERT_TRUE(test_util::wait_until([&] { return answered() || failures.load() > 0; }));
            EXPECT_EQ(failures.load(), 0U);
            EXPECT_TRUE(answered());
        }
    }

    TEST(LiveKitMedia, ResumeWithoutARoomRequestsAFullRejoin) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<int> rejoins{0};
        LiveKitClient::Callbacks callbacks;
        callbacks.on_leave = [&](const livekit::LeaveRequest& leave) {
            EXPECT_EQ(leave.reason(), livekit::STATE_MISMATCH);
            EXPECT_EQ(leave.action(), livekit::LeaveRequest::RECONNECT);
            ++rejoins;
        };
        LiveKitClient client(runtime, socket, std::move(callbacks));
        client.resume();
        ASSERT_TRUE(test_util::wait_until([&] { return rejoins == 1; }));
    }

    TEST(LiveKitMedia, OnlyTheCurrentPublisherAnswerIsAppliedAndItsFailureRequestsARejoin) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::mutex mutex;
        std::vector<livekit::LeaveRequest> leaves;
        LiveKitClient::Callbacks callbacks;
        callbacks.on_leave = [&](const livekit::LeaveRequest& leave) {
            std::scoped_lock lock(mutex);
            leaves.push_back(leave);
        };
        LiveKitClient client(runtime, socket, std::move(callbacks));
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_me");
        response.mutable_join()->set_subscriber_primary(false);
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until(
            [&] { return std::ranges::any_of(socket->requests(), [](const auto& r) { return r.has_offer(); }); }));
        const auto requests = socket->requests();
        const auto offer = std::ranges::find_if(requests, [](const auto& r) { return r.has_offer(); })->offer();
        const auto left = [&] {
            std::scoped_lock lock(mutex);
            return leaves.size();
        };
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp("not an answer");
        response.mutable_answer()->set_id(offer.id() + 5);
        socket->receive(response);
        EXPECT_FALSE(test_util::wait_until([&] { return left() > 0; }, 500ms));
        response.mutable_answer()->set_id(offer.id());
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return left() == 1; }));
        std::scoped_lock lock(mutex);
        EXPECT_EQ(leaves.front().action(), livekit::LeaveRequest::RECONNECT);
        EXPECT_EQ(leaves.front().reason(), livekit::STATE_MISMATCH);
    }

    TEST(LiveKitMedia, ResumeReissuesAPublicationWhoseAcknowledgementWasLost) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<unsigned> closed{0};
        LiveKitClient::Callbacks callbacks;
        callbacks.on_closed = [&](std::optional<int>) { ++closed; };
        LiveKitClient client(runtime, socket, std::move(callbacks));
        client.publish_microphone();
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_me");
        response.mutable_join()->set_subscriber_primary(true);
        socket->receive(response);
        const auto added = [&] {
            std::vector<std::string> cids;
            for (const auto& request : socket->requests())
                if (request.has_add_track())
                    cids.push_back(request.add_track().cid());
            return cids;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return added().size() == 1; }));
        SignalingSocket::Handlers handlers;
        {
            std::scoped_lock lock(socket->mutex);
            handlers = socket->current;
        }
        handlers.on_closed();
        ASSERT_TRUE(test_util::wait_until([&] { return closed.load() == 1; }));
        client.resume();
        ASSERT_TRUE(socket->wait_open(2));
        response.Clear();
        response.mutable_reconnect();
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return added().size() == 2; }));
        const auto cids = added();
        EXPECT_NE(cids[0], cids[1]);
        response.Clear();
        response.mutable_track_published()->set_cid(cids[1]);
        response.mutable_track_published()->mutable_track()->set_sid("TR_mic");
        response.mutable_track_published()->mutable_track()->set_source(livekit::MICROPHONE);
        socket->receive(response);
        const auto offers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& request : socket->requests())
                if (request.has_offer())
                    result.push_back(request.offer());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 1; }));
        const auto restart = offers().front();
        std::string answer = restart.sdp();
        const auto setup = answer.find("a=setup:actpass");
        ASSERT_NE(setup, std::string::npos);
        answer.replace(setup, std::string_view("a=setup:actpass").size(), "a=setup:active");
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(std::move(answer));
        response.mutable_answer()->set_id(restart.id());
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] {
            return std::ranges::any_of(offers(), [](const auto& offer) {
                return offer.sdp().find("m=audio") != std::string::npos;
            });
        }));
    }

    TEST(LiveKitMedia, RefusedScreenPublicationIsReportedAndCanBeRequestedAgain) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::mutex mutex;
        std::vector<livekit::TrackSource> failed;
        LiveKitClient::Callbacks callbacks;
        callbacks.on_publish_failed = [&](livekit::TrackSource source) {
            std::scoped_lock lock(mutex);
            failed.push_back(source);
        };
        LiveKitClient client(runtime, socket, std::move(callbacks));
        ScreenCapture capture(runtime, {});
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));
        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_me");
        response.mutable_join()->set_subscriber_primary(true);
        socket->receive(response);
        const std::vector<uint8_t> frame(64 * 36 * 4);
        (void) capture.submit_bgra_frame(frame, 64, 36, 64 * 4, 1'000'000);
        client.publish_screen(capture, VideoCodec::Av1);
        const auto added = [&] {
            std::vector<livekit::AddTrackRequest> result;
            for (const auto& request : socket->requests())
                if (request.has_add_track())
                    result.push_back(request.add_track());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return added().size() == 1; }));
        response.Clear();
        response.mutable_request_response()->set_reason(livekit::RequestResponse::NOT_ALLOWED);
        *response.mutable_request_response()->mutable_add_track() = added().front();
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] {
            std::scoped_lock lock(mutex);
            return failed.size() == 1;
        }));
        {
            std::scoped_lock lock(mutex);
            EXPECT_EQ(failed.front(), livekit::SCREEN_SHARE);
        }
        client.publish_screen(capture, VideoCodec::Av1);
        ASSERT_TRUE(test_util::wait_until([&] { return added().size() == 2; }));
        EXPECT_NE(added()[0].cid(), added()[1].cid());
    }
    TEST(LiveKitLayers, FixedScreenRespondsOnlyToFreshMicrophoneFeedback) {
        detail::ScreenVoiceProtection protection;
        LiveKitPort::Stats stats;
        stats.published = {{"0", livekit::SCREEN_SHARE_AUDIO},
                           {"1", livekit::MICROPHONE},
                           {"2", livekit::SCREEN_SHARE}};
        stats.publisher.outbound.resize(3);
        for (auto& stream : stats.publisher.outbound) {
            stream.remote_report_time = 0s;
            stream.remote_fraction_lost = 0.6;
        }
        stats.publisher.outbound[0].mid = "0";
        auto& mic = stats.publisher.outbound[1];
        mic.mid = "1";
        mic.id = "voice";
        stats.publisher.outbound[2].mid = "2";
        stats.publisher.outbound[2].media = OutboundVideo{};
        stats.subscriber.inbound.emplace_back().packets_lost = 2000;
        const auto sample = [&](double loss, double delay_ms = 0.0) {
            for (auto& stream : stats.publisher.outbound) {
                stream.packets_sent += 100;
                *stream.remote_report_time += 2s;
            }
            mic.remote_fraction_lost = loss;
            mic.total_packet_send_delay_seconds += 100 * delay_ms / 1000;
            protection.update(stats, 4'500'000);
            return protection.active();
        };
        EXPECT_FALSE(sample(0.0));
        EXPECT_FALSE(sample(0.02));
        mic.remote_fraction_lost = 0.5;
        protection.update(stats, 4'500'000);
        EXPECT_FALSE(protection.active());
        EXPECT_TRUE(sample(0.05));
        for (int i = 0; i < 10; ++i) protection.update(stats, 4'500'000);
        EXPECT_TRUE(protection.active());
        stats.publisher.candidate_pair.available_outgoing_bitrate_bps = 3'000'000;
        for (int i = 0; i < 6; ++i) EXPECT_TRUE(sample(0.0));
        stats.publisher.candidate_pair.available_outgoing_bitrate_bps = 5'000'000;
        EXPECT_TRUE(sample(0.0));
        EXPECT_TRUE(sample(0.0));
        EXPECT_TRUE(sample(0.02));
        for (int i = 0; i < 3; ++i) EXPECT_TRUE(sample(0.0));
        EXPECT_FALSE(sample(0.0));
        EXPECT_TRUE(sample(0.0, 65));
        *mic.remote_report_time += 10s;
        EXPECT_TRUE(sample(0.0));
        mic.packets_sent = 0;
        mic.total_packet_send_delay_seconds = 0;
        EXPECT_TRUE(sample(0.0));
        for (int i = 0; i < 3; ++i) EXPECT_TRUE(sample(0.0));
        EXPECT_FALSE(sample(0.0));
    }

    TEST(LiveKitLayers, FirstMicrophoneReportCanProtectVoiceButSilenceCannotRestoreTheFloor) {
        LiveKitPort::Stats stats;
        stats.published["1"] = livekit::MICROPHONE;
        auto& mic = stats.publisher.outbound.emplace_back();
        mic.mid = "1";
        mic.packets_sent = 100;
        mic.remote_fraction_lost = 0.1;
        detail::ScreenVoiceProtection protection;
        protection.update(stats, 4'500'000);
        EXPECT_FALSE(protection.active());
        mic.remote_report_time = 1s;
        protection.update(stats, 4'500'000);
        EXPECT_TRUE(protection.active());
        mic.remote_fraction_lost = 0.0;
        for (int i = 0; i < 6; ++i) {
            *mic.remote_report_time += 2s;
            protection.update(stats, 4'500'000);
            EXPECT_TRUE(protection.active());
        }
        for (int i = 0; i < 4; ++i) {
            *mic.remote_report_time += 2s;
            mic.packets_sent += 100;
            protection.update(stats, 4'500'000);
        }
        EXPECT_FALSE(protection.active());
    }

    LiveKitPort::Stats dual_screen_stats() {
        LiveKitPort::Stats stats;
        for (const auto* mid : {"av1", "h264"}) {
            stats.published[mid] = livekit::SCREEN_SHARE;
            auto& stream = stats.publisher.outbound.emplace_back();
            stream.mid = stream.id = mid;
            stream.media = OutboundVideo{};
            stream.max_bitrate_bps = 16'000'000;
            stream.packets_sent = 3000;
            stream.remote_report_time = 1s;
            stream.remote_fraction_lost = 0.0;
            stream.remote_packets_lost = 0;
        }
        return stats;
    }

    TEST(LiveKitLayers, DualScreenLossRequiresFreshReportsAndBothSendersToRecover) {
        auto stats = dual_screen_stats();
        detail::DualScreenProtection protection;
        auto& streams = stats.publisher.outbound;
        const auto sample = [&](double loss, bool send_backup = true) {
            for (auto& stream : streams) {
                if (send_backup || stream.mid != "h264")
                    stream.packets_sent += 3000;
                *stream.remote_report_time += 2s;
                stream.remote_fraction_lost = stream.mid == "av1" ? loss : 0.0;
            }
            protection.update(stats, 32'000'000);
            return protection.active();
        };
        EXPECT_FALSE(sample(0.03));
        protection.update(stats, 32'000'000);
        EXPECT_FALSE(protection.active());
        std::ranges::reverse(streams);
        EXPECT_TRUE(sample(0.03));
        protection.update({}, 32'000'000);
        EXPECT_TRUE(protection.active());
        stats.publisher.candidate_pair.available_outgoing_bitrate_bps = 29'000'000;
        for (int i = 0; i < 7; ++i) EXPECT_TRUE(sample(0.0));
        stats.publisher.candidate_pair.available_outgoing_bitrate_bps = 36'000'000;
        for (int i = 0; i < 5; ++i) EXPECT_TRUE(sample(0.0));
        EXPECT_TRUE(sample(0.0, false));
        for (int i = 0; i < 5; ++i) EXPECT_TRUE(sample(0.005));
        EXPECT_FALSE(sample(0.005));
        EXPECT_TRUE(sample(0.06));
        protection = {};
        streams.front().max_bitrate_bps.reset();
        EXPECT_FALSE(sample(0.10));
        streams.front().max_bitrate_bps = 16'000'000;
        stats.published["h264"] = livekit::CAMERA;
        EXPECT_FALSE(sample(0.10));
    }

    TEST(LiveKitLayers, DualScreenDetectsSkippedLossAndResetsAcrossPublications) {
        auto stats = dual_screen_stats();
        auto& backup = stats.publisher.outbound.back();
        detail::DualScreenProtection protection;
        protection.update(stats, 32'000'000);
        for (auto& stream : stats.publisher.outbound) {
            stream.packets_sent += 3000;
            *stream.remote_report_time += 2s;
        }
        backup.remote_packets_lost = 240;
        protection.update(stats, 32'000'000);
        EXPECT_TRUE(protection.active());
        backup.id = "new backup";
        backup.packets_sent = 10;
        backup.remote_packets_lost = 0;
        protection.update(stats, 32'000'000);
        EXPECT_FALSE(protection.active());
        backup.remote_report_time.reset();
        backup.remote_fraction_lost = 0.9;
        protection.update(stats, 32'000'000);
        EXPECT_FALSE(protection.active());
        backup.remote_report_time = 30s;
        protection.update(stats, 32'000'000);
        EXPECT_FALSE(protection.active());
        stats.publisher.outbound.front().remote_report_time = 30s;
        protection.update(stats, 32'000'000);
        EXPECT_FALSE(protection.active()); // New report timestamps alone do not mean packets were sent.
        for (auto& stream : stats.publisher.outbound) {
            stream.packets_sent += 3000;
            *stream.remote_report_time += 2s;
        }
        protection.update(stats, 32'000'000);
        EXPECT_TRUE(protection.active());
    }

    TEST(LiveKitLayers, DualScreenSevereLossOnFirstReportButNotStaleOrReplayedReports) {
        auto stats = dual_screen_stats();
        detail::DualScreenProtection protection;
        auto& first = stats.publisher.outbound.front();
        auto& second = stats.publisher.outbound.back();
        first.remote_fraction_lost = 16.0 / 256;
        first.remote_report_time = 31s;
        protection.update(stats, 32'000'000);
        EXPECT_FALSE(protection.active());
        second.remote_report_time = 31s;
        protection.update(stats, 32'000'000);
        EXPECT_TRUE(protection.active());
        first.remote_fraction_lost = 0.0;
        for (int i = 0; i < 8; ++i) {
            first.packets_sent += 3000;
            *first.remote_report_time += 2s;
            protection.update(stats, 32'000'000);
        }
        EXPECT_TRUE(protection.active());
    }

    TEST(LiveKitLayers, OneStaleScreenReportInterruptsRecovery) {
        auto stats = dual_screen_stats();
        detail::DualScreenProtection protection;
        auto& first = stats.publisher.outbound.front();
        auto& second = stats.publisher.outbound.back();
        const auto sample = [&](int seconds, double loss, bool fresh) {
            first.remote_report_time = std::chrono::seconds(seconds);
            first.packets_sent += 3000;
            first.remote_fraction_lost = loss;
            if (fresh) {
                second.remote_report_time = first.remote_report_time;
                second.packets_sent += 3000;
            }
            protection.update(stats, 32'000'000);
            return protection.active();
        };
        EXPECT_TRUE(sample(2, 0.06, true));
        for (int t = 4; t <= 12; t += 2) EXPECT_TRUE(sample(t, 0.0, true));
        EXPECT_TRUE(sample(14, 0.06, false));
        for (int t = 16; t <= 24; t += 2) EXPECT_TRUE(sample(t, 0.0, true));
        EXPECT_FALSE(sample(26, 0.0, true));
    }

    struct ScreenRecoveryTraffic {
        LiveKitPort::Stats stats = dual_screen_stats();
        detail::ScreenBitrateRecovery recovery;
        int screen_bps = 9'709'835 + 16'183'059;
        int budget_bps = screen_bps + 64'000;

        ScreenRecoveryTraffic() {
            stats.collected_at = utils::MetricsClock::time_point{};
            stats.publisher.candidate_pair.available_outgoing_bitrate_bps = 3'500'000;
            stats.publisher.candidate_pair.current_round_trip_time_seconds = 0.03;
            auto& senders = stats.publisher.outbound;
            senders[0].max_bitrate_bps = 9'709'835;
            senders[1].max_bitrate_bps = 16'183'059;
            auto& mic = senders.emplace_back();
            mic.id = mic.mid = "mic";
            stats.published[mic.mid] = livekit::MICROPHONE;
            for (auto& sender : senders) {
                sender.bytes_sent_available = sender.retransmitted_packets_sent_available = true;
                sender.remote_report_time = 1s;
                sender.remote_fraction_lost = 0.0;
                sender.remote_packets_lost = 0;
            }
        }

        bool sample(int payload_bps = 3'150'000) {
            *stats.collected_at += 2s;
            for (auto& sender : stats.publisher.outbound) {
                *sender.remote_report_time += 2s;
                const auto bytes =
                    sender.is_video() ? int64_t(payload_bps) * *sender.max_bitrate_bps / screen_bps / 4 : 16'000;
                sender.bytes_sent += bytes;
                sender.packets_sent += bytes / (sender.is_video() ? 1100 : 160);
            }
            return recovery.update(stats, screen_bps, budget_bps, true);
        }

        void first_step() {
            for (int i = 0; i < 2; ++i) {
                EXPECT_FALSE(sample());
                EXPECT_EQ(recovery.minimum_bps(), 0);
            }
            EXPECT_FALSE(sample());
            EXPECT_EQ(recovery.minimum_bps(), 4'375'000);
        }
    };

    TEST(LiveKitLayers, StaticScreenCanRecoverOnProvenTrafficWhileEstimateStaysLow) {
        ScreenRecoveryTraffic path;
        path.first_step();
        int steps = 1;
        for (int i = 0; i < 12; ++i) {
            const int before = path.recovery.minimum_bps();
            ASSERT_GT(before, 0);
            ASSERT_LT(before, path.budget_bps);
            if (path.sample(before * 9 / 10)) {
                EXPECT_EQ(steps, 10);
                EXPECT_EQ(i, 11);
                EXPECT_GT(before, 24'000'000);
                return;
            }
            const auto next = path.recovery.minimum_bps();
            EXPECT_LE(next - before, std::min(before / 4, 3'000'000));
            if (next > before)
                ++steps;
        }
        FAIL() << "Fresh reports and increasing delivery never restored the nominal screen budget";
    }

    TEST(LiveKitLayers, HigherTransportEstimateAloneCannotConfirmAScreenStep) {
        ScreenRecoveryTraffic path;
        auto& streams = path.stats.publisher.outbound;
        streams[0].max_bitrate_bps = 10'800'000;
        streams[1].max_bitrate_bps = 18'000'000;
        path.screen_bps = 28'800'000;
        path.budget_bps = 32'064'000;
        auto& estimate = path.stats.publisher.candidate_pair.available_outgoing_bitrate_bps;
        estimate = 25'500'000;
        for (int i = 0; i < 3; ++i) EXPECT_FALSE(path.sample(26'000'000));
        ASSERT_EQ(path.recovery.minimum_bps(), 28'500'000);
        estimate = path.recovery.minimum_bps();
        for (int i = 0; i < 2; ++i) EXPECT_FALSE(path.sample(26'000'000));
        EXPECT_EQ(path.recovery.minimum_bps(), 0);
        for (int i = 0; i < 60; ++i) EXPECT_FALSE(path.sample(26'000'000));
    }

    TEST(LiveKitLayers, LateEncoderGrowthCanConfirmNextStepOnlyOnFreshFeedback) {
        ScreenRecoveryTraffic path;
        path.first_step();
        *path.stats.collected_at += 80ms;
        EXPECT_FALSE(path.sample());
        EXPECT_EQ(path.recovery.minimum_bps(), 4'375'000);
        *path.stats.collected_at += 80ms;
        EXPECT_FALSE(path.sample(3'937'500));
        EXPECT_EQ(path.recovery.minimum_bps(), 5'468'750);
        EXPECT_FALSE(path.sample(3'937'500));
        EXPECT_FALSE(path.sample(3'937'500));
        EXPECT_EQ(path.recovery.minimum_bps(), 0);
    }

    TEST(LiveKitLayers, OneFreshReportAfterAGapCannotStartScreenRecovery) {
        ScreenRecoveryTraffic path;
        EXPECT_FALSE(path.sample());
        *path.stats.publisher.outbound.front().remote_report_time -= 2s;
        EXPECT_FALSE(path.sample());
        EXPECT_FALSE(path.sample());
        EXPECT_EQ(path.recovery.minimum_bps(), 0);
        EXPECT_FALSE(path.sample());
        EXPECT_EQ(path.recovery.minimum_bps(), 4'375'000);
    }

    TEST(LiveKitLayers, MissingReportCannotExtendTheWaitForEncoderGrowth) {
        ScreenRecoveryTraffic path;
        path.first_step();
        EXPECT_FALSE(path.sample());
        ASSERT_GT(path.recovery.minimum_bps(), 0);
        *path.stats.publisher.outbound.front().remote_report_time -= 2s;
        EXPECT_FALSE(path.sample());
        EXPECT_EQ(path.recovery.minimum_bps(), 0);
    }

    TEST(LiveKitLayers, StrongAverageCannotHideADropBeforeRestoringScreenMinimums) {
        ScreenRecoveryTraffic path;
        path.first_step();
        for (int i = 0; i < 9; ++i) EXPECT_FALSE(path.sample(path.recovery.minimum_bps() * 9 / 10));
        ASSERT_GT(path.recovery.minimum_bps(), 24'000'000);
        EXPECT_FALSE(path.sample(24'500'000));
        EXPECT_FALSE(path.sample(24'500'000));
        EXPECT_FALSE(path.sample(14'100'000));
        EXPECT_EQ(path.recovery.minimum_bps(), 0);
    }

    TEST(LiveKitLayers, ScreenStepRequiresFreshFeedbackAndHealthyVoiceAndVideo) {
        const auto check = [](auto disturb) {
            ScreenRecoveryTraffic path;
            path.first_step();
            disturb(path.stats);
            EXPECT_FALSE(path.sample(3'937'500));
            EXPECT_EQ(path.recovery.minimum_bps(), 0);
            EXPECT_FALSE(path.recovery.last_step_sample());
        };
        check([](auto& s) { s.publisher.outbound.back().total_packet_send_delay_seconds += 3.0; });
        check([](auto& s) { s.publisher.outbound[0].remote_fraction_lost = 0.02; });
        check([](auto& s) { s.publisher.outbound[1].remote_packets_lost = 20; });
        check([](auto& s) { s.publisher.outbound[1].retransmitted_packets_sent += 20; });
        check([](auto& s) { s.publisher.outbound[1].bytes_sent_available = false; });
        check([](auto& s) { s.publisher.outbound[1].mid = s.publisher.outbound[0].mid; });
        check([](auto& s) { s.publisher.outbound.back().remote_report_time.reset(); });
        check([](auto& s) { s.publisher.outbound.pop_back(); });
        check([](auto& s) { s.publisher.candidate_pair.current_round_trip_time_seconds = 0.15; });
        check([](auto& s) { s.publisher.candidate_pair.available_outgoing_bitrate_bps = 2'940'000; });
        check([](auto& s) { *s.collected_at += 5s; });
    }

    TEST(LiveKitLayers, RepeatedMicrophoneReportCannotExtendOrConfirmStep) {
        ScreenRecoveryTraffic path;
        path.first_step();
        const auto last = path.recovery.last_step_sample();
        for (int i = 0; i < 3; ++i) {
            *path.stats.publisher.outbound.back().remote_report_time -= 2s;
            EXPECT_FALSE(path.sample(3'937'500));
            if (i < 2)
                EXPECT_EQ(path.recovery.last_step_sample(), last);
        }
        EXPECT_EQ(path.recovery.minimum_bps(), 0);
    }

    TEST(LiveKitLayers, DualScreenHeadroomPreservesSplitChannelLimitAndSingleSender) {
        webrtc::RtpEncodingParameters primary, backup;
        const detail::ScreenEncodings pair{&primary, &backup};
        const auto configure = [&](int a, int b) {
            primary.min_bitrate_bps = primary.max_bitrate_bps = a;
            backup.min_bitrate_bps = backup.max_bitrate_bps = b;
        };
        const auto mode = VideoBitrateMode::Static;
        configure(15'000'000, 25'000'000);
        EXPECT_TRUE(detail::limit_screen_bitrate(pair, mode));
        EXPECT_EQ(pair.reserve_headroom(), 3'200'000);
        EXPECT_EQ(primary.max_bitrate_bps, 10'800'000);
        EXPECT_EQ(backup.max_bitrate_bps, 18'000'000);
        EXPECT_FALSE(primary.min_bitrate_bps);
        EXPECT_FALSE(backup.min_bitrate_bps);
        EXPECT_EQ(pair.reserve_headroom(), 0);
        configure(15'000'000, 25'000'000);
        EXPECT_TRUE(detail::limit_screen_bitrate(pair, mode));
        EXPECT_EQ(primary.min_bitrate_bps, 12'000'000);
        EXPECT_EQ(backup.min_bitrate_bps, 20'000'000);
        configure(30'000'000, 30'000'000);
        EXPECT_TRUE(detail::limit_screen_bitrate(pair, mode));
        EXPECT_EQ(pair.reserve_headroom(), 3'200'000);
        EXPECT_EQ(primary.max_bitrate_bps, 12'600'000);
        EXPECT_EQ(backup.max_bitrate_bps, 16'200'000);
        configure(8'000'000, 8'000'000);
        EXPECT_TRUE(detail::limit_screen_bitrate(pair, mode, {.stream_max_bitrate = 8000}));
        EXPECT_EQ(pair.reserve_headroom(), 0);
        EXPECT_EQ(primary.max_bitrate_bps, 4'000'000);
        EXPECT_EQ(backup.max_bitrate_bps, 4'000'000);
        configure(6'000'000, 10'000'000);
        EXPECT_EQ(pair.reserve_headroom(), 0);
        EXPECT_FALSE(primary.min_bitrate_bps);
        EXPECT_EQ(backup.max_bitrate_bps, 10'000'000);
        configure(16'000'000, 20'000'000);
        backup.active = false;
        EXPECT_EQ(pair.reserve_headroom(), 0);
        EXPECT_EQ(primary.min_bitrate_bps, 16'000'000);
    }

    TEST(LiveKitLayers, ChannelLimitCoversBothScreenCodecs) {
        for (const int kbps : {4000, 30000}) {
            const handlers::ChannelMedia channel{.stream_max_bitrate = kbps};
            for (const auto mode : {VideoBitrateMode::Static, VideoBitrateMode::Adaptive}) {
                auto main = detail::publication_encodings(livekit::SCREEN_SHARE,
                                                          3840,
                                                          2160,
                                                          mode,
                                                          120,
                                                          VideoCodec::Av1,
                                                          channel);
                auto backup = detail::publication_encodings(livekit::SCREEN_SHARE,
                                                            3840,
                                                            2160,
                                                            mode,
                                                            120,
                                                            VideoCodec::H264,
                                                            channel);
                const detail::ScreenEncodings encodings{&main.front(), &backup.front()};
                EXPECT_TRUE(detail::limit_screen_bitrate(encodings, mode, channel));
                for (const auto* encoding : {encodings.primary, encodings.h264}) {
                    EXPECT_EQ(encoding->max_bitrate_bps, kbps * 1000 / 2);
                    EXPECT_EQ(encoding->min_bitrate_bps,
                              mode == VideoBitrateMode::Static ? encoding->max_bitrate_bps : std::nullopt);
                    EXPECT_EQ(encoding->max_framerate, 120);
                }
                EXPECT_FALSE(detail::limit_screen_bitrate(encodings, mode, channel));
            }
        }
    }

    TEST(LiveKitLayers, ScreenCodecsShareOneBudgetAndRestoreItWhenSubscribersLeave) {
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        for (const auto mode : {VideoBitrateMode::Static, VideoBitrateMode::Adaptive}) {
            SCOPED_TRACE(static_cast<int>(mode));
            for (const auto [width, height, fps, av1_budget, h264_budget] :
                 {std::tuple{3840, 2160, 120, 14'000'000, 18'000'000},
                  std::tuple{3840, 2088, 120, 14'000'000, 18'000'000},
                  std::tuple{3840, 2160, 60, 12'000'000, 20'000'000},
                  std::tuple{2560, 1440, 120, 12'000'000, 20'000'000},
                  std::tuple{2560, 1440, 60, 9'709'835, 16'183'059},
                  std::tuple{1920, 1080, 120, 10'606'601, 17'677'669}}) {
                SCOPED_TRACE(::testing::Message() << width << "x" << height << " fps=" << fps);
                auto main =
                    detail::publication_encodings(livekit::SCREEN_SHARE, width, height, mode, fps, VideoCodec::Av1);
                auto backup =
                    detail::publication_encodings(livekit::SCREEN_SHARE, width, height, mode, fps, VideoCodec::H264);
                ASSERT_EQ(main.size(), 1u);
                ASSERT_EQ(backup.size(), 1u);
                const detail::ScreenEncodings encodings{&main.front(), &backup.front()};
                const bool limited = av1_budget + h264_budget == 32'000'000;
                EXPECT_EQ(detail::limit_screen_bitrate(encodings, mode), limited);
                EXPECT_EQ(main.front().max_bitrate_bps, av1_budget);
                EXPECT_EQ(backup.front().max_bitrate_bps, h264_budget);
                EXPECT_FALSE(detail::limit_screen_bitrate(encodings, mode));
                livekit::SubscribedQualityUpdate update;
                auto* main_quality = update.add_subscribed_codecs();
                main_quality->set_codec("AV1");
                main_quality->add_qualities()->set_enabled(true);
                auto* backup_quality = update.add_subscribed_codecs();
                backup_quality->set_codec("H264");
                backup_quality->add_qualities()->set_enabled(false);
                const auto restore = [&] {
                    dynacast(update, policy, width, height, main, mode, "AV1");
                    dynacast(update, policy, width, height, backup, mode, "H264");
                    return detail::limit_screen_bitrate(encodings, mode);
                };
                EXPECT_FALSE(restore());
                EXPECT_TRUE(main.front().active);
                EXPECT_EQ(main.front().max_bitrate_bps, max_screen_bitrate_bps(width, height, fps, VideoCodec::Av1));
                EXPECT_FALSE(backup.front().active);
                EXPECT_FALSE(backup.front().max_bitrate_bps.has_value());
                EXPECT_FALSE(backup.front().min_bitrate_bps.has_value());
                main_quality->mutable_qualities(0)->set_enabled(false);
                backup_quality->mutable_qualities(0)->set_enabled(true);
                EXPECT_FALSE(restore());
                EXPECT_FALSE(main.front().active);
                EXPECT_FALSE(main.front().max_bitrate_bps.has_value());
                EXPECT_EQ(backup.front().max_bitrate_bps, max_screen_bitrate_bps(width, height, fps, VideoCodec::H264));
                main_quality->mutable_qualities(0)->set_enabled(true);
                EXPECT_EQ(restore(), limited);
                EXPECT_EQ(main.front().max_bitrate_bps, av1_budget);
                EXPECT_EQ(backup.front().max_bitrate_bps, h264_budget);
            }
        }
    }

    TEST(LiveKitLayers, AggregateScreenBudgetIsBoundedForEveryPresetAndMode) {
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        for (const auto& resolution : stream_defaults::kScreenResolutions) {
            for (const int fps : stream_defaults::kScreenFrameRates) {
                for (const auto mode : {VideoBitrateMode::Static, VideoBitrateMode::Adaptive}) {
                    SCOPED_TRACE(::testing::Message()
                                 << resolution.label << " fps=" << fps << " mode=" << static_cast<int>(mode));
                    auto main = detail::publication_encodings(livekit::SCREEN_SHARE,
                                                              resolution.width,
                                                              resolution.height,
                                                              mode,
                                                              fps,
                                                              VideoCodec::Av1);
                    auto backup = detail::publication_encodings(livekit::SCREEN_SHARE,
                                                                resolution.width,
                                                                resolution.height,
                                                                mode,
                                                                fps,
                                                                VideoCodec::H264);
                    const int main_desired = main.front().max_bitrate_bps.value_or(0);
                    const int backup_desired = backup.front().max_bitrate_bps.value_or(0);
                    const detail::ScreenEncodings encodings{&main.front(), &backup.front()};
                    const auto check = [&](VideoBitrateMode current_mode) {
                        EXPECT_LE(main.front().max_bitrate_bps.value_or(0) + backup.front().max_bitrate_bps.value_or(0),
                                  32'000'000);
                        EXPECT_LE(main.front().max_bitrate_bps.value_or(0), main_desired);
                        EXPECT_LE(backup.front().max_bitrate_bps.value_or(0), backup_desired);
                        if (main_desired + backup_desired <= 32'000'000) {
                            EXPECT_EQ(main.front().max_bitrate_bps, main_desired);
                            EXPECT_EQ(backup.front().max_bitrate_bps, backup_desired);
                        }
                        for (const auto* encoding : {encodings.primary, encodings.h264}) {
                            EXPECT_GT(encoding->max_bitrate_bps.value_or(0), 0);
                            EXPECT_EQ(encoding->max_framerate, fps);
                            EXPECT_EQ(encoding->min_bitrate_bps,
                                      current_mode == VideoBitrateMode::Static ? encoding->max_bitrate_bps
                                                                               : std::nullopt);
                        }
                    };
                    EXPECT_EQ(detail::limit_screen_bitrate(encodings, mode),
                              main_desired + backup_desired > 32'000'000);
                    check(mode);
                    EXPECT_FALSE(detail::limit_screen_bitrate(encodings, mode));
                    const auto other_mode =
                        mode == VideoBitrateMode::Static ? VideoBitrateMode::Adaptive : VideoBitrateMode::Static;
                    detail::apply_video_bitrate(policy, resolution.width, resolution.height, main, other_mode, "AV1");
                    detail::apply_video_bitrate(policy,
                                                resolution.width,
                                                resolution.height,
                                                backup,
                                                other_mode,
                                                "H264");
                    EXPECT_EQ(detail::limit_screen_bitrate(encodings, other_mode),
                              main_desired + backup_desired > 32'000'000);
                    check(other_mode);
                    EXPECT_FALSE(detail::limit_screen_bitrate(encodings, other_mode));
                }
            }
        }
        EXPECT_FALSE(detail::limit_screen_bitrate({}, VideoBitrateMode::Static));
    }

    TEST(LiveKitTracks, SameSecondParticipantReplacementUsesJoinedAtMsAndPreservesTombstones) {
        detail::LiveKitTracks tracks;
        auto newer = participant();
        newer.set_sid("PA_new");
        newer.set_joined_at(10);
        newer.set_joined_at_ms(10'900);
        for (auto& track : *newer.mutable_tracks()) track.set_sid("new_" + track.sid());
        ASSERT_TRUE(tracks.update(newer, "PA_me"));

        auto older = participant();
        older.set_sid("PA_old");
        older.set_joined_at(10);
        older.set_joined_at_ms(10'100);
        older.set_version(50);
        EXPECT_FALSE(tracks.update(older, "PA_me"));
        EXPECT_TRUE(tracks.active("alice", "PA_new"));
        EXPECT_FALSE(tracks.active("alice", "PA_old"));

        // Newer SID must remain live and accept subsequent version updates.
        newer.set_version(2);
        EXPECT_TRUE(tracks.update(newer, "PA_me"));
        EXPECT_TRUE(tracks.active("alice", "PA_new"));

        // Disconnected tombstone must not resurrect.
        newer.set_version(3);
        newer.set_state(livekit::ParticipantInfo::DISCONNECTED);
        ASSERT_TRUE(tracks.update(newer, "PA_me"));
        newer.set_version(4);
        newer.set_state(livekit::ParticipantInfo::ACTIVE);
        EXPECT_FALSE(tracks.update(newer, "PA_me"));
    }

    TEST(LiveKitLayers, DualCodecScreenSharingRespectsChannelBitrateCeiling) {
        handlers::ChannelMedia channel;
        channel.stream_max_bitrate = 4000; // 4 Mbps ceiling
        const auto& policy = *detail::publication_policy(livekit::SCREEN_SHARE);
        for (const auto mode : {VideoBitrateMode::Static, VideoBitrateMode::Adaptive}) {
            SCOPED_TRACE(static_cast<int>(mode));
            auto av1 =
                detail::publication_encodings(livekit::SCREEN_SHARE, 3840, 2160, mode, 60, VideoCodec::Av1, channel);
            auto h264 =
                detail::publication_encodings(livekit::SCREEN_SHARE, 3840, 2160, mode, 60, VideoCodec::H264, channel);
            ASSERT_EQ(av1.size(), 1u);
            ASSERT_EQ(h264.size(), 1u);
            EXPECT_EQ(av1.front().max_bitrate_bps, 4'000'000);
            EXPECT_EQ(h264.front().max_bitrate_bps, 4'000'000);

            const detail::ScreenEncodings encodings{&av1.front(), &h264.front()};
            EXPECT_TRUE(detail::limit_screen_bitrate(encodings, mode, channel));
            EXPECT_LE(av1.front().max_bitrate_bps.value_or(0) + h264.front().max_bitrate_bps.value_or(0), 4'000'000);
            EXPECT_EQ(av1.front().max_bitrate_bps, 2'000'000);
            EXPECT_EQ(h264.front().max_bitrate_bps, 2'000'000);
            EXPECT_FALSE(detail::limit_screen_bitrate(encodings, mode, channel));

            // When H.264 backup is disabled by dynacast, AV1 restores to the 4 Mbps channel ceiling.
            livekit::SubscribedQualityUpdate update;
            auto* av1_q = update.add_subscribed_codecs();
            av1_q->set_codec("AV1");
            av1_q->add_qualities()->set_enabled(true);
            auto* h264_q = update.add_subscribed_codecs();
            h264_q->set_codec("H264");
            h264_q->add_qualities()->set_enabled(false);
            dynacast(update, policy, 3840, 2160, av1, mode, "AV1", channel);
            dynacast(update, policy, 3840, 2160, h264, mode, "H264", channel);
            EXPECT_FALSE(detail::limit_screen_bitrate(encodings, mode, channel));
            EXPECT_EQ(av1.front().max_bitrate_bps, 4'000'000);
            EXPECT_FALSE(h264.front().active);
        }
    }

    TEST(LiveKitMedia, OverlappingSubscriberOffersSerializeAnswersAndKeepSyncStateConsistent) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);

        // Generate two distinct valid offers from two publisher clients.
        const auto generate_offer = [&]() -> std::string {
            auto pub_socket = std::make_shared<Socket>();
            LiveKitClient publisher(runtime, pub_socket, {});
            publisher.connect("ws://localhost:7880", "pub-token");
            EXPECT_TRUE(pub_socket->wait_open(1));
            livekit::SignalResponse join;
            join.mutable_join()->mutable_participant()->set_sid("PA_pub");
            join.mutable_join()->set_subscriber_primary(false);
            pub_socket->receive(join);
            std::string sdp;
            EXPECT_TRUE(test_util::wait_until([&] {
                for (const auto& request : pub_socket->requests()) {
                    if (request.has_offer()) {
                        sdp = request.offer().sdp();
                        return true;
                    }
                }
                return false;
            }));
            return sdp;
        };

        const std::string offer_sdp_1 = generate_offer();
        const std::string offer_sdp_2 = generate_offer();
        ASSERT_FALSE(offer_sdp_1.empty());
        ASSERT_FALSE(offer_sdp_2.empty());

        auto sub_socket = std::make_shared<Socket>();
        std::atomic<unsigned> closed{0};
        LiveKitClient::Callbacks callbacks;
        callbacks.on_closed = [&](std::optional<int>) { ++closed; };
        LiveKitClient subscriber(runtime, sub_socket, std::move(callbacks));
        subscriber.connect("ws://localhost:7880", "sub-token");
        ASSERT_TRUE(sub_socket->wait_open(1));

        livekit::SignalResponse join;
        join.mutable_join()->mutable_participant()->set_sid("PA_sub");
        join.mutable_join()->set_subscriber_primary(true);
        sub_socket->receive(join);

        // Submit two consecutive offers back-to-back with IDs 41 and 42.
        livekit::SignalResponse offer1;
        offer1.mutable_offer()->set_type("offer");
        offer1.mutable_offer()->set_sdp(offer_sdp_1);
        offer1.mutable_offer()->set_id(41);
        livekit::SignalResponse offer2;
        offer2.mutable_offer()->set_type("offer");
        offer2.mutable_offer()->set_sdp(offer_sdp_2);
        offer2.mutable_offer()->set_id(42);
        sub_socket->receive(offer1);
        sub_socket->receive(offer2);

        const auto answers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& request : sub_socket->requests())
                if (request.has_answer())
                    result.push_back(request.answer());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return answers().size() == 2; }));
        const auto sent_answers = answers();
        EXPECT_EQ(sent_answers[0].id(), 41u);
        EXPECT_EQ(sent_answers[1].id(), 42u);

        // Simulate disconnect + resume and verify SyncState carries matching (offer=42, answer=42).
        SignalingSocket::Handlers handlers;
        {
            std::scoped_lock lock(sub_socket->mutex);
            handlers = sub_socket->current;
        }
        handlers.on_closed();
        ASSERT_TRUE(test_util::wait_until([&] { return closed.load() == 1; }));
        subscriber.resume();
        ASSERT_TRUE(sub_socket->wait_open(2));
        livekit::SignalResponse reconnect;
        reconnect.mutable_reconnect();
        sub_socket->receive(reconnect);

        std::optional<livekit::SyncState> sync;
        ASSERT_TRUE(test_util::wait_until([&] {
            for (const auto& request : sub_socket->requests()) {
                if (request.has_sync_state()) {
                    sync = request.sync_state();
                    return true;
                }
            }
            return false;
        }));
        EXPECT_EQ(sync->offer().id(), 42u);
        EXPECT_EQ(sync->answer().id(), 42u);
    }

    TEST(LiveKitMedia, ClosedStateIsTerminalForMutatingCommandsWhileStatsReturnEmpty) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<unsigned> joined{0}, leaves{0}, errors{0};
        LiveKitClient client(runtime,
                             socket,
                             {.on_joined = [&](const auto&) { ++joined; },
                              .on_leave = [&](const auto&) { ++leaves; },
                              .on_error = [&](const auto&) { ++errors; }});

        // Pre-connect Idle configuration remains allowed, then disconnect transitions to terminal Closed.
        client.set_voice_mode(handlers::VoiceMode::Active);
        client.disconnect();

        // Mutating commands after disconnect must not create tracks, send signals, or transition Closed -> Suspended.
        client.publish_microphone();
        client.resume();
        client.connect("ws://localhost:7880", "token");
        client.watch("peer", true);

        // Both take_stats and get_stats must still complete with empty Stats after close.
        {
            std::promise<LiveKitPort::Stats> p;
            auto f = p.get_future();
            client.take_stats([&](LiveKitPort::Stats s) { p.set_value(std::move(s)); });
            ASSERT_EQ(f.wait_for(3s), std::future_status::ready);
            const auto stats = f.get();
            EXPECT_TRUE(stats.published.empty());
            EXPECT_FALSE(stats.collected_at.has_value());
        }
        {
            std::promise<LiveKitPort::Stats> p;
            auto f = p.get_future();
            client.get_stats([&](LiveKitPort::Stats s) { p.set_value(std::move(s)); });
            ASSERT_EQ(f.wait_for(3s), std::future_status::ready);
            const auto stats = f.get();
            EXPECT_TRUE(stats.published.empty());
            EXPECT_FALSE(stats.collected_at.has_value());
        }

        EXPECT_FALSE(client.ready_for_handoff({livekit::MICROPHONE}));
        EXPECT_EQ(joined.load(), 0u);
        EXPECT_EQ(leaves.load(), 0u);
        EXPECT_EQ(errors.load(), 0u);
        EXPECT_TRUE(socket->requests().empty());
    }

    TEST(LiveKitMedia, WireIdZeroPublisherAnswerAppliesAndUnpublishBeforeAckRemovesCleanly) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        config.video_encoder = "software";
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<unsigned> published_callbacks{0};
        std::atomic<unsigned> leaves{0};
        LiveKitClient client(runtime,
                             socket,
                             {
                                 .on_leave = [&](const auto&) { ++leaves; },
                                 .on_published = [&](const auto&) { ++published_callbacks; },
                             });
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));

        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_me");
        response.mutable_join()->set_subscriber_primary(true);
        socket->receive(response);

        ScreenCapture capture(runtime, {});
        const std::vector<uint8_t> frame(64 * 36 * 4);
        (void) capture.submit_bgra_frame(frame, 64, 36, 64 * 4, 1'000'000);
        client.publish_screen(capture, VideoCodec::Av1);

        const auto added = [&] {
            std::vector<std::string> cids;
            for (const auto& req : socket->requests())
                if (req.has_add_track())
                    cids.push_back(req.add_track().cid());
            return cids;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return added().size() == 1; }));
        const std::string screen_cid = added().front();

        // Cancel publication BEFORE server ACK arrives.
        client.unpublish(livekit::SCREEN_SHARE);

        // Now deliver the late TrackPublishedResponse for the cancelled CID.
        response.Clear();
        response.mutable_track_published()->set_cid(screen_cid);
        response.mutable_track_published()->mutable_track()->set_sid("TR_screen_cancelled");
        response.mutable_track_published()->mutable_track()->set_source(livekit::SCREEN_SHARE);
        socket->receive(response);

        const auto offers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& req : socket->requests())
                if (req.has_offer())
                    result.push_back(req.offer());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 1; }));
        EXPECT_EQ(published_callbacks.load(), 0u);

        const auto make_answer = [](const std::string& offer_sdp) {
            std::string answer = offer_sdp;
            for (size_t pos = 0; (pos = answer.find("a=setup:actpass", pos)) != std::string::npos;) {
                answer.replace(pos, std::string_view("a=setup:actpass").size(), "a=setup:active");
            }
            for (size_t pos = 0; (pos = answer.find("a=sendonly", pos)) != std::string::npos;) {
                answer.replace(pos, std::string_view("a=sendonly").size(), "a=recvonly");
            }
            return answer;
        };

        // Answer offer 1 with wire id 0 (valid for current local serial 1) and deliver an immediate duplicate
        // while SetRemoteDescription is pending; only the first answer is submitted.
        // Because the publication was cancelled before ACK, applying offer 1's answer
        // must immediately remove the track and send removal offer 2.
        const std::string answer1_sdp = make_answer(offers()[0].sdp());
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(answer1_sdp);
        response.mutable_answer()->set_id(0);
        socket->receive(response);
        socket->receive(response);

        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 2; }));
        EXPECT_GT(offers()[1].id(), offers()[0].id());

        // A delayed wire-id-0 copy of answer 1 arriving during offer 2 must be ignored, while offer 2's own
        // wire-id-0 answer applies cleanly.
        socket->receive(response);
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(offers()[1].sdp()));
        response.mutable_answer()->set_id(0);
        socket->receive(response);

        // Poll stats (with a heap-owned promise safe across timeout) until finish_answer() has
        // applied offer 2's removal answer and erased the SCREEN_SHARE entry.
        const auto has_published_source = [&](livekit::TrackSource source) {
            auto done = std::make_shared<std::promise<LiveKitPort::Stats>>();
            auto fut = done->get_future();
            client.get_stats([done](LiveKitPort::Stats s) { done->set_value(std::move(s)); });
            if (fut.wait_for(3s) != std::future_status::ready)
                return true;
            const auto stats = fut.get();
            return std::ranges::any_of(stats.published, [source](const auto& entry) { return entry.second == source; });
        };
        ASSERT_TRUE(test_util::wait_until([&] { return !has_published_source(livekit::SCREEN_SHARE); }));
        EXPECT_EQ(leaves.load(), 0u);
        EXPECT_EQ(published_callbacks.load(), 0u);
    }

    TEST(LiveKitMedia, UnrelatedAnswerDoesNotEraseCancelledPublicationAwaitingAck) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        config.video_encoder = "software";
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<unsigned> leaves{0};
        std::atomic<unsigned> errors{0};
        LiveKitClient client(runtime,
                             socket,
                             {
                                 .on_leave = [&](const auto&) { ++leaves; },
                                 .on_error = [&](const std::string&) { ++errors; },
                             });
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));

        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_me");
        response.mutable_join()->set_subscriber_primary(true);
        socket->receive(response);

        client.publish_microphone();
        ScreenCapture capture(runtime, {});
        const std::vector<uint8_t> frame(64 * 36 * 4);
        (void) capture.submit_bgra_frame(frame, 64, 36, 64 * 4, 1'000'000);
        client.publish_screen(capture, VideoCodec::Av1);

        const auto add_tracks = [&] {
            std::vector<livekit::AddTrackRequest> result;
            for (const auto& req : socket->requests())
                if (req.has_add_track())
                    result.push_back(req.add_track());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return add_tracks().size() == 2; }));
        std::string mic_cid;
        std::string screen_cid;
        for (const auto& req : add_tracks()) {
            if (req.source() == livekit::MICROPHONE)
                mic_cid = req.cid();
            else if (req.source() == livekit::SCREEN_SHARE)
                screen_cid = req.cid();
        }
        ASSERT_FALSE(mic_cid.empty());
        ASSERT_FALSE(screen_cid.empty());

        // Cancel screen BEFORE its TrackPublishedResponse arrives, while mic negotiation completes first.
        client.unpublish(livekit::SCREEN_SHARE);

        response.Clear();
        response.mutable_track_published()->set_cid(mic_cid);
        response.mutable_track_published()->mutable_track()->set_sid("TR_mic");
        response.mutable_track_published()->mutable_track()->set_source(livekit::MICROPHONE);
        socket->receive(response);

        const auto offers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& req : socket->requests())
                if (req.has_offer())
                    result.push_back(req.offer());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 1; }));

        const auto make_answer = [](const std::string& offer_sdp) {
            std::string answer = offer_sdp;
            for (size_t pos = 0; (pos = answer.find("a=setup:actpass", pos)) != std::string::npos;) {
                answer.replace(pos, std::string_view("a=setup:actpass").size(), "a=setup:active");
            }
            for (size_t pos = 0; (pos = answer.find("a=sendonly", pos)) != std::string::npos;) {
                answer.replace(pos, std::string_view("a=sendonly").size(), "a=recvonly");
            }
            return answer;
        };

        const auto has_published_source = [&](livekit::TrackSource source) {
            auto done = std::make_shared<std::promise<LiveKitPort::Stats>>();
            auto fut = done->get_future();
            client.get_stats([done](LiveKitPort::Stats s) { done->set_value(std::move(s)); });
            if (fut.wait_for(3s) != std::future_status::ready)
                return true;
            const auto stats = fut.get();
            return std::ranges::any_of(stats.published, [source](const auto& entry) { return entry.second == source; });
        };

        // Complete the unrelated microphone answer and unpublish mic to produce a deterministic observable barrier
        // (mic removal offer 2 + mic erasure) proving finish_answer() has executed while screen awaits ACK.
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(offers()[0].sdp()));
        response.mutable_answer()->set_id(offers()[0].id());
        socket->receive(response);

        client.unpublish(livekit::MICROPHONE);
        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 2; }));
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(offers()[1].sdp()));
        response.mutable_answer()->set_id(offers()[1].id());
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return !has_published_source(livekit::MICROPHONE); }));

        // Now deliver the delayed screen TrackPublishedResponse; the cancelled entry must still exist,
        // negotiate offer 3, and remove cleanly via offer 4 after offer 3's answer.
        response.Clear();
        response.mutable_track_published()->set_cid(screen_cid);
        response.mutable_track_published()->mutable_track()->set_sid("TR_screen_cancelled");
        response.mutable_track_published()->mutable_track()->set_source(livekit::SCREEN_SHARE);
        socket->receive(response);

        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 3; }));
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(offers()[2].sdp()));
        response.mutable_answer()->set_id(offers()[2].id());
        socket->receive(response);

        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 4; }));
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(offers()[3].sdp()));
        response.mutable_answer()->set_id(offers()[3].id());
        socket->receive(response);

        ASSERT_TRUE(test_util::wait_until([&] { return !has_published_source(livekit::SCREEN_SHARE); }));
        EXPECT_EQ(leaves.load(), 0u);
        EXPECT_EQ(errors.load(), 0u);
    }

    TEST_F(PeerConnectionIce, ReplacementScreenShareKeepsPreviewDemandWhileCancelledShareAwaitsAck) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        config.video_encoder = "software";
        WebRtcRuntime pub_runtime(config);
        auto pub_socket = std::make_shared<Socket>();

        std::mutex demand_mutex;
        std::vector<bool> demand_events;
        std::atomic<unsigned> errors{0};
        LiveKitClient publisher(pub_runtime,
                                pub_socket,
                                {
                                    .on_error = [&](const std::string&) { ++errors; },
                                    .on_preview_demand =
                                        [&](bool enabled) {
                                            std::scoped_lock lock(demand_mutex);
                                            demand_events.push_back(enabled);
                                        },
                                });
        publisher.connect("ws://localhost:7880", "pub-token");
        ASSERT_TRUE(pub_socket->wait_open(1));

        livekit::ParticipantInfo pub_info;
        pub_info.set_sid("PA_pub");
        pub_info.set_identity("pub");
        pub_info.set_state(livekit::ParticipantInfo::ACTIVE);
        pub_info.set_version(1);

        livekit::ParticipantInfo viewer_info;
        viewer_info.set_sid("PA_viewer");
        viewer_info.set_identity("viewer");
        viewer_info.set_state(livekit::ParticipantInfo::ACTIVE);
        viewer_info.set_version(1);

        livekit::SignalResponse response;
        *response.mutable_join()->mutable_participant() = pub_info;
        response.mutable_join()->set_subscriber_primary(true);
        *response.mutable_join()->add_other_participants() = viewer_info;
        pub_socket->receive(response);

        // Start screen A, cancel A before ACK, and immediately start replacement screen B.
        ScreenCapture capture(pub_runtime, {});
        // Connect a loopback SFU peer with a "_reliable" data channel to publisher's subscriber PC BEFORE
        // starting cancelled screen A so screen A's 15s ACK timeout never ticks during initial ICE setup.
        struct IceState {
            std::mutex mutex;
            std::vector<std::pair<std::string, std::string>> candidates;
        };
        auto ice_state = std::make_shared<IceState>();
        detail::PeerConnectionCore::Callbacks sfu_cb;
        sfu_cb.on_local_description = [&](std::string sdp, std::uint32_t) { descriptions.push(std::move(sdp)); };
        sfu_cb.on_description_applied = [&](std::uint32_t) { ++applied; };
        sfu_cb.on_candidate = [ice_state](std::string candidate, std::string mid) {
            std::scoped_lock lock(ice_state->mutex);
            ice_state->candidates.emplace_back(std::move(candidate), std::move(mid));
        };
        auto sfu_peer = std::make_shared<detail::PeerConnectionCore>("SFU preview test", std::move(sfu_cb));
        ASSERT_TRUE(sfu_peer->open(*factory, signaling.get(), {}));
        peers.push_back(sfu_peer);

        webrtc::DataChannelInit dc_init;
        dc_init.ordered = true;
        auto dc_or = sfu_peer->current_pc()->CreateDataChannelOrError("_reliable", &dc_init);
        ASSERT_TRUE(dc_or.ok());
        auto dc = dc_or.MoveValue();

        sfu_peer->negotiate(1);
        ASSERT_TRUE(descriptions.wait_for_count(1));
        response.Clear();
        response.mutable_offer()->set_type("offer");
        response.mutable_offer()->set_sdp(descriptions.snapshot().front());
        response.mutable_offer()->set_id(1);
        pub_socket->receive(response);

        const auto pub_answers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& req : pub_socket->requests())
                if (req.has_answer())
                    result.push_back(req.answer());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return pub_answers().size() == 1; }));
        sfu_peer->apply_answer(pub_answers()[0].sdp(), 1);
        ASSERT_TRUE(test_util::wait_until([&] { return applied.load() == 1; }));

        size_t relayed_from_sfu = 0;
        size_t relayed_from_pub = 0;
        const auto relay_ice = [&] {
            {
                std::scoped_lock lock(ice_state->mutex);
                for (; relayed_from_sfu < ice_state->candidates.size(); ++relayed_from_sfu) {
                    const auto& [cand, mid] = ice_state->candidates[relayed_from_sfu];
                    livekit::SignalResponse trickle;
                    trickle.mutable_trickle()->set_target(livekit::SUBSCRIBER);
                    trickle.mutable_trickle()->set_candidateinit("{\"candidate\":\"" + cand + "\",\"sdpMid\":\"" + mid +
                                                                 "\",\"sdpMLineIndex\":0}");
                    pub_socket->receive(trickle);
                }
            }
            const auto preqs = pub_socket->requests();
            for (; relayed_from_pub < preqs.size(); ++relayed_from_pub) {
                if (preqs[relayed_from_pub].has_trickle() &&
                    preqs[relayed_from_pub].trickle().target() == livekit::SUBSCRIBER) {
                    const auto& json = preqs[relayed_from_pub].trickle().candidateinit();
                    const auto extract = [&](std::string_view key) -> std::string {
                        const std::string pat = "\"" + std::string(key) + "\":\"";
                        const auto start = json.find(pat);
                        if (start == std::string::npos)
                            return {};
                        const auto val_start = start + pat.size();
                        const auto end = json.find('"', val_start);
                        return end == std::string::npos ? std::string{} : json.substr(val_start, end - val_start);
                    };
                    const auto cand = extract("candidate");
                    const auto mid = extract("sdpMid");
                    if (!cand.empty())
                        sfu_peer->add_remote_candidate(cand, mid, 0);
                }
            }
        };
        ASSERT_TRUE(test_util::wait_until(
            [&] {
                relay_ice();
                return dc->state() == webrtc::DataChannelInterface::kOpen;
            },
            15s));

        const std::vector<uint8_t> frame(64 * 36 * 4);
        (void) capture.submit_bgra_frame(frame, 64, 36, 64 * 4, 1'000'000);
        publisher.publish_screen(capture, VideoCodec::Av1);

        const auto pub_add_tracks = [&] {
            std::vector<livekit::AddTrackRequest> result;
            for (const auto& req : pub_socket->requests())
                if (req.has_add_track())
                    result.push_back(req.add_track());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return pub_add_tracks().size() == 1; }));
        publisher.unpublish(livekit::SCREEN_SHARE);
        publisher.publish_screen(capture, VideoCodec::Av1);
        ASSERT_TRUE(test_util::wait_until([&] { return pub_add_tracks().size() == 2; }));
        const std::string cid_b = pub_add_tracks()[1].cid();

        const auto pub_offers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& req : pub_socket->requests())
                if (req.has_offer())
                    result.push_back(req.offer());
            return result;
        };
        const auto make_answer = [](const std::string& offer_sdp) {
            std::string answer = offer_sdp;
            for (size_t pos = 0; (pos = answer.find("a=setup:actpass", pos)) != std::string::npos;) {
                answer.replace(pos, std::string_view("a=setup:actpass").size(), "a=setup:active");
            }
            for (size_t pos = 0; (pos = answer.find("a=sendonly", pos)) != std::string::npos;) {
                answer.replace(pos, std::string_view("a=sendonly").size(), "a=recvonly");
            }
            return answer;
        };

        // Acknowledge screen B and complete its publisher offer/answer so screen B is live.
        response.Clear();
        response.mutable_track_published()->set_cid(cid_b);
        response.mutable_track_published()->mutable_track()->set_sid("TR_screen_b");
        response.mutable_track_published()->mutable_track()->set_source(livekit::SCREEN_SHARE);
        pub_socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return pub_offers().size() == 1; }));
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(pub_offers()[0].sdp()));
        response.mutable_answer()->set_id(pub_offers()[0].id());
        pub_socket->receive(response);

        livekit::DataPacket preview_req;
        preview_req.set_participant_identity("viewer");
        auto* user = preview_req.mutable_user();
        user->set_participant_sid("PA_viewer");
        user->set_topic("driscord.preview.request.v2");
        user->set_payload(std::string(1, '\1'));
        std::string payload;
        ASSERT_TRUE(preview_req.SerializeToString(&payload));
        ASSERT_TRUE(dc->Send(webrtc::DataBuffer(webrtc::CopyOnWriteBuffer(payload), true)));

        ASSERT_TRUE(test_util::wait_until([&] {
            std::scoped_lock lock(demand_mutex);
            return !demand_events.empty() && demand_events.back();
        }));

        // Complete an unrelated microphone negotiation (publish + unpublish) so finish_answer() runs twice
        // while cancelled screen A still awaits its ACK. Screen B's preview demand must NOT be cleared.
        publisher.publish_microphone();
        ASSERT_TRUE(test_util::wait_until([&] { return pub_add_tracks().size() == 3; }));
        response.Clear();
        response.mutable_track_published()->set_cid(pub_add_tracks()[2].cid());
        response.mutable_track_published()->mutable_track()->set_sid("TR_mic");
        response.mutable_track_published()->mutable_track()->set_source(livekit::MICROPHONE);
        pub_socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] { return pub_offers().size() == 2; }));
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(pub_offers()[1].sdp()));
        response.mutable_answer()->set_id(pub_offers()[1].id());
        pub_socket->receive(response);

        publisher.unpublish(livekit::MICROPHONE);
        ASSERT_TRUE(test_util::wait_until([&] { return pub_offers().size() == 3; }));
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(pub_offers()[2].sdp()));
        response.mutable_answer()->set_id(pub_offers()[2].id());
        pub_socket->receive(response);

        const auto has_published_source = [&](livekit::TrackSource source) {
            auto done = std::make_shared<std::promise<LiveKitPort::Stats>>();
            auto fut = done->get_future();
            publisher.get_stats([done](LiveKitPort::Stats s) { done->set_value(std::move(s)); });
            if (fut.wait_for(3s) != std::future_status::ready)
                return true;
            const auto stats = fut.get();
            return std::ranges::any_of(stats.published, [source](const auto& entry) { return entry.second == source; });
        };
        ASSERT_TRUE(test_util::wait_until([&] { return !has_published_source(livekit::MICROPHONE); }));

        {
            std::scoped_lock lock(demand_mutex);
            EXPECT_EQ(demand_events, (std::vector<bool>{true}));
        }
        EXPECT_EQ(errors.load(), 0u);
    }

    TEST(LiveKitMedia, CancelledUnackedPublicationClearedAcrossSuspensionAndResume) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        config.video_encoder = "software";
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<unsigned> closed{0};
        std::atomic<unsigned> errors{0};
        LiveKitClient client(runtime,
                             socket,
                             {
                                 .on_closed = [&](std::optional<int>) { ++closed; },
                                 .on_error = [&](const std::string&) { ++errors; },
                             });
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));

        livekit::SignalResponse response;
        response.mutable_join()->mutable_participant()->set_sid("PA_me");
        response.mutable_join()->set_subscriber_primary(true);
        socket->receive(response);

        ScreenCapture capture(runtime, {});
        const std::vector<uint8_t> frame(64 * 36 * 4);
        (void) capture.submit_bgra_frame(frame, 64, 36, 64 * 4, 1'000'000);
        client.publish_screen(capture, VideoCodec::Av1);

        const auto add_tracks = [&] {
            std::vector<livekit::AddTrackRequest> result;
            for (const auto& req : socket->requests())
                if (req.has_add_track())
                    result.push_back(req.add_track());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return add_tracks().size() == 1; }));
        const std::string cancelled_cid = add_tracks()[0].cid();

        // Cancel before ACK, suspend transport, and resume. The cancelled unacked entry must be cleaned up
        // on reconnect rather than retained indefinitely across suspension/resume.
        client.unpublish(livekit::SCREEN_SHARE);
        SignalingSocket::Handlers handlers;
        {
            std::scoped_lock lock(socket->mutex);
            handlers = socket->current;
        }
        handlers.on_closed();
        ASSERT_TRUE(test_util::wait_until([&] { return closed.load() == 1; }));

        client.resume();
        ASSERT_TRUE(socket->wait_open(2));
        response.Clear();
        response.mutable_reconnect();
        socket->receive(response);
        ASSERT_TRUE(test_util::wait_until([&] {
            return std::ranges::any_of(socket->requests(), [](const auto& req) { return req.has_sync_state(); });
        }));

        const auto offers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& req : socket->requests())
                if (req.has_offer())
                    result.push_back(req.offer());
            return result;
        };
        const auto make_answer = [](const std::string& offer_sdp) {
            std::string answer = offer_sdp;
            for (size_t pos = 0; (pos = answer.find("a=setup:actpass", pos)) != std::string::npos;) {
                answer.replace(pos, std::string_view("a=setup:actpass").size(), "a=setup:active");
            }
            for (size_t pos = 0; (pos = answer.find("a=sendonly", pos)) != std::string::npos;) {
                answer.replace(pos, std::string_view("a=sendonly").size(), "a=recvonly");
            }
            return answer;
        };

        // Complete the ICE-restart offer initiated by resumed() first so the next offer comes strictly
        // from post-resume publications.
        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 1; }));
        response.Clear();
        response.mutable_answer()->set_type("answer");
        response.mutable_answer()->set_sdp(make_answer(offers()[0].sdp()));
        response.mutable_answer()->set_id(offers()[0].id());
        socket->receive(response);

        // Deliver a late ACK for the cancelled pre-disconnect CID; it must be ignored (no screen offer created).
        response.Clear();
        response.mutable_track_published()->set_cid(cancelled_cid);
        response.mutable_track_published()->mutable_track()->set_sid("TR_expired_cancelled");
        response.mutable_track_published()->mutable_track()->set_source(livekit::SCREEN_SHARE);
        socket->receive(response);

        // Publish and acknowledge microphone; the resulting offer must include m=audio and exclude m=video.
        client.publish_microphone();
        ASSERT_TRUE(test_util::wait_until([&] { return add_tracks().size() == 2; }));
        response.Clear();
        response.mutable_track_published()->set_cid(add_tracks()[1].cid());
        response.mutable_track_published()->mutable_track()->set_sid("TR_mic");
        response.mutable_track_published()->mutable_track()->set_source(livekit::MICROPHONE);
        socket->receive(response);

        ASSERT_TRUE(test_util::wait_until([&] { return offers().size() == 2; }));
        EXPECT_NE(offers()[1].sdp().find("m=audio"), std::string::npos);
        EXPECT_EQ(offers()[1].sdp().find("m=video"), std::string::npos);
        EXPECT_EQ(errors.load(), 0u);
    }

    TEST(LiveKitMedia, SubscriberHandlesRepeatedWireIdZeroAcrossResumeAndRecoversSyncState) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);

        const auto generate_offer = [&]() -> std::string {
            auto pub_socket = std::make_shared<Socket>();
            LiveKitClient publisher(runtime, pub_socket, {});
            publisher.connect("ws://localhost:7880", "pub-token");
            EXPECT_TRUE(pub_socket->wait_open(1));
            livekit::SignalResponse join;
            join.mutable_join()->mutable_participant()->set_sid("PA_pub");
            join.mutable_join()->set_subscriber_primary(false);
            pub_socket->receive(join);
            std::string sdp;
            EXPECT_TRUE(test_util::wait_until([&] {
                for (const auto& req : pub_socket->requests()) {
                    if (req.has_offer()) {
                        sdp = req.offer().sdp();
                        return true;
                    }
                }
                return false;
            }));
            return sdp;
        };

        const std::string offer_sdp_1 = generate_offer();
        const std::string offer_sdp_2 = generate_offer();
        ASSERT_FALSE(offer_sdp_1.empty());
        ASSERT_FALSE(offer_sdp_2.empty());

        auto sub_socket = std::make_shared<Socket>();
        std::atomic<unsigned> closed{0};
        std::atomic<unsigned> leaves{0};
        LiveKitClient subscriber(runtime,
                                 sub_socket,
                                 {
                                     .on_closed = [&](std::optional<int>) { ++closed; },
                                     .on_leave = [&](const auto&) { ++leaves; },
                                 });
        subscriber.connect("ws://localhost:7880", "sub-token");
        ASSERT_TRUE(sub_socket->wait_open(1));

        livekit::SignalResponse join;
        join.mutable_join()->mutable_participant()->set_sid("PA_sub");
        join.mutable_join()->set_subscriber_primary(true);
        sub_socket->receive(join);

        livekit::SignalResponse offer1;
        offer1.mutable_offer()->set_type("offer");
        offer1.mutable_offer()->set_sdp(offer_sdp_1);
        offer1.mutable_offer()->set_id(0);
        sub_socket->receive(offer1);

        const auto answers = [&] {
            std::vector<livekit::SessionDescription> result;
            for (const auto& req : sub_socket->requests())
                if (req.has_answer())
                    result.push_back(req.answer());
            return result;
        };
        ASSERT_TRUE(test_util::wait_until([&] { return answers().size() == 1; }));
        EXPECT_EQ(answers()[0].id(), 0u);

        // Drop transport and resume on the SAME PC, verifying SyncState preserves the completed
        // (offer_sdp_1, answer 1) pair and a subsequent wire-id-0 offer succeeds cleanly.
        SignalingSocket::Handlers handlers;
        {
            std::scoped_lock lock(sub_socket->mutex);
            handlers = sub_socket->current;
        }
        handlers.on_closed();
        ASSERT_TRUE(test_util::wait_until([&] { return closed.load() == 1; }));

        subscriber.resume();
        ASSERT_TRUE(sub_socket->wait_open(2));
        livekit::SignalResponse reconnect;
        reconnect.mutable_reconnect();
        sub_socket->receive(reconnect);

        std::optional<livekit::SyncState> sync;
        ASSERT_TRUE(test_util::wait_until([&] {
            for (const auto& req : sub_socket->requests()) {
                if (req.has_sync_state()) {
                    sync = req.sync_state();
                    return true;
                }
            }
            return false;
        }));
        EXPECT_EQ(sync->offer().sdp(), offer_sdp_1);
        EXPECT_EQ(sync->answer().sdp(), answers()[0].sdp());

        // Deliver a second offer on the SAME PC after resume with the SAME wire id 0.
        livekit::SignalResponse offer2;
        offer2.mutable_offer()->set_type("offer");
        offer2.mutable_offer()->set_sdp(offer_sdp_2);
        offer2.mutable_offer()->set_id(0);
        sub_socket->receive(offer2);

        ASSERT_TRUE(test_util::wait_until([&] { return answers().size() == 2; }));
        EXPECT_EQ(answers()[1].id(), 0u);
        EXPECT_EQ(leaves.load(), 0u);
    }

    namespace {
        class UnsynchronizedAudioTrack : public webrtc::AudioTrackInterface {
        public:
            std::string kind() const override { return webrtc::MediaStreamTrackInterface::kAudioKind; }
            std::string id() const override { return "fake-audio"; }
            bool enabled() const override { return enabled_; }
            bool set_enabled(bool enable) override {
                enabled_ = enable;
                return true;
            }
            TrackState state() const override { return kLive; }
            void RegisterObserver(webrtc::ObserverInterface*) override {}
            void UnregisterObserver(webrtc::ObserverInterface*) override {}
            webrtc::AudioSourceInterface* GetSource() const override { return nullptr; }
            void AddSink(webrtc::AudioTrackSinkInterface* sink) override {
                std::scoped_lock lock(mutex_);
                sink_ = sink;
            }
            void RemoveSink(webrtc::AudioTrackSinkInterface* sink) override {
                std::scoped_lock lock(mutex_);
                if (sink_ == sink) {
                    sink_ = nullptr;
                    removed_ = true;
                }
            }
            void deliver_without_lock(const int16_t* samples, size_t frames) {
                webrtc::AudioTrackSinkInterface* target = nullptr;
                {
                    std::scoped_lock lock(mutex_);
                    target = sink_;
                }
                if (target)
                    target->OnData(samples, 16, 48000, 1, frames);
            }
            bool removed() const {
                std::scoped_lock lock(mutex_);
                return removed_;
            }

        private:
            mutable std::mutex mutex_;
            webrtc::AudioTrackSinkInterface* sink_ = nullptr;
            bool removed_ = false;
            std::atomic<bool> enabled_{true};
        };

        class UnsynchronizedVideoTrack : public webrtc::VideoTrackInterface {
        public:
            std::string kind() const override { return webrtc::MediaStreamTrackInterface::kVideoKind; }
            std::string id() const override { return "fake-video"; }
            bool enabled() const override { return enabled_; }
            bool set_enabled(bool enable) override {
                enabled_ = enable;
                return true;
            }
            TrackState state() const override { return kLive; }
            void RegisterObserver(webrtc::ObserverInterface*) override {}
            void UnregisterObserver(webrtc::ObserverInterface*) override {}
            void AddOrUpdateSink(webrtc::VideoSinkInterface<webrtc::VideoFrame>* sink,
                                 const webrtc::VideoSinkWants&) override {
                std::scoped_lock lock(mutex_);
                sink_ = sink;
            }
            void RemoveSink(webrtc::VideoSinkInterface<webrtc::VideoFrame>* sink) override {
                std::scoped_lock lock(mutex_);
                if (sink_ == sink) {
                    sink_ = nullptr;
                    removed_ = true;
                }
            }
            webrtc::VideoTrackSourceInterface* GetSource() const override { return nullptr; }
            void deliver_without_lock(const webrtc::VideoFrame& frame) {
                webrtc::VideoSinkInterface<webrtc::VideoFrame>* target = nullptr;
                {
                    std::scoped_lock lock(mutex_);
                    target = sink_;
                }
                if (target)
                    target->OnFrame(frame);
            }
            bool removed() const {
                std::scoped_lock lock(mutex_);
                return removed_;
            }

        private:
            mutable std::mutex mutex_;
            webrtc::VideoSinkInterface<webrtc::VideoFrame>* sink_ = nullptr;
            bool removed_ = false;
            std::atomic<bool> enabled_{true};
        };
    } // namespace

    TEST(RemoteSinks, CloseWaitsForInFlightAudioAndVideoTapDeliveriesBeforeReturning) {
        auto signaling = webrtc::Thread::Create();
        ASSERT_TRUE(signaling->Start());

        // 1. Audio tap barrier even when RemoveSink does not wait and a shared_ptr ref still lives elsewhere.
        {
            auto track = webrtc::make_ref_counted<UnsynchronizedAudioTrack>();
            std::promise<void> entered;
            std::promise<void> release;
            std::once_flag release_once;
            auto release_gate = [&] { std::call_once(release_once, [&] { release.set_value(); }); };
            auto gate = release.get_future().share();
            std::atomic<bool> finished{false};
            std::atomic<int> calls{0};

            auto sink = std::make_shared<detail::RemoteAudioSink>(
                track,
                [&](DecodedAudioFrameView) {
                    if (++calls == 1) {
                        entered.set_value();
                        gate.wait();
                        finished.store(true);
                    }
                },
                signaling.get());
            // Hold an extra shared_ptr copy (simulating an in-flight signaling_thread task holding weak.lock()).
            auto extra_ref = sink;

            std::array<int16_t, 480> pcm{};
            std::promise<void> close_started;
            std::atomic<bool> close_returned{false};
            std::thread audio_thread;
            std::thread close_thread;
            struct ThreadGuard {
                std::function<void()> release;
                std::thread& close;
                std::thread& deliver;
                ~ThreadGuard() {
                    release();
                    if (close.joinable())
                        close.join();
                    if (deliver.joinable())
                        deliver.join();
                }
            } guard{release_gate, close_thread, audio_thread};

            audio_thread = std::thread([&] { track->deliver_without_lock(pcm.data(), pcm.size()); });
            ASSERT_EQ(entered.get_future().wait_for(3s), std::future_status::ready);

            close_thread = std::thread([&] {
                close_started.set_value();
                sink->close();
                close_returned.store(true);
            });
            ASSERT_EQ(close_started.get_future().wait_for(3s), std::future_status::ready);
            EXPECT_FALSE(test_util::wait_until([&] { return close_returned.load(); }, 100ms));
            EXPECT_TRUE(track->removed());

            release_gate();
            close_thread.join();
            audio_thread.join();
            EXPECT_TRUE(finished.load());
            EXPECT_TRUE(close_returned.load());

            // Subsequent deliveries are ignored even while extra_ref still keeps RemoteAudioSink alive.
            track->deliver_without_lock(pcm.data(), pcm.size());
            EXPECT_EQ(calls.load(), 1);
            sink.reset();
            extra_ref.reset();
        }

        // 2. Video tap barrier even when RemoveSink does not wait for OnFrame.
        {
            auto track = webrtc::make_ref_counted<UnsynchronizedVideoTrack>();
            std::promise<void> entered;
            std::promise<void> release;
            std::once_flag release_once;
            auto release_gate = [&] { std::call_once(release_once, [&] { release.set_value(); }); };
            auto gate = release.get_future().share();
            std::atomic<bool> finished{false};
            std::atomic<int> calls{0};

            auto sink = std::make_unique<detail::RemoteVideoSink>(
                track,
                [&](VideoFrameView) {
                    if (++calls == 1) {
                        entered.set_value();
                        gate.wait();
                        finished.store(true);
                    }
                },
                nullptr);

            auto i420 = webrtc::I420Buffer::Create(4, 4);
            auto frame = webrtc::VideoFrame::Builder().set_video_frame_buffer(i420).set_timestamp_us(1).build();
            std::promise<void> close_started;
            std::atomic<bool> close_returned{false};
            std::thread video_thread;
            std::thread close_thread;
            struct ThreadGuard {
                std::function<void()> release;
                std::thread& close;
                std::thread& deliver;
                ~ThreadGuard() {
                    release();
                    if (close.joinable())
                        close.join();
                    if (deliver.joinable())
                        deliver.join();
                }
            } guard{release_gate, close_thread, video_thread};

            video_thread = std::thread([&] { track->deliver_without_lock(frame); });
            ASSERT_EQ(entered.get_future().wait_for(3s), std::future_status::ready);

            close_thread = std::thread([&] {
                close_started.set_value();
                sink->close();
                close_returned.store(true);
            });
            ASSERT_EQ(close_started.get_future().wait_for(3s), std::future_status::ready);
            EXPECT_FALSE(test_util::wait_until([&] { return close_returned.load(); }, 100ms));
            EXPECT_TRUE(track->removed());

            release_gate();
            close_thread.join();
            video_thread.join();
            EXPECT_TRUE(finished.load());
            EXPECT_TRUE(close_returned.load());

            track->deliver_without_lock(frame);
            EXPECT_EQ(calls.load(), 1);
            sink.reset();
        }

        signaling->Stop();
    }

    TEST(LiveKitMedia, InheritedAvoidHybridTileRollsBackImmediatelyOnUnsupportedCodecWithoutDroppingAudio) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<int> subscription_failures{0};
        LiveKitClient::Callbacks callbacks;
        callbacks.on_subscription_failed = [&](const LiveKitTrack&) { ++subscription_failures; };
        LiveKitClient client(runtime, socket, std::move(callbacks));
        client.set_avoid_hybrid_tile(true);
        client.watch("bob", true);
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));

        // Peer "bob" shares a HYBRIDTILE1 + H264 screen and screen audio.
        livekit::ParticipantInfo bob;
        bob.set_sid("PA_bob");
        bob.set_identity("bob");
        bob.set_state(livekit::ParticipantInfo::ACTIVE);
        auto* screen_video = bob.add_tracks();
        screen_video->set_sid("TR_bob_screen");
        screen_video->set_type(livekit::VIDEO);
        screen_video->set_source(livekit::SCREEN_SHARE);
        screen_video->add_codecs()->set_mime_type("video/HYBRIDTILE1");
        screen_video->add_codecs()->set_mime_type("video/H264");
        auto* screen_audio = bob.add_tracks();
        screen_audio->set_sid("TR_bob_audio");
        screen_audio->set_type(livekit::AUDIO);
        screen_audio->set_source(livekit::SCREEN_SHARE_AUDIO);

        livekit::SignalResponse response;
        auto* join = response.mutable_join();
        join->mutable_participant()->set_sid("PA_me");
        join->set_subscriber_primary(true);
        *join->add_other_participants() = bob;
        socket->receive(response);

        const auto sub_count = [&](const std::string& sid, bool subscribe) {
            int count = 0;
            for (const auto& req : socket->requests()) {
                if (!req.has_subscription() || req.subscription().subscribe() != subscribe)
                    continue;
                for (const auto& item : req.subscription().track_sids()) {
                    if (item == sid)
                        ++count;
                }
            }
            return count;
        };

        ASSERT_TRUE(test_util::wait_until(
            [&] { return sub_count("TR_bob_screen", true) == 1 && sub_count("TR_bob_audio", true) == 1; }));

        // SFU rejects H.264 before any receiver exists -> must roll back and immediately re-subscribe TR_bob_screen
        // without notifying on_subscription_failed or unsubscribing TR_bob_audio.
        response.Clear();
        auto* sub_resp = response.mutable_subscription_response();
        sub_resp->set_track_sid("TR_bob_screen");
        sub_resp->set_err(livekit::SE_CODEC_UNSUPPORTED);
        socket->receive(response);

        ASSERT_TRUE(test_util::wait_until([&] { return sub_count("TR_bob_screen", true) == 2; }));
        EXPECT_EQ(sub_count("TR_bob_screen", false), 0);
        EXPECT_EQ(sub_count("TR_bob_audio", false), 0);
        EXPECT_EQ(subscription_failures.load(), 0);

        // Unwatch + rewatch after rollback preserves the HybridTile rollback decision: a subsequent
        // SE_CODEC_UNSUPPORTED is not intercepted as a second H.264 rollback loop.
        client.watch("bob", false);
        ASSERT_TRUE(test_util::wait_until([&] { return sub_count("TR_bob_screen", false) == 1; }));
        client.watch("bob", true);
        ASSERT_TRUE(test_util::wait_until([&] { return sub_count("TR_bob_screen", true) == 3; }));
        client.disconnect();
    }

    TEST(LiveKitMedia, UnwatchAndRewatchH264StartsFreshTrackedAttemptWithRollback) {
        auto config = test_util::headless_audio_runtime();
        config.audio_routing = WebRtcRuntimeConfig::AudioRouting::Tracks;
        WebRtcRuntime runtime(config);
        auto socket = std::make_shared<Socket>();
        std::atomic<int> subscription_failures{0};
        LiveKitClient::Callbacks callbacks;
        callbacks.on_subscription_failed = [&](const LiveKitTrack&) { ++subscription_failures; };
        LiveKitClient client(runtime, socket, std::move(callbacks));
        client.set_avoid_hybrid_tile(true);
        client.watch("bob", true);
        client.connect("ws://localhost:7880", "token");
        ASSERT_TRUE(socket->wait_open(1));

        livekit::ParticipantInfo bob;
        bob.set_sid("PA_bob");
        bob.set_identity("bob");
        bob.set_state(livekit::ParticipantInfo::ACTIVE);
        auto* screen_video = bob.add_tracks();
        screen_video->set_sid("TR_bob_screen");
        screen_video->set_type(livekit::VIDEO);
        screen_video->set_source(livekit::SCREEN_SHARE);
        screen_video->add_codecs()->set_mime_type("video/HYBRIDTILE1");
        screen_video->add_codecs()->set_mime_type("video/H264");
        auto* screen_audio = bob.add_tracks();
        screen_audio->set_sid("TR_bob_audio");
        screen_audio->set_type(livekit::AUDIO);
        screen_audio->set_source(livekit::SCREEN_SHARE_AUDIO);

        livekit::SignalResponse response;
        auto* join = response.mutable_join();
        join->mutable_participant()->set_sid("PA_me");
        join->set_subscriber_primary(true);
        *join->add_other_participants() = bob;
        socket->receive(response);

        const auto sub_count = [&](const std::string& sid, bool subscribe) {
            int count = 0;
            for (const auto& req : socket->requests()) {
                if (!req.has_subscription() || req.subscription().subscribe() != subscribe)
                    continue;
                for (const auto& item : req.subscription().track_sids()) {
                    if (item == sid)
                        ++count;
                }
            }
            return count;
        };

        ASSERT_TRUE(test_util::wait_until([&] { return sub_count("TR_bob_screen", true) == 1; }));
        // Unwatch clears the H.264 entry; rewatch must create a fresh tracked inherited_h264 entry.
        client.watch("bob", false);
        ASSERT_TRUE(test_util::wait_until([&] { return sub_count("TR_bob_screen", false) == 1; }));
        client.watch("bob", true);
        ASSERT_TRUE(test_util::wait_until([&] { return sub_count("TR_bob_screen", true) == 2; }));

        // SFU rejecting H.264 on the rewatch must roll back cleanly without dropping audio.
        response.Clear();
        auto* sub_resp = response.mutable_subscription_response();
        sub_resp->set_track_sid("TR_bob_screen");
        sub_resp->set_err(livekit::SE_CODEC_UNSUPPORTED);
        socket->receive(response);

        ASSERT_TRUE(test_util::wait_until([&] { return sub_count("TR_bob_screen", true) == 3; }));
        EXPECT_EQ(subscription_failures.load(), 0);
        EXPECT_EQ(sub_count("TR_bob_audio", false), 1); // Only from the explicit unwatch, never from rollback.
        client.disconnect();
    }

} // namespace
