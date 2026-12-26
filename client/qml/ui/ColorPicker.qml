pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord

Item {
    id: root

    property alias color: hexField.text
    readonly property alias focusItem: hexField
    property bool editable: true
    property bool mobile: Platform.isMobile
    property Item paletteKeepVisibleItem: null
    // The draft stays untouched until the custom picker is accepted.
    readonly property string customPreview: palette.opened && palette.customView ? customPanel.selectedHex : ""
    property string fieldObjectName: "colorPickerHexField"
    property color defaultColor: Theme.textNormal
    property string defaultColorLabel: qsTr("Default colour")
    property string swatchAccessibleName: qsTr("Choose role colour")
    property string fieldAccessibleName: qsTr("Role colour in hexadecimal")
    property string resetAccessibleDescription: qsTr("Use the default name colour")
    readonly property bool valid: root.color.trim() === "" || /^#[0-9a-fA-F]{6}$/.test(root.color.trim())
    readonly property color previewColor: root.valid && root.color.trim() !== "" ? root.color.trim() : root.defaultColor
    readonly property real minimumRowWidth: Theme.controlHeight * 3 + resetButton.implicitWidth + 2 * Theme.space8
    readonly property Flickable scrollAncestor: {
        for (let ancestor = root.parent; ancestor; ancestor = ancestor.parent) {
            const candidate = ancestor as Flickable;
            if (candidate)
                return candidate;
        }
        return null;
    }
    signal colorEdited(string value)

    implicitWidth: controls.implicitWidth
    implicitHeight: controls.implicitHeight
    Layout.minimumWidth: 0
    onEditableChanged: if (!root.editable)
        root.closePickers()
    onEnabledChanged: if (!root.enabled)
        root.closePickers()
    onVisibleChanged: if (!root.visible)
        root.closePickers()

    Connections {
        target: root.scrollAncestor
        function onContentXChanged() {
            if (palette.opened)
                root.positionPalette()
        }
        function onContentYChanged() {
            if (palette.opened)
                root.positionPalette()
        }
    }

    Connections {
        target: palette.parent
        function onWidthChanged() {
            if (palette.opened)
                root.positionPalette()
        }
        function onHeightChanged() {
            if (palette.opened)
                root.positionPalette()
        }
    }

    GridLayout {
        id: controls
        anchors.fill: parent
        columns: root.width >= root.minimumRowWidth ? 3 : 2
        columnSpacing: Theme.space8
        rowSpacing: Theme.space8

        ToolButton {
            id: swatchButton
            objectName: "colorPickerSwatchButton"
            enabled: root.editable
            focusPolicy: Qt.StrongFocus
            hoverEnabled: true
            Layout.preferredWidth: Theme.controlHeight
            Layout.preferredHeight: Theme.controlHeight
            padding: Theme.space8
            Accessible.name: root.swatchAccessibleName
            Accessible.description: root.color.trim() || root.defaultColorLabel
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Choose a colour")
            onClicked: palette.open()
            Keys.onReturnPressed: palette.open()
            Keys.onEnterPressed: palette.open()
            contentItem: Rectangle {
                radius: Theme.radiusSmall
                color: root.previewColor
            }
            background: Rectangle {
                radius: Theme.radiusControl
                color: swatchButton.down ? Theme.bgSelected : swatchButton.hovered ? Theme.bgHover : Theme.bgTertiary
                border.width: swatchButton.activeFocus ? 2 : 1
                border.color: swatchButton.activeFocus ? Theme.focusRing : Theme.popupBorder
            }
            HoverHandler {
                cursorShape: Qt.PointingHandCursor
            }
        }

        DiscordTextField {
            id: hexField
            objectName: root.fieldObjectName
            enabled: root.editable
            maximumLength: 7
            placeholderText: root.defaultColorLabel
            inputMethodHints: Qt.ImhNoPredictiveText
            Layout.fillWidth: true
            Layout.minimumWidth: Math.min(Theme.controlHeight * 2, Math.max(0, root.width - Theme.controlHeight - Theme.space8))
            Accessible.name: root.fieldAccessibleName
            Accessible.description: qsTr("Enter #RRGGBB or leave empty for the default colour.")
            onTextEdited: root.colorEdited(text)
        }

        DiscordButton {
            id: resetButton
            objectName: "colorPickerDefaultButton"
            text: qsTr("Default")
            variant: "neutral"
            enabled: root.editable && root.color !== ""
            Layout.columnSpan: controls.columns === 2 ? 2 : 1
            Layout.alignment: Qt.AlignLeft
            Accessible.description: root.resetAccessibleDescription
            onClicked: root.chooseColor("")
        }
    }

    Popup {
        id: palette
        objectName: "colorPickerPalette"
        enter: SurfaceEnterTransition {}
        exit: SurfaceExitTransition {}
        property bool customView: false
        property string initialValue: ""
        property real keepVisibleTop: Theme.space8
        readonly property real popupAvailableHeight: parent ? Math.max(1, parent.height - keepVisibleTop - Theme.space8) : implicitHeight
        readonly property real requestedWidth: palette.customView ? Theme.controlHeight * 9 + Theme.space16 * 2 : Theme.controlHeight * 6 + Theme.space8 * 5 + Theme.space16 * 2
        popupType: Popup.Item
        parent: Overlay.overlay
        width: parent ? Math.max(1, Math.min(requestedWidth, parent.width - Theme.space16)) : requestedWidth
        height: Math.min(implicitHeight, popupAvailableHeight)
        padding: Theme.space16
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onAboutToShow: root.positionPalette()
        onWidthChanged: if (visible)
            root.positionPalette()
        onHeightChanged: if (visible)
            root.positionPalette()
        onOpened: {
            const current = root.color.trim().toLowerCase();
            const index = Theme.avatarPalette.findIndex(value => value.toLowerCase() === current);
            root.focusSwatch(Math.max(0, index));
        }
        Connections {
            target: root.paletteKeepVisibleItem
            function onYChanged() { if (palette.opened) root.positionPalette() }
            function onHeightChanged() { if (palette.opened) root.positionPalette() }
        }
        onClosed: palette.customView = false
        background: Rectangle {
            color: Theme.popup
            radius: Theme.radiusSurface
            border.color: Theme.popupBorder
            border.width: Theme.popupOutlineWidth
        }
        contentItem: Flickable {
            id: paletteScroll
            objectName: "colorPickerScrollContent"
            implicitHeight: paletteContent.implicitHeight
            contentWidth: width
            contentHeight: paletteContent.implicitHeight
            interactive: root.mobile || paletteScroll.contentHeight > paletteScroll.height
            boundsBehavior: Flickable.DragAndOvershootBounds
            clip: true
            ScrollBar.vertical: DiscordScrollBar {
                id: paletteBar
                policy: ScrollBar.AsNeeded
                enabled: overflowing
            }

            ColumnLayout {
                id: paletteContent
                width: paletteScroll.width - (paletteBar.reservesSpace ? paletteBar.width + Theme.space8 : 0)
                spacing: 0
                ColumnLayout {
                    visible: !palette.customView
                    Layout.fillWidth: true
                    spacing: Theme.space12
                    Text {
                        text: qsTr("Choose a colour")
                        color: Theme.textStrong
                        font.pixelSize: Theme.fontBody
                    }
                    GridLayout {
                        columns: Math.max(1, Math.min(paletteRepeater.count, Math.floor((paletteContent.width + columnSpacing) / (Theme.controlHeight + columnSpacing))))
                        columnSpacing: Theme.space8
                        rowSpacing: Theme.space8
                        Repeater {
                            id: paletteRepeater
                            model: Theme.avatarPalette
                            delegate: ToolButton {
                                id: presetButton
                                required property int index
                                required property string modelData
                                objectName: "colorPickerPreset_" + presetButton.index
                                readonly property bool selected: root.color.trim().toLowerCase() === presetButton.modelData.toLowerCase()
                                Layout.preferredWidth: Theme.controlHeight
                                Layout.preferredHeight: Theme.controlHeight
                                padding: Theme.space8
                                focusPolicy: Qt.StrongFocus
                                hoverEnabled: true
                                Accessible.name: qsTr("Choose %1").arg(presetButton.modelData.toUpperCase())
                                Accessible.description: presetButton.selected ? qsTr("Selected colour") : ""
                                onClicked: root.chooseColor(presetButton.modelData.toUpperCase())
                                Keys.onReturnPressed: root.chooseColor(presetButton.modelData.toUpperCase())
                                Keys.onEnterPressed: root.chooseColor(presetButton.modelData.toUpperCase())
                                Keys.onLeftPressed: root.focusSwatch(presetButton.index - 1)
                                Keys.onRightPressed: root.focusSwatch(presetButton.index + 1)
                                contentItem: Rectangle {
                                    radius: Theme.radiusSmall
                                    color: presetButton.modelData

                                    Rectangle {
                                        objectName: "colorPickerSelectionIndicator"
                                        anchors.centerIn: parent
                                        width: Theme.space16 + Theme.space4
                                        height: width
                                        radius: width / 2
                                        color: Theme.bgFloating
                                        visible: presetButton.selected

                                        IconBox {
                                            anchors.centerIn: parent
                                            source: "qrc:/icons/check.svg"
                                            size: Theme.space12
                                            color: Theme.textStrong
                                        }
                                    }
                                }
                                background: Rectangle {
                                    radius: Theme.radiusControl
                                    color: presetButton.hovered || presetButton.selected ? Theme.bgSelected : Theme.bgTertiary
                                    border.width: presetButton.activeFocus ? 2 : 0
                                    border.color: Theme.focusRing
                                }
                                HoverHandler {
                                    cursorShape: Qt.PointingHandCursor
                                }
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space8
                        DiscordButton {
                            objectName: "colorPickerCustomButton"
                            text: qsTr("Custom colour")
                            variant: "neutral"
                            Layout.fillWidth: true
                            onClicked: {
                                palette.initialValue = root.color;
                                palette.customView = true;
                                customPanel.begin(root.previewColor);
                            }
                        }
                        DiscordButton {
                            objectName: "colorPickerPaletteDefaultButton"
                            text: qsTr("Default")
                            variant: "neutral"
                            onClicked: root.chooseColor("")
                        }
                    }
                }
                ColorSelectionPanel {
                    id: customPanel
                    objectName: "colorPickerCustomPanel"
                    visible: palette.customView
                    Layout.fillWidth: true
                    // Allow for hue, colour samples and both actions below a pinned preview.
                    readonly property real planeRoom: root.paletteKeepVisibleItem
                        ? palette.popupAvailableHeight - Theme.dp(224)
                        : (palette.popupAvailableHeight - palette.topPadding - palette.bottomPadding) / 2
                    preferredPlaneHeight: Math.min(Theme.controlHeight * 5, Math.max(Theme.controlHeight, planeRoom))
                    onAccepted: value => {
                        if (root.editable && root.enabled && root.visible && root.color === palette.initialValue)
                            root.chooseColor(value);
                        else
                            palette.close();
                    }
                    onCanceled: palette.close()
                }
            }
        }
    }

    function chooseColor(value: string): void {
        if (!root.editable || !root.enabled)
            return;
        root.color = value;
        root.colorEdited(value);
        palette.close();
    }

    function positionPalette(): void {
        if (!palette.parent)
            return;
        const origin = root.mapToItem(palette.parent, 0, 0);
        const below = root.mapToItem(palette.parent, 0, root.height + Theme.space4);
        palette.keepVisibleTop = root.paletteKeepVisibleItem
            ? root.paletteKeepVisibleItem.mapToItem(palette.parent, 0, root.paletteKeepVisibleItem.height).y + Theme.space8
            : Theme.space8;
        palette.x = Math.max(Theme.space8,
            Math.min(origin.x, palette.parent.width - palette.width - Theme.space8));
        palette.y = Math.max(palette.keepVisibleTop,
            Math.min(below.y, palette.parent.height - palette.height - Theme.space8));
    }

    function focusSwatch(index: int): void {
        const count = paletteRepeater.count;
        const item = paletteRepeater.itemAt((index + count) % count);
        if (!item)
            return;
        item.forceActiveFocus(Qt.PopupFocusReason);
        const top = item.mapToItem(paletteScroll.contentItem, 0, 0).y;
        if (top < paletteScroll.contentY)
            paletteScroll.contentY = top;
        else if (top + item.height > paletteScroll.contentY + paletteScroll.height)
            paletteScroll.contentY = top + item.height - paletteScroll.height;
    }

    function closePickers(): void {
        palette.close();
    }
}
