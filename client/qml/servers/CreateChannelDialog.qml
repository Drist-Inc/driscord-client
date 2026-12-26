import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Directory directory

    objectName: "createChannelDialog"
    title: qsTr("Create Channel")
    preferredWidth: 360
    acceptText: qsTr("Create")
    rejectText: qsTr("Cancel")
    acceptObjectName: "createChannelButton"
    acceptEnabled: root.directory.canCreateChannel(nameField.text)

    onAccepted: {
        root.directory.createChannel(nameField.text, kindBox.currentValue)
        nameField.text = ""
    }
    onRejected: nameField.text = ""

    ColumnLayout {
        width: parent.width
        spacing: Theme.space12
        DiscordTextField {
            id: nameField
            objectName: "channelNameField"
            placeholderText: qsTr("Channel name")
            maximumLength: root.directory.nameMaxLength
            Layout.fillWidth: true
        }
        DiscordComboBox {
            id: kindBox
            objectName: "channelKindBox"
            textRole: "label"
            valueRole: "kind"
            model: [
                {
                    kind: "text",
                    label: qsTr("Text")
                },
                {
                    kind: "voice",
                    label: qsTr("Voice")
                }
            ].concat(root.directory.spacesEnabled ? [
                {
                    kind: "space",
                    label: qsTr("Space")
                }
            ] : [])
            Layout.fillWidth: true
        }
    }
}
