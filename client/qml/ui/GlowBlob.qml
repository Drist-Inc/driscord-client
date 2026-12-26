import QtQuick
import QtQuick.Effects
import driscord

// A soft coloured glow drifting between two points of its parent, given as
// fractions of the parent's size. A small disc is blurred once and scaled up,
// so the glow stays cheap however large it is; the drift runs on the render
// thread and only while `running`.
Item {
    id: root

    property color tint: Theme.brand
    property point from: Qt.point(0.25, 0.25)
    property point to: Qt.point(0.75, 0.75)
    property int period: Theme.animAmbient
    property bool running: false

    readonly property real fromX: (parent ? parent.width * from.x : 0) - width / 2
    readonly property real fromY: (parent ? parent.height * from.y : 0) - height / 2
    readonly property real toX: (parent ? parent.width * to.x : 0) - width / 2
    readonly property real toY: (parent ? parent.height * to.y : 0) - height / 2
    readonly property bool softwareBackend: Theme.softwareRendering || GraphicsInfo.api === GraphicsInfo.Software
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property bool windowActive: Window.window === null || Window.active

    width: 160; height: 160
    x: fromX; y: fromY
    scale: 4
    Accessible.ignored: true

    Rectangle { id: disc; anchors.fill: parent; radius: width / 2; color: root.tint; visible: false }
    MultiEffect {
        anchors.fill: parent
        source: disc
        visible: !Theme.simpleAppearance && !root.softwareBackend
        blurEnabled: true
        blur: 1.0
        blurMax: 64
    }

    SequentialAnimation {
        objectName: "glowDriftAnimation"
        running: root.running && root.visible && root.windowVisible && root.windowActive && !Theme.reducedMotion && !Theme.simpleAppearance && !root.softwareBackend
        loops: Animation.Infinite
        ParallelAnimation {
            XAnimator { target: root; from: root.fromX; to: root.toX; duration: root.period; easing.type: Theme.easeAmbient }
            YAnimator { target: root; from: root.fromY; to: root.toY; duration: root.period; easing.type: Theme.easeAmbient }
        }
        ParallelAnimation {
            XAnimator { target: root; from: root.toX; to: root.fromX; duration: root.period; easing.type: Theme.easeAmbient }
            YAnimator { target: root; from: root.toY; to: root.fromY; duration: root.period; easing.type: Theme.easeAmbient }
        }
    }
}
