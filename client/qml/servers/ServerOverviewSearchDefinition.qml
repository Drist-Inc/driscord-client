pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Directory directory
    readonly property bool editable: definition.directory.canEditSelectedServer
    sectionId: "overview"
    translationContext: "ServerOverviewPanel"
    titleSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "Overview")
    readonly property alias avatar: avatarEntry
    readonly property alias name: nameEntry
    readonly property alias username: usernameEntry
    readonly property alias description: descriptionEntry
    readonly property alias systemChannel: systemChannelEntry
    readonly property alias afkTimeout: afkTimeoutEntry

    App.SettingsSearchEntry {
        id: avatarEntry
        key: "server.overview.avatar"
        translationContext: "ServerOverviewPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "Change avatar")
        hintSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "JPEG, PNG or WebP. The image is cropped to a square.")
        included: definition.editable
    }

    App.SettingsSearchEntry {
        id: nameEntry
        key: "server.overview.name"
        translationContext: "ServerOverviewPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "Server name")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }

    App.SettingsSearchEntry {
        id: usernameEntry
        key: "server.overview.username"
        translationContext: "ServerOverviewPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "Server username")
        hintSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "With a username anyone can find and join this server. Clear it to make the server private; existing members stay. Use 3–32 letters a–z, digits or underscores.")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }

    App.SettingsSearchEntry {
        id: descriptionEntry
        key: "server.overview.description"
        translationContext: "ServerOverviewPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "Description")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }

    App.SettingsSearchEntry {
        id: systemChannelEntry
        key: "server.overview.system-channel"
        translationContext: "ServerOverviewPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "System messages channel")
        hintSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "Where Driscord says that members joined, left or were kicked.")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }

    App.SettingsSearchEntry {
        id: afkTimeoutEntry
        key: "server.overview.afk-timeout"
        translationContext: "ServerOverviewPanel"
        titleSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "AFK timeout (minutes)")
        hintSource: QT_TRANSLATE_NOOP("ServerOverviewPanel", "Disconnect participants after 1 to 4320 minutes of silence. Time spent muted counts too.")
        availability: definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
    }
}
