pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord

Rectangle {
    id: root

    property string tagText: ""
    property string icon: "shield"
    property color tagColor: Theme.brand
    property string serverName: ""
    readonly property real visualScale: 0.85
    implicitWidth: badge.implicitWidth + Theme.space8 * visualScale
    implicitHeight: (Theme.controlHeightCompact - Theme.space8) * visualScale
    baselineOffset: badge.y + badgeText.y + badgeText.baselineOffset
    radius: Theme.radiusSmall * visualScale
    color: Theme.serverTagBackground(root.tagColor)
    border.width: 1
    border.color: Theme.serverTagBorder(root.tagColor)
    Accessible.role: Accessible.StaticText
    Accessible.name: root.serverName !== "" ? root.tagText + ", " + root.serverName : root.tagText

    RowLayout {
        id: badge
        anchors.centerIn: parent
        spacing: Theme.space4 * root.visualScale

        ServerTagIcon {
            objectName: "serverTagIcon"
            visible: root.icon !== ""
            icon: root.icon
            color: root.tagColor
            size: Math.round(16 * root.visualScale)
        }
        Text {
            id: badgeText
            objectName: "serverTagText"
            text: root.tagText
            color: root.tagColor
            textFormat: Text.PlainText
            font { pixelSize: Theme.fontCaption * root.visualScale; weight: Font.DemiBold }
        }
    }

    HoverHandler { id: hover }
    Loader {
        active: hover.hovered && root.serverName !== ""
        sourceComponent: ToolTip {
            objectName: "serverTagTooltip"
            parent: root
            enter: SurfaceEnterTransition {}
            exit: SurfaceExitTransition {}
            visible: true
            text: root.serverName
            contentItem: Text {
                objectName: "serverTagTooltipText"
                text: root.serverName
                textFormat: Text.PlainText
                color: Theme.textNormal
                font.pixelSize: Theme.fontCaption
                wrapMode: Text.Wrap
            }
        }
    }
}
