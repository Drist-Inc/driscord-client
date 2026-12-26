import QtQuick
import QtQuick.Controls.Basic
import driscord

Item {
    id: root
    required property SettingsSearchSession session
    property bool compact: false
    readonly property bool showBack: root.session.model.query.trim().length > 0
        && root.session.mode !== SettingsSearchSession.Results
    // A short window can still be wide. Keep a useful input alongside its
    // permanent caption there; narrow layouts keep the caption above it.
    readonly property bool inlineLayout: root.compact && root.width >= caption.implicitWidth
        + Theme.space8 + Theme.dp(240) + (root.showBack ? compactBack.width + Theme.space8 : 0)
    readonly property real captionHeight: caption.implicitHeight
    implicitHeight: root.inlineLayout ? input.height : root.captionHeight + Theme.space8 + input.height
        + (desktopBack.visible ? Theme.space8 + desktopBack.height : 0)

    function focusQuery() { input.forceActiveFocus(Qt.ShortcutFocusReason); }

    Text {
        id: caption
        objectName: "settingsSearchCaption"
        text: qsTr("Search settings")
        textFormat: Text.PlainText
        color: Theme.textNormal
        font.pixelSize: Theme.fontMd
        width: root.inlineLayout ? implicitWidth : root.width
        y: ((root.inlineLayout ? input.height : root.captionHeight) - height) / 2
        Accessible.ignored: true
    }
    DiscordTextField {
        id: input
        objectName: "settingsSearchInput"
        x: root.inlineLayout ? caption.width + Theme.space8 : 0
        y: root.inlineLayout ? 0 : root.captionHeight + Theme.space8
        width: root.width - x - (compactBack.visible ? compactBack.width + Theme.space8 : 0)
        text: root.session.model.query
        placeholderText: qsTr("Search by name or description")
        Accessible.name: qsTr("Search settings")
        onTextEdited: {
            if (text.length === 0)
                root.session.clear();
            else
                root.session.model.query = text;
        }
        Keys.priority: Keys.AfterItem
        Keys.onDownPressed: root.session.moveSelection(1)
        Keys.onUpPressed: root.session.moveSelection(-1)
        Keys.onReturnPressed: root.session.activate(root.session.selectedKey)
        Keys.onEnterPressed: root.session.activate(root.session.selectedKey)
        Keys.onEscapePressed: event => { event.accepted = root.session.handleEscape(); }
    }
    IconButton {
        id: compactBack
        objectName: root.compact ? "settingsSearchBack" : ""
        visible: root.compact && root.showBack
        x: root.width - width
        y: input.y + (input.height - height) / 2
        icon.source: "qrc:/icons/arrow-left.svg"
        focusPolicy: Qt.StrongFocus
        hoverEnabled: true
        ToolTip.visible: hovered && visible
        ToolTip.text: qsTr("Back to results")
        Accessible.name: ToolTip.text
        onClicked: root.session.backToResults()
        Rectangle {
            objectName: "settingsSearchBackFocus"
            anchors.fill: parent
            color: "transparent"
            radius: Theme.radiusControl
            border.width: compactBack.visualFocus ? 1 : 0
            border.color: Theme.focusRing
        }
    }
    DiscordButton {
        id: desktopBack
        objectName: root.compact ? "" : "settingsSearchBack"
        text: qsTr("Back to results")
        variant: "neutral"
        compact: true
        visible: !root.compact && root.showBack
        y: input.y + input.height + Theme.space8
        width: root.width
        onClicked: root.session.backToResults()
    }
}
