pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Directory directory
    required property int explicitRoleId
    required property bool editable
    required property bool isEveryone
    readonly property bool nameEditable: definition.editable && !definition.isEveryone
    readonly property var explicitRole: definition.directory.roles.find(role => role.id === definition.explicitRoleId) || ({})
    readonly property string editReason: !definition.directory.canManageSelectedRoles
        ? ""
        : !definition.explicitRole.canEdit ? qsTranslate("ServerSettingsDialog", QT_TRANSLATE_NOOP("ServerSettingsDialog", "This role is read-only at your current role hierarchy position.")) : qsTranslate("ServerSettingsDialog", QT_TRANSLATE_NOOP("ServerSettingsDialog", "Wait for the current role operation to finish."))
    readonly property string everyoneReason: qsTranslate("ServerSettingsDialog", QT_TRANSLATE_NOOP("ServerSettingsDialog", "The @everyone role name and separate member group cannot be changed."))
    sectionId: "roles"
    translationContext: "ServerSettingsDialog"
    titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Roles")
    readonly property alias name: nameEntry
    readonly property alias colour: colourEntry
    readonly property alias hoist: hoistEntry

    App.SettingsSearchEntry {
        id: nameEntry
        key: "server.roles.name"
        translationContext: "ServerSettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Name")
        included: definition.directory.roles.length > 0
        targetKind: App.SettingsSearchEntry.ServerRole
        targetLabel: definition.explicitRole.name || ""
        availability: definition.explicitRoleId < 0 ? App.SettingsSearchEntry.NeedsTarget : definition.nameEditable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: definition.isEveryone ? definition.everyoneReason : definition.editReason
    }

    App.SettingsSearchEntry {
        id: colourEntry
        key: "server.roles.colour"
        translationContext: "ServerSettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Name colour, #RRGGBB or empty")
        included: definition.directory.roles.length > 0
        targetKind: App.SettingsSearchEntry.ServerRole
        targetLabel: definition.explicitRole.name || ""
        availability: definition.explicitRoleId < 0 ? App.SettingsSearchEntry.NeedsTarget : definition.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: definition.editReason
    }

    App.SettingsSearchEntry {
        id: hoistEntry
        key: "server.roles.hoist"
        translationContext: "ServerSettingsDialog"
        titleSource: QT_TRANSLATE_NOOP("ServerSettingsDialog", "Show online members in a separate group")
        included: definition.directory.roles.length > 0
        targetKind: App.SettingsSearchEntry.ServerRole
        targetLabel: definition.explicitRole.name || ""
        availability: definition.explicitRoleId < 0 ? App.SettingsSearchEntry.NeedsTarget : definition.nameEditable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
        disabledReason: definition.isEveryone ? definition.everyoneReason : definition.editReason
    }
}
