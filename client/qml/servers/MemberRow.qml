pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Item {
    id: memberRow

    required property App.AvatarTint avatarTint

    required property string key
    property int userId: -1
    required property string label
    required property string avatarUrl
    property string displayNameStyle: ""
    property string displayNameFont: ""
    property string displayNameColor: ""
    required property int voice
    required property bool streaming
    required property bool camera
    required property bool speaking
    required property bool isYou
    property string detail: ""
    property bool activityParticipant: false
    property bool inCall: false
    property bool voiceDisconnected: false
    property bool streamPreviewEnabled: true
    readonly property bool streamHovered: memberRow.streaming && streamPreviewEnabled && rowHover.hovered

    signal menuRequested(real x, real y)
    signal profileRequested()
    signal streamPreviewRequested()

    objectName: "memberRow"
    implicitHeight: Theme.memberHeight

    Component.onCompleted: {
        if (!Theme.simpleAppearance && !Theme.reducedMotion)
            fadeIn.start();
    }
    NumberAnimation {
        id: fadeIn
        target: memberRow
        property: "opacity"
        from: 0
        to: 1
        duration: Theme.animNormal
        easing.type: Theme.easeStandard
    }

    HoverHandler { id: rowHover }

    Rectangle {
        anchors { fill: parent; leftMargin: Theme.space24; rightMargin: Theme.space16 }
        radius: Theme.cornerRadius(Theme.radiusControl)
        color: rowHover.hovered ? Theme.bgHover : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
    }

    MouseArea {
        id: rowPointer
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onClicked: (mouse) => {
            if (mouse.button === Qt.LeftButton) {
                const point = livePill.mapFromItem(rowPointer, mouse.x, mouse.y)
                const padding = Math.max(0, (Theme.controlHeight + Theme.space4 - livePill.width) / 2)
                if (Platform.isMobile && memberRow.streaming && memberRow.streamPreviewEnabled
                        && point.x >= -padding && point.x < livePill.width + padding)
                    memberRow.streamPreviewRequested()
                else
                    memberRow.profileRequested()
            } else if (memberRow.inCall || memberRow.accountUserId() > 0)
                memberRow.menuRequested(mouse.x, mouse.y)
        }
        onPressAndHold: (mouse) => {
            if (memberRow.inCall || memberRow.accountUserId() > 0)
                memberRow.menuRequested(mouse.x, mouse.y)
        }
    }

    RowLayout {
        spacing: Theme.space8
        anchors { fill: parent; leftMargin: Theme.space32 + Theme.space4; rightMargin: Theme.space16 + Theme.space12 }
        AvatarBox {
            objectName: "voiceMemberAvatar"
            avatarTint: memberRow.avatarTint
            size: Theme.space24
            displayName: memberRow.label
            avatarUrl: memberRow.avatarUrl
            speaking: memberRow.speaking
        }
        SelectableLabel {
            id: nickname
            objectName: "memberNickname"
            selectionKey: memberRow.key
            activateImmediately: true
            onActivated: memberRow.profileRequested()
            onPressAndHold: (x, y) => memberRow.openMenu(nickname, x, y)
            onContextMenuRequested: (x, y) => memberRow.openMenu(nickname, x, y)
            text: memberRow.label
            textFormat: Text.PlainText
            color: memberRow.voiceDisconnected ? Theme.textMuted
                : memberRow.inCall || rowHover.hovered ? Theme.textStrong : Theme.textNormal
            decoration: Theme.displayNameDecoration(memberRow.displayNameStyle, memberRow.displayNameFont, memberRow.displayNameColor)
            compactDecoration: true
            surfaceColor: Theme.bgPrimary
            font.pixelSize: Theme.fontBody
            font.weight: nickname.decoration && !Theme.simpleAppearance ? Font.DemiBold : Font.Normal
            elide: Text.ElideRight
            Layout.fillWidth: true
            Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
        }
        SelectableLabel {
            id: detailLabel
            objectName: "memberDetail"
            selectionKey: memberRow.key
            activateImmediately: true
            onActivated: memberRow.profileRequested()
            onPressAndHold: (x, y) => memberRow.openMenu(detailLabel, x, y)
            onContextMenuRequested: (x, y) => memberRow.openMenu(detailLabel, x, y)
            visible: memberRow.detail.length > 0
            text: memberRow.detail
            textFormat: Text.PlainText
            color: Theme.textFaint
            font.pixelSize: Theme.fontCaption
            elide: Text.ElideRight
            Layout.maximumWidth: memberRow.width * 0.38
        }
        IconBox {
            objectName: "memberCameraIcon"
            visible: memberRow.camera
            source: "qrc:/icons/video.svg"
            color: Theme.textMuted
            size: 16
        }
        LivePill {
            id: livePill
            objectName: "memberLivePill"
            visible: memberRow.streaming
        }
        IconBox {
            objectName: "memberDeafenedIcon"
            visible: memberRow.voice === App.VoiceMode.Deafened
            source: "qrc:/icons/headphones-off.svg"
            color: Theme.red
            size: 16
        }
        IconBox {
            objectName: "memberMutedIcon"
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            // Deafened is muted too, as the self panel shows it.
            visible: memberRow.voice !== App.VoiceMode.Active
            source: "qrc:/icons/mic-off.svg"
            color: Theme.red
            size: 16
        }
        IconBox {
            objectName: "memberActivityIcon"
            Layout.preferredWidth: 16
            Layout.preferredHeight: 16
            visible: memberRow.activityParticipant
            source: "qrc:/icons/server-tag-rocket.svg"
            color: Theme.textMuted
            size: 16
            HoverHandler { id: memberActivityHover }
            ToolTip.visible: memberActivityHover.hovered
            ToolTip.text: qsTr("Joined the activity")
        }
    }

    function openMenu(anchor: Item, x: real, y: real): void {
        if (memberRow.inCall || memberRow.accountUserId() > 0) {
            const point = anchor.mapToItem(memberRow, x, y)
            memberRow.menuRequested(point.x, point.y)
        }
    }

    function accountUserId() {
        const identity = /^u:(\d+)$/.exec(memberRow.key);
        return identity ? Number(identity[1]) : -1;
    }
}
