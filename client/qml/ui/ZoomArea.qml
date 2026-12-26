import QtQuick
import driscord

MouseArea {
    id: root

    property bool zoomEnabled: true
    property bool panEnabled: true
    property bool dragWindow: false
    property bool moved: false
    property point last

    signal zoomed(real x, real y, real factor)
    signal panned(real dx, real dy)

    onPressed: (mouse) => {
        root.last = Qt.point(mouse.x, mouse.y)
        root.moved = false
    }
    onPositionChanged: (mouse) => {
        if (!(mouse.buttons & Qt.LeftButton) || (!root.panEnabled && (!root.dragWindow || root.moved)))
            return
        const dx = mouse.x - root.last.x
        const dy = mouse.y - root.last.y
        if (!root.moved && Math.hypot(dx, dy) < root.drag.threshold)
            return
        root.moved = true
        root.last = Qt.point(mouse.x, mouse.y)
        if (root.panEnabled)
            root.panned(dx, dy)
        else
            (root.Window.window as StreamWindow)?.startSystemMove()
    }
    onWheel: (wheel) => {
        const pixels = wheel.pixelDelta.x !== 0 || wheel.pixelDelta.y !== 0
        const touchpad = !(wheel.modifiers & Qt.ControlModifier) && (pixels || wheel.phase !== Qt.NoScrollPhase
            || wheel.angleDelta.x !== 0 || wheel.angleDelta.y % 120 !== 0)
        if (touchpad ? !root.panEnabled : !root.zoomEnabled) {
            wheel.accepted = false
            return
        }
        if (!touchpad)
            root.zoomed(wheel.x, wheel.y, Math.pow(1.0015, wheel.angleDelta.y))
        else if (pixels)
            root.panned(wheel.pixelDelta.x, wheel.pixelDelta.y)
        else
            root.panned(wheel.angleDelta.x / 2, wheel.angleDelta.y / 2)
    }

    PinchHandler {
        id: pinch
        objectName: "zoomPinch"
        target: null
        enabled: root.zoomEnabled
        onScaleChanged: (delta) => root.zoomed(pinch.centroid.position.x, pinch.centroid.position.y, delta)
        onTranslationChanged: (delta) => {
            if (root.panEnabled)
                root.panned(delta.x, delta.y)
        }
    }

    function clampPan(pan: real, start: real, size: real, view: real, zoom: real): real {
        if (size * zoom <= view)
            return (view - size * zoom) / 2 - start * zoom
        return Math.max(view - (start + size) * zoom, Math.min(-start * zoom, pan))
    }
}
