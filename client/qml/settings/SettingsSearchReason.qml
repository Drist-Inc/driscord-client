pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord
import driscord as App

Text {
    required property App.SettingsSearchEntry entry
    objectName: "searchReason-" + entry.key
    text: entry.disabledReason
    textFormat: Text.PlainText
    // Inclusion is inherited from the owning row/group; avoid capturing its shared notifier twice.
    visible: entry.availability === App.SettingsSearchEntry.Disabled && text.length > 0
    color: Theme.textMuted
    font.pixelSize: Theme.fontCaption
    wrapMode: Text.Wrap
    Layout.fillWidth: true
}
