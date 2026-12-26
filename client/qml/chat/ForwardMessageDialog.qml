pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Messages messages
    required property App.Directory directory
    required property App.AvatarTint avatarTint

    property var messageIds: []
    property var source: ({})
    property var destination: null
    property string selectionError: ""
    property bool submitted: false
    readonly property var targets: {
        const query = searchField.text.trim().toLocaleLowerCase();
        const records = root.messages.forwardDestinations.filter(row => !query
            || row.displayName.toLocaleLowerCase().indexOf(query) >= 0);
        if (query) {
            for (const user of root.directory.users) {
                if (user.displayName.toLocaleLowerCase().indexOf(query) < 0
                    && user.username.toLocaleLowerCase().indexOf(query) < 0)
                    continue;
                if (records.some(row => row.destination.userId === user.id))
                    continue;
                records.push({ displayName: user.displayName, avatarUrl: user.avatarUrl,
                    kind: "direct", destination: { userId: user.id } });
            }
        }
        return records;
    }

    signal forwarded()

    function openFor(ids) {
        if (root.messages.forwarding || ids.length === 0)
            return;
        root.messageIds = ids.slice();
        root.source = Object.assign({}, root.messages.currentLocation);
        root.destination = null;
        root.submitted = false;
        root.selectionError = ids.length > root.messages.maxForwardMessages
            ? qsTr("Select up to %1 messages to forward.").arg(root.messages.maxForwardMessages) : "";
        root.messages.resetForward();
        searchField.text = "";
        root.open();
    }

    function destinationKey(place) {
        return place ? (place.conversationId ? "group:" + place.conversationId
            : place.channelId ? "channel:" + place.serverId + ":" + place.channelId
            : "user:" + place.userId) : "";
    }

    function destinationLabel(kind) {
        switch (kind) {
        case "saved": return qsTr("Saved Messages");
        case "group": return qsTr("Group conversation");
        case "channel": return qsTr("Text channel");
        default: return qsTr("Direct message");
        }
    }

    objectName: "forwardMessageDialog"
    title: qsTr("Forward messages")
    preferredWidth: 420
    preferredHeight: 480
    acceptText: root.messages.forwarding ? qsTr("Forwarding…") : qsTr("Forward")
    acceptObjectName: "forwardConfirmButton"
    acceptEnabled: root.destination !== null && root.selectionError === "" && !root.messages.forwarding
    acceptKeepsOpen: true
    closePolicy: root.messages.forwarding ? Popup.NoAutoClose : Popup.CloseOnEscape
    footerLeading: Component {
        DiscordButton {
            objectName: "forwardCancelButton"
            text: qsTr("Cancel")
            variant: "neutral"
            enabled: !root.messages.forwarding
            onClicked: root.close()
        }
    }

    onAcceptAction: {
        root.submitted = true;
        root.messages.forward(root.source, root.destination, root.messageIds);
    }
    onOpened: searchField.forceActiveFocus()
    onClosed: root.submitted = false

    Connections {
        target: root.messages
        function onForwarded() {
            if (!root.visible || !root.submitted)
                return;
            root.close();
            root.forwarded();
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space8

        Text {
            textFormat: Text.PlainText
            text: qsTr("Choose where to forward %n message(s).", "", root.messageIds.length)
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        DiscordTextField {
            id: searchField
            objectName: "forwardSearchField"
            placeholderText: qsTr("Search conversations, channels or people")
            Accessible.name: placeholderText
            enabled: !root.messages.forwarding
            Layout.fillWidth: true
            onTextChanged: {
                root.directory.userSearch = text;
                if (text.trim() !== "")
                    root.directory.loadUsers();
            }
        }

        Rectangle {
            color: Theme.bgSecondary
            radius: Theme.radiusSurface
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: destinations
                objectName: "forwardDestinationsList"
                anchors.fill: parent
                anchors.margins: Theme.space4
                model: root.targets
                clip: true
                spacing: 0
                boundsBehavior: Flickable.DragAndOvershootBounds

                delegate: ItemDelegate {
                    id: destinationRow
                    required property var modelData
                    readonly property bool selected: root.destinationKey(root.destination)
                        === root.destinationKey(destinationRow.modelData.destination)
                    objectName: "forwardDestinationRow"
                    width: destinations.width
                    height: Theme.controlHeight + Theme.space8
                    enabled: !root.messages.forwarding
                    onClicked: root.destination = Object.assign({}, destinationRow.modelData.destination)
                    Accessible.name: destinationRow.modelData.displayName
                    background: Rectangle {
                        radius: Theme.radiusControl
                        color: destinationRow.selected ? Theme.bgSelected
                            : destinationRow.hovered ? Theme.bgHover : "transparent"
                    }
                    contentItem: RowLayout {
                        spacing: Theme.space12
                        AvatarBox {
                            avatarTint: root.avatarTint
                            size: Theme.space32 - Theme.space4
                            displayName: destinationRow.modelData.displayName
                            avatarUrl: destinationRow.modelData.avatarUrl
                        }
                        ColumnLayout {
                            spacing: Theme.space2
                            Layout.fillWidth: true
                            Text {
                                text: (destinationRow.modelData.kind === "channel" ? "# " : "")
                                    + destinationRow.modelData.displayName
                                textFormat: Text.PlainText
                                color: Theme.textStrong
                                font.pixelSize: Theme.fontMd
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Text {
                                textFormat: Text.PlainText
                                text: root.destinationLabel(destinationRow.modelData.kind)
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                            }
                        }
                        Text {
                            visible: destinationRow.selected
                            text: qsTr("Selected")
                            color: Theme.textStrong
                            font.pixelSize: Theme.fontCaption
                        }
                    }
                }

                ScrollBar.vertical: DiscordScrollBar {
                    thin: true
                    revealed: destinationsHover.hovered
                }
                HoverHandler { id: destinationsHover }
            }

            Text {
                anchors.centerIn: parent
                visible: destinations.count === 0
                text: qsTr("No destinations found")
                color: Theme.textFaint
                font.pixelSize: Theme.fontBody
            }
        }

        Text {
            objectName: "forwardErrorText"
            readonly property string problem: root.selectionError || root.messages.forwardError
            text: problem
            visible: problem !== ""
            textFormat: Text.PlainText
            color: Theme.red
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
    }
}
