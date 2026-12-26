pragma ComponentBehavior: Bound
import QtQuick
import QtQuick as Quick
import QtQuick.Controls.Basic
import QtQuick.Effects
import QtQuick.Layouts
import driscord
import driscord as App

Rectangle {
    id: root

    required property App.Media media
    required property App.VideoSinks videoSinks
    required property App.AvatarTint avatarTint

    required property App.Call call
    required property int kind
    required property string key
    required property string label
    required property string avatarUrl
    required property bool isYou
    required property bool speaking
    required property bool camera
    required property string sinkId
    required property bool screenPaused
    required property bool cameraPaused
    required property int voice
    required property var viewers
    readonly property bool connectionPaused: isStream ? playing && screenPaused : cameraShown && cameraPaused
    property bool active: true
    property bool dragWindow: false
    property bool expanded: false
    property bool fullscreen: false
    property bool fullscreenControlsVisible: false
    property real bottomOverlayInset: 0
    property bool showStats: false
    // Classic stream monitor display mode: 0 = Clean, 1 = CRT, 2 = CRT + OSD.
    property int classicDisplayMode: 0
    readonly property bool classicMonitorChrome: Theme.classicChrome && root.isStream && root.expanded && !root.fullscreen && !root.minimal
    readonly property int classicTitleHeight: root.classicMonitorChrome ? Theme.space24 + Theme.space2 : 0
    readonly property bool statsVisible: root.overlaysVisible && root.expanded && root.showStats && root.isStream
        && (root.isYou ? root.media.sharing : root.playing)
    property bool touchControlsVisible: true
    readonly property bool overlaysVisible: !Platform.isMobile || !root.fullscreen || root.fullscreenControlsVisible
    property bool ended: false
    property real zoom: 1
    property real panX: 0
    property real panY: 0
    readonly property real maxZoom: 4
    readonly property int actionSize: Platform.isMobile ? 44 : Theme.controlHeightCompact
    // Keep the decoded avatar shared across tile sizes and the stream placeholder.
    readonly property int avatarSourcePixelSize: 512
    readonly property real topSafeInset: Platform.isMobile && root.fullscreen ? root.SafeArea.margins.top : 0
    readonly property real leftSafeInset: Platform.isMobile && root.fullscreen ? root.SafeArea.margins.left : 0
    readonly property real rightSafeInset: Platform.isMobile && root.fullscreen ? root.SafeArea.margins.right : 0
    readonly property bool zoomable: isStream && expanded && video.visible
    readonly property real shownPanX: zoomable ? zoomArea.clampPan(panX, video.contentRect.x, video.contentRect.width, videoViewport.width, zoom) : 0
    readonly property real shownPanY: zoomable ? zoomArea.clampPan(panY, video.contentRect.y, video.contentRect.height, videoViewport.height, zoom) : 0

    readonly property bool isStream: kind === App.TileKind.Stream
    readonly property bool minimal: height < 72 || width < 120
    readonly property int contentInset: expanded ? Theme.space16 : Theme.space12
    readonly property bool playing: isStream && sinkId !== ""
    readonly property bool talking: !isStream && speaking
    readonly property bool cameraShown: !isStream && camera
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property bool presentationVisible: visible && active && !ended && root.windowVisible
    readonly property bool viewportVisible: presentationVisible && !isYou && width > 0 && height > 0
        && (isStream ? playing : cameraShown)
    readonly property string shownSinkId: presentationVisible && (isStream ? playing : cameraShown) ? sinkId : ""
    readonly property bool localPreviewVisible: isStream && isYou && playing && presentationVisible
        && boundSinkId !== "" && boundSinkId === shownSinkId
        && width > 0 && height > 0
    property string boundSinkId: ""
    readonly property bool hasFrame: boundSinkId !== "" && video.hasFrame
    readonly property color resolvedTint: tint.color
    readonly property TileTint tint: TileTint {
        provider: root.avatarTint
        url: root.isStream ? "" : root.avatarUrl
    }
    readonly property TileTint streamTint: TileTint {
        provider: root.avatarTint
        url: root.isStream ? root.avatarUrl : ""
    }

    signal activated()
    signal fullscreenToggled()
    signal pictureInPictureRequested()
    signal fullscreenControlsToggled()
    signal menuRequested(real x, real y)
    signal shareSettingsRequested(Item anchor)

    radius: fullscreen || Theme.classicChrome ? 0 : Theme.radiusSurface
    clip: true
    color: isStream ? (Theme.classicChrome ? Theme.classicCrtBg : Theme.bgDeepest)
                    : (resolvedTint.a > 0 ? resolvedTint : Theme.hashColor(label, Theme.bgTertiary, root.avatarTint))
    border.color: talking ? (Theme.classicChrome ? Theme.classicLedOn : Theme.green) : Theme.brand
    border.width: talking ? 3 : (isYou && !(expanded && isStream) ? 1 : 0)
    Accessible.name: label

    onShownSinkIdChanged: rebindSink()
    onLocalPreviewVisibleChanged: if (root.media) root.media.setLocalPreviewVisible(root, localPreviewVisible, fullscreen)
    onFullscreenChanged: {
        if (Platform.isMobile)
            root.touchControlsVisible = true;
        if (root.media)
            root.media.setLocalPreviewVisible(root, localPreviewVisible, fullscreen);
    }
    onExpandedChanged: if (Platform.isMobile) root.touchControlsVisible = true
    onViewportVisibleChanged: Qt.callLater(reportViewport)
    onWidthChanged: viewportReport.restart()
    onHeightChanged: viewportReport.restart()
    onZoomChanged: viewportReport.restart()
    onZoomableChanged: if (!zoomable) zoomAt(0, 0, 1)
    Screen.onDevicePixelRatioChanged: Qt.callLater(reportViewport)
    Screen.onWidthChanged: Qt.callLater(reportViewport)
    Screen.onHeightChanged: Qt.callLater(reportViewport)
    onKindChanged: Qt.callLater(reportViewport)
    onKeyChanged: Qt.callLater(reportViewport)
    Component.onCompleted: {
        rebindSink()
        if (root.media)
            root.media.setLocalPreviewVisible(root, localPreviewVisible, fullscreen)
        Qt.callLater(reportViewport)
    }
    Component.onDestruction: {
        if (root.media)
            root.media.setLocalPreviewVisible(root, false)
        if (boundSinkId !== "")
            root.videoSinks.unregisterSink(boundSinkId, video)
        if (root.call)
            root.call.setTileViewport(root, root.kind, root.key, 0, 0)
    }

    Timer {
        id: viewportReport
        interval: Theme.animSlow
        onTriggered: root.reportViewport()
    }

    AvatarBox {
        avatarTint: root.avatarTint
        objectName: "tileAvatar"
        anchors.centerIn: parent
        size: Math.min(parent.width, parent.height) * (root.minimal ? 0.5 : 0.4)
        sourcePixelSize: root.avatarSourcePixelSize
        displayName: root.label
        avatarUrl: root.avatarUrl
        animating: root.talking
        visible: !root.isStream && !video.visible
    }

    Item {
        id: videoViewport
        objectName: "tileVideoViewport"
        anchors {
            fill: parent
            margins: root.classicMonitorChrome ? (bevel.thinEdge ? 1 : 2) : 0
            topMargin: root.classicTitleHeight
        }
        clip: true
        layer.enabled: video.visible && root.radius > 0 && GraphicsInfo.api !== GraphicsInfo.Software
        layer.effect: MultiEffect {
            maskEnabled: root.radius > 0
            maskSource: videoMask
            maskThresholdMin: 0.5
            maskSpreadAtMin: 1.0
        }

        App.FusedVideoOutput {
            id: video
            objectName: "tileVideo"
            anchors.fill: parent
            fillMode: App.FusedVideoOutput.PreserveAspectFit
            softwareZoom: root.zoom
            visible: (root.isStream ? root.playing : root.cameraShown) && root.hasFrame
            transform: [
                Scale {
                    origin.x: video.width / 2
                    xScale: root.cameraShown && root.isYou ? -1 : 1
                },
                Scale { xScale: root.zoom; yScale: root.zoom },
                Translate { x: root.shownPanX; y: root.shownPanY }
            ]
        }
    }
    Rectangle {
        id: videoMask
        anchors.fill: videoViewport
        radius: root.radius
        color: Theme.mask
        visible: false
        layer.enabled: videoViewport.layer.enabled
        layer.smooth: true
    }
    Rectangle {
        objectName: "streamBackdrop"
        anchors.fill: parent
        radius: root.radius
        visible: root.isStream && !video.visible
        opacity: 0.35
        gradient: Gradient {
            GradientStop {
                position: 0
                color: root.streamTint.color.a > 0 ? root.streamTint.color
                    : Theme.hashColor(root.label, Theme.bgTertiary, root.avatarTint)
            }
            GradientStop { position: 1; color: "transparent" }
        }
    }

    ColumnLayout {
        id: placeholder
        objectName: "streamPlaceholder"
        z: 1
        readonly property bool roomy: root.height >= 144
        anchors.horizontalCenter: parent.horizontalCenter
        y: Math.max(root.contentInset, (root.height - height
            - (namePill.visible ? namePill.height + namePill.inset : 0)) / 2)
        width: Math.max(0, parent.width - 2 * root.contentInset)
        spacing: roomy ? 10 : 4
        visible: root.isStream && !video.visible && !root.connectionPaused

        AvatarBox {
            avatarTint: root.avatarTint
            objectName: "streamPlaceholderAvatar"
            visible: (!root.playing || root.ended || root.minimal) && root.height >= 36
            size: root.minimal ? Math.max(16, Math.min(root.height * 0.45, 28))
                : Math.max(24, Math.min(root.height * (placeholder.roomy ? 0.26 : 0.32), 88))
            sourcePixelSize: root.avatarSourcePixelSize
            displayName: root.label
            avatarUrl: root.avatarUrl
            opacity: root.ended ? 0.5 : 1
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: size
            Layout.preferredHeight: size
        }
        BusyIndicator {
            objectName: "streamLoadingIndicator"
            visible: root.playing && !root.ended && !root.minimal && root.height >= 80
            running: visible && root.windowVisible
            implicitWidth: root.expanded ? 48 : 32
            implicitHeight: implicitWidth
            Layout.alignment: Qt.AlignHCenter
        }
        Text {
            objectName: "streamAnnouncement"
            visible: root.overlaysVisible && placeholder.roomy && !root.playing && !root.ended && !root.minimal
            text: qsTr("%1 is streaming").arg(root.label)
            textFormat: Text.PlainText
            color: Theme.classicChrome ? Theme.classicCrtText : Theme.textStrong
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignHCenter
            font { pixelSize: root.expanded ? Theme.fontTitle : Theme.fontMd; weight: Font.DemiBold }
            Layout.fillWidth: true
        }
        RowLayout {
            id: watchActions
            readonly property bool alongsideFits: placeholder.width >= watchStreamButton.implicitWidth
                + watchAlongsideButton.implicitWidth + spacing
            visible: root.overlaysVisible && placeholder.roomy && !root.playing && !root.ended && !root.minimal
            spacing: Theme.space8
            Layout.alignment: Qt.AlignHCenter
            Layout.fillWidth: false
            Layout.preferredWidth: implicitWidth
            Layout.maximumWidth: placeholder.width

            DiscordButton {
                id: watchStreamButton
                objectName: "watchStreamButton"
                compact: !root.expanded
                variant: "neutral"
                text: qsTr("Watch stream")
                onClicked: root.activated()
            }
            IconButton {
                id: watchAlongsideButton
                objectName: "watchAlongsideButton"
                visible: watchActions.alongsideFits
                implicitWidth: watchStreamButton.implicitHeight
                implicitHeight: watchStreamButton.implicitHeight
                icon.source: "qrc:/icons/eye.svg"
                iconColor: Theme.textStrong
                restColor: Theme.neutral
                hoverColor: Theme.neutralHover
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Watch alongside other streams")
                onClicked: root.call.watchAlongside(root.key)
            }
        }
        Text {
            objectName: "streamEndedText"
            visible: root.ended && !root.minimal
            text: qsTr("Stream ended")
            color: Theme.classicChrome ? Theme.classicCrtText : Theme.textStrong
            font { pixelSize: root.expanded ? Theme.fontTitle : Theme.fontCaption; weight: Font.DemiBold }
            Layout.alignment: Qt.AlignHCenter
        }
    }

    Rectangle {
        objectName: "sharingPausedHint"
        visible: root.isStream && root.isYou && root.media.sharingPaused
        width: Math.min(pausedText.implicitWidth + (root.expanded ? 16 : 12), parent.width - (root.expanded ? 24 : 12))
        height: root.expanded ? 22 : 18
        radius: Theme.radiusSmall
        color: Theme.scrim
        anchors {
            top: parent.top
            left: parent.left
            topMargin: (root.expanded ? Theme.space12 : Theme.space8) + root.classicTitleHeight
            leftMargin: root.expanded ? Theme.space12 : Theme.space8
        }
        Text {
            id: pausedText
            text: qsTr("Window hidden - viewers see the last frame")
            color: Theme.textOnAccent
            font.pixelSize: root.expanded ? Theme.fontXs : Theme.fontXxs
            elide: Text.ElideRight
            anchors {
                left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter
                leftMargin: Theme.space8; rightMargin: Theme.space8
            }
        }
    }

    Rectangle {
        objectName: "connectionPausedHint"
        visible: root.connectionPaused && !root.ended
        anchors.centerIn: parent
        width: Math.max(0, parent.width - 24)
        height: connectionPausedText.implicitHeight + 16
        radius: Theme.radiusControl
        color: Theme.scrim
        Text {
            id: connectionPausedText
            anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: Theme.space8 }
            text: qsTr("Видео приостановлено: слабое соединение. Пробуем восстановить…")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            color: Theme.textOnAccent
            font.pixelSize: Theme.fontCaption
        }
    }

    Loader {
        id: classicCrtLoader
        objectName: "classicCrtOverlayLoader"
        z: 1
        anchors.fill: videoViewport
        active: root.classicMonitorChrome && root.classicDisplayMode > 0
        visible: active
        sourceComponent: ClassicCrtOverlay {
            showOsd: root.classicDisplayMode === 2 && !root.statsVisible
            zoom: root.zoom
            playing: root.playing
        }
    }

    Rectangle {
        id: classicMonitorTitlebar
        objectName: "classicStreamTitlebar"
        z: 3
        visible: root.classicMonitorChrome
        anchors {
            left: parent.left
            right: parent.right
            top: parent.top
            margins: 2
        }
        height: Math.max(0, root.classicTitleHeight - 2)
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: Theme.classicTitleStart }
            GradientStop { position: 1.0; color: Theme.classicTitleEnd }
        }

        RowLayout {
            anchors {
                fill: parent
                leftMargin: Theme.space8
                rightMargin: Theme.space4
            }
            spacing: Theme.space8

            ClassicLed {
                visible: !Theme.classicHalfLife
                lit: root.playing && !root.ended
                size: 8
                onColor: root.ended ? Theme.classicLedOff : Theme.classicLedErr
            }

            Text {
                textFormat: Text.PlainText
                text: Theme.classicHalfLife ? root.label : ("LIVE MON // " + root.label)
                color: Theme.classicTitleText
                elide: Text.ElideRight
                Layout.fillWidth: true
                font {
                    family: Theme.classicHalfLife ? "" : Theme.displayNameFontFamily("monospace")
                    pixelSize: Theme.fontCaption
                    bold: true
                }
            }

            DiscordButton {
                objectName: "classicCrtModeButton"
                compact: true
                variant: root.classicDisplayMode > 0 ? "primary" : "neutral"
                implicitHeight: Math.max(18, classicMonitorTitlebar.height - 4)
                topPadding: 0
                bottomPadding: 0
                leftPadding: Theme.space8
                rightPadding: Theme.space8
                font.pixelSize: Theme.fontXs
                text: root.classicDisplayMode === 0 ? qsTr("CLEAN")
                    : root.classicDisplayMode === 1 ? qsTr("CRT") : qsTr("CRT+OSD")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Cycle stream display mode")
                Accessible.name: ToolTip.text
                onClicked: root.classicDisplayMode = (root.classicDisplayMode + 1) % 3
            }
        }
    }

    ClassicBevel {
        id: bevel
        z: 4
        anchors.fill: parent
        visible: Theme.classicChrome && !root.fullscreen && !root.talking
        raised: !root.isStream
    }

    Loader {
        id: streamStatsLoader
        z: 2
        active: root.statsVisible
        visible: active
        anchors {
            top: parent.top; left: parent.left
            topMargin: (root.expanded ? Theme.space12 : Theme.space8) + root.topSafeInset + root.classicTitleHeight
            leftMargin: (root.expanded ? Theme.space12 : Theme.space8) + root.leftSafeInset
        }
        sourceComponent: StreamStatsOverlay {
            objectName: "tileStreamStats"
            call: root.call
            active: root.statsVisible
            outgoing: root.isYou
            compact: !root.expanded
            key: root.key
            maximumWidth: Math.max(0, root.width - root.leftSafeInset - root.rightSafeInset
                - 2 * (root.expanded ? Theme.space12 : Theme.space8))
            maximumHeight: Math.max(0, root.height - 2 * (root.expanded ? Theme.space12 : Theme.space8)
                - root.topSafeInset - root.classicTitleHeight - root.bottomOverlayInset - root.actionSize - Theme.space8)
        }
    }

    Rectangle {
        id: namePill
        objectName: "tileNamePill"
        z: Platform.isMobile ? 0 : 1
        readonly property bool compact: root.isStream && !root.expanded && root.height < 144
        readonly property real availableWidth: Platform.isMobile && tileControls.visible
            ? Math.max(0, tileControls.x - inset - Theme.space8) : parent.width - 2 * inset
        visible: root.overlaysVisible && !root.minimal && (!Platform.isMobile || availableWidth >= 64)
            && (!placeholder.visible || root.playing || root.ended || !placeholder.roomy)
        readonly property int inset: root.contentInset
        height: root.expanded ? 28 : compact ? 22 : 24
        width: Math.max(0, Math.min(nameRow.implicitWidth + 2 * Theme.space8, availableWidth))
        clip: Platform.isMobile
        radius: Theme.cornerRadius(Theme.radiusControl)
        color: Theme.classicChrome ? Theme.classicCrtBg : Theme.scrim
        anchors { left: parent.left; bottom: parent.bottom; margins: inset; bottomMargin: inset + root.bottomOverlayInset }

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: false
            singleLine: true
        }
        RowLayout {
            id: nameRow
            spacing: Theme.space4
            anchors { fill: parent; leftMargin: Theme.space8; rightMargin: Theme.space8 }
            IconBox {
                visible: root.isStream
                source: "qrc:/icons/monitor.svg"
                color: Theme.textOnAccent
                size: root.expanded ? 16 : 14
            }
            IconBox {
                objectName: "tileMutedIcon"
                visible: !root.isStream && root.voice !== App.VoiceMode.Active
                source: "qrc:/icons/mic-off.svg"
                color: Theme.red
                size: root.expanded ? 16 : 14
            }
            IconBox {
                objectName: "tileDeafenedIcon"
                visible: !root.isStream && root.voice === App.VoiceMode.Deafened
                source: "qrc:/icons/headphones-off.svg"
                color: Theme.red
                size: root.expanded ? 16 : 14
            }
            SelectableLabel {
                id: tileName
                objectName: "tileName"
                selectionKey: root.kind + ":" + root.key
                enabled: !Platform.isMobile
                text: root.isYou ? qsTr("%1 (you)").arg(root.label) : root.label
                textFormat: Text.PlainText
                color: Theme.textOnAccent
                font { pixelSize: root.expanded ? Theme.fontMd : namePill.compact ? Theme.fontXs : Theme.fontCaption; weight: Font.Medium }
                elide: Text.ElideRight
                Layout.fillWidth: true
                onActivated: {
                    if (root.expanded && root.fullscreen)
                        collapse.restart();
                    else
                        root.activated();
                }
                onContextMenuRequested: (x, y) => {
                    const point = tileName.mapToItem(root, x, y);
                    root.menuRequested(point.x, point.y);
                }
                onPressAndHold: (x, y) => {
                    const point = tileName.mapToItem(root, x, y);
                    root.menuRequested(point.x, point.y);
                }
            }
            LivePill {
                objectName: "tileLivePill"
                visible: root.isStream && !root.ended
                implicitHeight: namePill.compact ? 14 : 16
            }
        }
    }

    Rectangle {
        objectName: "tileRing"
        anchors.fill: parent
        radius: root.radius
        color: "transparent"
        border.color: root.border.color
        border.width: root.border.width
        visible: root.cameraShown && video.visible && root.border.width > 0
    }

    // The crisp ring above follows speech at once; this soft inner glow, faint
    // borders stacked deeper and deeper, fades in and out around it. Plain
    // borders follow every resize, where a blurred texture lagged behind.
    Item {
        objectName: "speakingGlow"
        anchors.fill: parent
        opacity: root.talking && !Theme.classicChrome ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.animNormal; easing.type: Theme.easeStandard } }

        Repeater {
            model: 4
            delegate: Rectangle {
                required property int index
                anchors.fill: parent
                radius: root.radius
                color: "transparent"
                border { width: (index + 1) * 5; color: Theme.green }
                opacity: 0.09
            }
        }
    }

    Rectangle {
        objectName: "hoverRing"
        anchors.fill: parent
        radius: root.radius
        color: "transparent"
        border { width: 2; color: Theme.overlayBorder }
        opacity: tileHover.hovered && !root.talking ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
    }

    HoverHandler { id: tileHover; enabled: !Platform.isMobile || !root.fullscreen }

    ToolTip {
        id: minimalTooltip
        visible: root.minimal && tileHover.hovered
        delay: 300
        text: root.isStream ? (root.ended ? qsTr("%1 - Stream ended").arg(root.label)
            : qsTr("%1 is streaming").arg(root.label)) : root.label
        contentItem: Text {
            text: minimalTooltip.text
            textFormat: Text.PlainText
            color: Theme.textStrong
            font.pixelSize: Theme.fontCaption
        }
        background: Rectangle {
            color: Theme.popup
            border.color: Theme.popupBorder
            border.width: Theme.popupOutlineWidth
            radius: Theme.radiusControl
        }
    }

    Row {
        objectName: "minimalTileStatus"
        visible: root.minimal && !root.ended && (root.isStream || root.voice !== App.VoiceMode.Active)
        anchors { right: parent.right; bottom: parent.bottom; margins: Theme.space4 }
        spacing: Theme.space2
        IconBox {
            source: root.isStream ? "qrc:/icons/monitor.svg" : root.voice === App.VoiceMode.Deafened
                ? "qrc:/icons/headphones-off.svg" : "qrc:/icons/mic-off.svg"
            size: 12
            color: root.isStream ? Theme.textOnAccent : Theme.red
        }
        Rectangle {
            visible: root.isStream
            width: 6
            height: 6
            radius: 3
            color: Theme.red
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    ZoomArea {
        id: zoomArea
        objectName: "tileZoomArea"
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: root.zoom > 1 ? (pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor) : Qt.PointingHandCursor
        zoomEnabled: root.zoomable
        panEnabled: root.zoomable && root.zoom > 1
        dragWindow: root.dragWindow
        onZoomed: (x, y, factor) => root.zoomAt(x, y, root.zoom * factor)
        onPanned: (dx, dy) => {
            root.panX = root.shownPanX + dx
            root.panY = root.shownPanY + dy
        }
        property bool collapsedByClick: false

        onClicked: (mouse) => {
            zoomArea.collapsedByClick = false
            if (mouse.button === Qt.RightButton)
                root.menuRequested(mouse.x, mouse.y)
            else if (zoomArea.moved)
                return
            else if (Platform.isMobile && root.expanded) {
                if (root.fullscreen)
                    root.fullscreenControlsToggled()
                else
                    root.touchControlsVisible = !root.touchControlsVisible
            }
            else if (root.expanded && root.fullscreen)
                collapse.restart()
            else {
                zoomArea.collapsedByClick = root.expanded
                root.activated()
            }
        }
        onDoubleClicked: (mouse) => {
            if (Platform.isMobile) {
                mouse.accepted = false
                return
            }
            if (mouse.button !== Qt.LeftButton || zoomArea.collapsedByClick)
                return
            collapse.stop()
            root.fullscreenToggled()
        }
        onPressAndHold: (mouse) => {
            if (!zoomArea.moved && root.overlaysVisible)
                root.menuRequested(mouse.x, mouse.y)
        }
    }
    Timer {
        id: collapse
        interval: Quick.Application.styleHints.mouseDoubleClickInterval
        onTriggered: if (root.expanded)
            root.activated()
    }

    StreamViewers {
        objectName: "streamViewersButton"
        visible: root.overlaysVisible && root.isStream && root.expanded && !root.ended && !root.minimal
        viewers: root.viewers
        avatarTint: root.avatarTint
        anchors {
            top: parent.top; right: parent.right
            topMargin: root.contentInset + root.topSafeInset + root.classicTitleHeight
            rightMargin: root.contentInset + root.rightSafeInset
        }
    }

    Rectangle {
        objectName: "zoomPill"
        visible: root.overlaysVisible && root.zoom > 1
        width: zoomText.implicitWidth + 16
        height: 24
        radius: Theme.cornerRadius(Theme.radiusControl)
        color: Theme.classicChrome ? Theme.classicCrtBg : Theme.scrim
        anchors {
            top: parent.top; horizontalCenter: parent.horizontalCenter
            topMargin: Theme.space12 + root.topSafeInset + root.classicTitleHeight
        }
        Text {
            id: zoomText
            textFormat: Text.PlainText
            anchors.centerIn: parent
            text: qsTr("%1% - Reset").arg(Math.round(root.zoom * 100))
            color: Theme.textOnAccent
            font.pixelSize: Theme.fontXs
        }
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: root.zoomAt(0, 0, 1)
        }
    }

    Row {
        id: tileControls
        objectName: "tileControls"
        visible: root.overlaysVisible && root.expanded
            && (Platform.isMobile ? root.fullscreen || root.touchControlsVisible
                                  : !root.ended && (tileHover.hovered || shareSettingsButton.visualFocus || pictureInPictureButton.visualFocus))
        spacing: Theme.space8
        anchors { right: parent.right; bottom: parent.bottom; bottomMargin: Theme.space12 + root.bottomOverlayInset; rightMargin: Theme.space12 + root.rightSafeInset }

        IconButton {
            objectName: "collapseTileButton"
            implicitWidth: root.actionSize
            implicitHeight: root.actionSize
            visible: Platform.isMobile && !root.fullscreen
            icon.source: "qrc:/icons/chevron-down.svg"
            iconColor: Theme.textOnAccent
            restColor: Theme.scrim
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Back to call")
            Accessible.name: ToolTip.text
            onClicked: root.activated()
        }
        IconButton {
            objectName: "shareSettingsButton"
            id: shareSettingsButton
            implicitWidth: root.actionSize
            implicitHeight: root.actionSize
            focusPolicy: Qt.TabFocus
            visible: !root.ended && root.isStream && root.isYou && root.media.sharing
            icon.source: "qrc:/icons/settings.svg"
            iconColor: Theme.textOnAccent
            restColor: Theme.scrim
            ToolTip.visible: hovered || visualFocus
            ToolTip.text: qsTr("Stream settings")
            Accessible.name: ToolTip.text
            onClicked: root.shareSettingsRequested(root)

            background: Rectangle {
                radius: Theme.radiusControl
                color: shareSettingsButton.down ? shareSettingsButton.pressedColor
                    : shareSettingsButton.hovered ? shareSettingsButton.hoverColor : shareSettingsButton.restColor
                border.width: shareSettingsButton.visualFocus ? 2 : 0
                border.color: Theme.focusRing
            }
        }
        IconButton {
            objectName: "stopStreamButton"
            implicitWidth: root.actionSize
            implicitHeight: root.actionSize
            visible: !root.ended && root.isStream && (root.isYou || root.playing)
            icon.source: "qrc:/icons/monitor-off.svg"
            iconColor: Theme.textOnAccent
            restColor: Theme.scrim
            hoverColor: Theme.danger
            ToolTip.visible: hovered
            ToolTip.text: root.isYou ? qsTr("Stop streaming") : qsTr("Stop watching")
            onClicked: root.isYou ? root.media.stopSharing() : root.call.leaveStream(root.key)
        }
        IconButton {
            id: pictureInPictureButton
            objectName: "pictureInPictureButton"
            visible: (Platform.supportsSeparateWindows || (Platform.isWeb && root.videoSinks.webPictureInPictureAvailable))
                && !root.isYou && root.isStream && root.playing && !root.ended
            enabled: !Platform.isWeb || root.hasFrame
            implicitWidth: root.actionSize
            implicitHeight: root.actionSize
            focusPolicy: Qt.TabFocus
            icon.source: "qrc:/icons/picture-in-picture.svg"
            iconColor: Theme.textOnAccent
            restColor: Theme.scrim
            ToolTip.visible: hovered || visualFocus
            ToolTip.text: qsTr("Picture in picture")
            Accessible.name: ToolTip.text
            onClicked: root.pictureInPictureRequested()
            background: Rectangle {
                radius: Theme.radiusControl
                color: pictureInPictureButton.down ? pictureInPictureButton.pressedColor
                    : pictureInPictureButton.hovered ? pictureInPictureButton.hoverColor : pictureInPictureButton.restColor
                border.width: pictureInPictureButton.visualFocus ? 2 : 0
                border.color: Theme.focusRing
            }
        }
        IconButton {
            objectName: "fullscreenButton"
            visible: !Platform.isMobile || !root.fullscreen
            implicitWidth: root.actionSize
            implicitHeight: root.actionSize
            enabled: !root.ended || root.fullscreen
            icon.source: root.fullscreen ? "qrc:/icons/minimize.svg" : "qrc:/icons/maximize.svg"
            iconColor: Theme.textOnAccent
            restColor: Theme.scrim
            ToolTip.visible: hovered
            ToolTip.text: root.fullscreen ? qsTr("Exit full screen") : qsTr("Full screen")
            Accessible.name: ToolTip.text
            onClicked: root.fullscreenToggled()
        }
    }

    function reportViewport() {
        if (root.call) {
            const requestedWidth = root.isStream ? Math.max(Screen.width, width * zoom) : width * zoom
            const requestedHeight = root.isStream ? Math.max(Screen.height, height * zoom) : height * zoom
            root.call.setTileViewport(root, root.kind, root.key,
                viewportVisible ? Math.ceil(requestedWidth * Screen.devicePixelRatio) : 0,
                viewportVisible ? Math.ceil(requestedHeight * Screen.devicePixelRatio) : 0)
        }
    }

    function zoomAt(x, y, next) {
        const z = Math.max(1, Math.min(root.maxZoom, next))
        const point = videoViewport.mapFromItem(root, x, y)
        root.panX = point.x - (point.x - root.shownPanX) * z / root.zoom
        root.panY = point.y - (point.y - root.shownPanY) * z / root.zoom
        root.zoom = z
    }

    function rebindSink() {
        const nextSinkId = shownSinkId
        if (nextSinkId === boundSinkId)
            return
        if (boundSinkId !== "")
            root.videoSinks.unregisterSink(boundSinkId, video)
        if (nextSinkId !== "")
            root.videoSinks.registerSink(nextSinkId, video)
        boundSinkId = nextSinkId
    }
}
