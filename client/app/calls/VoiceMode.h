#pragma once
#include <QObject>
#include <QtQml/qqmlregistration.h>

namespace VoiceMode {
    Q_NAMESPACE
    QML_ELEMENT

    enum Value
    {
        Active,
        Muted,
        Deafened,
    };
    Q_ENUM_NS(Value)

} // namespace VoiceMode
