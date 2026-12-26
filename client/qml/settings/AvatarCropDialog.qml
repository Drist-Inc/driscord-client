import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import driscord
import driscord as App

// Picks and crops an avatar. The owner uploads what `cropped` describes.
DiscordDialog {
    id: root

    // Corner radius of the 256 px crop frame; the default is a circle.
    property real cropRadius: 128
    signal cropped(url image, real scale, real offsetX, real offsetY)

    property url imageUrl: ""
    property string initialUrl: ""
    property App.AvatarTint avatarTint: null
    readonly property bool hasImage: imageUrl.toString() !== ""
    property real   cropScale: 1.0
    property real   offsetX: 0
    property real   offsetY: 0

    title: qsTr("Set Avatar")
    preferredWidth: 400; preferredHeight: 580
    rejectText: qsTr("Cancel")
    acceptText: qsTr("Save")
    acceptVariant: "primary"
    acceptEnabled: cropImg.status === Image.Ready && !browserFilePicker.pending
    acceptObjectName: "avatarSaveButton"
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onAboutToShow: {
        root.imageUrl = ""
        root.fitToImage()
    }

    onAccepted: root.cropped(root.imageUrl, root.cropScale, root.offsetX, root.offsetY)
    onClosed: {
        if (Platform.isWeb) {
            root.imageUrl = ""
            browserFilePicker.clear()
        }
    }

    App.BrowserAvatarPicker {
        id: browserFilePicker
        onSelected: function(file) {
            root.selectImage(file)
        }
    }

    FileDialog {
        id: filePicker
        objectName: "avatarFilePicker"
        nameFilters: [qsTr("Images (*.png *.jpg *.jpeg *.gif *.webp)")]
        onAccepted: {
            root.selectImage(selectedFile)
        }
    }

    ColumnLayout {
        anchors.fill: parent; spacing: Theme.space16

        DiscordButton {
            text: qsTr("Choose image…")
            variant: "neutral"
            Layout.alignment: Qt.AlignHCenter
            enabled: !browserFilePicker.pending
            onClicked: {
                if (Platform.isWeb)
                    browserFilePicker.open()
                else
                    filePicker.open()
            }
        }

        Text {
            visible: browserFilePicker.error !== ""
            text: browserFilePicker.error
            textFormat: Text.PlainText
            color: Theme.dangerText
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        Item {
            id: previewArea
            clip: true
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 320; Layout.preferredHeight: 320

            Rectangle {
                anchors.fill: parent
                color: Theme.bgTertiary
            }

            Image {
                id: cropImg
                source: root.hasImage || !root.avatarTint || !root.avatarTint.images
                    ? (root.hasImage ? root.imageUrl : root.initialUrl)
                    : root.avatarTint.images.source(root.initialUrl, String(root.avatarTint.images.epoch))
                width:  sourceSize.width  * root.cropScale
                height: sourceSize.height * root.cropScale
                x: root.offsetX + (previewArea.width  - width)  / 2
                y: root.offsetY + (previewArea.height - height) / 2
                fillMode: Image.Stretch
                autoTransform: true
                smooth: true
                cache: !Platform.isWeb || !root.hasImage
                asynchronous: Platform.isWeb && root.hasImage
                onSourceSizeChanged: root.fitToImage()
            }

            ZoomArea {
                id: cropArea
                objectName: "avatarCropArea"
                anchors.fill: parent
                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                enabled: cropImg.status === Image.Ready
                preventStealing: true
                onPanned: (dx, dy) => {
                    root.panTo(root.offsetX + dx, root.offsetY + dy, root.cropScale)
                }
                onZoomed: (x, y, factor) => {
                    const current = cropScaleSlider.value
                    const next = Math.max(cropScaleSlider.from, Math.min(cropScaleSlider.to, current * factor))
                    const px = x - previewArea.width / 2
                    const py = y - previewArea.height / 2
                    const nextX = px - (px - root.offsetX) * next / current
                    const nextY = py - (py - root.offsetY) * next / current
                    cropScaleSlider.value = next
                    root.panTo(nextX, nextY, next)
                }
                onDoubleClicked: root.fitToImage()
            }

            Canvas {
                anchors.fill: parent
                Component.onCompleted: requestPaint()
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    ctx.fillStyle = Theme.cssColor(Theme.cropShade)
                    ctx.fillRect(0, 0, width, height)
                    ctx.globalCompositeOperation = "destination-out"
                    ctx.beginPath()
                    ctx.roundedRect(width / 2 - 128, height / 2 - 128, 256, 256, root.cropRadius, root.cropRadius)
                    ctx.fill()
                    ctx.globalCompositeOperation = "source-over"
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true; spacing: Theme.space8
            Text { text: qsTr("Zoom"); color: Theme.textMuted; font.pixelSize: Theme.fontCaption }
            DiscordSlider {
                id: cropScaleSlider
                objectName: "avatarZoomSlider"
                from: 0.1; to: 8.0; value: 1.0
                Layout.fillWidth: true
                enabled: cropImg.status === Image.Ready
                onValueChanged: {
                    root.cropScale = value
                    root.panTo(root.offsetX, root.offsetY, value)
                }
            }
        }
    }

    // Opens on the avatar already uploaded; saving without choosing a file
    // crops that one again.
    function openFor(current: string) {
        root.initialUrl = current
        root.open()
    }

    function selectImage(url: url) {
        root.initialUrl = ""
        root.imageUrl = url
        root.fitToImage()
    }

    function panTo(x: real, y: real, scale: real) {
        const limitX = Math.max(0, (cropImg.sourceSize.width * scale - 256) / 2)
        const limitY = Math.max(0, (cropImg.sourceSize.height * scale - 256) / 2)
        root.offsetX = Math.max(-limitX, Math.min(limitX, x))
        root.offsetY = Math.max(-limitY, Math.min(limitY, y))
    }

    function fitToImage() {
        root.offsetX = 0
        root.offsetY = 0
        const width = cropImg.sourceSize.width
        const height = cropImg.sourceSize.height
        if (width <= 0 || height <= 0)
            return
        const fitScale = 256.0 / Math.min(width, height)
        cropScaleSlider.from = fitScale
        cropScaleSlider.to = fitScale * 3.0
        cropScaleSlider.value = fitScale
    }
}
