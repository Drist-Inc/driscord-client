import QtQuick
import QtQuick as Quick
import QtQuick.Templates as T
import driscord

// Thin lists show a bare thumb while the bar is used or `revealed` (the
// list is hovered); the regular bar keeps a track and shows whenever the
// content overflows, like Discord's settings panes.
T.ScrollBar {
    id: root

    // Touch scrolling uses the existing edge inset, without shifting the viewport.
    property bool mobile: Platform.isMobile
    property bool thin: mobile && orientation === Qt.Vertical
    property bool revealed: false
    property bool wheelDriving: false

    readonly property T.ScrollView scrollView: (root.parent as T.ScrollView)
        || (root.parent ? root.parent.parent as T.ScrollView : null)
    readonly property Flickable scrollTarget: (root.parent as Flickable)
        || (root.scrollView ? root.scrollView.contentItem as Flickable : null)
    readonly property ListView listView: root.scrollTarget as ListView
    readonly property real wheelDeceleration: 2 * Quick.Application.styleHints.wheelScrollLines * 24
        / Math.pow(Theme.scrollDuration / 1000, 2)

    onScrollTargetChanged: root.wheelDriving = false

    Connections {
        target: root.scrollTarget
        function onMovementEnded() { root.wheelDriving = false }
        function onDraggingChanged() {
            if (root.scrollTarget.dragging)
                root.wheelDriving = false
        }
    }

    readonly property bool overflowing: root.size < 1.0
    readonly property bool reservesSpace: root.overflowing && !root.mobile
    readonly property bool shown: root.policy === T.ScrollBar.AlwaysOn
        || (root.overflowing && (!root.thin || root.active || root.revealed))

    implicitWidth: Math.max(implicitBackgroundWidth + leftInset + rightInset,
                            implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(implicitBackgroundHeight + topInset + bottomInset,
                             implicitContentHeight + topPadding + bottomPadding)

    padding: root.thin ? 2 : 3
    interactive: !root.mobile
    z: 2
    visible: root.policy !== T.ScrollBar.AlwaysOff
    minimumSize: 0.08

    Binding {
        target: root.scrollTarget ? root.scrollTarget.contentItem : null
        property: "z"
        value: 1
        when: root.scrollTarget !== null
        restoreMode: Binding.RestoreBindingOrValue
    }

    Binding {
        target: root.scrollTarget
        property: "flickDeceleration"
        value: root.wheelDeceleration
        when: root.scrollTarget !== null && root.wheelDriving
        restoreMode: Binding.RestoreBindingOrValue
    }

    MouseArea {
        parent: root.scrollTarget
        anchors.fill: parent
        acceptedButtons: Qt.NoButton
        scrollGestureEnabled: false
        enabled: root.scrollTarget !== null && root.enabled
            && (root.scrollView ? root.scrollView.wheelEnabled : root.scrollTarget.interactive)

        onWheel: event => {
            const flickable = root.scrollTarget;
            const horizontal = root.orientation === Qt.Horizontal;
            const horizontalOnly = flickable.flickableDirection === Flickable.HorizontalFlick
                || (root.listView !== null && root.listView.orientation === ListView.Horizontal);
            const shifted = (event.modifiers & Qt.ShiftModifier) !== 0;
            const delta = horizontal ? event.angleDelta.x || (horizontalOnly || shifted ? event.angleDelta.y : 0)
                                     : shifted ? 0 : event.angleDelta.y;
            if (event.pixelDelta.x !== 0 || event.pixelDelta.y !== 0 || delta === 0
                    || (event.modifiers & Qt.ControlModifier) || flickable.flickDeceleration <= 0) {
                if (event.pixelDelta.x !== 0 || event.pixelDelta.y !== 0)
                    root.wheelDriving = false;
                event.accepted = false;
                return;
            }

            root.wheelDriving = true;
            const direction = Math.sign(delta);
            const lineHeight = 24;
            const step = Math.abs(delta) / 120 * Quick.Application.styleHints.wheelScrollLines * lineHeight;
            const reversed = root.listView !== null && (horizontal
                ? root.listView.effectiveLayoutDirection === Qt.RightToLeft
                : root.listView.verticalLayoutDirection === ListView.BottomToTop);
            const start = horizontal ? flickable.originX - flickable.leftMargin : flickable.originY - flickable.topMargin;
            const end = horizontal ? flickable.originX + flickable.contentWidth - flickable.width + flickable.rightMargin
                                   : flickable.originY + flickable.contentHeight - flickable.height + flickable.bottomMargin;
            const minimum = reversed ? Math.min(start, end) : start;
            const maximum = reversed ? end : Math.max(start, end);
            const position = horizontal ? flickable.contentX : flickable.contentY;
            const currentVelocity = horizontal ? flickable.horizontalVelocity : flickable.verticalVelocity;
            const flicking = horizontal ? flickable.flickingHorizontally : flickable.flickingVertically;
            const distance = direction > 0 ? position - minimum : maximum - position;
            const velocity = flicking && distance > 0 ? Math.max(0, -direction * currentVelocity) : 0;
            const remaining = velocity * velocity / (2 * flickable.flickDeceleration);
            const travel = Math.max(0, Math.min(step + remaining, distance + lineHeight));
            if (travel === 0) {
                flickable.returnToBounds();
                if (!flickable.moving)
                    root.wheelDriving = false;
                event.accepted = true;
                return;
            }
            const speed = Math.min(flickable.maximumFlickVelocity,
                                   Math.sqrt(2 * flickable.flickDeceleration * travel));
            flickable.flick(horizontal ? direction * speed : 0, horizontal ? 0 : direction * speed);
            if (!flickable.moving)
                root.wheelDriving = false;
            event.accepted = true;
        }
    }

    contentItem: Rectangle {
        implicitWidth: root.thin ? 4 : 8
        implicitHeight: root.thin ? 4 : 8
        radius: Theme.cornerRadius(Math.min(width, height) / 2)
        color: Theme.scrollThumb
        opacity: root.shown ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: !root.pressed
            singleLine: root.thin
        }
    }

    background: Rectangle {
        visible: !root.thin
        implicitWidth: 14
        implicitHeight: 14
        radius: Theme.cornerRadius(width / 2)
        color: Theme.scrollTrack
        opacity: root.shown ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
    }
}
