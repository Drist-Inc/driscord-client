import QtQuick
import QtQuick.Controls.Basic
import driscord

TextField {
    id: root

    implicitHeight: Theme.controlHeight
    leftPadding: Theme.space12
    rightPadding: Theme.space12
    color: Theme.textStrong
    placeholderTextColor: Theme.textDim
    selectionColor: Theme.brand
    selectedTextColor: Theme.textOnAccent
    font.pixelSize: Theme.fontMd

    background: Rectangle {
        radius: Theme.cornerRadius(Theme.radiusControl)
        color: Theme.classicChrome ? Theme.classicFieldBg : Theme.bgTertiary
        border.width: !Theme.classicChrome && root.activeFocus ? 1 : 0
        border.color: Theme.focusRing

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: false
            focused: root.activeFocus
        }
    }
}
