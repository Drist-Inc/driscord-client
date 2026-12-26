pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import QtQuick.Layouts
import driscord
import driscord as App

// Discord's voice connection popout: a small card above the voice panel,
// closed by Escape, a click elsewhere or the signal button again.
DiscordPopup {
    id: root

    required property App.Call call
    readonly property string connectionRegion: root.call.connected ? root.call.stats.connectionRegion ?? "" : ""
    readonly property string roomRegion: root.call.stats.voiceServerRegion ?? ""

    focus: true
    padding: Theme.space12
    transformOrigin: Popup.Bottom
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

    background: Rectangle {
        color: Theme.popup
        border.color: Theme.popupBorder
        border.width: Theme.popupOutlineWidth
        radius: Theme.radiusSurface
        layer.enabled: GraphicsInfo.api !== GraphicsInfo.Software
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowColor: Theme.dropShadow
            shadowBlur: 0.8
            shadowOpacity: 0.5
            shadowVerticalOffset: 4
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.space8

        Text {
            text: qsTr("Voice connection")
            color: Theme.textStrong
            elide: Text.ElideRight
            Layout.fillWidth: true
            font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
        }

        Rectangle {
            color: Theme.bgTertiary
            radius: Theme.radiusControl
            Layout.fillWidth: true
            Layout.preferredHeight: 72

            LineChart {
                samples: root.call.stats.rttHistory
                series: [{ key: "rtt", color: Theme.brand }]
                minimumMax: 50
                scaleStep: 20
                skipNegative: false
                anchors { fill: parent; margins: Theme.space8 }
            }
        }

        ColumnLayout {
            spacing: Theme.space2
            Layout.fillWidth: true
            Repeater {
                model: [
                    qsTr("Average latency"),
                    qsTr("Last latency"),
                    qsTr("Incoming voices"),
                    qsTr("Packets lost")
                ]
                delegate: StatRow {
                    required property int index
                    required property string modelData
                    label: modelData
                    alignRight: true
                    value: [root.msText(root.call.stats.avgRttMs), root.msText(root.call.stats.lastRttMs),
                            root.call.stats.remoteVoiceTracks, root.call.stats.packetsLost][index]
                    valueColor: index === 3 && root.call.stats.packetsLost > 0 ? Theme.yellow : Theme.textStrong
                }
            }
            StatRow {
                objectName: "connectionServer"
                label: qsTr("Connection region")
                alignRight: true
                value: {
                    if (!root.call.connected)
                        return "-";
                    return Theme.serverRegionLabel(root.connectionRegion, root.call.stats.connectionRegionName ?? "",
                        root.call.stats.connectionServerIndex ?? 0)
                        || root.call.stats.connectionServerName || "-";
                }
                valueIconSource: root.call.connected ? root.call.stats.connectionRegionFlag ?? "" : ""
                valueColor: Theme.textStrong
            }

            StatRow {
                objectName: "voiceServer"
                label: qsTr("Room region")
                alignRight: true
                value: Theme.serverRegionLabel(root.roomRegion, root.call.stats.voiceServerRegionName ?? "", 0) || "-"
                valueIconSource: root.call.stats.voiceServerRegionFlag ?? ""
                valueColor: Theme.textStrong
            }

            StatRow {
                objectName: "screenEncoder"
                label: qsTr("Stream encoder")
                alignRight: true
                visible: root.call.stats.screenEncoder !== ""
                value: root.call.stats.screenEncoder === "" ? "" : root.call.stats.screenEncoder + (root.call.stats.screenEncoderHardware ? qsTr(" (hardware)") : qsTr(" (software)"))
                valueColor: Theme.textStrong
            }
        }

        Divider { Layout.fillWidth: true }

        Text {
            wrapMode: Text.WordWrap
            text: qsTr("If latency exceeds 250 ms the audio may stutter. If issues persist, disconnect and try again.")
            color: Theme.textFaint
            font.pixelSize: Theme.fontSm
            Layout.fillWidth: true
        }

        Text {
            wrapMode: Text.WordWrap
            text: qsTr("Encrypted in transit (DTLS-SRTP) between you and the server")
            color: Theme.green
            font.pixelSize: Theme.fontSm
            Layout.fillWidth: true
        }
    }

    function msText(value) {
        return value >= 0 ? qsTr("%1 ms").arg(value) : "-"
    }
}
