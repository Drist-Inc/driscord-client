import QtQuick
import QtQuick.Controls.Basic
import driscord

ToolButton {
    id: iconButton

    property color iconColor: Theme.textNormal
    property int   iconSize: Theme.dp(18)
    property color restColor: "transparent"
    property color hoverColor: Theme.bgHover
    property color pressedColor: Theme.bgSelected
    property int   surfaceRadius: Theme.radiusControl

    implicitWidth: Theme.controlHeightCompact
    implicitHeight: Theme.controlHeightCompact
    padding: Theme.space4

    HoverHandler { cursorShape: Qt.PointingHandCursor }

    background: Rectangle {
        radius: Theme.cornerRadius(iconButton.surfaceRadius)
        border.width: iconButton.visualFocus ? 2
            : (Theme.classicChrome && (iconButton.hovered || iconButton.down || iconButton.restColor.a > 0) ? 1 : 0)
        border.color: iconButton.visualFocus ? Theme.focusRing
            : (iconButton.down ? Theme.classicBevelOuterDark : Theme.classicBevelOuterLight)
        color: iconButton.down ? iconButton.pressedColor
             : iconButton.hovered ? iconButton.hoverColor
             : iconButton.restColor
        Behavior on color {
            enabled: !iconButton.down && !Theme.reducedMotion && !Theme.themeTransitioning
            ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
        }
    }

    icon {
        color: iconButton.iconColor
        width: iconButton.iconSize
        height: iconButton.iconSize
    }
}
