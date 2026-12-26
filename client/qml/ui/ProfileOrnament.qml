pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window as QuickWindow
import driscord
import "ornaments.mjs" as Ornaments

Item {
    id: root

    property var effect: null
    property var frame: null
    property bool motionActive: true
    property bool appearancePreview: false
    property real effectHeight: height
    property real cornerRadius: Theme.cornerRadius(Theme.radiusSurface)

    readonly property bool appearanceEnabled: !Theme.simpleAppearance || root.appearancePreview
    readonly property color effectColor: root.effect?.color ?? Theme.brand
    readonly property color effectAccent: root.effect?.accent ?? root.effectColor
    readonly property color frameColor: root.frame?.color ?? Theme.brand
    readonly property color frameAccent: root.frame?.accent ?? root.frameColor
    readonly property var effectArtwork: Ornaments.resolveOrnament(Theme.paletteId, "effect", root.effect)
    readonly property var frameArtwork: Ornaments.resolveOrnament(Theme.paletteId, "frame", root.frame)
    readonly property var effectAsset: root.effectArtwork.asset
    readonly property var frameAsset: root.frameArtwork.asset
    readonly property bool effectAssetValid: typeof root.effectAsset?.url === "string" && root.effectAsset.url !== ""
        && Number.isInteger(root.effectAsset.frames) && root.effectAsset.frames >= 2 && root.effectAsset.frames <= 60
        && Number.isInteger(root.effectAsset.fps) && root.effectAsset.fps >= 1 && root.effectAsset.fps <= 30
    readonly property bool frameAssetValid: typeof root.frameAsset?.url === "string" && root.frameAsset.url !== ""
        && Number.isInteger(root.frameAsset.slice) && root.frameAsset.slice > 0
    readonly property int effectFrames: root.effectAssetValid ? root.effectAsset.frames : 1
    readonly property int effectColumns: Math.min(8, root.effectFrames)
    readonly property int effectRows: Math.ceil(root.effectFrames / 8)
    readonly property int frameSlice: root.frameAssetValid ? root.frameAsset.slice : 0
    readonly property real frameAssetScale: root.frameSlice > 0 && root.width > 0 && root.height > 0
        ? Math.min(1, root.width / (2 * root.frameSlice + 1), root.height / (2 * root.frameSlice + 1)) : 1
    readonly property bool effectAssetReady: root.appearanceEnabled && root.effectAssetValid && effectAtlas.status === Image.Ready
        && effectAtlas.sourceSize.width > 0 && effectAtlas.sourceSize.height > 0
        && effectAtlas.sourceSize.width % root.effectColumns === 0
        && effectAtlas.sourceSize.height % root.effectRows === 0
    readonly property bool frameAssetReady: root.appearanceEnabled && root.frameAssetValid && frameImage.status === BorderImage.Ready
        && frameImage.sourceSize.width > 2 * root.frameSlice
        && frameImage.sourceSize.height > 2 * root.frameSlice
    readonly property bool effectVisible: root.effectAssetReady || (root.appearanceEnabled && !!root.effectArtwork.paint)
    readonly property bool frameVisible: root.frameAssetReady || (root.appearanceEnabled && !!root.frameArtwork.paint)
    readonly property var hostWindow: QuickWindow.Window.window
    readonly property bool motionVisible: root.visible
        && (!root.hostWindow || (root.hostWindow.visible && root.hostWindow.visibility !== QuickWindow.Window.Minimized))
    readonly property bool playing: root.motionVisible && root.effectVisible && root.effectHeight > 0
        && root.motionActive && !Theme.reducedMotion
    property int effectFrame: 0
    property real phase: 0

    onEffectAssetChanged: root.effectFrame = 0
    Connections {
        target: Theme
        function onReducedMotionChanged() {
            if (Theme.reducedMotion)
                root.effectFrame = 0;
        }
    }

    clip: true
    Accessible.ignored: true

    function tint(ink: color, opacity: real): color {
        return Theme.rgbaColor(ink.r, ink.g, ink.b, opacity);
    }

    component ArtworkCanvas: Canvas {
        id: canvas
        required property var draw
        required property color ink
        required property color accent
        readonly property real curve: root.cornerRadius

        onAvailableChanged: if (available) requestPaint()
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onDrawChanged: requestPaint()
        onInkChanged: requestPaint()
        onAccentChanged: requestPaint()
        onCurveChanged: requestPaint()

        onPaint: {
            const painter = canvas.getContext("2d");
            painter.reset();
            painter.clearRect(0, 0, canvas.width, canvas.height);
            if (canvas.draw)
                canvas.draw(painter, {width: canvas.width, height: canvas.height, ink: canvas.ink,
                    accent: canvas.accent, curve: canvas.curve, tint: root.tint, spaces: Theme});
        }
    }

    SequentialAnimation {
        running: root.playing && !root.effectAssetReady
        loops: Animation.Infinite

        NumberAnimation {
            target: root
            property: "phase"
            from: 0
            to: 1
            duration: 2600
            easing.type: Easing.InOutSine
        }
        NumberAnimation {
            target: root
            property: "phase"
            from: 1
            to: 0
            duration: 2600
            easing.type: Easing.InOutSine
        }
    }

    RoundedClip {
        id: effectBanner
        objectName: "profileEffectAsset"
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: Math.max(0, Math.min(root.height, root.effectHeight))
        radius: root.cornerRadius
        visible: root.effectAssetReady

        // Atlas cells use up to eight columns; the final row may have empty cells.
        Image {
            id: effectAtlas
            objectName: "profileEffectAtlas"
            source: root.appearanceEnabled && root.effectAssetValid ? root.effectAsset.url : ""
            width: parent.width * root.effectColumns
            height: parent.height * root.effectRows
            x: -(root.effectFrame % root.effectColumns) * parent.width
            y: -Math.floor(root.effectFrame / root.effectColumns) * parent.height
            fillMode: Image.Stretch
            asynchronous: true
            smooth: true
            cache: true
        }
    }

    Loader {
        id: effectLayer
        objectName: "profileEffectArtwork"
        anchors.fill: effectBanner
        readonly property var draw: root.effectAssetReady ? root.effectArtwork.overlay : root.effectArtwork.paint
        active: root.visible && root.effectVisible && !!draw && height > 0
        visible: active
        opacity: root.playing && !root.effectAssetReady ? 0.76 + root.phase * 0.24 : 1

        sourceComponent: ArtworkCanvas {
            draw: effectLayer.draw
            ink: root.effectColor
            accent: root.effectAccent
        }
    }

    Timer {
        interval: root.effectAssetValid ? 1000 / root.effectAsset.fps : 1000
        repeat: true
        running: root.playing && root.effectAssetReady
        onTriggered: root.effectFrame = (root.effectFrame + 1) % root.effectFrames
    }

    Loader {
        objectName: "profileFrameArtwork"
        anchors.fill: parent
        active: root.visible && root.frameVisible && !root.frameAssetReady
        visible: active

        sourceComponent: ArtworkCanvas {
            draw: root.frameArtwork.paint
            ink: root.frameColor
            accent: root.frameAccent
        }
    }

    BorderImage {
        id: frameImage
        objectName: "profileFrameAsset"
        // Keep the source slices intact, shrinking all corners together in tiny previews.
        anchors.centerIn: parent
        width: root.width / root.frameAssetScale
        height: root.height / root.frameAssetScale
        scale: root.frameAssetScale
        source: root.appearanceEnabled && root.frameAssetValid ? root.frameAsset.url : ""
        border {
            left: root.frameSlice
            right: root.frameSlice
            top: root.frameSlice
            bottom: root.frameSlice
        }
        horizontalTileMode: BorderImage.Stretch
        verticalTileMode: BorderImage.Stretch
        asynchronous: true
        smooth: true
        cache: true
        visible: root.frameAssetReady
    }
}
