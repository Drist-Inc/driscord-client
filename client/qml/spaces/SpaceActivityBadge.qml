pragma ComponentBehavior: Bound
import QtQuick
import driscord

Rectangle {
    id: root
    property var marks: []
    objectName: "spaceActivityBadge"
    width: content.width + 16
    height: content.height + 12
    radius: 14
    color: Theme.bgFloating
    border.color: Theme.divider

    Column {
        id: content
        anchors.centerIn: parent
        spacing: 4
        Grid {
            anchors.horizontalCenter: parent.horizontalCenter
            columns: 6
            spacing: 3
            Repeater {
                model: root.marks.filter(m => m.sides > 0)
                Item {
                    id: token
                    required property var modelData
                    required property int index
                    width: 32; height: 32
                    opacity: modelData.dimmed ? 0.48 : 1
                    Canvas {
                        anchors.fill: parent
                        onPaint: {
                            const ctx = getContext("2d")
                            const sides = Math.max(3, token.modelData.sides)
                            ctx.reset()
                            ctx.beginPath()
                            for (let i = 0; i < sides; ++i) {
                                const a = i * Math.PI * 2 / sides - Math.PI / 2
                                ctx.lineTo(16 + 16 * Math.cos(a), 16 + 16 * Math.sin(a))
                            }
                            ctx.closePath()
                            ctx.fillStyle = token.modelData.color
                            ctx.fill()
                            ctx.strokeStyle = Qt.alpha(Theme.textOnAccent, 0.5)
                            ctx.stroke()
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: token.modelData.sides === 3 ? 2 : 0
                        text: token.modelData.label
                        textFormat: Text.PlainText
                        font { pixelSize: 13; bold: true }
                        color: Theme.textOnAccent
                    }
                    SequentialAnimation {
                        running: true
                        PauseAnimation { duration: token.index * 24 }
                        ParallelAnimation {
                            NumberAnimation { target: token; property: "rotation"; from: -210; to: 0; duration: 410; easing.type: Easing.OutCubic }
                            NumberAnimation { target: token; property: "scale"; from: 0; to: 1; duration: 410; easing.type: Easing.OutBack }
                        }
                    }
                }
            }
        }
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 4
            Repeater {
                model: root.marks.filter(m => m.sides === 0)
                Rectangle {
                    id: caption
                    required property var modelData
                    width: Math.max(30, value.implicitWidth + 12)
                    height: 22
                    radius: 7
                    color: modelData.color
                    Text {
                        id: value
                        anchors.centerIn: parent
                        text: caption.modelData.label
                        textFormat: Text.PlainText
                        font { pixelSize: 14; bold: true }
                        color: Theme.textOnAccent
                    }
                }
            }
        }
    }
}
