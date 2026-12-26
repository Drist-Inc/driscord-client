pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import driscord

Loader {
    id: root

    property url sourceUrl: Theme.wallpaperSource
    property color surface: Theme.bgPrimary
    property real blurAmount: Theme.wallpaperBlur
    property real brightness: Theme.wallpaperBrightness
    property real tintOpacity: 0.86
    readonly property bool ready: (root.item as WallpaperImage)?.imageReady ?? false

    active: root.sourceUrl.toString() !== ""
    Accessible.ignored: true
    sourceComponent: WallpaperImage {}

    component WallpaperImage: Item {
        readonly property bool imageReady: picture.status === Image.Ready
        clip: true
        visible: picture.status === Image.Ready
        layer.enabled: visible && root.blurAmount > 0 && GraphicsInfo.api !== GraphicsInfo.Software

        Image {
            id: picture
            anchors.fill: parent
            source: root.sourceUrl
            asynchronous: true
            autoTransform: true
            fillMode: Image.PreserveAspectCrop
            sourceSize.width: 1920
            sourceSize.height: 1920
            visible: root.blurAmount === 0 || GraphicsInfo.api === GraphicsInfo.Software
        }
        MultiEffect {
            anchors.fill: parent
            source: picture
            visible: root.blurAmount > 0 && GraphicsInfo.api !== GraphicsInfo.Software
            blurEnabled: visible
            blur: root.blurAmount
            autoPaddingEnabled: false
        }
        Rectangle {
            anchors.fill: parent
            color: Theme.wallpaperShade
            opacity: 1 - root.brightness
        }
        Rectangle {
            anchors.fill: parent
            color: root.surface
            opacity: root.tintOpacity
        }
    }
}
