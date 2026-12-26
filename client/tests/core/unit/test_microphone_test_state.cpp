#include "media/audio/microphone/test_state.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <deque>
#include <utility>
#include <vector>

namespace {

    using driscord::media::MicrophoneTestRequests;
    using State = driscord::media::MicrophoneTestState;

    class Requests {
    public:
        uint64_t request(bool on) {
            const auto before = requests_.state();
            const auto id = requests_.request(on);
            queued_.emplace_back(id, on);
            if (requests_.state() != before) {
                reports_.push_back(requests_.state());
            }
            return id;
        }

        State answer(bool opens = true) {
            const auto [id, on] = queued_.front();
            queued_.pop_front();
            if (on) {
                if (requests_.latest(id)) {
                    open(id, opens);
                }
            } else {
                requests_.stopped();
            }
            reports_.push_back(requests_.state());
            return requests_.state();
        }

        void open(uint64_t id, bool opens) {
            if (opens) {
                requests_.opened();
            } else {
                requests_.failed(id);
            }
        }

        [[nodiscard]] const MicrophoneTestRequests& state() const { return requests_; }
        [[nodiscard]] const std::vector<State>& reports() const { return reports_; }

    private:
        MicrophoneTestRequests requests_;
        std::deque<std::pair<uint64_t, bool>> queued_;
        std::vector<State> reports_;
    };

    TEST(MicrophoneTestState, OffUntilAsked) {
        const MicrophoneTestRequests requests;
        EXPECT_EQ(requests.state(), State::Off);
        EXPECT_FALSE(requests.running());
    }

    TEST(MicrophoneTestState, AStartIsStartingAtOnceAndItsAnswerSaysWhetherItRuns) {
        Requests runs;
        runs.request(true);
        EXPECT_EQ(runs.reports(), std::vector{State::Starting});
        EXPECT_FALSE(runs.state().running());
        EXPECT_EQ(runs.answer(), State::On);
        EXPECT_TRUE(runs.state().running());
        EXPECT_EQ(runs.reports(), (std::vector{State::Starting, State::On}));

        Requests fails;
        fails.request(true);
        EXPECT_EQ(fails.answer(false), State::Failed);
        EXPECT_FALSE(fails.state().running());
        EXPECT_EQ(fails.reports(), (std::vector{State::Starting, State::Failed}));
    }

    TEST(MicrophoneTestState, AnOvertakenStartOpensNothing) {
        Requests requests;
        const auto first = requests.request(true);
        const auto second = requests.request(true);
        EXPECT_FALSE(requests.state().latest(first));
        EXPECT_TRUE(requests.state().latest(second));
        EXPECT_EQ(requests.reports(), std::vector{State::Starting}) << "already starting";
        EXPECT_EQ(requests.answer(), State::Starting);
        EXPECT_EQ(requests.answer(), State::On);
        EXPECT_EQ(requests.reports(), (std::vector{State::Starting, State::Starting, State::On}));
    }

    TEST(MicrophoneTestState, AStopOvertakesAStart) {
        Requests requests;
        requests.request(true);
        requests.request(false);
        EXPECT_EQ(requests.state().state(), State::Starting);
        EXPECT_EQ(requests.answer(), State::Starting);
        EXPECT_EQ(requests.answer(), State::Off);
        EXPECT_FALSE(requests.state().running());
        EXPECT_EQ(requests.reports(), (std::vector{State::Starting, State::Starting, State::Off}));
    }

    TEST(MicrophoneTestState, AStartOvertakenWhileItOpensLeavesTheStateToTheStop) {
        MicrophoneTestRequests opened;
        auto start = opened.request(true);
        ASSERT_TRUE(opened.latest(start));
        (void) opened.request(false);
        opened.opened();
        EXPECT_EQ(opened.state(), State::On);
        opened.stopped();
        EXPECT_EQ(opened.state(), State::Off);

        MicrophoneTestRequests failed;
        start = failed.request(true);
        ASSERT_TRUE(failed.latest(start));
        (void) failed.request(false);
        failed.failed(start);
        EXPECT_EQ(failed.state(), State::Starting);
        failed.stopped();
        EXPECT_EQ(failed.state(), State::Off);
    }

    TEST(MicrophoneTestState, AStopFromElsewhereEndsARunningTest) {
        Requests requests;
        requests.request(true);
        ASSERT_EQ(requests.answer(), State::On);
        requests.request(false);
        EXPECT_EQ(requests.state().state(), State::On) << "running until the stop is answered";
        EXPECT_EQ(requests.answer(), State::Off);
        EXPECT_FALSE(requests.state().running());
        EXPECT_EQ(requests.reports(), (std::vector{State::Starting, State::On, State::Off}));
    }

    TEST(MicrophoneTestState, AFailureLastsUntilTheNextRequest) {
        Requests again;
        again.request(true);
        ASSERT_EQ(again.answer(false), State::Failed);
        again.request(true);
        EXPECT_EQ(again.state().state(), State::Starting);
        EXPECT_EQ(again.answer(), State::On);

        Requests stopped;
        stopped.request(true);
        ASSERT_EQ(stopped.answer(false), State::Failed);
        stopped.request(false);
        EXPECT_EQ(stopped.state().state(), State::Failed);
        EXPECT_EQ(stopped.answer(), State::Off);
    }

    TEST(MicrophoneTestState, AStartWhileRunningKeepsItRunning) {
        Requests requests;
        requests.request(true);
        ASSERT_EQ(requests.answer(), State::On);
        requests.request(true);
        EXPECT_EQ(requests.answer(), State::On);
        EXPECT_EQ(requests.reports(), (std::vector{State::Starting, State::On, State::On}));
    }

    TEST(MicrophoneTestState, AStopWithAStartBehindItIsAnsweredStarting) {
        Requests requests;
        requests.request(true);
        ASSERT_EQ(requests.answer(), State::On);
        requests.request(false);
        requests.request(true);
        EXPECT_EQ(requests.state().state(), State::On);
        EXPECT_EQ(requests.answer(), State::Starting);
        EXPECT_FALSE(requests.state().running());
        EXPECT_EQ(requests.answer(), State::On);
    }

} // namespace
