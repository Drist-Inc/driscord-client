pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

// Shared geometry and controls keep the first visible frame stable.
Item {
    id: root

    required property App.Messages messages
    required property var attachment

    // In sight, in an active window: a GIF plays only then.
    property bool active: true
    property bool inView: true
    readonly property bool windowVisible: Window.window === null || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property bool previewVisible: root.visible && root.inView && root.windowVisible
    property bool mobile: Platform.isMobile
    property bool available: true
    property real maxWidth: 400
    property bool manuallyRequested: false
    property real previewRequested: -1
    property real gifRequested: -1
    property real displayedId: -1
    property bool automaticLoading: false
    property bool initialized: false

    required property string openLabel
    property Component media
    property bool mediaActive: true
    property bool retainPaused: !root.mobile
    property real decoderId: -1
    property bool moving: false
    property bool showLoadButton: root.gif && (root.heavy || !root.autoPlay) && !root.moving
    readonly property Item mediaItem: stage.item as Item
    readonly property bool gif: root.attachment.kind === "gif" || root.attachment.kind === "animation"
    readonly property bool sized: root.attachment.width > 0 && root.attachment.height > 0
    readonly property real boxWidth: Math.min(400, root.maxWidth)
    readonly property real fit: root.sized ? Math.min(1, root.boxWidth / root.attachment.width, 300 / root.attachment.height) : 1
    // A GIF over the automatic limit stays a still until the user asks for it.
    readonly property bool heavy: root.gif && root.attachment.bytes > root.messages.autoGifBytes
    readonly property bool loaded: root.attachment.source !== ""
    readonly property bool autoPlay: root.messages.autoPlayMedia && !Theme.reducedMotion
    readonly property bool automaticWanted: root.available && root.previewVisible && root.active && root.autoPlay && root.gif && !root.heavy
    readonly property bool playbackRequested: root.manuallyRequested || (root.autoPlay && !root.heavy)

    signal opened
    signal mediaStopping

    implicitWidth: root.sized ? Math.max(1, Math.round(root.attachment.width * root.fit)) : Math.min(320, root.boxWidth)
    implicitHeight: root.sized ? Math.max(1, Math.round(root.attachment.height * root.fit)) : 180
    activeFocusOnTab: true
    enabled: root.available
    Accessible.role: Accessible.Button
    Accessible.name: root.gif && !root.playbackRequested ? qsTr("Load and play GIF %1").arg(root.attachment.name) : root.openLabel
    Accessible.onPressAction: root.activate()
    Keys.onReturnPressed: root.activate()
    Keys.onSpacePressed: root.activate()

    Component.onCompleted: {
        root.initialized = true;
        root.syncMedia();
        root.sync();
    }
    Component.onDestruction: {
        if (stage && stage.item)
            root.mediaStopping();
        root.cancelAutomatic();
    }
    onAvailableChanged: root.sync()
    onPreviewVisibleChanged: root.sync()
    onWindowVisibleChanged: root.syncMedia()
    onAttachmentChanged: {
        root.sync();
        root.syncMedia();
    }
    onAutomaticWantedChanged: root.sync()
    onMediaActiveChanged: root.syncMedia()
    onActiveChanged: root.syncMedia()
    onManuallyRequestedChanged: root.syncMedia()
    onRetainPausedChanged: root.syncMedia()

    RoundedClip {
        anchors.fill: parent

        Rectangle {
            objectName: "attachmentPlaceholder"
            anchors.fill: parent
            color: Theme.bgSecondary
        }
        Image {
            objectName: "attachmentPreview"
            anchors.fill: parent
            visible: !root.moving
            source: root.previewVisible && !root.moving ? root.attachment.preview : ""
            sourceSize: Qt.size(400 * Screen.devicePixelRatio, 300 * Screen.devicePixelRatio)
            cache: false
            fillMode: Image.PreserveAspectFit
            autoTransform: true
            asynchronous: true
        }
        Loader {
            id: stage
            anchors.fill: parent
            active: false
            sourceComponent: root.media
        }
        Rectangle {
            objectName: "gifBadge"
            visible: root.gif && root.playbackRequested && !root.moving
            x: Theme.space8
            y: Theme.space8
            width: badgeText.implicitWidth + 10
            height: badgeText.implicitHeight + Theme.space4
            radius: Theme.radiusSmall
            color: Theme.overlayPanel

            Text {
                id: badgeText
                anchors.centerIn: parent
                text: qsTr("GIF")
                color: Theme.textOnAccent
                font {
                    pixelSize: Theme.fontXs
                    bold: true
                }
            }
        }
        Rectangle {
            objectName: "gifLoadButton"
            visible: root.showLoadButton
            anchors.centerIn: parent
            width: loadText.implicitWidth + 28
            height: 36
            radius: height / 2
            color: Theme.overlayPanel

            Text {
                id: loadText
                objectName: "gifLoadText"
                anchors.centerIn: parent
                text: root.attachment.progress >= 0 ? qsTr("GIF - %1%").arg(Math.round(root.attachment.progress * 100)) : qsTr("GIF - %1").arg(root.attachment.sizeText)
                textFormat: Text.PlainText
                color: Theme.textOnAccent
                font {
                    pixelSize: Theme.fontBody
                    bold: true
                }
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        visible: root.activeFocus
        radius: Theme.radiusControl
        color: "transparent"
        border {
            width: 2
            color: Theme.focusRing
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: root.activate()
    }

    HoverHandler {
        id: hover
    }

    SaveAttachmentButton {
        id: saveAsButton

        anchors {
            top: parent.top
            right: parent.right
            topMargin: Theme.space8
            rightMargin: Theme.space8
        }
        messages: root.messages
        attachment: root.attachment
    }
    GifStar {
        visible: root.gif && (hover.hovered || root.activeFocus)
        anchors {
            top: parent.top
            right: saveAsButton.left
            topMargin: Theme.space8
            rightMargin: Theme.space4
        }
        messages: root.messages
        attachmentId: root.attachment.id
    }

    function activate() {
        if (!root.available)
            return;
        if (!root.gif || root.playbackRequested) {
            if (root.gif) {
                root.manuallyRequested = true;
                root.automaticLoading = false;
            }
            root.opened();
            return;
        }
        root.manuallyRequested = true;
        root.automaticLoading = false;
        if (!root.loaded && root.attachment.progress < 0) {
            root.gifRequested = root.attachment.id;
            root.messages.fetch(root.attachment.id, false);
        }
    }

    function sync() {
        if (!root.initialized)
            return;
        const id = root.attachment.id;
        // Retry a missing preview on the next visit, never on a progress update.
        if (!root.previewVisible || !root.available || root.displayedId !== id)
            root.previewRequested = -1;
        if (root.displayedId !== id) {
            root.cancelAutomatic();
            root.displayedId = id;
            root.manuallyRequested = false;
        }
        if (!root.available || id < 0) {
            root.cancelAutomatic();
            return;
        }
        if (root.previewVisible && root.attachment.preview === "" && root.attachment.progress < 0 && root.previewRequested !== id) {
            root.previewRequested = id;
            root.messages.fetch(id, true);
        }
        if (root.loaded)
            root.automaticLoading = false;
        if (!root.automaticWanted) {
            root.cancelAutomatic();
            return;
        }
        if (!root.loaded && root.attachment.progress < 0 && root.gifRequested !== id) {
            root.gifRequested = id;
            root.automaticLoading = true;
            root.messages.fetch(id, false);
        }
    }

    function syncMedia() {
        if (!root.initialized || !stage)
            return;
        // A cached row can resume its own paused clip. A new attachment
        // passing through the viewport must wait until scrolling settles.
        const resume = root.retainPaused && root.decoderId >= 0 && root.decoderId === root.attachment.id;
        const needed = root.windowVisible && root.mediaActive && (root.active || root.manuallyRequested || resume);
        // Loader clears the item's QML context before its deferred deletion.
        if (!needed && stage.item)
            root.mediaStopping();
        root.decoderId = needed ? root.attachment.id : -1;
        stage.active = needed;
    }

    function cancelAutomatic() {
        if (!root.automaticLoading || root.manuallyRequested)
            return;
        root.automaticLoading = false;
        root.gifRequested = -1;
        if (root.messages && root.displayedId >= 0)
            root.messages.cancel(root.displayedId, false);
    }
}
