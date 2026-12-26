pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord

RadioButton {
    id: radio
    Layout.fillWidth: true
    Layout.minimumWidth: 0
    implicitHeight: Platform.isMobile ? Theme.touchTarget : Theme.controlHeightCompact
    padding: 0
    leftPadding: indicator.width + Theme.space12
    hoverEnabled: true
    font.pixelSize: Theme.fontMd
    Accessible.name: text
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    indicator: Rectangle {
        width: Theme.dp(18)
        height: width
        radius: width / 2
        y: (radio.height - height) / 2
        color: "transparent"
        border.width: Theme.dp(2)
        border.color: radio.checked ? Theme.brand : Theme.textMuted
        Rectangle {
            anchors.centerIn: parent
            width: Theme.dp(10)
            height: width
            radius: width / 2
            visible: radio.checked
            color: Theme.brand
        }
    }
    contentItem: Text {
        textFormat: Text.PlainText
        text: radio.text
        color: !radio.enabled ? Theme.textMuted : radio.checked || radio.hovered ? Theme.textStrong : Theme.textNormal
        font: radio.font
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        color: "transparent"
        radius: Theme.cornerRadius(Theme.radiusControl)
        border.width: radio.visualFocus ? 1 : 0
        border.color: Theme.focusRing
    }
}
