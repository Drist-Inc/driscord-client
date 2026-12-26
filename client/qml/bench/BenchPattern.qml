pragma ComponentBehavior: Bound
import QtQuick
import driscord

Rectangle {
    id: root

    property bool running: true
    property real phase: 0
    readonly property int lineHeight: Theme.fontBody * 2
    readonly property int pageLines: Math.ceil(root.height / root.lineHeight) + 1

    color: Theme.bgPrimary
    clip: true

    NumberAnimation on phase {
        running: root.running
        from: 0
        to: 1
        duration: 6000
        easing.type: Easing.Linear
        loops: Animation.Infinite
    }

    Column {
        id: lines

        width: root.width
        y: -root.phase * root.pageLines * root.lineHeight

        Repeater {
            model: root.pageLines * 2

            delegate: Text {
                required property int index

                width: lines.width
                height: root.lineHeight
                leftPadding: Theme.space16
                verticalAlignment: Text.AlignVCenter
                textFormat: Text.PlainText
                font.family: "monospace"
                font.pixelSize: Theme.fontBody
                color: index % 4 === 0 ? Theme.linkText : index % 3 === 0 ? Theme.green : Theme.textNormal
                text: (index % root.pageLines) + "  frame.encode(buffer, rtp_timestamp, key); // "
                      + "the quick brown fox jumps over the lazy dog 0123456789"
            }
        }
    }

    Rectangle {
        width: root.width / 5
        height: root.height / 4
        radius: Theme.radiusSurface
        color: Theme.brand
        x: (root.width - width) * (0.5 + 0.5 * Math.sin(root.phase * 2 * Math.PI))
        y: (root.height - height) * (0.5 + 0.5 * Math.cos(root.phase * 4 * Math.PI))
    }

    Rectangle {
        width: root.width / 7
        height: width
        radius: width / 2
        color: Theme.fuchsia
        x: (root.width - width) * root.phase
        y: (root.height - height) * (0.5 + 0.5 * Math.sin(root.phase * 6 * Math.PI))
    }
}
