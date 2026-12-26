import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Directory directory

    objectName: "createServerDialog"
    title: qsTr("Create Server")
    preferredWidth: 380
    constrainHeightToOverlay: true
    acceptText: qsTr("Create")
    rejectText: qsTr("Cancel")
    acceptObjectName: "createServerButton"
    acceptEnabled: root.directory.canCreateServer(nameField.text, descField.text, usernameField.text)

    onAccepted: {
        root.directory.createServer(nameField.text, descField.text, usernameField.text)
        clear()
    }
    onRejected: clear()

    contentItem: Flickable {
        id: formScroll
        implicitHeight: formColumn.implicitHeight
        contentWidth: width
        contentHeight: formColumn.implicitHeight
        flickableDirection: Flickable.VerticalFlick
        boundsBehavior: Flickable.DragAndOvershootBounds
        interactive: contentHeight > height
        clip: true
        ScrollBar.vertical: DiscordScrollBar {
            policy: ScrollBar.AsNeeded
        }

        ColumnLayout {
            id: formColumn
            width: formScroll.width
            spacing: Theme.space12
            DiscordTextField {
                id: nameField
                objectName: "serverNameField"
                placeholderText: qsTr("Server name")
                maximumLength: root.directory.nameMaxLength
                Layout.fillWidth: true
            }
            DiscordTextField {
                id: usernameField
                objectName: "serverUsernameField"
                placeholderText: qsTr("@username (optional)")
                maximumLength: 33
                Layout.fillWidth: true
            }
            Text {
                text: qsTr("A username makes the server public: anyone can find and join it. Leave blank for an invite-only server. Use 3–32 letters a–z, digits or underscores.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
                Layout.fillWidth: true
            }
            DiscordTextField {
                id: descField
                objectName: "serverDescriptionField"
                placeholderText: qsTr("Description (optional)")
                maximumLength: root.directory.descriptionMaxLength
                Layout.fillWidth: true
            }
        }
    }

    function clear() {
        nameField.text = ""
        usernameField.text = ""
        descField.text = ""
    }
}
