pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Directory directory
    sectionId: "members"
    translationContext: "ServerSettingsDialog"
    titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Members")
    readonly property alias members: membersEntry

    App.SettingsSearchEntry {
        id: membersEntry
        key: "server.members"
        translationContext: "ServerSettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Members")
    }
}
