pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Shapes
import driscord

// The gradient includes the halo beyond the original disc.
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

    Shape {
        id: glow
        anchors.centerIn: parent
        width: root.width * 1.8
        height: width
        visible: !Theme.simpleAppearance && !root.softwareBackend

        ShapePath {
            strokeWidth: -1
            fillGradient: RadialGradient {
                centerX: glow.width / 2
                centerY: glow.height / 2
                focalX: centerX
                focalY: centerY
                centerRadius: centerX
                GradientStop { position: 0; color: root.tint }
                GradientStop { position: 0.25; color: Qt.alpha(root.tint, root.tint.a * 0.90) }
                GradientStop { position: 0.55; color: Qt.alpha(root.tint, root.tint.a * 0.44) }
                GradientStop { position: 0.80; color: Qt.alpha(root.tint, root.tint.a * 0.07) }
                GradientStop { position: 1; color: Qt.alpha(root.tint, 0) }
            }
            PathRectangle { width: glow.width; height: glow.height }
        }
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
