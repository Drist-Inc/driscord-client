pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord
import driscord as App

Window {
    id: root

    required property App.Tray tray
    required property App.AvatarTint avatarTint
    property Item inlineParent: null

    readonly property int maxShown: 4
    readonly property int lifetimeMs: 6000
    readonly property bool atTop: root.tray.corner === App.Tray.TopLeft || root.tray.corner === App.Tray.TopRight
    readonly property bool atLeft: root.tray.corner === App.Tray.TopLeft || root.tray.corner === App.Tray.BottomLeft
    property rect area

    function dismiss(index: int) {
        if (index >= 0 && index < toasts.count)
            toasts.remove(index);
    }

    function dismissCall(callId: int) {
        for (let index = toasts.count - 1; index >= 0; --index) {
            if (toasts.get(index).callId === callId)
                toasts.remove(index);
        }
    }

    function showToast(notification: var) {
        if (!root.inlineParent)
            root.area = root.tray.workArea(root);
        const entry = {
            userId: notification.userId ?? -1,
            groupId: notification.groupId ?? -1,
            serverId: notification.serverId ?? -1,
            channelId: notification.channelId ?? -1,
            callId: notification.callId ?? -1,
            title: notification.title,
            body: notification.text,
            avatarUrl: notification.avatarUrl ?? "",
            poke: notification.poke ?? false,
            timeoutMs: notification.timeoutMs ?? root.lifetimeMs
        };
        if (entry.callId > 0) {
            for (let index = 0; index < toasts.count; ++index) {
                if (toasts.get(index).callId === entry.callId) {
                    toasts.set(index, entry);
                    return;
                }
            }
        }
        toasts.insert(0, entry);
        if (toasts.count > root.maxShown)
            toasts.remove(root.maxShown, toasts.count - root.maxShown);
    }

    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.WindowDoesNotAcceptFocus
    transientParent: null
    color: "transparent"
    width: 340
    height: Math.max(1, list.contentHeight)
    x: root.atLeft ? root.area.x + Theme.space16 : root.area.x + root.area.width - root.width - Theme.space16
    y: root.atTop ? root.area.y + Theme.space16 : root.area.y + root.area.height - root.height - Theme.space16
    visible: !root.inlineParent && Platform.supportsSeparateWindows && toasts.count > 0

    Connections {
        target: root.tray
        function onDirectShown(userId: int, title: string, text: string, avatarUrl: string) {
            root.showToast({ userId: userId, title: title, text: text, avatarUrl: avatarUrl });
        }
        function onGroupShown(conversationId: int, title: string, text: string, avatarUrl: string) {
            root.showToast({ groupId: conversationId, title: title, text: text, avatarUrl: avatarUrl });
        }
        function onChannelShown(serverId: int, channelId: int, title: string, text: string) {
            root.showToast({ serverId: serverId, channelId: channelId, title: title, text: text });
        }
        function onPokeShown(userId: int, title: string, text: string, avatarUrl: string) {
            root.showToast({ userId: userId, title: title, text: text, avatarUrl: avatarUrl, poke: true });
        }
        function onCallShown(callId: int, title: string, durationMs: int) {
            root.showToast({ callId: callId, title: title, text: qsTr("Incoming call"), timeoutMs: durationMs });
        }
        function onCallStopped(callId: int) {
            root.dismissCall(callId);
        }
        function onNotificationsChanged() {
            if (!root.tray.notifications) {
                for (let index = toasts.count - 1; index >= 0; --index) {
                    if (!toasts.get(index).poke && toasts.get(index).callId < 0)
                        toasts.remove(index);
                }
            }
        }
        function onDoNotDisturbChanged() {
            if (root.tray.doNotDisturb)
                toasts.clear();
        }
        function onNotificationsCleared() {
            toasts.clear();
        }
    }

    ListModel { id: toasts }

    ListView {
        id: list
        objectName: "messageNotificationList"
        parent: root.inlineParent ?? root.contentItem
        visible: !root.inlineParent || toasts.count > 0
        x: root.inlineParent ? (root.atLeft ? Theme.space16 : root.inlineParent.width - width - Theme.space16) : 0
        y: root.inlineParent ? (root.atTop ? Theme.space16 : root.inlineParent.height - height - Theme.space16) : 0
        width: root.inlineParent ? Math.max(0, Math.min(root.width, root.inlineParent.width - 2 * Theme.space16)) : root.width
        height: root.inlineParent ? Math.max(1, contentHeight) : root.height
        interactive: false
        spacing: Theme.space8
        model: toasts
        verticalLayoutDirection: root.atTop ? ListView.TopToBottom : ListView.BottomToTop
        displaced: Transition { NumberAnimation { property: "y"; duration: Theme.animSlow; easing.type: Theme.easeStandard } }

        delegate: Rectangle {
            id: toast

            required property int index
            required property int userId
            required property int groupId
            required property int serverId
            required property int channelId
            required property int callId
            required property int timeoutMs
            required property string title
            required property string body
            required property string avatarUrl

            objectName: "messageNotification"
            width: list.width
            height: row.implicitHeight + 2 * Theme.space12
            radius: Theme.radiusSurface
            color: hover.hovered ? Theme.bgHover : Theme.popup
            border.color: Theme.popupBorder
            border.width: Theme.popupOutlineWidth

            HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
            TapHandler {
                onTapped: {
                    if (toast.callId > 0)
                        root.tray.openCall();
                    else if (toast.channelId > 0)
                        root.tray.openChannel(toast.serverId, toast.channelId);
                    else if (toast.groupId > 0)
                        root.tray.openGroup(toast.groupId);
                    else
                        root.tray.openDirect(toast.userId);
                    root.dismiss(toast.index);
                }
            }
            Timer {
                running: !hover.hovered
                interval: toast.timeoutMs
                onTriggered: root.dismiss(toast.index)
            }

            RowLayout {
                id: row
                anchors { fill: parent; margins: Theme.space12 }
                spacing: Theme.space12

                AvatarBox {
                    avatarTint: root.avatarTint
                    avatarUrl: toast.avatarUrl
                    displayName: toast.title
                    size: Theme.serverIconSize
                    Layout.alignment: Qt.AlignTop
                }
                ColumnLayout {
                    spacing: Theme.space2
                    Layout.fillWidth: true
                    Text {
                        text: toast.title
                        textFormat: Text.PlainText
                        color: Theme.textStrong
                        font.pixelSize: Theme.fontMd
                        font.bold: true
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                    Text {
                        text: toast.body
                        textFormat: Text.PlainText
                        color: Theme.textNormal
                        font.pixelSize: Theme.fontBody
                        wrapMode: Text.Wrap
                        maximumLineCount: 3
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
                IconButton {
                    objectName: "messageNotificationClose"
                    icon.source: "qrc:/icons/x.svg"
                    iconColor: Theme.textMuted
                    iconSize: Theme.space16
                    Accessible.name: qsTr("Dismiss")
                    Layout.alignment: Qt.AlignTop
                    onClicked: root.dismiss(toast.index)
                }
            }
        }
    }
}
