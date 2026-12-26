pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Directory directory
    property bool roleTargets: true
    property bool visibleTargets: definition.directory.roles.length > 0
    property bool editable: false
    property int explicitRoleId: -1
    property string targetLabel: ""
    property string disabledReason: qsTranslate("ServerSettingsDialog", QT_TRANSLATE_NOOP("ServerSettingsDialog", "The activation preview is read-only. Review permissions before activating roles."))
    property string keyPrefix: "server.roles.permission/"
    readonly property var options: definition.directory.permissionOptions
    readonly property ListModel permissionIds: ListModel {}
    onOptionsChanged: definition.syncPermissionIds()
    Component.onCompleted: definition.syncPermissionIds()
    sectionId: definition.roleTargets ? "roles" : "activation"
    translationContext: "ServerSettingsDialog"
    titleSource: definition.roleTargets ? QT_TRANSLATE_NOOP("ServerSettingsDialog", "Roles") : QT_TRANSLATE_NOOP("ServerSettingsDialog", "Activation")

    function entryFor(permissionId: string): App.SettingsSearchEntry {
        for (const entry of definition.entries) {
            if (entry.key === definition.keyPrefix + permissionId)
                return entry;
        }
        return null;
    }
    function permissionEditable(option): bool {
        return definition.editable && !!option.grantable;
    }
    function syncPermissionIds() {
        if (!definition.permissionIds)
            return;
        const ids = definition.options.map(option => String(option.id));
        for (let index = definition.permissionIds.count - 1; index >= 0; --index)
            if (!ids.includes(definition.permissionIds.get(index).permissionId))
                definition.permissionIds.remove(index);
        for (let index = 0; index < ids.length; ++index) {
            let current = index;
            while (current < definition.permissionIds.count && definition.permissionIds.get(current).permissionId !== ids[index])
                ++current;
            if (current === definition.permissionIds.count)
                definition.permissionIds.insert(index, {permissionId: ids[index]});
            else if (current !== index)
                definition.permissionIds.move(current, index, 1);
        }
    }
    property Instantiator permissionEntries: Instantiator {
        model: definition.permissionIds
        delegate: App.SettingsSearchEntry {
            required property string permissionId
            readonly property var option: definition.options.find(value => value.id === permissionId) || ({})
            key: definition.keyPrefix + permissionId
            translationContext: option.translationContext || ""
            titleSource: option.sourceLabel || ""
            hintSource: option.sourceDescription || ""
            included: definition.visibleTargets && option.id !== undefined
            targetKind: definition.roleTargets ? App.SettingsSearchEntry.ServerRole : App.SettingsSearchEntry.Direct
            targetLabel: definition.targetLabel
            availability: definition.roleTargets && definition.explicitRoleId < 0 ? App.SettingsSearchEntry.NeedsTarget : definition.permissionEditable(option) ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
            disabledReason: !definition.editable ? definition.disabledReason : qsTranslate("ServerSettingsDialog", QT_TRANSLATE_NOOP("ServerSettingsDialog", "You can only grant permissions that you have yourself."))
        }
        onObjectAdded: (index, object) => definition.addEntry(object)
        onObjectRemoved: (index, object) => definition.removeEntry(object)
    }
}
