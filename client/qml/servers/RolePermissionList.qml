pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root

    property RolePermissionSearchDefinition searchDefinition
    property SettingsSearchSession searchSession
    property Item searchViewport: root
    property var options: []
    property var permissions: []
    property bool editable: false
    signal permissionsEdited(var values)

    spacing: Theme.space12

    Repeater {
        model: root.options
        delegate: ColumnLayout {
            id: permission
            required property var modelData
            readonly property App.SettingsSearchEntry searchEntry: root.searchDefinition ? root.searchDefinition.entryFor(permission.modelData.id) : null
            Layout.fillWidth: true
            spacing: Theme.space4
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space12

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.space2
                    Text {
                        text: permission.searchEntry ? qsTranslate(permission.searchEntry.translationContext, permission.searchEntry.titleSource) : permission.modelData.label
                        textFormat: Text.PlainText
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                    }
                    Text {
                        text: permission.searchEntry ? qsTranslate(permission.searchEntry.translationContext, permission.searchEntry.hintSource) : permission.modelData.description || ""
                        textFormat: Text.PlainText
                        color: Theme.textFaint
                        font.pixelSize: Theme.fontCaption
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        visible: text !== ""
                    }
                }
                DiscordSwitch {
                    id: permissionSwitch
                    objectName: "rolePermission_" + permission.modelData.id
                    Accessible.name: permission.searchEntry ? qsTranslate(permission.searchEntry.translationContext, permission.searchEntry.titleSource) : permission.modelData.label
                    checked: root.permissions.indexOf(permission.modelData.id) !== -1
                    enabled: root.searchDefinition ? root.searchDefinition.permissionEditable(permission.modelData) : root.editable && permission.modelData.grantable
                    onToggled: {
                        const values = root.permissions.filter(value => value !== permission.modelData.id);
                        if (checked)
                            values.push(permission.modelData.id);
                        root.permissionsEdited(values);
                    }
                }
            }
            Instantiator {
                model: permission.searchEntry ? 1 : 0
                delegate: SettingsSearchReason {
                    parent: permission
                    entry: permission.searchEntry
                }
            }
            Instantiator {
                model: root.searchSession && permission.searchEntry ? 1 : 0
                delegate: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: permission.searchEntry
                    targetItem: permission
                    viewport: root.searchViewport
                    focusItem: permissionSwitch
                }
            }
        }
    }
}
