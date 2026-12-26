pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

Item {
    id: root
    required property var geometry
    property App.Session session: null
    property App.VideoSinks videoSinks: null
    property App.Media media: null
    property bool editing: false
    property bool playbackEnabled: false
    property bool interactive: true
    property bool inViewport: true
    property real renderScale: 1
    property bool showLabel: false
    property string labelName: ""
    property string labelRoom: ""
    property string labelAssignment: ""
    property real labelOpacity: 1
    property var labelBounds: null
    readonly property var source: session?.monitorVideos[String(geometry.id)] ?? ({})
    readonly property bool front: geometry.front ?? false
    readonly property bool windowVisible: Window.window === null || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property bool presenting: playbackEnabled && visible && inViewport && windowVisible && front && !editing
        && (source.available ?? ((source.sinkId ?? "") !== ""))
    readonly property bool joined: source.joined ?? false
    readonly property bool activity: (source.activityId ?? "") !== ""
    readonly property string previewSinkId: source.previewSinkId ?? (activity
        ? "preview:activity:" + source.activityId
        : source.peerId ? "preview:" + source.peerId : !joined ? (source.sinkId ?? "") : "")
    readonly property string liveSinkId: presenting && joined && !activity ? (source.sinkId ?? "") : ""
    property App.Call leasedCall: null
    property string leasedKey: ""
    property int leasedGeometryId: 0
    property int previewProducer: 0
    property var activitySessions: []
    readonly property var quad: geometry.quad ?? []
    readonly property point tl: quad.length === 4 ? quad[0] : Qt.point(0, 0)
    readonly property point tr: quad.length === 4 ? quad[1] : Qt.point(0, 0)
    readonly property point bl: quad.length === 4 ? quad[3] : Qt.point(0, 0)
    readonly property App.Activities activities: session?.activities ?? null
    readonly property App.ActivitySession activitySession: root.activitySessions.find(activitySession =>
        activitySession.activityId === root.source.activityId) ?? null
    readonly property bool liveActivity: presenting && joined && activity && previewSurface.hasFrame
    readonly property bool liveReady: joined && !activity && (
        liveSurface.boundSinkId === liveSinkId && liveSurface.hasFrame)
    readonly property bool previewing: presenting && !liveReady

    objectName: "spaceMonitor"
    Component.onCompleted: {
        root.refreshActivitySessions();
        root.updateLease();
    }
    Connections {
        target: root.activities
        function onChanged() { root.refreshActivitySessions(); }
        function onSessionsChanged() { root.refreshActivitySessions(); }
    }
    Connections {
        target: root.activitySession
        function onChanged() { root.updateLease(); }
    }
    onActivitySessionChanged: updateLease()
    onSourceChanged: updateLease()
    onJoinedChanged: updateLease()
    onActivityChanged: updateLease()
    onPreviewSinkIdChanged: { previewProducer = 0; updateLease() }
    onPresentingChanged: updateLease()
    onPreviewingChanged: updateLease()
    onSessionChanged: updateLease()
    onGeometryChanged: {
        if ((geometry?.id ?? 0) !== leasedGeometryId)
            updateLease()
        else
            leaseDebounce.restart()
    }

    function refreshActivitySessions() {
        root.activitySessions = root.activities?.sessions ?? [];
    }
    onRenderScaleChanged: leaseDebounce.restart()
    Component.onDestruction: releaseLease()
    Connections {
        target: root.session
        function onCallChanged() {
            liveSurface.releaseSink()
            liveSurface.updateBinding()
            root.updateLease()
        }
    }
    function releaseLease() {
        leaseDebounce.stop()
        media?.setLocalPreviewVisible(root, false)
        if (leasedCall) {
            leasedCall.setTileViewport(root, App.TileKind.Stream, leasedKey, 0, 0)
            leasedCall.releaseVideoSurface(root)
        }
        leasedCall = null
        leasedKey = ""
        leasedGeometryId = 0
        session?.setMonitorPreview(root, geometry.id, false)
        session?.setMonitorActivity(root, geometry.id, false)
    }
    function updateLease() {
        leaseDebounce.stop()
        leasedGeometryId = geometry?.id ?? 0
        media?.setLocalPreviewVisible(root, presenting && joined && !activity
            && source.userId === session?.profile.id, true)
        const call = presenting && joined && !activity ? session?.call : null
        const key = call ? "u:" + source.userId : ""
        if (call !== leasedCall || key !== leasedKey) {
            if (leasedCall) {
                leasedCall.setTileViewport(root, App.TileKind.Stream, leasedKey, 0, 0)
                leasedCall.releaseVideoSurface(root)
            }
            leasedCall = call
            leasedKey = key
            if (call) call.acquireVideoSurface(root, key)
        }
        if (leasedCall) leasedCall.setTileViewport(root, App.TileKind.Stream, leasedKey,
            Math.max(1, Math.round(Math.hypot(tr.x - tl.x, tr.y - tl.y) * renderScale * (Window.window?.devicePixelRatio ?? 1))),
            Math.max(1, Math.round(Math.hypot(bl.x - tl.x, bl.y - tl.y) * renderScale * (Window.window?.devicePixelRatio ?? 1))))
        session?.setMonitorPreview(root, geometry.id, previewing, previewProducer)
        session?.setMonitorActivity(root, geometry.id, presenting && joined && activity && previewProducer === 0)
    }
    Timer {
        id: leaseDebounce
        interval: Theme.animSlow
        onTriggered: root.updateLease()
    }
    Timer {
        id: producerWatchdog
        interval: 5000
        repeat: true
        running: root.previewing
        onTriggered: {
            if (root.activity) root.previewProducer++
            root.updateLease()
        }
    }

    Rectangle {
        objectName: "spaceMonitorLabel"
        visible: root.showLabel && root.inViewport
        opacity: root.labelOpacity
        x: root.labelBounds ? Math.max(root.labelBounds.x + Theme.space4,
            Math.min((root.width - width) / 2, root.labelBounds.x + root.labelBounds.width - width - Theme.space4))
            : (root.width - width) / 2
        y: root.labelBounds ? Math.max(-height - Theme.space8, root.labelBounds.y + Theme.space4)
            : -height - Theme.space8
        z: 1
        width: Math.max(1, Math.min(240, root.labelBounds ? root.labelBounds.width - Theme.space8 : 240,
            Math.max(monitorName.implicitWidth, monitorRoom.implicitWidth, monitorAssignment.implicitWidth) + Theme.space16))
        height: monitorRoom.y + monitorRoom.implicitHeight + Theme.space8
            + (monitorAssignment.visible ? Theme.space2 + monitorAssignment.implicitHeight : 0)
        color: Theme.bgFloating
        radius: Theme.radiusSmall
        border { width: 1; color: root.geometry.selected ? Theme.brand : Theme.divider }
        Text {
            id: monitorName
            objectName: "spaceMonitorNameLabel"
            x: Theme.space8; y: Theme.space8
            width: parent.width - Theme.space16
            text: root.labelName
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font { pixelSize: Theme.fontCaption; bold: true }
            color: Theme.textStrong
            horizontalAlignment: Text.AlignHCenter
        }
        Text {
            id: monitorRoom
            objectName: "spaceMonitorRoomLabel"
            x: Theme.space8; y: monitorName.y + monitorName.implicitHeight + Theme.space2
            width: parent.width - Theme.space16
            text: root.labelRoom ? qsTr("Room: %1").arg(root.labelRoom) : qsTr("Unassigned")
            textFormat: Text.PlainText
            elide: Text.ElideRight
            font { pixelSize: Theme.fontCaption; bold: true }
            color: Theme.textNormal
            horizontalAlignment: Text.AlignHCenter
        }
        Text {
            id: monitorAssignment
            objectName: "spaceMonitorConnectionLabel"
            x: Theme.space8; y: monitorRoom.y + monitorRoom.implicitHeight + Theme.space2
            width: parent.width - Theme.space16
            text: root.labelAssignment
            visible: text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
            font.pixelSize: Theme.fontXs
            color: Theme.textMuted
            horizontalAlignment: Text.AlignHCenter
        }
    }

    readonly property bool useDepthMask: GraphicsInfo.api !== GraphicsInfo.Software
        && root.visible && root.inViewport
        && (root.geometry.depthMask ?? "") !== ""
        && (root.presenting || !(root.geometry.catalog ?? false) || !root.playbackEnabled || !root.front)

    Component {
        id: depthMaskEffect
        SpaceDepthMask { imageUrl: root.geometry.depthMask ?? "" }
    }

    Item {
        id: artwork
        anchors.fill: parent
        layer.enabled: root.useDepthMask
        layer.smooth: false
        layer.effect: root.useDepthMask ? depthMaskEffect : null

        Loader {
            anchors.fill: parent
            active: !(root.geometry.catalog ?? false)
            sourceComponent: Canvas {
                id: stand
                onWidthChanged: requestPaint()
                onHeightChanged: requestPaint()
                Connections { target: root; function onGeometryChanged() { stand.requestPaint() } }
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    if (root.quad.length !== 4) return
                    const a = root.quad[2], b = root.quad[3]
                    const x = (a.x + b.x) / 2, y = (a.y + b.y) / 2
                    const base = root.geometry.standBase ?? Qt.point(x, height - 4)
                    ctx.strokeStyle = Theme.monitorOutline; ctx.lineWidth = 9
                    ctx.beginPath(); ctx.moveTo(x, y); ctx.lineTo(base.x, base.y); ctx.stroke()
                    ctx.strokeStyle = Theme.monitorStand; ctx.lineWidth = 5
                    ctx.beginPath(); ctx.moveTo(x - 1, y); ctx.lineTo(base.x - 1, base.y); ctx.stroke()
                    ctx.fillStyle = Theme.monitorOutline
                    ctx.beginPath(); ctx.moveTo(base.x - 13, base.y); ctx.lineTo(base.x - 7, base.y - 3)
                    ctx.lineTo(base.x + 7, base.y - 3); ctx.lineTo(base.x + 13, base.y)
                    ctx.lineTo(base.x + 13, base.y + 3); ctx.lineTo(base.x - 13, base.y + 3); ctx.closePath(); ctx.fill()
                }
            }
        }
        Item {
            visible: root.quad.length === 4
            width: 640; height: 360
            transform: Matrix4x4 {
                matrix: Qt.matrix4x4((root.tr.x-root.tl.x)/640, (root.bl.x-root.tl.x)/360, 0, root.tl.x,
                                    (root.tr.y-root.tl.y)/640, (root.bl.y-root.tl.y)/360, 0, root.tl.y,
                                    0, 0, 1, 0, 0, 0, 0, 1)
            }
            Rectangle {
                x: -6; y: -6; width: 652; height: 372
                visible: !(root.geometry.catalog ?? false)
                color: Theme.monitorCasing; radius: 5
                border.width: root.geometry.selected ? 3 : 2
                border.color: root.geometry.selected ? Theme.brand : Theme.monitorOutline
            }
            VideoSurface {
                id: previewSurface
                objectName: "monitorPreviewSurface"
                onFrameArrived: if (root.previewing) producerWatchdog.restart()
                anchors.fill: parent
                videoSinks: root.videoSinks
                sinkId: root.previewSinkId
                active: root.previewing
                radius: 0
                visible: root.front && !root.liveReady
            }
            VideoSurface {
                id: liveSurface
                objectName: "monitorLiveSurface"
                anchors.fill: parent
                videoSinks: root.videoSinks
                sinkId: root.liveSinkId
                active: root.presenting && root.joined && !root.activity
                radius: 0
                visible: root.liveReady && !root.activity
            }
            Rectangle { anchors.fill: parent; visible: !root.front; color: Theme.monitorBack }
            Rectangle { anchors.fill: parent; visible: root.front && !root.playbackEnabled; color: Theme.mask }
            Item {
                anchors.fill: parent
                visible: !root.front
                // Raised mount and ventilation distinguish the black rear casing from an idle screen.
                Rectangle {
                    anchors.centerIn: parent
                    width: 100; height: 88; radius: 8
                    color: Theme.monitorCasing; border.color: Theme.monitorOutline; border.width: 2
                    Rectangle { anchors.centerIn: parent; width: 34; height: 48; radius: 4; color: Theme.monitorStand }
                }
                Repeater {
                    model: 9
                    Rectangle {
                        required property int index
                        x: 240 + index * 18; y: 44
                        width: 8; height: 34; radius: 3
                        color: Theme.monitorCasing
                    }
                }
                Text {
                    anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 28 }
                    text: qsTr("REAR"); color: Theme.monitorStand
                    font.pixelSize: Theme.fontTitle; font.letterSpacing: 4
                }
            }
            Rectangle {
                x: 0; y: 350; width: 640; height: 10
                visible: root.front
                color: Theme.monitorCasing
                Rectangle { x: 604; y: 3; width: 12; height: 3; radius: 1; color: Theme.monitorIndicator }
            }
            TapHandler {
                enabled: root.interactive && root.front && !root.editing && root.source.roomId !== undefined
                onTapped: root.session?.openMonitor(root.geometry.id)
            }
        }
    }
}
