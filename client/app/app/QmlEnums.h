#pragma once

#include "call/enums.hpp"
#include "media/enums.hpp"
#include "update/enums.hpp"

#include <QObject>
#include <QtQml/qqmlregistration.h>

namespace QmlTileKind {
    Q_NAMESPACE
    QML_NAMED_ELEMENT(TileKind)

    enum Value
    {
        Participant,
        Stream,
    };
    Q_ENUM_NS(Value)

    [[nodiscard]] Value fromCore(driscord::call::TileKind kind);
    [[nodiscard]] driscord::call::TileKind toCore(Value kind);
} // namespace QmlTileKind

namespace QmlMicrophoneTest {
    Q_NAMESPACE
    QML_NAMED_ELEMENT(MicrophoneTest)

    enum Value
    {
        Off,
        Starting,
        On,
        Failed,
    };
    Q_ENUM_NS(Value)

    [[nodiscard]] Value fromCore(driscord::media::MicrophoneTestState state);
} // namespace QmlMicrophoneTest

namespace QmlCameraState {
    Q_NAMESPACE
    QML_NAMED_ELEMENT(CameraState)

    enum Value
    {
        Off,
        Previewing,
        Sending,
        Failed,
    };
    Q_ENUM_NS(Value)

    [[nodiscard]] Value fromCore(driscord::media::camera::State state);
} // namespace QmlCameraState

namespace QmlVideoBitrateMode {
    Q_NAMESPACE
    QML_NAMED_ELEMENT(VideoBitrateMode)

    enum Value
    {
        Adaptive,
        Static,
    };
    Q_ENUM_NS(Value)

    [[nodiscard]] Value fromCore(driscord::media::VideoBitrateMode mode);
    [[nodiscard]] driscord::media::VideoBitrateMode toCore(Value mode);
} // namespace QmlVideoBitrateMode

namespace QmlScreenEncoder {
    Q_NAMESPACE
    QML_NAMED_ELEMENT(ScreenEncoder)

    enum Value
    {
        Automatic,
        H264,
        HybridTile,
        Av1,
    };
    Q_ENUM_NS(Value)

    [[nodiscard]] Value fromCore(driscord::media::ScreenEncoder encoder);
    [[nodiscard]] driscord::media::ScreenEncoder toCore(Value encoder);
} // namespace QmlScreenEncoder

namespace QmlBenchPhase {
    Q_NAMESPACE
    QML_NAMED_ELEMENT(BenchPhase)

    enum Value
    {
        Pattern,
        Video,
        Finished,
    };
    Q_ENUM_NS(Value)

    [[nodiscard]] Value fromCore(driscord::media::BenchPhase phase);
} // namespace QmlBenchPhase

namespace QmlUpdateState {
    Q_NAMESPACE
    QML_NAMED_ELEMENT(UpdateState)

    enum Value
    {
        Disabled,
        Idle,
        Checking,
        UpToDate,
        UpdateAvailable,
        Downloading,
        Verifying,
        Extracting,
        ReadyToApply,
        Applying,
        Error,
    };
    Q_ENUM_NS(Value)

    [[nodiscard]] Value fromCore(driscord::update::UpdateState state);
} // namespace QmlUpdateState
