import QtQuick
import QtQuick.Effects
import QtQuick.Layouts
import driscord as App
import driscord

Item {
    id: root
    property string displayName: qsTr("You")
    property url avatarUrl
    property App.AvatarTint avatarTint: null
    property int voice: App.VoiceMode.Active
    property bool speaking: false
    property bool streaming: false
    property int userId: 0
    property color fallbackColor: Theme.brand
    readonly property rect broadcastBounds: Qt.rect(width / 2 - 15, -27, 30, 22)
    function broadcastHit(point: point): bool {
        return streaming && point.x >= x + broadcastBounds.x && point.x <= x + broadcastBounds.x + broadcastBounds.width
            && point.y >= y + broadcastBounds.y && point.y <= y + broadcastBounds.y + broadcastBounds.height;
    }
    Rectangle {
        objectName: "spaceBroadcastBadge"
        visible: root.streaming
        x: root.broadcastBounds.x; y: root.broadcastBounds.y
        width: root.broadcastBounds.width; height: root.broadcastBounds.height
        radius: Theme.radiusControl
        color: Theme.brand
        IconBox { anchors.centerIn: parent; source: "qrc:/icons/monitor.svg"; size: 16; color: Theme.textOnAccent }
    }
    width: 44
    height: 54

    Rectangle {
        x: root.width * 0.14; y: root.height - 10; width: root.width * 0.72; height: 10
        radius: 16
        color: Theme.bgDeepest
        opacity: 0.35
    }
    Rectangle {
        width: root.width; height: root.width; radius: width / 2
        objectName: "spaceAvatarFallback"
        color: root.fallbackColor
        border { width: 2; color: Theme.textStrong }
        Text {
            anchors.centerIn: parent
            text: root.displayName.charAt(0).toUpperCase()
            textFormat: Text.PlainText
            font { pixelSize: Theme.fontTitle; bold: true }
            color: Theme.textOnAccent
        }
    }
    Image {
        id: picture
        width: root.width - 4; height: width; x: 2; y: 2
        source: root.avatarTint && root.avatarTint.images
            ? root.avatarTint.images.source(root.avatarUrl, String(root.avatarTint.images.epoch)) : root.avatarUrl
        sourceSize: Qt.size(Math.ceil(width * Screen.devicePixelRatio), Math.ceil(height * Screen.devicePixelRatio))
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        visible: false
    }
    Rectangle {
        id: mask
        width: root.width - 4; height: width; x: 2; y: 2; radius: width / 2
        color: Theme.mask
        visible: false
        layer.enabled: true
    }
    MultiEffect {
        width: root.width - 4; height: width; x: 2; y: 2
        source: picture
        maskSource: mask
        maskEnabled: true
        visible: picture.status === Image.Ready
    }
    Rectangle {
        objectName: "speakingRing"
        x: -2; y: -2
        width: root.width + 4; height: width
        radius: width / 2
        color: "transparent"
        border { width: 2; color: Theme.green }
        antialiasing: true
        opacity: root.speaking && root.voice === App.VoiceMode.Active ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.animNormal; easing.type: Theme.easeStandard } }
    }
    Rectangle {
        objectName: "spaceVoiceBadge"
        visible: root.voice !== App.VoiceMode.Active
        x: root.width - width + 3
        y: root.width - height + 3
        width: badges.implicitWidth + 6
        height: 18
        radius: height / 2
        color: Theme.bgDeepest
        RowLayout {
            id: badges
            anchors.centerIn: parent
            spacing: 2
            IconBox {
                objectName: "spaceMutedIcon"
                source: "qrc:/icons/mic-off.svg"
                color: Theme.red
                size: 12
            }
            IconBox {
                objectName: "spaceDeafenedIcon"
                visible: root.voice === App.VoiceMode.Deafened
                source: "qrc:/icons/headphones-off.svg"
                color: Theme.red
                size: 12
            }
        }
    }
}
