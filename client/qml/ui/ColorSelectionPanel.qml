pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord

ColumnLayout {
    id: root

    property color initialColor: Theme.brand
    property real hue: 0
    property real saturation: 1
    property real brightness: 1
    property color selectedColor: Theme.brand
    property real preferredPlaneHeight: Theme.controlHeight * 5
    readonly property string selectedHex: root.rgbHex(root.selectedColor)
    readonly property bool valid: root.isValidHex(hexField.text.trim())
    signal accepted(string value)
    signal canceled

    spacing: Theme.space8

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.space12

        FocusScope {
            id: plane
            objectName: "colorSelectionPlane"
            activeFocusOnTab: true
            Layout.fillWidth: true
            Layout.preferredHeight: root.preferredPlaneHeight
            Accessible.role: Accessible.Slider
            Accessible.name: qsTr("Saturation and brightness")
            Accessible.description: qsTr("Use left and right to change saturation, up and down to change brightness.")
            Keys.onLeftPressed: root.adjustSelection(-0.01, 0)
            Keys.onRightPressed: root.adjustSelection(0.01, 0)
            Keys.onUpPressed: root.adjustSelection(0, 0.01)
            Keys.onDownPressed: root.adjustSelection(0, -0.01)
            Keys.onReturnPressed: root.applySelection()
            Keys.onEnterPressed: root.applySelection()

            Rectangle {
                anchors.fill: parent
                radius: Theme.radiusControl
                color: Theme.hsvColor(root.hue, 1, 1)
            }
            Rectangle {
                anchors.fill: parent
                radius: Theme.radiusControl
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop {
                        position: 0
                        color: Theme.mask
                    }
                    GradientStop {
                        position: 1
                        color: "transparent"
                    }
                }
            }
            Rectangle {
                anchors.fill: parent
                radius: Theme.radiusControl
                gradient: Gradient {
                    GradientStop {
                        position: 0
                        color: "transparent"
                    }
                    GradientStop {
                        position: 1
                        color: Theme.dropShadow
                    }
                }
            }
            Rectangle {
                anchors.fill: parent
                radius: Theme.radiusControl
                color: "transparent"
                border.width: plane.activeFocus ? 2 : 1
                border.color: plane.activeFocus ? Theme.focusRing : Theme.popupBorder
            }
            Rectangle {
                width: Theme.space16
                height: width
                radius: width / 2
                x: root.saturation * (plane.width - 1) - width / 2
                y: (1 - root.brightness) * (plane.height - 1) - height / 2
                color: "transparent"
                border.width: 2
                border.color: Theme.mask
                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: width / 2
                    color: "transparent"
                    border.width: 1
                    border.color: Theme.dropShadow
                }
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.CrossCursor
                preventStealing: true
                onPressed: mouse => {
                    plane.forceActiveFocus(Qt.MouseFocusReason);
                    root.selectAt(mouse.x, mouse.y);
                }
                onPositionChanged: mouse => {
                    if (pressed)
                        root.selectAt(mouse.x, mouse.y);
                }
            }
        }

        ColumnLayout {
            spacing: Theme.space4
            Layout.fillWidth: true
            Text {
                text: qsTr("Hue")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
            DiscordSlider {
                id: hueSlider
                objectName: "colorSelectionHueSlider"
                from: 0
                to: 1
                stepSize: 1 / 360
                value: root.hue
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.controlHeightCompact
                Accessible.name: qsTr("Hue")
                onMoved: root.setHue(value)
                background: Rectangle {
                    x: hueSlider.leftPadding
                    y: hueSlider.topPadding + hueSlider.availableHeight / 2 - height / 2
                    width: hueSlider.availableWidth
                    height: Theme.space16
                    radius: height / 2
                    border.width: hueSlider.activeFocus ? 2 : 1
                    border.color: hueSlider.activeFocus ? Theme.focusRing : Theme.popupBorder
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop {
                            position: 0
                            color: Theme.hsvColor(0, 1, 1)
                        }
                        GradientStop {
                            position: 1 / 6
                            color: Theme.hsvColor(1 / 6, 1, 1)
                        }
                        GradientStop {
                            position: 2 / 6
                            color: Theme.hsvColor(2 / 6, 1, 1)
                        }
                        GradientStop {
                            position: 3 / 6
                            color: Theme.hsvColor(3 / 6, 1, 1)
                        }
                        GradientStop {
                            position: 4 / 6
                            color: Theme.hsvColor(4 / 6, 1, 1)
                        }
                        GradientStop {
                            position: 5 / 6
                            color: Theme.hsvColor(5 / 6, 1, 1)
                        }
                        GradientStop {
                            position: 1
                            color: Theme.hsvColor(1, 1, 1)
                        }
                    }
                }
            }
        }

        RowLayout {
            spacing: Theme.space12
            Layout.fillWidth: true
            ColumnLayout {
                spacing: Theme.space4
                Text {
                    text: qsTr("Current")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
                Rectangle {
                    objectName: "colorSelectionInitialPreview"
                    Layout.preferredWidth: Theme.controlHeight
                    Layout.preferredHeight: Theme.controlHeight
                    radius: Theme.radiusControl
                    color: root.initialColor
                    border.width: 1
                    border.color: Theme.popupBorder
                }
            }
            ColumnLayout {
                spacing: Theme.space4
                Text {
                    text: qsTr("New")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                }
                Rectangle {
                    objectName: "colorSelectionPreview"
                    Layout.preferredWidth: Theme.controlHeight
                    Layout.preferredHeight: Theme.controlHeight
                    radius: Theme.radiusControl
                    color: root.selectedColor
                    border.width: 1
                    border.color: Theme.popupBorder
                }
            }
            ColumnLayout {
                spacing: Theme.space4
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Text {
                    text: qsTr("Hexadecimal")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
                DiscordTextField {
                    id: hexField
                    objectName: "colorSelectionHexField"
                    maximumLength: 7
                    inputMethodHints: Qt.ImhNoPredictiveText
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Accessible.name: qsTr("Colour in hexadecimal")
                    Accessible.description: qsTr("Enter #RRGGBB.")
                    onTextEdited: {
                        const value = text.trim();
                        if (root.isValidHex(value))
                            root.setColor(Qt.color(value));
                    }
                    onAccepted: root.applySelection()
                }
            }
        }
        Text {
            text: root.valid ? "" : qsTr("Use #RRGGBB.")
            visible: text !== ""
            color: Theme.red
            font.pixelSize: Theme.fontCaption
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? Theme.fontCaption + Theme.space4 : 0
        }
    }

    RowLayout {
        spacing: Theme.space8
        Layout.fillWidth: true
        Item {
            Layout.fillWidth: true
        }
        DiscordButton {
            objectName: "colorSelectionCancelButton"
            text: qsTr("Cancel")
            variant: "neutral"
            onClicked: root.canceled()
        }
        DiscordButton {
            objectName: "colorSelectionApplyButton"
            variant: "primary"
            text: qsTr("Apply")
            enabled: root.valid
            onClicked: root.applySelection()
        }
    }

    function begin(value: color): void {
        root.initialColor = value;
        root.setColor(value);
        hexField.forceActiveFocus(Qt.PopupFocusReason);
        hexField.selectAll();
    }

    function applySelection(): void {
        const value = hexField.text.trim();
        if (!root.isValidHex(value))
            return;
        root.setColor(Qt.color(value));
        root.accepted(value.toUpperCase());
    }

    function isValidHex(value: string): bool {
        return /^#[0-9a-fA-F]{6}$/.test(value);
    }

    function rgbHex(value: color): string {
        return "#" + [value.r, value.g, value.b].map(channel => Math.round(channel * 255).toString(16).padStart(2, "0")).join("").toUpperCase();
    }

    function clamp(value: real): real {
        return Math.max(0, Math.min(1, value));
    }

    function setColor(value: color): void {
        root.selectedColor = value;
        if (value.hsvHue >= 0)
            root.hue = value.hsvHue;
        root.saturation = value.hsvSaturation;
        root.brightness = value.hsvValue;
        hexField.text = root.rgbHex(value);
    }

    function updateFromHsv(): void {
        const value = Theme.hsvColor(root.hue, root.saturation, root.brightness);
        root.selectedColor = value;
        hexField.text = root.rgbHex(value);
    }

    function setHue(value: real): void {
        root.hue = root.clamp(value);
        root.updateFromHsv();
    }

    function selectAt(x: real, y: real): void {
        root.saturation = root.clamp(x / Math.max(1, plane.width - 1));
        root.brightness = 1 - root.clamp(y / Math.max(1, plane.height - 1));
        root.updateFromHsv();
    }

    function adjustSelection(saturationStep: real, brightnessStep: real): void {
        root.saturation = root.clamp(root.saturation + saturationStep);
        root.brightness = root.clamp(root.brightness + brightnessStep);
        root.updateFromHsv();
    }
}
