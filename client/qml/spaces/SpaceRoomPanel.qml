pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property App.SpaceScene scene
    property var connectionUsers: scene.members
    property bool monitorLabelsVisible: false
    signal monitorLabelsToggled(bool checked)
    enabled: !scene.editor.busy
    readonly property bool creating: scene.editor.tool === App.SpaceEditSession.DrawRoom
    property int returnRoom: 0
    property bool redrawing: false
    spacing: Theme.space12
    function connectionUserName(userId: int): string {
        const user = connectionUsers.find(person => person.userId === userId)
        return user ? user.name : qsTr("User %1").arg(userId)
    }
    function selectAvailableRoom() {
        if (visible && !creating && scene.editor.selectedRoom === 0 && scene.editor.rooms.length)
            scene.editor.selectRoom(scene.editor.rooms[0].id)
    }
    RowLayout {
        visible: !root.creating
        Layout.fillWidth: true
        DiscordComboBox {
            objectName: "spaceRoomsPicker"
            Layout.fillWidth: true
            model: root.scene.editor.rooms
            textRole: "name"
            valueRole: "id"
            currentIndex: root.scene.editor.rooms.findIndex(room => room.id === root.scene.editor.selectedRoom)
            onActivated: index => root.scene.editor.selectRoom(root.scene.editor.rooms[index].id)
        }
    }
    DiscordButton {
        objectName: "spaceAddRoom"
        variant: "primary"
        visible: !root.creating
        text: qsTr("Add a room")
        Layout.fillWidth: true
        onClicked: {
            root.returnRoom = root.scene.editor.selectedRoom
            root.redrawing = false
            root.scene.editor.beginRoom()
        }
    }
    Label {
        visible: root.creating
        text: root.redrawing ? qsTr("Change room outline") : qsTr("New room")
        color: Theme.textStrong
        font.pixelSize: Theme.fontMd
    }
    Label {
        visible: root.creating
        Layout.fillWidth: true
        text: qsTr("Click grid corners on the map to outline the room, then Save. Use Undo corner to adjust it.")
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        wrapMode: Text.WordWrap
    }
    ColumnLayout {
        visible: root.creating || root.scene.editor.selectedRoom > 0
        Layout.fillWidth: true
        spacing: Theme.space12
        DiscordTextField {
            id: nameInput
            objectName: "spaceRoomName"
            Layout.fillWidth: true
            text: root.scene.editor.roomName
            onTextEdited: root.scene.editor.roomName = text
            placeholderText: qsTr("Room name")
            font.pixelSize: Theme.fontBody
            selectByMouse: true
        }
        SpaceRoomColorPicker { scene: root.scene; visible: !root.scene.editor.selectedRoomGlobal; Layout.fillWidth: true }
        DiscordCheckBox {
            id: voiceInput
            objectName: "spaceRoomHasVoice"
            text: qsTr("Has a voice chat")
            palette.windowText: Theme.textNormal
            checked: root.scene.editor.roomVoice
            onToggled: root.scene.editor.roomVoice = checked
            font.pixelSize: Theme.fontBody
        }
        RowLayout {
            visible: root.creating
            Layout.fillWidth: true
            DiscordButton {
                objectName: "spaceCreateRoomSave"
                variant: "primary"
                text: qsTr("Save")
                Layout.fillWidth: true
                enabled: root.scene.editor.roomDraft.length >= 3 && nameInput.text.trim().length > 0
                onClicked: {
                    root.scene.editor.finishRoom(nameInput.text)
                    if (!root.creating && root.scene.editor.selectedRoom > 0 && root.scene.live)
                        root.scene.editor.saveRoom()
                }
            }
            DiscordButton {
                objectName: "spaceCreateRoomCancel"
                text: qsTr("Cancel")
                variant: "neutral"
                Layout.fillWidth: true
                onClicked: {
                    root.scene.editor.cancelRoom()
                    root.scene.editor.selectRoom(root.returnRoom)
                    root.selectAvailableRoom()
                }
            }
        }
        ColumnLayout {
            visible: !root.creating
            Layout.fillWidth: true
            spacing: Theme.space12
            Label {
                text: qsTr("Connections")
                color: Theme.textStrong
                font.pixelSize: Theme.fontMd
            }
            DiscordCheckBox {
                objectName: "spaceRoomMonitorLabelsToggle"
                text: qsTr("Show monitor labels")
                palette.windowText: Theme.textNormal
                visible: root.scene.editor.monitors.length > 0
                checked: root.monitorLabelsVisible
                onToggled: root.monitorLabelsToggled(checked)
            }
            Label {
                text: qsTr("Route this room's activity or broadcasts to monitors anywhere in this Space. Assigning a monitor replaces its previous connection.")
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
            Repeater {
                model: root.scene.editor.roomVideoConnections
                delegate: ColumnLayout {
                    id: connectionRow
                    objectName: "spaceVideoConnection"
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Theme.space4
                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: qsTr("%1 - #%2").arg(connectionRow.modelData.source === "activity" ? qsTr("Activity")
                                : connectionRow.modelData.source === "user" ? qsTr("%1's broadcast").arg(root.connectionUserName(connectionRow.modelData.userId))
                                : qsTr("Any video")).arg(connectionRow.modelData.id)
                            textFormat: Text.PlainText
                            color: Theme.textNormal
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                        }
                        IconButton {
                            icon.source: "qrc:/icons/trash.svg"
                            Accessible.name: qsTr("Remove connection")
                            onClicked: root.scene.editor.removeVideoConnection(connectionRow.modelData.id)
                        }
                    }
                    Repeater {
                        model: root.scene.editor.monitors.filter(monitor => connectionRow.modelData.monitors.indexOf(monitor.id) >= 0)
                        delegate: RowLayout {
                            objectName: "spaceConnectionMonitor"
                            required property var modelData
                            id: assignedMonitor
                            Layout.fillWidth: true
                            Label {
                                text: assignedMonitor.modelData.name + qsTr(" - floor %1").arg(assignedMonitor.modelData.floor)
                                textFormat: Text.PlainText
                                color: Theme.textNormal
                                font.pixelSize: Theme.fontBody
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                            }
                            IconButton {
                                objectName: "spaceRemoveConnectionMonitor"
                                icon.source: "qrc:/icons/trash.svg"
                                Accessible.name: qsTr("Remove %1 from connection").arg(assignedMonitor.modelData.name)
                                onClicked: root.scene.editor.setVideoConnectionMonitor(connectionRow.modelData.id, assignedMonitor.modelData.id, false)
                            }
                        }
                    }
                    Label {
                        objectName: "spaceConnectionEmpty"
                        visible: connectionRow.modelData.monitors.length === 0
                        text: qsTr("No monitors connected")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontCaption
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        DiscordComboBox {
                            id: monitorPicker
                            objectName: "spaceAddConnectionMonitor"
                            Layout.fillWidth: true
                            readonly property var availableMonitors: root.scene.editor.monitors.filter(monitor =>
                                connectionRow.modelData.monitors.indexOf(monitor.id) < 0)
                            model: [{id: 0, name: availableMonitors.length > 0 ? qsTr("Add monitor…")
                                : root.scene.editor.monitors.length > 0 ? qsTr("All monitors added") : qsTr("No monitors available")}].concat(
                                availableMonitors.map(monitor => {
                                    const assignment = root.scene.editor.monitorConnections.find(link => link.objectId === monitor.id)
                                    return {id: monitor.id,
                                        name: monitor.name + qsTr(" - floor %1").arg(monitor.floor)
                                            + (assignment ? qsTr(" - %1, connection #%2").arg(assignment.roomName).arg(assignment.connectionId) : ""),
                                        tooltip: assignment ? qsTr("Moves this monitor from its current connection")
                                            : qsTr("Unassigned")}
                                }))
                            textRole: "name"
                            valueRole: "id"
                            tooltipRole: "tooltip"
                            enabled: availableMonitors.length > 0
                            Accessible.name: qsTr("Add monitor to connection")
                        }
                        DiscordButton {
                            objectName: "spaceConfirmAddConnectionMonitor"
                            variant: "primary"
                            text: qsTr("Add")
                            compact: true
                            enabled: monitorPicker.currentValue > 0
                            Accessible.name: qsTr("Add selected monitor to connection")
                            onClicked: {
                                const monitor = monitorPicker.currentValue
                                monitorPicker.currentIndex = 0
                                if (monitor > 0)
                                    root.scene.editor.setVideoConnectionMonitor(connectionRow.modelData.id, monitor, true)
                            }
                        }
                    }
                    Label {
                        visible: root.scene.editor.monitors.length === 0
                        text: qsTr("Place a Functional monitor first.")
                        color: Theme.textMuted
                    }
                    Divider { Layout.fillWidth: true }
                }
            }
            Label {
                text: qsTr("New connection")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
            RowLayout {
                Layout.fillWidth: true
                DiscordComboBox {
                    id: connectionSource
                    objectName: "spaceConnectionSource"
                    Layout.fillWidth: true
                    model: [qsTr("Any video"), qsTr("Activity"), qsTr("User broadcast")]
                    Accessible.name: qsTr("Source for new connection")
                }
                DiscordButton {
                    objectName: "spaceAddConnection"
                    variant: "primary"
                    text: qsTr("Add connection")
                    compact: true
                    enabled: connectionSource.currentIndex !== 2 || connectionUser.currentValue > 0
                    onClicked: root.scene.editor.addVideoConnection(["any", "activity", "user"][connectionSource.currentIndex],
                        connectionSource.currentIndex === 2 ? connectionUser.currentValue : 0)
                }
            }
            DiscordComboBox {
                id: connectionUser
                objectName: "spaceConnectionUser"
                Layout.fillWidth: true
                visible: connectionSource.currentIndex === 2
                model: root.connectionUsers
                textRole: "name"
                valueRole: "userId"
            }
            DiscordButton {
                objectName: "spaceApplyRoom"
                variant: "primary"
                text: qsTr("Apply changes")
                Layout.fillWidth: true
                onClicked: {
                    if (root.scene.editor.updateRoom(nameInput.text, voiceInput.checked, root.scene.editor.roomSubrooms))
                        root.scene.editor.saveRoom()
                }
            }
            DiscordButton {
                objectName: "spaceChangeRoomOutline"
                visible: !root.scene.editor.selectedRoomGlobal
                text: qsTr("Change outline")
                Layout.fillWidth: true
                variant: "neutral"
                onClicked: {
                    root.returnRoom = root.scene.editor.selectedRoom
                    root.redrawing = true
                    root.scene.editor.redrawRoom()
                }
            }
            DiscordButton {
                objectName: "spaceDeleteRoom"
                visible: !root.scene.editor.selectedRoomGlobal
                text: qsTr("Delete room")
                Layout.fillWidth: true
                variant: "danger"
                onClicked: { root.scene.editor.removeRoom(); root.selectAvailableRoom() }
            }
            Label {
                objectName: "spaceGlobalRoomCoverage"
                visible: root.scene.editor.selectedRoomGlobal
                text: qsTr("This voice chat is available from anywhere in the Space. It has no map area.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }
        }
    }
    Label {
        visible: !root.creating && root.scene.editor.rooms.length === 0
        text: qsTr("No rooms yet. Add a room to get started.")
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
    }
    Item { Layout.fillHeight: true }
    Label {
        textFormat: Text.PlainText
        visible: !root.creating && root.scene.editor.pendingRoomDeletions > 0
        text: qsTr("Pending room deletions: %1. Confirmation is required.").arg(root.scene.editor.pendingRoomDeletions)
        color: Theme.textMuted
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }
    DiscordButton {
        objectName: "spaceConfirmRoomDeletions"
        variant: "danger"
        visible: !root.creating && root.scene.editor.pendingRoomDeletions > 0
        text: qsTr("Confirm deletions (%1)").arg(root.scene.editor.pendingRoomDeletions)
        Layout.fillWidth: true
        onClicked: deletions.open()
    }
    DiscordDialog {
        id: deletions
        objectName: "spaceRoomDeletionsDialog"
        title: qsTr("Delete rooms?")
        preferredWidth: 380
        acceptText: qsTr("Delete rooms")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptEnabled: !root.scene.editor.busy && root.scene.editor.pendingRoomDeletions > 0
        onAccepted: root.scene.editor.saveRoomDeletions()
        Label {
            text: qsTr("Confirm the pending room deletions. Associated voice chats will also be removed.")
            width: 330
            color: Theme.textNormal
            wrapMode: Text.WordWrap
        }
    }
}
