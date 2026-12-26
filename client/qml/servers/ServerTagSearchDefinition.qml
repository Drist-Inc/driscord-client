pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Directory directory
    readonly property bool editable: definition.directory.canEditSelectedServer
    sectionId: "serverTag"
    translationContext: "ServerTagPanel"
    titleSource: QT_TRANSLATE_NOOP("ServerTagPanel", "Server tag")
    readonly property alias text: textEntry
    readonly property alias pack: packEntry
    readonly property alias icon: iconEntry
    readonly property alias colour: colourEntry

    App.SettingsSearchEntry {
        id: textEntry
        key: "server.tag.text"
        translationContext: "ServerTagPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerTagPanel", "Server tag")
        hintSource: QT_TRANSLATE_NOOP("ServerTagPanel", "Changing the tag text clears members' selection. They can select it again from account settings. Changing its icon or colour keeps their selection.")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }

    App.SettingsSearchEntry {
        id: packEntry
        key: "server.tag.pack"
        translationContext: "ServerTagPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerTagPanel", "Icon pack")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }

    App.SettingsSearchEntry {
        id: iconEntry
        key: "server.tag.icon"
        translationContext: "ServerTagPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerTagPanel", "Icon")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }

    App.SettingsSearchEntry {
        id: colourEntry
        key: "server.tag.colour"
        translationContext: "ServerTagPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerTagPanel", "Colour")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }
}
