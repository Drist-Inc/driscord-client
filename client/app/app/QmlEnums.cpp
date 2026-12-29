#include "app/QmlEnums.h"

#include "utils/log.hpp"

namespace QmlTileKind {
    static_assert(static_cast<int>(Participant) == static_cast<int>(driscord::call::TileKind::Participant));
    static_assert(static_cast<int>(Stream) == static_cast<int>(driscord::call::TileKind::Stream));

    Value fromCore(driscord::call::TileKind kind) {
        switch (kind) {
            case driscord::call::TileKind::Participant:
                return Participant;
            case driscord::call::TileKind::Stream:
                return Stream;
        }
        LOG_ERROR() << "[qml-enums] unknown TileKind " << static_cast<int>(kind);
        return Participant;
    }

    driscord::call::TileKind toCore(Value kind) {
        switch (kind) {
            case Participant:
                return driscord::call::TileKind::Participant;
            case Stream:
                return driscord::call::TileKind::Stream;
        }
        LOG_ERROR() << "[qml-enums] unknown QmlTileKind " << static_cast<int>(kind);
        return driscord::call::TileKind::Participant;
    }
} // namespace QmlTileKind

namespace QmlMicrophoneTest {
    static_assert(static_cast<int>(Off) == static_cast<int>(driscord::media::MicrophoneTestState::Off));
    static_assert(static_cast<int>(Starting) == static_cast<int>(driscord::media::MicrophoneTestState::Starting));
    static_assert(static_cast<int>(On) == static_cast<int>(driscord::media::MicrophoneTestState::On));
    static_assert(static_cast<int>(Failed) == static_cast<int>(driscord::media::MicrophoneTestState::Failed));

    Value fromCore(driscord::media::MicrophoneTestState state) {
        switch (state) {
            case driscord::media::MicrophoneTestState::Off:
                return Off;
            case driscord::media::MicrophoneTestState::Starting:
                return Starting;
            case driscord::media::MicrophoneTestState::On:
                return On;
            case driscord::media::MicrophoneTestState::Failed:
                return Failed;
        }
        LOG_ERROR() << "[qml-enums] unknown MicrophoneTestState " << static_cast<int>(state);
        return Off;
    }
} // namespace QmlMicrophoneTest

namespace QmlCameraState {
    static_assert(static_cast<int>(Off) == static_cast<int>(driscord::media::camera::State::Off));
    static_assert(static_cast<int>(Previewing) == static_cast<int>(driscord::media::camera::State::Previewing));
    static_assert(static_cast<int>(Sending) == static_cast<int>(driscord::media::camera::State::Sending));
    static_assert(static_cast<int>(Failed) == static_cast<int>(driscord::media::camera::State::Failed));

    Value fromCore(driscord::media::camera::State state) {
        switch (state) {
            case driscord::media::camera::State::Off:
                return Off;
            case driscord::media::camera::State::Previewing:
                return Previewing;
            case driscord::media::camera::State::Sending:
                return Sending;
            case driscord::media::camera::State::Failed:
                return Failed;
        }
        LOG_ERROR() << "[qml-enums] unknown camera::State " << static_cast<int>(state);
        return Off;
    }
} // namespace QmlCameraState

namespace QmlVideoBitrateMode {
    static_assert(static_cast<int>(Adaptive) == static_cast<int>(driscord::media::VideoBitrateMode::Adaptive));
    static_assert(static_cast<int>(Static) == static_cast<int>(driscord::media::VideoBitrateMode::Static));

    Value fromCore(driscord::media::VideoBitrateMode mode) {
        switch (mode) {
            case driscord::media::VideoBitrateMode::Adaptive:
                return Adaptive;
            case driscord::media::VideoBitrateMode::Static:
                return Static;
        }
        LOG_ERROR() << "[qml-enums] unknown VideoBitrateMode " << static_cast<int>(mode);
        return Static;
    }

    driscord::media::VideoBitrateMode toCore(Value mode) {
        switch (mode) {
            case Adaptive:
                return driscord::media::VideoBitrateMode::Adaptive;
            case Static:
                return driscord::media::VideoBitrateMode::Static;
        }
        LOG_ERROR() << "[qml-enums] unknown QmlVideoBitrateMode " << static_cast<int>(mode);
        return driscord::media::kDefaultVideoBitrateMode;
    }
} // namespace QmlVideoBitrateMode

