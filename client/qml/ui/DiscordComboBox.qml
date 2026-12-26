pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window as QuickWindow
import QtQuick.Controls.Basic
import driscord

ComboBox {
    id: root

    property bool compact: false
    property string enabledRole: ""
    property string tooltipRole: ""
    property string placeholderText: qsTr("Not selected")
    property var previewAt: null
    property bool popupClosing: false
    readonly property var hostWindow: QuickWindow.Window.window

    implicitHeight: compact ? Theme.space24 : Theme.controlHeight
    leftPadding: compact ? Theme.space8 : Theme.space12
    rightPadding: compact ? Theme.space24 : Theme.space32
    font.pixelSize: compact ? Theme.fontSm : Theme.fontMd
    hoverEnabled: true
    wheelEnabled: false
    WheelHandler {
        target: null
        acceptedModifiers: Qt.NoModifier
        onWheel: event => {
            if (root.count === 0 || root.popup.visible) { event.accepted = false; return }
            const previous = root.currentIndex
            if (event.angleDelta.y < 0) root.incrementCurrentIndex()
            else if (event.angleDelta.y > 0) root.decrementCurrentIndex()
            if (root.currentIndex !== previous) root.activated(root.currentIndex)
            event.accepted = true
        }
    }

    HoverHandler { cursorShape: Qt.PointingHandCursor }

    TapHandler {
        id: reopenTap
        property bool reopenAfterTap: false
        acceptedButtons: Qt.LeftButton
        onPressedChanged: if (pressed)
            reopenAfterTap = root.popupClosing
        onCanceled: reopenAfterTap = false
        onTapped: {
            const reopen = reopenAfterTap && root.contains(reopenTap.point.position)
            reopenAfterTap = false
            // ComboBox toggles by popup.visible after releasing the button.
            // A popup still fading out needs this tap to interrupt its exit.
            if (reopen)
                Qt.callLater(root.reopenPopupAfterTap)
        }
    }

    contentItem: OptionLabel {
        optionIndex: root.currentIndex
        label: root.currentIndex < 0 || root.count === 0 ? root.placeholderText : root.displayText
        color: root.currentIndex < 0 || root.count === 0 ? Theme.textMuted : root.compact ? Theme.textNormal : Theme.textStrong
        font: root.font
    }
    indicator: IconBox {
        readonly property real classicButtonWidth: root.compact ? Theme.space16 + Theme.space4 : Theme.space24 + Theme.space4
        x: Theme.classicChrome
            ? root.width - 2 - (classicButtonWidth + width) / 2
            : root.width - width - (root.compact ? Theme.space8 : Theme.space12)
        anchors.verticalCenter: parent.verticalCenter
        source: "qrc:/icons/chevron-down.svg"
        color: Theme.classicChrome ? Theme.textStrong : (root.compact ? Theme.textDim : Theme.textMuted)
        size: root.compact ? Theme.space12 : Theme.space16
    }
    background: Rectangle {
        radius: Theme.cornerRadius(Theme.radiusControl)
        color: Theme.classicChrome ? Theme.classicFieldBg
             : root.compact && root.hovered ? Theme.bgSelected : Theme.bgTertiary
        border.width: !Theme.classicChrome && (root.compact || root.activeFocus) ? 1 : 0
        border.color: root.compact && !root.activeFocus ? Theme.bgSelected : Theme.focusRing

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: false
            focused: root.activeFocus
        }

        Rectangle {
            visible: Theme.classicChrome
            anchors {
                right: parent.right
                top: parent.top
                bottom: parent.bottom
                margins: 2
            }
            width: root.compact ? Theme.space16 + Theme.space4 : Theme.space24 + Theme.space4
            color: root.down ? Theme.bgSelected : root.hovered ? Theme.neutralHover : Theme.neutral

            ClassicBevel {
                anchors.fill: parent
                raised: !root.down && !root.popup.visible
            }
        }
    }
    delegate: ItemDelegate {
        id: itemDelegate
        required property var modelData
        required property int index
        width: root.popup.availableWidth
        height: root.compact ? Theme.memberHeight : Theme.controlHeightCompact
        leftPadding: root.compact ? Theme.space8 : Theme.space12
        highlighted: root.highlightedIndex === index
        hoverEnabled: true
        enabled: root.enabledRole === "" || itemDelegate.modelData[root.enabledRole] !== false
        readonly property string tooltipText: root.tooltipRole === "" ? "" : (itemDelegate.modelData[root.tooltipRole] || "")
        Accessible.name: root.itemText(itemDelegate.modelData)
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        Loader {
            active: itemDelegate.hovered && itemDelegate.tooltipText !== ""
            sourceComponent: PlainToolTip {
                objectName: "comboItemTooltip"
                parent: itemDelegate
                visible: true
                text: itemDelegate.tooltipText
            }
        }
        contentItem: OptionLabel {
            optionIndex: itemDelegate.index
            label: root.itemText(itemDelegate.modelData)
            color: itemDelegate.enabled ? Theme.textNormal : Theme.textMuted
            font.pixelSize: root.compact ? Theme.fontSm : Theme.fontBody
        }
        background: Rectangle {
            color: itemDelegate.highlighted ? Theme.bgSelected : "transparent"
            radius: Theme.cornerRadius(Theme.radiusControl)
        }
    }
    popup: Popup {
        id: dropdown
        onAboutToShow: root.popupClosing = false
        onAboutToHide: root.popupClosing = true
        onClosed: root.popupClosing = false
        y: root.height + Theme.space4
        width: root.width
        padding: Theme.space4
        topMargin: Theme.space8
        bottomMargin: Theme.space8
        implicitHeight: contentItem.implicitHeight + 2 * padding
        height: root.hostWindow
            ? Math.min(implicitHeight, 320, Math.max(0, root.hostWindow.height - topMargin - bottomMargin))
            : Math.min(implicitHeight, 320)
        enter: SurfaceEnterTransition {}
        exit: SurfaceExitTransition {}
        contentItem: ListView {
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            implicitHeight: contentHeight
            model: root.popup.visible ? root.delegateModel : null
            currentIndex: root.highlightedIndex
            ScrollBar.vertical: DiscordScrollBar { thin: true }
        }
        background: Rectangle {
            color: root.compact ? Theme.bgSecondary : Theme.popup
            radius: Theme.cornerRadius(Theme.radiusSurface)
            border.color: Theme.popupBorder
            border.width: Theme.classicChrome ? 0 : Theme.popupOutlineWidth

            ClassicBevel {
                anchors.fill: parent
                visible: Theme.classicChrome
                raised: true
            }
        }
    }

    component OptionLabel: Text {
        id: optionLabel
        required property int optionIndex
        required property string label
        readonly property var preview: root.previewAt && optionIndex >= 0 ? root.previewAt(optionIndex) : null

        text: preview?.text ?? label
        textFormat: Text.PlainText
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight

        Binding {
            target: optionLabel
            property: "font.family"
            when: !!optionLabel.preview?.family
            value: optionLabel.preview?.family ?? ""
        }
        Binding {
            target: optionLabel
            property: "font.letterSpacing"
            when: optionLabel.preview !== null
            value: optionLabel.preview?.letterSpacing ?? 0
        }
    }

    function reopenPopupAfterTap() {
        if (root.enabled && root.visible)
            dropdown.open()
    }

    function itemText(item) {
        return root.textRole !== "" ? item[root.textRole] : item
    }
}
