import QtQuick
import driscord

// ListView changes its offscreen height estimate as different rows enter view.
// Keep a size estimate, and locate the thumb using visible row indices and
// fractions within those rows instead of the changing native extent.
DiscordScrollBar {
    id: root

    required property ListView view
    property real estimatedHeight: 0
    property bool sizeDirty: true
    property int metricsRevision: 0
    property bool positioning: false
    property real lastFraction: 0
    // Qt clamps position before emitting sizeChanged. That clamp is not input.
    property real notifiedSize: 1

    readonly property real nativeSize: root.view.visibleArea.heightRatio
    readonly property real nativePosition: root.view.visibleArea.yPosition
    readonly property bool reversed: root.view.verticalLayoutDirection === ListView.BottomToTop
    readonly property Item leadingItem: root.reversed ? root.view.footerItem : root.view.headerItem
    readonly property Item trailingItem: root.reversed ? root.view.headerItem : root.view.footerItem
    readonly property real leadingHeight: root.view.topMargin + (root.leadingItem ? root.leadingItem.height : 0)
    readonly property real trailingHeight: root.view.bottomMargin + (root.trailingItem ? root.trailingItem.height : 0)
    readonly property int leadingRows: root.leadingHeight > 0 ? 1 : 0
    readonly property int trailingRows: root.trailingHeight > 0 ? 1 : 0
    readonly property int totalRows: root.view.count + root.leadingRows + root.trailingRows
    readonly property var metrics: {
        if (root.mobile)
            return null;
        root.metricsRevision;
        return root.viewportMetrics(root.view.contentY);
    }
    // The transient touch indicator never seeks, so it needs no row lookups.
    readonly property real displayedPosition: root.mobile ? root.nativePosition : root.nativeSize < 1
        ? (root.metrics ? root.metrics.fraction : root.lastFraction) * (1 - root.size) : 0

    parent: root.view
    anchors { top: parent.top; bottom: parent.bottom; right: parent.right }
    orientation: Qt.Vertical
    active: root.view.moving || root.pressed || root.hovered
    size: root.mobile ? root.nativeSize : root.estimatedHeight > 0 ? Math.min(1, root.view.height / root.estimatedHeight) : 1

    function refreshSize() {
        if (root.mobile || root.pressed || root.view.moving || !root.sizeDirty)
            return;
        root.view.forceLayout();
        root.estimatedHeight = root.view.contentHeight + root.view.topMargin + root.view.bottomMargin;
    }

    function invalidateSize() {
        if (root.mobile)
            return;
        root.sizeDirty = true;
        root.metricsRevision++;
        Qt.callLater(root.refreshSize);
    }

    function rowPoint(y, bottom) {
        const firstIndex = root.reversed ? root.view.count - 1 : 0;
        const lastIndex = root.reversed ? 0 : root.view.count - 1;
        const first = root.view.itemAtIndex(firstIndex);
        const last = root.view.itemAtIndex(lastIndex);
        const firstY = first ? first.y : root.leadingItem ? root.leadingItem.y + root.leadingItem.height : 0;
        const lastY = last ? last.y + last.height : root.trailingItem ? root.trailingItem.y : firstY;
        // Each nonempty edge section occupies one logical row. This includes
        // the history introduction above a BottomToTop message list.
        if (root.leadingRows && y <= firstY)
            return { coordinate: 1 + (y - firstY) / root.leadingHeight, height: root.leadingHeight };
        if (root.trailingRows && y >= lastY)
            return { coordinate: root.leadingRows + root.view.count + (y - lastY) / root.trailingHeight,
                     height: root.trailingHeight };
        const sampleY = y + (bottom ? -0.001 : 0.001);
        const index = root.view.indexAt(root.view.contentX + root.view.width / 2, sampleY);
        let item = index >= 0 ? root.view.itemAtIndex(index) : null;
        let physicalIndex = root.reversed ? root.view.count - index - 1 : index;
        if (!item) {
            if (first && y <= first.y) {
                item = first;
                physicalIndex = 0;
            } else if (last && y >= last.y + last.height) {
                item = last;
                physicalIndex = root.view.count - 1;
            }
        }
        if (!item || item.height <= 0)
            return null;
        return { coordinate: root.leadingRows + physicalIndex + (y - item.y) / item.height, height: item.height };
    }

    function viewportMetrics(y) {
        const top = root.rowPoint(y, false);
        const bottom = root.rowPoint(y + root.view.height, true);
        if (!top || !bottom)
            return null;
        // For visible logical coordinates t..b, t / (n - b + t) reaches
        // both bounds smoothly even when the number of visible rows changes.
        const range = root.totalRows - bottom.coordinate + top.coordinate;
        return range > 0 ? { top, bottom, range, fraction: top.coordinate / range } : null;
    }

    function boundedY(y) {
        if (root.nativeSize <= 0)
            return root.view.contentY;
        const extent = root.view.height / root.nativeSize;
        const first = root.view.contentY - root.nativePosition * extent;
        return Math.max(first, Math.min(first + Math.max(0, extent - root.view.height), y));
    }

    function positionAtCoordinate(coordinate) {
        if (root.leadingRows && coordinate < 1) {
            if (root.reversed)
                root.view.positionViewAtEnd();
            else
                root.view.positionViewAtBeginning();
            root.view.forceLayout();
            const firstIndex = root.reversed ? root.view.count - 1 : 0;
            const first = root.view.itemAtIndex(firstIndex);
            const end = first ? first.y : root.leadingItem ? root.leadingItem.y + root.leadingItem.height : 0;
            root.view.contentY = root.boundedY(end + (coordinate - 1) * root.leadingHeight);
            root.view.forceLayout();
            return;
        }
        if (root.trailingRows && coordinate >= root.leadingRows + root.view.count) {
            if (root.reversed)
                root.view.positionViewAtBeginning();
            else
                root.view.positionViewAtEnd();
            root.view.forceLayout();
            const lastIndex = root.reversed ? 0 : root.view.count - 1;
            const last = root.view.itemAtIndex(lastIndex);
            const start = last ? last.y + last.height : root.trailingItem ? root.trailingItem.y : 0;
            root.view.contentY = root.boundedY(start + (coordinate - root.leadingRows - root.view.count) * root.trailingHeight);
            root.view.forceLayout();
            return;
        }
        const rowCoordinate = coordinate - root.leadingRows;
        const physicalIndex = Math.max(0, Math.min(root.view.count - 1, Math.floor(rowCoordinate)));
        const index = root.reversed ? root.view.count - physicalIndex - 1 : physicalIndex;
        let item = root.view.itemAtIndex(index);
        if (!item || item.height <= 0) {
            root.view.positionViewAtIndex(index, ListView.Beginning);
            root.view.forceLayout();
            item = root.view.itemAtIndex(index);
        }
        if (!item || item.height <= 0)
            return;
        root.view.contentY = root.boundedY(item.y + (rowCoordinate - physicalIndex) * item.height);
        root.view.forceLayout();
    }

    function positionAtFraction(fraction) {
        if (root.positioning || root.totalRows <= 0)
            return;
        root.positioning = true;
        if (fraction <= 0) {
            if (root.reversed)
                root.view.positionViewAtEnd();
            else
                root.view.positionViewAtBeginning();
            root.view.forceLayout();
            root.view.contentY = root.boundedY(-Infinity);
        } else if (fraction >= 1) {
            if (root.reversed)
                root.view.positionViewAtBeginning();
            else
                root.view.positionViewAtEnd();
            root.view.forceLayout();
            root.view.contentY = root.boundedY(Infinity);
        } else {
            // Seeking an uncached index rebuilds the viewport, even if it is
            // only one row above us. Walk nearby rows in pixels instead.
            const current = root.viewportMetrics(root.view.contentY);
            const target = fraction * (current ? current.range : root.totalRows);
            if (!current || Math.abs(target - current.top.coordinate) > current.bottom.coordinate - current.top.coordinate)
                root.positionAtCoordinate(target);
            let y = root.view.contentY;
            let lower = -Infinity;
            let upper = Infinity;
            for (let attempt = 0; attempt < 16; ++attempt) {
                // Probe cached rows without moving the view to each trial position.
                let sample = root.viewportMetrics(y);
                if (!sample && y !== root.view.contentY) {
                    root.view.contentY = y;
                    root.view.forceLayout();
                    y = root.view.contentY;
                    sample = root.viewportMetrics(y);
                }
                if (!sample || Math.abs(sample.fraction - fraction) * root.availableHeight * (1 - root.size) < 0.25)
                    break;
                if (sample.fraction < fraction)
                    lower = y;
                else
                    upper = y;
                // This inverts the same fraction exactly while the two edge
                // rows stay the same. Crossing a row boundary needs refinement.
                const delta = (fraction * sample.range - sample.top.coordinate)
                    / ((1 - fraction) / sample.top.height + fraction / sample.bottom.height);
                const next = root.boundedY(y + delta <= lower || y + delta >= upper ? (lower + upper) / 2 : y + delta);
                if (next === y)
                    break;
                y = next;
            }
            if (y !== root.view.contentY) {
                root.view.contentY = y;
                root.view.forceLayout();
            }
        }
        root.metricsRevision++;
        root.positioning = false;
    }

    Component.onCompleted: Qt.callLater(root.refreshSize)
    onMetricsChanged: {
        if (root.metrics)
            root.lastFraction = root.metrics.fraction;
    }
    onLeadingHeightChanged: root.invalidateSize()
    onTrailingHeightChanged: root.invalidateSize()
    onSizeChanged: root.notifiedSize = root.size
    onPressedChanged: {
        if (root.pressed)
            root.view.cancelFlick();
        else if (root.sizeDirty)
            Qt.callLater(root.refreshSize);
    }
    onPositionChanged: {
        if (!root.mobile && root.size === root.notifiedSize && root.size < 1
                && (root.pressed || Math.abs(root.position - root.displayedPosition) > 0.0000001))
            root.positionAtFraction(root.position / (1 - root.size));
    }

    Binding {
        target: root
        property: "position"
        value: root.displayedPosition
        when: !root.pressed
        restoreMode: Binding.RestoreNone
    }

    Connections {
        target: root.view
        function onModelChanged() { root.invalidateSize() }
        function onCountChanged() { root.invalidateSize() }
        function onWidthChanged() { root.invalidateSize() }
        function onHeightChanged() {
            if (root.estimatedHeight <= root.view.height)
                root.invalidateSize();
        }
        function onTopMarginChanged() { root.invalidateSize() }
        function onBottomMarginChanged() { root.invalidateSize() }
        function onMovingChanged() {
            if (!root.view.moving && root.sizeDirty)
                Qt.callLater(root.refreshSize);
        }
    }

    Connections {
        target: root.Window.window
        enabled: !root.mobile
        function onFrameSwapped() {
            // Message text and positioners finish polishing after forceLayout.
            if (root.sizeDirty && !root.pressed && !root.view.moving) {
                root.refreshSize();
                root.sizeDirty = false;
            }
        }
    }

    Connections {
        target: root.view.model as QtObject
        ignoreUnknownSignals: true
        function onDataChanged() { root.invalidateSize() }
        function onModelReset() { root.invalidateSize() }
    }
}
