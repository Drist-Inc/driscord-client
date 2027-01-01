pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

OverlayWindow {
    id: root

    property App.Call call: null
    required property App.OverlaySettings settings
    required property App.AvatarTint avatarTint
    required property Item ownerItem
    property bool shown: false
    property rect area: Qt.rect(0, 0, 1, 1)
    property string previewName: qsTr("Voice overlay")
    property string previewAvatarUrl: ""
    property int geometryInteraction: 0
    property bool applyingGeometry: false
    property bool placementReady: false
    property bool presentationReady: false
    property bool editorLayout: false
    property bool handleAbove: false
    readonly property bool dragging: root.geometryInteraction === 1
    readonly property bool editing: root.settings.editing
    readonly property int framePadding: root.editorLayout ? Theme.space4 : 0
    readonly property int editorHeight: root.editorLayout ? Theme.controlHeightCompact + Theme.space4 : 0
    readonly property int contentTop: root.framePadding + (root.editorLayout && root.handleAbove
        ? root.editorHeight + Math.max(0, root.viewportHeight - root.hudHeight) : 0)
    readonly property int chromeHeight: 2 * root.framePadding + root.editorHeight
    readonly property rect bounds: Qt.rect(root.area.x + Theme.space16, root.area.y + Theme.space16,
        Math.max(0, root.area.width - 2 * Theme.space16), Math.max(0, root.area.height - 2 * Theme.space16))
    readonly property int hudWidth: Math.max(1, root.width - 2 * root.framePadding)
    readonly property int viewportHeight: Math.max(1, root.height - root.chromeHeight)
    readonly property int maxViewportHeight: Math.max(1, Math.min(root.bounds.height, root.area.height - root.chromeHeight))
    readonly property int maxHudHeight: root.geometryInteraction === 2 ? root.viewportHeight
        : Math.max(1, Math.min(root.settings.viewportSize.height > 0
            ? root.settings.viewportSize.height : root.maxViewportHeight, root.maxViewportHeight))
    readonly property var hudMetrics: root.measureHud(root.hudWidth, root.maxHudHeight)
    readonly property int naturalHudHeight: root.hudMetrics.naturalHeight
    readonly property int hudHeight: root.hudMetrics.hudHeight

    readonly property bool atTop: root.settings.corner === App.OverlaySettings.TopLeft
        || root.settings.corner === App.OverlaySettings.TopRight
    readonly property bool atLeft: root.settings.corner === App.OverlaySettings.TopLeft
        || root.settings.corner === App.OverlaySettings.BottomLeft
    readonly property real rowScale: root.hudMetrics.scale
    readonly property int rowHeight: root.hudMetrics.rowHeight
    readonly property int rowSpacing: root.hudMetrics.spacing
    readonly property int avatarSize: Math.round(Theme.space24 * root.rowScale)
    readonly property int rowPadding: Math.round(Theme.space8 * root.rowScale)
    readonly property int rowInset: Math.round(Theme.space2 * root.rowScale)
    readonly property int captionSize: Math.round(Theme.fontCaption * root.rowScale)
    readonly property int iconSize: Math.round(Theme.space16 * root.rowScale)
    readonly property int participantCount: overlayParticipants.count
    readonly property int maxRows: root.hudMetrics.rows
    readonly property int hiddenCount: root.hudMetrics.hiddenCount

    objectName: "voiceOverlay"
    title: qsTr("Driscord voice overlay")
    interactive: root.editing
    color: "transparent"
    minimumWidth: root.editorLayout ? Math.min(root.maximumWidth, 5 * Theme.controlHeightCompact + 2 * root.framePadding) : 1
    minimumHeight: root.editorLayout ? Math.min(root.maximumHeight, root.hudMetrics.minimumHeight + root.chromeHeight) : 1
    maximumWidth: Math.max(1, Math.min(root.area.width, root.bounds.width + 2 * root.framePadding))
    maximumHeight: Math.max(1, Math.min(root.area.height, root.maxViewportHeight + root.chromeHeight))
    visible: root.presentationReady && (root.editing || (root.shown && root.settings.enabled && root.call !== null
        && root.call.state !== App.Call.Ended && (!root.settings.onlySpeaking || root.participantCount > 0)))

    Component.onCompleted: {
        root.refreshArea()
        root.handleAbove = root.settings.position.y >= 0.5
        root.editorLayout = root.editing
        root.placementReady = true
        root.restoreGeometry()
        root.presentationReady = true
        if (root.editing)
            Qt.callLater(root.activateEditor)
    }
    onShownChanged: if (root.shown) root.refreshArea()
    onVisibleChanged: {
        if (root.visible && root.editing)
            Qt.callLater(root.activateEditor)
    }
    onBoundsChanged: root.restoreGeometry()
    onHudHeightChanged: root.restoreGeometry()
    onCloseRequested: {
        root.settings.editing = false
    }

    function activateEditor() {
        if (root.editing && root.visible)
            root.activateOverlayEditor()
    }

    function refreshArea() {
        root.settings.matchScreen(root, root.ownerItem.Window.window);
        root.area = root.settings.workArea(root.ownerItem.Window.window);
    }

    function measureHud(viewportWidth: int, viewportHeight: int): var {
        const width = Math.max(1, viewportWidth);
        const scale = Math.max(1, Math.min(3, width / Theme.membersPanelWidth));
        const count = overlayParticipants.count;
        const rowHeight = Math.round(Theme.controlHeightCompact * scale);
        const spacing = Math.round(Theme.space4 * scale);
        const nameplateHeight = Math.round(Theme.space24 * scale);
        const status = root.call !== null && !root.call.connected ? nameplateHeight : 0;
        const padding = root.editorLayout ? Theme.space4 : 0;
        const header = root.editorLayout ? Theme.controlHeightCompact + Theme.space4 : 0;
        const chromeHeight = 2 * padding + header;
        const availableViewportHeight = Math.max(1, Math.min(root.bounds.height, root.area.height - chromeHeight));
        const minimumHeight = rowHeight + (status > 0 ? status + spacing : 0);
        const height = Math.max(1, Math.min(availableViewportHeight, Math.max(minimumHeight, viewportHeight)));
        const preview = root.editorLayout && count === 0 ? rowHeight : 0;
        const availableHeight = height - (status > 0 ? status + spacing : 0);
        let rows = Math.max(0, Math.min(8, Math.floor((availableHeight + spacing) / (rowHeight + spacing))));
        const overflowVisible = count > rows && availableHeight >= rowHeight + spacing + nameplateHeight;
        if (overflowVisible)
            rows = Math.max(1, Math.min(rows, Math.floor((availableHeight - nameplateHeight) / (rowHeight + spacing))));
        const visibleRows = Math.min(count, rows);
        const list = visibleRows > 0 ? visibleRows * (rowHeight + spacing) - spacing : 0;
        const hiddenCount = Math.max(0, count - rows);
        const more = overflowVisible ? nameplateHeight : 0;
        const sections = (status > 0 ? 1 : 0) + (preview > 0 ? 1 : 0)
            + (list > 0 ? 1 : 0) + (more > 0 ? 1 : 0);
        const naturalHeight = status + preview + list + more + Math.max(0, sections - 1) * spacing;
        const hudHeight = Math.max(1, Math.min(naturalHeight, height));
        return { width, height, rows, hiddenCount, naturalHeight, hudHeight, scale, rowHeight, spacing, overflowVisible, minimumHeight,
            padding, chromeHeight,
            contentTop: padding + (root.editorLayout && root.handleAbove
                ? header + Math.max(0, height - hudHeight) : 0) };
    }

    function restoreGeometry() {
        if (!root.placementReady || root.geometryInteraction !== 0 || root.applyingGeometry)
            return;
        root.applyingGeometry = true;
        const padding = root.editorLayout ? Theme.space4 : 0;
        const header = root.editorLayout ? Theme.controlHeightCompact + Theme.space4 : 0;
        const chrome = 2 * padding + header;
        const availableWidth = Math.max(1, Math.min(root.bounds.width, root.area.width - 2 * padding));
        const availableHeight = Math.max(1, Math.min(root.bounds.height, root.area.height - chrome));
        const savedSize = root.settings.viewportSize;
        const preferredWidth = savedSize.width > 0 ? savedSize.width : Theme.membersPanelWidth;
        const width = Math.min(availableWidth, Math.max(5 * Theme.controlHeightCompact, preferredWidth));
        const preferredHeight = savedSize.height > 0 ? savedSize.height : root.measureHud(width, availableHeight).hudHeight;
        const metrics = root.measureHud(width, preferredHeight);
        const height = metrics.height;
        const windowWidth = width + 2 * padding;
        const windowHeight = (root.editorLayout ? height : metrics.hudHeight) + chrome;
        const position = root.settings.position;
        const anchorX = root.bounds.x + Math.round(position.x * Math.max(0, root.bounds.width - width));
        const anchorY = root.bounds.y + Math.round(position.y * Math.max(0, root.bounds.height - metrics.hudHeight));
        const x = Math.max(root.area.x, Math.min(root.area.x + Math.max(0, root.area.width - windowWidth),
            anchorX - padding));
        const y = Math.max(root.area.y, Math.min(root.area.y + Math.max(0, root.area.height - windowHeight),
            anchorY - metrics.contentTop));
        root.overlayGeometry = Qt.rect(x, y, windowWidth, windowHeight);
        root.applyingGeometry = false;
    }

    function commitGeometry(saveSize: bool) {
        if (!root.placementReady || !root.editorLayout)
            return;
        const padding = Theme.space4;
        const chrome = 2 * padding + Theme.controlHeightCompact + Theme.space4;
        const metrics = root.measureHud(root.width - 2 * padding, root.height - chrome);
        const anchor = Qt.point(root.overlayGeometry.x + padding, root.overlayGeometry.y + metrics.contentTop);
        const hudSize = Qt.size(metrics.width, metrics.hudHeight);
        const viewport = Qt.size(metrics.width, metrics.height);
        if (saveSize)
            root.settings.viewportSize = viewport;
        root.settings.setPosition(anchor, root.bounds, hudSize);
    }

    function beginMove(pointer: point) {
        if (!root.editing || root.geometryInteraction !== 0)
            return;
        root.geometryInteraction = 1;
        if (!root.settings.startMove(root, pointer)) {
            root.geometryInteraction = 0;
            root.restoreGeometry();
        }
    }

    function beginResize(edges: int, pointer: point) {
        if (!root.editing || root.geometryInteraction !== 0)
            return;
        root.geometryInteraction = 2;
        if (!root.settings.startResize(root, edges, pointer)) {
            root.geometryInteraction = 0;
            root.restoreGeometry();
        }
    }

    Connections {
        target: root.ownerItem.Window.window
        function onScreenChanged() { root.refreshArea() }
    }
    Connections {
        target: root.settings
        function onWorkAreasChanged() { root.refreshArea() }
        function onPositionChanged() { root.restoreGeometry() }
        function onViewportSizeChanged() { root.restoreGeometry() }
        function onInteractionFinished(window) {
            if (window !== root)
                return;
            root.commitGeometry(root.geometryInteraction === 2);
            root.geometryInteraction = 0;
            root.restoreGeometry();
        }
        function onEditingChanged() {
            if (root.editing) {
                root.handleAbove = root.settings.position.y >= 0.5
                root.editorLayout = true
                root.refreshArea()
                Qt.callLater(root.activateEditor)
            } else {
                root.commitGeometry(root.geometryInteraction === 2)
                root.geometryInteraction = 0
                root.editorLayout = false
            }
            root.restoreGeometry()
        }
    }

    OverlayParticipants {
        id: overlayParticipants
        sourceModel: root.call ? root.call.participants : null
        onlySpeaking: root.settings.onlySpeaking && !root.editorLayout
    }

    Shortcut {
        sequences: [StandardKey.Cancel]
        enabled: root.editing
        onActivated: root.settings.editing = false
    }

    Rectangle {
        anchors.fill: parent
        visible: root.editing
        color: Theme.classicChrome ? Theme.bgSecondary : Theme.overlayPanel
        border { width: 2; color: Theme.brand }
        radius: Theme.cornerRadius(Theme.radiusControl)
    }

    MouseArea {
        id: dragHandle
        objectName: "overlayDragHandle"
        anchors.fill: parent
        visible: root.editing
        enabled: root.editing
        z: 1
        acceptedButtons: Qt.LeftButton
        preventStealing: true
        hoverEnabled: true
        cursorShape: root.dragging ? Qt.ClosedHandCursor : Qt.OpenHandCursor
        onPressed: mouse => root.beginMove(dragHandle.mapToGlobal(mouse.x, mouse.y))
    }

    Item {
        visible: root.editing
        z: 2
        x: root.framePadding
        y: root.handleAbove ? root.framePadding : root.height - root.framePadding - Theme.controlHeightCompact
        width: root.hudWidth
        height: Theme.controlHeightCompact

        Text {
            anchors { left: parent.left; right: doneButton.left; verticalCenter: parent.verticalCenter; leftMargin: Theme.space8 }
            text: qsTr("Drag anywhere to move - Resize edges")
            color: Theme.textNormal
            font.pixelSize: Theme.fontCaption
            elide: Text.ElideRight
        }
        IconButton {
            id: doneButton
            objectName: "overlayEditDoneButton"
            anchors { right: parent.right; verticalCenter: parent.verticalCenter }
            icon.source: "qrc:/icons/check.svg"
            iconColor: Theme.classicChrome ? Theme.textStrong : Theme.textOnAccent
            Accessible.name: qsTr("Done editing overlay")
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Done")
            onClicked: root.settings.editing = false
        }
    }

    Repeater {
        model: [Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge, Qt.BottomEdge,
            Qt.LeftEdge | Qt.TopEdge, Qt.RightEdge | Qt.TopEdge,
            Qt.LeftEdge | Qt.BottomEdge, Qt.RightEdge | Qt.BottomEdge]
        delegate: MouseArea {
            id: resizeHandle
            required property int modelData
            readonly property int edges: modelData
            readonly property bool atLeft: (edges & Qt.LeftEdge) !== 0
            readonly property bool atRight: (edges & Qt.RightEdge) !== 0
            readonly property bool atTop: (edges & Qt.TopEdge) !== 0
            readonly property bool atBottom: (edges & Qt.BottomEdge) !== 0
            objectName: "overlayResizeHandle" + edges
            visible: root.editing
            enabled: root.editing
            z: 10
            x: atLeft ? 0 : atRight ? root.width - Theme.space8 : Theme.space8
            y: atTop ? 0 : atBottom ? root.height - Theme.space8 : Theme.space8
            width: atLeft || atRight ? Theme.space8 : Math.max(0, root.width - 2 * Theme.space8)
            height: atTop || atBottom ? Theme.space8 : Math.max(0, root.height - 2 * Theme.space8)
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            preventStealing: true
            cursorShape: (atLeft && atTop) || (atRight && atBottom) ? Qt.SizeFDiagCursor
                : (atRight && atTop) || (atLeft && atBottom) ? Qt.SizeBDiagCursor
                : atLeft || atRight ? Qt.SizeHorCursor : Qt.SizeVerCursor
            onPressed: mouse => root.beginResize(edges, resizeHandle.mapToGlobal(mouse.x, mouse.y))
        }
    }

    component OverlayPlate: Rectangle {
        implicitHeight: root.avatarSize
        radius: Theme.cornerRadius(Theme.radiusSurface * root.rowScale)
        color: Theme.classicChrome ? Theme.classicCrtBg : Theme.overlayPanel

        ClassicBevel {
            anchors.fill: parent
            visible: Theme.classicChrome
            raised: false
            singleLine: true
        }
    }

    ColumnLayout {
        id: content
        x: root.framePadding
        y: root.contentTop
        width: root.hudWidth
        height: root.hudHeight
        spacing: root.rowSpacing

        OverlayPlate {
            id: connectionStatus
            visible: root.call !== null && !root.call.connected
            implicitWidth: connectionLabel.implicitWidth + 2 * root.rowPadding
            Layout.alignment: root.atLeft ? Qt.AlignLeft : Qt.AlignRight
            Layout.maximumWidth: Math.max(0, root.hudWidth - 2 * root.rowInset)
            Layout.leftMargin: root.rowInset
            Layout.rightMargin: root.rowInset

            Text {
                id: connectionLabel
                objectName: "overlayConnectionStatus"
                anchors { fill: parent; leftMargin: root.rowPadding; rightMargin: root.rowPadding }
                text: root.call && root.call.state === App.Call.Reconnecting ? qsTr("Reconnecting") : qsTr("Connecting")
                textFormat: Text.PlainText
                color: Theme.classicChrome ? Theme.classicCrtWarn : Theme.yellow
                font.pixelSize: root.captionSize
                font.weight: Font.DemiBold
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
        }

        Row {
            visible: root.editorLayout && root.participantCount === 0
            Layout.alignment: root.atLeft ? Qt.AlignLeft : Qt.AlignRight
            Layout.leftMargin: root.rowInset
            Layout.rightMargin: root.rowInset
            Layout.preferredHeight: root.rowHeight
            spacing: root.rowPadding
            AvatarBox {
                objectName: "overlayPreviewAvatar"
                avatarTint: root.avatarTint
                displayName: root.previewName
                avatarUrl: root.previewAvatarUrl
                size: root.avatarSize
                speaking: true
                animating: false
                anchors.verticalCenter: parent.verticalCenter
            }
            OverlayPlate {
                objectName: "overlayPreviewNameplate"
                width: Math.min(previewLabel.implicitWidth + 2 * root.rowPadding,
                    Math.max(0, root.hudWidth - root.avatarSize - root.rowPadding - 2 * root.rowInset))
                anchors.verticalCenter: parent.verticalCenter
                Text {
                    id: previewLabel
                    anchors { fill: parent; leftMargin: root.rowPadding; rightMargin: root.rowPadding }
                    text: root.previewName
                    textFormat: Text.PlainText
                    color: Theme.classicChrome ? Theme.classicCrtText : Theme.textOnAccent
                    font { pixelSize: root.captionSize; weight: Font.DemiBold }
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
            }
        }

        ListView {
            id: participants
            objectName: "overlayParticipantsViewport"
            visible: root.participantCount > 0 && root.maxRows > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(0, Math.min(root.participantCount, root.maxRows)
                * (root.rowHeight + root.rowSpacing) - root.rowSpacing)
            Layout.minimumHeight: 0
            Layout.maximumHeight: Layout.preferredHeight
            clip: true
            interactive: false
            cacheBuffer: 0
            spacing: root.rowSpacing
            model: overlayParticipants

            delegate: Item {
                id: participant

                required property string key
                required property string label
                required property string avatarUrl
                required property int voice
                required property bool speaking
                required property bool streaming
                required property int index

                objectName: "overlayParticipant"
                width: participants.width
                height: root.rowHeight
                opacity: participant.speaking ? 1 : 0.7

                Row {
                    id: participantContent
                    anchors.verticalCenter: parent.verticalCenter
                    x: root.atLeft ? root.rowInset : participant.width - participantContent.width - root.rowInset
                    spacing: root.rowPadding

                    AvatarBox {
                        objectName: "overlayParticipantAvatar"
                        avatarTint: root.avatarTint
                        displayName: participant.label
                        avatarUrl: participant.avatarUrl
                        speaking: participant.speaking
                        animating: root.visible && participant.index < root.maxRows && participant.speaking
                        animateWhileInactive: true
                        size: root.avatarSize
                    }
                    OverlayPlate {
                        objectName: "overlayNameplate"
                        implicitWidth: nameContent.implicitWidth + 2 * root.rowPadding
                        width: Math.min(implicitWidth, Math.max(0, participants.width
                            - root.avatarSize - root.rowPadding - 2 * root.rowInset))

                        RowLayout {
                            id: nameContent
                            anchors { fill: parent; leftMargin: root.rowPadding; rightMargin: root.rowPadding }
                            spacing: root.rowSpacing

                            Text {
                                objectName: "overlayParticipantName"
                                text: participant.label
                                textFormat: Text.PlainText
                                color: Theme.classicChrome ? Theme.classicCrtText : Theme.textOnAccent
                                font.pixelSize: root.captionSize
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }
                            IconBox {
                                objectName: "overlayStreamingIcon"
                                visible: participant.streaming
                                source: "qrc:/icons/monitor.svg"
                                color: Theme.classicChrome ? Theme.classicCrtPrimary : Theme.green
                                size: root.iconSize
                                Accessible.role: Accessible.Graphic
                                Accessible.name: qsTr("Streaming")
                            }
                            IconBox {
                                objectName: "overlayMutedIcon"
                                visible: participant.voice !== App.VoiceMode.Active
                                source: "qrc:/icons/mic-off.svg"
                                color: Theme.classicChrome ? Theme.classicCrtCrit : Theme.red
                                size: root.iconSize
                            }
                            IconBox {
                                objectName: "overlayDeafenedIcon"
                                visible: participant.voice === App.VoiceMode.Deafened
                                source: "qrc:/icons/headphones-off.svg"
                                color: Theme.classicChrome ? Theme.classicCrtCrit : Theme.red
                                size: root.iconSize
                            }
                        }
                    }
                }
            }
        }

        OverlayPlate {
            id: overflow
            objectName: "overlayOverflow"
            visible: root.hudMetrics.overflowVisible
            implicitWidth: overflowLabel.implicitWidth + 2 * root.rowPadding
            Layout.alignment: root.atLeft ? Qt.AlignLeft : Qt.AlignRight
            Layout.maximumWidth: Math.max(0, root.hudWidth - 2 * root.rowInset)
            Layout.leftMargin: root.rowInset
            Layout.rightMargin: root.rowInset

            Text {
                id: overflowLabel
                anchors { fill: parent; leftMargin: root.rowPadding; rightMargin: root.rowPadding }
                text: qsTr("+%1 more").arg(root.hiddenCount)
                textFormat: Text.PlainText
                color: Theme.classicChrome ? Theme.classicCrtText : Theme.textMuted
                font.pixelSize: root.captionSize
                font.weight: Font.DemiBold
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
        }
    }
}
