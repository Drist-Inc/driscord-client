pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Directory directory
    readonly property bool canViewInvites: definition.directory.canViewSelectedInvites
    sectionId: "invites"
    translationContext: "ServerSettingsDialog"
    titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Invites")
    readonly property alias invites: invitesEntry

    App.SettingsSearchEntry {
        id: invitesEntry
        key: "server.invites"
        translationContext: "ServerSettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Invites")
        included: definition.canViewInvites
    }
}
