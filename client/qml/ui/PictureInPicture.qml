pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import QtQuick.Templates as Templates
import QtQuick.Layouts
import driscord
import driscord as App

App.StreamWindow {
    id: root
    required property Component videoContent
    required property string label
    required property string muteText
    required property string stopText
    required property bool audioMuted
    required property var returnCallback
    required property var muteCallback
    required property var stopCallback
    required property var closeCallback
    property url stopIcon: "qrc:/icons/monitor-off.svg"
    property bool contentDraggable: false
    property var contentClickCallback: null
    property var presentation: ({})
    property string layout: root.presentation.layout ?? "video"
    readonly property bool audioLayout: root.layout === "audio"
    readonly property bool freeCefLayout: root.layout === "cef"
    readonly property color cardColor: root.audioLayout ? root.presentation.backgroundColor ?? Theme.bgFloating : Theme.bgDeepest
    readonly property bool lightAudioCard: root.audioLayout && root.relativeLuminance(root.cardColor) >= 0.18
    readonly property color foreground: root.lightAudioCard ? Theme.bgDeepest : Theme.textStrong
    readonly property color progressOutline: root.lightAudioCard ? root.cardColor : Theme.dropShadow
    readonly property bool centeredAudioActions: root.audioLayout &&
        (root.presentation.actions ?? []).some(action => action.icon === "play" || action.icon === "pause")
    property bool aspectRatioLocked: root.presentation.lockAspectRatio !== false
    property var actionCallback: null
    property var seekCallback: null
    property var positionCallback: null
    property var volumeCallback: null
    property var audioState: ({})
    property var audioMuteCallback: null
    property real audibleVolume: 100
    property bool audioSuppressed: false
    property int timelineTick: 0
    property bool audioKeyboardControls: false
    property bool presentationRequested: true
    property bool presentationReady: false
    readonly property bool presenting: root.visible && root.visibility !== Window.Minimized
    readonly property real videoRadius: root.audioLayout ? Theme.radiusControl : root.cornerRadius
    readonly property Item videoItem: videoLoader.item as Item
    readonly property Templates.Control focusedControl: chrome.Window.activeFocusItem as Templates.Control
    readonly property bool controlsShown: audioHint.running || windowHover.hovered || interaction.containsMouse || seekSlider?.pressed === true || volumeSlider?.pressed === true ||
        (root.audioLayout && (root.audioKeyboardControls || volumePopup?.visible === true)) ||
        (chrome.Window.active && root.focusedControl?.visualFocus === true)
    property real audioExpansion: root.audioLayout && root.controlsShown ? 1 : 0
    Behavior on audioExpansion {
        NumberAnimation { duration: Theme.animSlow; easing.type: Theme.easeStandard }
    }
    Connections {
        target: chrome.Window.window
        function onActiveChanged() {
            if (!chrome.Window.active) root.audioKeyboardControls = false;
        }
    }
    readonly property var timeline: root.presentation.timeline ?? null
    readonly property string audioToken: root.audioState.token ?? root.presentation.token ?? ""
    readonly property string audioMedia: root.audioState.token ? "" : root.presentation.mediaId ?? ""
    readonly property var volume: root.audioState.token
        ? (root.audioState.ready === true ? {value: root.audioState.volume, maximum: root.audioState.maximum, muted: root.audioState.muted} : null)
        : root.presentation.volume ?? null
    readonly property bool hasVolume: root.volume !== null &&
        (root.volume.maximum === 100 || root.volume.maximum === 200) && typeof root.volumeCallback === "function"
    readonly property bool effectivelyMuted: root.audioMuted || root.audioSuppressed ||
        (root.hasVolume && (root.volume.muted || root.volume.value <= 0))
    readonly property bool hasTimeline: root.timeline !== null && root.timeline.duration > 0
    readonly property real playbackPosition: {
        const value = root.timelineTick >= 0 && typeof root.positionCallback === "function"
            ? root.positionCallback() : (root.timeline?.position ?? 0);
        return root.hasTimeline ? Math.max(0, Math.min(root.timeline.duration, value)) : 0;
    }

    objectName: "pictureInPicture"
    title: root.label !== "" ? qsTr("%1 - Driscord").arg(root.label) : qsTr("Picture in picture")
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
        | (Qt.platform.os === "windows" && !root.freeCefLayout ? Qt.WindowDoesNotAcceptFocus : 0)
    activateOnPointer: root.freeCefLayout
    transientParent: null
    color: "transparent"
    cornerRadius: Theme.radiusSurface
    width: root.audioLayout ? minimumWidth : 480
    height: root.audioLayout ? 128 : 270
    minimumWidth: root.audioLayout ? Theme.controlHeightCompact * 12 : root.aspectRatioLocked ? 280 : Theme.controlHeightCompact * 7
    minimumHeight: root.audioLayout ? 128 : Theme.controlHeightCompact * 3
    contentHeightInset: 0
    // StreamWindow can show a native window before QML applies the caller's bindings.
    visible: root.presentationReady && root.presentationRequested
    onDismissed: root.closeCallback()
    onPresentationChanged: {
        root.syncActions();
        if (root.hasVolume && root.volume.value > 0)
            root.audibleVolume = root.volume.value;
        root.timelineTick += 1;
    }
    onControlsShownChanged: root.timelineTick += 1
    onHasVolumeChanged: {
        if (root.hasVolume && root.volume.value > 0)
            root.audibleVolume = root.volume.value;
    }
    onPresentingChanged: {
        if (!root.presenting)
            chrome.focus = false;
    }
    onFreeCefLayoutChanged: {
        root.audioKeyboardControls = false;
        if (root.freeCefLayout) {
            volumeClose?.stop();
            if (chrome) chrome.focus = false;
        }
    }
    Component.onCompleted: {
        root.syncActions();
        root.presentationReady = true;
    }

    App.NativeResizePump {
        window: root
        enabled: root.presenting
    }
    ListModel { id: actions }
    Timer { id: audioHint; interval: 6000 }
    Timer {
        interval: 100
        repeat: true
        running: root.presenting && root.controlsShown && root.hasTimeline && root.timeline.rate > 0
        onTriggered: root.timelineTick += 1
    }
    Rectangle {
        anchors.fill: parent
        color: root.cardColor
        radius: root.cornerRadius
        Binding {
            target: root.videoItem as Rectangle
            property: "radius"
            value: root.videoRadius
            when: root.videoItem instanceof Rectangle
        }
        Binding {
            target: root.videoItem as App.FusedVideoOutput
            property: "cornerRadius"
            value: root.videoRadius
            when: root.videoItem instanceof App.FusedVideoOutput
        }
        HoverHandler { id: windowHover; blocking: false }
        Loader {
            id: videoLoader
            readonly property bool needsMask: {
                if (!root.videoItem || root.videoItem instanceof Rectangle || root.videoItem instanceof App.FusedVideoOutput)
                    return false;
                // Activity previews and broadcast repeaters wrap a self-clipping VideoSurface.
                for (const child of root.videoItem.children) {
                    if (child instanceof VideoSurface)
                        return false;
                }
                return true;
            }
            x: root.audioLayout ? Theme.space16 : 0
            y: root.audioLayout ? (1 - root.audioExpansion) * (root.height - height) / 2 + root.audioExpansion * Theme.space12 : 0
            width: root.audioLayout ? (1 - root.audioExpansion) * Math.min(Theme.controlHeight * 3, root.height - Theme.space24)
                + root.audioExpansion * Math.min(Theme.controlHeight * 2, root.height - Theme.space32 - Theme.space16) : parent.width
            height: root.audioLayout ? width : parent.height
            sourceComponent: root.videoContent
            layer.enabled: root.videoRadius > 0 && needsMask && GraphicsInfo.api !== GraphicsInfo.Software
                && GraphicsInfo.api !== GraphicsInfo.Unknown
            layer.effect: MultiEffect {
                maskEnabled: true
                maskSource: contentMask
                maskThresholdMin: 0.5
                maskSpreadAtMin: 1
            }
        }
        Rectangle {
            id: contentMask
            anchors.fill: videoLoader
            visible: false
            radius: root.videoRadius
            color: Theme.mask
            antialiasing: true
            layer.enabled: videoLoader.layer.enabled
        }
        MouseArea {
            id: interaction
            objectName: "pictureInPictureContentDragArea"
            anchors.fill: parent
            z: 1
            property point pressPosition: Qt.point(0, 0)
            property bool movingWindow: false
            readonly property bool clicksContent: !root.audioLayout && typeof root.contentClickCallback === "function"
            enabled: !root.freeCefLayout && (root.contentDraggable || clicksContent)
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            focus: true
            activeFocusOnTab: true
            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
            Keys.onTabPressed: event => {
                if (root.audioLayout) root.audioKeyboardControls = true;
                (root.freeCefLayout ? closeButton : returnButton).forceActiveFocus(Qt.TabFocusReason);
                event.accepted = true;
            }
            onPressed: mouse => {
                pressPosition = Qt.point(mouse.x, mouse.y);
                movingWindow = false;
                if (root.contentDraggable && !clicksContent) {
                    movingWindow = true;
                    root.startSystemMove();
                }
            }
            onPositionChanged: mouse => {
                if (pressed && root.contentDraggable && !movingWindow &&
                    Math.abs(mouse.x - pressPosition.x) + Math.abs(mouse.y - pressPosition.y) >= drag.threshold) {
                    movingWindow = true;
                    root.startSystemMove();
                }
            }
            onClicked: mouse => {
                if (!movingWindow && clicksContent)
                    root.contentClickCallback(Qt.point(mouse.x, mouse.y));
            }
            onCanceled: movingWindow = true
        }
        FocusScope {
            id: chrome
            objectName: "pictureInPictureControls"
            anchors.fill: parent
            z: 2
            opacity: root.audioLayout || root.controlsShown ? 1 : 0
            Keys.onEscapePressed: event => {
                root.audioKeyboardControls = false;
                interaction.forceActiveFocus(Qt.OtherFocusReason);
                event.accepted = true;
            }
            Rectangle {
                visible: !root.audioLayout && !root.freeCefLayout
                anchors { left: parent.left; right: parent.right; top: parent.top }
                height: Theme.controlHeight + Theme.space32
                topLeftRadius: root.cornerRadius
                topRightRadius: root.cornerRadius
                gradient: Gradient {
                    GradientStop { position: 0; color: Theme.scrim }
                    GradientStop { position: 0.5; color: Theme.scrim }
                    GradientStop { position: 1; color: Theme.rgbaColor(Theme.dropShadow.r, Theme.dropShadow.g, Theme.dropShadow.b, 0) }
                }
            }
            Text {
                objectName: "pictureInPictureName"
                visible: !root.audioLayout && !root.freeCefLayout
                anchors {
                    left: parent.left; top: parent.top
                    leftMargin: Theme.space12; topMargin: Theme.space12
                    right: closeButton.left; rightMargin: Theme.space8
                }
                text: root.label
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Theme.textStrong
                font.pixelSize: Theme.fontMd
                font.weight: Font.Bold
            }
            PipButton {
                id: closeButton
                objectName: "pictureInPictureClose"
                anchors { top: parent.top; right: parent.right; margins: Theme.space12 }
                icon.source: "qrc:/icons/x.svg"
                label: qsTr("Close")
                opacity: root.audioLayout ? root.audioExpansion : 1
                enabled: !root.audioLayout || root.controlsShown
                onClicked: root.close()
            }
            Item {
                id: controlPane
                objectName: "pictureInPictureControlPane"
                opacity: root.audioLayout ? root.audioExpansion : 1
                enabled: !root.audioLayout || root.controlsShown
                visible: !root.freeCefLayout
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
                height: Theme.controlHeightCompact + Theme.space24
                DiscordSlider {
                    id: seekSlider
                    objectName: "pictureInPictureProgress"
                    anchors {
                        left: parent.left; right: parent.right; bottom: parent.bottom
                        leftMargin: Theme.space16; rightMargin: Theme.space16
                    }
                    height: Theme.space16
                    from: 0
                    to: Math.max(1, root.timeline?.duration ?? 0)
                    visible: root.hasTimeline
                    enabled: root.timeline?.seekable === true && typeof root.seekCallback === "function"
                    padding: 0
                    property string requestToken: ""
                    property string requestMedia: ""
                    property real requestedPosition: 0
                    property bool seekMoved: false
                    Accessible.name: qsTr("Playback position")
                    Binding {
                        target: seekSlider
                        property: "value"
                        value: Math.min(seekSlider.to, root.playbackPosition)
                        when: !seekSlider.pressed
                        restoreMode: Binding.RestoreNone
                    }
                    onPressedChanged: {
                        if (pressed) {
                            requestToken = root.presentation.token ?? "";
                            requestMedia = root.presentation.mediaId ?? "";
                            requestedPosition = value;
                            seekMoved = false;
                        } else if (seekMoved && typeof root.seekCallback === "function") {
                            root.seekCallback(requestToken, requestMedia, requestedPosition);
                            seekMoved = false;
                        }
                    }
                    onMoved: {
                        requestedPosition = value;
                        if (pressed) {
                            seekMoved = true;
                        } else if (typeof root.seekCallback === "function") {
                            root.seekCallback(root.presentation.token, root.presentation.mediaId, value);
                        }
                    }
                    background: Item {
                        anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter }
                        height: Theme.space4
                        Rectangle {
                            anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter }
                            height: Theme.space2
                            color: root.lightAudioCard ? Theme.rgbaColor(root.foreground.r, root.foreground.g, root.foreground.b, 0.28)
                                : Theme.overlayBorder
                        }
                        Rectangle {
                            objectName: "pictureInPicturePlayedProgress"
                            width: seekSlider.visualPosition * parent.width
                            height: parent.height
                            radius: Theme.space2
                            visible: width > 0
                            color: root.foreground
                            border { width: 1; color: root.progressOutline }
                        }
                    }
                    handle: Rectangle {
                        x: seekSlider.visualPosition * (seekSlider.width - width)
                        y: (seekSlider.height - height) / 2
                        width: Theme.space8
                        height: width
                        radius: width / 2
                        visible: seekSlider.enabled && (seekSlider.hovered || seekSlider.pressed || seekSlider.visualFocus)
                        color: root.foreground
                        border { width: 1; color: root.progressOutline }
                    }
                }
                RowLayout {
                    id: controlsRow
                    anchors {
                        left: parent.left; right: parent.right; bottom: parent.bottom
                        leftMargin: root.audioLayout ? parent.width - implicitWidth - Theme.space12 : playbackColumn.width + Theme.space12
                        rightMargin: Theme.space12
                        bottomMargin: root.audioLayout ? Theme.space32 + Theme.space4 : Theme.space16
                    }
                    height: Theme.controlHeightCompact
                    spacing: Theme.space4
                    layoutDirection: root.audioLayout ? Qt.RightToLeft : Qt.LeftToRight
                    Text {
                        objectName: "pictureInPictureTime"
                        Layout.fillWidth: true
                        visible: root.hasTimeline && !root.audioLayout
                        text: root.formatTime(seekSlider.pressed ? seekSlider.requestedPosition : root.playbackPosition)
                            + " / " + root.formatTime(root.timeline?.duration ?? 0)
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: Theme.textStrong
                        font.pixelSize: Theme.fontCaption
                        style: Text.Outline
                        styleColor: Theme.dropShadow
                    }
                    Item { Layout.fillWidth: true; visible: !root.hasTimeline && !root.audioLayout }
                    PipButton {
                        id: returnButton
                        objectName: "pictureInPictureReturn"
                        icon.source: "qrc:/icons/maximize.svg"
                        label: qsTr("Return to Driscord")
                        onClicked: root.returnCallback()
                    }
                    PipButton {
                        id: muteButton
                        objectName: "pictureInPictureMute"
                        property string requestToken: ""
                        property string requestMedia: ""
                        onHoveredChanged: {
                            if (hovered) volumeClose.stop();
                            else volumeClose.restart();
                        }
                        icon.source: root.effectivelyMuted ? "qrc:/icons/volume-x.svg" : "qrc:/icons/volume.svg"
                        label: root.hasVolume ? (root.effectivelyMuted ? qsTr("Unmute") : qsTr("Mute")) : root.muteText
                        tipVisible: audioHint.running || (!root.hasVolume && (hovered || visualFocus))
                        tipText: audioHint.running
                            ? (root.audioSuppressed ? qsTr("Activity sound is blocked by your audio settings.")
                                : qsTr("Activity sound is muted. Use this speaker button to enable it.")) : label
                        onPressed: {
                            requestToken = root.audioToken;
                            requestMedia = root.audioMedia;
                        }
                        onClicked: root.toggleMute(requestToken, requestMedia)
                        Rectangle {
                            id: volumePopup
                            objectName: "pictureInPictureVolumePopup"
                            parent: chrome
                            x: controlPane.x + controlsRow.x + muteButton.x + (root.audioLayout ? muteButton.width - width : (muteButton.width - width) / 2)
                            y: root.audioLayout ? Theme.space12 : controlPane.y + controlsRow.y + muteButton.y - height
                            width: root.audioLayout ? Theme.controlHeight * 4 : Theme.controlHeight
                            height: root.audioLayout ? Theme.controlHeightCompact : Math.min(Theme.controlHeight * 3,
                                Math.max(Theme.space32, controlPane.y + controlsRow.y + muteButton.y - Theme.space4))
                            z: 4
                            visible: !root.freeCefLayout && root.hasVolume && (muteButton.hovered || muteButton.visualFocus ||
                                volumeHover.hovered || volumeBridgeHover.hovered || volumeSlider.pressed || volumeSlider.visualFocus || volumeClose.running)
                            color: root.lightAudioCard ? Theme.bgDeepest : Theme.scrim
                            radius: Theme.radiusControl
                            MouseArea {
                                anchors.fill: parent
                                acceptedButtons: Qt.AllButtons
                                onWheel: wheel => wheel.accepted = true
                            }
                            HoverHandler {
                                id: volumeHover
                                blocking: false
                                onHoveredChanged: {
                                    if (hovered) volumeClose.stop();
                                    else volumeClose.restart();
                                }
                            }
                            Timer { id: volumeClose; interval: 120 }
                            Text {
                                id: volumeLabel
                                x: root.audioLayout ? Theme.space8 : (parent.width - width) / 2
                                y: root.audioLayout ? (parent.height - height) / 2 : Theme.space4
                                width: root.audioLayout ? Theme.space32 : implicitWidth
                                horizontalAlignment: Text.AlignHCenter
                                text: Math.round(volumeSlider.value) + "%"
                                textFormat: Text.PlainText
                                font.pixelSize: Theme.fontCaption
                                color: Theme.textStrong
                            }
                            DiscordSlider {
                                id: volumeSlider
                                objectName: "pictureInPictureVolume"
                                x: root.audioLayout ? volumeLabel.x + volumeLabel.width + Theme.space8 : (parent.width - width) / 2
                                y: root.audioLayout ? Theme.space4 : volumeLabel.y + volumeLabel.height + Theme.space4
                                orientation: root.audioLayout ? Qt.Horizontal : Qt.Vertical
                                width: root.audioLayout ? parent.width - x - Theme.space8 : Theme.space24
                                height: root.audioLayout ? Theme.space24 : parent.height - y - Theme.space8
                                padding: 0
                                from: 0
                                to: root.volume?.maximum ?? 100
                                stepSize: 1
                                property string requestToken: ""
                                property string requestMedia: ""
                                Accessible.name: qsTr("Volume")
                                Binding {
                                    target: volumeSlider
                                    property: "value"
                                    value: Math.min(volumeSlider.to, root.volume?.value ?? 0)
                                    when: !volumeSlider.pressed
                                    restoreMode: Binding.RestoreNone
                                }
                                onPressedChanged: {
                                    if (pressed) {
                                        requestToken = root.audioToken;
                                        requestMedia = root.audioMedia;
                                    }
                                }
                                onMoved: {
                                    if (typeof root.volumeCallback === "function")
                                        root.volumeCallback(pressed ? requestToken : root.audioToken,
                                            pressed ? requestMedia : root.audioMedia, value, false);
                                }
                                background: Rectangle {
                                    x: root.audioLayout ? Theme.space8 : (volumeSlider.width - width) / 2
                                    y: root.audioLayout ? (volumeSlider.height - height) / 2 : Theme.space8
                                    width: root.audioLayout ? Math.max(0, volumeSlider.width - Theme.space16) : Theme.space2
                                    height: root.audioLayout ? Theme.space2 : Math.max(0, volumeSlider.height - Theme.space16)
                                    color: Theme.overlayBorder
                                    Rectangle {
                                        width: root.audioLayout ? volumeSlider.visualPosition * parent.width : parent.width
                                        height: root.audioLayout ? parent.height : (1 - volumeSlider.visualPosition) * parent.height
                                        y: root.audioLayout ? 0 : parent.height - height
                                        color: Theme.brand
                                    }
                                }
                                handle: Rectangle {
                                    x: root.audioLayout ? volumeSlider.visualPosition * (volumeSlider.width - width) : (volumeSlider.width - width) / 2
                                    y: root.audioLayout ? (volumeSlider.height - height) / 2 : volumeSlider.visualPosition * (volumeSlider.height - height)
                                    width: Theme.space16
                                    height: width
                                    radius: width / 2
                                    color: Theme.textStrong
                                }
                            }
                        }
                        Item {
                            parent: chrome
                            x: controlPane.x + controlsRow.x + muteButton.x
                            y: volumePopup.y + volumePopup.height
                            width: muteButton.width
                            height: Math.max(0, controlPane.y + controlsRow.y + muteButton.y - y)
                            visible: root.audioLayout && volumePopup.visible
                            z: 4
                            HoverHandler {
                                id: volumeBridgeHover
                                blocking: false
                                onHoveredChanged: {
                                    if (hovered) volumeClose.stop();
                                    else volumeClose.restart();
                                }
                            }
                        }
                    }
                    PipButton {
                        objectName: "pictureInPictureStop"
                        visible: !root.audioLayout
                        icon.source: root.stopIcon
                        label: root.stopText
                        hoverColor: Theme.danger
                        onClicked: root.stopCallback()
                    }
                }
                Text {
                    objectName: "pictureInPictureAudioElapsed"
                    visible: root.audioLayout && root.hasTimeline
                    anchors { left: seekSlider.left; bottom: seekSlider.top }
                    text: root.formatTime(seekSlider.pressed ? seekSlider.requestedPosition : root.playbackPosition)
                    textFormat: Text.PlainText
                    color: root.foreground
                    font.pixelSize: Theme.fontCaption
                }
                Text {
                    visible: root.audioLayout && root.hasTimeline
                    anchors { right: seekSlider.right; bottom: seekSlider.top }
                    text: root.formatTime(root.timeline?.duration ?? 0)
                    textFormat: Text.PlainText
                    color: root.foreground
                    font.pixelSize: Theme.fontCaption
                }
            }
            Column {
                id: playbackColumn
                objectName: "pictureInPicturePlayback"
                visible: !root.freeCefLayout
                x: root.audioLayout ? videoLoader.x + videoLoader.width + Theme.space16 : Theme.space8
                readonly property real metadataHeight: artistText.height + trackText.height + spacing
                y: root.audioLayout ? (1 - root.audioExpansion) * (root.height - metadataHeight) / 2
                    + root.audioExpansion * (controlPane.y + controlsRow.y + (controlsRow.height - playbackActions.height) / 2 - (height - playbackActions.height)) : controlPane.y + Theme.space8
                width: root.audioLayout ? root.width - x - Theme.space16
                    - root.audioExpansion * (Theme.controlHeightCompact * 2 + Theme.space16) : playbackActions.implicitWidth
                spacing: Theme.space2
                Text {
                    id: artistText
                    objectName: "pictureInPictureArtist"
                    visible: root.audioLayout
                    opacity: root.audioLayout && volumePopup.visible ? 0 : 1
                    width: parent.width
                    height: font.pixelSize + Theme.space4
                    text: root.presentation.artist ?? ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignHCenter
                    color: root.lightAudioCard ? Theme.neutral : Theme.textNormal
                    font.pixelSize: Theme.fontMd + root.audioExpansion * (Theme.fontCaption - Theme.fontMd)
                }
                Text {
                    id: trackText
                    objectName: "pictureInPictureTrack"
                    visible: root.audioLayout
                    opacity: root.audioLayout && volumePopup.visible ? 0 : 1
                    width: parent.width
                    text: root.label
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    maximumLineCount: 2
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignHCenter
                    color: root.foreground
                    font.pixelSize: Theme.fontTitle + root.audioExpansion * (Theme.fontMd - Theme.fontTitle)
                    font.weight: Font.Bold
                }
                RowLayout {
                    id: playbackActions
                    objectName: "pictureInPicturePlaybackActions"
                    opacity: root.audioLayout ? root.audioExpansion : 1
                    enabled: !root.audioLayout || root.controlsShown
                    width: root.audioLayout ? Math.max(Theme.controlHeightCompact, implicitWidth) : implicitWidth
                    height: root.audioLayout ? Theme.controlHeightCompact : implicitHeight
                    x: root.audioLayout ? (parent.width - width) / 2 : 0
                    spacing: Theme.space4
                    Item {
                        id: audioActions
                        visible: root.centeredAudioActions
                        implicitWidth: Theme.controlHeightCompact * 5 + Theme.space4 * 4
                        implicitHeight: Theme.controlHeightCompact
                    }
                    Repeater {
                        parent: root.centeredAudioActions ? audioActions : playbackActions
                        model: actions
                        delegate: PipButton {
                            required property string actionId
                            required property string actionLabel
                            required property string iconName
                            required property bool available
                            required property real audioSlot
                            x: root.centeredAudioActions ? (audioActions.width - width) / 2 + audioSlot * (Theme.controlHeightCompact + Theme.space4) : 0
                            y: root.centeredAudioActions ? (audioActions.height - height) / 2 : 0
                            implicitWidth: root.centeredAudioActions && audioSlot !== 0 ? Theme.space24 : Theme.controlHeightCompact
                            implicitHeight: implicitWidth
                            icon.width: root.centeredAudioActions && audioSlot !== 0 ? Theme.space12 : Theme.space16
                            icon.height: root.centeredAudioActions && audioSlot !== 0 ? Theme.space12 : Theme.space16
                            property string requestToken: ""
                            property string requestMedia: ""
                            objectName: "pictureInPictureAction-" + actionId
                            label: actionLabel
                            visible: root.audioLayout || available
                            enabled: available
                            icon.source: "qrc:/icons/" + (iconName || "more-horizontal") + ".svg"
                            onPressed: {
                                requestToken = root.presentation.token ?? "";
                                requestMedia = root.presentation.mediaId ?? "";
                            }
                            onClicked: {
                                if (typeof root.actionCallback === "function")
                                    root.actionCallback(requestToken, requestMedia, actionId);
                            }
                        }
                    }
                }
            }
        }
        Repeater {
            model: [Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge, Qt.BottomEdge,
                Qt.LeftEdge | Qt.TopEdge, Qt.RightEdge | Qt.TopEdge,
                Qt.LeftEdge | Qt.BottomEdge, Qt.RightEdge | Qt.BottomEdge]
            delegate: MouseArea {
                required property int modelData
                readonly property bool horizontalEdge: (modelData & (Qt.LeftEdge | Qt.RightEdge)) !== 0
                readonly property bool verticalEdge: (modelData & (Qt.TopEdge | Qt.BottomEdge)) !== 0
                readonly property bool corner: horizontalEdge && verticalEdge
                property bool systemResize: false
                property point pressGlobal: Qt.point(0, 0)
                property rect originalBounds: Qt.rect(0, 0, 0, 0)
                objectName: "pictureInPictureResize-" + modelData
                z: 3
                width: corner ? Theme.space12 : horizontalEdge ? Theme.space4 : root.width - Theme.space24
                height: corner ? Theme.space12 : verticalEdge ? Theme.space4 : root.height - Theme.space24
                x: (modelData & Qt.LeftEdge) ? 0 : (modelData & Qt.RightEdge) ? root.width - width : Theme.space12
                y: (modelData & Qt.TopEdge) ? 0 : (modelData & Qt.BottomEdge) ? root.height - height : Theme.space12
                acceptedButtons: Qt.LeftButton
                cursorShape: corner
                    ? ((modelData === (Qt.LeftEdge | Qt.TopEdge) || modelData === (Qt.RightEdge | Qt.BottomEdge))
                        ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor)
                    : horizontalEdge ? Qt.SizeHorCursor : Qt.SizeVerCursor
                onPressed: mouse => {
                    originalBounds = Qt.rect(root.x, root.y, root.width, root.height);
                    pressGlobal = mapToGlobal(mouse.x, mouse.y);
                    systemResize = root.startSystemResize(modelData);
                }
                onPositionChanged: mouse => {
                    if (!pressed || systemResize)
                        return;
                    const point = mapToGlobal(mouse.x, mouse.y);
                    const dx = point.x - pressGlobal.x;
                    const dy = point.y - pressGlobal.y;
                    root.resizeFromEdges(modelData, Qt.rect(
                        originalBounds.x + ((modelData & Qt.LeftEdge) ? dx : 0),
                        originalBounds.y + ((modelData & Qt.TopEdge) ? dy : 0),
                        originalBounds.width + ((modelData & Qt.RightEdge) ? dx : (modelData & Qt.LeftEdge) ? -dx : 0),
                        originalBounds.height + ((modelData & Qt.BottomEdge) ? dy : (modelData & Qt.TopEdge) ? -dy : 0)));
                }
            }
        }
    }
    function syncActions() {
        if (!actions)
            return;
        const next = root.presentation.actions ?? [];
        let replace = actions.count !== next.length;
        for (let index = 0; !replace && index < next.length; ++index)
            replace = actions.get(index).actionId !== next[index].id;
        if (replace)
            actions.clear();
        const slots = new Map();
        const primary = next.findIndex(action => action.icon === "play" || action.icon === "pause");
        if (primary >= 0) slots.set(primary, 0);
        for (const [icon, slot] of [["skip-back", -1], ["skip-forward", 1]]) {
            const index = next.findIndex((action, position) => action.icon === icon && !slots.has(position));
            if (index >= 0) slots.set(index, slot);
        }
        const spare = [-1, 1, -2, 2].filter(slot => !Array.from(slots.values()).includes(slot));
        for (let index = 0; index < next.length; ++index) {
            if (!slots.has(index)) slots.set(index, spare.shift());
        }
        for (let index = 0; index < next.length; ++index) {
            const icon = next[index].icon ?? "";
            const slot = slots.get(index);
            const entry = { actionId: next[index].id, actionLabel: next[index].label,
                iconName: icon, available: next[index].enabled === true, audioSlot: slot };
            if (replace) {
                actions.append(entry);
            } else {
                for (const field of ["actionLabel", "iconName", "available", "audioSlot"]) {
                    if (actions.get(index)[field] !== entry[field])
                        actions.setProperty(index, field, entry[field]);
                }
            }
        }
    }
    function toggleMute(token, mediaId) {
        if (root.audioSuppressed) { root.showAudioMutedHint(); return; }
        if (typeof root.audioMuteCallback === "function") {
            if (token === root.audioToken) root.audioMuteCallback(token, !root.effectivelyMuted);
            return;
        }
        if (root.hasVolume && (token !== root.presentation.token || mediaId !== root.presentation.mediaId))
            return;
        const muted = !root.effectivelyMuted;
        if (root.hasVolume) {
            const value = !muted && root.volume.value <= 0
                ? Math.min(root.volume.maximum, root.audibleVolume) : root.volume.value;
            root.volumeCallback(token, mediaId, value, muted);
        } else root.muteCallback(muted);
    }
    function showAudioMutedHint() {
        if (root.presenting && (root.audioMuted || root.audioSuppressed)) audioHint.restart();
    }
    onAudioMutedChanged: if (!root.audioMuted && !root.audioSuppressed) audioHint.stop()
    onAudioSuppressedChanged: if (!root.audioMuted && !root.audioSuppressed) audioHint.stop()
    function formatTime(seconds) {
        const value = Math.max(0, Math.floor(seconds));
        const hours = Math.floor(value / 3600);
        const minutes = Math.floor(value / 60) % 60;
        const rest = String(value % 60).padStart(2, "0");
        return hours > 0 ? hours + ":" + String(minutes).padStart(2, "0") + ":" + rest
            : minutes + ":" + rest;
    }
    function relativeLuminance(color: color): real {
        const linear = channel => channel <= 0.04045 ? channel / 12.92 : Math.pow((channel + 0.055) / 1.055, 2.4);
        return 0.2126 * linear(color.r) + 0.7152 * linear(color.g) + 0.0722 * linear(color.b);
    }
    component PipButton: IconButton {
        id: button
        required property string label
        property bool tipVisible: button.hovered || button.visualFocus
        property string tipText: button.label
        implicitWidth: Theme.controlHeightCompact
        implicitHeight: implicitWidth
        focusPolicy: Qt.TabFocus
        hoverEnabled: true
        iconColor: enabled ? root.foreground : Theme.textDim
        restColor: Theme.rgbaColor(Theme.bgDeepest.r, Theme.bgDeepest.g, Theme.bgDeepest.b, root.lightAudioCard ? 0.1 : 0.45)
        hoverColor: root.lightAudioCard ? Theme.rgbaColor(Theme.bgDeepest.r, Theme.bgDeepest.g, Theme.bgDeepest.b, 0.18) : Theme.bgHover
        pressedColor: root.lightAudioCard ? Theme.rgbaColor(Theme.bgDeepest.r, Theme.bgDeepest.g, Theme.bgDeepest.b, 0.24) : Theme.bgSelected
        Accessible.name: label
        Loader {
            active: button.tipVisible && button.tipText !== ""
            sourceComponent: PlainToolTip {
                objectName: "pipButtonTooltip"
                parent: button
                visible: true
                text: button.tipText
            }
        }
        background: Rectangle {
            radius: Theme.radiusControl
            color: button.down ? button.pressedColor : button.hovered ? button.hoverColor : button.restColor
            border.width: button.visualFocus ? Theme.space2 : 0
            border.color: Theme.focusRing
        }
    }
}
