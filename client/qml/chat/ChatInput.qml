pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// A message field: it grows with its text up to `maxLines`, then scrolls.
// Enter submits, Shift+Enter starts a new line.
Flickable {
    id: root

    property alias text: input.text
    property string placeholderText: ""
    property Item mentionAnchor: root
    property App.Messages messages: null
    required property App.AvatarTint avatarTint
    property int maxLines: 8
    property bool cancellable: false
    readonly property bool inputFocused: input.activeFocus
    readonly property int mentionStart: root.messages ? root.messages.mentionStart(input.text.slice(0, input.cursorPosition)) : -1
    readonly property var mentionChoices: root.mentionStart < 0 || !root.messages ? [] : root.messages.mentionUsers.filter(user => user.username.toLowerCase().startsWith(input.text.slice(root.mentionStart + 1, input.cursorPosition).toLowerCase()))
    readonly property bool mentionsActive: input.activeFocus && input.preeditText === "" && root.mentionChoices.length > 0 && !root.mentionsDismissed
    property bool mentionsDismissed: false
    property int mentionIndex: 0
    property var mentionSpans: []
    property string trackedText: ""
    property var mentionHistory: []
    property int mentionHistoryIndex: -1
    property int replayDirection: 0
    property bool replayTextChanged: false
    property bool settingSerializedText: false
    readonly property string serializedText: root.serializeMentions(input.text, root.mentionSpans)

    onMentionChoicesChanged: {
        root.mentionIndex = 0;
        root.mentionsDismissed = false;
    }

    signal submitted
    signal cancelled
    signal upAtEmpty
    signal serializedTextLoaded

    Component.onCompleted: root.rememberMentionState()

    implicitHeight: Math.min(input.implicitHeight, root.maxLines * metrics.lineSpacing + input.topPadding + input.bottomPadding)
    contentWidth: width
    contentHeight: input.implicitHeight
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: DiscordScrollBar {
        thin: true
    }

    TextArea.flickable: TextArea {
        id: input
        objectName: "chatInputArea"
        onTextChanged: {
            root.trackMentionText();
            if (activeFocus && root.messages !== null)
                root.messages.typing(length > 0);
        }
        onPreeditTextChanged: if (activeFocus && root.messages !== null) root.messages.typing(length > 0 || preeditText.length > 0)
        onActiveFocusChanged: if (!activeFocus && root.messages !== null) root.messages.typing(false)
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.Wrap
        color: Theme.textNormal
        selectionColor: Theme.brand
        selectedTextColor: Theme.textOnAccent
        topPadding: 11
        bottomPadding: 11
        leftPadding: 0
        rightPadding: 0
        background: null
        font.pixelSize: Math.round(Theme.fontLg * Theme.chatTextScale)
        Accessible.name: root.placeholderText
        Keys.onShortcutOverride: event => {
            if (root.isPaste(event))
                event.accepted = true;
        }
        Keys.onPressed: event => {
            if (event.matches(StandardKey.Undo)) {
                root.undoText();
                event.accepted = true;
                return;
            }
            if (event.matches(StandardKey.Redo)) {
                root.redoText();
                event.accepted = true;
                return;
            }
            if (root.mentionsActive && event.modifiers === Qt.NoModifier) {
                if (event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
                    root.mentionIndex = (root.mentionIndex + (event.key === Qt.Key_Up ? -1 : 1) + root.mentionChoices.length) % root.mentionChoices.length;
                    event.accepted = true;
                    return;
                }
                if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Tab) {
                    root.chooseMention(root.mentionIndex);
                    event.accepted = true;
                    return;
                }
                if (event.key === Qt.Key_Escape) {
                    root.mentionsDismissed = true;
                    event.accepted = true;
                    return;
                }
            }
            if (root.isPaste(event)) {
                if (root.messages !== null && root.messages.attachClipboard()) {
                    event.accepted = true;
                } else if (!event.matches(StandardKey.Paste)) {
                    input.paste();
                    event.accepted = true;
                }
                return;
            }
            if (event.key === Qt.Key_Escape && root.cancellable) {
                event.accepted = true;
                root.cancelled();
                return;
            }
            if (event.key === Qt.Key_Up && event.modifiers === Qt.NoModifier && input.length === 0 && input.preeditText === "") {
                event.accepted = true;
                root.upAtEmpty();
                return;
            }
            const enter = event.key === Qt.Key_Return || event.key === Qt.Key_Enter;
            if (!enter || (event.modifiers & Qt.ShiftModifier))
                return;
            event.accepted = true;
            root.submitted();
        }

        // The control's own placeholder is rich text, and this one names a
        // channel or a user.
        Text {
            objectName: "chatInputPlaceholder"
            visible: input.length === 0 && input.preeditText === ""
            x: input.leftPadding
            y: input.topPadding
            width: input.width - input.leftPadding - input.rightPadding
            text: root.placeholderText
            textFormat: Text.PlainText
            color: Theme.textMuted
            elide: Text.ElideRight
            font: input.font
        }
    }

    FontMetrics {
        id: metrics
        font: input.font
    }

    Popup {
        id: mentions
        objectName: "mentionPopup"
        parent: root.mentionAnchor
        x: Math.round((parent.width - width) / 2)
        enter: SurfaceEnterTransition {}
        exit: SurfaceExitTransition {}
        y: -height - Theme.space8
        width: parent === root ? root.width : Math.min(parent.width, Theme.dp(440))
        padding: Theme.space4
        height: Math.min(mentionList.contentHeight + 2 * padding, Theme.dp(320))
        visible: root.mentionsActive
        closePolicy: Popup.NoAutoClose
        background: Rectangle {
            color: Theme.bgSecondary
            radius: Theme.radiusControl
        }
        contentItem: ListView {
            id: mentionList
            objectName: "mentionList"
            model: root.mentionChoices
            clip: true
            reuseItems: true
            currentIndex: root.mentionIndex
            boundsBehavior: Flickable.StopAtBounds
            onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)
            onCountChanged: positionViewAtIndex(currentIndex, ListView.Contain)
            ScrollBar.vertical: DiscordScrollBar { thin: true }
            delegate: ItemDelegate {
                id: choice
                required property var modelData
                required property int index
                objectName: "mentionChoice" + index
                width: mentions.availableWidth
                height: Math.max(Theme.touchTarget, Theme.dp(52), contentItem.implicitHeight + Theme.space8)
                horizontalPadding: Theme.space12
                verticalPadding: 0
                highlighted: root.mentionIndex === index
                Accessible.name: modelData.displayName + ", @" + modelData.username
                contentItem: RowLayout {
                    spacing: Theme.space12
                    AvatarBox {
                        objectName: "mentionAvatar"
                        avatarTint: root.avatarTint
                        displayName: choice.modelData.displayName || choice.modelData.username
                        avatarUrl: choice.modelData.avatarUrl ?? ""
                        size: Theme.dp(36)
                        Layout.preferredWidth: size
                        Layout.preferredHeight: size
                        Layout.alignment: Qt.AlignVCenter
                    }
                    ColumnLayout {
                        objectName: "mentionNames"
                        Layout.alignment: Qt.AlignVCenter
                        spacing: Theme.space2
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Text {
                            text: choice.modelData.displayName || choice.modelData.username
                            textFormat: Text.PlainText
                            color: Theme.textStrong
                            elide: Text.ElideRight
                            font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
                            Layout.fillWidth: true
                        }
                        Text {
                            text: "@" + choice.modelData.username
                            textFormat: Text.PlainText
                            color: Theme.textMuted
                            elide: Text.ElideRight
                            font.pixelSize: Theme.fontCaption
                            Layout.fillWidth: true
                        }
                    }
                }
                background: Rectangle {
                    color: choice.highlighted ? Theme.bgHover : "transparent"
                    radius: Theme.radiusSmall
                }
                onClicked: root.chooseMention(index)
            }
        }
    }

    function chooseMention(index: int) {
        if (index < 0 || index >= root.mentionChoices.length)
            return;
        const start = root.mentionStart;
        const choice = root.mentionChoices[index];
        const wire = choice.insertion ?? "@" + choice.username;
        const roleMention = /^<@&[0-9]+>$/.test(wire);
        const display = roleMention ? "@" + choice.username : wire;
        const insertion = display + " ";
        input.remove(start, input.cursorPosition);
        input.insert(start, insertion);
        if (roleMention) {
            root.mentionSpans = root.mentionSpans.concat([{start, end: start + display.length, wire, display}])
                .sort((left, right) => left.start - right.start);
            root.rememberMentionState();
        }
        input.cursorPosition = start + insertion.length;
        input.forceActiveFocus();
        root.mentionsDismissed = true;
    }

    function copyMentionSpans(spans) {
        return spans.map(span => ({start: span.start, end: span.end, wire: span.wire, display: span.display}));
    }

    function serializeMentions(value: string, spans): string {
        let result = "";
        let position = 0;
        for (const span of spans) {
            if (span.start < position || value.slice(span.start, span.end) !== span.display)
                continue;
            result += value.slice(position, span.start) + span.wire;
            position = span.end;
        }
        return result + value.slice(position);
    }

    function trackMentionText() {
        const previous = root.trackedText;
        const value = input.text;
        let start = 0;
        while (start < previous.length && start < value.length && previous[start] === value[start])
            ++start;
        let oldEnd = previous.length;
        let newEnd = value.length;
        while (oldEnd > start && newEnd > start && previous[oldEnd - 1] === value[newEnd - 1]) {
            --oldEnd;
            --newEnd;
        }
        const shift = newEnd - oldEnd;
        const spans = [];
        for (const span of root.mentionSpans) {
            if (oldEnd <= span.start)
                spans.push({start: span.start + shift, end: span.end + shift, wire: span.wire, display: span.display});
            else if (start >= span.end)
                spans.push(span);
        }
        root.trackedText = value;
        root.mentionSpans = spans;
        if (root.settingSerializedText)
            return;
        if (root.replayDirection !== 0) {
            root.replayTextChanged = true;
            root.restoreMentionState(root.replayDirection);
        } else {
            root.rememberMentionState();
        }
    }

    function rememberMentionState() {
        const history = root.mentionHistory.slice(0, root.mentionHistoryIndex + 1);
        const state = {text: input.text, spans: root.copyMentionSpans(root.mentionSpans)};
        if (history.length > 0 && history[history.length - 1].text === state.text)
            history[history.length - 1] = state;
        else
            history.push(state);
        root.mentionHistory = history;
        root.mentionHistoryIndex = history.length - 1;
    }

    function restoreMentionState(direction: int) {
        for (let index = root.mentionHistoryIndex + direction; index >= 0 && index < root.mentionHistory.length; index += direction) {
            const state = root.mentionHistory[index];
            if (state.text === input.text) {
                root.mentionHistoryIndex = index;
                root.mentionSpans = root.copyMentionSpans(state.spans);
                return;
            }
        }
    }

    function undoText() {
        if (!input.canUndo)
            return;
        root.replayDirection = -1;
        root.replayTextChanged = false;
        input.undo();
        if (!root.replayTextChanged)
            root.restoreMentionState(-1);
        root.replayDirection = 0;
    }

    function redoText() {
        if (!input.canRedo)
            return;
        root.replayDirection = 1;
        root.replayTextChanged = false;
        input.redo();
        if (!root.replayTextChanged)
            root.restoreMentionState(1);
        root.replayDirection = 0;
    }

    function setSerializedText(value: string) {
        const choices = root.messages ? root.messages.mentionUsers : [];
        const spans = [];
        const pattern = /<@&[0-9]+>/g;
        let display = "";
        let position = 0;
        let match;
        while ((match = pattern.exec(value)) !== null) {
            display += value.slice(position, match.index);
            const choice = choices.find(item => item.insertion === match[0]);
            if (choice) {
                const label = "@" + choice.username;
                const start = display.length;
                display += label;
                spans.push({start, end: display.length, wire: match[0], display: label});
            } else {
                display += match[0];
            }
            position = match.index + match[0].length;
        }
        display += value.slice(position);
        root.settingSerializedText = true;
        input.text = display;
        root.trackedText = display;
        root.mentionSpans = spans;
        root.mentionHistory = [{text: display, spans: root.copyMentionSpans(spans)}];
        root.mentionHistoryIndex = 0;
        root.settingSerializedText = false;
        root.serializedTextLoaded();
    }

    function isPaste(event): bool {
        // Windows can report the layout character instead of V for the physical V key.
        return event.matches(StandardKey.Paste)
            || (Qt.platform.os === "windows" && event.modifiers === Qt.ControlModifier && event.nativeScanCode === 0x2f);
    }

    function focusInput() {
        input.forceActiveFocus();
        input.cursorPosition = input.length;
    }

    // Typed in at the cursor, in place of a selection.
    function insertText(text: string) {
        input.remove(input.selectionStart, input.selectionEnd);
        input.insert(input.cursorPosition, text);
        input.forceActiveFocus();
    }
}
