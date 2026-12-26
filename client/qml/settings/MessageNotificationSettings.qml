pragma ComponentBehavior: Bound
import QtQuick
import QtQml.Models
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root

    property MessageNotificationSearchDefinition searchDefinition: MessageNotificationSearchDefinition {}
    property SettingsSearchSession searchSession
    property Item searchViewport
    required property int mode
    required property string inheritLabel
    signal modeSelected(int mode)

    Layout.fillWidth: true
    Layout.fillHeight: true

    SettingsCard {
        id: notificationCard
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.mode
                targetItem: notificationCard
                viewport: root.searchViewport
                focusItem: notificationCombo
            }
        }
        ColumnLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            SettingCaption {
                text: qsTranslate(root.searchDefinition.translationContext, root.searchDefinition.titleSource)
            }
            GridLayout {
                objectName: "messageNotificationSettingRow"
                columns: width < 480 ? 1 : 2
                columnSpacing: Theme.space16
                rowSpacing: Theme.space8
                Layout.fillWidth: true
                SettingText {
                    objectName: "messageNotificationSettingText"
                    title: qsTranslate(root.searchDefinition.mode.translationContext, root.searchDefinition.mode.titleSource)
                    hint: qsTranslate(root.searchDefinition.mode.translationContext, root.searchDefinition.mode.hintSource)
                }
                DiscordComboBox {
                    id: notificationCombo
                    objectName: "messageNotificationModeBox"
                    readonly property var modes: [
                        {
                            value: App.Messages.NotificationMode.Inherit,
                            text: root.inheritLabel
                        },
                        {
                            value: App.Messages.NotificationMode.All,
                            text: qsTr("All messages")
                        },
                        {
                            value: App.Messages.NotificationMode.Mentions,
                            text: qsTr("Mentions only")
                        },
                        {
                            value: App.Messages.NotificationMode.None,
                            text: qsTr("Nothing")
                        }
                    ]
                    model: modes
                    textRole: "text"
                    valueRole: "value"
                    currentIndex: modes.findIndex(option => option.value === root.mode)
                    Accessible.name: qsTr("Message notification preference")
                    Layout.preferredWidth: root.width < 480 ? 0 : 200
                    Layout.minimumWidth: root.width < 480 ? 0 : 200
                    Layout.fillWidth: root.width < 480
                    Layout.alignment: root.width < 480 ? Qt.AlignLeft | Qt.AlignVCenter : Qt.AlignRight | Qt.AlignVCenter
                    onActivated: index => root.modeSelected(valueAt(index))
                }
            }
        }
    }
    Item {
        Layout.fillHeight: true
    }
}
