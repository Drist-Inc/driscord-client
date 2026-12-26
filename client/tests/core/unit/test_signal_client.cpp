#include "signaling/signal_client.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>

namespace {
    using namespace std::chrono_literals;
    using Client = signaling::SignalClient;
    using Event = std::variant<livekit::SignalResponse, Client::Closed>;

    template<typename T>
    concept HasDescriptor = requires { T::descriptor(); };

    class Attempt {
    public:
        std::string url;
        std::string token;
        SignalingSocket::Handlers handlers;
        std::atomic<int> closed{0};

        bool send(const std::string& payload) {
            livekit::SignalRequest request;
            EXPECT_TRUE(request.ParseFromString(payload));
            {
                std::scoped_lock lock(mutex_);
                sent_.push_back(std::move(request));
            }
            changed_.notify_all();
            return true;
        }

        std::vector<livekit::SignalRequest> sent() const {
            std::scoped_lock lock(mutex_);
            return sent_;
        }

        bool wait_sent(std::size_t count) const {
            std::unique_lock lock(mutex_);
            return changed_.wait_for(lock, 5s, [&] { return sent_.size() >= count; });
        }

        void receive(const livekit::SignalResponse& response) const {
            handlers.on_binary(response.SerializeAsString());
        }

        void join(int interval = 0, int timeout = 0) const {
            handlers.on_open();
            livekit::SignalResponse response;
            response.mutable_join()->mutable_participant()->set_sid("PA_me");
            response.mutable_join()->set_ping_interval(interval);
            response.mutable_join()->set_ping_timeout(timeout);
            receive(response);
        }

    private:
        mutable std::mutex mutex_;
        mutable std::condition_variable changed_;
        std::vector<livekit::SignalRequest> sent_;
    };

    class Socket final : public SignalingSocket {
    public:
        bool refuse = false;
        bool fail_send = false;

        std::expected<void, std::string>
        open(const std::string& url, const std::string& token, Handlers handlers) override {
            auto attempt = std::make_shared<Attempt>();
            attempt->url = url;
            attempt->token = token;
            attempt->handlers = std::move(handlers);
            {
                std::scoped_lock lock(mutex_);
                attempts_.push_back(std::move(attempt));
            }
            changed_.notify_all();
            if (refuse) {
                return std::unexpected("open refused");
            }
            return {};
        }

        bool send(const std::string& payload) override {
            const auto attempt = current();
            return !fail_send && attempt && attempt->send(payload);
        }
        void close() override {
            if (const auto attempt = current()) {
                ++attempt->closed;
            }
        }

        std::shared_ptr<Attempt> current() const {
            std::scoped_lock lock(mutex_);
            return attempts_.empty() ? nullptr : attempts_.back();
        }

        std::shared_ptr<Attempt> wait_open(std::size_t count = 1) const {
            std::unique_lock lock(mutex_);
            if (!changed_.wait_for(lock, 5s, [&] { return attempts_.size() >= count; })) {
                return {};
            }
            return attempts_.at(count - 1);
        }

    private:
        mutable std::mutex mutex_;
        mutable std::condition_variable changed_;
        std::vector<std::shared_ptr<Attempt>> attempts_;
    };

    class Heard {
    public:
        void add(Event event) {
            {
                std::scoped_lock lock(mutex_);
                events_.push_back(std::move(event));
                threads_.push_back(std::this_thread::get_id());
            }
            changed_.notify_all();
        }

        bool wait(std::size_t count) const {
            std::unique_lock lock(mutex_);
            return changed_.wait_for(lock, 5s, [&] { return events_.size() >= count; });
        }

        Client::Callbacks listener() {
            return {
                .on_response = [this](std::uint64_t, livekit::SignalResponse response) { add(std::move(response)); },
                .on_closed = [this](std::uint64_t, Client::Closed closed) { add(closed); }};
        }

        std::vector<Event> events() const {
            std::scoped_lock lock(mutex_);
            return events_;
        }

