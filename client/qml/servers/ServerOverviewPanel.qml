pragma ComponentBehavior: Bound

import QtQuick
import QtQml.Models
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// The server's own name, avatar, description and system channel, which
// members with manage_server change; and leaving or deleting it.
ColumnLayout {
    id: root

    property App.AvatarTint avatarTint: null
    required property App.Directory directory
    property ServerOverviewSearchDefinition searchDefinition: ServerOverviewSearchDefinition {
        directory: root.directory
    }
    property SettingsSearchSession searchSession
    property Item searchViewport: root
    readonly property bool editable: root.searchDefinition.editable
    function entryTitle(entry: App.SettingsSearchEntry): string {
        return qsTranslate(entry.translationContext, entry.titleSource);
    }
    function entryHint(entry: App.SettingsSearchEntry): string {
        return qsTranslate(entry.translationContext, entry.hintSource);
    }
    readonly property bool renamable: root.directory.canRenameServer(nameField.text)
    readonly property bool describable: root.directory.canDescribeServer(descriptionField.text)
    readonly property int systemIndex: root.directory.systemChannelOptions.findIndex(option => option.id === root.directory.systemChannelId)
    spacing: Theme.space12

    function reset() {
        nameField.text = root.directory.selectedServerName;
        usernameField.text = root.directory.selectedServerUsername;
        descriptionField.text = root.directory.selectedServerDescription;
        afkTimeoutField.text = String(root.directory.selectedServerAfkTimeoutMinutes);
        appearanceAccent.reset();
    }

    function openLeaveConfirmation() {
        leaveConfirmation.open();
    }

    function openDeleteConfirmation() {
        deleteName.text = "";
        deleteConfirmation.open();
    }

    AvatarCropDialog {
        id: avatarCropDialog
        objectName: "serverAvatarCropDialog"
        title: qsTr("Set Server Avatar")
        cropRadius: 256 * Theme.radiusSurface / Theme.serverIconSize
        onCropped: (image, scale, offsetX, offsetY) => root.directory.uploadServerAvatarCropped(image, scale, offsetX, offsetY)
    }

    ColumnLayout {
        id: avatarRow
        spacing: Theme.space8
        Layout.fillWidth: true
        GridLayout {
            columns: width < Theme.dp(300) ? 1 : 2
            columnSpacing: Theme.space16
            rowSpacing: Theme.space8
            Layout.fillWidth: true

            ServerIcon {
                avatarTint: root.avatarTint
                objectName: "serverOverviewIcon"
                name: root.directory.selectedServerName
                avatarUrl: root.directory.selectedServerAvatarUrl
                Layout.preferredWidth: 80
                Layout.preferredHeight: 80
            }
            ColumnLayout {
                visible: root.searchDefinition.avatar.included
                spacing: Theme.space8
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                DiscordButton {
                    id: avatarButton
                    objectName: "serverAvatarButton"
                    text: root.entryTitle(root.searchDefinition.avatar)
                    variant: "neutral"
                    Layout.maximumWidth: parent.width
                    onClicked: avatarCropDialog.openFor(root.directory.selectedServerAvatarUrl)
                }
                Text {
                    textFormat: Text.PlainText
                    text: root.entryHint(root.searchDefinition.avatar)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontCaption
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }
            }
        }

        SettingsSearchReason {
            entry: root.searchDefinition.avatar
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.avatar
                targetItem: avatarRow
                viewport: root.searchViewport
                focusItem: avatarButton
            }
        }
    }

    AppearanceAccentField {
        id: appearanceAccent
        visible: root.editable
        Layout.fillWidth: true
        fallbackLabel: qsTr("Use client accent")
        savedValue: root.directory.selectedServerAppearanceAccent
        onApplyRequested: value => root.directory.setServerAppearanceAccent(value)
    }

    ColumnLayout {
        id: nameRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.name)
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontCaption
                bold: true
            }
        }
        RowLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            DiscordTextField {
                id: nameField
                objectName: "serverNameSettingField"
                readOnly: !root.editable
                opacity: readOnly ? 0.5 : 1
                maximumLength: root.directory.nameMaxLength
                Layout.fillWidth: true
                onAccepted: if (root.renamable)
                    root.directory.renameServer(nameField.text)
            }
            DiscordButton {
                objectName: "serverNameSaveButton"
                variant: "primary"
                visible: root.editable
                text: qsTr("Save")
                enabled: root.renamable
                onClicked: root.directory.renameServer(nameField.text)
            }
        }

        SettingsSearchReason {
            entry: root.searchDefinition.name
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.name
                targetItem: nameRow
                viewport: root.searchViewport
                focusItem: nameField
            }
        }
    }

    ColumnLayout {
        id: usernameRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.username)
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontCaption
                bold: true
            }
        }
        RowLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            DiscordTextField {
                id: usernameField
                objectName: "serverUsernameSettingField"
                readOnly: !root.editable
                opacity: readOnly ? 0.5 : 1
                placeholderText: qsTr("Private - invite only")
                maximumLength: 33
                Layout.fillWidth: true
                onAccepted: if (root.directory.canSetServerUsername(text))
                    root.directory.setServerUsername(text)
            }
            DiscordButton {
                objectName: "serverUsernameSaveButton"
                variant: "primary"
                visible: root.editable
                text: qsTr("Save")
                enabled: root.directory.canSetServerUsername(usernameField.text)
                onClicked: root.directory.setServerUsername(usernameField.text)
            }
        }
        Text {
            textFormat: Text.PlainText
            text: root.entryHint(root.searchDefinition.username)
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        SettingsSearchReason {
            entry: root.searchDefinition.username
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.username
                targetItem: usernameRow
                viewport: root.searchViewport
                focusItem: usernameField
            }
        }
    }

    ColumnLayout {
        id: descriptionRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.description)
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontCaption
                bold: true
            }
        }
        RowLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            DiscordTextField {
                id: descriptionField
                objectName: "serverDescriptionSettingField"
                readOnly: !root.editable
                opacity: readOnly ? 0.5 : 1
                placeholderText: root.editable ? qsTr("What the server is about") : ""
                maximumLength: root.directory.descriptionMaxLength
                Layout.fillWidth: true
                onAccepted: if (root.describable)
                    root.directory.describeServer(descriptionField.text)
            }
            DiscordButton {
                objectName: "serverDescriptionSaveButton"
                variant: "primary"
                visible: root.editable
                text: qsTr("Save")
                enabled: root.describable
                onClicked: root.directory.describeServer(descriptionField.text)
            }
        }

        SettingsSearchReason {
            entry: root.searchDefinition.description
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.description
                targetItem: descriptionRow
                viewport: root.searchViewport
                focusItem: descriptionField
            }
        }
    }

    ColumnLayout {
        id: systemChannelRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.systemChannel)
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontCaption
                bold: true
            }
        }
        DiscordComboBox {
            id: systemBox
            objectName: "systemChannelBox"
            enabled: root.editable
            opacity: !enabled ? 0.5 : 1
            model: root.directory.systemChannelOptions
            textRole: "name"
            valueRole: "id"
            currentIndex: root.systemIndex
            Layout.fillWidth: true
            onActivated: index => root.directory.setSystemChannel(systemBox.valueAt(index))
        }
        Text {
            objectName: "serverSystemChannelHelp"
            textFormat: Text.PlainText
            text: root.entryHint(root.searchDefinition.systemChannel)
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        SettingsSearchReason {
            entry: root.searchDefinition.systemChannel
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.systemChannel
                targetItem: systemChannelRow
                viewport: root.searchViewport
                focusItem: systemBox
            }
        }
    }

    ColumnLayout {
        id: afkTimeoutRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.afkTimeout)
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontCaption
                bold: true
            }
        }
        RowLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            DiscordTextField {
                id: afkTimeoutField
                objectName: "serverAfkTimeoutField"
                readOnly: !root.editable
                opacity: readOnly ? 0.5 : 1
                maximumLength: 4
                validator: IntValidator {
                    bottom: 1
                    top: 4320
                }
                inputMethodHints: Qt.ImhDigitsOnly
                Layout.fillWidth: true
                onAccepted: if (afkTimeoutSave.enabled)
                    afkTimeoutSave.click()
            }
            DiscordButton {
                id: afkTimeoutSave
                objectName: "serverAfkTimeoutSaveButton"
                variant: "primary"
                visible: root.editable
                text: qsTr("Save")
                enabled: root.editable && afkTimeoutField.acceptableInput && Number(afkTimeoutField.text) !== root.directory.selectedServerAfkTimeoutMinutes
                onClicked: root.directory.setServerAfkTimeoutMinutes(Number(afkTimeoutField.text))
            }
        }
        Text {
            objectName: "serverAfkTimeoutHelp"
            textFormat: Text.PlainText
            text: root.entryHint(root.searchDefinition.afkTimeout)
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }

        SettingsSearchReason {
            entry: root.searchDefinition.afkTimeout
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.afkTimeout
                targetItem: afkTimeoutRow
                viewport: root.searchViewport
                focusItem: afkTimeoutField
            }
        }
    }

    DiscordDialog {
        id: leaveConfirmation
        objectName: "leaveServerDialog"
        title: qsTr("Leave Server")
        implicitWidth: 400
        acceptText: qsTr("Leave Server")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptObjectName: "confirmLeaveServerButton"
        onAccepted: root.directory.leaveServer(root.directory.selectedServerId)

        Text {
            objectName: "leaveServerText"
            width: parent.width
            text: (root.directory.selectedServerUsername !== "" ? qsTr("Leave %1? You can find it again by its username while it is public.") : qsTr("Leave %1? You can come back only with a new invite.")).arg(root.directory.selectedServerName)
            textFormat: Text.PlainText
            color: Theme.textNormal
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
        }
    }

    DiscordDialog {
        id: deleteConfirmation
        objectName: "deleteServerDialog"
        title: qsTr("Delete Server")
        implicitWidth: 400
        acceptText: qsTr("Delete Server")
        rejectText: qsTr("Cancel")
        acceptVariant: "danger"
        acceptObjectName: "confirmDeleteServerButton"
        acceptEnabled: deleteName.text === root.directory.selectedServerName
        onAccepted: root.directory.deleteServer(root.directory.selectedServerId)

        ColumnLayout {
            width: parent.width
            spacing: Theme.space12
            Text {
                objectName: "deleteServerText"
                text: qsTr("Delete %1? Its channels, messages and members go with it, and it cannot be undone.").arg(root.directory.selectedServerName)
                textFormat: Text.PlainText
                color: Theme.textNormal
                font.pixelSize: Theme.fontBody
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            Text {
                text: qsTr("Type the server name to confirm.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
            }
            DiscordTextField {
                id: deleteName
                objectName: "deleteServerNameField"
                Layout.fillWidth: true
            }
        }
    }

    Connections {
        target: root.directory
        // A change by this or another member replaces the text that matched the old value.
        function onSelectedServerChanged() {
            if (!nameField.activeFocus)
                nameField.text = root.directory.selectedServerName;
            if (!usernameField.activeFocus)
                usernameField.text = root.directory.selectedServerUsername;
            if (!descriptionField.activeFocus)
                descriptionField.text = root.directory.selectedServerDescription;
            if (!afkTimeoutField.activeFocus)
                afkTimeoutField.text = String(root.directory.selectedServerAfkTimeoutMinutes);
        }
    }

    Component.onCompleted: root.reset()
}
