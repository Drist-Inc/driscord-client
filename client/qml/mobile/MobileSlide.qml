import QtQuick
import driscord

// Animate only the incoming page. Navigation never waits for the previous page.
Translate {
    id: slide

    required property int depth
    property int previousDepth: -1
    readonly property bool motionEnabled: !Theme.reducedMotion && depth >= 0
    readonly property NumberAnimation motion: NumberAnimation {
        target: slide
        property: "x"
        to: 0
        duration: Theme.animNormal
        easing.type: Theme.easeStandard
    }

    onMotionEnabledChanged: if (!motionEnabled) {
        motion.stop();
        x = 0;
    }
    onDepthChanged: {
        if (motionEnabled && previousDepth >= 0) {
            motion.stop();
            x = depth > previousDepth ? Theme.space12 : -Theme.space12;
            motion.start();
        }
        previousDepth = depth;
    }
    Component.onCompleted: previousDepth = depth
}
