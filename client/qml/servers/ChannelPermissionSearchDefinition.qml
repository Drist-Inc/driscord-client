pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import driscord
import driscord as App

App.SettingsSearchSection {
    id: definition
    required property App.Directory directory
    required property bool visibleTargets
    required property bool editable
    required property string explicitTargetType
    required property int explicitTargetId
    required property string targetLabel
    required property string disabledReason
    readonly property var options: definition.directory.permissionOptions.filter(option => option.channel)
    readonly property ListModel permissionIds: ListModel {}
    onOptionsChanged: definition.syncPermissionIds()
    Component.onCompleted: definition.syncPermissionIds()
    sectionId: "permissions"
    translationContext: "ChannelSettingsDialog"
    titleSource: QT_TRANSLATE_NOOP("ChannelSettingsDialog", "Permissions")

    function entryFor(permissionId: string): App.SettingsSearchEntry {
        for (const entry of definition.entries) {
            if (entry.key === "channel.permissions/" + permissionId)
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
            key: "channel.permissions/" + permissionId
            translationContext: option.translationContext || ""
            titleSource: option.sourceLabel || ""
            hintSource: option.sourceDescription || ""
            included: definition.visibleTargets && option.id !== undefined
            targetKind: App.SettingsSearchEntry.ChannelOverwrite
            targetLabel: definition.targetLabel
            availability: !definition.explicitTargetType || definition.explicitTargetId < 0 ? App.SettingsSearchEntry.NeedsTarget : definition.permissionEditable(option) ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled
            disabledReason: !definition.editable ? definition.disabledReason : qsTranslate("ChannelPermissionEditor", QT_TRANSLATE_NOOP("ChannelPermissionEditor", "You can only grant permissions that you have yourself."))
        }
        onObjectAdded: (index, object) => definition.addEntry(object)
        onObjectRemoved: (index, object) => definition.removeEntry(object)
    }
}
