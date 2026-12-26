pragma ComponentBehavior: Bound
import QtQuick
import driscord
import driscord as App

Item {
    id: root
    required property App.SpaceScene scene
    property App.Session session: null
    property App.VideoSinks videoSinks: null
    property App.Media media: null
    property App.AvatarTint avatarTint: null
    property bool showObjectSelection: false
    property bool showMonitorLabels: false
    function monitorName(id: int): string {
        return scene.editor.monitors.find(monitor => monitor.id === id)?.name ?? qsTr("Monitor #%1").arg(id)
    }
    function monitorAssignment(id: int): string {
        const connection = scene.editor.monitorConnections.find(link => link.objectId === id)
        if (!connection) return ""
        let source = qsTr("Any video")
        if (connection.source === "activity") source = qsTr("Activity")
        else if (connection.source === "user") {
            const users = session?.directory.members ?? scene.members
            const user = users.find(member => (member.userId ?? member.id) === connection.userId)
            const name = user?.displayName ?? user?.name ?? user?.username ?? qsTr("User #%1").arg(connection.userId)
            source = qsTr("%1's broadcast").arg(name)
        }
        return qsTr("%1 - connection #%2").arg(source).arg(connection.connectionId)
    }
    function monitorRoom(id: int): string {
        return scene.editor.monitorConnections.find(link => link.objectId === id)?.roomName ?? ""
    }
    property real zoom: 1
    property var avatarColor: null
    property bool wheelZoom: true
    WheelHandler {
        parent: viewport
        enabled: root.wheelZoom
        target: null
        acceptedModifiers: Qt.ControlModifier
        onWheel: event => {
            root.zoom = Math.max(0.5, Math.min(2, root.zoom * Math.pow(1.1, event.angleDelta.y / 120)))
            event.accepted = true
        }
    }
    property bool panTool: false
    property real panX: 0
    property real panY: 0
    activeFocusOnTab: true
    Accessible.name: qsTr("Space map")
    Accessible.description: qsTr("Use arrow keys or drag the middle mouse button to pan.")
    Keys.onPressed: event => {
        const step = (event.modifiers & Qt.ShiftModifier) ? 96 : 32
        switch (event.key) {
        case Qt.Key_Left: panX += step; break
        case Qt.Key_Right: panX -= step; break
        case Qt.Key_Up: panY += step; break
        case Qt.Key_Down: panY -= step; break
        default: return
        }
        mapMouse.finishPainting()
        event.accepted = true
    }
    // QML var assignment detaches the Qt sequence without re-reading its getter per element.
    readonly property var occupants: scene.avatars.occupants
    readonly property real selfFootY: scene.avatars.avatarPosition.y
        + (scene.avatars.avatarMoving ? 0 : planeOffset(scene.avatars.avatarFloor) - planeOffset(avatarFloorPosition))
    readonly property int popupChannel: scene.channelId
    onPopupChannelChanged: clearAvatarPopups()
    function clearAvatarPopups() { popups.clear() }
    function showAvatarPopup(userId: int, kind: string, body: Component, durationMs: int, payload: var) {
        if (userId <= 0 || (userId !== scene.selfUserId && !occupants.some(p => p.userId === userId))) return
        // Equal z uses sibling order. Keep that order independent of event arrival.
        let i = 0
        for (; i < popups.count; ++i) {
            const row = popups.get(i)
            if (row.actor > userId || (row.actor === userId && row.kind >= kind)) break
        }
        const old = i < popups.count ? popups.get(i) : null
        if (old && old.actor === userId && old.kind === kind) popups.remove(i)
        popups.insert(i, {actor: userId, kind, body, durationMs, payload})
    }
    ListModel { id: popups }
    onOccupantsChanged: {
        for (let i = popups.count - 1; i >= 0; --i) {
            const id = popups.get(i).actor
            if (id !== scene.selfUserId && !occupants.some(p => p.userId === id)) popups.remove(i)
        }
    }
    readonly property var floors: scene.canvas.floorPositions
    readonly property bool selfCrossing: scene.avatars.avatarMoving
        ? Math.abs(scene.avatars.avatarVisualFloor - scene.avatars.avatarFloor) >= 0.0001
        : Math.abs(avatarFloorPosition - scene.avatars.avatarFloor) >= 0.0001
    property real avatarFloorPosition: scene.avatars.avatarFloor
    Behavior on avatarFloorPosition { enabled: !root.scene.avatars.avatarMoving; NumberAnimation { duration: Theme.animSceneFloor; easing.type: Theme.easeScene } }
    property real floorPosition: scene.canvas.viewedFloor
    Behavior on floorPosition { NumberAnimation { duration: Theme.animSceneFloor; easing.type: Theme.easeScene } }
    function planeOffset(level: real): real {
        const positions = scene.canvas.floorPositions
        for (let i = 0; i < positions.length; ++i) {
            const upper = positions[i]
            if (level <= upper.floor) {
                if (i === 0) return upper.offset
                const lower = positions[i - 1]
                return lower.offset + (upper.offset - lower.offset) * (level - lower.floor) / (upper.floor - lower.floor)
            }
        }
        return positions.length ? positions[positions.length - 1].offset : 0
    }
    function floorOpacity(floor: real): real { return Math.max(0, 1 - Math.abs(floor - floorPosition) / 2) }
    function monitorInViewport(geometry: var): bool {
        const x = mapLayer.x - viewport.contentX + (origin.x + geometry.x) * root.zoom
        const y = mapLayer.y - viewport.contentY + (origin.y + geometry.y) * root.zoom
        return x < viewport.width && y < viewport.height
            && x + geometry.width * root.zoom > 0 && y + geometry.height * root.zoom > 0
    }
    Connections {
        target: root.scene.canvas
        function onChanged() { mapLayer.hoverVertexValid = false }
        function onRenderChanged() { roomOverlay.revision++ }
    }
    signal broadcastRequested(int userId)
    signal memberProfileRequested(int userId, Item anchor)
    signal memberMenuRequested(int userId, Item anchor, real x, real y)

    component MemberAvatar: SpaceAvatar {
        avatarTint: root.avatarTint
        fallbackColor: root.avatarColor ? root.avatarColor(displayName) : Theme.brand
        objectName: "spaceMemberAvatar"
        required property var modelData
        width: root.scene.avatars.avatarSize.width
        height: root.scene.avatars.avatarSize.height
        readonly property var frame: { const time = root.scene.avatars.animationTime; return root.scene.avatars.memberFrame(modelData.userId) }
        x: frame.x - width / 2
        y: frame.y - height
        z: frame.depth
        displayName: modelData.name
        avatarUrl: modelData.avatarUrl
        voice: modelData.voice ?? App.VoiceMode.Active
        speaking: root.scene.speakingUsers[String(modelData.userId)] ?? false
        streaming: modelData.streaming ?? false
        userId: modelData.userId
    }

    component SelfAvatar: SpaceAvatar {
        avatarTint: root.avatarTint
        fallbackColor: root.avatarColor ? root.avatarColor(displayName) : Theme.brand
        objectName: "spaceAvatar"
        displayName: root.scene.avatars.selfName
        avatarUrl: root.scene.avatars.selfAvatar
        voice: root.scene.selfVoice
        speaking: root.scene.selfSpeaking
        streaming: root.scene.selfStreaming
        width: root.scene.avatars.avatarSize.width
        height: root.scene.avatars.avatarSize.height
        x: root.scene.avatars.avatarPosition.x - width / 2
        y: root.selfFootY - height
        z: root.scene.avatars.avatarDepth
    }

    component RenderProxy: Loader {
        required property var modelData
        required property Item renderParent
        readonly property Item renderItem: item as Item
        x: renderItem ? renderItem.x : 0
        y: renderItem ? renderItem.y : 0
        onLoaded: renderItem.parent = Qt.binding(() => renderParent)
        function detach() {
            if (renderItem) { renderItem.visible = false; renderItem.parent = null }
        }
    }

    component FloorLayer: Item {
        id: floorLayer
        objectName: "spaceFloorLayer"
        required property var modelData
        readonly property int level: modelData.floor
        readonly property var shadow: root.scene.canvas.shadowLayers.find(layer => layer.floor === level) ?? ({source: ""})
        readonly property real bottomPadding: modelData.bottomPadding ?? 0
        readonly property bool composited: opacity < 1
        readonly property real labelPadding: root.showMonitorLabels ? Theme.space32 * 4 : 0
        z: modelData.depth
        opacity: root.floorOpacity(level)
        visible: opacity > 0
        // Resolve depth/occlusion first, then fade the completed floor once.
        layer.enabled: opacity > 0 && opacity < 1
        layer.smooth: false
        readonly property rect renderBounds: Qt.rect(contents.childrenRect.x - 4 - labelPadding,
            contents.childrenRect.y - 32 - labelPadding,
            Math.max(1, contents.childrenRect.width + 8 + labelPadding * 2),
            Math.max(1, contents.childrenRect.height + bottomPadding + 36 + labelPadding * 2))
        x: renderBounds.x; y: renderBounds.y
        width: renderBounds.width; height: renderBounds.height
        function detachContents() {
            for (const repeater of [groundItems, wallItems, objectItems, remoteAvatars, selfAvatar])
                for (let i = 0; i < repeater.count; ++i)
                    (repeater.itemAt(i) as RenderProxy)?.detach()
        }
        function broadcastAt(point: point): int {
            if (opacity <= 0.5) return -1
            const self = selfAvatar.itemAt(0) as RenderProxy
            const own = self?.renderItem as SpaceAvatar
            if (own && own.visible && own.broadcastHit(point) && !root.scene.canvas.wallOccludes(point, root.scene.avatars.avatarDepth, level)) return root.scene.selfUserId
            for (let i = remoteAvatars.count - 1; i >= 0; --i) {
                const proxy = remoteAvatars.itemAt(i) as RenderProxy
                const avatar = proxy?.renderItem as SpaceAvatar
                if (avatar && avatar.visible && avatar.broadcastHit(point) && !root.scene.canvas.wallOccludes(point, root.scene.avatars.memberFrame(avatar.userId).depth, level)) return avatar.userId
            }
            return -1
        }
        Item {
            id: contents
            x: -floorLayer.renderBounds.x; y: -floorLayer.renderBounds.y
            Repeater {
                id: groundItems
                onItemRemoved: (index, item) => (item as RenderProxy)?.detach()
                model: root.scene.canvas.tileModel(floorLayer.level)
                RenderProxy {
                    id: groundProxy
                    required property var tile
                    modelData: tile
                    renderParent: floorLayer.composited ? contents : origin
                    sourceComponent: Item {
                        id: groundTile
                        objectName: "spaceGroundTile"
                        property var modelData: groundProxy.modelData
                        parent: floorLayer.composited ? contents : origin
                        x: modelData.x; y: modelData.y; z: modelData.depth - (floorLayer.composited ? floorLayer.z : 0)
                        readonly property real tileTopHeight: root.scene.canvas.tileSize.height
                        width: root.scene.canvas.tileSize.width
                        height: modelData.depthMaskHeight ?? tileTopHeight
                        readonly property bool masked: floorLayer.visible && GraphicsInfo.api !== GraphicsInfo.Software && (modelData.depthMask ?? "") !== ""
                        readonly property bool sidesMasked: masked && (modelData.southFaces.length > 0 || modelData.eastFaces.length > 0)
                        opacity: modelData.active ? 1 : 0.18
                        Component {
                            id: groundSidesMaskEffect
                            SpaceDepthMask { imageUrl: groundTile.modelData.depthMask ?? "" }
                        }
                        Component {
                            id: groundTopMaskEffect
                            SpaceDepthMask { imageUrl: groundTile.modelData.topDepthMask ?? "" }
                        }
                        Item {
                            anchors.fill: parent
                            layer.enabled: groundTile.sidesMasked
                            layer.smooth: false
                            layer.effect: groundTile.sidesMasked ? groundSidesMaskEffect : null
                            Repeater {
                                model: groundTile.modelData.southFaces
                                Item {
                                    id: southFace
                                    required property var modelData
                                    objectName: "spaceGroundSouthFace"
                                    x: 0
                                    y: groundTile.tileTopHeight / 2 + modelData.offset
                                    width: groundTile.width / 2
                                    height: modelData.height
                                    clip: true
                                    transform: Matrix4x4 {
                                        matrix: Qt.matrix4x4(1, 0, 0, 0,
                                            groundTile.tileTopHeight / groundTile.width, 1, 0, 0,
                                            0, 0, 1, 0, 0, 0, 0, 1)
                                    }
                                    Image {
                                        objectName: "spaceGroundSouthTexture"
                                        y: -southFace.modelData.offset
                                        width: parent.width
                                        height: groundTile.modelData.thickness
                                        source: groundTile.modelData.source
                                        fillMode: Image.Tile
                                        verticalAlignment: Image.AlignTop
                                        horizontalAlignment: Image.AlignLeft
                                        smooth: false
                                    }
                                    Rectangle {
                                        anchors.fill: parent
                                        color: Theme.dropShadow
                                        opacity: groundTile.modelData.emissive ? 0 : 0.45
                                    }
                                }
                            }
                            Repeater {
                                model: groundTile.modelData.eastFaces
                                Item {
                                    id: eastFace
                                    required property var modelData
                                    objectName: "spaceGroundEastFace"
                                    x: groundTile.width / 2
                                    y: groundTile.tileTopHeight + modelData.offset
                                    width: groundTile.width / 2
                                    height: modelData.height
                                    clip: true
                                    transform: Matrix4x4 {
                                        matrix: Qt.matrix4x4(1, 0, 0, 0,
                                            -groundTile.tileTopHeight / groundTile.width, 1, 0, 0,
                                            0, 0, 1, 0, 0, 0, 0, 1)
                                    }
                                    Image {
                                        objectName: "spaceGroundEastTexture"
                                        y: -eastFace.modelData.offset
                                        width: parent.width
                                        height: groundTile.modelData.thickness
                                        source: groundTile.modelData.source
                                        fillMode: Image.Tile
                                        verticalAlignment: Image.AlignTop
                                        horizontalAlignment: Image.AlignLeft
                                        smooth: false
                                    }
                                    Rectangle {
                                        anchors.fill: parent
                                        color: Theme.dropShadow
                                        opacity: groundTile.modelData.emissive ? 0 : 0.28
                                    }
                                }
                            }
                        }
                        // Mask the square before projecting it. A rasterized diamond no longer
                        // shares exact edges with its unmasked neighbours at fractional zoom.
                        Item {
                            objectName: "spaceGroundTop"
                            width: groundTile.width / 2
                            height: width
                            layer.enabled: groundTile.masked
                            layer.smooth: false
                            layer.textureSize: Qt.size(width * 2, height * 2)
                            layer.effect: groundTile.masked ? groundTopMaskEffect : null
                            transform: Matrix4x4 {
                                id: diamond
                                matrix: Qt.matrix4x4(1, -1, 0, groundTile.width / 2,
                                    groundTile.tileTopHeight / groundTile.width, groundTile.tileTopHeight / groundTile.width, 0, 0,
                                    0, 0, 1, 0, 0, 0, 0, 1)
                            }
                            Image {
                                objectName: "spaceGroundTopTexture"
                                rotation: root.scene.canvas.cameraOrientation * 90
                                anchors.fill: parent
                                source: groundTile.modelData.source
                                smooth: false
                            }
                            Item {
                                // Shadows and room borders are specified in projected coordinates.
                                transform: Matrix4x4 { matrix: diamond.matrix.inverted() }
                                Loader {
                                    width: groundTile.width; height: groundTile.tileTopHeight
                                    active: groundTile.modelData.active && (floorLayer.shadow.source ?? "") !== ""
                                        && floorLayer.shadow.x < groundTile.x + groundTile.width
                                        && floorLayer.shadow.x + floorLayer.shadow.width > groundTile.x
                                        && floorLayer.shadow.y < groundTile.y + groundTile.tileTopHeight
                                        && floorLayer.shadow.y + floorLayer.shadow.height > groundTile.y
                                    sourceComponent: Canvas {
                                        id: groundShadow
                                        property var shadowMask: floorLayer.shadow
                                        property var tile: groundTile.modelData
                                        onShadowMaskChanged: { if (shadowMask.source) loadImage(shadowMask.source); requestPaint() }
                                        onTileChanged: requestPaint()
                                        Component.onCompleted: if (shadowMask.source) loadImage(shadowMask.source)
                                        onImageLoaded: requestPaint()
                                        onPaint: {
                                            const ctx = getContext("2d")
                                            ctx.clearRect(0,0,width,height)
                                            if (!shadowMask.source || !isImageLoaded(shadowMask.source)) return
                                            ctx.save(); ctx.beginPath()
                                            ctx.moveTo(width/2,0);ctx.lineTo(width,height/2);ctx.lineTo(width/2,height);ctx.lineTo(0,height/2);ctx.closePath();ctx.clip()
                                            ctx.drawImage(shadowMask.source,shadowMask.x-tile.x,shadowMask.y-tile.y,shadowMask.width,shadowMask.height)
                                            ctx.restore()
                                        }
                                    }
                                }
                                Loader {
                                    width: groundTile.width; height: groundTile.tileTopHeight
                                    active: groundTile.modelData.roomTintId > 0 || groundTile.modelData.roomEdges.length > 0
                                    sourceComponent: Canvas {
                                        id: roomPaint
                                        objectName: "spaceTileRoomBorder"
                                        property var tile: groundTile.modelData
                                        Connections {
                                            target: root.scene.editor
                                            function onRoomAppearanceChanged(roomId: int) {
                                                if (roomId === groundTile.modelData.roomTintId || groundTile.modelData.roomEdges.some(edge => edge.roomId === roomId))
                                                    roomPaint.requestPaint()
                                            }
                                        }
                                        onTileChanged: requestPaint()
                                        onPaint: {
                                            const ctx=getContext("2d")
                                            ctx.clearRect(0,0,width,height)
                                            ctx.beginPath()
                                            ctx.moveTo(width/2,0); ctx.lineTo(width,height/2); ctx.lineTo(width/2,height); ctx.lineTo(0,height/2); ctx.closePath()
                                            const appearance=root.scene.editor.roomAppearance(tile.roomTintId)
                                            ctx.fillStyle=appearance.color; ctx.globalAlpha=appearance.opacity/100; ctx.fill(); ctx.globalAlpha=1
                                            for (const edge of tile.roomEdges) {
                                                ctx.lineCap = "butt"
                                                ctx.beginPath(); ctx.moveTo(edge.from.x,edge.from.y); ctx.lineTo(edge.to.x,edge.to.y)
                                                ctx.strokeStyle=root.scene.editor.roomAppearance(edge.roomId).color; ctx.lineWidth=edge.width; ctx.stroke()
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Repeater {
                id: wallItems
                model: root.scene.canvas.wallModel(floorLayer.level)
                onItemRemoved: (index, item) => (item as RenderProxy)?.detach()
                RenderProxy {
                    id: wallProxy
                    required property var wallRecord
                    modelData: wallRecord
                    renderParent: floorLayer.composited ? contents : origin
                    sourceComponent: Image {
                        objectName: "spaceWallSurface"
                        property var geometry: wallProxy.modelData
                        x: geometry.x; y: geometry.y
                        z: geometry.depth - (floorLayer.composited ? floorLayer.z : 0)
                        width: geometry.width; height: geometry.height
                        source: geometry.source
                        opacity: geometry.opacity ?? 1
                        smooth: false
                    }
                }
            }
            Repeater {
                id: objectItems
                onItemRemoved: (index, item) => (item as RenderProxy)?.detach()
                model: root.scene.canvas.objectModel(floorLayer.level)
                RenderProxy {
                    id: objectProxy
                    required property var object
                    modelData: object
                    renderParent: floorLayer.composited ? contents : origin
                    sourceComponent: Item {
                        id: objectSprite
                        property var modelData: objectProxy.modelData
                        parent: floorLayer.composited ? contents : origin
                    x: modelData.x; y: modelData.y; z: modelData.depth - (floorLayer.composited ? floorLayer.z : 0)
                        width: modelData.width ?? root.scene.canvas.spriteSize.width
                        height: modelData.height ?? root.scene.canvas.spriteSize.height
                        opacity: { const revision = root.scene.canvas.wallRenderRevision; return root.scene.canvas.wallObjectOpacity(modelData.id) }
                        Image {
                            objectName: "spaceObjectSprite"
                            anchors.fill: parent
                            source: parent.modelData.source
                            mirror: parent.modelData.mirrored ?? false
                            smooth: false
                            visible: (objectSprite.modelData.catalog ?? false) || !objectSprite.modelData.monitor
                        }
                        Loader {
                            anchors.fill: parent
                            active: (objectSprite.modelData.monitor ?? false) && (!(objectSprite.modelData.catalog ?? false)
                                || (objectSprite.modelData.surfaces ?? []).length === 0)
                            sourceComponent: SpaceMonitor {
                                id: monitorSurface
                                geometry: objectSprite.modelData
                                showLabel: root.showMonitorLabels
                                labelName: monitorSurface.showLabel ? root.monitorName(monitorSurface.geometry.id) : ""
                                labelRoom: monitorSurface.showLabel ? root.monitorRoom(monitorSurface.geometry.id) : ""
                                labelOpacity: monitorSurface.showLabel && root.scene.editor.selectedRoom > 0 && !root.scene.editor.monitorConnections.some(link =>
                                    link.objectId === monitorSurface.geometry.id && link.roomId === root.scene.editor.selectedRoom) ? 0.4 : 1
                                labelAssignment: monitorSurface.showLabel ? root.monitorAssignment(monitorSurface.geometry.id) : ""
                                labelBounds: Qt.rect((viewport.contentX - mapLayer.x) / root.zoom - origin.x - monitorSurface.geometry.x,
                                    (viewport.contentY - mapLayer.y) / root.zoom - origin.y - monitorSurface.geometry.y,
                                    viewport.width / root.zoom, viewport.height / root.zoom)
                                session: root.session
                                videoSinks: root.videoSinks
                                media: root.media
                                editing: root.scene.editor.editing
                                playbackEnabled: root.scene.monitorPlaybackEnabled
                                interactive: false
                                renderScale: root.zoom
                                inViewport: floorLayer.visible && root.monitorInViewport(geometry)
                            }
                        }
                        Repeater {
                            model: objectSprite.modelData.surfaces ?? []
                            SpaceMonitor {
                                id: catalogMonitorSurface
                                required property var modelData
                                required property int index
                                anchors.fill: parent
                                geometry: Object.assign({}, objectSprite.modelData,
                                    {quad: modelData.quad, front: true, depthMask: modelData.depthMask})
                                showLabel: root.showMonitorLabels && index === 0
                                labelName: showLabel ? root.monitorName(geometry.id) : ""
                                labelRoom: showLabel ? root.monitorRoom(geometry.id) : ""
                                labelOpacity: showLabel && root.scene.editor.selectedRoom > 0 && !root.scene.editor.monitorConnections.some(link =>
                                    link.objectId === catalogMonitorSurface.geometry.id && link.roomId === root.scene.editor.selectedRoom) ? 0.4 : 1
                                labelAssignment: showLabel ? root.monitorAssignment(geometry.id) : ""
                                labelBounds: Qt.rect((viewport.contentX - mapLayer.x) / root.zoom - origin.x - geometry.x,
                                    (viewport.contentY - mapLayer.y) / root.zoom - origin.y - geometry.y,
                                    viewport.width / root.zoom, viewport.height / root.zoom)
                                session: root.session
                                videoSinks: root.videoSinks
                                media: root.media
                                editing: root.scene.editor.editing
                                playbackEnabled: root.scene.monitorPlaybackEnabled
                                interactive: false
                                renderScale: root.zoom
                                inViewport: floorLayer.visible && root.monitorInViewport(geometry)
                            }
                        }
                        Rectangle {
                            objectName: "spaceObjectSelection"
                            x: (objectSprite.modelData.pivotX ?? root.scene.canvas.spritePivot.x) - 7; y: (objectSprite.modelData.pivotY ?? root.scene.canvas.spritePivot.y) - 4
                            width: 14; height: 8
                            radius: 4
                            color: "transparent"
                            border { width: 2; color: Theme.brand }
                            visible: root.showObjectSelection && parent.modelData.selected && !parent.modelData.monitor
                        }
                    }
                }
            }
            Repeater {
                id: remoteAvatars
                onItemRemoved: (index, item) => (item as RenderProxy)?.detach()
                model: root.occupants.filter(member => (member.floor ?? 0) === floorLayer.level)
                RenderProxy {
                    id: memberProxy
                    renderParent: floorLayer.composited ? contents : origin
                    sourceComponent: MemberAvatar {
                        id: memberAvatar
                        modelData: memberProxy.modelData
                        parent: floorLayer.composited ? contents : origin
                        visible: Math.abs(frame.floor - (modelData.floor ?? 0)) < 0.0001
                        objectName: visible ? "spaceMemberAvatar" : ""
                        z: frame.depth - (floorLayer.composited ? floorLayer.z : 0)
                    }
                }
            }
            Repeater {
                id: selfAvatar
                onItemRemoved: (index, item) => (item as RenderProxy)?.detach()
                model: root.scene.avatars.avatarFloor === floorLayer.level ? 1 : 0
                RenderProxy {
                    id: selfProxy
                    renderParent: floorLayer.composited ? contents : origin
                    sourceComponent: SelfAvatar {
                        id: ownAvatar
                        parent: floorLayer.composited ? contents : origin
                        visible: !root.selfCrossing
                        objectName: visible ? "spaceAvatar" : ""
                        z: root.scene.avatars.avatarDepth - (floorLayer.composited ? floorLayer.z : 0)
                    }
                }
            }
        }
    }

    Flickable {
        id: viewport
        anchors.fill: parent
        clip: true
        interactive: !root.scene.editor.brushTool && !middlePan.pressed
        contentWidth: Math.max(width, root.scene.canvas.extent.width * root.zoom)
        contentHeight: Math.max(height, root.scene.canvas.extent.height * root.zoom)
        boundsBehavior: Flickable.StopAtBounds
        onContentHeightChanged: contentY = Math.max(0, (contentHeight - height) / 2)
        onContentWidthChanged: contentX = Math.max(0, (contentWidth - width) / 2)
        onHeightChanged: contentY = Math.max(0, (contentHeight - height) / 2)
        onWidthChanged: contentX = Math.max(0, (contentWidth - width) / 2)
        Component.onCompleted: {
            contentX = Math.max(0, (contentWidth - width) / 2)
            contentY = Math.max(0, (contentHeight - height) / 2)
        }

        // The entire map is a sibling. Walls can cover the broadcast badge, never a popup.
        Item {
            objectName: "spaceAvatarPopups"
            z: 1
            x: mapLayer.x + origin.x * root.zoom
            y: mapLayer.y + origin.y * root.zoom
            Repeater {
                model: popups
                delegate: Loader {
                    id: popup
                    required property int index
                    required property int actor
                    required property Component body
                    required property var payload
                    required property int durationMs
                    readonly property bool own: actor === root.scene.selfUserId
                    readonly property var frame: {
                        const time = root.scene.avatars.animationTime
                        return own ? null : root.scene.avatars.memberFrame(actor)
                    }
                    readonly property real floor: own ? (root.scene.avatars.avatarMoving
                        ? root.scene.avatars.avatarVisualFloor : root.avatarFloorPosition) : frame.floor
                    readonly property bool streaming: own ? root.scene.selfStreaming
                        : (root.occupants.find(p => p.userId === actor)?.streaming ?? false)
                    sourceComponent: body
                    onLoaded: if (payload?.marks) item.marks = payload.marks
                    x: (own ? root.scene.avatars.avatarPosition.x : frame.x) * root.zoom - width / 2
                    y: ((own ? root.selfFootY : frame.y) - root.scene.avatars.avatarSize.height
                        - (streaming ? 27 : 0)) * root.zoom - height - 6
                    z: own ? root.scene.avatars.avatarDepth : frame.depth
                    opacity: root.floorOpacity(floor)
                    Timer {
                        interval: popup.durationMs
                        running: true
                        onTriggered: if (popup.index >= 0) popups.remove(popup.index)
                    }
                }
            }
        }
        Item {
            id: mapLayer
            property point hoverVertex: Qt.point(0, 0)
            property bool hoverVertexValid: false
            objectName: "spaceMapLayer"
            width: root.scene.canvas.extent.width
            height: root.scene.canvas.extent.height
            x: (viewport.contentWidth - width * root.zoom) / 2 + root.panX
            y: (viewport.contentHeight - height * root.zoom) / 2 + root.panY
            scale: root.zoom
            transformOrigin: Item.TopLeft

            Item {
                id: origin
                objectName: "spaceOrigin"
                x: root.scene.canvas.origin.x
                y: root.scene.canvas.origin.y + root.planeOffset(root.floorPosition) - root.planeOffset(root.scene.canvas.viewedFloor)

                Repeater {
                    id: floorLayers
                    onItemRemoved: (index, item) => (item as FloorLayer)?.detachContents()
                    model: root.scene.canvas.floorModel
                    delegate: FloorLayer {
                        required property var floorRecord
                        modelData: floorRecord
                    }
                }
                Loader {
                    id: flyingSelf
                    objectName: "spaceFlyingSelf"
                    active: root.selfCrossing
                    z: root.scene.avatars.avatarDepth
                    sourceComponent: SelfAvatar {
                        z: 0
                        opacity: root.floorOpacity(root.scene.avatars.avatarMoving ? root.scene.avatars.avatarVisualFloor : root.avatarFloorPosition)
                    }
                }
                Repeater {
                    id: flyingMembers
                    model: root.occupants
                    Loader {
                        id: flyingMember
                        objectName: "spaceFlyingMember"
                        required property var modelData
                        readonly property var frame: { const time = root.scene.avatars.animationTime; return root.scene.avatars.memberFrame(modelData.userId) }
                        active: Math.abs(frame.floor - (modelData.floor ?? 0)) >= 0.0001
                        z: frame.depth
                        sourceComponent: MemberAvatar {
                            modelData: flyingMember.modelData
                            z: 0
                            opacity: root.floorOpacity(frame.floor)
                        }
                    }
                }
            }
            Item {
                id: roomOverlay
                // Keep the backing texture bounded even for a sparse, very large floor.
                x: (viewport.contentX - mapLayer.x) / root.zoom
                y: (viewport.contentY - mapLayer.y) / root.zoom
                width: Math.ceil(viewport.width / root.zoom)
                height: Math.ceil(viewport.height / root.zoom)
                property int revision: 0
                readonly property var extension: {
                    const version = revision
                    const tool = root.scene.editor.tool
                    return root.scene.editor.floorExtension()
                }
                readonly property var draft: root.scene.editor.roomDraft
                readonly property var draftGrid: root.scene.editor.roomDraftGrid
                readonly property color draftColor: root.scene.editor.roomColor
                readonly property real draftOpacity: root.scene.editor.roomFillOpacity / 100
                readonly property var bounds: root.scene.editor.boundsPreview
                readonly property var changes: root.scene.editor.boundsChanges
                readonly property var brushCells: {
                    const version = revision
                    return root.scene.editor.brushTool && mapMouse.containsMouse
                        ? root.scene.editor.brushPreview(mapMouse.brushPoint) : []
                }
                readonly property point cursorPoint: mapLayer.hoverVertex
                readonly property bool cursorVisible: root.scene.editor.tool === App.SpaceEditSession.DrawRoom
                    && mapMouse.containsMouse && mapLayer.hoverVertexValid
                readonly property bool hasContent: extension.length > 0 || draft.length > 0 || cursorVisible
                    || changes.length > 0 || bounds.length >= 3 || brushCells.length > 0
                visible: hasContent
                Loader {
                    anchors.fill: parent
                    active: roomOverlay.hasContent
                    sourceComponent: Canvas {
                        id: overlayCanvas
                        Connections {
                            target: roomOverlay
                            function onXChanged() { overlayCanvas.requestPaint() }
                            function onYChanged() { overlayCanvas.requestPaint() }
                            function onWidthChanged() { overlayCanvas.requestPaint() }
                            function onHeightChanged() { overlayCanvas.requestPaint() }
                            function onExtensionChanged() { overlayCanvas.requestPaint() }
                            function onDraftChanged() { overlayCanvas.requestPaint() }
                            function onDraftGridChanged() { overlayCanvas.requestPaint() }
                            function onDraftColorChanged() { overlayCanvas.requestPaint() }
                            function onDraftOpacityChanged() { overlayCanvas.requestPaint() }
                            function onBoundsChanged() { overlayCanvas.requestPaint() }
                            function onChangesChanged() { overlayCanvas.requestPaint() }
                            function onBrushCellsChanged() { overlayCanvas.requestPaint() }
                            function onCursorPointChanged() { overlayCanvas.requestPaint() }
                            function onCursorVisibleChanged() { overlayCanvas.requestPaint() }
                        }
                        Connections {
                            target: origin
                            function onXChanged() { overlayCanvas.requestPaint() }
                            function onYChanged() { overlayCanvas.requestPaint() }
                        }
                        function paintGrid(ctx: var, grid: var, tint: color, opacity: real, lineWidth: real) {
                            ctx.beginPath()
                            for (const tile of grid.tiles) {
                                ctx.moveTo(tile[0].x, tile[0].y)
                                for (let i = 1; i < tile.length; ++i)
                                    ctx.lineTo(tile[i].x, tile[i].y)
                                ctx.closePath()
                            }
                            ctx.fillStyle = tint
                            ctx.globalAlpha = opacity
                            ctx.fill()
                            ctx.globalAlpha = 1
                            ctx.beginPath()
                            for (const edge of grid.edges) {
                                ctx.moveTo(edge[0].x, edge[0].y)
                                ctx.lineTo(edge[1].x, edge[1].y)
                            }
                            ctx.strokeStyle = tint
                            ctx.lineWidth = lineWidth
                            ctx.lineCap = "square"
                            ctx.stroke()
                        }
                        function gridSegment(ctx: var, first: point, last: point) {
                            const path = root.scene.canvas.gridSegment(first, last)
                            if (!path.length) return
                            ctx.moveTo(path[0].x, path[0].y)
                            for (let i = 1; i < path.length; ++i)
                                ctx.lineTo(path[i].x, path[i].y)
                        }
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            ctx.save()
                            ctx.translate(origin.x - roomOverlay.x, origin.y - roomOverlay.y)
                            if (roomOverlay.extension.length) {
                                ctx.beginPath()
                                for (const quad of roomOverlay.extension) {
                                    ctx.moveTo(quad[0].x, quad[0].y)
                                    for (let i = 1; i < quad.length; ++i) ctx.lineTo(quad[i].x, quad[i].y)
                                    ctx.closePath()
                                }
                                ctx.strokeStyle = Theme.textMuted
                                ctx.lineWidth = 1 / root.zoom
                                ctx.globalAlpha = 0.45
                                ctx.stroke()
                                ctx.globalAlpha = 1
                            }
                            if (roomOverlay.draft.length >= 3) {
                                paintGrid(ctx, roomOverlay.draftGrid, roomOverlay.draftColor, roomOverlay.draftOpacity, 2)
                            } else if (roomOverlay.draft.length === 2) {
                                ctx.beginPath()
                                gridSegment(ctx, roomOverlay.draft[0], roomOverlay.draft[1])
                                ctx.strokeStyle = roomOverlay.draftColor
                                ctx.lineWidth = 2
                                ctx.stroke()
                            }
                            ctx.fillStyle = roomOverlay.draftColor
                            for (let i = 0; i < roomOverlay.draft.length; ++i) {
                                ctx.beginPath()
                                ctx.arc(roomOverlay.draft[i].x, roomOverlay.draft[i].y, i === 0 ? 6 : 4, 0, Math.PI * 2)
                                ctx.fill()
                            }
                            if (roomOverlay.cursorVisible) {
                                const projected = root.scene.canvas.projectVertex(roomOverlay.cursorPoint)
                                const px = projected.x, py = projected.y
                                ctx.strokeStyle = roomOverlay.draftColor
                                ctx.lineWidth = 2
                                if (roomOverlay.draft.length > 0) {
                                    ctx.beginPath()
                                    gridSegment(ctx, roomOverlay.draft[roomOverlay.draft.length - 1], Qt.point(px, py))
                                    ctx.globalAlpha = 0.6
                                    ctx.stroke()
                                    ctx.globalAlpha = 1
                                }
                                ctx.beginPath()
                                ctx.arc(px, py, 7, 0, Math.PI * 2)
                                ctx.stroke()
                            }
                            for (const change of roomOverlay.changes) {
                                if (change.points.length < 3)
                                    continue
                                ctx.beginPath()
                                ctx.moveTo(change.points[0].x, change.points[0].y)
                                for (let i = 1; i < change.points.length; ++i)
                                    ctx.lineTo(change.points[i].x, change.points[i].y)
                                ctx.closePath()
                                ctx.fillStyle = change.added ? Theme.green : Theme.danger
                                ctx.globalAlpha = change.filled ? 0.30 : 0.08
                                ctx.fill()
                                ctx.globalAlpha = 1
                                if (!change.filled) {
                                    ctx.strokeStyle = Theme.green
                                    ctx.stroke()
                                }
                            }
                            if (roomOverlay.bounds.length >= 3) {
                                ctx.beginPath()
                                ctx.moveTo(roomOverlay.bounds[0].x, roomOverlay.bounds[0].y)
                                for (let i = 1; i < roomOverlay.bounds.length; ++i)
                                    ctx.lineTo(roomOverlay.bounds[i].x, roomOverlay.bounds[i].y)
                                ctx.closePath()
                                ctx.strokeStyle = root.scene.editor.boundsValid ? Theme.green : Theme.danger
                                ctx.lineWidth = 3
                                ctx.stroke()
                            }
                            for (const cell of roomOverlay.brushCells) {
                                if (cell.length !== 4) continue;
                                ctx.beginPath(); ctx.moveTo(cell[0].x, cell[0].y);
                                for (let i = 1; i < 4; ++i) ctx.lineTo(cell[i].x, cell[i].y);
                                ctx.closePath(); ctx.fillStyle = Theme.brand; ctx.globalAlpha = 0.25; ctx.fill();
                                ctx.globalAlpha = 1; ctx.strokeStyle = Theme.brand; ctx.lineWidth = 2; ctx.stroke();
                            }
                            ctx.restore()
                        }
                    }
                }
            }
            MouseArea {
                id: mapMouse
                property bool painting: false
                property point brushPoint: Qt.point(0,0)
                function paintAt(point: point, begin: bool) {
                    const before = origin.mapToItem(root, 0, 0)
                    if (begin) root.scene.editor.beginStroke(point)
                    else root.scene.editor.continueStroke(point)
                    keepOrigin(before)
                }
                function keepOrigin(before: point) {
                    const after = origin.mapToItem(root, 0, 0)
                    root.panX += before.x - after.x
                    root.panY += before.y - after.y
                }
                function finishPainting() {
                    if (painting) {
                        const before = origin.mapToItem(root, 0, 0)
                        root.scene.editor.endStroke()
                        keepOrigin(before)
                    }
                    painting = false
                }
                preventStealing: painting
                onPressed: mouse => {
                    if (middlePan.pressed) { mouse.accepted = false; return }
                    root.forceActiveFocus(Qt.MouseFocusReason)
                    if (root.scene.editor.strokeTool && mouse.button === Qt.LeftButton) {
                        painting=true;
                        brushPoint=Qt.point(mouse.x + mapMouse.x - origin.x, mouse.y + mapMouse.y - origin.y);
                        paintAt(brushPoint, true)
                    }
                }
                onReleased: finishPainting()
                onCanceled: finishPainting()
                enabled: Math.abs(root.floorPosition-root.scene.canvas.viewedFloor)<0.001 && Math.abs(root.avatarFloorPosition-root.scene.avatars.avatarFloor)<0.001
                x: root.scene.editor.brushTool ? roomOverlay.x : 0
                y: root.scene.editor.brushTool ? roomOverlay.y : 0
                width: root.scene.editor.brushTool ? roomOverlay.width : mapLayer.width
                height: root.scene.editor.brushTool ? roomOverlay.height : mapLayer.height
                acceptedButtons: Qt.LeftButton | Qt.RightButton
                hoverEnabled: root.scene.editor.tool === App.SpaceEditSession.DrawRoom || root.scene.editor.brushTool || root.scene.editor.wallTool
                cursorShape: root.scene.editor.tool === App.SpaceEditSession.DrawRoom || root.scene.editor.brushTool || root.scene.editor.wallTool ? Qt.CrossCursor : Qt.ArrowCursor
                onPositionChanged: mouse => {
                    const px = mouse.x + mapMouse.x - origin.x
                    const py = mouse.y + mapMouse.y - origin.y
                    if (painting || root.scene.editor.brushTool)
                        brushPoint = Qt.point(px, py)
                    if (painting)
                        paintAt(brushPoint, false)
                    if (root.scene.editor.tool === App.SpaceEditSession.DrawRoom) {
                        const vertex = root.scene.canvas.gridVertex(Qt.point(px, py))
                        if (vertex.x !== mapLayer.hoverVertex.x || vertex.y !== mapLayer.hoverVertex.y)
                            mapLayer.hoverVertex = vertex
                        const gx = vertex.x, gy = vertex.y
                        mapLayer.hoverVertexValid = gx >= root.scene.editor.mapLeft && gx <= root.scene.editor.mapRight
                            && gy >= root.scene.editor.mapTop && gy <= root.scene.editor.mapBottom
                    }
                }
                onClicked: mouse => {
                    if (root.scene.editor.strokeTool && mouse.button === Qt.LeftButton) return;
                    const point = Qt.point(mouse.x + mapMouse.x - origin.x, mouse.y + mapMouse.y - origin.y)
                    if (mouse.button === Qt.LeftButton) {
                        const own = flyingSelf.item as SpaceAvatar
                        if (own && own.opacity > 0.5 && own.broadcastHit(point)) {
                            root.broadcastRequested(root.scene.selfUserId); return
                        }
                        for (let i = flyingMembers.count - 1; i >= 0; --i) {
                            const loader = flyingMembers.itemAt(i) as Loader
                            const avatar = loader?.item as SpaceAvatar
                            if (avatar && avatar.opacity > 0.5 && avatar.broadcastHit(point)) {
                                root.broadcastRequested(avatar.userId); return
                            }
                        }
                        for (let i = floorLayers.count - 1; i >= 0; --i) {
                            const floor = floorLayers.itemAt(i) as FloorLayer
                            const broadcast = floor ? floor.broadcastAt(point) : -1
                            if (broadcast >= 0) { root.broadcastRequested(broadcast); return }
                        }
                    }
                    if (mouse.button === Qt.LeftButton && !root.scene.editor.editing && root.session) {
                        const monitor = root.scene.canvas.monitorAt(point)
                        if (monitor > 0) { root.session.openMonitor(monitor); return }
                    }
                    const member = root.scene.canvas.memberAt(point)
                    if (member > 0 && mouse.button === Qt.RightButton) root.memberMenuRequested(member, mapMouse, mouse.x, mouse.y)
                    else if (member > 0) root.memberProfileRequested(member, mapMouse)
                    else if (mouse.button === Qt.LeftButton) root.scene.editor.click(point)
                }
            }
        }
    }
    MouseArea {
        id: middlePan
        objectName: "spaceMiddlePan"
        anchors.fill: parent
        acceptedButtons: root.panTool ? Qt.MiddleButton | Qt.LeftButton : Qt.MiddleButton
        preventStealing: true
        cursorShape: pressed ? Qt.ClosedHandCursor : root.panTool ? Qt.OpenHandCursor : mapMouse.cursorShape
        property point lastPoint: Qt.point(0, 0)
        onPressed: mouse => {
            root.forceActiveFocus(Qt.MouseFocusReason)
            mapMouse.finishPainting()
            viewport.cancelFlick()
            lastPoint = Qt.point(mouse.x, mouse.y)
        }
        onPositionChanged: mouse => {
            if (!pressed) return
            root.panX += mouse.x - lastPoint.x
            root.panY += mouse.y - lastPoint.y
            lastPoint = Qt.point(mouse.x, mouse.y)
        }
    }
    Rectangle {
        anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: Theme.space12 }
        visible: (!root.scene.live || root.scene.editor.editing) && root.scene.editor.tool === App.SpaceEditSession.DrawRoom && !root.scene.editor.boundsPending
        width: draftActions.implicitWidth + Theme.space16
        height: draftActions.implicitHeight + Theme.space16
        color: Theme.bgSecondary
        radius: Theme.radiusControl
        Row {
            id: draftActions
            anchors.centerIn: parent
            spacing: Theme.space4

            DiscordButton {
                objectName: "spaceUndoRoomCorner"
                text: qsTr("Undo corner")
                compact: true
                variant: "neutral"
                enabled: root.scene.editor.roomDraft.length > 0
                onClicked: root.scene.editor.undoRoomVertex()
            }

        }
    }
}
