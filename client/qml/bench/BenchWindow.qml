pragma ComponentBehavior: Bound
import QtQuick
import QtQuick as Quick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Window {
    id: root

    required property App.BenchRunner runner
    required property App.VideoSinks videoSinks

    readonly property bool showsVideo: root.runner.phase === App.BenchPhase.Video
    readonly property bool finished: root.runner.phase === App.BenchPhase.Finished

    title: qsTr("Driscord benchmark")
    color: Theme.callBackground
    width: 1100
    height: 700
    visibility: root.finished ? Window.Windowed : Window.FullScreen

    BenchPattern {
        anchors.fill: parent
        visible: !root.showsVideo && !root.finished
        running: visible
        onPhaseChanged: root.runner.patternUpdated()
    }

    App.FusedVideoOutput {
        id: video

        anchors.fill: parent
        visible: root.showsVideo
        fillMode: App.FusedVideoOutput.PreserveAspectFit
        Component.onCompleted: root.videoSinks.registerSink(root.runner.sinkId, video)
        Component.onDestruction: root.videoSinks.unregisterSink(root.runner.sinkId, video)
    }

    Label {
        visible: !root.finished
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.margins: Theme.space16
        padding: Theme.space8
        text: root.runner.status
        textFormat: Text.PlainText
        color: Theme.textStrong
        font.pixelSize: Theme.fontXl
        background: Rectangle {
            color: Theme.overlayPanel
            radius: Theme.radiusControl
        }
    }

    Rectangle {
        anchors.fill: parent
        visible: root.finished
        color: Theme.bgPrimary

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Theme.space24
            spacing: Theme.space12

            Label {
                Layout.fillWidth: true
                text: root.runner.reportPath.length > 0 ? qsTr("Saved to %1").arg(root.runner.reportPath)
                                                        : qsTr("The report could not be saved")
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: Theme.textNormal
                font.pixelSize: Theme.fontMd
            }

            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                ScrollBar.vertical: DiscordScrollBar {}

                TextArea {
                    readOnly: true
                    selectByMouse: true
                    text: root.runner.results
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.NoWrap
                    font.family: "monospace"
                    font.pixelSize: Theme.fontBody
                    color: Theme.textNormal
                    background: Rectangle {
                        color: Theme.bgSecondary
                        radius: Theme.radiusControl
                    }
                }
            }

            DiscordButton {
                Layout.alignment: Qt.AlignRight
                text: qsTr("Close")
                variant: "neutral"
                onClicked: Qt.quit()
            }
        }
    }

    Instantiator {
        model: Quick.Application.screens

        delegate: Window {
            id: extra

            required property var modelData

            screen: extra.modelData
            color: Theme.callBackground
            visibility: extra.modelData.name !== root.screen.name && !root.showsVideo && !root.finished
                        ? Window.FullScreen : Window.Hidden

            BenchPattern {
                anchors.fill: parent
                running: extra.visible
            }
        }
    }
}
