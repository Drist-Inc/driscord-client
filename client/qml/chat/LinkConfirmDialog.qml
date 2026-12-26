pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

// A link of a message opens only after the user has seen where it leads.
DiscordDialog {
    id: root

    required property App.Messages messages

    property string url: ""
    property string host: ""

    // Where the host stands in the address, after its scheme and any user
    // name; -1 when the address spells the host another way.
    readonly property int hostAt: {
        const start = root.url.indexOf("://") + 3;
        let end = root.url.length;
        for (const mark of ["/", "?", "#"]) {
            const at = root.url.indexOf(mark, start);
            if (at >= 0 && at < end)
                end = at;
        }
        const user = root.url.lastIndexOf("@", end);
        const at = root.url.toLowerCase().indexOf(root.host.toLowerCase(), Math.max(start, user + 1));
        return root.host !== "" && at >= 0 && at + root.host.length <= end ? at : -1;
    }

    objectName: "linkConfirmDialog"
    title: qsTr("Open this link?")
    preferredWidth: 440
    acceptText: qsTr("Open link")
    acceptVariant: "primary"
    rejectText: qsTr("Cancel")
    acceptObjectName: "confirmOpenLinkButton"
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onAccepted: root.messages.openLink(root.url)

    Column {
        width: parent.width
        spacing: Theme.space12

        Text {
            width: parent.width
            text: qsTr("It will open in your browser. Check the address first.")
            color: Theme.textMuted
            wrapMode: Text.Wrap
            font.pixelSize: Theme.fontMd
        }
        Text {
            objectName: "linkHost"
            visible: root.hostAt < 0
            width: parent.width
            text: root.host
            textFormat: Text.PlainText
            color: Theme.textStrong
            wrapMode: Text.WrapAnywhere
            font {
                pixelSize: Theme.fontMd
                bold: true
            }
        }
        Rectangle {
            width: parent.width
            height: address.implicitHeight + 20
            radius: Theme.radiusControl
            color: Theme.bgDeepest

            Text {
                id: address
                objectName: "linkAddress"
                anchors {
                    left: parent.left
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    leftMargin: Theme.space12
                    rightMargin: Theme.space12
                }
                // The address is the sender's text: only our own emphasis is markup.
                textFormat: Text.StyledText
                text: root.hostAt < 0 ? root.escaped(root.url) : root.escaped(root.url.slice(0, root.hostAt)) + "<b><font color=\"" + Theme.textStrong + "\">" + root.escaped(root.url.slice(root.hostAt, root.hostAt + root.host.length)) + "</font></b>" + root.escaped(root.url.slice(root.hostAt + root.host.length))
                color: Theme.textNormal
                wrapMode: Text.WrapAnywhere
                font.pixelSize: Theme.fontBody
            }
        }
    }

    // Asks only for an address the core takes for a web link.
    function openFor(link: string) {
        const host = root.messages.linkHost(link);
        if (host === "")
            return;
        root.url = link;
        root.host = host;
        root.open();
    }

    function escaped(text: string): string {
        return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
    }
}
