pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

RowLayout {
    id: root
    required property App.SpaceScene scene
    readonly property bool customSelected: !scene.editor.roomColors.some(value => value === scene.editor.roomColor)
    spacing: Theme.space4

    Repeater {
        model: root.scene.editor.roomColors
        Button {
            id: swatch
            required property color modelData
            required property int index
            objectName: "spaceRoomColor" + index
            Layout.preferredWidth: 24
            Layout.preferredHeight: 26
            implicitWidth: 24
            implicitHeight: 26
            Accessible.name: qsTr("Room color %1").arg(modelData.toString())
            background: Rectangle {
                color: swatch.modelData
                radius: Theme.radiusSmall
                border.width: swatch.activeFocus || root.scene.editor.roomColor === swatch.modelData ? 3 : 1
                border.color: swatch.activeFocus ? Theme.focusRing : root.scene.editor.roomColor === swatch.modelData ? Theme.textStrong : Theme.divider
            }
            onClicked: root.scene.editor.roomColor = modelData
        }
    }
    DiscordButton {
        id: customButton
        objectName: "spaceCustomRoomColor"
        text: "+"
        compact: true
        variant: "neutral"
        Layout.preferredWidth: 28
        Layout.preferredHeight: 26
        leftPadding: 0
        rightPadding: 0
        textColor: root.customSelected && (root.scene.editor.roomColor.r * 0.299 + root.scene.editor.roomColor.g * 0.587 + root.scene.editor.roomColor.b * 0.114) > 0.65 ? Theme.bgPrimary : Theme.textStrong
        background: Rectangle {
            color: root.customSelected ? root.scene.editor.roomColor : Theme.neutral
            radius: Theme.radiusSmall
            border.width: root.customSelected ? 3 : customButton.activeFocus ? 2 : 1
            border.color: root.customSelected ? Theme.textStrong : customButton.activeFocus ? Theme.focusRing : Theme.divider
        }
        ToolTip.visible: hovered
        ToolTip.text: qsTr("Custom room color and opacity")
        Accessible.name: ToolTip.text
        onClicked: {
            const current = root.scene.editor.roomColor
            picker.hue = Math.max(0, current.hsvHue)
            picker.saturation = current.hsvSaturation
            picker.brightness = current.hsvValue
            opacitySlider.value = root.scene.editor.roomFillOpacity
            picker.room = root.scene.editor.selectedRoom
            picker.tool = root.scene.editor.tool
            picker.open()
        }
    }
    Item { Layout.fillWidth: true }
    Component.onDestruction: if (root.scene) root.scene.editor.clearRoomAppearancePreview()

    Item {
        implicitWidth: 0
        implicitHeight: 0
        Popup {
            id: picker
            objectName: "spaceRoomColorDialog"
            enter: SurfaceEnterTransition {}
            exit: SurfaceExitTransition {}
            parent: Overlay.overlay
            width: Math.min(330, parent ? parent.width - Theme.space16 : 330)
            padding: Theme.space16
            modal: false
            focus: true
            closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
            x: Math.max(Theme.space8, Math.min(parent.width - width - Theme.space8, customButton.mapToItem(parent, 0, 0).x - width - Theme.space8))
            y: Math.max(Theme.space8, Math.min(parent.height - height - Theme.space8, customButton.mapToItem(parent, 0, customButton.height).y))
            background: Rectangle {
                color: Theme.bgFloating
                radius: Theme.radiusSurface
                border.width: Theme.popupOutlineWidth
                border.color: Theme.popupBorder
            }
            property real hue: 0
            property real saturation: 0
            property real brightness: 1
            property int room: 0
            property int tool: App.SpaceEditSession.Teleport
            readonly property color pickedColor: Theme.hsvColor(hue, saturation, brightness)
            readonly property bool acceptEnabled: (!root.scene.live || (root.scene.editor.editing && root.scene.editor.canManageRooms))
                && !root.scene.editor.busy && root.scene.editor.selectedRoom === room && root.scene.editor.tool === tool
            function preview() {
                if (opened && acceptEnabled) root.scene.editor.previewRoomAppearance(pickedColor, Math.round(opacitySlider.value))
            }
            function accept() {
                if (!acceptEnabled) return
                root.scene.editor.setRoomAppearance(pickedColor, Math.round(opacitySlider.value))
                close()
            }
            function reject() { close() }
            onPickedColorChanged: preview()
            onOpened: preview()
            onClosed: root.scene.editor.clearRoomAppearancePreview()
            Connections {
                target: root.scene.editor
                function onChanged() {
                    if (picker.opened && !picker.acceptEnabled) picker.close()
                }
            }
            contentItem: ColumnLayout {
                spacing: Theme.space12
                Label { text: qsTr("Room color"); color: Theme.textStrong; font.pixelSize: Theme.fontMd }
                RowLayout {
                    spacing: Theme.space16
                    Item {
                        id: triangle
                        objectName: "spaceRoomColorTriangle"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 210
                        activeFocusOnTab: true
                        Accessible.role: Accessible.Slider
                        Accessible.name: qsTr("Color saturation and brightness")
                        function choose(x: real, y: real) {
                            const t = Math.max(0, Math.min(1, y / height))
                            const huePart = 1 - t
                            const left = width * (1 - t) / 2
                            const whitePart = t * (1 - Math.max(0, Math.min(1, (x - left) / Math.max(1, width * t))))
                            picker.brightness = huePart + whitePart
                            picker.saturation = picker.brightness > 0 ? huePart / picker.brightness : 0
                        }
                        Keys.onLeftPressed: picker.saturation = Math.max(0, picker.saturation - 0.01)
                        Keys.onRightPressed: picker.saturation = Math.min(1, picker.saturation + 0.01)
                        Keys.onDownPressed: picker.brightness = Math.max(0, picker.brightness - 0.01)
                        Keys.onUpPressed: picker.brightness = Math.min(1, picker.brightness + 0.01)
                        Canvas {
                            id: trianglePaint
                            anchors.fill: parent
                            property real hue: picker.hue
                            onHueChanged: requestPaint()
                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.clearRect(0, 0, width, height)
                                const c = Theme.hsvColor(hue, 1, 1)
                                for (let y = 0; y < height; ++y) {
                                    const t = y / height
                                    const h = 1 - t
                                    const left = width * h / 2
                                    const gradient = ctx.createLinearGradient(left, 0, width - left, 0)
                                    gradient.addColorStop(0, Theme.rgbaColor(c.r * h + t, c.g * h + t, c.b * h + t, 1))
                                    gradient.addColorStop(1, Theme.rgbaColor(c.r * h, c.g * h, c.b * h, 1))
                                    ctx.fillStyle = gradient
                                    ctx.fillRect(left, y, Math.max(1, width * t), 1)
                                }
                            }
                        }
                        Rectangle {
                            readonly property real huePart: picker.saturation * picker.brightness
                            readonly property real whitePart: picker.brightness * (1 - picker.saturation)
                            x: triangle.width * ((1 - huePart) - whitePart + huePart / 2) - width / 2
                            y: triangle.height * (1 - huePart) - height / 2
                            width: 12; height: 12; radius: 6
                            color: picker.pickedColor
                            border.width: 2
                            border.color: triangle.activeFocus ? Theme.focusRing : Theme.textStrong
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse => { triangle.forceActiveFocus(); triangle.choose(mouse.x, mouse.y) }
                            onPositionChanged: mouse => { if (pressed) triangle.choose(mouse.x, mouse.y) }
                        }
                    }
                    DiscordSlider {
                        id: hueSlider
                        objectName: "spaceRoomColorHue"
                        Accessible.name: qsTr("Hue")
                        orientation: Qt.Vertical
                        Layout.preferredHeight: 210
                        Layout.preferredWidth: 24
                        from: 0; to: 1; stepSize: 0.001
                        value: picker.hue
                        onMoved: picker.hue = value
                        background: Rectangle {
                            x: hueSlider.leftPadding + (hueSlider.availableWidth - width) / 2
                            y: hueSlider.topPadding
                            width: 12; height: hueSlider.availableHeight
                            radius: Theme.radiusSmall
                            gradient: Gradient {
                                GradientStop { position: 0; color: Theme.hsvColor(1, 1, 1) }
                                GradientStop { position: 0.167; color: Theme.hsvColor(0.833, 1, 1) }
                                GradientStop { position: 0.333; color: Theme.hsvColor(0.667, 1, 1) }
                                GradientStop { position: 0.5; color: Theme.hsvColor(0.5, 1, 1) }
                                GradientStop { position: 0.667; color: Theme.hsvColor(0.333, 1, 1) }
                                GradientStop { position: 0.833; color: Theme.hsvColor(0.167, 1, 1) }
                                GradientStop { position: 1; color: Theme.hsvColor(0, 1, 1) }
                            }
                        }
                        handle: Rectangle {
                            x: hueSlider.leftPadding + (hueSlider.availableWidth - width) / 2
                            y: hueSlider.topPadding + hueSlider.visualPosition * (hueSlider.availableHeight - height)
                            width: 22; height: 8; radius: 3
                            color: Theme.hsvColor(picker.hue, 1, 1)
                            border.width: 2
                            border.color: hueSlider.activeFocus ? Theme.focusRing : Theme.textStrong
                        }
                    }
                }
                RowLayout {
                    Label { text: qsTr("Fill opacity"); color: Theme.textNormal; font.pixelSize: Theme.fontBody }
                    DiscordSlider {
                        id: opacitySlider
                        objectName: "spaceRoomFillOpacity"
                        Accessible.name: qsTr("Room fill opacity")
                        Layout.fillWidth: true
                        from: 0; to: 100; stepSize: 1
                        onValueChanged: picker.preview()
                    }
                    Label { text: Math.round(opacitySlider.value) + "%"; color: Theme.textNormal; font.pixelSize: Theme.fontCaption; textFormat: Text.PlainText }
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Theme.space32
                    color: Theme.bgSecondary
                    radius: Theme.radiusSmall
                    Rectangle {
                        anchors.fill: parent
                        radius: parent.radius
                        color: picker.pickedColor
                        opacity: opacitySlider.value / 100
                    }
                    Label {
                        textFormat: Text.PlainText
                        anchors.centerIn: parent
                        text: picker.pickedColor.toString().toUpperCase()
                        color: Theme.textStrong
                        font.pixelSize: Theme.fontCaption
                        style: Text.Outline
                        styleColor: Theme.bgPrimary
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    DiscordButton { text: qsTr("Apply"); compact: true; variant: "primary"; enabled: picker.acceptEnabled; onClicked: picker.accept() }
                    DiscordButton { text: qsTr("Cancel"); compact: true; variant: "neutral"; onClicked: picker.reject() }
                }
            }
        }
    }
}
