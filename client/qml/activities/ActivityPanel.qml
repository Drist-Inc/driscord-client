pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Activities activities
    required property App.ActivitySession session
    required property App.Session clientSession
    required property App.Media media
    required property App.VideoSinks videoSinks
    property real headerInset: 0
    property string returnText: qsTr("Return to call")
    property bool canDock: false
    property bool docked: false
    signal dockRequested()
    signal pictureInPictureRequested()
    signal returnFromPictureInPictureRequested()

    objectName: "activityPanel"
    color: Theme.bgPrimary
    radius: docked ? Theme.radiusSurface : 0
    border.color: docked ? Theme.divider : "transparent"
    MouseArea { anchors.fill: parent; onWheel: wheel => wheel.accepted = true }

    Connections {
        target: root.session
        function onPictureInPictureRequested() { root.pictureInPictureRequested() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.navigationHeaderHeight
            Layout.leftMargin: Theme.space16
            Layout.rightMargin: Theme.space16 + root.headerInset
            spacing: root.docked ? Theme.space4 : Theme.space12

            Text {
                text: root.session.appName
                textFormat: Text.PlainText
                color: Theme.textStrong
                font { pixelSize: Theme.fontMd; bold: true }
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                objectName: "activityParticipantCount"
                textFormat: Text.PlainText
                visible: !root.docked
                text: root.session.connected
                    ? qsTr("%1 joined").arg(root.session.participantCount)
                    : qsTr("Connecting…")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
            ActivityAudioButton {
                activities: root.activities
                session: root.session
            }
            IconButton {
                objectName: "switchActivityButton"
                visible: !root.docked
                icon.source: "qrc:/icons/plus.svg"
                iconColor: Theme.textMuted
                enabled: root.activities.available && !root.activities.pending
                ToolTip.visible: hovered || visualFocus
                ToolTip.text: qsTr("Add activity")
                Accessible.name: ToolTip.text
                onClicked: root.activities.showPicker()
            }
            IconButton {
                objectName: "dockActivityButton"
                visible: root.canDock
                icon.source: root.docked ? "qrc:/icons/maximize.svg" : "qrc:/icons/minimize.svg"
                ToolTip.visible: hovered || visualFocus
                ToolTip.text: root.docked ? qsTr("Expand activity") : qsTr("Show beside map")
                Accessible.name: ToolTip.text
                onClicked: root.dockRequested()
            }
            IconButton {
                id: closeActivityButton
                visible: root.docked
                icon.source: "qrc:/icons/x.svg"
                Accessible.name: root.returnText
                onClicked: root.activities.minimize()
                Loader {
                    active: (closeActivityButton.hovered || closeActivityButton.visualFocus) && root.returnText !== ""
                    sourceComponent: PlainToolTip {
                        parent: closeActivityButton
                        visible: true
                        text: root.returnText
                    }
                }
            }
            DiscordButton {
                objectName: "minimizeActivityButton"
                visible: !root.docked
                text: root.returnText
                variant: "neutral"
                compact: true
                onClicked: root.activities.minimize()
            }
            DiscordButton {
                objectName: "leaveActivityButton"
                visible: !root.docked
                text: qsTr("Leave activity")
                variant: "danger"
                compact: true
                onClicked: root.session.leave()
            }
        }

        Banner {
            Layout.fillWidth: true
            color: Theme.danger
            visible: root.session.error !== ""
            text: root.session.error
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Repeater {
                model: root.session.bridge ? [root.session.bridge] : []
                delegate: ActivityHost {
                    required property App.ActivityBridge modelData
                    session: root.session
                    bridge: modelData
                    clientSession: root.clientSession
                    media: root.media
                    videoSinks: root.videoSinks
                    onReturnFromPictureInPictureRequested: root.returnFromPictureInPictureRequested()
                    anchors.fill: parent
                }
            }
        }
    }
}
