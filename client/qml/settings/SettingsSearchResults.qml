pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property SettingsSearchSession session
    property string needsTargetPrompt: qsTr("Choose a target")
    readonly property int count: root.session.mode === SettingsSearchSession.Results ? root.session.resultCount : 0
    spacing: Theme.space8

    Text {
        text: qsTr("Results: %1").arg(root.count)
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.pixelSize: Theme.fontCaption
        Layout.fillWidth: true
        Accessible.role: Accessible.StaticText
    }
    Text {
        objectName: "settingsSearchEmpty"
        text: qsTr("No settings found. Try another name or description.")
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.pixelSize: Theme.fontMd
        wrapMode: Text.Wrap
        visible: root.count === 0
        Layout.fillWidth: true
    }
    ListView {
        id: list
        objectName: "settingsSearchResultsList"
        model: root.session.mode === SettingsSearchSession.Results ? root.session.model : null
        Layout.fillWidth: true
        Layout.fillHeight: true
        clip: true
        // The small settings list needs only visible delegates. Avoid pending
        // offscreen incubations while native keystrokes replace its results.
        cacheBuffer: 0
        spacing: Theme.space4
        currentIndex: list.model ? root.session.selectionIndex() : -1
        onCurrentIndexChanged: {
            if (currentIndex >= 0)
                positionViewAtIndex(currentIndex, ListView.Contain);
        }
        ScrollBar.vertical: DiscordScrollBar {}
        Keys.priority: Keys.AfterItem
        Keys.onDownPressed: root.session.moveSelection(1)
        Keys.onUpPressed: root.session.moveSelection(-1)
        Keys.onReturnPressed: root.session.activate(root.session.selectedKey)
        Keys.onEnterPressed: root.session.activate(root.session.selectedKey)
        Keys.onEscapePressed: event => { event.accepted = root.session.handleEscape(); }
        delegate: AbstractButton {
            id: row
            objectName: "settingsSearchResult-" + key
            required property string key
            required property string title
            required property string hint
            required property string path
            required property int availability
            required property string disabledReason
            required property string targetLabel
            width: list.width
            leftPadding: Theme.space12
            rightPadding: Theme.space12
            topPadding: Theme.space12
            bottomPadding: Theme.space12
            hoverEnabled: true
            Accessible.name: title + ". " + path
            Accessible.description: (targetLabel ? targetLabel + ". " : "")
                + (availability === App.SettingsSearchEntry.Disabled ? disabledReason : hint)
            onClicked: root.session.activate(key)
            background: Rectangle {
                color: row.key === root.session.selectedKey ? Theme.bgSelected
                    : row.hovered ? Theme.bgHover : "transparent"
                radius: Theme.radiusControl
                border.width: row.visualFocus ? 1 : 0
                border.color: Theme.focusRing
            }
            contentItem: ColumnLayout {
                spacing: Theme.space4
                Text {
                    text: row.title
                    textFormat: Text.PlainText
                    color: Theme.textStrong
                    font.pixelSize: Theme.fontMd
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Text {
                    text: row.path
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Text {
                    text: row.hint
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    visible: text.length > 0
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Text {
                    objectName: "settingsSearchTarget-" + row.key
                    text: row.targetLabel
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    visible: text.length > 0 && row.availability !== App.SettingsSearchEntry.NeedsTarget
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Text {
                    objectName: "settingsSearchAvailability-" + row.key
                    text: row.availability === App.SettingsSearchEntry.Disabled
                        ? qsTr("Unavailable: %1").arg(row.disabledReason)
                        : root.needsTargetPrompt
                    textFormat: Text.PlainText
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    visible: row.availability !== App.SettingsSearchEntry.Available
                        && (row.availability === App.SettingsSearchEntry.NeedsTarget || row.disabledReason.length > 0)
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
            }
        }
    }
}
