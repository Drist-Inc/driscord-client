#include "media/video/camera/state.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {

    using driscord::media::CameraState;
    using driscord::media::pick_camera_device;
    using State = CameraState::State;
    using Source = CameraState::Source;
    using Request = std::function<Source(CameraState&)>;

    CameraState in(State state) {
        CameraState camera;
        switch (state) {
            case State::Off:
                return camera;
            case State::Previewing:
                (void) camera.open_preview();
                return camera;
            case State::Sending:
                (void) camera.send();
                return camera;
            case State::Failed:
                (void) camera.open_preview();
                (void) camera.fail(driscord::media::CameraFailure::Device);
                return camera;
        }
        ADD_FAILURE() << "unknown state " << static_cast<int>(state);
        return camera;
    }

    struct Step {
        const char* name;
        Request request;
        std::pair<State, Source> from[4];
    };

    TEST(CameraState, EveryRequestInEveryState) {
        constexpr State kStates[]{State::Off, State::Previewing, State::Sending, State::Failed};
        const Step steps[]{
            {"open_preview",
             &CameraState::open_preview,
             {{State::Previewing, Source::Open},
              {State::Previewing, Source::Keep},
              {State::Sending, Source::Keep},
              {State::Previewing, Source::Open}}},
            {"close_preview",
             &CameraState::close_preview,
             {{State::Off, Source::Keep},
              {State::Off, Source::Close},
              {State::Sending, Source::Keep},
              {State::Off, Source::Keep}}},
            {"send",
             &CameraState::send,
             {{State::Sending, Source::Open},
              {State::Sending, Source::Keep},
              {State::Sending, Source::Keep},
              {State::Sending, Source::Open}}},
            {"stop",
             &CameraState::stop,
             {{State::Off, Source::Keep},
              {State::Previewing, Source::Keep},
              {State::Off, Source::Close},
              {State::Failed, Source::Keep}}},
            {"fail",
             [](CameraState& camera) { return camera.fail(driscord::media::CameraFailure::Device); },
             {{State::Off, Source::Keep},
              {State::Failed, Source::Close},
              {State::Off, Source::Close},
              {State::Failed, Source::Keep}}},
            {"choose_device",
             &CameraState::choose_device,
             {{State::Off, Source::Keep},
              {State::Previewing, Source::Reopen},
              {State::Sending, Source::Reopen},
              {State::Previewing, Source::Open}}},
        };
        for (const auto& step : steps) {
            for (size_t i = 0; i < 4; ++i) {
                auto camera = in(kStates[i]);
                ASSERT_EQ(camera.state(), kStates[i]);
                EXPECT_EQ(step.request(camera), step.from[i].second) << step.name << " from " << i;
                EXPECT_EQ(camera.state(), step.from[i].first) << step.name << " from " << i;
            }
        }
    }

    TEST(CameraDevice, TheChosenOneWhileThereElseTheSystemsElseTheFirst) {
        const std::vector<std::string> ids{"a", "b", "c"};
        EXPECT_EQ(pick_camera_device("b", ids, 2), 1u);
        EXPECT_EQ(pick_camera_device("gone", ids, 2), 2u);
        EXPECT_EQ(pick_camera_device("", ids, 2), 2u);
        EXPECT_EQ(pick_camera_device("gone", ids, std::nullopt), 0u);
        EXPECT_EQ(pick_camera_device("gone", ids, 7), 0u);
        EXPECT_EQ(pick_camera_device("a", {}, std::nullopt), std::nullopt);
    }

} // namespace
