pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import driscord
import driscord as App

// A server's rounded square: its avatar, or the initials of its name while it
// has none or the image is still loading.
Rectangle {
    id: root

    property App.AvatarTint avatarTint: null
    property string name: ""
    property string avatarUrl: ""
    property bool lit: false
    readonly property string glyph: root.acronym(root.name)
    readonly property bool pictured: picture.status === Image.Ready
    readonly property real radiusRatio: Theme.classicChrome ? 0
        : root.width > 0
        ? Math.min(0.5, Math.max(0, root.radius / root.width))
        : Math.min(0.5, Math.max(0, Theme.radiusSurface / Theme.serverIconSize))
    readonly property string maskShape: root.radiusRatio > 0
        ? "rounded:" + root.radiusRatio.toFixed(4) : ""
    readonly property bool premasked: root.avatarTint !== null
        && root.avatarTint.images !== null
        && root.avatarUrl !== ""
    readonly property bool useEffectMask: !root.premasked
        && GraphicsInfo.api !== GraphicsInfo.Software
        && GraphicsInfo.api !== GraphicsInfo.Unknown

    radius: Theme.classicChrome ? 0 : Theme.radiusSurface * width / Theme.serverIconSize
    color: root.lit ? Theme.brand : Theme.railIcon
    antialiasing: !Theme.classicChrome
    Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }

    ClassicBevel {
        z: 2
        anchors.fill: parent
        visible: Theme.classicChrome
        raised: !root.lit
    }

    Text {
        anchors.centerIn: parent
        visible: !root.pictured
        text: root.glyph
        textFormat: Text.PlainText
        color: root.lit ? Theme.textOnAccent : Theme.textNormal
        font {
            pixelSize: Math.round((root.glyph.length > 2 ? Theme.fontMd : root.glyph.length > 1 ? Theme.fontLg : Theme.fontTitle)
                                  * root.height / Theme.serverIconSize)
            weight: Font.DemiBold
        }
        Behavior on color { ColorAnimation { duration: Theme.animFast; easing.type: Theme.easeStandard } }
    }

    Image {
        id: picture
        objectName: "serverIconImage"
        anchors.fill: parent
        source: root.avatarTint && root.avatarTint.images
            ? root.avatarTint.images.source(root.avatarUrl, String(root.avatarTint.images.epoch), root.maskShape)
            : root.avatarUrl
        fillMode: Image.PreserveAspectCrop
        clip: picture.visible && (!root.premasked || Math.abs(root.width - root.height) > 0.5)
        sourceSize: Qt.size(Math.ceil(root.width * Screen.devicePixelRatio), Math.ceil(root.height * Screen.devicePixelRatio))
        smooth: true
        mipmap: true
        cache: true
        asynchronous: true
        visible: root.pictured && !root.useEffectMask
    }

    Loader {
        id: maskEffectLoader
        anchors.fill: parent
        active: root.useEffectMask && root.pictured
        sourceComponent: Item {
            anchors.fill: parent

            Rectangle {
                id: mask
                anchors.fill: parent
                radius: root.radius
                color: Theme.mask
                antialiasing: true
                visible: false
                layer.enabled: root.visible
                layer.smooth: true
            }

            MultiEffect {
                anchors.fill: parent
                source: picture
                maskEnabled: true
                maskSource: mask
                maskThresholdMin: 0.5
                maskSpreadAtMin: 1.0
            }
        }
    }

    // The first letter of up to three words, as Discord shows a server
    // without an icon ("Driscord Team" -> "DT").
    function acronym(name: string): string {
        return name.trim().split(/\s+/).filter(word => word.length > 0).slice(0, 3)
            .map(word => String.fromCodePoint(word.codePointAt(0))).join("").toUpperCase()
    }
}
