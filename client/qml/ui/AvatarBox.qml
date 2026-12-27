pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects
import driscord
import driscord as App
import "ornaments.mjs" as Ornaments

Item {
    id: root

    required property App.AvatarTint avatarTint

    property string avatarUrl: ""
    property string displayName: ""
    property string decoration: ""
    readonly property var frameDecoration: root.decoration !== "" && !Theme.simpleAppearance
        ? Theme.avatarFrame(root.decoration) : null
    readonly property string ornamentShape: root.frameDecoration?.shape ?? ""
    readonly property var artwork: Ornaments.resolveOrnament(Theme.paletteId, "avatar", root.frameDecoration)
    readonly property bool hasOrnament: !!root.artwork.paint
    readonly property string frameAssetUrl: typeof root.artwork.asset?.url === "string" ? root.artwork.asset.url : ""
    readonly property bool frameAssetReady: root.frameAssetUrl !== ""
        && ((frameAssetLoader.item as Image)?.status ?? Image.Null) === Image.Ready
    property int size: 32
    readonly property real ornamentScale: 1.28
    readonly property real decoratedSize: root.hasOrnament || root.frameAssetUrl !== "" ? root.size * root.ornamentScale : root.size
    property int sourcePixelSize: Math.ceil(root.size * Screen.devicePixelRatio)
    property bool circular: true
    readonly property bool effectiveCircular: root.circular && !Theme.classicChrome
    readonly property bool useMask: root.effectiveCircular && GraphicsInfo.api !== GraphicsInfo.Software
        && GraphicsInfo.api !== GraphicsInfo.Unknown
    readonly property bool premaskedAvatar: root.effectiveCircular && root.avatarTint.images !== null && root.pictureUrl !== ""
    readonly property bool needsEffectMask: root.useMask && (root.showingReel || !root.premaskedAvatar)
    readonly property alias posterSource: avatarImg.source
    readonly property bool showingReel: !Theme.reducedMotion && ((reelLoader.item as ReelView)?.ready ?? false)
    readonly property bool imageReady: root.showingReel || avatarImg.status === Image.Ready
    property bool speaking: false
    // Plays the avatar's animation; silence holds the frame.
    property bool animating: root.speaking
    property bool animateWhileInactive: false

    // An animated avatar's URL carries its reel in the fragment, as
    // "#reel=<frames>,<fps>,<url>": user_models::avatarUrl in C++ puts it there.
    readonly property int reelMark: root.avatarUrl.indexOf("#reel=")
    readonly property string pictureUrl: root.reelMark < 0 ? root.avatarUrl : root.avatarUrl.slice(0, root.reelMark)
    readonly property var reel: {
        if (root.reelMark < 0)
            return null;
        const parts = root.avatarUrl.slice(root.reelMark + 6).split(",");
        const frames = parseInt(parts[0]);
        const fps = parseInt(parts[1]);
        return parts.length >= 3 && frames >= 2 && fps >= 1 ? {
            frames: frames,
            fps: fps,
            url: parts.slice(2).join(",")
        } : null;
    }
    // Fetch the reel on first playback and retain it while the poster is in use.
    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property bool animateReel: root.animating && !Theme.reducedMotion
    property bool reelWanted: false
    property int reelFrame: 0
    onAnimateReelChanged: {
        if (root.animateReel && root.reel !== null)
            root.reelWanted = true;
    }
    onReelChanged: {
        root.reelFrame = 0;
        root.reelWanted = root.animateReel && root.reel !== null;
    }
    Component.onCompleted: root.reelWanted = root.animateReel && root.reel !== null
    property string status: ""
    property color statusBackground: Theme.bgSecondary
    property real statusIndicatorSize: Math.max(10, root.size * 0.35)
    property real statusIndicatorInset: -1

    implicitWidth: size
    implicitHeight: size

    Rectangle {
        anchors.fill: parent
        radius: root.effectiveCircular ? width / 2 : 0
        color: Theme.hashColor(root.displayName, Theme.brand, root.avatarTint)
        visible: !root.imageReady
        antialiasing: true

        Text {
            textFormat: Text.PlainText
            anchors.centerIn: parent
            text: root.displayName.charAt(0).toUpperCase()
            color: Theme.textOnAccent
            font { pixelSize: root.size * 0.42; bold: true }
        }
    }

    Image {
        id: avatarImg
        anchors.fill: parent
        source: root.avatarTint.images
            ? root.avatarTint.images.source(
                root.pictureUrl,
                String(root.avatarTint.images.epoch),
                root.effectiveCircular ? "circle" : "")
            : root.pictureUrl
        fillMode: Image.PreserveAspectCrop
        clip: avatarImg.visible && (!root.premaskedAvatar || Math.abs(root.width - root.height) > 0.5)
        autoTransform: true
        sourceSize: Qt.size(root.sourcePixelSize, root.sourcePixelSize)
        smooth: true
        mipmap: true
        cache: true
        asynchronous: true
        visible: !root.needsEffectMask && !root.showingReel
    }

    component ReelView: Item {
        id: reelView
        objectName: "avatarReel"
        readonly property int columns: 8
        readonly property bool ready: reelImage.status === Image.Ready
        anchors.fill: parent
        clip: true
        visible: !root.useMask && root.showingReel
        layer.enabled: root.useMask && root.showingReel && root.visible
        layer.smooth: true

        Image {
            id: reelImage
            source: root.reelWanted && root.reel !== null ? root.avatarTint.images ? root.avatarTint.images.source(root.reel.url, String(root.avatarTint.images.epoch)) : root.reel.url : ""
            width: reelView.width * Math.min(reelView.columns, root.reel !== null ? root.reel.frames : 1)
            height: reelView.height * (root.reel !== null ? Math.ceil(root.reel.frames / reelView.columns) : 1)
            x: -(root.reelFrame % reelView.columns) * reelView.width
            y: -Math.floor(root.reelFrame / reelView.columns) * reelView.height
            smooth: true
            cache: true
            asynchronous: true
        }

        Timer {
            interval: root.reel !== null ? 1000 / root.reel.fps : 1000
            repeat: true
            running: root.animateReel && root.visible && root.windowVisible && (root.animateWhileInactive || reelView.Window.active) && reelView.ready
            onTriggered: root.reelFrame = (root.reelFrame + 1) % root.reel.frames
        }
    }

    // One frame of the reel: its cells are laid out eight to a row.
    Loader {
        id: reelLoader
        anchors.fill: parent
        active: root.reel !== null
        sourceComponent: ReelView {}
    }

    Loader {
        id: maskEffectLoader
        anchors.fill: parent
        active: root.needsEffectMask && root.imageReady
        sourceComponent: Item {
            anchors.fill: parent

            Rectangle {
                id: mask
                anchors.fill: parent
                radius: width / 2
                color: Theme.mask
                antialiasing: true
                visible: false
                layer.enabled: root.visible
                layer.smooth: true
            }

            MultiEffect {
                anchors.fill: parent
                source: root.showingReel ? (reelLoader.item as Item) : avatarImg
                maskEnabled: true
                maskSource: mask
                maskThresholdMin: 0.5
                maskSpreadAtMin: 1.0
            }
        }
    }

    Loader {
        anchors.fill: parent
        active: root.frameDecoration !== null && !root.hasOrnament && !root.frameAssetReady
        visible: active
        sourceComponent: Rectangle {
            id: decorativeRing
            objectName: "avatarDecoration"
            anchors.fill: parent
            radius: Theme.cornerRadius(width / 2)
            color: "transparent"
            border.width: Theme.space2
            border.color: root.frameDecoration?.color ?? "transparent"
            antialiasing: true

            Rectangle {
                objectName: "avatarDecorationInnerRing"
                anchors.fill: parent
                anchors.margins: Theme.space4
                radius: Theme.cornerRadius(width / 2)
                color: "transparent"
                border.width: 1
                border.color: decorativeRing.border.color
                visible: (root.frameDecoration?.rings ?? 0) > 1
                antialiasing: true
            }
            Rectangle {
                objectName: "avatarDecorationMarker"
                x: root.width * 0.12
                y: root.height * 0.12
                width: Theme.space8
                height: width
                radius: Theme.cornerRadius(width / 2)
                color: decorativeRing.border.color
                visible: root.frameDecoration?.marker ?? false
                antialiasing: true
            }
        }
    }

    Loader {
        objectName: "avatarOrnament"
        anchors.centerIn: parent
        width: root.width * root.ornamentScale
        height: root.height * root.ornamentScale
        active: root.hasOrnament && !root.frameAssetReady
        visible: active
        sourceComponent: AvatarOrnament {
            artwork: root.artwork
            rings: root.frameDecoration?.rings ?? 1
            marker: root.frameDecoration?.marker ?? false
            tint: root.frameDecoration?.color ?? Theme.brand
        }
    }

    Loader {
        id: frameAssetLoader
        anchors.centerIn: parent
        width: root.width * root.ornamentScale
        height: root.height * root.ornamentScale
        active: root.frameAssetUrl !== ""
        visible: root.frameAssetReady
        sourceComponent: Image {
            objectName: "avatarFrameAsset"
            anchors.fill: parent
            source: root.frameAssetUrl
            sourceSize: Qt.size(Math.ceil(width * Screen.devicePixelRatio), Math.ceil(height * Screen.devicePixelRatio))
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            smooth: true
            mipmap: true
            cache: true
        }
    }

    ClassicBevel {
        objectName: "classicAvatarFrame"
        anchors.fill: parent
        visible: Theme.classicChrome && root.frameDecoration === null
        raised: false
        singleLine: root.size < 30
    }

    Loader {
        anchors { fill: parent; margins: -2 }
        active: root.speaking
        sourceComponent: Rectangle {
            objectName: "speakingRing"
            anchors.fill: parent
            radius: root.effectiveCircular ? width / 2 : 0
            color: "transparent"
            border { width: 2; color: Theme.classicChrome ? Theme.classicLedOn : Theme.green }
            antialiasing: true
        }
    }

    Rectangle {
        id: statusIndicator
        objectName: "avatarStatusIndicator"
        anchors {
            right: parent.right; bottom: parent.bottom
            rightMargin: Theme.classicChrome ? -1 : root.statusIndicatorInset
            bottomMargin: Theme.classicChrome ? -1 : root.statusIndicatorInset
        }
        width: Theme.classicChrome ? Math.max(8, Math.min(11, Math.round(root.size * 0.30))) : root.statusIndicatorSize
        height: width
        radius: Theme.classicChrome ? 0 : width / 2
        color: Theme.classicChrome
            ? (root.status === "online" ? Theme.classicLedOn
                : root.status === "dnd" ? Theme.classicLedErr : Theme.classicLedOff)
            : (root.status === "online" ? Theme.green
                : root.status === "dnd" ? Theme.red : Theme.textMuted)
        border {
            width: Theme.classicChrome ? 1 : 2
            color: Theme.classicChrome ? Theme.classicLedBezel
                : (root.statusBackground.a === 0 ? Theme.bgSecondary : root.statusBackground)
        }
        visible: root.status !== "" && root.status !== "unknown"
        antialiasing: !Theme.classicChrome

        Rectangle {
            objectName: "avatarStatusMark"
            anchors.centerIn: Theme.classicChrome && root.status === "online" ? undefined : parent
            x: Theme.classicChrome && root.status === "online" ? 2 : 0
            y: Theme.classicChrome && root.status === "online" ? 2 : 0
            width: Theme.classicChrome && root.status === "online"
                ? Math.max(2, Math.floor(parent.width * 0.25))
                : (root.status === "dnd" ? parent.width * 0.56 : parent.width * 0.36)
            height: Theme.classicChrome && root.status === "online"
                ? width
                : (root.status === "dnd" ? Math.max(2, parent.height * 0.16) : width)
            radius: Theme.classicChrome ? 0 : height / 2
            color: Theme.classicChrome
                ? (root.status === "online" ? Theme.classicLedHi : Theme.classicLedBezel)
                : statusIndicator.border.color
            visible: Theme.classicChrome
                ? ((!Theme.classicHalfLife && root.status === "online") || root.status === "dnd")
                : root.status !== "online"
            antialiasing: !Theme.classicChrome
        }
    }
}
