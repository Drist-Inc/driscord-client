pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    property App.AvatarTint avatarTint: null
    required property App.Directory directory
    property bool searched: false

    objectName: "publicServersDialog"
    title: qsTr("Find a server")
    preferredWidth: 480
    preferredHeight: Math.min(560, Overlay.overlay ? Overlay.overlay.height - Theme.space32 : 560)
    acceptText: qsTr("Close")
    acceptVariant: "neutral"
    onOpened: query.forceActiveFocus()
    onClosed: {
        query.text = "";
        root.searched = false;
        root.directory.searchServers("");
    }

    Connections {
        target: root.directory
        function onPublicServerJoined() { root.close(); }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.space12

        Text {
            text: qsTr("Search by @username. Servers without a username are private and require an invite.")
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        GridLayout {
            id: searchControls
            columns: Platform.isMobile && width < Theme.dp(300) ? 1 : 2
            rowSpacing: Theme.space8
            Layout.fillWidth: true
            DiscordTextField {
                id: query
                objectName: "publicServerQuery"
                placeholderText: qsTr("@username")
                maximumLength: 33
                validator: RegularExpressionValidator { regularExpression: /@?[a-zA-Z0-9_]{1,32}/ }
                Layout.fillWidth: true
                onTextChanged: {
                    root.searched = false;
                    root.directory.searchServers("");
                }
                onAccepted: if (search.enabled) search.clicked()
            }
            DiscordButton {
                id: search
                objectName: "publicServerSearchButton"
                Layout.fillWidth: searchControls.columns === 1
                text: qsTr("Search")
                enabled: query.acceptableInput && !root.directory.discoveryBusy
                onClicked: {
                    root.searched = true;
                    root.directory.searchServers(query.text);
                }
            }
        }
        BusyIndicator {
            visible: root.directory.discoveryBusy
            running: visible
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredHeight: Theme.space32
        }
        Text {
            objectName: "publicServerError"
            visible: text !== ""
            text: root.directory.discoveryError
            textFormat: Text.PlainText
            color: Theme.red
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        Text {
            visible: root.searched && !root.directory.discoveryBusy && root.directory.discoveryError === "" && root.directory.publicServers.length === 0
            text: qsTr("No public servers found.")
            color: Theme.textMuted
            Layout.fillWidth: true
        }
        ListView {
            objectName: "publicServerResults"
            model: root.directory.publicServers
            clip: true
            spacing: Theme.space12
            Layout.fillWidth: true
            Layout.fillHeight: true
            ScrollBar.vertical: DiscordScrollBar {
                id: resultsBar
            }
            delegate: RowLayout {
                id: result
                required property var modelData
                width: ListView.view.width - (resultsBar.reservesSpace ? resultsBar.width + Theme.space8 : 0)
                spacing: Theme.space12

                ServerIcon {
                    avatarTint: root.avatarTint
                    name: result.modelData.name
                    avatarUrl: result.modelData.avatarUrl
                    Layout.preferredWidth: Theme.serverIconSize
                    Layout.preferredHeight: Theme.serverIconSize
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Text {
                        text: result.modelData.name
                        textFormat: Text.PlainText
                        color: Theme.textStrong
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        text: "@" + result.modelData.username + " - " + qsTr("%1 members").arg(result.modelData.memberCount)
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        visible: text !== ""
                        text: result.modelData.description
                        textFormat: Text.PlainText
                        color: Theme.textMuted
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
                DiscordButton {
                    objectName: "publicServerJoinButton"
                    variant: "primary"
                    text: qsTr("Join")
                    enabled: !root.directory.discoveryBusy
                    onClicked: root.directory.joinServer(result.modelData.id)
                }
            }
        }
    }
}
