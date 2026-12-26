pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Button {
    id: root

    required property App.Session session
    required property App.Media media
    required property App.VideoSinks videoSinks
    required property int channelId
    required property var summary
    hoverEnabled: true
    property bool joined: false
    property bool current: false
    property bool canConnect: false
    readonly property int participantCount: root.summary.participantCount ?? 0
    readonly property string iconUrl: root.summary.iconUrl ?? ""

    signal openRequested()

    objectName: "channelActivityIndicator"
    implicitWidth: chipContent.implicitWidth + Theme.space12
    implicitHeight: Theme.controlHeightCompact
    padding: Theme.space4
    Accessible.name: qsTr("%1, %2 joined").arg(root.summary.appName).arg(root.participantCount)
    Accessible.description: qsTr("Open %1").arg(root.summary.appName)
    onClicked: root.openRequested()

    contentItem: RowLayout {
        id: chipContent
        spacing: Theme.space4

        Image {
            id: serverIcon
            objectName: "activityServerIcon"
            source: root.iconUrl
            sourceSize: Qt.size(28, 28)
            fillMode: Image.PreserveAspectFit
            cache: true
            asynchronous: true
            visible: status === Image.Ready
            Layout.preferredWidth: visible ? 14 : 0
            Layout.preferredHeight: visible ? 14 : 0
        }
        IconBox {
            objectName: "activityFallbackIcon"
            source: "qrc:/icons/server-tag-rocket.svg"
            size: 14
            color: root.current ? Theme.brand : root.joined ? Theme.textNormal : Theme.textMuted
            visible: !root.iconUrl || serverIcon.status !== Image.Ready
            Layout.preferredWidth: visible ? 14 : 0
            Layout.preferredHeight: visible ? 14 : 0
        }
        Text {
            text: root.participantCount
            textFormat: Text.PlainText
            color: root.current ? Theme.textStrong : root.joined ? Theme.textNormal : Theme.textMuted
            font.pixelSize: Theme.fontCaption
        }
    }
    background: Rectangle {
        radius: Theme.radiusControl
        color: root.down ? Theme.bgSelected : root.hovered ? Theme.bgHover : Theme.bgCard
        border.width: root.current ? 1 : root.joined ? 1 : 0
        border.color: root.current ? Theme.brand : Theme.focusRing
    }

    ToolTip {
        id: chipTooltip
        objectName: "channelActivityPreview"
        visible: root.hovered || root.visualFocus
        delay: root.visualFocus ? 0 : 300
        timeout: 0
        width: 280
        margins: Theme.space8
        padding: Theme.space12
        contentItem: ColumnLayout {
            spacing: Theme.space8
            Loader {
                objectName: "activityPreviewLoader"
                visible: root.summary.previewVideo === true && root.canConnect
                active: visible && chipTooltip.visible
                Layout.fillWidth: true
                Layout.preferredHeight: visible ? width * 9 / 16 : 0
                sourceComponent: ActivityPreviewContent {
                    session: root.session
                    media: root.media
                    videoSinks: root.videoSinks
                    channelId: root.channelId
                    serverId: root.session.directory.selectedServerId
                    activityId: root.summary.activityId ?? root.summary.id
                    active: chipTooltip.visible && root.canConnect
                }
            }
            Text {
                id: activityName
                text: root.summary.appName
                textFormat: Text.PlainText
                color: Theme.textStrong
                font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                objectName: "activityPreviewTitle"
                visible: text.trim() !== activityName.text.trim()
                text: root.summary.previewTitle != null && root.summary.previewTitle !== ""
                    ? root.summary.previewTitle
                    : qsTr("Join the activity in this channel")
                textFormat: Text.PlainText
                color: Theme.textStrong
                font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                objectName: "activityPreviewSubtitle"
                visible: root.summary.previewSubtitle != null && root.summary.previewSubtitle !== ""
                text: root.summary.previewSubtitle ?? ""
                textFormat: Text.PlainText
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Text {
                text: qsTr("%1 joined").arg(root.summary.participantCount)
                textFormat: Text.PlainText
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
            }
        }
        background: Rectangle {
            color: Theme.bgFloating
            radius: Theme.radiusControl
            border.width: 1
            border.color: Theme.divider
        }
    }
}
