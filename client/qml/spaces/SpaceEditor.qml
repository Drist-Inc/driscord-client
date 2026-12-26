pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

Item {
    id: root
    required property App.SpaceScene scene
    required property App.AvatarTint avatarTint
    property App.Session session: null
    property App.VideoSinks videoSinks: null
    property App.Media media: null
    property var channelActivities: ({})
    property bool activitiesAvailable: false
    property bool roomVoiceActive: false
    property int voiceRoomId: 0
    Connections {
        target: root.session?.soundboard ?? null
        enabled: root.roomVoiceActive && root.scene.selfVoice !== App.VoiceMode.Deafened
        function onPlaybackStarted(userId: int, durationMs: int) {
            view.showAvatarPopup(userId, "soundboard", soundBadge, durationMs, {})
        }
    }
    Connections {
        target: root.session?.activities ?? null
        function onParticipantPopup(serverId: int, channelId: int, activity: string, userId: int, marks: var, durationMs: int) {
            if (serverId === root.scene.serverId && root.scene.voiceRooms.some(room => room.voice && room.voiceChannelId === channelId))
                view.showAvatarPopup(userId, "activity:" + activity, activityBadge, durationMs, {marks})
        }
    }
    Component { id: activityBadge; SpaceActivityBadge {} }
    onVoiceRoomIdChanged: view.clearAvatarPopups()
    onRoomVoiceActiveChanged: if (!roomVoiceActive) view.clearAvatarPopups()
    Component {
        id: soundBadge
        Rectangle {
            objectName: "spaceSoundboardPopup"
            width: 48; height: 26
            radius: Theme.radiusControl
            color: Theme.brand
            border.color: Theme.bgDeepest
            Row {
                anchors.centerIn: parent
                spacing: 3
                IconBox { source: "qrc:/icons/volume.svg"; size: 16; color: Theme.textOnAccent }
                IconBox { source: "qrc:/icons/music.svg"; size: 16; color: Theme.textOnAccent }
            }
        }
    }
    property real headerInset: 0
    property bool monitorLabelsVisible: false
    function historyFocusAllowed(): bool {
        let item = root.Window.window?.activeFocusItem ?? null
        if (item instanceof TextInput || item instanceof TextEdit) return false
        while (item) {
            if (item === root) return true
            item = item.parent
        }
        return false
    }
    Shortcut {
        id: undoShortcut
        sequences: [StandardKey.Undo]
        enabled: root.visible && (!root.scene.live || root.scene.editor.editing)
            && !root.scene.editor.busy && !root.scene.editor.boundsPending && root.historyFocusAllowed()
        onActivated: root.scene.editor.undoEdit()
    }
    Shortcut {
        id: redoShortcut
        sequences: [StandardKey.Redo]
        enabled: root.visible && (!root.scene.live || root.scene.editor.editing)
            && !root.scene.editor.busy && !root.scene.editor.boundsPending && root.historyFocusAllowed()
        onActivated: root.scene.editor.redoEdit()
    }
    WheelHandler {
        target: null
        acceptedModifiers: Qt.ControlModifier
        onWheel: event => {
            view.zoom = Math.max(0.5, Math.min(2, view.zoom * Math.pow(1.1, event.angleDelta.y / 120)))
            event.accepted = true
        }
    }
    readonly property bool compactLayout: width < 760
    property bool roomsExpanded: false
    property bool showRoomApps: false
    function closeRooms() {
        dismissRoomStreamPreview()
        roomsExpanded = false
        showRoomApps = false
    }
    function toggleRooms(apps: bool) {
        const open = !roomsExpanded || showRoomApps !== apps
        closeRooms()
        if (open) {
            showRoomApps = apps
            roomsExpanded = true
            const list = voiceRoomsOverlay.contentItem as Flickable
            list.contentY = 0
        }
    }
    readonly property int roomPanelChannel: scene.channelId
    onRoomPanelChannelChanged: if (roomsExpanded) closeRooms()
    property bool panelOpen: true
    property int groundPage: 0
    property int blocksTool: App.SpaceEditSession.PaintGrass
    property bool useStyleBrush: false
    readonly property bool paintingStyle: scene.editor.tool === App.SpaceEditSession.PaintStyle
    readonly property bool styleUnavailable: paintingStyle && !scene.editor.canEditStyles
        && !scene.editor.fetchingResources && !scene.editor.busy && scene.editor.editing && scene.editor.canEdit
    onStyleUnavailableChanged: if (styleUnavailable) Qt.callLater(() => {
        if (root.styleUnavailable) root.scene.editor.tool = root.heightTool
    })
    property int heightTool: App.SpaceEditSession.RaiseGround
    property int objectsTool: App.SpaceEditSession.SelectObject
    function activateSection(index: int) {
        panelOpen = true
        if (scene.editor.roomEditing) return
        if (index === 4) { editor.currentIndex = 3; scene.editor.tool = App.SpaceEditSession.DrawWalls; return }
        const target = index === 0 ? 0 : 2
        const page = Math.max(0, index - 1)
        if (editor.currentIndex === target && (target === 0 || groundPage === page)) return
        editor.currentIndex = target
        if (index === 0) scene.editor.tool = objectsTool
        else {
            groundPage = page
            if (page === 1) scene.editor.tool = useStyleBrush && scene.editor.canEditStyles ? App.SpaceEditSession.PaintStyle : heightTool
            else scene.editor.tool = page === 2 ? App.SpaceEditSession.Teleport : blocksTool
        }
    }
    signal roomActivityRequested(string appId)
    signal leaveRoomVoiceRequested()
    signal joinRoomVoiceRequested()
    signal broadcastRequested(int userId)
    signal memberProfileRequested(int userId, Item anchor)
    signal memberMenuRequested(int userId, Item anchor, real x, real y)
    property MemberRow streamPreviewRow: null
    readonly property bool roomStreamPreviewAvailable: visible && !scene.editor.editing && roomVoiceActive
        && session !== null && media !== null && videoSinks !== null
    onRoomStreamPreviewAvailableChanged: if (!roomStreamPreviewAvailable) dismissRoomStreamPreview()
    onStreamPreviewRowChanged: if (!streamPreviewRow) dismissRoomStreamPreview()
    Connections {
        target: root.session
        function onCallChanged() { root.dismissRoomStreamPreview() }
    }
    Timer {
        id: roomStreamDelay
        interval: 300
        onTriggered: if (root.streamPreviewRow?.streamHovered) roomStreamPreview.active = true
    }
    Timer {
        id: roomStreamDismiss
        interval: 200
        onTriggered: {
            const popup = roomStreamPreview.item as StreamPreview
            if (!root.streamPreviewRow?.streamHovered && !popup?.hovered)
                root.dismissRoomStreamPreview()
        }
    }
    Loader {
        id: roomStreamPreview
        objectName: "spaceRoomStreamPreviewLoader"
        active: false
        sourceComponent: StreamPreview {
            call: root.session?.call ?? null
            session: root.session
            media: root.media
            videoSinks: root.videoSinks
            avatarTint: root.avatarTint
            anchorItem: root.streamPreviewRow
            key: root.streamPreviewRow?.key ?? ""
            label: root.streamPreviewRow?.label ?? ""
            avatarUrl: root.streamPreviewRow?.avatarUrl ?? ""
            isYou: root.streamPreviewRow?.isYou ?? false
            inCall: true
            onHoveredChanged: {
                if (Platform.isMobile) return
                if (hovered) roomStreamDismiss.stop()
                else roomStreamDismiss.restart()
            }
            onClosed: root.dismissRoomStreamPreview()
            onWatchRequested: {
                if (root.streamPreviewRow)
                    root.broadcastRequested(root.streamPreviewRow.accountUserId())
            }
        }
    }
    function showRoomStreamPreview(row: MemberRow) {
        if (!root.roomStreamPreviewAvailable || !row.streaming || !row.streamPreviewEnabled) return
        root.dismissRoomStreamPreview()
        root.streamPreviewRow = row
        roomStreamPreview.active = true
    }
    function hoverRoomStream(row: MemberRow) {
        if (Platform.isMobile || !row.streamPreviewEnabled) return
        if (row.streamHovered) {
            roomStreamDismiss.stop()
            if (root.streamPreviewRow !== row) {
                root.dismissRoomStreamPreview()
                root.streamPreviewRow = row
                roomStreamDelay.restart()
            } else if (!roomStreamPreview.active && !roomStreamDelay.running) roomStreamDelay.restart()
        } else if (root.streamPreviewRow === row) {
            roomStreamDelay.stop()
            roomStreamDismiss.restart()
        }
    }
    function dismissRoomStreamPreview() {
        roomStreamDelay.stop()
        roomStreamDismiss.stop()
        roomStreamPreview.active = false
        root.streamPreviewRow = null
    }
    Connections {
        target: root.scene.editor
        property int previousTool: -1
        function onChanged() {
            if (previousTool !== root.scene.editor.tool) {
                previousTool = root.scene.editor.tool
                view.panTool = false
            }
            if (root.scene.editor.roomEditing) { editor.currentIndex = 1 }
            else if (root.scene.editor.tool === App.SpaceEditSession.MountWallObject) {
                editor.currentIndex = 0
                root.objectsTool = App.SpaceEditSession.MountWallObject
            }
            else if (root.scene.editor.wallTool) { editor.currentIndex = 3 }
            else if (root.scene.editor.boundsPending) { editor.currentIndex = 2; root.groundPage = 2 }
            else if (root.scene.editor.tool === App.SpaceEditSession.DrawRoom || root.scene.editor.tool === App.SpaceEditSession.SelectRoom) {
                editor.currentIndex = 1
            }
            else if (root.scene.editor.brushTool) {
                editor.currentIndex = 2
                const tool = root.scene.editor.tool
                if ([App.SpaceEditSession.RaiseGround, App.SpaceEditSession.LowerGround, App.SpaceEditSession.LevelGround, App.SpaceEditSession.PaintStyle].includes(tool)) {
                    root.groundPage = 1
                    root.useStyleBrush = tool === App.SpaceEditSession.PaintStyle
                    if (!root.useStyleBrush) root.heightTool = tool
                } else {
                    root.groundPage = 0
                    root.blocksTool = tool
                }
            }
            else if ([App.SpaceEditSession.SelectObject, App.SpaceEditSession.PlaceDesk, App.SpaceEditSession.PlaceChair, App.SpaceEditSession.PlacePlanter, App.SpaceEditSession.MoveObject, App.SpaceEditSession.DeleteObject, App.SpaceEditSession.PlaceMonitor, App.SpaceEditSession.PlaceCatalogItem].includes(root.scene.editor.tool)) {
                root.objectsTool = root.scene.editor.tool
                editor.currentIndex = 0
            }
            else if (root.scene.editor.tool === App.SpaceEditSession.Teleport && editor.currentIndex === 1)
                editor.currentIndex = 0
        }
    }

    DiscordDialog {
        id: discardChanges
        objectName: "discardSpaceChangesDialog"
        title: qsTr("Discard changes?")
        preferredWidth: 420
        acceptText: qsTr("Discard changes")
        rejectText: qsTr("Keep editing")
        acceptVariant: "danger"
        acceptObjectName: "discardSpaceChangesButton"
        onAccepted: root.scene.editor.discardEdits()
        Label {
            width: parent.width
            text: qsTr("Your unsaved changes to this Space will be lost.")
            textFormat: Text.PlainText
            color: Theme.textNormal
            wrapMode: Text.WordWrap
        }
        Connections {
            target: root.scene.editor
            function onChanged() { if (!root.scene.editor.editing) discardChanges.close() }
        }
    }

    component ToolSpin: SpinBox {
        palette.base: Theme.bgTertiary
        palette.text: Theme.textNormal
        palette.button: Theme.bgHover
        palette.buttonText: Theme.textNormal
        palette.highlight: Theme.brand
        palette.highlightedText: Theme.textOnAccent
        font.pixelSize: Theme.fontBody
    }

    component HelpLabel: Label {
        textFormat: Text.PlainText
        wrapMode: Text.WordWrap
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        Layout.fillWidth: true
    }

    GridLayout {
        anchors { fill: parent; margins: root.compactLayout ? Theme.space4 : Theme.space8 }
        columns: root.compactLayout ? 1 : 4
        columnSpacing: Theme.space4
        rowSpacing: Theme.space4
        enabled: !root.scene.editor.busy || root.scene.editor.rotating

        Rectangle {
            visible: !root.scene.live && !root.compactLayout
            Layout.row: 0
            Layout.column: 3
            Layout.preferredWidth: 190
            Layout.fillHeight: true
            color: Theme.bgSecondary
            radius: Theme.radiusSurface
            ColumnLayout {
                anchors { fill: parent; margins: Theme.space12 }
                spacing: Theme.space12
                Label {
                    text: qsTr("Neighborhood")
                    font { pixelSize: Theme.fontTitle; bold: true }
                    color: Theme.textStrong
                }
                HelpLabel { text: qsTr("An optional atlas. Entrances can lead to the same Space.") }
                Repeater {
                    model: root.scene.editor.placements
                    DiscordButton {
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.label
                        variant: root.scene.editor.activeSpace === modelData.space ? "neutral" : "secondary"
                        onClicked: root.scene.editor.openSpace(modelData.space)
                    }
                }
                Label {
                    text: qsTr("Standalone")
                    font { pixelSize: Theme.fontMd; bold: true }
                    color: Theme.textStrong
                }
                DiscordButton {
                    text: qsTr("Quiet Space")
                    Layout.fillWidth: true
                    variant: root.scene.editor.activeSpace === "quiet" ? "neutral" : "secondary"
                    onClicked: root.scene.editor.openSpace("quiet")
                }
                Item { Layout.fillHeight: true }
                HelpLabel { text: qsTr("LOCAL EDITOR\nRooms and voice targets are saved locally. Voice is not connected.") }
            }
        }

        ColumnLayout {
            Layout.row: 0
            Layout.column: root.compactLayout ? 0 : 2
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            spacing: Theme.space4
            GridLayout {
                id: spaceToolbar
                objectName: "spaceToolbar"
                Layout.fillWidth: true
                Layout.rightMargin: root.headerInset
                columns: 2
                columnSpacing: Theme.space8
                rowSpacing: Theme.space8
                Label {
                    objectName: "spaceTitle"
                    visible: !root.compactLayout || (root.scene.live && !root.scene.editor.editing)
                    text: root.scene.editor.activeName
                    textFormat: Text.PlainText
                    font { pixelSize: Theme.fontH1; bold: true }
                    color: Theme.textStrong
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    elide: Text.ElideRight
                }
                RowLayout {
                    Layout.alignment: Qt.AlignRight
                    DiscordButton { objectName: "stopSpaceMovement"; text: qsTr("Stop"); compact: true; variant: "neutral"; visible: root.scene.moving; onClicked: root.scene.stopMovement() }
                    DiscordButton {
                        objectName: "editSpaceButton"
                        enabled: !root.scene.editor.saving
                        visible: root.scene.live && root.scene.editor.canEdit && !root.scene.editor.roomEditing
                        text: root.compactLayout ? (root.scene.editor.editing ? qsTr("Exit") : qsTr("Edit")) : root.scene.editor.editing ? qsTr("Exit editor") : qsTr("Edit Space")
                        compact: root.compactLayout
                        variant: "neutral"
                        onClicked: {
                            if (root.scene.editor.editing && root.scene.editor.unsavedChanges)
                                discardChanges.open()
                            else if (root.scene.editor.editing)
                                root.scene.editor.discardEdits()
                            else
                                root.scene.editor.editing = true
                        }
                    }
                    DiscordButton {
                        objectName: "manageSpaceRoomsButton"
                        enabled: !root.scene.editor.saving
                        visible: !root.scene.live || (root.scene.editor.canManageRooms && (!root.scene.editor.editing || root.scene.editor.roomEditing))
                        compact: root.compactLayout
                        text: root.scene.editor.roomEditing ? qsTr("Exit Rooms") : qsTr("Rooms")
                        variant: "neutral"
                        onClicked: {
                            if (root.scene.editor.roomEditing) {
                                if (root.scene.editor.unsavedChanges) discardChanges.open()
                                else root.scene.editor.discardEdits()
                            } else root.scene.editor.startRoomEditing()
                        }
                    }
                }
            }
            RowLayout {
                visible: !root.scene.live || root.scene.editor.editing
                DiscordButton {
                    id: undoButton
                    objectName: "spaceUndoEdit"
                    text: qsTr("Undo"); compact: true; variant: "neutral"
                    enabled: root.scene.editor.canUndo
                    onClicked: root.scene.editor.undoEdit()
                    Loader {
                        active: undoButton.hovered
                        sourceComponent: PlainToolTip {
                            parent: undoButton
                            visible: true
                            text: undoShortcut.nativeText ? qsTr("Undo (%1)").arg(undoShortcut.nativeText) : qsTr("Undo")
                        }
                    }
                }
                DiscordButton {
                    id: redoButton
                    objectName: "spaceRedoEdit"
                    text: qsTr("Redo"); compact: true; variant: "neutral"
                    enabled: root.scene.editor.canRedo
                    onClicked: root.scene.editor.redoEdit()
                    Loader {
                        active: redoButton.hovered
                        sourceComponent: PlainToolTip {
                            parent: redoButton
                            visible: true
                            text: redoShortcut.nativeText ? qsTr("Redo (%1)").arg(redoShortcut.nativeText) : qsTr("Redo")
                        }
                    }
                }
                DiscordCheckBox {
                    objectName: "spaceMonitorLabelsToggle"
                    text: qsTr("Show monitor labels")
                    palette.windowText: Theme.textNormal
                    visible: !root.compactLayout && root.scene.editor.monitors.length > 0 && !root.scene.editor.roomEditing
                    checked: root.monitorLabelsVisible
                    onToggled: root.monitorLabelsVisible = checked
                }
                Item { Layout.fillWidth: true }
                IconButton {
                    objectName: "spacePanTool"
                    icon.source: "qrc:/icons/move-object.svg"
                    restColor: view.panTool ? Theme.bgSelected : "transparent"
                    ToolTip.visible: hovered || visualFocus
                    ToolTip.text: qsTr("Pan map")
                    Accessible.name: ToolTip.text
                    onClicked: view.panTool = !view.panTool
                }
                IconButton {
                    objectName: "spaceInspectorToggle"
                    icon.source: "qrc:/icons/space-objects.svg"
                    ToolTip.visible: hovered || visualFocus
                    ToolTip.text: qsTr("Toggle tools")
                    Accessible.name: ToolTip.text
                    onClicked: root.panelOpen = !root.panelOpen
                }
                HelpLabel { visible: !root.compactLayout && root.width >= 1140; text: root.scene.editor.tool === App.SpaceEditSession.DrawRoom ? qsTr("Outline the room on the map, then Save or Cancel in the room form - middle-drag or arrows to pan") : root.scene.editor.brushTool ? qsTr("Drag to paint - one stroke per undo - Middle-drag or arrows to pan") : qsTr("Click to use tool - middle-drag or arrows to pan") }
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.bgDeepest
                radius: Theme.radiusSurface
                SpaceView { id: view; objectName: "spaceView"; anchors.fill: parent; scene: root.scene; session: root.session; videoSinks: root.videoSinks; media: root.media; avatarTint: root.avatarTint; showObjectSelection: objectInspector.visible; showMonitorLabels: root.monitorLabelsVisible && (!root.scene.live || root.scene.editor.editing); avatarColor: name => Theme.hashColor(name, Theme.brand, root.avatarTint); onBroadcastRequested: userId => root.broadcastRequested(userId)
                    onMemberProfileRequested: (userId, anchor) => root.memberProfileRequested(userId, anchor); onMemberMenuRequested: (userId, anchor, x, y) => root.memberMenuRequested(userId, anchor, x, y) }
                Rectangle {
                    objectName: "spaceResourceFetching"
                    anchors.fill: parent
                    z: 50
                    visible: root.scene.live && (root.scene.editor.fetchingResources || root.scene.editor.resourceFailed)
                    color: Theme.bgDeepest
                    opacity: 0.94
                    radius: Theme.radiusSurface
                    MouseArea { anchors.fill: parent }
                    ColumnLayout {
                        anchors.centerIn: parent
                        width: Math.min(360, parent.width - Theme.space32)
                        spacing: Theme.space12
                        BusyIndicator { Layout.alignment: Qt.AlignHCenter; running: root.scene.editor.fetchingResources; visible: running }
                        Label { Layout.fillWidth: true; text: root.scene.editor.resourceStatus; textFormat: Text.PlainText; color: Theme.textNormal; font.pixelSize: Theme.fontMd; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter }
                        DiscordButton { objectName: "spaceRetryResources"; Layout.alignment: Qt.AlignHCenter; visible: root.scene.editor.resourceFailed && !root.scene.editor.fetchingResources; text: qsTr("Retry fetching"); onClicked: root.scene.editor.retryResources() }
                    }
                }
                component MapControls: Rectangle {
                    color: Theme.bgFloating
                    radius: 14
                    border.color: Theme.divider
                    implicitWidth: childrenRect.width + 8
                    implicitHeight: childrenRect.height + 8
                }
                MapControls {
                    id: floorControls
                    anchors { left: parent.left; top: parent.top; margins: 10 }
                    RowLayout {
                        x: 4; y: 4
                        spacing: Theme.space4
                        SpaceFloorControls { visible: !root.compactLayout; scene: root.scene }
                        DiscordButton {
                            compact: true
                            visible: root.compactLayout
                            objectName: "spaceCompactFloor"
                            text: qsTranslate("SpaceFloorControls", "Floor") + " " + root.scene.canvas.viewedFloor
                            onClicked: {
                                const floors = root.scene.canvas.floors
                                if (floors.length > 1)
                                    root.scene.canvas.viewedFloor = floors[(floors.indexOf(root.scene.canvas.viewedFloor) + 1) % floors.length]
                            }
                        }
                        IconButton {
                            id: wallVisibilityButton
                            readonly property var modes: [
                                {value: App.SpaceCanvas.ShowAllWalls, label: qsTr("Show all walls")},
                                {value: App.SpaceCanvas.CutawayWalls, label: qsTr("Show back walls")},
                                {value: App.SpaceCanvas.ShowLowWalls, label: qsTr("Show low walls")}
                            ]
                            readonly property int modeIndex: modes.findIndex(mode => mode.value === root.scene.canvas.wallMode)
                            objectName: "spaceWallVisibility"
                            icon.source: "qrc:/icons/space.svg"
                            Accessible.name: modes[modeIndex]?.label ?? ""
                            onClicked: root.scene.canvas.wallMode = modes[(modeIndex + 1) % modes.length].value
                            Loader {
                                active: wallVisibilityButton.hovered && wallVisibilityButton.Accessible.name !== ""
                                sourceComponent: PlainToolTip {
                                    parent: wallVisibilityButton
                                    visible: true
                                    text: wallVisibilityButton.Accessible.name
                                }
                            }
                        }
                    }
                }
                MapControls {
                    id: zoomControls
                    objectName: "spaceZoomControls"
                    readonly property bool stackBelowFloor: floorControls.implicitWidth + implicitWidth + 28 > parent.width
                    anchors {
                        right: parent.right
                        rightMargin: 10
                        top: stackBelowFloor ? floorControls.bottom : parent.top
                        topMargin: stackBelowFloor ? Theme.space4 : 10
                    }
                    RowLayout {
                        x: 4; y: 4
                        spacing: 0
                        DiscordButton { text: "−"; compact: true; onClicked: view.zoom = Math.max(0.5, view.zoom - 0.25) }
                        DiscordButton { text: Math.round(view.zoom * 100) + "%"; compact: true; onClicked: view.zoom = 1 }
                        DiscordButton { text: "+"; compact: true; onClicked: view.zoom = Math.min(2, view.zoom + 0.25) }
                    }
                }
                MapControls {
                    anchors {
                        right: parent.right
                        rightMargin: 10
                        top: root.compactLayout ? zoomControls.bottom : undefined
                        topMargin: Theme.space4
                        bottom: root.compactLayout ? undefined : parent.bottom
                        bottomMargin: 16
                    }
                    SpaceCameraControls { x: 4; y: 4; canvas: root.scene.canvas }
                }
                MouseArea {
                    anchors.fill: parent
                    visible: voiceRoomsOverlay.visible
                    acceptedButtons: Qt.AllButtons
                    onClicked: root.closeRooms()
                    onWheel: event => event.accepted = true
                    Rectangle { anchors.fill: parent; color: Theme.scrim; opacity: 0.27 }
                    Shortcut { sequence: "Escape"; enabled: voiceRoomsOverlay.visible; onActivated: root.closeRooms() }
                }
                component AddActivityButton: IconButton {
                    implicitWidth: 38
                    implicitHeight: 38
                    surfaceRadius: 16
                    restColor: Theme.rgbaColor(Theme.brand.r, Theme.brand.g, Theme.brand.b, 0.18)
                    icon.source: "qrc:/icons/server-tag-rocket.svg"
                    iconSize: 21
                    enabled: !(root.session?.activities.pending ?? true)
                    ToolTip.visible: hovered || visualFocus
                    ToolTip.text: qsTr("Add activity")
                    Accessible.name: ToolTip.text
                    onClicked: {
                        root.closeRooms()
                        root.session?.activities.showPicker()
                    }
                    Rectangle {
                        anchors { right: parent.right; bottom: parent.bottom }
                        width: 16; height: 16; radius: 8
                        color: Theme.brand
                        IconBox { anchors.centerIn: parent; source: "qrc:/icons/plus.svg"; size: 12; color: Theme.textOnAccent }
                    }
                }
                Rectangle {
                    id: roomBar
                    objectName: "spaceRoomBar"
                    readonly property var current: voiceRoomsOverlay.availableRooms.find(room => room.current)
                        ?? voiceRoomsOverlay.availableRooms.find(room => room.global)
                    readonly property bool connected: root.roomVoiceActive && root.voiceRoomId === current?.id
                    readonly property var apps: root.channelActivities[root.scene.serverId + ":" + current?.voiceChannelId] ?? []
                    readonly property bool canStart: root.roomVoiceActive && root.activitiesAvailable
                        && (root.session?.activities.supported ?? false)
                    visible: root.scene.live && !root.scene.editor.editing && voiceRoomsOverlay.availableRooms.length > 0
                    onVisibleChanged: if (!visible && root.roomsExpanded) root.closeRooms()
                    onAppsChanged: if (root.showRoomApps && !apps.length) root.closeRooms()
                    anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: Theme.space16 }
                    width: Math.min(480, Math.max(0, parent.width - 24), roomBarContent.implicitWidth + 18)
                    height: 50
                    radius: height / 2
                    color: Theme.bgFloating
                    border.color: Theme.divider
                    MouseArea { anchors.fill: parent }
                    RowLayout {
                        id: roomBarContent
                        anchors { fill: parent; leftMargin: 12; rightMargin: 6 }
                        spacing: Theme.space8
                        AbstractButton {
                            id: roomSwitch
                            objectName: "spaceToggleRooms"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            implicitWidth: contentItem.implicitWidth + 12
                            implicitHeight: 42
                            leftPadding: 4
                            rightPadding: 8
                            hoverEnabled: true
                            text: roomBar.current?.name ?? qsTr("Rooms")
                            Accessible.name: qsTr("Rooms") + ", " + text
                            background: Rectangle {
                                radius: height / 2
                                color: roomSwitch.hovered ? Theme.bgHover : "transparent"
                                border.width: roomSwitch.visualFocus ? 1 : 0
                                border.color: Theme.focusRing
                            }
                            contentItem: RowLayout {
                                spacing: Theme.space8
                                IconBox { source: "qrc:/icons/volume.svg"; size: 18; color: roomBar.connected ? Theme.green : Theme.textMuted }
                                Label {
                                    text: roomSwitch.text
                                    color: Theme.textStrong
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    font { pixelSize: Theme.fontBody; bold: true }
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                }
                                Row {
                                    spacing: -7
                                    Repeater {
                                        model: (roomBar.current?.members ?? []).slice(0, view.width < 360 ? 1 : 3)
                                        Rectangle {
                                            id: miniMember
                                            required property var modelData
                                            width: 28; height: 28; radius: 14
                                            color: Theme.bgFloating
                                            AvatarBox {
                                                anchors.centerIn: parent
                                                size: 24
                                                avatarTint: root.avatarTint
                                                displayName: miniMember.modelData.name
                                                avatarUrl: miniMember.modelData.avatarUrl ?? ""
                                            }
                                        }
                                    }
                                }
                                IconBox { source: "qrc:/icons/chevron-down.svg"; rotation: root.roomsExpanded && !root.showRoomApps ? 0 : 180; size: 16; color: Theme.textMuted }
                            }
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                            onClicked: root.toggleRooms(false)
                        }
                        Rectangle {
                            visible: quickApps.visible || quickAdd.visible
                            implicitWidth: 1; implicitHeight: 24
                            color: Theme.divider
                        }
                        AddActivityButton {
                            id: quickAdd
                            objectName: "spaceAddActivity"
                            visible: roomBar.connected && roomBar.canStart && !roomBar.apps.length && !root.roomsExpanded
                        }
                        AbstractButton {
                            id: quickApps
                            objectName: "spaceRoomApps"
                            visible: roomBar.apps.length > 0
                            implicitHeight: 40
                            implicitWidth: contentItem.implicitWidth + 8
                            Accessible.name: qsTranslate("ActivityPicker", "Activities")
                            contentItem: RowLayout {
                                spacing: Theme.space4
                                Repeater {
                                    model: roomBar.apps.slice(0, 2)
                                    Rectangle {
                                        id: appBadge
                                        required property var modelData
                                        implicitWidth: 32; implicitHeight: 32; radius: 12
                                        color: quickApps.hovered || quickApps.visualFocus ? Theme.bgHover : Theme.bgSelected
                                        Image {
                                            id: appImage
                                            anchors.centerIn: parent
                                            source: appBadge.modelData.iconUrl ?? ""
                                            sourceSize: Qt.size(22, 22)
                                            asynchronous: true
                                        }
                                        IconBox { anchors.centerIn: parent; visible: appImage.status !== Image.Ready; source: "qrc:/icons/server-tag-rocket.svg"; size: 18; color: Theme.textNormal }
                                    }
                                }
                                Label { visible: roomBar.apps.length > 2; text: "+" + (roomBar.apps.length - 2); color: Theme.textStrong; textFormat: Text.PlainText }
                            }
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                            onClicked: root.toggleRooms(true)
                        }
                    }
                }
                ScrollView {
                    id: voiceRoomsOverlay
                    objectName: "spaceVoiceRoomsPanel"
                    readonly property var availableRooms: root.scene.voiceRooms.filter(room => room.current || room.voice)
                        .slice().sort((left, right) => Number(right.global) - Number(left.global) || left.id - right.id)
                    anchors { horizontalCenter: parent.horizontalCenter; bottom: roomBar.top; bottomMargin: Theme.space8 }
                    width: Math.min(356, Math.max(0, parent.width - 20))
                    height: Math.min(contentHeight + 20, Math.max(0, roomBar.y - 20))
                    visible: roomBar.visible && root.roomsExpanded
                    padding: 10
                    background: Rectangle {
                        color: Theme.bgFloating
                        radius: 18
                        border.color: Theme.divider
                    }
                    contentWidth: availableWidth
                    contentHeight: roomList.implicitHeight
                    clip: true
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {}
                    Connections {
                        target: voiceRoomsOverlay.contentItem as Flickable
                        function onContentYChanged() { root.dismissRoomStreamPreview() }
                    }
                    ColumnLayout {
                        id: roomList
                        width: voiceRoomsOverlay.availableWidth
                        spacing: Theme.space4
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: Theme.space8
                            Label {
                                Layout.fillWidth: true
                                text: root.showRoomApps ? qsTranslate("ActivityPicker", "Activities") : qsTr("Rooms")
                                color: Theme.textStrong
                                font { pixelSize: Theme.fontMd; bold: true }
                            }
                            IconButton {
                                objectName: "spaceCloseRooms"
                                icon.source: "qrc:/icons/x.svg"
                                Accessible.name: qsTranslate("ActivityPicker", "Close")
                                onClicked: root.closeRooms()
                            }
                        }
                        Repeater {
                            model: root.roomsExpanded ? voiceRoomsOverlay.availableRooms : []
                            Rectangle {
                                id: conversation
                                required property var modelData
                                readonly property bool voiceCurrent: root.roomVoiceActive && root.voiceRoomId === modelData.id
                                function requestRoom(phone: bool) {
                                    if (phone && voiceCurrent)
                                        root.leaveRoomVoiceRequested()
                                    else if (modelData.global && root.session)
                                        root.session.joinSpaceRoom(root.scene.serverId, root.scene.channelId, modelData.id, modelData.floor)
                                    else if (!modelData.current)
                                        root.scene.moveToRoom(modelData.id, phone)
                                    else if (!voiceCurrent)
                                        root.joinRoomVoiceRequested()
                                }
                                readonly property var orderedMembers: modelData.members.slice().sort((a, b) => Number(b.inVoice ?? false) - Number(a.inVoice ?? false))
                                readonly property var activities: root.channelActivities[root.scene.serverId + ":" + modelData.voiceChannelId] ?? []
                                objectName: "spaceVoiceRoom"
                                visible: !root.showRoomApps || modelData.id === roomBar.current?.id
                                Layout.fillWidth: true
                                implicitHeight: roomContents.implicitHeight + Theme.space8 * 2
                                radius: Theme.radiusSurface
                                color: modelData.current ? Theme.rgbaColor(Theme.brand.r, Theme.brand.g, Theme.brand.b, 0.14) : "transparent"
                                // Block map gestures inside the card, including gaps between controls.
                                MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons }
                                ColumnLayout {
                                    id: roomContents
                                    anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.space8 }
                                    spacing: Theme.space4
                                    Label {
                                        objectName: "spaceQuietRoomName"
                                        visible: !conversation.modelData.voice
                                        text: conversation.modelData.name
                                        textFormat: Text.PlainText
                                        color: conversation.modelData.global ? Theme.textNormal : conversation.modelData.color
                                        Layout.fillWidth: true
                                        wrapMode: Text.WordWrap
                                    }
                                    AbstractButton {
                                        id: roomHeader
                                        objectName: "moveToSpaceRoom"
                                        visible: conversation.modelData.voice
                                        Layout.fillWidth: true
                                        implicitHeight: 40
                                        text: conversation.modelData.name
                                        hoverEnabled: true
                                        background: Rectangle {
                                            radius: Theme.radiusControl
                                            color: roomHeader.hovered || roomHeader.activeFocus ? Theme.bgHover : "transparent"
                                            border.width: roomHeader.activeFocus ? 1 : 0
                                            border.color: Theme.focusRing
                                        }
                                        contentItem: RowLayout {
                                            spacing: Theme.space8
                                            IconBox { source: "qrc:/icons/volume.svg"; size: 16; color: conversation.voiceCurrent ? Theme.green : Theme.textMuted }
                                            Label {
                                                text: roomHeader.text
                                                textFormat: Text.PlainText
                                                objectName: "spaceVoiceRoomName"
                                                color: conversation.voiceCurrent
                                                    ? conversation.modelData.global ? Theme.textNormal : conversation.modelData.color
                                                    : Theme.textMuted
                                                font { pixelSize: Theme.fontBody; bold: true }
                                                elide: Text.ElideRight
                                                Layout.fillWidth: true
                                            }
                                            Label {
                                                textFormat: Text.PlainText
                                                text: conversation.modelData.members.length
                                                color: Theme.textMuted
                                                font.pixelSize: Theme.fontCaption
                                            }
                                            AddActivityButton {
                                                objectName: "spaceRoomAddActivity"
                                                visible: conversation.voiceCurrent && roomBar.canStart
                                            }
                                            IconButton {
                                                objectName: "spaceRoomVoiceToggle"
                                                implicitWidth: 40
                                                implicitHeight: 40
                                                visible: conversation.modelData.voice
                                                enabled: conversation.modelData.current || root.session !== null
                                                icon.source: conversation.voiceCurrent ? "qrc:/icons/phone-off.svg" : "qrc:/icons/phone.svg"
                                                iconColor: conversation.voiceCurrent ? Theme.textNormal : Theme.textMuted
                                                ToolTip.visible: hovered
                                                ToolTip.text: conversation.voiceCurrent ? qsTr("Leave voice chat") : qsTr("Join voice chat")
                                                Accessible.name: ToolTip.text
                                                onClicked: conversation.requestRoom(true)
                                            }
                                        }
                                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                                        onClicked: conversation.requestRoom(false)
                                    }

                                    Repeater {
                                        model: conversation.activities
                                        RowLayout {
                                            id: activityRow
                                            required property var modelData
                                            readonly property App.ActivitySession activitySession: {
                                                const sessions = root.session?.activities?.sessions ?? []
                                                return sessions.find(item => item.activityId === (modelData.activityId ?? modelData.id)) ?? null
                                            }
                                            Layout.fillWidth: true
                                            Layout.leftMargin: Theme.space16
                                            spacing: Theme.space4
                                            ActivityChip {
                                                objectName: "spaceRoomActivity"
                                                summary: activityRow.modelData
                                                session: root.session
                                                media: root.media
                                                videoSinks: root.videoSinks
                                                channelId: conversation.modelData.voiceChannelId
                                                enabled: conversation.voiceCurrent && root.activitiesAvailable
                                                    && root.session !== null && root.session.activities.supported
                                                canConnect: enabled
                                                joined: activityRow.activitySession?.joined ?? false
                                                current: activityRow.activitySession !== null
                                                    && root.session?.activities.currentSession === activityRow.activitySession
                                                onHoveredChanged: if (hovered) root.dismissRoomStreamPreview()
                                                onOpenRequested: root.roomActivityRequested(summary.appId)
                                            }
                                            ActivityAudioButton {
                                                activities: root.session?.activities ?? null
                                                session: activityRow.activitySession
                                                visible: activityRow.activitySession !== null && audioAvailable
                                                serverId: root.scene.serverId
                                                channelId: conversation.modelData.voiceChannelId
                                            }
                                            Item { Layout.fillWidth: true }
                                        }
                                    }
                                    Repeater {
                                        model: !root.showRoomApps && conversation.modelData.voice ? conversation.orderedMembers : []
                                        ColumnLayout {
                                            id: occupantRow
                                            required property var modelData
                                            required property int index
                                            Layout.fillWidth: true
                                            spacing: Theme.space4
                                            ColumnLayout {
                                                objectName: "spaceRoomNonVoiceDivider"
                                                visible: !(occupantRow.modelData.inVoice ?? false) && (occupantRow.index === 0 || (conversation.orderedMembers[occupantRow.index - 1].inVoice ?? false))
                                                Layout.fillWidth: true
                                                Layout.topMargin: Theme.space4
                                                spacing: Theme.space4
                                                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.divider }
                                                Label {
                                                    text: qsTr("In room, not in voice")
                                                    color: Theme.textMuted
                                                    font.pixelSize: Theme.fontCaption
                                                    Layout.fillWidth: true
                                                    wrapMode: Text.WordWrap
                                                }
                                            }
                                            MemberRow {
                                                id: roomMember
                                                readonly property var modelData: occupantRow.modelData
                                                objectName: "spaceRoomMember"
                                                Layout.fillWidth: true
                                                avatarTint: root.avatarTint
                                                key: "u:" + modelData.userId
                                                label: modelData.name
                                                avatarUrl: modelData.avatarUrl ?? ""
                                                displayNameStyle: modelData.displayNameStyle ?? ""
                                                displayNameFont: modelData.displayNameFont ?? ""
                                                displayNameColor: modelData.displayNameColor ?? ""
                                                voice: modelData.inVoice ? modelData.voice : App.VoiceMode.Active
                                                inCall: modelData.inVoice ?? false
                                                voiceDisconnected: !(modelData.inVoice ?? false)
                                                speaking: inCall && (root.scene.speakingUsers[String(modelData.userId)] ?? false)
                                                streaming: inCall && (modelData.streaming ?? false)
                                                camera: inCall && (modelData.camera ?? false)
                                                isYou: modelData.isYou ?? false
                                                activityParticipant: inCall && conversation.activities.some(activity =>
                                                    (activity.participantUserIds ?? []).indexOf(roomMember.modelData.userId) >= 0)
                                                streamPreviewEnabled: root.roomStreamPreviewAvailable && conversation.voiceCurrent
                                                    && root.session?.call?.channelId === conversation.modelData.voiceChannelId
                                                onStreamHoveredChanged: root.hoverRoomStream(roomMember)
                                                onStreamPreviewRequested: root.showRoomStreamPreview(roomMember)
                                                onStreamingChanged: if (!streaming && root.streamPreviewRow === roomMember) root.dismissRoomStreamPreview()
                                                onInCallChanged: if (!inCall && root.streamPreviewRow === roomMember) root.dismissRoomStreamPreview()
                                                onProfileRequested: {
                                                    root.dismissRoomStreamPreview()
                                                    root.memberProfileRequested(modelData.userId, roomMember)
                                                }
                                                onMenuRequested: (x, y) => {
                                                    root.dismissRoomStreamPreview()
                                                    root.memberMenuRequested(modelData.userId, roomMember, x, y)
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Label {
                visible: root.scene.editor.status.length > 0 && (!root.compactLayout || root.scene.editor.editing)
                maximumLineCount: root.compactLayout ? 1 : 2
                elide: Text.ElideRight
                text: root.scene.editor.status
                textFormat: Text.PlainText
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
                Layout.minimumHeight: root.compactLayout ? 18 : 36
                color: Theme.textNormal
                font.pixelSize: Theme.fontBody
            }
        }

        GridLayout {
            Layout.row: root.compactLayout ? 2 : 0
            Layout.column: 0
            Layout.fillWidth: root.compactLayout
            Layout.alignment: Qt.AlignTop
            columns: root.compactLayout ? 5 : 1
            rowSpacing: Theme.space4
            columnSpacing: Theme.space4
            enabled: !root.scene.editor.busy
            visible: (!root.scene.live || root.scene.editor.editing) && !root.scene.editor.roomEditing
            Repeater {
                model: [{section: 0, name: qsTr("Objects"), icon: "space-objects"},
                        {section: 1, name: qsTr("Floor"), icon: "space"},
                        {section: 4, name: qsTr("Walls"), icon: "space-walls"},
                        {section: 2, name: qsTr("Tools"), icon: "space-effects"},
                        {section: 3, name: qsTr("Map"), icon: "maximize"}]
                DiscordButton {
                    id: sectionButton
                    required property var modelData
                    readonly property int section: modelData.section
                    readonly property bool selected: (editor.currentIndex === 3 ? 4 : editor.currentIndex === 0 ? 0 : root.groundPage + 1) === section
                    objectName: "spaceEditorSection" + section
                    Accessible.name: modelData.name
                    Layout.fillWidth: true
                    Layout.preferredWidth: root.compactLayout ? 76 : 96
                    Layout.minimumWidth: 0
                    Layout.preferredHeight: 54
                    variant: selected ? "neutral" : "secondary"
                    leftPadding: Theme.space4
                    rightPadding: Theme.space4
                    contentItem: ColumnLayout {
                        spacing: Theme.space4
                        IconBox {
                            source: "qrc:/icons/" + sectionButton.modelData.icon + ".svg"
                            size: 18
                            color: sectionButton.selected ? Theme.brand : Theme.textMuted
                            Layout.alignment: Qt.AlignHCenter
                        }
                        Label {
                            textFormat: Text.PlainText
                            text: sectionButton.section === 2 && root.width < 460 ? qsTr("Brushes") : sectionButton.modelData.name
                            font.pixelSize: Theme.fontCaption
                            color: sectionButton.selected ? Theme.textStrong : Theme.textMuted
                            Layout.alignment: Qt.AlignHCenter
                        }
                    }
                    onClicked: root.activateSection(section)
                }
            }
        }
        Rectangle {
            objectName: "spaceEditorPanel"
            visible: (!root.scene.live || root.scene.editor.editing) && root.panelOpen
            Layout.row: root.compactLayout ? 1 : 0
            Layout.column: root.compactLayout ? 0 : 1
            Layout.preferredWidth: root.compactLayout ? root.width : 300
            Layout.minimumWidth: 0
            Layout.fillWidth: root.compactLayout
            Layout.preferredHeight: root.compactLayout ? Math.min(350, root.height * 0.43) : -1
            Layout.fillHeight: !root.compactLayout
            color: Theme.bgSecondary
            radius: Theme.radiusSurface
            ColumnLayout {
                anchors { fill: parent; margins: Theme.space12 }
                spacing: Theme.space12
                DiscordComboBox {
                    objectName: "spaceDownloadDefaultPack"
                    visible: root.scene.live && !root.scene.editor.roomEditing
                    Layout.fillWidth: true
                    model: root.scene.editor.resourcePacks
                    textRole: "name"
                    valueRole: "id"
                    enabledRole: "available"
                    currentIndex: model.findIndex(pack => pack.id === root.scene.editor.selectedPack)
                    enabled: !root.scene.editor.fetchingResources && !root.scene.editor.busy
                    onActivated: index => root.scene.editor.selectResourcePack(model[index].id)
                }
                Label {
                    visible: root.scene.editor.roomEditing
                    text: qsTr("Rooms")
                    color: Theme.textStrong
                    font.pixelSize: Theme.fontTitle
                }
                ScrollView {
                    id: inspectorScroll
                    objectName: "spaceInspectorScroll"
                    WheelHandler {
                        parent: inspectorScroll.contentItem
                        target: null
                        acceptedModifiers: Qt.ControlModifier
                        onWheel: event => {
                            view.zoom = Math.max(0.5, Math.min(2, view.zoom * Math.pow(1.1, event.angleDelta.y / 120)))
                            event.accepted = true
                        }
                    }
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: availableWidth
                    ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                    ScrollBar.vertical: DiscordScrollBar {}
                    StackLayout {
                        id: editor
                        objectName: "spaceEditor"
                        width: parent.width
                        enabled: !root.scene.editor.busy
                        currentIndex: root.groundPage===2 || root.scene.editor.boundsPending || root.scene.editor.brushTool ? 2 : [App.SpaceEditSession.DrawRoom, App.SpaceEditSession.SelectRoom].includes(root.scene.editor.tool) ? 1 : 0
                        SpaceObjectInspector { id: objectInspector; scene: root.scene }
                        SpaceRoomPanel {
                            scene: root.scene
                            monitorLabelsVisible: root.monitorLabelsVisible
                            onMonitorLabelsToggled: checked => root.monitorLabelsVisible = checked
                            connectionUsers: root.session ? root.session.directory.members.map(member => ({
                                userId: member.userId ?? member.id,
                                name: member.displayName ?? member.name ?? member.username
                            })) : root.scene.members
                        }
                        ColumnLayout {
                            spacing: Theme.space12
                            RowLayout {
                                Layout.fillWidth: true
                                Label {
                                    text: root.groundPage === 2 ? qsTr("Map") : root.groundPage === 1 ? qsTr("Tools") : qsTr("Floor")
                                    color: Theme.textStrong
                                    font.pixelSize: Theme.fontTitle
                                    Layout.fillWidth: true
                                }
                                Label {
                                    objectName: "spaceFloorSize"
                                    textFormat: Text.PlainText
                                    visible: root.groundPage !== 1
                                    text: root.scene.editor.mapWidth + " × " + root.scene.editor.mapHeight
                                    color: Theme.textMuted
                                }
                            }
                            GridLayout {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                columns: 2
                                uniformCellWidths: true
                                columnSpacing: Theme.space4
                                visible: root.groundPage === 0
                                DiscordButton {
                                    text: qsTr("Material")
                                    Layout.fillWidth: true
                                    leftPadding: Theme.space8
                                    compact: true
                                    variant: root.scene.editor.tool !== App.SpaceEditSession.EraseGround ? "neutral" : "secondary"
                                    onClicked: {
                                        if (root.blocksTool === App.SpaceEditSession.EraseGround) {
                                            const first = root.scene.editor.groundMaterials[0]
                                            if (first) { root.scene.editor.groundMaterial = first.material; root.scene.editor.tool = first.tool }
                                        } else root.activateSection(1)
                                    }
                                }
                                DiscordButton {
                                    objectName: "spaceEraseSwatch"
                                    text: qsTr("Erase")
                                    Layout.fillWidth: true
                                    leftPadding: Theme.space8
                                    compact: true
                                    variant: root.scene.editor.tool === App.SpaceEditSession.EraseGround ? "neutral" : "secondary"
                                    onClicked: root.scene.editor.tool = App.SpaceEditSession.EraseGround
                                }
                            }
                            SpaceEffectsPalette {
                                editSession: root.scene.editor
                                heightTool: root.heightTool
                                stylesAvailable: root.scene.editor.canEditStyles
                                visible: root.groundPage === 1
                                Layout.fillWidth: true
                            }
                            DiscordComboBox {
                                objectName: "spaceBrushStyle"
                                visible: root.paintingStyle
                                Accessible.name: qsTr("Render style")
                                Layout.fillWidth: true
                                model: [qsTr("Inherit Space style")].concat(Array.from(root.scene.editor.styleNames))
                                currentIndex: root.scene.editor.styles.indexOf(root.scene.editor.brushStyle) + 1
                                onActivated: index => root.scene.editor.brushStyle = index ? root.scene.editor.styles[index - 1] : ""
                            }
                            SpaceBlockPalette { editSession: root.scene.editor; visible: root.groundPage===0; Layout.fillWidth: true }
                            RowLayout {
                                visible: root.groundPage !== 2
                                Layout.fillWidth: true
                                Label { text:qsTr("Brush size"); color:Theme.textNormal; font.pixelSize:Theme.fontBody; Layout.fillWidth:true }
                                ToolSpin { objectName:"spaceBrushSize"; from:1; to:8; value:root.scene.editor.brushSize; editable:true; onValueModified:root.scene.editor.brushSize=value }
                            }
                            RowLayout {
                                visible: root.groundPage !== 2 && !root.paintingStyle
                                Layout.fillWidth:true
                                Label {text:qsTr("Edit beneath furniture"); color:Theme.textNormal; font.pixelSize:Theme.fontBody; Layout.fillWidth:true; wrapMode:Text.WordWrap}
                                DiscordCheckBox {
                                    objectName:"spaceBrushTouchesObjects"
                                    Accessible.name:qsTr("Edit ground beneath furniture")
                                    checked:root.scene.editor.brushTouchesObjects
                                    onToggled:root.scene.editor.brushTouchesObjects=checked
                                }
                            }
                            RowLayout {
                                visible: root.paintingStyle
                                Layout.fillWidth: true
                                Label { text: qsTr("Floor"); color: Theme.textNormal; font.pixelSize: Theme.fontBody; Layout.fillWidth: true }
                                DiscordCheckBox {
                                    objectName: "spaceStyleFloor"
                                    Accessible.name: qsTr("Floor")
                                    checked: root.scene.editor.styleFloor
                                    onToggled: root.scene.editor.styleFloor = checked
                                }
                            }
                            RowLayout {
                                visible: root.paintingStyle
                                Layout.fillWidth: true
                                Label { text: qsTr("Walls"); color: Theme.textNormal; font.pixelSize: Theme.fontBody; Layout.fillWidth: true }
                                DiscordCheckBox {
                                    objectName: "spaceStyleWalls"
                                    Accessible.name: qsTr("Walls")
                                    checked: root.scene.editor.styleWalls
                                    onToggled: root.scene.editor.styleWalls = checked
                                }
                            }
                            RowLayout {
                                visible: root.paintingStyle
                                Layout.fillWidth: true
                                Label { text: qsTr("Objects"); color: Theme.textNormal; font.pixelSize: Theme.fontBody; Layout.fillWidth: true }
                                DiscordCheckBox {
                                    objectName: "spaceStyleObjects"
                                    Accessible.name: qsTr("Objects")
                                    checked: root.scene.editor.styleObjects
                                    onToggled: root.scene.editor.styleObjects = checked
                                }
                            }
                            HelpLabel { visible: root.groundPage === 1 && !root.paintingStyle; text:qsTr("Height brushes change all supporting ground beneath touched furniture together. Invalid stamps are skipped.") }
                            RowLayout {
                                visible:root.scene.editor.tool===App.SpaceEditSession.LevelGround
                                Layout.fillWidth:true
                                Label { text:qsTr("Target level"); color:Theme.textNormal; font.pixelSize:Theme.fontBody; Layout.fillWidth:true }
                                ToolSpin { objectName:"spaceGroundLevel"; from:-4; to:4; value:root.scene.editor.groundLevel; editable:true; onValueModified:root.scene.editor.groundLevel=value }
                            }
                            HelpLabel { visible: root.groundPage === 0; text:qsTr("Paint beyond the edge to extend the floor. Empty edges shrink when you finish erasing.") }
                            ColumnLayout {
                                visible:root.groundPage===2 || root.scene.editor.boundsPending
                                Layout.fillWidth:true
                            SpaceFloorControls { scene: root.scene; editable: true; Layout.fillWidth: true }
                            Label { visible: root.scene.live; text: qsTr("Space style"); color: Theme.textStrong; font.pixelSize: Theme.fontMd }
                            DiscordComboBox {
                                objectName: "spaceStylePicker"
                                visible: root.scene.live
                                Layout.fillWidth: true
                                model: root.scene.editor.styleNames
                                currentIndex: root.scene.editor.styles.indexOf(root.scene.editor.style)
                                enabled: !root.scene.editor.busy && !root.scene.editor.fetchingResources
                                onActivated: index => root.scene.editor.style = root.scene.editor.styles[index]
                            }
                            HelpLabel { visible: root.scene.live; text: qsTr("Saving fetches the selected style’s resources before displaying the new layout.") }
                            DiscordButton { text: qsTr("Set spawn point"); compact: true; variant: root.scene.editor.tool === App.SpaceEditSession.SetSpawn ? "neutral" : "secondary"; onClicked: root.scene.editor.tool = App.SpaceEditSession.SetSpawn }
                            DiscordButton { text: qsTr("Paint floor"); compact: true; Layout.fillWidth: true; onClicked: root.activateSection(1) }
                            }
                            Item { Layout.fillHeight: true }
                        }
                        SpaceWallPanel { scene: root.scene; Layout.fillWidth: true }
                    }
                }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.divider }
                Label { visible: !root.scene.live; text: qsTr("Local document"); color: Theme.textStrong; font.pixelSize: Theme.fontMd }
                TextField {
                    id: documentPathInput
                    visible: !root.scene.live
                    objectName: "spaceDocumentPath"
                    Layout.fillWidth: true
                    text: root.scene.editor.documentPath
                    placeholderText: qsTr("Path to space document")
                    font.pixelSize: Theme.fontBody
                    selectByMouse: true
                    enabled: !root.scene.editor.busy
                }
                RowLayout {
                    visible: root.scene.editor.tool !== App.SpaceEditSession.DrawRoom && (!root.scene.live || !root.scene.editor.roomEditing)
                    enabled: !root.scene.editor.busy && !root.scene.editor.saving
                    DiscordButton {
                        objectName: "saveSpaceDocument"
                        variant: "primary"
                        text: qsTr("Save"); Layout.fillWidth: true
                        enabled: (!root.scene.live || root.scene.editor.unsavedChanges) && !root.scene.editor.boundsPending && root.scene.editor.tool !== App.SpaceEditSession.DrawRoom
                        onClicked: { root.scene.editor.documentPath = documentPathInput.text; root.scene.editor.saveDocument() }
                    }
                    DiscordButton {
                        text: qsTr("Reload"); Layout.fillWidth: true; variant: "neutral"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Discard unsaved edits and reload the layout")
                        onClicked: { root.scene.editor.documentPath = documentPathInput.text; root.scene.editor.loadDocument() }
                    }
                }
            }
        }
    }
}