        std::vector<std::thread::id> threads() const {
            std::scoped_lock lock(mutex_);
            return threads_;
        }

    private:
        mutable std::mutex mutex_;
        mutable std::condition_variable changed_;
        std::vector<Event> events_;
        std::vector<std::thread::id> threads_;
    };

    TEST(LiveKitCodec, KeyRequestsAndResponsesRoundTripWithLiteRuntime) {
        static_assert(std::is_base_of_v<google::protobuf::MessageLite, livekit::SignalRequest>);
        static_assert(!HasDescriptor<livekit::SignalRequest>);
        static_assert(!HasDescriptor<google::protobuf::Timestamp>);
        std::vector<livekit::SignalRequest> requests(8);
        requests[0].mutable_offer()->set_sdp("publisher offer");
        requests[1].mutable_answer()->set_sdp("subscriber answer");
        requests[2].mutable_trickle()->set_candidateinit(R"({"candidate":"candidate:1"})");
        requests[2].mutable_trickle()->set_target(livekit::SUBSCRIBER);
        requests[3].mutable_add_track()->set_cid("camera");
        requests[3].mutable_add_track()->set_source(livekit::CAMERA);
        requests[3].mutable_add_track()->add_layers()->set_quality(livekit::HIGH);
        requests[4].mutable_subscription()->add_track_sids("TR_1");
        requests[4].mutable_subscription()->set_subscribe(true);
        requests[5].mutable_track_setting()->set_priority(1);
        requests[6].mutable_leave()->set_action(livekit::LeaveRequest::RESUME);
        requests[7].mutable_ping_req()->set_timestamp(123456789);
        for (const auto& request : requests) {
            const auto payload = signaling::encode_signal(request);
            ASSERT_TRUE(payload);
            livekit::SignalRequest decoded;
            ASSERT_TRUE(decoded.ParseFromString(*payload));
            EXPECT_EQ(decoded.message_case(), request.message_case());
            EXPECT_EQ(decoded.SerializeAsString(), request.SerializeAsString());
        }

        std::vector<livekit::SignalResponse> responses(13);
        responses[0].mutable_join()->mutable_room()->set_sid("RM_1");
        responses[0].mutable_join()->add_other_participants()->set_identity("peer");
        responses[0].mutable_join()->add_ice_servers()->set_credential("secret");
        responses[0].mutable_join()->set_sif_trailer(std::string("\0\xff\0", 3));
        responses[1].mutable_offer()->set_sdp("offer");
        responses[2].mutable_answer()->set_sdp("answer");
        responses[3].mutable_trickle()->set_final(true);
        responses[4].mutable_update()->add_participants()->set_sid("PA_1");
        responses[5].mutable_track_published()->mutable_track()->set_sid("TR_1");
        responses[6].mutable_stream_state_update()->add_stream_states()->set_state(livekit::PAUSED);
        responses[7].mutable_subscribed_quality_update()->add_subscribed_codecs()->set_codec("vp8");
        responses[8].mutable_speakers_changed()->add_speakers()->set_active(true);
        responses[9].mutable_leave()->set_reason(livekit::SERVER_SHUTDOWN);
        responses[9].mutable_leave()->set_action(livekit::LeaveRequest::RECONNECT);
        responses[10].mutable_reconnect()->set_last_message_seq(17);
        responses[11].mutable_pong_resp()->set_last_ping_timestamp(123456789);
        responses[12].set_refresh_token("new-token");
        for (const auto& response : responses) {
            const auto decoded = signaling::decode_signal(response.SerializeAsString());
            ASSERT_TRUE(decoded);
            EXPECT_EQ(decoded->message_case(), response.message_case());
            EXPECT_EQ(decoded->SerializeAsString(), response.SerializeAsString());
        }
        EXPECT_FALSE(signaling::encode_signal({}));
        EXPECT_FALSE(signaling::decode_signal(std::string("\x0a\x80", 2)));
        EXPECT_FALSE(signaling::decode_signal(std::string(16 * 1024 * 1024 + 1, '\0')));
    }

