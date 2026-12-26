pragma ComponentBehavior: Bound
import QtQuick
import driscord

Rectangle {
    id: root

    property bool mobile: false
    property int minimumChatWidth: Theme.dp(280)
    required property int maximumChatWidth
    property int defaultChatWidth: Theme.dp(360)
    property real customWidthDp: 0
    readonly property int requestedWidth: customWidthDp > 0 ? Theme.dp(customWidthDp) : defaultChatWidth
    readonly property int panelWidth: Math.min(maximumChatWidth, Math.max(minimumChatWidth, requestedWidth))
    signal dividerMoved(int chatWidth)

    color: Theme.divider
    z: 1

    function resizeChat(value: real) {
        const pixels = Math.max(minimumChatWidth, Math.min(maximumChatWidth, Math.round(value)));
        customWidthDp = pixels / Theme.uiScale;
        dividerMoved(pixels);
    }

    MouseArea {
        id: handle
        objectName: "voiceChatResizeHandle"
        visible: !root.mobile
        width: Theme.space8
        anchors { top: parent.top; bottom: parent.bottom; horizontalCenter: parent.left }
        z: 1
        hoverEnabled: true
        cursorShape: Qt.SplitHCursor
        Accessible.role: Accessible.Grip
        Accessible.name: qsTr("Resize chat")
        onDoubleClicked: {
            root.customWidthDp = 0;
            root.dividerMoved(root.panelWidth);
        }

        DragHandler {
            id: resize
            property real startWidth: 0
            target: null
            yAxis.enabled: false
            cursorShape: Qt.SplitHCursor
            onActiveChanged: if (active) startWidth = root.width
            xAxis.onActiveValueChanged: if (resize.active) root.resizeChat(resize.startWidth - resize.xAxis.activeValue)
        }

        Rectangle {
            anchors { top: parent.top; bottom: parent.bottom; horizontalCenter: parent.horizontalCenter }
            width: 2
            color: Theme.brand
            opacity: handle.containsMouse || resize.active ? 1 : 0
            Behavior on opacity {
                NumberAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
            }
        }
    }
}
