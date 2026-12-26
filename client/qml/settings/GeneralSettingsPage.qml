pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord
import driscord as App

SettingsPage {
    id: root

    required property GeneralSettingsSearchDefinition searchDefinition
    required property SettingsSearchSession searchSession

    required property App.SleepBlocker sleepBlocker
    required property App.Tray tray
    required property App.OverlaySettings overlaySettings
    required property App.LanguageSettings languageSettings
    required property App.Messages messages
    required property App.Application application

    title: qsTr("General")

    SettingsCard {
        SettingCaption {
            text: qsTr("Appearance")
        }
        SettingRow {
            id: searchScaleTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.scale
                targetItem: searchScaleTarget
                viewport: root.contentItem
                focusItem: interfaceScaleBoxControl
            }
            title: root.entryTitle(root.searchDefinition.scale)
            hint: root.entryHint(root.searchDefinition.scale)
            DiscordComboBox {
                id: interfaceScaleBoxControl
                objectName: "interfaceScaleBox"
                readonly property var scales: [0.8, 0.9, 1, 1.1, 1.25, 1.5]
                model: scales.map(scale => Math.round(scale * 100) + "%")
                currentIndex: scales.indexOf(root.application?.uiScale ?? 1)
                Accessible.name: root.entryTitle(root.searchDefinition.scale)
                Layout.preferredWidth: Theme.dp(160)
                onActivated: index => {
                    if (root.application)
                        root.application.uiScale = scales[index];
                }
            }
        }
    }

    SettingsCard {
        SettingCaption {
            text: qsTr("Language")
        }
        SettingRow {
            id: searchLanguageTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.language
                targetItem: searchLanguageTarget
                viewport: root.contentItem
                focusItem: languageBoxControl
            }
            title: root.entryTitle(root.searchDefinition.language)
            hint: root.entryHint(root.searchDefinition.language)
            DiscordComboBox {
                id: languageBoxControl
                objectName: "languageBox"
                model: [
                    {
                        value: "ru",
                        text: "Русский"
                    },
                    {
                        value: "en",
                        text: "English"
                    }
                ]
                textRole: "text"
                valueRole: "value"
                currentIndex: root.languageSettings.language === "en" ? 1 : 0
                Accessible.name: root.entryTitle(root.searchDefinition.language)
                Layout.preferredWidth: 200
                onActivated: index => root.languageSettings.language = valueAt(index)
            }
        }
    }

    SettingsCard {
        visible: root.searchDefinition.connectionServer.included || root.searchDefinition.callProxy.included
        SettingCaption {
            text: qsTr("Connection")
        }
        SettingRow {
            id: searchConnectionServerTarget
            visible: root.searchDefinition.connectionServer.included
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.connectionServer
                targetItem: searchConnectionServerTarget
                viewport: root.contentItem
                focusItem: connectionServerBox
            }
            title: root.entryTitle(root.searchDefinition.connectionServer)
            hint: root.entryHint(root.searchDefinition.connectionServer)
            ConnectionServerSelector {
                id: connectionServerBox
                objectName: "connectionServerBox"
                application: root.application
                Layout.preferredWidth: Theme.dp(192)
            }
        }
        SettingRow {
            id: searchCallProxyTarget
            visible: root.searchDefinition.callProxy.included
            readonly property var saved: root.application?.callProxySettings ?? ({})
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.callProxy
                targetItem: searchCallProxyTarget
                viewport: root.contentItem
                focusItem: callProxyButton
            }
            title: root.entryTitle(root.searchDefinition.callProxy)
            hint: {
                if (saved.type === "invalid")
                    return qsTr("Check the saved proxy settings to reconnect.");
                if (saved.needsCredentials)
                    return saved.type === "link" ? qsTr("Paste your proxy link again to reconnect.")
                        : qsTr("Enter your proxy credentials to reconnect.");
                if (saved.type)
                    return saved.allTraffic ? qsTr("All of Driscord") : qsTr("Calls only");
                return root.entryHint(root.searchDefinition.callProxy);
            }
            DiscordButton {
                id: callProxyButton
                objectName: "callProxyButton"
                Accessible.name: searchCallProxyTarget.title
                text: {
                    if (searchCallProxyTarget.saved.name)
                        return searchCallProxyTarget.saved.name;
                    switch (searchCallProxyTarget.saved.type) {
                    case "socks5": return "SOCKS5";
                    case "http": return "HTTP CONNECT";
                    case "system": return qsTr("System proxy");
                    case "link": return qsTr("Proxy link");
                    case "invalid": return qsTr("Configure");
                    default: return qsTr("Default");
                    }
                }
                Layout.preferredWidth: Theme.dp(192)
                onClicked: callProxyDialog.open()
            }
        }
        CallProxyDialog {
            id: callProxyDialog
            application: root.application
        }
    }

    SettingsCard {
        SettingCaption {
            text: qsTr("Chat media")
        }
        SettingRow {
            id: searchAutoplayTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.autoplay
                targetItem: searchAutoplayTarget
                viewport: root.contentItem
                focusItem: autoPlayMediaSwitchControl
            }
            title: root.entryTitle(root.searchDefinition.autoplay)
            hint: root.entryHint(root.searchDefinition.autoplay)
            DiscordSwitch {
                id: autoPlayMediaSwitchControl
                objectName: "autoPlayMediaSwitch"
                checked: root.messages.autoPlayMedia
                Accessible.name: root.entryTitle(root.searchDefinition.autoplay)
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                onToggled: root.messages.autoPlayMedia = checked
            }
        }
    }

    SettingsCard {
        visible: root.searchDefinition.overlayEnabled.included
        SettingCaption {
            text: qsTr("Voice overlay")
        }
        SettingRow {
            id: searchOverlayEnabledTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.overlayEnabled
                targetItem: searchOverlayEnabledTarget
                viewport: root.contentItem
                focusItem: voiceOverlaySwitchControl
            }
            title: root.entryTitle(root.searchDefinition.overlayEnabled)
            hint: root.entryHint(root.searchDefinition.overlayEnabled)
            DiscordSwitch {
                id: voiceOverlaySwitchControl
                objectName: "voiceOverlaySwitch"
                checked: root.overlaySettings.enabled
                Accessible.name: root.entryTitle(root.searchDefinition.overlayEnabled)
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                onToggled: root.overlaySettings.enabled = checked
            }
        }
        SettingRow {
            id: searchOverlayMoveTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.overlayMove
                targetItem: searchOverlayMoveTarget
                viewport: root.contentItem
                focusItem: voiceOverlayEditButtonControl
            }
            title: root.entryTitle(root.searchDefinition.overlayMove)
            hint: root.entryHint(root.searchDefinition.overlayMove)
            DiscordButton {
                id: voiceOverlayEditButtonControl
                objectName: "voiceOverlayEditButton"
                text: root.overlaySettings.editing ? qsTr("Done") : qsTr("Edit overlay")
                variant: "neutral"
                onClicked: root.overlaySettings.editing = !root.overlaySettings.editing
            }
        }
        ColumnLayout {
            id: overlayPositionRowGroup
            Layout.fillWidth: true
            spacing: reasonoverlayCorner.visible ? Theme.space8 : 0
            SettingRow {
                id: overlayPositionRow
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.overlayCorner
                    targetItem: overlayPositionRowGroup
                    viewport: root.contentItem
                    focusItem: overlayCornerBoxControl
                }
                enabled: root.searchDefinition.overlayCorner.availability === App.SettingsSearchEntry.Available
                title: root.entryTitle(root.searchDefinition.overlayCorner)
                hint: root.entryHint(root.searchDefinition.overlayCorner)
                descriptionOpacity: overlayPositionRow.enabled ? 1 : 0.5
                DiscordComboBox {
                    id: overlayCornerBoxControl
                    objectName: "overlayCornerBox"
                    readonly property var corners: [
                        {
                            value: App.OverlaySettings.TopLeft,
                            text: qsTr("Top left")
                        },
                        {
                            value: App.OverlaySettings.TopRight,
                            text: qsTr("Top right")
                        },
                        {
                            value: App.OverlaySettings.BottomLeft,
                            text: qsTr("Bottom left")
                        },
                        {
                            value: App.OverlaySettings.BottomRight,
                            text: qsTr("Bottom right")
                        }
                    ]
                    model: corners
                    currentIndex: corners.findIndex(corner => corner.value === root.overlaySettings.corner)
                    textRole: "text"
                    valueRole: "value"
                    Accessible.name: qsTr("Overlay position")
                    Layout.preferredWidth: 200
                    onActivated: index => root.overlaySettings.corner = valueAt(index)
                }
            }
            SettingsSearchReason {
                id: reasonoverlayCorner
                entry: root.searchDefinition.overlayCorner
            }
        }
        ColumnLayout {
            id: overlaySpeakersRowGroup
            Layout.fillWidth: true
            spacing: reasonoverlaySpeakers.visible ? Theme.space8 : 0
            SettingRow {
                id: overlaySpeakersRow
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.overlaySpeakers
                    targetItem: overlaySpeakersRowGroup
                    viewport: root.contentItem
                    focusItem: overlayOnlySpeakingSwitchControl
                }
                enabled: root.searchDefinition.overlaySpeakers.availability === App.SettingsSearchEntry.Available
                title: root.entryTitle(root.searchDefinition.overlaySpeakers)
                hint: root.entryHint(root.searchDefinition.overlaySpeakers)
                descriptionOpacity: overlaySpeakersRow.enabled ? 1 : 0.5
                DiscordSwitch {
                    id: overlayOnlySpeakingSwitchControl
                    objectName: "overlayOnlySpeakingSwitch"
                    checked: root.overlaySettings.onlySpeaking
                    Accessible.name: root.entryTitle(root.searchDefinition.overlaySpeakers)
                    Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                    onToggled: root.overlaySettings.onlySpeaking = checked
                }
            }
            SettingsSearchReason {
                id: reasonoverlaySpeakers
                entry: root.searchDefinition.overlaySpeakers
            }
        }
    }

    SettingsCard {
        visible: !Platform.isWeb || root.sleepBlocker.available
        SettingCaption {
            text: qsTr("During a call")
        }
        SettingRow {
            id: searchAwakeTarget
            visible: !Platform.isWeb
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.awake
                targetItem: searchAwakeTarget
                viewport: root.contentItem
                focusItem: keepSystemAwake
            }
            title: root.entryTitle(root.searchDefinition.awake)
            hint: root.entryHint(root.searchDefinition.awake)
            DiscordCheckBox {
                id: keepSystemAwake
                objectName: "keepSystemAwakeCheckBox"
                checked: root.sleepBlocker.keepAwake !== App.SleepBlocker.Off
                Accessible.name: root.entryTitle(root.searchDefinition.awake)
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                onClicked: root.sleepBlocker.keepAwake = checked ? App.SleepBlocker.System : App.SleepBlocker.Off
            }
        }
        ColumnLayout {
            id: searchDisplaysTargetGroup
            visible: !Platform.isWeb || root.sleepBlocker.available
            Layout.fillWidth: true
            spacing: reasondisplays.visible ? Theme.space8 : 0
            SettingRow {
                id: searchDisplaysTarget
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.searchDefinition.displays
                    targetItem: searchDisplaysTargetGroup
                    viewport: root.contentItem
                    focusItem: keepDisplaysOnCheckBoxControl
                }
                Layout.fillWidth: true
                Layout.leftMargin: Platform.isWeb ? 0 : Theme.space24
                title: root.entryTitle(root.searchDefinition.displays)
                hint: root.entryHint(root.searchDefinition.displays)
                DiscordCheckBox {
                    id: keepDisplaysOnCheckBoxControl
                    objectName: "keepDisplaysOnCheckBox"
                    enabled: root.searchDefinition.displays.availability === App.SettingsSearchEntry.Available
                    checked: root.sleepBlocker.keepAwake === App.SleepBlocker.SystemAndDisplays
                    Accessible.name: root.entryTitle(root.searchDefinition.displays)
                    Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                    onClicked: root.sleepBlocker.keepAwake = checked
                        ? App.SleepBlocker.SystemAndDisplays
                        : (Platform.isWeb ? App.SleepBlocker.Off : App.SleepBlocker.System)
                }
            }
            SettingsSearchReason {
                id: reasondisplays
                entry: root.searchDefinition.displays
            }
        }
    }

    SettingsCard {
        visible: root.searchDefinition.notifications.included
        SettingCaption {
            text: qsTr("Notifications")
        }
        SettingRow {
            id: searchNotificationsTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.notifications
                targetItem: searchNotificationsTarget
                viewport: root.contentItem
                focusItem: messageNotificationModeBoxControl
            }
            title: root.entryTitle(root.searchDefinition.notifications)
            hint: root.entryHint(root.searchDefinition.notifications)
            DiscordComboBox {
                id: messageNotificationModeBoxControl
                objectName: "messageNotificationModeBox"
                readonly property var modes: [
                    {
                        value: App.Tray.All,
                        text: qsTr("All messages")
                    },
                    {
                        value: App.Tray.Mentions,
                        text: qsTr("Mentions only")
                    },
                    {
                        value: App.Tray.None,
                        text: qsTr("Nothing")
                    }
                ]
                model: modes
                currentIndex: modes.findIndex(mode => mode.value === root.tray.notificationMode)
                textRole: "text"
                valueRole: "value"
                Accessible.name: qsTr("Message notification preference")
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                Layout.preferredWidth: 200
                onActivated: index => root.tray.notificationMode = valueAt(index)
            }
        }
        SettingRow {
            id: searchNotificationCornerTarget
            property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.notificationCorner
                targetItem: searchNotificationCornerTarget
                viewport: root.contentItem
                focusItem: notificationCornerBoxControl
            }
            title: root.entryTitle(root.searchDefinition.notificationCorner)
            hint: root.entryHint(root.searchDefinition.notificationCorner)
            DiscordComboBox {
                id: notificationCornerBoxControl
                objectName: "notificationCornerBox"
                readonly property var corners: [
                    {
                        value: App.Tray.TopLeft,
                        text: qsTr("Top left")
                    },
                    {
                        value: App.Tray.TopRight,
                        text: qsTr("Top right")
                    },
                    {
                        value: App.Tray.BottomLeft,
                        text: qsTr("Bottom left")
                    },
                    {
                        value: App.Tray.BottomRight,
                        text: qsTr("Bottom right")
                    }
                ]
                model: corners
                currentIndex: corners.findIndex(corner => corner.value === root.tray.corner)
                textRole: "text"
                valueRole: "value"
                Accessible.name: qsTr("Notification position")
                Layout.preferredWidth: 200
                onActivated: index => root.tray.corner = valueAt(index)
            }
        }
    }
}
