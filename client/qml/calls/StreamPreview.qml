pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Effects
import driscord
import driscord as App

Popup {
    id: root

    required property App.Call call
    required property App.Session session
    required property App.Media media
    required property App.VideoSinks videoSinks
    required property App.AvatarTint avatarTint
    required property Item anchorItem
    required property string key
    required property string label
    required property string avatarUrl
    required property bool isYou
    property bool inCall: true
    property int channelId: -1
    property bool closing: false
    property alias timedOut: previewContent.timedOut
    readonly property bool hovered: previewHover.hovered || backgroundHover.hovered
    readonly property bool previewActive: previewContent.previewActive
    readonly property bool hasFrame: previewContent.hasFrame
    readonly property bool framesRequested: previewContent.framesRequested
    readonly property string boundSinkId: previewContent.boundSinkId

    signal watchRequested()
    signal joinRequested()

    objectName: "streamPreview"
    parent: Overlay.overlay
    width: Math.min(280, parent ? Math.max(0, parent.width - Theme.space32) : 280)
    padding: Theme.space12
    margins: Theme.space8
    focus: Platform.isMobile
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    x: positionX()
    y: positionY()

    onAboutToShow: closing = false
    onAboutToHide: closing = true
    Component.onCompleted: open()
    Component.onDestruction: {
        closing = true
        close()
    }

    Shortcut {
        sequence: "Back"
        enabled: Platform.isMobile && root.visible
        onActivated: root.close()
    }

    enter: SurfaceEnterTransition { startScale: 1 }
    exit: SurfaceExitTransition { startScale: 1 }

    background: Rectangle {
        HoverHandler { id: backgroundHover }
        color: Theme.popup
        border.color: Theme.popupBorder
        border.width: Theme.popupOutlineWidth
        radius: Theme.radiusSurface
        layer.enabled: GraphicsInfo.api !== GraphicsInfo.Software
        layer.effect: MultiEffect {
            shadowEnabled: true
            shadowColor: Theme.dropShadow
            shadowBlur: 0.8
            shadowOpacity: 0.4
            shadowVerticalOffset: 4
        }
    }

    contentItem: StreamPreviewContent {
        id: previewContent
        call: root.call
        session: root.session
        media: root.media
        videoSinks: root.videoSinks
        avatarTint: root.avatarTint
        key: root.key
        label: root.label
        avatarUrl: root.avatarUrl
        isYou: root.isYou
        inCall: root.inCall
        channelId: root.channelId
        previewOwner: root
        active: root.visible && !root.closing && root.anchorItem !== null
            && (root.anchorItem.Window.window === null
                || (root.anchorItem.Window.window.visible
                    && root.anchorItem.Window.window.visibility !== Window.Minimized))
        HoverHandler { id: previewHover }
        onWatchRequested: {
            root.watchRequested()
            root.close()
        }
        onJoinRequested: root.joinRequested()
    }

    function positionX(): real {
        if (!anchorItem || !parent)
            return 0
        const point = anchorItem.mapToItem(parent, anchorItem.width, 0)
        const right = point.x + Theme.space12
        const left = point.x - anchorItem.width - width - Theme.space12
        return Math.max(Theme.space8, Math.min(parent.width - width - Theme.space8,
            right + width <= parent.width - Theme.space8 ? right : left))
    }

    function positionY(): real {
        if (!anchorItem || !parent)
            return 0
        const point = anchorItem.mapToItem(parent, 0, 0)
        return Math.max(Theme.space8, Math.min(parent.height - height - Theme.space8, point.y))
    }
}
