import QtQuick
import QtQuick.Effects
import driscord

MultiEffect {
    id: effect
    required property url imageUrl
    autoPaddingEnabled: false
    maskEnabled: true
    maskThresholdMin: 0.5
    maskSource: Image {
        source: effect.imageUrl
        smooth: false
        visible: false
    }
}
