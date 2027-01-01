pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Call call
    property bool active: true
    property bool compact: true
    property string key: ""
    property bool outgoing: stats.outgoing
    property real maximumWidth: parent ? parent.width : preferredWidth
    property real maximumHeight: parent ? parent.height : preferredHeight
    readonly property real preferredWidth: Theme.dp(root.outgoing ? 360 : (root.compact ? 280 : 320))
    readonly property real preferredHeight: Math.max(Theme.dp(root.outgoing ? 270 : (root.compact ? 252 : 284)), statsContent.implicitHeight + Theme.space8 * 2)
    readonly property color overlayMutedText: Theme.paletteColor("dark", "textNormal")
    readonly property StreamStats stats: StreamStats {
        call: root.call
        key: root.key
        active: root.visible
    }

    width: Math.max(0, Math.min(Platform.isMobile ? Theme.dp(280) : root.preferredWidth, root.maximumWidth))
    height: Math.max(0, Math.min(root.preferredHeight, root.maximumHeight))
    radius: Theme.cornerRadius(Theme.radiusSurface)
    color: Theme.classicChrome ? Theme.classicCrtBg : Theme.overlayPanel
    border.color: Theme.overlayBorder
    border.width: Theme.classicChrome ? 0 : Theme.popupOutlineWidth
    visible: active

    ClassicBevel {
        anchors.fill: parent
        visible: Theme.classicChrome
        raised: false
    }

    component StatLine: RowLayout {
        id: line
        property string label: ""
        property string value: ""
        Layout.fillWidth: true
        spacing: Theme.space12
        Text {
            objectName: "statLabel"
            textFormat: Text.PlainText
            text: line.label
            color: root.overlayMutedText
            font.pixelSize: Theme.fontXs
            elide: Text.ElideRight
            Layout.minimumWidth: 0
            Layout.maximumWidth: Math.max(0, statsContent.width * 0.65)
        }
        Text {
            objectName: "statValue"
            textFormat: Text.PlainText
            text: line.value
            color: Theme.textOnAccent
            font.pixelSize: Theme.fontXs
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideRight
            Layout.fillWidth: true
            Layout.minimumWidth: 0
        }
        HoverHandler {
            id: hover
        }
        Loader {
            active: hover.hovered && line.value !== ""
            sourceComponent: PlainToolTip {
                parent: line
                visible: true
                text: line.value
            }
        }
    }

    Flickable {
        id: statsViewport
        objectName: "streamStatsScroll"
        anchors {
            fill: parent
            margins: Theme.space8
        }
        contentWidth: width
        contentHeight: statsContent.implicitHeight
        flickableDirection: Flickable.VerticalFlick
        interactive: contentHeight > height
        boundsBehavior: Flickable.DragAndOvershootBounds
        clip: true

        ScrollBar.vertical: DiscordScrollBar {
            id: statsScrollBar
            policy: statsViewport.contentHeight > statsViewport.height ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
        }

        ColumnLayout {
            id: statsContent
            width: statsViewport.width - (statsScrollBar.reservesSpace ? statsScrollBar.width + Theme.space4 : 0)
            height: Math.max(implicitHeight, statsViewport.height)
            spacing: Theme.space4

        RowLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            Text {
                text: root.outgoing ? qsTr("YOUR STREAM") : qsTr("STREAM")
                color: Theme.textOnAccent
                font {
                    pixelSize: Theme.fontXs
                    bold: true
                }
            }
            Text {
                objectName: "measuredKbps"
                textFormat: Text.PlainText
                text: qsTr("%1 kbps").arg(root.stats.measuredKbps)
                color: Theme.classicChrome ? Theme.classicCrtPrimary : Theme.greenForPalette("contrast")
                horizontalAlignment: Text.AlignRight
                elide: Text.ElideRight
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                font {
                    family: Theme.classicChrome ? Theme.displayNameFontFamily("monospace") : ""
                    pixelSize: root.compact ? Theme.fontXxs : Theme.fontXs
                    bold: true
                }
            }
            DiscordButton {
                objectName: "copyStreamStatsButton"
                compact: true
                variant: "neutral"
                text: qsTr("Copy")
                font.pixelSize: Theme.fontXs
                implicitHeight: Theme.space24
                leftPadding: Theme.space8
                rightPadding: Theme.space8
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Copy stream statistics")
                Accessible.name: ToolTip.text
                onClicked: root.stats.copyToClipboard(root.outgoing)
            }
        }

        LineChart {
            visible: !root.outgoing
            objectName: "delayChart"
            samples: root.stats.history
            series: [
                {
                    key: "videoTarget",
                    color: Theme.brand
                },
                {
                    key: "videoActual",
                    color: Theme.yellow
                },
                {
                    key: "audioActual",
                    color: Theme.green
                }
            ]
            minimumMax: 80
            scaleStep: 50
            capacity: root.stats.historyLength
            backgroundColor: Theme.chartBackground
            gridColor: Theme.overlayGrid
            labelColor: root.overlayMutedText
            labelStyle: "max"
            unit: qsTr("ms")
            Layout.fillWidth: true
            Layout.preferredHeight: root.compact ? 36 : 52
        }

        ColumnLayout {
            spacing: Theme.space2
            Layout.fillWidth: true

            StatLine {
                objectName: "videoDelays"
                visible: !root.outgoing
                label: qsTr("V jitter buffer / target")
                value: root.stats.delays(root.stats.videoActualDelayMs, root.stats.videoTargetDelayMs)
            }
            StatLine {
                objectName: "audioDelays"
                visible: !root.outgoing
                label: qsTr("A jitter buffer / target")
                value: root.stats.delays(root.stats.audioActualDelayMs, root.stats.audioTargetDelayMs)
            }
            StatLine {
                objectName: "videoLossDrops"
                visible: !root.outgoing
                label: qsTr("V loss / drop - s⁻¹")
                value: root.stats.rates(root.stats.videoPacketsLostPerSecond, root.stats.videoFramesDroppedPerSecond)
            }
            StatLine {
                objectName: "audioConcealLoss"
                visible: !root.outgoing
                label: qsTr("A conceal / loss - s⁻¹")
                value: root.stats.rates(root.stats.audioConcealedSamplesPerSecond, root.stats.audioPacketsLostPerSecond)
            }
            StatLine {
                objectName: "receivedVideoResolution"
                visible: !root.outgoing
                label: qsTr("Received size")
                value: root.stats.videoResolution
            }
            StatLine {
                objectName: "decodedVideoResolution"
                visible: !root.outgoing
                label: qsTr("Decoded size")
                value: root.stats.decodedResolution
            }
            StatLine {
                objectName: "receivedVideoFrames"
                visible: !root.outgoing
                readonly property bool hasBufferOutput: root.stats.videoBufferOutputFps >= 0
                label: hasBufferOutput ? qsTr("V buffer out / decode FPS") : qsTr("V receive / decode FPS")
                value: root.stats.rates(hasBufferOutput ? root.stats.videoBufferOutputFps : root.stats.videoFramesReceivedPerSecond,
                                        root.stats.videoFramesDecodedPerSecond)
            }
            StatLine {
                objectName: "videoFrames"
                visible: !root.outgoing
                label: qsTr("V keyframes - s⁻¹")
                value: root.stats.videoFramesDecodedPerSecond >= 0 ? root.stats.videoKeyFramesPerSecond.toFixed(1) : "--"
            }
            StatLine {
                objectName: "videoDecoder"
                label: qsTr("Local decoder")
                value: root.stats.videoDecoder || "--"
                visible: !root.outgoing
            }
            StatLine {
                objectName: "videoDecodeTime"
                label: qsTr("Decode time")
                value: root.stats.decodeMs >= 0 ? qsTr("%1 ms/frame").arg(root.stats.decodeMs.toFixed(2)) : "--"
                visible: !root.outgoing
            }
            StatLine {
                objectName: "packets"
                label: qsTr("V / A packets - s⁻¹")
                value: root.stats.rates(root.stats.videoPacketsPerSecond, root.stats.audioPacketsPerSecond)
            }
            StatLine {
                objectName: "videoCodec"
                label: qsTr("Codec")
                value: root.stats.videoCodec || "--"
            }
            StatLine {
                objectName: "videoEncoder"
                visible: root.outgoing
                label: qsTr("Encoder")
                value: root.stats.videoEncoder || "--"
            }
            StatLine {
                objectName: "videoAcceleration"
                visible: root.outgoing
                label: qsTr("Encoding")
                value: root.stats.videoEncoder === "" ? "--" : (root.stats.hardwareEncoder ? qsTr("GPU (hardware)") : qsTr("CPU (software)"))
            }
            StatLine {
                objectName: "videoSourceResolution"
                visible: root.outgoing
                label: qsTr("Capture / FPS")
                value: root.stats.sourceResolution + " / " + root.stats.sourceFps.toFixed(1)
            }
            StatLine {
                objectName: "videoResolution"
                visible: root.outgoing
                label: qsTr("Encoded size / FPS")
                value: root.stats.videoResolution + " / " + root.stats.videoFps.toFixed(1)
            }
            StatLine {
                objectName: "videoLimitation"
                visible: root.outgoing
                label: qsTr("Limitation")
                value: root.stats.videoSending ? root.stats.videoLimitation : qsTr("No video frames sent")
            }
            StatLine {
                objectName: "videoEncodedFrames"
                visible: root.outgoing
                label: qsTr("Encoded / sent - s⁻¹")
                value: root.stats.rates(root.stats.framesEncodedPerSecond, root.stats.framesSentPerSecond)
            }
            StatLine {
                objectName: "videoEncodeTime"
                visible: root.outgoing
                label: qsTr("Encoding time")
                value: qsTr("%1 ms/frame").arg(root.stats.encodeMs.toFixed(2))
            }
            StatLine {
                objectName: "videoTargetBitrate"
                visible: root.outgoing
                label: qsTr("Target bitrate")
                value: qsTr("%1 kbps").arg(root.stats.targetKbps.toFixed(0))
            }
        }
        }
    }
}
