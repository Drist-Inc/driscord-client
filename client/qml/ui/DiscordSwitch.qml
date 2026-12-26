import QtQuick
import QtQuick.Controls.Basic
import driscord

Switch {
    id: root

    padding: 0
    spacing: 0

    HoverHandler { cursorShape: Qt.PointingHandCursor }

    indicator: Rectangle {
        implicitWidth: 40
        implicitHeight: 24
        x: root.leftPadding
        y: root.topPadding + (root.availableHeight - height) / 2
        radius: Theme.cornerRadius(height / 2)
        color: Theme.classicChrome
            ? (Theme.classicHalfLife
                ? (root.checked ? Theme.brand : Theme.classicFieldBg)
                : (root.checked ? Theme.classicCrtBg : Theme.bgTertiary))
            : (root.checked ? Theme.green : Theme.neutral)
        opacity: root.enabled ? 1 : 0.5

        Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: false
        }

        ClassicLed {
            visible: Theme.classicChrome && !Theme.classicHalfLife && root.checked
            lit: true
            size: 7
            x: 5
            anchors.verticalCenter: parent.verticalCenter
        }

        Rectangle {
            width: 18
            height: 18
            radius: Theme.cornerRadius(width / 2)
            x: root.checked ? parent.width - width - 3 : 3
            y: (parent.height - height) / 2
            color: Theme.classicChrome ? Theme.neutral : Theme.textOnAccent

            Behavior on x { NumberAnimation { duration: Theme.animNormal; easing.type: Theme.easeStandard } }

            ClassicBevel {
                anchors.fill: parent
                visible: Theme.classicChrome
                raised: true
                singleLine: true
            }
        }
    }
}
