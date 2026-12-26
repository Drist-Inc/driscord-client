pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property bool editable
    required property bool deleting
    readonly property bool nameEditable: definition.editable && !definition.deleting
    sectionId: "general"
    translationContext: "ChannelSettingsDialog"
    titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "General")
    readonly property alias name: nameEntry
    App.SettingsSearchEntry {
        id: nameEntry
        key: "channel.general.name"
        translationContext: "ChannelSettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Channel name")
        availability: definition.nameEditable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: definition.deleting
            ? qsTranslate("ChannelSettingsDialog", QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Wait for channel deletion to finish."))
            : ""
    }
}
