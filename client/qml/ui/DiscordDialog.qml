pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord

Dialog {
    id: root

    property string acceptText: ""
    property string rejectText: ""
    property string headerCloseText: ""
    property Component headerLeading: null
    property string acceptVariant: "primary"
    property bool acceptEnabled: true
    property bool rejectEnabled: true
    property bool acceptKeepsOpen: false
    property string acceptObjectName: ""
    property real acceptMinimumWidth: 0
    property Component footerLeading: null
    property real preferredWidth: root.implicitWidth
    property real preferredHeight: root.implicitHeight
    property bool constrainHeightToOverlay: false
    readonly property bool borderlessPalette: Theme.popupOutlineWidth === 0
    readonly property color surfaceColor: root.borderlessPalette ? Theme.popup : Theme.bgPrimary

    signal acceptAction

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Overlay.overlay
        ? Math.max(1, Math.min(root.preferredWidth, Overlay.overlay.width - Theme.space16)) : root.preferredWidth
    height: (Platform.isMobile || root.constrainHeightToOverlay) && Overlay.overlay
        ? Math.max(1, Math.min(root.preferredHeight, Overlay.overlay.height - Theme.space16)) : root.preferredHeight
    padding: Platform.isMobile ? Theme.space16 : Theme.space24
    topPadding: Theme.space16
    bottomPadding: Theme.space16
    closePolicy: Popup.CloseOnEscape
    margins: Platform.isMobile ? Theme.space8 : -1
    enter: SurfaceEnterTransition {}
    exit: SurfaceExitTransition {}
    background: Rectangle {
        color: Theme.classicChrome ? Theme.bgSecondary : root.surfaceColor
        radius: Theme.cornerRadius(Theme.radiusSurface)
        border.color: Theme.popupBorder
        border.width: Theme.classicChrome ? 0 : Theme.popupOutlineWidth

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: true
        }
    }
    header: Rectangle {
        implicitHeight: Theme.classicChrome ? Theme.controlHeightCompact + Theme.space8 : Theme.headerHeight + Theme.space8
        color: Theme.classicChrome ? "transparent" : root.surfaceColor
        radius: Theme.cornerRadius(Theme.radiusSurface)
        bottomLeftRadius: 0
        bottomRightRadius: 0

        Rectangle {
            visible: Theme.classicChrome
            anchors {
                fill: parent
                leftMargin: 3
                rightMargin: 3
                topMargin: 3
                bottomMargin: 2
            }
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: Theme.classicTitleStart }
                GradientStop { position: 1.0; color: Theme.classicTitleEnd }
            }
        }

        Text {
            textFormat: Text.PlainText
            leftPadding: leadingHeader.active ? Theme.space8 : (Theme.classicChrome ? Theme.space12 : root.padding)
            rightPadding: headerCloseButton.visible ? Theme.space8 : (Theme.classicChrome ? Theme.space12 : root.padding)
            text: root.title
            color: Theme.classicChrome ? Theme.classicTitleText : Theme.textStrong
            elide: Text.ElideRight
            anchors {
                left: leadingHeader.active ? leadingHeader.right : parent.left
                right: headerCloseButton.visible ? headerCloseButton.left : parent.right
                verticalCenter: parent.verticalCenter
            }
            font { pixelSize: Theme.classicChrome ? Theme.fontMd : Theme.fontTitle; weight: Theme.classicChrome ? Font.Bold : Font.DemiBold }
        }
        Loader {
            id: leadingHeader
            active: root.headerLeading !== null
            sourceComponent: root.headerLeading
            anchors {
                left: parent.left
                leftMargin: Theme.classicChrome ? Theme.space8 : Theme.space16
                verticalCenter: parent.verticalCenter
            }
        }
        IconButton {
            id: headerCloseButton
            objectName: "dialogHeaderCloseButton"
            visible: root.headerCloseText !== ""
            enabled: root.rejectEnabled
            icon.source: "qrc:/icons/x.svg"
            iconColor: Theme.classicChrome ? Theme.textStrong : Theme.textNormal
            restColor: Theme.classicChrome ? Theme.neutral : "transparent"
            hoverColor: Theme.classicChrome ? Theme.neutralHover : Theme.bgHover
            implicitWidth: Theme.classicChrome ? Theme.space24 : Theme.controlHeightCompact
            implicitHeight: Theme.classicChrome ? Theme.space24 : Theme.controlHeightCompact
            iconSize: Theme.classicChrome ? Theme.space12 + Theme.space2 : Theme.dp(18)
            Accessible.name: root.headerCloseText
            Loader {
                active: headerCloseButton.hovered && root.headerCloseText !== ""
                sourceComponent: PlainToolTip {
                    parent: headerCloseButton
                    visible: true
                    text: root.headerCloseText
                }
            }
            anchors {
                right: parent.right
                rightMargin: Theme.classicChrome ? Theme.space8 : Theme.space16
                verticalCenter: parent.verticalCenter
            }
            onClicked: root.reject()
        }
        Divider {
            visible: !Theme.classicChrome
            anchors {
                left: parent.left; right: parent.right; bottom: parent.bottom
                leftMargin: root.padding; rightMargin: root.padding
            }
        }
    }
    footer: DialogButtonBox {
        id: buttonBox
        visible: root.acceptText !== ""
        leftPadding: root.padding + (leadingFooter.active ? leadingFooter.implicitWidth + Theme.space8 : 0)
        rightPadding: root.padding
        topPadding: Theme.space12
        bottomPadding: Theme.space12
        spacing: Theme.space8
        background: Rectangle {
            implicitHeight: leadingFooter.implicitHeight + 2 * Theme.space12
            color: Theme.classicChrome ? "transparent" : (root.borderlessPalette ? root.surfaceColor : Theme.bgSecondary)
            radius: Theme.cornerRadius(Theme.radiusSurface)
            topLeftRadius: 0
            topRightRadius: 0

            Rectangle {
                visible: Theme.classicChrome
                anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 3; rightMargin: 3 }
                height: 1
                color: Theme.classicBevelInnerDark
            }
            Rectangle {
                visible: Theme.classicChrome && !Theme.classicHalfLife
                anchors { left: parent.left; right: parent.right; top: parent.top; topMargin: 1; leftMargin: 3; rightMargin: 3 }
                height: 1
                color: Theme.classicBevelOuterLight
            }

            Loader {
                id: leadingFooter
                active: root.footerLeading !== null
                sourceComponent: root.footerLeading
                anchors {
                    left: parent.left
                    leftMargin: root.padding
                    verticalCenter: parent.verticalCenter
                }
            }
        }
        ActionButton {
            objectName: root.acceptObjectName
            text: root.acceptText
            variant: root.acceptVariant
            enabled: root.acceptEnabled
            implicitWidth: Math.max(implicitContentWidth + leftPadding + rightPadding, root.acceptMinimumWidth)
            DialogButtonBox.buttonRole: root.acceptKeepsOpen ? DialogButtonBox.ActionRole : DialogButtonBox.AcceptRole
        }
        onClicked: button => {
            if (root.acceptKeepsOpen && button.DialogButtonBox.buttonRole === DialogButtonBox.ActionRole)
                root.acceptAction();
        }
    }

    Overlay.modal: Rectangle {
        color: Theme.modalScrim
        Behavior on opacity { NumberAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
    }

    Component.onCompleted: {
        if (root.rejectText !== "")
            buttonBox.insertItem(0, rejectButton.createObject(buttonBox))
    }

    component ActionButton: DiscordButton {
        touch: Platform.isMobile
        leftPadding: touch ? Theme.space8 : Theme.space16
        implicitHeight: touch ? Theme.touchTarget : Theme.controlHeight
    }

    Component {
        id: rejectButton
        ActionButton {
            text: root.rejectText
            enabled: root.rejectEnabled
            variant: "neutral"
            DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
        }
    }
}
