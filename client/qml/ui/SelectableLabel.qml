pragma ComponentBehavior: Bound
import QtQuick
import driscord

Item {
    id: root

    property alias text: label.text
    property alias textFormat: label.textFormat
    property alias font: label.font
    property alias color: label.baseColor
    property alias decoration: label.decoration
    property alias compactDecoration: label.compactDecoration
    property alias surfaceColor: label.surfaceColor
    property alias elide: label.elide
    property alias wrapMode: label.wrapMode
    property alias horizontalAlignment: label.horizontalAlignment
    property alias verticalAlignment: label.verticalAlignment
    property string selectionKey: text
    property bool selectionEnabled: true
    property bool activeFocusOnPress: true
    property bool activateImmediately: true
    property bool selectionActive: false
    readonly property TextInput selectionItem: selectionLoader.item as TextInput
    readonly property string selectedText: root.selectionItem ? root.selectionItem.selectedText : ""
    readonly property bool hasSelection: selectedText.length > 0
    readonly property int selectionStart: root.selectionItem ? root.selectionItem.selectionStart : 0
    readonly property int selectionEnd: root.selectionItem ? root.selectionItem.selectionEnd : 0
    property int textRevision: 0

    signal activated()
    signal pressAndHold(real x, real y)
    signal contextMenuRequested(real x, real y)
    signal selectionActivated()
    signal selectionStarted()

    implicitWidth: label.implicitWidth
    implicitHeight: label.implicitHeight
    baselineOffset: label.baselineOffset
    onSelectionKeyChanged: root.deselect()
    onSelectionEnabledChanged: {
        if (!root.selectionEnabled)
            root.deselect()
    }
    onHasSelectionChanged: {
        if (root.hasSelection)
            root.selectionStarted()
    }

    function ensureSelectionInput(): TextInput {
        if (!root.selectionEnabled)
            return null
        root.selectionActive = true
        return root.selectionItem
    }

    function select(start: int, end: int): void {
        const input = root.ensureSelectionInput()
        if (!input)
            return
        input.forceActiveFocus(Qt.OtherFocusReason)
        input.select(start, end)
    }

    function selectAll(): void {
        const input = root.ensureSelectionInput()
        if (!input)
            return
        input.forceActiveFocus(Qt.OtherFocusReason)
        input.selectAll()
    }

    function copy(): void {
        if (root.selectionItem)
            root.selectionItem.copy()
    }

    function deselect(): void {
        ++root.textRevision
        const input = root.selectionItem
        if (input) {
            input.deselect()
            input.cursorPosition = 0
            input.focus = false
        }
        root.selectionActive = false
    }

    DisplayNameText {
        id: label
        anchors.fill: parent
        visible: !(root.selectionItem?.activeFocus ?? false)
        textFormat: Text.PlainText
        baseColor: Theme.textNormal
        onTextChanged: root.deselect()
    }

    Loader {
        id: selectionLoader
        anchors.fill: parent
        active: root.selectionEnabled && (root.selectionActive || !root.activateImmediately)
        sourceComponent: TextInput {
            id: selection
            anchors.fill: parent
            // Keep the elided display until a press focuses the full, selectable text.
            opacity: activeFocus ? 1 : 0
            text: label.text
            font: label.font
            renderType: label.renderType
            color: label.primaryColor
            horizontalAlignment: label.horizontalAlignment
            verticalAlignment: label.verticalAlignment
            readOnly: true
            enabled: root.selectionEnabled
            activeFocusOnPress: root.activeFocusOnPress
            activeFocusOnTab: false
            selectByMouse: !root.activateImmediately
            cursorVisible: false
            clip: true
            selectionColor: Theme.brand
            selectedTextColor: Theme.textOnAccent
            onTextChanged: cursorPosition = 0
            onActiveFocusChanged: {
                if (!activeFocus) {
                    deselect()
                    root.selectionActive = false
                }
            }

            TapHandler {
                id: deferredTap
                property int pressedRevision: -1
                enabled: !root.activateImmediately
                acceptedButtons: Qt.LeftButton
                gesturePolicy: TapHandler.DragThreshold
                exclusiveSignals: TapHandler.SingleTap | TapHandler.DoubleTap
                onPressedChanged: {
                    if (pressed) {
                        pressedRevision = root.textRevision
                        root.selectionActivated()
                    }
                }
                onLongPressed: root.pressAndHold(deferredTap.point.position.x, deferredTap.point.position.y)
                onSingleTapped: {
                    if (pressedRevision === root.textRevision && root.selectedText.length === 0)
                        root.activated()
                }
            }

            TapHandler {
                enabled: !root.activateImmediately
                acceptedButtons: Qt.RightButton
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onTapped: eventPoint => root.contextMenuRequested(eventPoint.position.x, eventPoint.position.y)
            }
        }
    }

    // Intercept mouse clicks above the lazy TextInput so clicks after selection
    // still clear and activate, and underlying row MouseAreas do not double-fire.
    MouseArea {
        id: pointerSurface
        anchors.fill: parent
        z: 1
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        enabled: root.activateImmediately || !root.selectionEnabled
        onPressed: mouse => mouse.accepted = true

        DragHandler {
            id: selectionDrag
            enabled: root.activateImmediately && root.selectionEnabled
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            acceptedButtons: Qt.LeftButton
            target: null
            yAxis.enabled: false
            onActiveChanged: {
                if (active) {
                    const input = root.ensureSelectionInput()
                    if (input) {
                        input.forceActiveFocus(Qt.MouseFocusReason)
                        input.cursorPosition = input.positionAt(centroid.pressPosition.x)
                        selectionDrag.extendSelection()
                    }
                }
            }
            onCentroidChanged: {
                if (active)
                    selectionDrag.extendSelection()
            }

            function extendSelection(): void {
                const input = root.selectionItem
                if (input)
                    input.moveCursorSelection(input.positionAt(centroid.position.x))
            }
        }

        TapHandler {
            id: tap
            property int pressedRevision: -1
            acceptedButtons: Qt.LeftButton
            gesturePolicy: TapHandler.DragThreshold
            exclusiveSignals: TapHandler.NotExclusive
            onPressedChanged: {
                if (pressed) {
                    if (root.activateImmediately && root.selectionItem) {
                        root.selectionItem.deselect()
                        root.selectionItem.focus = false
                        root.selectionActive = false
                    }
                    pressedRevision = root.textRevision
                    root.selectionActivated()
                }
            }
            onLongPressed: root.pressAndHold(tap.point.position.x, tap.point.position.y)
            onTapped: {
                if (pressedRevision === root.textRevision && root.selectedText.length === 0)
                    root.activated()
            }
        }

        TapHandler {
            acceptedButtons: Qt.RightButton
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onTapped: eventPoint => root.contextMenuRequested(eventPoint.position.x, eventPoint.position.y)
        }
    }
}
