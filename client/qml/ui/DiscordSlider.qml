import QtQuick
import QtQuick.Controls.Basic
import driscord

Slider {
    id: root

    HoverHandler { cursorShape: Qt.PointingHandCursor }

    background: Rectangle {
        x: root.leftPadding
        y: root.topPadding + root.availableHeight / 2 - height / 2
        implicitWidth: 200
        implicitHeight: Theme.classicChrome ? 6 : 4
        width: root.availableWidth
        height: implicitHeight
        radius: Theme.cornerRadius(height / 2)
        color: Theme.classicChrome ? Theme.classicCrtBg : Theme.bgTertiary
        Rectangle {
            width: root.visualPosition * parent.width
            height: parent.height
            radius: Theme.cornerRadius(height / 2)
            color: Theme.classicChrome ? Theme.classicCrtPrimary : Theme.brand
        }
        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: false
            singleLine: true
        }
    }
    handle: Rectangle {
        x: root.leftPadding + root.visualPosition * (root.availableWidth - width)
        y: root.topPadding + root.availableHeight / 2 - height / 2
        implicitWidth: Theme.classicChrome ? 12 : 16
        implicitHeight: Theme.classicChrome ? 18 : 16
        radius: Theme.cornerRadius(width / 2)
        color: Theme.classicChrome ? Theme.neutral : Theme.textOnAccent
        border.color: Theme.brand
        border.width: !Theme.classicChrome && root.pressed ? 2 : 0

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: !root.pressed
            singleLine: true
        }
    }
}
