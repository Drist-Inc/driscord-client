pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root
    objectName: "serverColumn"

    required property App.Directory directory
    required property App.Messages messages
    required property App.VoiceChannels voiceChannels
    required property App.AvatarTint avatarTint
    property real bottomInset: 0
    property var spaceRosters: ({})
    property Item previewAnchor: null
    property int previewServerId: -1
    property string previewServerName: ""
    property bool previewHovered: false
    property bool previewOpen: false
    property int unreadRevision: 0
    readonly property var unreadDirects: {
        if (root.unreadRevision < 0 || !root.messages.conversations)
            return []
        const model = root.messages.conversations
        const count = model.rowCount()
        const rows = []
        for (let i = 0; i < count; ++i) {
            const row = model.get(i)
            if (row && row.unread && !row.muted)
                rows.push(row)
        }
        return rows
    }

    Connections {
        target: root.messages.conversations
        function onDataChanged() { ++root.unreadRevision }
        function onRowsInserted() { ++root.unreadRevision }
        function onRowsRemoved() { ++root.unreadRevision }
        function onRowsMoved() { ++root.unreadRevision }
        function onModelReset() { ++root.unreadRevision }
    }

    signal createServerRequested()
    signal joinServerRequested()
    signal directRequested(int userId)

    color: Theme.bgTertiary

    Divider {
        objectName: "serverChannelDivider"
        vertical: true
        lineColor: Theme.neutral
        anchors {
            top: parent.top; bottom: parent.bottom; right: parent.right
            topMargin: Theme.space8; bottomMargin: root.bottomInset
        }
    }

    component RailTip: ToolTip {
        id: tip
        delay: 0
        x: parent ? parent.width + Theme.space12 : 0
        y: parent ? (parent.height - height) / 2 : 0
        topPadding: Theme.space8; bottomPadding: Theme.space8
        leftPadding: Theme.space12; rightPadding: Theme.space12
        contentItem: Text {
            text: tip.text
            textFormat: Text.PlainText
            color: Theme.textStrong
            font { pixelSize: Theme.fontXl; weight: Font.DemiBold }
        }
        background: Item {
            Rectangle {
                width: 10; height: 10
                rotation: 45
                color: Theme.popup
                anchors { horizontalCenter: parent.left; verticalCenter: parent.verticalCenter }
            }
            Rectangle { anchors.fill: parent; radius: Theme.radiusControl; color: Theme.popup }
        }
        enter: SurfaceEnterTransition { startScale: 1 }
        exit: SurfaceExitTransition { startScale: 1 }
    }

    component RoundAction: Rectangle {
        id: action
        property string iconSource
        property string toolTip
        signal clicked()
        color: actionArea.containsMouse ? (Theme.classicHalfLife ? Theme.brand : Theme.green) : Theme.railIcon
        radius: Theme.cornerRadius(Theme.radiusSurface)
        antialiasing: !Theme.classicChrome
        Layout.preferredWidth: Theme.serverIconSize; Layout.preferredHeight: Theme.serverIconSize
        transform: Translate { y: actionArea.pressed ? 1 : 0 }
        Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: !actionArea.pressed
        }
        IconBox {
            anchors.centerIn: parent
            source: action.iconSource
            color: actionArea.containsMouse ? Theme.textOnAccent : (Theme.classicHalfLife ? Theme.textNormal : Theme.green)
            size: 22
            Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
        }
        MouseArea {
            id: actionArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: action.clicked()
        }
        RailTip {
            visible: actionArea.containsMouse
            text: action.toolTip
        }
    }

    // A rail entry: Discord's selection pill (half of it hides past the
    // rail's left edge, a short one marks hover, a tall one the selection)
    // beside its icon, a server's square or a person's avatar.
    component RailTile: Item {
        id: tile
        default property alias face: faceSlot.data
        property bool selected: false
        property bool hasUnread: false
        property string tip: ""
        property bool showTip: true
        property real inset: 0
        readonly property bool lit: tile.selected || tileArea.containsMouse
        readonly property bool hovered: tileArea.containsMouse
        signal clicked()
        Layout.preferredWidth: Theme.serverIconSize; Layout.preferredHeight: Theme.serverIconSize
        Accessible.role: Accessible.Button
        Accessible.name: tile.tip
        Accessible.onPressAction: tile.clicked()

        Rectangle {
            objectName: "railPill"
            x: -tile.inset - width / 2
            width: 8
            height: tile.selected ? 40 : tileArea.containsMouse ? 20 : tile.hasUnread ? 8 : 0
            radius: Theme.cornerRadius(width / 2)
            color: Theme.classicHalfLife ? Theme.focusRing : (Theme.classicChrome ? Theme.brand : Theme.textStrong)
            visible: height > 0
            anchors.verticalCenter: parent.verticalCenter
            Behavior on height { NumberAnimation { duration: Theme.animNormal; easing.type: Theme.easeStandard } }
        }

        Item {
            id: faceSlot
            anchors.fill: parent
            transform: Translate { y: tileArea.pressed ? 1 : 0 }
        }

        MouseArea {
            id: tileArea
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: tile.clicked()
        }

        RailTip {
            visible: tile.showTip && tileArea.containsMouse
            text: tile.tip
        }
    }

    Item {
        id: homeHeader
        height: Theme.navigationHeaderHeight
        anchors { top: parent.top; left: parent.left; right: parent.right }

        RailTile {
            id: homeTile
            objectName: "homeButton"
            width: Theme.serverIconSize; height: Theme.serverIconSize
            anchors.centerIn: parent
            tip: qsTr("Home")
            inset: homeTile.x
            selected: root.directory.selectedServerId < 0
            onClicked: root.directory.selectServer(-1)

            ServerIcon {
                avatarTint: root.avatarTint
                objectName: "railIcon"
                anchors.fill: parent
                name: "D"
                lit: homeTile.lit
            }
        }

        Rectangle {
            objectName: "homeUnreadBadge"
            visible: root.messages.directUnread
            width: 12; height: 12
            radius: width / 2
            color: Theme.danger
            border { width: 2; color: Theme.bgTertiary }
            anchors { right: homeTile.right; bottom: homeTile.bottom; rightMargin: -2; bottomMargin: -2 }
        }
    }

    Divider {
        id: homeDivider
        width: Theme.space32
        anchors { top: homeHeader.bottom; horizontalCenter: parent.horizontalCenter }
    }

    ColumnLayout {
        id: rail
        spacing: Theme.space8
        anchors {
            top: homeDivider.bottom; bottom: parent.bottom; horizontalCenter: parent.horizontalCenter
            topMargin: Theme.space8; bottomMargin: root.bottomInset
        }

        Repeater {
            objectName: "unreadDirectRepeater"
            model: root.unreadDirects
            delegate: RailTile {
                id: directTile
                required property var modelData
                objectName: "unreadDirectTile"
                tip: directTile.modelData.displayName
                inset: rail.x
                onClicked: root.directRequested(directTile.modelData.id)

                AvatarBox {
                    avatarTint: root.avatarTint
                    avatarUrl: directTile.modelData.avatarUrl
                    displayName: directTile.modelData.displayName
                    size: Theme.serverIconSize
                }
                Rectangle {
                    width: 12; height: 12
                    radius: width / 2
                    color: Theme.danger
                    border { width: 2; color: Theme.bgTertiary }
                    anchors { right: parent.right; bottom: parent.bottom; rightMargin: -2; bottomMargin: -2 }
                }
            }
        }

        Divider {
            visible: root.messages.directUnread
            Layout.preferredWidth: Theme.space32
            Layout.alignment: Qt.AlignHCenter
        }

        Repeater {
            id: serverRepeater
            objectName: "serverRepeater"
            model: root.directory.servers
            delegate: RailTile {
                id: serverTile
                required property int id
                required property string name
                required property string avatarUrl
                objectName: "serverTile"
                readonly property string activity: root.directory.spacesEnabled
                    ? (root.voiceChannels.serverActivity[String(serverTile.id)]
                       || (Object.values(root.spaceRosters).some(space => space.serverId === serverTile.id && space.count > 0) ? "space" : ""))
                    : (root.directory.normalServerActivity[String(serverTile.id)] ?? "")
                hasUnread: root.messages.unreadServers[String(serverTile.id)] === true
                tip: serverTile.name
                Accessible.name: serverTile.name
                    + (serverTile.hasUnread ? qsTr(", unread messages") : "")
                    + (serverTile.activity === "stream" ? qsTr(", screen sharing")
                       : serverTile.activity === "voice" ? qsTr(", voice channel active")
                       : serverTile.activity === "space" ? qsTr(", Space occupied") : "")
                showTip: false
                inset: rail.x
                selected: root.directory.selectedServerId === serverTile.id
                onClicked: root.directory.selectServer(serverTile.id)
                onHoveredChanged: {
                    if (serverTile.hovered) {
                        root.previewAnchor = serverTile
                        root.previewServerId = serverTile.id
                        root.previewServerName = serverTile.name
                        root.previewHovered = true
                    } else if (root.previewAnchor === serverTile) {
                        root.previewHovered = false
                    }
                }
                onNameChanged: {
                    if (root.previewAnchor === serverTile)
                        root.previewServerName = serverTile.name
                }
                Component.onDestruction: {
                    if (root.previewAnchor === serverTile) {
                        root.previewHovered = false
                        root.previewOpen = false
                        root.previewAnchor = null
                        root.previewServerId = -1
                        root.previewServerName = ""
                    }
                }

                ServerIcon {
                    avatarTint: root.avatarTint
                    objectName: "railIcon"
                    anchors.fill: parent
                    name: serverTile.name
                    avatarUrl: serverTile.avatarUrl
                    lit: serverTile.lit
                }
                Rectangle {
                    objectName: "serverActivityBadge"
                    visible: serverTile.activity !== ""
                    width: Theme.space16 + Theme.space4; height: width
                    radius: width / 2
                    color: Theme.callBackground
                    border { width: 2; color: Theme.bgTertiary }
                    antialiasing: true
                    anchors {
                        right: parent.right; bottom: parent.bottom
                        rightMargin: -Theme.space2; bottomMargin: -Theme.space2
                    }

                    IconBox {
                        objectName: "serverActivityIcon"
                        anchors.centerIn: parent
                        size: serverTile.activity === "stream" ? Theme.space12 : Theme.space8 + Theme.space2
                        source: serverTile.activity === "stream" ? "qrc:/icons/monitor.svg"
                            : serverTile.activity === "space" ? "qrc:/icons/space.svg" : "qrc:/icons/volume.svg"
                        color: Theme.textStrong
                    }
                }
            }
        }

        Divider {
            visible: serverRepeater.count > 0
            Layout.preferredWidth: Theme.space32
            Layout.alignment: Qt.AlignHCenter
        }

        RoundAction {
            objectName: "addServerButton"
            iconSource: "qrc:/icons/plus.svg"
            toolTip: qsTr("Create a server")
            onClicked: root.createServerRequested()
        }
        RoundAction {
            objectName: "joinServerButton"
            iconSource: "qrc:/icons/link.svg"
            toolTip: qsTr("Join a server")
            onClicked: root.joinServerRequested()
        }

        Item { Layout.fillHeight: true }
    }

    Loader {
        id: serverPreviewLoader
        active: root.previewAnchor !== null && (root.previewHovered || root.previewOpen)
        onActiveChanged: {
            if (!active)
                root.previewOpen = false
        }
        sourceComponent: ServerPreview {
            parent: root.previewAnchor ?? root
            spaceRosters: root.spaceRosters
            directory: root.directory
            voiceChannels: root.voiceChannels
            avatarTint: root.avatarTint
            serverId: root.previewServerId
            serverName: root.previewServerName
            hovered: root.previewHovered
            onAboutToShow: root.previewOpen = true
            onClosed: root.previewOpen = false
        }
    }
}
