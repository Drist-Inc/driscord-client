pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

Item {
    id: stage

    required property App.Media media
    required property App.VideoSinks videoSinks
    required property App.AvatarTint avatarTint
    required property App.Call call
    property bool mobile: Platform.isMobile
    property bool fullscreen: false
    property bool fullscreenControlsVisible: false
    property real bottomOverlayInset: 0
    property bool stripOpen: true
    property bool stripToggleAvailable: true
    property bool dragWindow: false
    property bool showStreamStats: false
    property int presentation: App.VisibleTiles.All
    property bool columnMode: false
    property int columnFirstRow: 0

    readonly property bool enlarged: !stage.columnMode && stage.call.focusKey !== "" && stage.focusedRow >= 0
    readonly property MediaTile focusedTile: tiles.itemAt(stage.focusedRow) as MediaTile
    readonly property int gap: Theme.space8
    readonly property int count: tiles.count
    readonly property int focusedRow: stage.presentation === App.VisibleTiles.Speaker ? -1 : visibleTiles.focusedRow
    readonly property int columnPageSize: Math.min(stage.count,
        Math.max(1, Math.floor((stage.height + stage.gap) / (Theme.dp(96) + stage.gap))))
    readonly property int columnLastStart: stage.count - stage.columnPageSize
    readonly property real columnTileHeight: Math.max(0, Math.min(stage.width * 9 / 16,
        (stage.height - Math.max(0, stage.columnPageSize - 1) * stage.gap) / Math.max(1, stage.columnPageSize)))
    readonly property real columnStep: stage.columnTileHeight + stage.gap
    readonly property bool columnCanScrollUp: stage.columnMode && stage.columnFirstRow > 0
    readonly property bool columnCanScrollDown: stage.columnMode && stage.columnFirstRow < stage.columnLastStart
    readonly property bool presentingVideo: {
        for (let index = 0; index < tiles.count; ++index) {
            const tile = tiles.itemAt(index) as MediaTile;
            if (tile && tile.presentationVisible && tile.hasFrame && tile.width > 0 && tile.height > 0)
                return true;
        }
        return false;
    }
    readonly property int stripCount: count - (focusedRow >= 0 ? 1 : 0)
    readonly property bool stripShown: !fullscreen && enlarged && stripOpen && stripCount > 0
    readonly property bool sideStrip: stage.mobile && !fullscreen && enlarged && stripCount > 0 && width > height
    readonly property real stripSize: Math.max(64, Math.min(126, height * 0.2))
    readonly property int stripToggleSize: stage.mobile ? 44 : Theme.controlHeightCompact
    readonly property real sideStripWidth: stripShown ? Math.max(stripToggleSize, Math.min(126, width * 0.18)) : stripToggleSize
    readonly property real sideTileHeight: Math.max(stripToggleSize, sideStripWidth * 9 / 16)
    readonly property real stripInset: stage.mobile && !sideStrip && stripShown ? stripToggleSize + gap : 0
    readonly property real stripHeight: sideStrip ? 0 : stripShown ? stripSize
        : (stage.mobile && !fullscreen && enlarged && stripCount > 0 ? stripToggleSize : 0)
    readonly property real stripTileWidth: sideStrip ? sideStripWidth : Math.min(stripSize * 16 / 9,
        (width - stripInset - (stripCount - 1) * gap) / Math.max(1, stripCount))
    readonly property rect focusArea: fullscreen ? Qt.rect(0, 0, width, height)
        : sideStrip ? Qt.rect(0, 0, Math.max(0, width - sideStripWidth - gap), height)
        : fitted(width, height - (stripHeight > 0 ? stripHeight + gap : 0))
    readonly property var grid: bestGrid()

    signal fullscreenToggled()
    signal pictureInPictureRequested(string key)
    signal fullscreenControlsToggled()
    signal stripToggled()
    signal menuRequested(MediaTile tile, real x, real y)
    signal shareSettingsRequested(Item anchor)

    objectName: fullscreen ? "fullscreenStage" : "callStage"

    onColumnModeChanged: if (!stage.columnMode) stage.columnFirstRow = 0
    onColumnLastStartChanged: stage.columnFirstRow = Math.min(stage.columnFirstRow, stage.columnLastStart)

    HoverHandler { id: stageHover }
    App.VisibleTiles {
        id: visibleTiles
        tiles: stage.call.tiles
        excludedStream: stage.call.pictureInPictureKey
        presentation: stage.presentation
    }

    Flickable {
        id: participantStrip
        objectName: "participantSideStrip"
        visible: stage.sideStrip && stage.stripShown
        x: stage.width - width
        y: stage.stripToggleSize + stage.gap
        width: stage.sideStripWidth
        height: Math.max(0, stage.height - y)
        contentWidth: width
        contentHeight: Math.max(height, stage.stripCount * stage.sideTileHeight + Math.max(0, stage.stripCount - 1) * stage.gap)
        clip: true
        boundsBehavior: Flickable.DragAndOvershootBounds
        ScrollBar.vertical: DiscordScrollBar {}
    }

    Item {
        id: columnViewport
        objectName: "callPopOutColumnViewport"
        anchors.centerIn: parent
        width: stage.columnTileHeight * 16 / 9
        height: stage.columnPageSize * stage.columnTileHeight + Math.max(0, stage.columnPageSize - 1) * stage.gap
        visible: stage.columnMode
        clip: true

        Item {
            id: columnTrack
            width: parent.width
            y: -stage.columnFirstRow * stage.columnStep

            Behavior on y {
                enabled: stage.columnMode
                NumberAnimation { duration: Theme.animNormal; easing.type: Theme.easeStandard }
            }
        }
    }

    Repeater {
        id: tiles
        objectName: stage.fullscreen ? "fullscreenTileGrid" : "tileGrid"
        model: visibleTiles
        delegate: MediaTile {
            id: tile
            required property int index
            readonly property bool focused: index === stage.focusedRow
            readonly property rect slot: stage.slotOf(index)
            readonly property real columnY: columnTrack.y + slot.y
            readonly property bool hidden: {
                if (stage.columnMode)
                    return columnY >= columnViewport.height || columnY + slot.height <= 0;
                if (!stage.enlarged || focused)
                    return false;
                if (!stage.stripShown)
                    return true;
                if (!stage.sideStrip)
                    return false;
                const top = slot.y - participantStrip.contentY;
                return participantStrip.height <= 0 || top >= participantStrip.height || top + slot.height <= 0;
            }

            parent: stage.columnMode ? columnTrack : stage.sideStrip && !focused ? participantStrip.contentItem : stage
            objectName: focused ? (stage.fullscreen ? "fullscreenTile" : "expandedTile") : "gridTile"
            media: stage.media
            videoSinks: stage.videoSinks
            avatarTint: stage.avatarTint
            call: stage.call
            // Keep the whole layout in sync during resize and column changes.
            x: slot.x
            y: slot.y
            width: slot.width
            height: slot.height
            z: focused ? 1 : 0
            visible: !hidden
            active: !hidden
            dragWindow: stage.dragWindow
            expanded: focused
            fullscreen: stage.fullscreen && focused
            fullscreenControlsVisible: stage.fullscreenControlsVisible
            bottomOverlayInset: stage.bottomOverlayInset
            ended: focused && stage.call.focusEnded
            showStats: stage.showStreamStats
            onActivated: {
                if (stage.presentation !== App.VisibleTiles.Speaker)
                    stage.call.toggleFocus(tile.kind, tile.key);
            }
            onFullscreenToggled: stage.fullscreenToggled()
            onPictureInPictureRequested: stage.pictureInPictureRequested(tile.key)
            onFullscreenControlsToggled: stage.fullscreenControlsToggled()
            onMenuRequested: (x, y) => stage.menuRequested(tile, x, y)
            onShareSettingsRequested: stage.shareSettingsRequested(tile)

            NumberAnimation on opacity { from: 0; to: 1; duration: Theme.animNormal; easing.type: Theme.easeStandard }
        }
    }

    IconButton {
        objectName: "stripToggle"
        visible: stage.stripToggleAvailable && !stage.fullscreen && stage.enlarged && stage.stripCount > 0
            && (stage.mobile || stageHover.hovered || !stage.stripOpen)
        implicitWidth: stage.stripToggleSize
        implicitHeight: stage.stripToggleSize
        x: stage.sideStrip ? stage.width - (stage.sideStripWidth + width) / 2
            : stage.mobile ? 0 : (stage.width - width) / 2
        y: stage.sideStrip ? 0 : stage.mobile ? stage.height - stage.stripHeight / 2 - height / 2
            : stage.focusArea.y + stage.focusArea.height - height - 8
        z: 2
        icon.source: "qrc:/icons/chevron-down.svg"
        rotation: stage.sideStrip ? (stage.stripOpen ? 270 : 90) : stage.stripOpen ? 0 : 180
        iconColor: Theme.textOnAccent
        restColor: Theme.scrim
        hoverColor: Theme.overlayPanel
        ToolTip.visible: hovered
        ToolTip.text: stage.stripOpen ? qsTr("Hide members") : qsTr("Show members")
        onClicked: stage.stripToggled()
    }

    Text {
        anchors.centerIn: parent
        visible: stage.count === 0
        text: !stage.call.connected ? qsTr("Connecting…")
            : stage.presentation === App.VisibleTiles.Video ? qsTr("No cameras or screen shares") : qsTr("No streams")
        color: Theme.textDim
        font.pixelSize: Theme.fontTitle
    }

    function reportViewports() {
        if (!tiles)
            return;
        for (let index = 0; index < tiles.count; ++index) {
            const tile = tiles.itemAt(index) as MediaTile;
            if (tile)
                tile.reportViewport();
        }
    }

    function fitted(w, h) {
        const width = Math.max(0, Math.min(w, h * 16 / 9))
        const height = width * 9 / 16
        return Qt.rect((w - width) / 2, (h - height) / 2, width, height)
    }

    function scrollColumn(step: int) {
        stage.columnFirstRow = Math.max(0, Math.min(stage.columnLastStart, stage.columnFirstRow + step));
    }

    function bestGrid() {
        let best = { columns: 1, width: 0 }
        for (let columns = 1; columns <= stage.count; ++columns) {
            const rows = Math.ceil(stage.count / columns)
            const width = Math.min((stage.width - (columns - 1) * stage.gap) / columns,
                (stage.height - (rows - 1) * stage.gap) / rows * 16 / 9)
            if (width > best.width)
                best = { columns: columns, width: width }
        }
        return best
    }

    function slotOf(index) {
        if (stage.columnMode)
            return Qt.rect(0, index * stage.columnStep, columnViewport.width, stage.columnTileHeight)
        if (!stage.enlarged)
            return gridSlot(index)
        if (index === stage.focusedRow)
            return stage.focusArea
        return stripSlot(index - (stage.focusedRow >= 0 && index > stage.focusedRow ? 1 : 0))
    }

    function gridSlot(index) {
        const columns = stage.grid.columns
        const width = Math.max(0, stage.grid.width)
        const height = width * 9 / 16
        const rows = Math.ceil(stage.count / columns)
        const row = Math.floor(index / columns)
        const inRow = row === rows - 1 ? stage.count - row * columns : columns
        const left = (stage.width - inRow * width - (inRow - 1) * stage.gap) / 2
        const top = (stage.height - rows * height - (rows - 1) * stage.gap) / 2
        return Qt.rect(left + (index % columns) * (width + stage.gap), top + row * (height + stage.gap),
                       width, height)
    }

    function stripSlot(order) {
        if (stage.sideStrip)
            return Qt.rect(0, order * (stage.sideTileHeight + stage.gap), stage.sideStripWidth, stage.sideTileHeight)
        const width = Math.max(0, stage.stripTileWidth)
        const height = width * 9 / 16
        const left = stage.stripInset
            + (stage.width - stage.stripInset - stage.stripCount * width - (stage.stripCount - 1) * stage.gap) / 2
        const top = stage.stripShown ? stage.height - (stage.stripSize + height) / 2 : stage.height + stage.gap
        return Qt.rect(left + order * (width + stage.gap), top, width, height)
    }
}