    TEST(SignalClient, ConnectParametersAndTypedEventsAreDeliveredInOrderOffTheSocketThread) {
        auto socket = std::make_shared<Socket>();
        Heard heard;
        Client client(socket, heard.listener());
        client.join("https://livekit.test/prefix/", "private.jwt", 0);
        const auto attempt = socket->wait_open();
        ASSERT_TRUE(attempt);
        EXPECT_TRUE(attempt->url.starts_with("wss://livekit.test/prefix/rtc?auto_subscribe=0&sdk=cpp&version="));
        EXPECT_TRUE(attempt->url.ends_with("&protocol=17"));
        EXPECT_EQ(attempt->url.find("private.jwt"), std::string::npos);
        EXPECT_EQ(attempt->url.find("token"), std::string::npos);
        EXPECT_EQ(attempt->token, "private.jwt");

        std::thread::id socket_thread;
        std::thread server([&] {
            socket_thread = std::this_thread::get_id();
            attempt->join();
            livekit::SignalResponse response;
            response.mutable_offer()->set_sdp("offer");
            attempt->receive(response);
            response.mutable_answer()->set_sdp("answer");
            attempt->receive(response);
            response.mutable_trickle()->set_target(livekit::SUBSCRIBER);
            attempt->receive(response);
            response.mutable_update()->add_participants()->set_sid("PA_other");
            attempt->receive(response);
            response.mutable_track_published()->set_cid("camera");
            attempt->receive(response);
            response.mutable_stream_state_update()->add_stream_states()->set_state(livekit::PAUSED);
            attempt->receive(response);
            response.mutable_subscribed_quality_update()->set_track_sid("TR_camera");
            attempt->receive(response);
            response.mutable_speakers_changed()->add_speakers()->set_sid("PA_other");
            attempt->receive(response);
            heard.wait(9);
        });
        server.join();
        ASSERT_TRUE(heard.wait(9));
        const auto events = heard.events();
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(0)).join().participant().sid(), "PA_me");
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(1)).offer().sdp(), "offer");
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(2)).answer().sdp(), "answer");
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(3)).trickle().target(), livekit::SUBSCRIBER);
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(4)).update().participants(0).sid(), "PA_other");
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(5)).track_published().cid(), "camera");
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(6)).stream_state_update().stream_states(0).state(),
                  livekit::PAUSED);
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(7)).subscribed_quality_update().track_sid(), "TR_camera");
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(8)).speakers_changed().speakers(0).sid(), "PA_other");
        for (auto thread : heard.threads()) {
            EXPECT_EQ(thread, heard.threads().front());
            EXPECT_NE(thread, socket_thread);
            EXPECT_NE(thread, std::this_thread::get_id());
        }
        livekit::SignalRequest request;
        request.mutable_offer()->set_sdp("outbound");
        client.send(request);
        ASSERT_TRUE(attempt->wait_sent(1));
        EXPECT_EQ(attempt->sent().at(0).offer().sdp(), "outbound");
    }

    TEST(SignalClient, DiagnosticsIdentifyTransportClosureWithoutLoggingCredentialsOrPayloads) {
        testing::internal::CaptureStdout();
        const auto exercise = [] {
            auto socket = std::make_shared<Socket>();
            Heard heard;
            Client client(socket, heard.listener());
            client.join("wss://sensitive-host.test", "sensitive-original-token", 0);
            const auto attempt = socket->wait_open();
            ASSERT_TRUE(attempt);
            attempt->join();
            ASSERT_TRUE(heard.wait(1));

            livekit::SignalRequest request;
            request.mutable_offer()->set_sdp("sensitive-outbound-sdp");
            client.send(request);
            ASSERT_TRUE(attempt->wait_sent(1));
            livekit::SignalResponse response;
            response.set_refresh_token("sensitive-refreshed-token");
            attempt->receive(response);
            attempt->handlers.on_error("sensitive-error-with-token-and-url");
            ASSERT_TRUE(heard.wait(2));
            EXPECT_EQ(std::get<Client::Closed>(heard.events().back()).reason, Client::Closed::Reason::Transport);
        };
        exercise();
        const auto logs = testing::internal::GetCapturedStdout();
        EXPECT_NE(logs.find("event=closed reason=transport state=connected"), std::string::npos);
        EXPECT_NE(logs.find("last_rx_age_ms="), std::string::npos);
        EXPECT_NE(logs.find("rtt_ms="), std::string::npos);
        EXPECT_EQ(logs.find("sensitive-"), std::string::npos);
    }

    TEST(SignalClient, DisconnectSendsLeaveAndIgnoresLateCallbacksAcrossReconnectAndDestruction) {
        auto socket = std::make_shared<Socket>();
        Heard heard;
        auto client = std::make_unique<Client>(socket, heard.listener());
        client->join("ws://livekit.test/rtc/", "token", 0);
        const auto first = socket->wait_open();
        ASSERT_TRUE(first);
        EXPECT_EQ(first->url.find("/rtc/rtc"), std::string::npos);
        first->join();
        ASSERT_TRUE(heard.wait(1));
        client->disconnect();
        ASSERT_TRUE(heard.wait(2));
        EXPECT_EQ(first->sent().size(), 1U);
        EXPECT_TRUE(first->sent().at(0).has_leave());
        EXPECT_EQ(first->sent().at(0).leave().reason(), livekit::CLIENT_INITIATED);
        EXPECT_EQ(std::get<Client::Closed>(heard.events().at(1)).reason, Client::Closed::Reason::Local);
        EXPECT_EQ(first->closed, 1);
        first->join();
        first->handlers.on_error("late");
        first->handlers.on_closed();
        client->join("ws://livekit.test", "token2", 0);
        const auto second = socket->wait_open(2);
        ASSERT_TRUE(second);
        first->join();
        second->join();
        ASSERT_TRUE(heard.wait(3));
        client->disconnect();
        ASSERT_TRUE(heard.wait(4));
        client.reset();
        first->join();
        second->join();
        second->handlers.on_closed();
        EXPECT_EQ(heard.events().size(), 4U);
    }

    TEST(SignalClient, DestructionRightAfterDisconnectStillSendsTheLeave) {
        auto socket = std::make_shared<Socket>();
        Heard heard;
        auto client = std::make_unique<Client>(socket, heard.listener());
        client->join("ws://livekit.test", "token", 0);
        const auto attempt = socket->wait_open();
        ASSERT_TRUE(attempt);
        attempt->join();
        ASSERT_TRUE(heard.wait(1));
        client->disconnect();
        client.reset();
        ASSERT_EQ(attempt->sent().size(), 1U);
        EXPECT_TRUE(attempt->sent().at(0).has_leave());
    }

    TEST(SignalClient, ServerLeavePreservesActionAndReasonAndClosesOnlyOnce) {
        for (const auto action :
             {livekit::LeaveRequest::DISCONNECT, livekit::LeaveRequest::RESUME, livekit::LeaveRequest::RECONNECT}) {
            auto socket = std::make_shared<Socket>();
            Heard heard;
            Client client(socket, heard.listener());
            client.join("wss://livekit.test", "token", 0);
            const auto attempt = socket->wait_open();
            ASSERT_TRUE(attempt);
            attempt->join();
            livekit::SignalResponse response;
            response.mutable_leave()->set_action(action);
            response.mutable_leave()->set_reason(livekit::SERVER_SHUTDOWN);
            attempt->receive(response);
            attempt->handlers.on_closed();
            ASSERT_TRUE(heard.wait(3));
            EXPECT_EQ(std::get<livekit::SignalResponse>(heard.events().at(1)).leave().action(), action);
            EXPECT_EQ(std::get<livekit::SignalResponse>(heard.events().at(1)).leave().reason(),
                      livekit::SERVER_SHUTDOWN);
            EXPECT_EQ(std::get<Client::Closed>(heard.events().at(2)).reason, Client::Closed::Reason::ServerLeave);
            EXPECT_TRUE(attempt->sent().empty());
            EXPECT_EQ(attempt->closed, 1);
        }
    }

    TEST(SignalClient, MigrationReconnectKeepsControlAndHeartbeatUntilLocalDisconnect) {
        auto socket = std::make_shared<Socket>();
        Heard heard;
        Client client(socket, heard.listener());
        client.join("wss://livekit.test", "token", 0);
        const auto attempt = socket->wait_open();
        ASSERT_TRUE(attempt);
        attempt->join(1, 5);
        livekit::SignalResponse response;
        response.mutable_leave()->set_reason(livekit::MIGRATION);
        response.mutable_leave()->set_action(livekit::LeaveRequest::RECONNECT);
        attempt->receive(response);
        response.mutable_offer()->set_sdp("new screen");
        attempt->receive(response);
        ASSERT_TRUE(heard.wait(3));
        ASSERT_EQ(attempt->closed, 0);
        const auto events = heard.events();
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(1)).leave().reason(), livekit::MIGRATION);
        EXPECT_EQ(std::get<livekit::SignalResponse>(events.at(2)).offer().sdp(), "new screen");

        ASSERT_TRUE(attempt->wait_sent(1));
        EXPECT_TRUE(attempt->sent().front().has_ping_req());
        livekit::SignalRequest answer;
        answer.mutable_answer()->set_sdp("screen answer");
        client.send(std::move(answer));
        client.disconnect();
        ASSERT_TRUE(heard.wait(4));
        const auto sent = attempt->sent();
        ASSERT_GE(sent.size(), 3U);
        EXPECT_TRUE(
            std::ranges::any_of(sent, [](const auto& request) { return request.answer().sdp() == "screen answer"; }));
        EXPECT_EQ(sent.back().leave().reason(), livekit::CLIENT_INITIATED);
        EXPECT_EQ(std::get<Client::Closed>(heard.events().back()).reason, Client::Closed::Reason::Local);
        EXPECT_EQ(attempt->closed, 1);
    }

    TEST(SignalClient, MigrationBeforeJoinOrWithoutReconnectRemainsTerminal) {
        for (const bool joined : {false, true}) {
            auto socket = std::make_shared<Socket>();
            Heard heard;
            Client client(socket, heard.listener());
            client.join("wss://livekit.test", "token", 0);
            const auto attempt = socket->wait_open();
            ASSERT_TRUE(attempt);
            if (joined)
                attempt->join();
            livekit::SignalResponse response;
            response.mutable_leave()->set_reason(livekit::MIGRATION);
            response.mutable_leave()->set_action(joined ? livekit::LeaveRequest::DISCONNECT
                                                        : livekit::LeaveRequest::RECONNECT);
            attempt->receive(response);
            ASSERT_TRUE(heard.wait(joined ? 3 : 2));
            EXPECT_EQ(std::get<Client::Closed>(heard.events().back()).reason, Client::Closed::Reason::ServerLeave);
            EXPECT_EQ(attempt->closed, 1);
        }
    }

    TEST(SignalClient, ResumeUsesNewTokenAndRetainsHeartbeatSettings) {
        auto socket = std::make_shared<Socket>();
        Heard heard;
        std::promise<void> refresh_notified;
        auto refreshed_future = refresh_notified.get_future();
        auto callbacks = heard.listener();
        callbacks.on_token_refreshed = [&](uint64_t attempt, std::string token) {
            EXPECT_EQ(attempt, 0U);
            EXPECT_EQ(token, "next.jwt");
            refresh_notified.set_value();
        };
        Client client(socket, std::move(callbacks));
        client.join("wss://livekit.test", "first.jwt", 0);
        const auto first = socket->wait_open();
        ASSERT_TRUE(first);
        first->join(1, 3);
        ASSERT_TRUE(heard.wait(1));
        livekit::SignalResponse refreshed;
        refreshed.set_refresh_token("next.jwt");
        first->receive(refreshed);
        ASSERT_EQ(refreshed_future.wait_for(3s), std::future_status::ready);
        first->handlers.on_closed();
        ASSERT_TRUE(heard.wait(2));
        client.resume("PA_/&", 0, livekit::RR_PUBLISHER_FAILED);
        const auto second = socket->wait_open(2);
        ASSERT_TRUE(second);
        EXPECT_TRUE(second->url.ends_with("&reconnect=1&sid=PA_%2F%26&reconnect_reason=2"));
        EXPECT_EQ(second->token, "next.jwt");
        EXPECT_EQ(second->url.find("jwt"), std::string::npos);
        livekit::SignalResponse response;
        response.mutable_reconnect()->set_last_message_seq(42);
        second->receive(response);
        ASSERT_TRUE(heard.wait(3));
        EXPECT_EQ(std::get<livekit::SignalResponse>(heard.events().at(2)).reconnect().last_message_seq(), 42U);
        ASSERT_TRUE(second->wait_sent(1));
        EXPECT_TRUE(second->sent().at(0).has_ping_req());
    }

    TEST(SignalClient, PingPongContinuesWhileListenerIsBlockedThenTimesOutOnSilence) {
        auto socket = std::make_shared<Socket>();
        Heard heard;
        std::promise<void> unblock;
        const auto released = unblock.get_future().share();
        Client client(socket,
                      {.on_response =
                           [&](std::uint64_t, livekit::SignalResponse response) {
                               const bool joined = response.has_join();
                               heard.add(std::move(response));
                               if (joined) {
                                   released.wait();
                               }
                           },
                       .on_closed = [&](std::uint64_t, Client::Closed closed) { heard.add(closed); }});
        struct Release {
            std::promise<void>& promise;
            ~Release() { promise.set_value(); }
        } release{unblock};
        client.join("ws://livekit.test", "token", 0);
        const auto attempt = socket->wait_open();
        ASSERT_TRUE(attempt);
        attempt->join(1, 2);
        ASSERT_TRUE(heard.wait(1));
        for (std::size_t n = 1; n <= 3; ++n) {
            ASSERT_TRUE(attempt->wait_sent(n));
            const auto request = attempt->sent().at(n - 1);
            ASSERT_TRUE(request.has_ping_req());
            EXPECT_GT(request.ping_req().timestamp(), 0);
            livekit::SignalResponse response;
            response.mutable_pong_resp()->set_last_ping_timestamp(request.ping_req().timestamp());
            response.mutable_pong_resp()->set_timestamp(request.ping_req().timestamp() + 5);
            attempt->receive(response);
            EXPECT_EQ(attempt->closed, 0);
        }
        const auto deadline = std::chrono::steady_clock::now() + 4s;
        while (attempt->closed == 0 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(10ms);
        }
        EXPECT_EQ(attempt->closed, 1);
        EXPECT_EQ(heard.events().size(), 1U);
    }

    TEST(SignalClient, UnansweredPingReportsTimeoutAndCannotBeRevivedByLatePong) {
        auto socket = std::make_shared<Socket>();
        Heard heard;
        Client client(socket, heard.listener());
        client.join("ws://livekit.test", "token", 0);
        const auto attempt = socket->wait_open();
        ASSERT_TRUE(attempt);
        attempt->join(1, 2);
        ASSERT_TRUE(attempt->wait_sent(1));
        ASSERT_TRUE(heard.wait(2));
        EXPECT_EQ(std::get<Client::Closed>(heard.events().at(1)).reason, Client::Closed::Reason::Timeout);
        livekit::SignalResponse response;
        response.mutable_pong_resp()->set_last_ping_timestamp(attempt->sent().front().ping_req().timestamp());
        attempt->receive(response);
        client.join("ws://livekit.test", "token", 0);
        const auto second = socket->wait_open(2);
        ASSERT_TRUE(second);
        second->join();
        ASSERT_TRUE(heard.wait(3));
        EXPECT_EQ(attempt->sent().size(), 1U);
    }

    TEST(SignalClient, RejectsUnsafeInputsAndMalformedFramesWithoutLeakingCredentials) {
        for (const auto& url : {"wss://host?access_token=secret",
                                "wss://user:secret@host",
                                "wss://host/#fragment",
                                "ws:///",
                                "file://host"}) {
            auto socket = std::make_shared<Socket>();
            Heard heard;
            Client client(socket, heard.listener());
            client.join(url, "token", 0);
            ASSERT_TRUE(heard.wait(1));
            EXPECT_FALSE(socket->current());
            EXPECT_EQ(std::get<Client::Closed>(heard.events().front()).reason, Client::Closed::Reason::Protocol);
        }
        for (const std::string token : {"", "token\r\nInjected: value"}) {
            auto socket = std::make_shared<Socket>();
            Heard heard;
            Client client(socket, heard.listener());
            client.join("wss://host", token, 0);
            ASSERT_TRUE(heard.wait(1));
            EXPECT_FALSE(socket->current());
        }
        auto socket = std::make_shared<Socket>();
        Heard heard;
        Client client(socket, heard.listener());
        client.join("ws://livekit.test", "token", 0);
        const auto attempt = socket->wait_open();
        ASSERT_TRUE(attempt);
        attempt->handlers.on_binary(std::string("\x0a\x80", 2));
        ASSERT_TRUE(heard.wait(1));
        EXPECT_EQ(std::get<Client::Closed>(heard.events().front()).reason, Client::Closed::Reason::Protocol);
    }

    TEST(SignalClient, OpenAndSendFailuresAndHttpRejectionAreReportedAsynchronously) {
        for (int scenario = 0; scenario < 3; ++scenario) {
            auto socket = std::make_shared<Socket>();
            socket->refuse = scenario == 0;
            socket->fail_send = scenario == 1;
            Heard heard;
            Client client(socket, heard.listener());
            client.join("ws://livekit.test", "token", 0);
            const auto attempt = socket->wait_open();
            ASSERT_TRUE(attempt);
            if (scenario == 1) {
                attempt->join();
                ASSERT_TRUE(heard.wait(1));
                livekit::SignalRequest request;
                request.mutable_offer()->set_sdp("offer");
                client.send(request);
            } else if (scenario == 2) {
                attempt->handlers.on_rejected(401);
                attempt->handlers.on_error("unauthorized");
                attempt->handlers.on_closed();
            }
            ASSERT_TRUE(heard.wait(scenario == 1 ? 2 : 1));
            const auto closed = std::get<Client::Closed>(heard.events().back());
            EXPECT_EQ(closed.reason, Client::Closed::Reason::Transport);
            EXPECT_EQ(closed.http_status, scenario == 2 ? std::optional(401) : std::nullopt);
            EXPECT_NE(heard.threads().back(), std::this_thread::get_id());
        }
    }

    TEST(SignalClient, RejectsResumeWithoutAJoinAndInvalidHeartbeatSettings) {
        auto socket = std::make_shared<Socket>();
        Heard heard;
        Client client(socket, heard.listener());
        client.resume("PA_me", 0);
        ASSERT_TRUE(heard.wait(1));
        EXPECT_FALSE(socket->current());
        std::size_t count = 1;
        for (const auto [interval, timeout] : {std::pair{-1, 2}, std::pair{1, -2}, std::pair{0, 2}, std::pair{1, 0}}) {
            client.join("ws://livekit.test", "token", 0);
            const auto attempt = socket->wait_open(count);
            ASSERT_TRUE(attempt);
            attempt->join(interval, timeout);
            ASSERT_TRUE(heard.wait(++count));
            EXPECT_EQ(std::get<Client::Closed>(heard.events().back()).reason, Client::Closed::Reason::Protocol);
        }
    }
} // namespace
