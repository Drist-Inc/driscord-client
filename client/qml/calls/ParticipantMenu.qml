pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordPopup {
    id: root

    required property App.Audio audio
    required property App.Media media
    required property App.Directory directory
    required property App.Session session

    property App.Call call: null
    property int kind: App.TileKind.Participant
    property string key: ""
    property real volume: 1
    property bool peerMuted: false
    property bool peerVideoDisabled: false
    property bool soundboardMuted: false
    property Item profileAnchor: null
    property bool streamStatsVisible: false
    property int memberUserId: -1
    property int memberServerId: -1
    property var member: ({})

    property point clickPoint

    readonly property bool isStream: kind === App.TileKind.Stream
    readonly property bool canKick: root.call !== null && root.kind === App.TileKind.Participant && root.memberServerId === root.directory.selectedServerId && root.call.serverId === root.memberServerId && root.member.id === root.memberUserId && !!root.member.canKick && !root.member.isYou && !root.member.isOwner
    readonly property bool canPoke: root.kind === App.TileKind.Participant && root.memberServerId === root.directory.selectedServerId && root.member.id === root.memberUserId && !!root.member.inVoice && !root.member.isYou
    readonly property TileControls controls: TileControls {
        participants: root.call ? root.call.participants : null
        kind: root.kind
        key: root.key
        onGone: root.close()
    }

    signal profileRequested(int userId, Item anchor)
    signal streamStatsToggled
    signal kickRequested(int userId)

    objectName: "participantMenu"
    x: parent ? Math.max(8, Math.min(clickPoint.x, parent.width - width - 8)) : 0
    y: parent ? Math.max(8, Math.min(clickPoint.y, parent.height - height - 8)) : 0

    parent: Overlay.overlay
    width: Math.min(Theme.dp(280), parent ? parent.width - Theme.space16 : Theme.dp(280))
    padding: Theme.space4
    focus: true
    modal: true
    dim: false
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    transformOrigin: Popup.TopLeft
    onClosed: {
        root.memberUserId = -1;
        root.memberServerId = -1;
        root.member = ({});
    }

    Connections {
        target: root.directory
        function onRolesChanged() {
            root.refreshMember();
        }
        function onMembersChanged() {
            root.refreshMember();
        }
        function onServerMembersChanged() {
            root.refreshMember();
        }
        function onSelectionChanged() {
            root.close();
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.space2

        MenuRow {
            objectName: "menuProfile"
            visible: !root.isStream && root.memberUserId > 0
            text: qsTr("Profile")
            iconSource: "qrc:/icons/user.svg"
            onTriggered: {
                const userId = root.memberUserId;
                const anchor = root.profileAnchor;
                root.close();
                root.profileRequested(userId, anchor);
            }
        }
        Separator {
            visible: !root.isStream && root.memberUserId > 0
        }

        MenuRow {
            objectName: "menuWatchStream"
            visible: root.controls.watch
            text: qsTr("Watch stream")
            iconSource: "qrc:/icons/monitor.svg"
            onTriggered: {
                root.call.joinStream(root.key);
                root.close();
            }
        }
        MenuRow {
            objectName: "menuWatchAlongside"
            visible: root.controls.watch
            text: qsTr("Watch alongside")
            iconSource: "qrc:/icons/eye.svg"
            onTriggered: {
                root.call.watchAlongside(root.key);
                root.close();
            }
        }
        Separator {
            visible: root.controls.watch
        }

        MenuRow {
            objectName: "menuPokeUser"
            visible: root.canPoke
            text: qsTr("Poke user…")
            iconSource: "qrc:/icons/bell.svg"
            onTriggered: {
                pokeDialog.serverId = root.memberServerId;
                pokeDialog.userId = root.memberUserId;
                pokeDialog.displayName = root.member.displayName || root.member.username || qsTr("user");
                root.close();
                pokeDialog.open();
            }
        }

        ColumnLayout {
            visible: root.controls.volume
            spacing: Theme.space2
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space8
            Layout.rightMargin: Theme.space8
            Layout.topMargin: Theme.space4
            RowLayout {
                Layout.fillWidth: true
                Text {
                    text: root.isStream ? qsTr("Stream volume") : qsTr("User volume")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Text {
                    textFormat: Text.PlainText
                    text: Math.round(volumeSlider.value * 100) + "%"
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
            }
            DiscordSlider {
                id: volumeSlider
                objectName: "menuVolume"
                from: 0
                to: 2
                stepSize: 0.01
                value: root.volume
                Layout.fillWidth: true
                onMoved: root.setVolume(value)
            }
        }
        MenuRow {
            objectName: "menuMutePeer"
            visible: root.controls.volume
            text: root.isStream ? qsTr("Mute stream") : qsTr("Mute")
            iconSource: "qrc:/icons/volume-x.svg"
            checkable: true
            checked: root.peerMuted
            onTriggered: root.setPeerMuted(!root.peerMuted)
        }

        MenuRow {
            objectName: "menuMuteSoundboard"
            visible: !root.isStream && root.memberUserId > 0 && !root.member.isYou
            text: qsTr("Mute soundboard")
            iconSource: "qrc:/icons/music.svg"
            checkable: true
            checked: root.soundboardMuted
            onTriggered: root.session.soundboard.setUserMuted(root.memberUserId, !root.soundboardMuted)
        }
        MenuRow {
            objectName: "menuDisableVideo"
            visible: !root.isStream && root.controls.volume
            text: qsTr("Disable video")
            iconSource: "qrc:/icons/video-off.svg"
            checkable: true
            checked: root.peerVideoDisabled
            onTriggered: root.call.setPeerVideoDisabled(root.key, !root.peerVideoDisabled)
        }

        MenuRow {
            objectName: "menuSelfMute"
            visible: root.controls.ownVoice
            enabled: root.call && root.call.canSpeak
            text: qsTr("Mute microphone")
            iconSource: "qrc:/icons/mic-off.svg"
            checkable: true
            checked: root.audio.voice !== App.VoiceMode.Active
            onTriggered: root.audio.toggleMute()
        }
        MenuRow {
            objectName: "menuSelfDeafen"
            visible: root.controls.ownVoice
            text: qsTr("Deafen")
            iconSource: "qrc:/icons/headphones-off.svg"
            checkable: true
            checked: root.audio.voice === App.VoiceMode.Deafened
            onTriggered: root.audio.toggleDeafen()
        }

        MenuRow {
            objectName: "menuStreamStats"
            visible: root.controls.streamStats
            text: qsTr("Show stream stats")
            iconSource: "qrc:/icons/signal.svg"
            checkable: true
            checked: root.streamStatsVisible
            onTriggered: root.streamStatsToggled()
        }

        Separator {
            visible: root.canKick
        }
        MenuRow {
            objectName: "menuKickMember"
            visible: root.canKick
            enabled: root.canKick && !root.directory.memberKicking && !root.directory.roleSaving
            text: qsTr("Kick from server")
            iconSource: "qrc:/icons/user-minus.svg"
            danger: true
            onTriggered: {
                if (!enabled)
                    return;
                const userId = root.memberUserId;
                root.close();
                root.kickRequested(userId);
            }
        }

        Separator {
            visible: root.controls.leaveStream
        }
        MenuRow {
            objectName: "menuLeaveStream"
            visible: root.controls.leaveStream
            text: qsTr("Leave stream")
            iconSource: "qrc:/icons/monitor-off.svg"
            danger: true
            onTriggered: {
                root.call.leaveStream(root.key);
                root.close();
            }
        }
        MenuRow {
            objectName: "menuStopSharing"
            visible: root.controls.stopSharing
            text: qsTr("Stop streaming")
            iconSource: "qrc:/icons/monitor-off.svg"
            danger: true
            onTriggered: {
                root.media.stopSharing();
                root.close();
            }
        }
    }

    PokeDialog {
        id: pokeDialog
        parent: root.parent
        session: root.session
    }

    component MenuRow: Rectangle {
        id: row
        property string text: ""
        property string iconSource: ""
        property bool danger: false
        property bool checkable: false
        property bool checked: false
        signal triggered
        implicitHeight: Theme.dp(32)
        opacity: enabled ? 1 : 0.5
        Accessible.role: row.checkable ? Accessible.CheckBox : Accessible.Button
        Accessible.name: row.text
        Accessible.checkable: row.checkable
        Accessible.checked: row.checked
        Accessible.onPressAction: if (row.enabled) row.triggered()
        radius: Theme.radiusControl
        color: rowMouse.containsMouse ? Theme.bgHover : "transparent"

        Layout.fillWidth: true

        RowLayout {
            spacing: Theme.space8
            anchors {
                fill: parent
                leftMargin: Theme.space8
                rightMargin: Theme.space8
            }
            IconBox {
                visible: row.iconSource !== ""
                source: row.iconSource
                color: row.danger ? Theme.red : Theme.textNormal
                size: 16
            }
            Text {
                textFormat: Text.PlainText
                text: row.text
                color: row.danger ? Theme.red : Theme.textNormal
                font.pixelSize: Theme.fontCaption
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Rectangle {
                visible: row.checkable
                radius: Theme.space4
                color: row.checked ? Theme.brand : "transparent"
                border.color: row.checked ? Theme.brand : Theme.textMuted
                border.width: row.checked ? 0 : 1
                Layout.preferredWidth: Theme.dp(16)
                Layout.preferredHeight: Theme.dp(16)
                IconBox {
                    anchors.centerIn: parent
                    visible: row.checked
                    source: "qrc:/icons/check.svg"
                    color: Theme.textOnAccent
                    size: 12
                }
            }
        }
        MouseArea {
            id: rowMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: row.triggered()
        }
    }
    component Separator: Divider {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.space8
        Layout.rightMargin: Theme.space8
        Layout.topMargin: Theme.space4
        Layout.bottomMargin: Theme.space4
    }

    function openAt(anchorItem, x, y, tile) {
        root.profileAnchor = anchorItem;
        root.kind = tile.kind;
        root.key = tile.key;
        const identity = /^u:(\d+)$/.exec(root.key);
        root.memberUserId = identity ? Number(identity[1]) : -1;
        root.memberServerId = tile.serverId > 0 ? tile.serverId : root.call ? root.call.serverId : root.directory.selectedServerId;
        root.refreshMember();
        if (root.call && root.controls.volume) {
            root.volume = root.isStream ? root.call.streamVolume(root.key) : root.call.peerVolume(root.key);
            root.peerMuted = root.isStream ? root.call.streamMuted(root.key) : root.call.peerMuted(root.key);
        }
        root.syncControls();
        root.clickPoint = anchorItem.mapToItem(root.parent, x, y);
        root.open();
    }
    Connections {
        target: root.session.soundboard
        function onUserMutesChanged() { root.syncControls(); }
    }
    Connections {
        target: root.call
        function onPeerVideoChanged(key: string) { if (key === root.key) root.syncControls(); }
        function onPeerSoundChanged(key: string) { if (key === root.key) root.syncControls(); }
        function onStreamSoundChanged() { root.syncControls(); }
    }
    function syncControls() {
        root.soundboardMuted = root.memberUserId > 0 && root.session.soundboard.userMuted(root.memberUserId);
        root.peerVideoDisabled = root.call !== null && !root.isStream && root.call.peerVideoDisabled(root.key);
        if (root.call && root.controls.volume) {
            root.volume = root.isStream ? root.call.streamVolume(root.key) : root.call.peerVolume(root.key);
            root.peerMuted = root.isStream ? root.call.streamMuted(root.key) : root.call.peerMuted(root.key);
        }
    }
    function refreshMember() {
        root.member = root.memberUserId > 0 && root.memberServerId === root.directory.selectedServerId ? root.directory.memberProfile(root.memberUserId) : ({});
    }
    function setVolume(value) {
        root.volume = value;
        if (root.isStream)
            root.call.setStreamVolume(root.key, value);
        else
            root.call.setPeerVolume(root.key, value);
    }
    function setPeerMuted(value) {
        root.peerMuted = value;
        if (root.isStream)
            root.call.setStreamMuted(root.key, value);
        else
            root.call.setPeerMuted(root.key, value);
    }
}
