pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

QtObject {
    id: root
    required property SettingsSearchSession session
    required property App.SettingsSearchEntry entry
    required property Item targetItem
    required property Item viewport
    property Item focusItem
    property Item captionItem
    property list<CollapsibleSection> groups
    property bool highlighted: false
    property string registeredKey: ""
    property SettingsSearchSession registeredSession
    property bool complete: false
    property bool revealing: false

    property App.SettingsSearchViewport helper: App.SettingsSearchViewport {}
    property Rectangle highlight: Rectangle {
        parent: root.viewport
        visible: root.highlighted
        color: "transparent"
        radius: Theme.radiusControl
        border.width: 1
        border.color: Theme.focusRing
        z: 1
    }
    property Timer highlightTimer: Timer {
        interval: Theme.animAttentionHold + Theme.animAttentionFade
        onTriggered: root.highlighted = false
    }
    property Connections targetConnections: Connections {
        target: root.targetItem
        function onVisibleChanged() { root.retry(); }
        function onXChanged() { root.retry(); }
        function onYChanged() { root.retry(); }
        function onWidthChanged() { root.retry(); }
        function onHeightChanged() { root.retry(); }
        function onParentChanged() { root.retry(); }
    }
    property Connections viewportConnections: Connections {
        target: root.viewport
        ignoreUnknownSignals: true
        function onVisibleChanged() { root.retry(); }
        function onWidthChanged() { root.retry(); }
        function onHeightChanged() { root.retry(); }
        function onContentHeightChanged() { root.retry(); }
        function onContentYChanged() { root.updateHighlight(); }
    }
    property Connections captionConnections: Connections {
        target: root.captionItem
        function onVisibleChanged() { root.retry(); }
        function onXChanged() { root.retry(); }
        function onYChanged() { root.retry(); }
        function onWidthChanged() { root.retry(); }
        function onHeightChanged() { root.retry(); }
        function onParentChanged() { root.retry(); }
    }
    property Connections entryConnections: Connections {
        target: root.entry
        function onMetadataChanged() { root.register(); }
    }

    function register() {
        if (!root.complete)
            return;
        if (root.registeredSession)
            root.registeredSession.unregisterAnchor(root.registeredKey, root);
        root.registeredSession = root.session;
        root.registeredKey = root.entry ? root.entry.key : "";
        if (root.registeredSession && root.registeredKey)
            root.registeredSession.registerAnchor(root.registeredKey, root);
    }
    function retry() {
        root.updateHighlight();
        if (root.complete && !root.revealing && root.session.pendingKey === root.registeredKey
            && root.session.mode === SettingsSearchSession.Revealing)
            root.session.retryReveal();
    }
    function updateHighlight() {
        if (root.targetItem && root.viewport) {
            const point = root.targetItem.mapToItem(root.viewport, 0, 0);
            root.highlight.x = point.x;
            root.highlight.y = point.y;
            root.highlight.width = root.targetItem.width;
            root.highlight.height = root.targetItem.height;
            if (root.captionItem) {
                const caption = root.captionItem.mapToItem(root.viewport, 0, 0);
                const right = Math.max(point.x + root.targetItem.width, caption.x + root.captionItem.width);
                const bottom = Math.max(point.y + root.targetItem.height, caption.y + root.captionItem.height);
                root.highlight.x = Math.min(point.x, caption.x);
                root.highlight.y = Math.min(point.y, caption.y);
                root.highlight.width = right - root.highlight.x;
                root.highlight.height = bottom - root.highlight.y;
            }
        }
    }
    function reveal(): bool {
        if (root.revealing || !root.entry || !root.entry.included)
            return false;
        const requestSession = root.session;
        const requestGeneration = requestSession.generation;
        const requestKey = root.entry.key;
        const requestEntry = root.entry;
        const requestAvailability = requestEntry.availability;
        const requestReason = requestEntry.disabledReason;
        const currentRequest = () => requestSession.isCurrentReveal(requestGeneration, requestKey, requestEntry, root);
        root.revealing = true;
        for (const group of root.groups) {
            group.expanded = true;
            if (!currentRequest()) {
                root.revealing = false;
                return false;
            }
        }
        const revealed = root.helper.reveal(root.targetItem, root.viewport, null, root.captionItem);
        let current = currentRequest() && revealed;
        if (current) {
            const focus = root.entry.availability === App.SettingsSearchEntry.Available ? root.focusItem : null;
            if (focus && focus.enabled && focus.visible) {
                focus.forceActiveFocus(Qt.OtherFocusReason);
                current = currentRequest();
            }
            if (current && root.entry.availability === App.SettingsSearchEntry.Disabled
                && root.focusItem && root.focusItem.activeFocus) {
                root.viewport.forceActiveFocus(Qt.OtherFocusReason);
                current = currentRequest();
            }
            if (current && (root.entry.availability !== requestAvailability || root.entry.disabledReason !== requestReason)) {
                // Settle the current inline reason after scroll/focus callbacks changed editability.
                const settled = root.helper.reveal(root.targetItem, root.viewport, null, root.captionItem);
                current = currentRequest() && settled;
            }
        }
        if (current) {
            root.updateHighlight();
            root.highlighted = true;
            root.highlightTimer.restart();
        }
        root.revealing = false;
        return current;
    }
    onSessionChanged: root.register()
    onEntryChanged: root.register()
    Component.onCompleted: {
        root.complete = true;
        root.register();
    }
    Component.onDestruction: {
        if (root.registeredSession && root.registeredSession.active)
            root.registeredSession.unregisterAnchor(root.registeredKey, root);
    }
}
