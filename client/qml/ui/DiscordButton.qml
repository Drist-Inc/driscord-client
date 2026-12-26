import QtQuick
import QtQuick.Controls.Basic
import driscord

Button {
    id: root

    property string variant: "neutral"
    property bool compact: false
    property bool touch: false
    property color textColor: variant === "danger" ? Theme.dangerText
        : variant === "primary" ? Theme.textOnAccent
        : variant === "secondary" && !(hovered && !down) ? Theme.textNormal
        : Theme.textStrong

    implicitHeight: touch ? Math.max(Theme.touchTarget, implicitContentHeight + Theme.space12)
        : compact ? Theme.controlHeightCompact : Theme.controlHeight
    leftPadding: compact ? Theme.space12 : Theme.space16
    rightPadding: leftPadding
    hoverEnabled: true

    contentItem: Text {
        textFormat: Text.PlainText
        text: root.text
        font: root.font
        color: root.enabled ? root.textColor : Theme.textFaint
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        wrapMode: root.touch ? Text.Wrap : Text.NoWrap
        elide: Text.ElideRight
        transform: Translate {
            x: Theme.classicChrome && root.down ? 1 : 0
            y: Theme.classicChrome && root.down ? 1 : 0
        }
    }

    background: Rectangle {
        radius: Theme.cornerRadius(Theme.radiusControl)
        color: {
            if (!root.enabled)
                return Theme.classicChrome ? Theme.neutral
                    : (Theme.paletteMode === "contrast" ? Theme.bgHover : Theme.divider)
            switch (root.variant) {
            case "secondary":
                return root.down ? Theme.bgHover : root.hovered ? Theme.neutral : "transparent"
            case "neutral":
                return root.down ? Theme.bgSelected : root.hovered ? Theme.neutralHover : Theme.neutral
            case "danger":
                return root.down ? Theme.bgSelected : root.hovered ? Theme.neutralHover : Theme.neutral
            case "primary":
                return root.down ? Theme.brandActive : root.hovered ? Theme.brandHover : Theme.brand
            default:
                return root.down ? Theme.bgSelected : root.hovered ? Theme.neutralHover : Theme.neutral
            }
        }
        border.width: root.visualFocus ? 1 : 0
        border.color: root.visualFocus ? Theme.focusRing : "transparent"
        Behavior on color {
            enabled: !root.down && !Theme.reducedMotion && !Theme.themeTransitioning
            ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
        }
        Behavior on border.color {
            enabled: !root.down && !Theme.reducedMotion && !Theme.themeTransitioning
            ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard }
        }

        ClassicBevel {
            anchors {
                fill: parent
                margins: Theme.classicHalfLife && root.variant === "primary" && root.enabled ? 1 : 0
            }
            visible: Theme.classicChrome && (root.variant !== "secondary" || root.hovered || root.down || root.visualFocus)
            raised: !root.down
            focused: root.visualFocus
        }

        // Authentic VGUI default-button 1px BorderSelection outline (like CS 1.6 "Next >" / "Connect").
        Rectangle {
            anchors.fill: parent
            visible: Theme.classicHalfLife && root.variant === "primary" && root.enabled
            color: "transparent"
            border.width: 1
            border.color: Theme.dropShadow
        }
    }

    font.pixelSize: compact ? Theme.fontBody : Theme.fontMd
    font.weight: Font.DemiBold

    HoverHandler { cursorShape: Qt.PointingHandCursor }
}
