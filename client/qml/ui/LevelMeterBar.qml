pragma ComponentBehavior: Bound
import QtQuick
import driscord

Item {
    id: root

    property real level: from
    property real from: -100
    property real to: 0
    property int segments: 40
    property bool sending: false

    readonly property int litSegments: Math.round(
        Math.max(0, Math.min(1, (level - from) / (to - from))) * segments)

    implicitWidth: 320
    implicitHeight: 24
    clip: true

    Rectangle {
        anchors.fill: parent
        visible: Theme.classicChrome
        color: Theme.classicCrtBg

        ClassicBevel {
            anchors.fill: parent
            raised: false
        }
    }

    Row {
        id: row
        anchors {
            fill: parent
            margins: Theme.classicChrome ? 3 : 0
        }
        spacing: row.width > 0 && root.segments > 1
            ? Math.min(Theme.space4, Math.max(1, Math.floor((row.width - root.segments) / (root.segments - 1))))
            : Theme.space4

        Repeater {
            model: root.segments
            delegate: Rectangle {
                required property int index
                readonly property real ratio: root.segments > 1 ? index / (root.segments - 1) : 0
                width: Math.max(1, (row.width - row.spacing * (root.segments - 1)) / root.segments)
                height: row.height
                radius: Theme.classicChrome ? 0 : Math.min(width / 2, Theme.radiusSmall)
                color: {
                    if (Theme.classicChrome) {
                        if (index >= root.litSegments)
                            return Theme.classicLedOff;
                        if (ratio >= 0.86)
                            return Theme.classicCrtCrit;
                        if (ratio >= 0.68)
                            return Theme.classicCrtWarn;
                        return Theme.classicCrtPrimary;
                    }
                    return index < root.litSegments ? (root.sending ? Theme.green : Theme.yellow)
                                                    : Theme.neutral;
                }
            }
        }
    }
}
