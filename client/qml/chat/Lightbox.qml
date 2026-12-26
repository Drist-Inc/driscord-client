pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtMultimedia
import driscord
import driscord as App

// A message's picture over the dimmed window: its preview at once, the
// original when it arrives.
Popup {
    id: root

    required property App.Messages messages
    required property App.AvatarTint avatarTint

    // The attachment on show, kept current by its owner; null closes the view.
    property var attachment: null

    readonly property var shown: root.attachment ?? ({
            id: -1,
            kind: "image",
            name: "",
            sizeText: "",
            width: 0,
            height: 0,
            preview: "",
            source: ""
        })
    readonly property bool sized: root.shown.width > 0 && root.shown.height > 0
    readonly property real shownId: root.shown.id
    property bool canPrev: false
    property bool canNext: false
    property real zoom: 1
    property real panX: 0
    property real panY: 0
    property bool detailed: false
    property real swiped: 0
    property bool swipeDone: false
    property bool videoReady: false
    readonly property bool windowVisible: viewport.windowVisible
    readonly property bool playbackWanted: root.visible && root.windowVisible
    readonly property real maxZoom: Math.max(4, 2 / frame.fit)
    readonly property real shownPanX: zoomArea.clampPan(root.panX, frame.x, frame.width, viewport.width, root.zoom)
    readonly property real shownPanY: zoomArea.clampPan(root.panY, frame.y, frame.height, viewport.height, root.zoom)

    signal stepped(int direction)

    objectName: "lightbox"
    parent: Overlay.overlay
    x: 0
    y: 0
    width: parent ? parent.width : 0
    height: parent ? parent.height : 0
    padding: 0
    modal: true
    dim: false
    focus: true
    closePolicy: Popup.CloseOnEscape
    enter: SurfaceEnterTransition { startScale: 1 }
    exit: SurfaceExitTransition { startScale: 1 }

    onAttachmentChanged: if (root.attachment === null)
        root.close()
    onShownIdChanged: {
        root.zoomAt(0, 0, 1);
        root.detailed = false;
        root.videoReady = false;
        if (root.visible)
            root.fetchOriginal();
    }
    onAboutToShow: {
        root.zoomAt(0, 0, 1);
        root.fetchOriginal();
    }

    background: Rectangle {
        color: Theme.scrim
    }

    contentItem: Item {
        id: viewport
        readonly property bool windowVisible: Window.window === null
            || (Window.window.visible && Window.window.visibility !== Window.Minimized)

        ZoomArea {
            id: zoomArea
            objectName: "lightboxScrim"
            anchors.fill: parent
            cursorShape: root.zoom > 1 ? (zoomArea.pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor) : Qt.ArrowCursor
            onZoomed: (x, y, factor) => root.zoomAt(x, y, root.zoom * factor)
            onPanned: (dx, dy) => {
                if (root.zoom > 1) {
                    root.panX = root.shownPanX + dx;
                    root.panY = root.shownPanY + dy;
                } else if (Math.abs(dx) > Math.abs(dy)) {
                    root.swipe(dx);
                }
            }
            onPressedChanged: root.restSwipe()
            onClicked: mouse => {
                if (!zoomArea.moved && !root.onPicture(mouse.x, mouse.y))
                    root.close();
            }
            onDoubleClicked: mouse => {
                if (root.onPicture(mouse.x, mouse.y))
                    root.zoomAt(mouse.x, mouse.y, root.zoom > 1 ? 1 : Math.max(2, 1 / frame.fit));
            }
        }
        Timer {
            id: swipeRest
            interval: 400
            onTriggered: root.restSwipe()
        }
        Shortcut {
            sequence: "Left"
            enabled: root.visible && root.canPrev
            onActivated: root.stepped(-1)
        }
        Shortcut {
            sequence: "Right"
            enabled: root.visible && root.canNext
            onActivated: root.stepped(1)
        }

        Item {
            id: stage
            anchors.fill: parent
            transform: [
                Scale {
                    xScale: root.zoom
                    yScale: root.zoom
                },
                Translate {
                    x: root.shownPanX
                    y: root.shownPanY
                }
            ]

            RoundedClip {
                id: frame
                objectName: "lightboxFrame"

                readonly property real naturalWidth: root.sized ? root.shown.width : 640
                readonly property real naturalHeight: root.sized ? root.shown.height : 360
                readonly property real fit: Math.min(1, Math.min(900, parent.width * 0.7) / frame.naturalWidth, Math.max(1, parent.height - 2 * 72) / frame.naturalHeight)

                anchors.centerIn: parent
                width: Math.round(frame.naturalWidth * frame.fit)
                height: Math.round(frame.naturalHeight * frame.fit)
                layer.enabled: frame.maskSupported && root.zoom === 1

                Rectangle {
                    anchors.fill: parent
                    color: Theme.bgSecondary
                }
                Image {
                    objectName: "lightboxPreview"
                    anchors.fill: parent
                    visible: !original.ready
                    readonly property bool avatarPreview: root.shown.kind === "avatar"
                    source: root.shown.preview
                    sourceSize: avatarPreview ? root.shown.previewSize : Qt.size(-1, -1)
                    fillMode: avatarPreview ? Image.PreserveAspectCrop : Image.PreserveAspectFit
                    mipmap: avatarPreview
                    asynchronous: avatarPreview
                    autoTransform: true
                }
                Loader {
                    id: original

                    readonly property bool ready: {
                        if (root.shown.kind === "animation")
                            return root.videoReady;
                        if (root.shown.kind === "avatar") {
                            const avatar = original.item as AvatarBox;
                            return avatar !== null && avatar.imageReady;
                        }
                        const image = original.item as Image;
                        return image !== null && image.status === Image.Ready;
                    }

                    anchors.fill: parent
                    sourceComponent: {
                        switch (root.shown.kind) {
                        case "avatar":
                            return avatarOriginal;
                        case "gif":
                            return animatedOriginal;
                        case "animation":
                            return videoOriginal;
                        }
                        return stillOriginal;
                    }
                }
                Component {
                    id: avatarOriginal
                    AvatarBox {
                        objectName: "lightboxAvatar"
                        avatarTint: root.avatarTint
                        avatarUrl: root.shown.source
                        size: root.shown.width
                        circular: false
                        animating: root.playbackWanted
                        visible: original.ready
                    }
                }
                Component {
                    id: videoOriginal
                    Item {
                        MediaPlayer {
                            id: loop
                            objectName: "lightboxPlayer"
                            source: root.shown.source
                            loops: MediaPlayer.Infinite
                            videoOutput: movie
                            onSourceChanged: loop.sync()
                            onMediaStatusChanged: loop.sync()
                            onPlaybackStateChanged: root.videoReady = root.videoReady || loop.playbackState === MediaPlayer.PlayingState
                            Component.onCompleted: loop.sync()

                            function sync() {
                                if (!root.visible)
                                    loop.stop();
                                else if (!root.windowVisible)
                                    loop.pause();
                                else if (loop.source.toString() !== ""
                                    && loop.mediaStatus !== MediaPlayer.NoMedia
                                    && loop.mediaStatus !== MediaPlayer.InvalidMedia)
                                    loop.play();
                            }
                        }
                        VideoOutput {
                            id: movie
                            objectName: "lightboxOriginal"
                            anchors.fill: parent
                            visible: original.ready
                            fillMode: VideoOutput.PreserveAspectFit
                        }
                        Connections {
                            target: root
                            function onVisibleChanged() {
                                loop.sync();
                            }
                            function onWindowVisibleChanged() {
                                loop.sync();
                            }
                        }
                    }
                }
                Component {
                    id: stillOriginal
                    Image {
                        objectName: "lightboxOriginal"
                        visible: original.ready
                        source: root.shown.source
                        sourceSize: root.detailed ? Qt.size(8192, 8192) : Qt.size(frame.width * Screen.devicePixelRatio, frame.height * Screen.devicePixelRatio)
                        fillMode: Image.PreserveAspectFit
                        autoTransform: true
                        asynchronous: true
                    }
                }
                Component {
                    id: animatedOriginal
                    AnimatedImage {
                        objectName: "lightboxOriginal"
                        visible: original.ready
                        source: root.shown.source
                        playing: root.playbackWanted
                        fillMode: Image.PreserveAspectFit
                        autoTransform: true
                        cache: false
                    }
                }
            }
        }

        Row {
            id: captionRow
            visible: root.zoom === 1
            anchors.horizontalCenter: parent.horizontalCenter
            y: frame.y + frame.height + Theme.space12
            spacing: Theme.space8
            readonly property real maxRowWidth: Math.max(0, viewport.width - Theme.space32)
            readonly property real detailMax: detailText.visible ? Math.min(detailText.implicitWidth, maxRowWidth * 0.48) : 0
            readonly property real nameMax: Math.max(0, maxRowWidth - (detailText.visible ? detailMax + spacing : 0))

            Text {
                id: nameText
                objectName: "lightboxName"
                width: Math.min(implicitWidth, Math.min(viewport.width / 2, captionRow.nameMax))
                text: root.shown.name
                textFormat: Text.PlainText
                color: Theme.textOnAccent
                elide: Text.ElideMiddle
                font {
                    pixelSize: Theme.fontMd
                    weight: Font.DemiBold
                }
            }
            Text {
                id: detailText
                objectName: "lightboxDetail"
                visible: root.shown.id >= 0
                width: Math.min(implicitWidth, captionRow.detailMax)
                anchors.baseline: nameText.baseline
                text: root.sized ? qsTr("%1 × %2 - %3").arg(root.shown.width).arg(root.shown.height).arg(root.shown.sizeText) : root.shown.sizeText
                textFormat: Text.PlainText
                color: Theme.textOnAccent
                opacity: 0.85
                elide: Text.ElideRight
                font.pixelSize: Theme.fontCaption
            }
        }

        IconButton {
            objectName: "lightboxPrevButton"
            visible: root.canPrev
            anchors {
                left: parent.left
                verticalCenter: parent.verticalCenter
                margins: Theme.space16
            }
            implicitWidth: Theme.controlHeight
            implicitHeight: Theme.controlHeight
            rotation: 90
            iconSize: 20
            iconColor: Theme.textStrong
            restColor: Theme.neutral
            hoverColor: Theme.neutralHover
            icon.source: "qrc:/icons/chevron-down.svg"
            Accessible.name: qsTr("Previous")
            onClicked: root.stepped(-1)
        }
        IconButton {
            objectName: "lightboxNextButton"
            visible: root.canNext
            anchors {
                right: parent.right
                verticalCenter: parent.verticalCenter
                margins: Theme.space16
            }
            implicitWidth: Theme.controlHeight
            implicitHeight: Theme.controlHeight
            rotation: -90
            iconSize: 20
            iconColor: Theme.textStrong
            restColor: Theme.neutral
            hoverColor: Theme.neutralHover
            icon.source: "qrc:/icons/chevron-down.svg"
            Accessible.name: qsTr("Next")
            onClicked: root.stepped(1)
        }

        Row {
            anchors {
                top: parent.top
                right: parent.right
                margins: Theme.space16
            }
            spacing: Theme.space8

            IconButton {
                objectName: "lightboxSaveButton"
                visible: root.shown.id >= 0
                implicitWidth: Theme.controlHeight
                implicitHeight: Theme.controlHeight
                iconSize: 20
                iconColor: Theme.textStrong
                restColor: Theme.neutral
                hoverColor: Theme.neutralHover
                icon.source: "qrc:/icons/download.svg"
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Save as…")
                Accessible.name: ToolTip.text
                onClicked: saveDialog.openFor(root.shown.id, root.shown.name)
            }
            IconButton {
                objectName: "lightboxCloseButton"
                implicitWidth: Theme.controlHeight
                implicitHeight: Theme.controlHeight
                iconSize: 20
                iconColor: Theme.textStrong
                restColor: Theme.neutral
                hoverColor: Theme.neutralHover
                icon.source: "qrc:/icons/x.svg"
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Close")
                Accessible.name: ToolTip.text
                onClicked: root.close()
            }
        }
    }

    SaveAsDialog {
        id: saveDialog
        objectName: "lightboxSaveDialog"
        messages: root.messages
    }

    function avatar(box: AvatarBox): var {
        return {
            id: -1,
            kind: "avatar",
            name: box.displayName,
            sizeText: "",
            width: 256,
            height: 256,
            preview: box.posterSource.toString(),
            previewSize: Qt.size(box.sourcePixelSize, box.sourcePixelSize),
            source: box.avatarUrl
        };
    }

    function fetchOriginal() {
        if (root.shown.id >= 0 && root.shown.source === "")
            root.messages.fetch(root.shown.id, false);
    }

    function onPicture(x: real, y: real): bool {
        return frame.contains(frame.mapFromItem(viewport, x, y));
    }

    function zoomAt(x: real, y: real, next: real) {
        const z = Math.max(1, Math.min(root.maxZoom, next));
        root.panX = x - (x - root.shownPanX) * z / root.zoom;
        root.panY = y - (y - root.shownPanY) * z / root.zoom;
        root.zoom = z;
        if (z > 1)
            root.detailed = true;
    }

    function swipe(dx: real) {
        swipeRest.restart();
        if (root.swipeDone)
            return;
        root.swiped += dx;
        if (Math.abs(root.swiped) < 120)
            return;
        root.swipeDone = true;
        const direction = root.swiped < 0 ? 1 : -1;
        if (direction > 0 ? root.canNext : root.canPrev)
            root.stepped(direction);
    }

    function restSwipe() {
        root.swiped = 0;
        root.swipeDone = false;
    }
}