namespace QmlScreenEncoder {
    using Encoder = driscord::media::ScreenEncoder;
    static_assert(static_cast<int>(Automatic) == static_cast<int>(Encoder::Automatic));
    static_assert(static_cast<int>(H264) == static_cast<int>(Encoder::H264));
    static_assert(static_cast<int>(HybridTile) == static_cast<int>(Encoder::HybridTile));
    static_assert(static_cast<int>(Av1) == static_cast<int>(Encoder::Av1));

    Value fromCore(Encoder encoder) {
        switch (encoder) {
            case Encoder::Automatic:
                return Automatic;
            case Encoder::H264:
                return H264;
            case Encoder::HybridTile:
                return HybridTile;
            case Encoder::Av1:
                return Av1;
        }
        LOG_ERROR() << "[qml-enums] unknown ScreenEncoder " << static_cast<int>(encoder);
        return Automatic;
    }

    Encoder toCore(Value encoder) {
        switch (encoder) {
            case Automatic:
                return Encoder::Automatic;
            case H264:
                return Encoder::H264;
            case HybridTile:
                return Encoder::HybridTile;
            case Av1:
                return Encoder::Av1;
        }
        LOG_ERROR() << "[qml-enums] unknown QmlScreenEncoder " << static_cast<int>(encoder);
        return driscord::media::kDefaultScreenEncoder;
    }
} // namespace QmlScreenEncoder

namespace QmlBenchPhase {
    static_assert(static_cast<int>(Pattern) == static_cast<int>(driscord::media::BenchPhase::Pattern));
    static_assert(static_cast<int>(Video) == static_cast<int>(driscord::media::BenchPhase::Video));
    static_assert(static_cast<int>(Finished) == static_cast<int>(driscord::media::BenchPhase::Finished));

    Value fromCore(driscord::media::BenchPhase phase) {
        switch (phase) {
            case driscord::media::BenchPhase::Pattern:
                return Pattern;
            case driscord::media::BenchPhase::Video:
                return Video;
            case driscord::media::BenchPhase::Finished:
                return Finished;
        }
        LOG_ERROR() << "[qml-enums] unknown BenchPhase " << static_cast<int>(phase);
        return Pattern;
    }
} // namespace QmlBenchPhase

namespace QmlUpdateState {
    static_assert(static_cast<int>(Disabled) == static_cast<int>(driscord::update::UpdateState::Disabled));
    static_assert(static_cast<int>(Idle) == static_cast<int>(driscord::update::UpdateState::Idle));
    static_assert(static_cast<int>(Checking) == static_cast<int>(driscord::update::UpdateState::Checking));
    static_assert(static_cast<int>(UpToDate) == static_cast<int>(driscord::update::UpdateState::UpToDate));
    static_assert(static_cast<int>(UpdateAvailable) ==
                  static_cast<int>(driscord::update::UpdateState::UpdateAvailable));
    static_assert(static_cast<int>(Downloading) == static_cast<int>(driscord::update::UpdateState::Downloading));
    static_assert(static_cast<int>(Verifying) == static_cast<int>(driscord::update::UpdateState::Verifying));
    static_assert(static_cast<int>(Extracting) == static_cast<int>(driscord::update::UpdateState::Extracting));
    static_assert(static_cast<int>(ReadyToApply) == static_cast<int>(driscord::update::UpdateState::ReadyToApply));
    static_assert(static_cast<int>(Applying) == static_cast<int>(driscord::update::UpdateState::Applying));
    static_assert(static_cast<int>(Error) == static_cast<int>(driscord::update::UpdateState::Error));

    Value fromCore(driscord::update::UpdateState state) {
        switch (state) {
            case driscord::update::UpdateState::Disabled:
                return Disabled;
            case driscord::update::UpdateState::Idle:
                return Idle;
            case driscord::update::UpdateState::Checking:
                return Checking;
            case driscord::update::UpdateState::UpToDate:
                return UpToDate;
            case driscord::update::UpdateState::UpdateAvailable:
                return UpdateAvailable;
            case driscord::update::UpdateState::Downloading:
                return Downloading;
            case driscord::update::UpdateState::Verifying:
                return Verifying;
            case driscord::update::UpdateState::Extracting:
                return Extracting;
            case driscord::update::UpdateState::ReadyToApply:
                return ReadyToApply;
            case driscord::update::UpdateState::Applying:
                return Applying;
            case driscord::update::UpdateState::Error:
                return Error;
        }
        LOG_ERROR() << "[qml-enums] unknown UpdateState " << static_cast<int>(state);
        return Error;
    }
} // namespace QmlUpdateState
