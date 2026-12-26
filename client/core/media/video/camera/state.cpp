#include "media/video/camera/state.hpp"

#include "utils/log.hpp"

namespace driscord::media {

    CameraState::Source CameraState::open_preview() {
        if (state_ != State::Off && state_ != State::Failed) {
            return Source::Keep;
        }
        state_ = State::Previewing;
        return Source::Open;
    }

    CameraState::Source CameraState::close_preview() {
        const auto before = state_;
        if (before == State::Previewing || before == State::Failed) {
            state_ = State::Off;
        }
        return before == State::Previewing ? Source::Close : Source::Keep;
    }

    CameraState::Source CameraState::send() {
        const bool was_open = open();
        state_ = State::Sending;
        return was_open ? Source::Keep : Source::Open;
    }

    CameraState::Source CameraState::stop() {
        if (state_ != State::Sending) {
            return Source::Keep;
        }
        state_ = State::Off;
        return Source::Close;
    }

    CameraState::Source CameraState::fail(CameraFailure failure) {
        const auto before = state_;
        if (before == State::Previewing) {
            state_ = State::Failed;
            failure_ = CameraFailure::Device;
        } else if (before == State::Sending) {
            state_ = State::Off;
        }
        const auto source = before == State::Previewing || before == State::Sending ? Source::Close : Source::Keep;
        if (state_ == State::Failed) {
            switch (failure) {
                case CameraFailure::Permission:
                case CameraFailure::NoCamera:
                case CameraFailure::Device:
                    failure_ = failure;
                    return source;
            }
            LOG_ERROR() << "Camera: unknown failure " << static_cast<int>(failure);
        }
        return source;
    }

    CameraState::Source CameraState::choose_device() {
        if (state_ == State::Failed) {
            return open_preview();
        }
        return open() ? Source::Reopen : Source::Keep;
    }

    CameraState::State CameraState::state() const { return state_; }

    std::optional<CameraFailure> CameraState::failure() const {
        return state_ == State::Failed ? std::optional(failure_) : std::nullopt;
    }

    bool CameraState::open() const {
        switch (state()) {
            case State::Off:
            case State::Failed:
                return false;
            case State::Previewing:
            case State::Sending:
                return true;
        }
        LOG_ERROR() << "Camera: unknown state " << static_cast<int>(state_);
        return false;
    }

    std::string_view to_string(CameraFailure failure) {
        switch (failure) {
            case CameraFailure::Permission:
                return "permission";
            case CameraFailure::NoCamera:
                return "none";
            case CameraFailure::Device:
                return "device";
        }
        LOG_ERROR() << "Camera: unknown failure " << static_cast<int>(failure);
        return "device";
    }

    std::optional<size_t> pick_camera_device(std::string_view chosen,
                                             std::span<const std::string> ids,
                                             std::optional<size_t> system_default) {
        for (size_t i = 0; !chosen.empty() && i < ids.size(); ++i) {
            if (ids[i] == chosen) {
                return i;
            }
        }
        if (system_default && *system_default < ids.size()) {
            return system_default;
        }
        if (ids.empty()) {
            return std::nullopt;
        }
        return 0;
    }

} // namespace driscord::media
