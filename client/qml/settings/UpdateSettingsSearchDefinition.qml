pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.UpdateManager updateManager
    required property App.LogExporter logExporter
    readonly property alias logs: logsEntry
    readonly property alias channel: channelEntry
    readonly property alias version: versionEntry
    readonly property alias updates: updatesEntry
    readonly property bool updatesIncluded: !Platform.isWeb && updateManager.state !== App.UpdateState.Disabled
    sectionId: "advanced"
    translationContext: "UpdateSettingsPage"
    titleSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "Advanced")

    App.SettingsSearchEntry {
        id: logsEntry
        key: "user.advanced.client-logs"
        translationContext: "UpdateSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "Client logs")
        hintSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "Send logs to admin to help investigate a problem, or save a ZIP archive to your device.")
        aliasesSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "client logs export archive problem send")
        availability: !definition.logExporter.busy ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("UpdateSettingsPage", QT_TRANSLATE_NOOP("UpdateSettingsPage", "Preparing client logs…"))
    }

    App.SettingsSearchEntry {
        id: channelEntry
        key: "user.advanced.channel"
        translationContext: "UpdateSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "Channel")
        aliasesSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "update channel stable beta")
        included: definition.updatesIncluded
        availability: !definition.updateManager.busy ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("UpdateSettingsPage", QT_TRANSLATE_NOOP("UpdateSettingsPage", "An update is in progress."))
    }

    App.SettingsSearchEntry {
        id: versionEntry
        key: "user.advanced.version"
        translationContext: "UpdateSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "Version")
        aliasesSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "release version install build")
        included: definition.updatesIncluded
    }

    App.SettingsSearchEntry {
        id: updatesEntry
        key: "user.advanced.update-actions"
        translationContext: "UpdateSettingsPage"
        titleSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "Updates")
        aliasesSource: QT_TRANSLATE_NOOP("UpdateSettingsPage", "check download install update restart")
        included: definition.updatesIncluded
        availability: !definition.updateManager.busy ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: qsTranslate("UpdateSettingsPage", QT_TRANSLATE_NOOP("UpdateSettingsPage", "An update is in progress."))
    }
}
