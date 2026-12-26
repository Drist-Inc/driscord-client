#include "media/audio/microphone/test_state.hpp"

namespace driscord::media {

    uint64_t MicrophoneTestRequests::request(bool on) {
        switch (state()) {
            case MicrophoneTestState::Off:
                state_ = on ? State::Starting : State::Off;
                break;
            case MicrophoneTestState::Failed:
                state_ = on ? State::Starting : State::StoppingFailed;
                break;
            case MicrophoneTestState::Starting:
                state_ = on ? State::Starting : State::StoppingStart;
                break;
            case MicrophoneTestState::On:
                state_ = on ? State::On : State::StoppingOn;
                break;
        }
        return ++requests_;
    }

    bool MicrophoneTestRequests::latest(uint64_t request) const noexcept { return request == requests_; }

    uint64_t MicrophoneTestRequests::latest_request() const noexcept { return requests_; }

    bool MicrophoneTestRequests::requested() const noexcept {
        switch (state_) {
            case State::Starting:
            case State::On:
            case State::Failed:
                return true;
            case State::Off:
            case State::StoppingStart:
            case State::StoppingOn:
            case State::StoppingFailed:
                return false;
        }
        LOG_ERROR() << "Microphone test: unknown state " << static_cast<int>(state_);
        return false;
    }

    void MicrophoneTestRequests::opened() noexcept { state_ = requested() ? State::On : State::StoppingOn; }

    void MicrophoneTestRequests::failed(uint64_t request) noexcept {
        if (latest(request)) {
            state_ = requested() ? State::Failed : State::StoppingFailed;
        }
    }

    void MicrophoneTestRequests::stopped() noexcept { state_ = requested() ? State::Starting : State::Off; }

    MicrophoneTestState MicrophoneTestRequests::state() const noexcept {
        switch (state_) {
            case State::Off:
                return MicrophoneTestState::Off;
            case State::Starting:
            case State::StoppingStart:
                return MicrophoneTestState::Starting;
            case State::On:
            case State::StoppingOn:
                return MicrophoneTestState::On;
            case State::Failed:
            case State::StoppingFailed:
                return MicrophoneTestState::Failed;
        }
        LOG_ERROR() << "Microphone test: unknown state " << static_cast<int>(state_);
        return MicrophoneTestState::Off;
    }

    bool MicrophoneTestRequests::running() const { return state() == MicrophoneTestState::On; }

} // namespace driscord::media
