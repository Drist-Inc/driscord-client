pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    sectionId: "notifications"
    translationContext: "MessageNotificationSettings"
    titleSource: QT_TRANSLATE_NOOP("MessageNotificationSettings", "Notifications")
    readonly property alias mode: modeEntry

    App.SettingsSearchEntry {
        id: modeEntry
        key: "server.notifications.mode"
        translationContext: "MessageNotificationSettings"
        titleSource: QT_TRANSLATE_NOOP("MessageNotificationSettings", "Message notifications")
        hintSource: QT_TRANSLATE_NOOP("MessageNotificationSettings", "Choose which messages trigger notifications here.")
    }
}
