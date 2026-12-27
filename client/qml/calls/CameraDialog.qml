pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Media media
    required property App.VideoSinks videoSinks
    property bool publicationAllowed: true

    readonly property var devices: root.media.cameraDevices
    readonly property bool failed: root.media.cameraState === App.CameraState.Failed
    readonly property bool hasFrame: preview.hasFrame
    readonly property string previewSink: Platform.isWeb ? "cam:preview" : "cam:self"
    readonly property bool previewActive: root.visible && cameraScroll.windowVisible

    objectName: "cameraDialog"
    title: qsTr("Camera")
    preferredWidth: 520
    constrainHeightToOverlay: true
    acceptText: qsTr("Turn on")
    acceptVariant: "primary"
    rejectText: qsTr("Cancel")
    acceptObjectName: "cameraOnButton"
    acceptEnabled: root.publicationAllowed && devices.length > 0 && !failed &&
                   (!Platform.isWeb || root.hasFrame) &&
                   !root.media.cameraBackgroundLoading && root.media.cameraBackgroundError === ""

    onAboutToShow: {
        if (!Platform.isWeb)
            deviceBox.currentIndex = Math.max(0, deviceBox.indexOfValue(root.media.cameraDevice))
    }
    onAccepted: if (root.publicationAllowed) root.media.startCamera()
    onPreviewActiveChanged: {
        if (root.previewActive) {
            root.videoSinks.registerSink(root.previewSink, preview)
            root.media.openCameraPreview()
        } else {
            root.videoSinks.unregisterSink(root.previewSink, preview)
            root.media.closeCameraPreview()
        }
    }

    contentItem: Flickable {
        id: cameraScroll
        readonly property bool windowVisible: Window.window !== null
            && Window.window.visible && Window.window.visibility !== Window.Minimized
        implicitHeight: cameraColumn.implicitHeight
        contentWidth: width
        contentHeight: cameraColumn.implicitHeight
        flickableDirection: Flickable.VerticalFlick
        boundsBehavior: Flickable.DragAndOvershootBounds
        interactive: contentHeight > height
        clip: true
        ScrollBar.vertical: DiscordScrollBar {
            policy: ScrollBar.AsNeeded
        }

        ColumnLayout {
            id: cameraColumn
            width: cameraScroll.width
            spacing: Theme.space12

            Rectangle {
                color: Theme.bgDeepest
                radius: Theme.radiusSurface
                clip: true
                Layout.fillWidth: true
                Layout.preferredHeight: width * 9 / 16

                App.FusedVideoOutput {
                    id: preview
                    objectName: "cameraPreview"
                    anchors.fill: parent
                    fillMode: App.FusedVideoOutput.PreserveAspectFit
                    visible: root.hasFrame
                    transform: Scale {
                        origin.x: preview.width / 2
                        xScale: -1
                    }
                }
                Text {
                    objectName: "cameraPreviewMessage"
                    textFormat: Text.PlainText
                    anchors { fill: parent; margins: Theme.space24 }
                    visible: !root.hasFrame
                    text: root.message()
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }

            DiscordComboBox {
                id: deviceBox
                objectName: "cameraDeviceBox"
                visible: root.devices.length > 0
                model: root.devices
                textRole: "name"
                valueRole: "id"
                Layout.fillWidth: true
                onActivated: root.media.cameraDevice = currentValue
            }

            Binding {
                target: deviceBox
                property: "currentIndex"
                when: Platform.isWeb
                value: deviceBox.count > 0 ? Math.max(0, deviceBox.indexOfValue(root.media.cameraDevice)) : -1
            }

            CameraBackgroundControls {
                media: root.media
                Layout.fillWidth: true
            }
        }
    }

    function message() {
        if (root.media.cameraBackgroundLoading)
            return qsTr("Loading background effect…")
        if (root.media.cameraBackgroundError !== "")
            return root.media.cameraBackgroundError
        const failure = root.failed ? root.media.cameraFailure : ""
        if (failure === "permission") {
            if (Platform.isWeb)
                return qsTr("Allow camera access for this site in your browser settings. Also check the system permissions.")
            return qsTr("Driscord is not allowed to use the camera. Allow it in the system settings.")
        }
        if (root.devices.length === 0 || failure === "none")
            return qsTr("No camera was found.")
        if (root.failed)
            return qsTr("The camera could not be opened.")
        return qsTr("Starting the camera…")
    }
}
