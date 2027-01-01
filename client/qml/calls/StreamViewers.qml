pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Window as QuickWindow
import driscord
import driscord as App

IconButton {
    id: root

    required property App.AvatarTint avatarTint
    required property var viewers
    readonly property var hostWindow: QuickWindow.Window.window
    readonly property int viewerCount: viewers.length

    implicitWidth: countRow.implicitWidth + 2 * Theme.space8
    implicitHeight: Theme.dp(28)
    horizontalPadding: Theme.space8
    iconColor: down ? Theme.textStrong : Theme.textOnAccent
    restColor: Theme.scrim
    hoverColor: Theme.overlayPanel
    hoverEnabled: true
    Accessible.name: qsTr("Viewers (%1)").arg(viewerCount)
    Loader {
        active: root.hovered && !viewersPopup.visible
        sourceComponent: PlainToolTip {
            parent: root
            visible: true
            text: root.Accessible.name
        }
    }
    onClicked: viewersPopup.visible ? viewersPopup.close() : viewersPopup.open()
    onVisibleChanged: if (!visible) viewersPopup.close()

    contentItem: Row {
        id: countRow
        spacing: Theme.space8
        IconBox {
            source: "qrc:/icons/eye.svg"
            color: root.iconColor
            size: Theme.dp(16)
            anchors.verticalCenter: countRow.verticalCenter
        }
        Text {
            textFormat: Text.PlainText
            text: root.viewerCount
            color: root.iconColor
            font { pixelSize: Theme.fontCaption; weight: Font.Medium }
            anchors.verticalCenter: countRow.verticalCenter
        }
    }

    Popup {
        id: viewersPopup
        objectName: "streamViewersPopup"
        enter: SurfaceEnterTransition {}
        exit: SurfaceExitTransition {}
        x: root.width - width
        y: root.height + 6
        width: 240
        height: root.hostWindow
            ? Math.min(implicitHeight, Math.max(0, root.hostWindow.height - 2 * margins))
            : implicitHeight
        margins: Theme.space8
        padding: Theme.space12
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent

        background: Rectangle {
            radius: Theme.cornerRadius(Theme.radiusSurface)
            color: Theme.popup
            border.color: Theme.popupBorder
            border.width: Theme.classicChrome ? 0 : Theme.popupOutlineWidth

            ClassicBevel {
                anchors.fill: parent
                visible: Theme.classicChrome
            }
        }

        contentItem: ColumnLayout {
            spacing: Theme.space12
            Text {
                textFormat: Text.PlainText
                text: qsTr("Viewers (%1)").arg(root.viewerCount)
                color: Theme.textStrong
                font { pixelSize: Theme.fontMd; weight: Font.DemiBold }
                Layout.fillWidth: true
            }
            Text {
                objectName: "noStreamViewers"
                visible: root.viewerCount === 0
                text: qsTr("No viewers yet")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
                Layout.fillWidth: true
            }
            ScrollView {
                id: scroll
                objectName: "streamViewersScroll"
                visible: root.viewerCount > 0
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                Layout.preferredHeight: Math.min(224, viewerRows.implicitHeight)
                clip: true
                contentWidth: availableWidth
                contentHeight: viewerRows.implicitHeight
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ScrollBar.vertical: DiscordScrollBar {
                    objectName: "streamViewersScrollBar"
                    parent: scroll
                    x: scroll.mirrored ? 0 : scroll.width - width
                    y: scroll.topPadding
                    height: scroll.availableHeight
                }

                Binding {
                    target: scroll.contentItem as Flickable
                    property: "boundsBehavior"
                    value: Flickable.DragAndOvershootBounds
                }

                Column {
                    id: viewerRows
                    width: Platform.isMobile ? scroll.availableWidth : Math.max(0, scroll.availableWidth - scroll.effectiveScrollBarWidth)
                    spacing: Theme.space8
                    Repeater {
                        model: root.viewers
                        delegate: RowLayout {
                            id: viewerRow
                            required property var modelData
                            objectName: "streamViewerRow"
                            width: viewerRows.width
                            spacing: Theme.space8
                            AvatarBox {
                                avatarTint: root.avatarTint
                                avatarUrl: viewerRow.modelData.avatarUrl
                                displayName: viewerRow.modelData.label
                                size: 28
                            }
                            SelectableLabel {
                                objectName: "streamViewerName"
                                text: viewerRow.modelData.isYou ? qsTr("%1 (you)").arg(viewerRow.modelData.label) : viewerRow.modelData.label
                                textFormat: Text.PlainText
                                color: Theme.textStrong
                                font.pixelSize: Theme.fontCaption
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }
                }
            }
        }
    }
}
