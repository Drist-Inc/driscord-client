pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ToolTip {
    id: root

    required property App.Directory directory
    required property App.VoiceChannels voiceChannels
    required property App.AvatarTint avatarTint
    required property int serverId
    required property string serverName
    property bool hovered: false
    property var spaceRosters: ({})

    readonly property var occupiedChannels: root.channels()

    objectName: "serverPreview"
    visible: root.hovered && root.directory.previewServerId === root.serverId && !root.directory.previewLoading
    delay: 0
    x: parent ? parent.width + Theme.space12 : 0
    y: parent ? (parent.height - height) / 2 : 0
    topPadding: Theme.space12; bottomPadding: topPadding
    leftPadding: Theme.space16; rightPadding: leftPadding
    implicitWidth: Math.min(Theme.space32 * 10,
        Math.max(Theme.serverIconSize * 3 + Theme.space24,
                 Math.ceil(previewTitle.implicitWidth + leftPadding + rightPadding),
                 channelList.implicitWidth + leftPadding + rightPadding))

    onHoveredChanged: root.updateRequest()
    onServerIdChanged: root.updateRequest()
    Component.onCompleted: root.updateRequest()
    onClosed: {
        if (!root.hovered && root.directory.previewServerId === root.serverId)
            root.directory.previewServer(-1)
    }
    Component.onDestruction: {
        if (root.directory && root.directory.previewServerId === root.serverId)
            root.directory.previewServer(-1)
    }

    contentItem: ColumnLayout {
        spacing: Theme.space12

        Text {
            id: previewTitle
            objectName: "serverPreviewTitle"
            text: root.serverName
            textFormat: Text.PlainText
            color: Theme.textStrong
            font { pixelSize: Theme.fontLg; bold: true }
            elide: Text.ElideRight
            Layout.fillWidth: true
        }

        ColumnLayout {
            id: channelList
            visible: root.occupiedChannels.length > 0
            spacing: Theme.space8
            Layout.fillWidth: true

            Repeater {
                model: root.occupiedChannels.slice(0, 3)
                delegate: ColumnLayout {
                    id: channelDelegate
                    required property var modelData
                    spacing: Theme.space4
                    Layout.fillWidth: true

                    RowLayout {
                        spacing: Theme.space8
                        Layout.fillWidth: true

                        IconBox {
                            source: channelDelegate.modelData.space ? "qrc:/icons/space.svg" : "qrc:/icons/volume.svg"
                            size: Theme.space16
                            color: Theme.textMuted
                        }
                        Text {
                            objectName: "serverPreviewChannel"
                            text: channelDelegate.modelData.name
                            textFormat: Text.PlainText
                            color: Theme.textStrong
                            font.pixelSize: Theme.fontBody
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                        }
                        Text {
                            objectName: "serverPreviewSpaceCount"
                            textFormat: Text.PlainText
                            visible: !!channelDelegate.modelData.space
                            text: String(channelDelegate.modelData.count)
                            color: Theme.textMuted
                            font.pixelSize: Theme.fontBody
                        }
                    }
                    RowLayout {
                        visible: !!channelDelegate.modelData.space
                        spacing: Theme.space4
                        Repeater {
                            model: channelDelegate.modelData.previews || []
                            delegate: AvatarBox {
                                required property var modelData
                                objectName: "serverPreviewSpaceAvatar"
                                avatarTint: root.avatarTint
                                avatarUrl: modelData.avatarUrl || ""
                                displayName: modelData.displayName || ""
                                size: Theme.space16 + Theme.space4
                            }
                        }
                    }
                    Repeater {
                        model: channelDelegate.modelData.members.slice(0, 3)
                        delegate: RowLayout {
                            id: memberDelegate
                            required property var modelData
                            spacing: Theme.space8
                            Layout.fillWidth: true

                            AvatarBox {
                                avatarTint: root.avatarTint
                                avatarUrl: memberDelegate.modelData.avatarUrl || ""
                                displayName: memberDelegate.modelData.label || ""
                                size: Theme.space24
                            }
                            Text {
                                objectName: "serverPreviewMember"
                                text: memberDelegate.modelData.label || ""
                                textFormat: Text.PlainText
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontBody
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            IconBox {
                                objectName: "serverPreviewStreaming"
                                visible: !!memberDelegate.modelData.streaming
                                source: "qrc:/icons/monitor.svg"
                                size: Theme.space16
                                color: Theme.textMuted
                            }
                        }
                    }
                    Text {
                        objectName: "serverPreviewMore"
                        visible: channelDelegate.modelData.members.length > 3
                        text: "+%1".arg(channelDelegate.modelData.members.length - 3)
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                    }
                }
            }
            Text {
                id: moreChannels
                readonly property int hidden: root.occupiedChannels.length - 3
                objectName: "serverPreviewMoreChannels"
                visible: moreChannels.hidden > 0
                text: moreChannels.hidden === 1 ? qsTr("1 more channel") : qsTr("%1 more channels").arg(moreChannels.hidden)
                textFormat: Text.PlainText
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
            }
        }
    }

    background: Item {
        Rectangle {
            width: Theme.space12; height: width
            rotation: 45
            color: Theme.popup
            border { width: Theme.popupOutlineWidth; color: Theme.popupBorder }
            anchors { horizontalCenter: parent.left; verticalCenter: parent.verticalCenter }
        }
        Rectangle {
            anchors.fill: parent
            radius: Theme.radiusSurface
            color: Theme.popup
            border { width: Theme.popupOutlineWidth; color: Theme.popupBorder }
        }
    }
    enter: SurfaceEnterTransition { startScale: 1 }
    exit: SurfaceExitTransition { startScale: 1 }

    function channels(): var {
        if (root.directory.previewServerId !== root.serverId)
            return []
        const rooms = root.voiceChannels.rooms
        const voice = root.directory.previewVoiceChannels
            .map((channel, index) => ({
                id: channel.id,
                name: channel.name,
                index: index,
                members: rooms[String(channel.id)]?.members || [],
                count: rooms[String(channel.id)]?.members?.length || 0
            }))
            .filter(channel => channel.members.length > 0)
        const spaces = root.directory.spacesEnabled ? Object.values(root.spaceRosters)
            .filter(space => space.serverId === root.serverId && space.count > 0)
            .map((space, index) => ({
                id: space.channelId, name: space.name, count: space.count,
                previews: (space.previews || []).slice(0, 3), members: [], space: true,
                index: root.directory.previewVoiceChannels.length + index
            })) : []
        return voice.concat(spaces).sort((a, b) => b.count - a.count || a.index - b.index)
    }

    function updateRequest(): void {
        if (!root.directory)
            return
        if (root.hovered)
            root.directory.previewServer(root.serverId)
        else if (root.directory.previewServerId === root.serverId)
            root.directory.previewServer(-1)
    }
}
