import QtQuick
import QtQuick.Controls.Basic
import driscord

CheckBox {
    id: root

    padding: 0
    opacity: enabled ? 1 : 0.5

    HoverHandler { cursorShape: Qt.PointingHandCursor }

    indicator: Rectangle {
        implicitWidth: Theme.space24
        implicitHeight: implicitWidth
        radius: Theme.cornerRadius(Theme.radiusSmall)
        color: Theme.classicChrome ? Theme.classicFieldBg
             : root.checked ? Theme.green : Theme.bgSecondary
        border.width: Theme.classicChrome ? 0 : 1
        border.color: root.checked ? Theme.green : Theme.textFaint

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: false
        }

        IconBox {
            anchors.centerIn: parent
            source: "qrc:/icons/check.svg"
            size: Theme.space16
            color: Theme.classicChrome
                ? (Theme.classicHalfLife ? Theme.classicLedOn : Theme.textStrong)
                : Theme.textOnAccent
            visible: root.checked
        }
    }
}
