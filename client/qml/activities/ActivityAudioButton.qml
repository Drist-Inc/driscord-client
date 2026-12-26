pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import driscord
import driscord as App

IconButton {
    id: root
    required property App.Activities activities
    property App.ActivitySession session: root.activities?.currentSession ?? null
    readonly property var audioSession: root.session ?? root.activities?.currentSession ?? null
    readonly property int effectiveServerId: root.audioSession?.audioServerId ?? root.activities?.audioServerId ?? 0
    readonly property int effectiveChannelId: root.audioSession?.audioChannelId ?? root.activities?.audioChannelId ?? 0
    property int serverId: root.effectiveServerId
    property int channelId: root.effectiveChannelId
    readonly property bool audioAvailable: audioSession?.audioAvailable ?? root.activities?.audioAvailable ?? false
    readonly property bool audioMuted: audioSession?.audioMuted ?? root.activities?.audioMuted ?? false
    readonly property bool audioSuppressed: audioSession?.audioSuppressed ?? root.activities?.audioSuppressed ?? false

    objectName: "activityAudioToggle"
    visible: root.audioAvailable && root.serverId === root.effectiveServerId
        && root.channelId === root.effectiveChannelId
    icon.source: root.audioMuted || root.audioSuppressed ? "qrc:/icons/volume-x.svg" : "qrc:/icons/volume.svg"
    iconColor: root.audioMuted || root.audioSuppressed ? Theme.danger : Theme.textMuted
    Accessible.name: root.audioMuted ? qsTr("Unmute activity for me") : qsTr("Mute activity for me")
    ToolTip.visible: audioHint.running || hovered || visualFocus
    ToolTip.text: audioHint.running
        ? (root.audioSuppressed ? qsTr("Activity sound is blocked by your audio settings.")
            : qsTr("Activity sound is muted. Use this speaker button to enable it."))
        : (root.audioMuted ? qsTr("Unmute activity for me") : qsTr("Mute activity for me"))
    Timer { id: audioHint; interval: 6000 }
    Connections {
        target: root.session
        function onAudioEnableBlocked() { root.showMutedHint(); }
        function onAudioChanged() {
            if (!root.audioMuted && !root.audioSuppressed) audioHint.stop();
        }
    }
    function showMutedHint() {
        if (root.visible && (root.audioMuted || root.audioSuppressed)) audioHint?.restart();
    }
    onClicked: {
        if (root.audioSuppressed) { root.showMutedHint(); return; }
        if (root.audioSession)
            root.audioSession.setAudioMuted(!root.audioMuted);
        else
            root.activities?.setAudioMuted(!root.audioMuted);
    }
}
