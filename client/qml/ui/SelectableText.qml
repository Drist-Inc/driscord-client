import QtQuick
import driscord

// Keep the source markup stable: TextEdit.text serializes its rich document
// back to HTML after selection, while callers own the escaped display source.
FocusScope {
    id: root

    property string text: ""
    property alias textFormat: editor.textFormat
    property alias color: editor.color
    property alias font: editor.font
    property alias wrapMode: editor.wrapMode
    property alias readOnly: editor.readOnly
    property alias activeFocusOnPress: editor.activeFocusOnPress
    property alias selectByMouse: editor.selectByMouse
    property alias selectByKeyboard: editor.selectByKeyboard
    property alias persistentSelection: editor.persistentSelection
    property alias selectionColor: editor.selectionColor
    property alias selectedTextColor: editor.selectedTextColor
    readonly property alias selectedText: editor.selectedText
    readonly property bool hasSelection: selectedText.length > 0
    readonly property alias selectionStart: editor.selectionStart
    readonly property alias selectionEnd: editor.selectionEnd
    readonly property alias contentWidth: editor.contentWidth
    readonly property alias contentHeight: editor.contentHeight
    readonly property alias length: editor.length

    signal linkActivated(string link)
    signal tapped(real x, real y)
    signal pressAndHold(real x, real y)
    signal contextMenuRequested(real x, real y)
    signal selectionActivated()
    signal selectionStarted()

    implicitWidth: editor.implicitWidth
    implicitHeight: editor.implicitHeight
    baselineOffset: editor.baselineOffset
    onTextChanged: editor.deselect()
    onHasSelectionChanged: {
        if (root.hasSelection)
            root.selectionStarted()
    }
    Keys.onEscapePressed: editor.deselect()

    function select(start: int, end: int) { editor.select(start, end); }
    function selectAll() { editor.selectAll(); }
    function deselect() { editor.deselect(); }
    function copy() { editor.copy(); }
    function getText(start: int, end: int): string { return editor.getText(start, end); }
    function getFormattedText(start: int, end: int): string { return editor.getFormattedText(start, end); }
    function positionToRectangle(position: int): rect { return editor.positionToRectangle(position); }
    function positionAt(x: real, y: real): int { return editor.positionAt(x, y); }
    function wordPositionAt(x: real, y: real): int {
        // positionAt returns the nearest caret. A tap on the right half of the
        // last letter must still land before the following space or punctuation.
        const pos = editor.positionAt(x, y);
        if (pos <= 0)
            return 0;
        const caret = editor.positionToRectangle(pos);
        const previous = editor.positionToRectangle(pos - 1);
        const before = previous.y === caret.y && (previous.x < caret.x ? x < caret.x : x > caret.x);
        return before || pos === editor.length ? pos - 1 : pos;
    }
    function selectWord(position: int) {
        editor.cursorPosition = position;
        editor.selectWord();
    }
    function linkAt(x: real, y: real): string { return editor.linkAt(x, y); }

    TextEdit {
        id: editor
        textFormat: TextEdit.PlainText
        anchors.fill: parent
        text: root.text
        focus: true
        readOnly: true
        selectByMouse: !Platform.isMobile
        activeFocusOnTab: false
        color: Theme.textNormal
        selectionColor: Theme.brand
        selectedTextColor: Theme.textOnAccent
        onLinkActivated: link => root.linkActivated(link)
        TapHandler {
            id: tap
            acceptedButtons: Qt.LeftButton
            onPressedChanged: {
                if (pressed)
                    root.selectionActivated()
            }
            onTapped: point => root.tapped(point.position.x, point.position.y)
            onLongPressed: root.pressAndHold(tap.point.position.x, tap.point.position.y)
        }
        TapHandler {
            acceptedButtons: Qt.RightButton
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onTapped: point => root.contextMenuRequested(point.position.x, point.position.y)
        }
    }
}
