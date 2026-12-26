pragma ComponentBehavior: Bound
import QtQuick
import driscord

// Offline preview: the authored object sprite already contains its screen.
// Keep the visual contract without pulling account, call or media services into
// this standalone geometry tool. Playback is tested by the application suite.
Item {
    id: root
    required property var geometry
    property QtObject session: null
    property QtObject videoSinks: null
    property QtObject media: null
    property bool editing: false
    property bool playbackEnabled: false
    property bool interactive: true
    property bool inViewport: true
    property real renderScale: 1
    property bool showLabel: false
    property string labelName: ""
    property string labelRoom: ""
    property string labelAssignment: ""
    property real labelOpacity: 1
    property var labelBounds: null
    Text {
        visible: root.showLabel
        text: root.labelName
        textFormat: Text.PlainText
        color: Theme.textNormal
        opacity: root.labelOpacity
        font.pixelSize: Theme.fontSm
    }
}
