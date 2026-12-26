pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

SettingsPage {
    id: root

    required property KeybindsSettingsSearchDefinition searchDefinition
    required property SettingsSearchSession searchSession

    required property App.Keybinds keybinds
    objectName: "keybindsSettingsPage"
    readonly property real minimumRecorderWidth: Theme.dp(140)
    property real recorderColumnWidth: minimumRecorderWidth
    property real clearColumnWidth: Theme.controlHeightCompact
    property real resetColumnWidth: Theme.controlHeightCompact
    readonly property bool stackedRows: width < root.recorderColumnWidth + root.clearColumnWidth + root.resetColumnWidth + Theme.dp(180)
    // The action waiting for its new keys, or -1.
    property int recordingAction: -1

    title: qsTr("Keybinds")
    onRecordingActionChanged: root.keybinds.recording = root.recordingAction >= 0
    onVisibleChanged: if (!root.visible)
        root.recordingAction = -1
    Component.onDestruction: root.keybinds.recording = false

    Connections {
        target: root.keybinds
        function onRecordingKeyPressed(key: int, modifiers: int, nativeKey: int) {
            if (root.recordingAction < 0)
                return;
            if (key === Qt.Key_Escape || root.keybinds.record(root.recordingAction, key, modifiers, nativeKey))
                root.recordingAction = -1;
        }
    }

    component KeyCap: Rectangle {
        property alias text: capText.text
        implicitWidth: Math.max(22, capText.implicitWidth + 12)
        implicitHeight: Math.max(22, capText.implicitHeight + 6)
        radius: Theme.radiusSmall
        color: Theme.neutral
        Rectangle {
            height: 2
            radius: 1
            color: Theme.bgDeepest
            opacity: 0.5
            anchors {
                left: parent.left
                right: parent.right
                bottom: parent.bottom
            }
        }
        Text {
            id: capText
            textFormat: Text.PlainText
            anchors.centerIn: parent
            color: Theme.textStrong
            font {
                pixelSize: Theme.fontCaption
                weight: Font.DemiBold
            }
        }
    }

    component KeybindRow: GridLayout {
        id: row
        required property int action
        required property var keys
        required property bool customized
        readonly property bool recording: root.recordingAction === row.action
        readonly property real capsNaturalWidth: {
            let total = 0;
            let count = 0;
            for (let i = 0; i < capsRepeater.count; ++i) {
                const cap = capsRepeater.itemAt(i);
                if (cap) {
                    if (count > 0)
                        total += Theme.space4;
                    total += cap.implicitWidth;
                    ++count;
                }
            }
            return total;
        }
        readonly property real recorderNaturalWidth: Math.max(root.minimumRecorderWidth, row.capsNaturalWidth + 24)
        readonly property real clearNaturalWidth: clearButton.implicitWidth
        readonly property real resetNaturalWidth: resetButton.implicitWidth
        property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
            session: root.searchSession
            entry: root.searchDefinition.entryFor(row.action)
            targetItem: row
            focusItem: recorder
            viewport: root.contentItem
        }
        objectName: "keybindRow"
        columns: root.stackedRows ? 1 : 2
        columnSpacing: Theme.space8
        rowSpacing: Theme.space4
        Layout.fillWidth: true
        Layout.minimumHeight: 44
        Layout.topMargin: root.stackedRows ? Theme.space4 : 0
        Layout.bottomMargin: root.stackedRows ? Theme.space4 : 0

        onRecorderNaturalWidthChanged: root.measureColumns()
        onClearNaturalWidthChanged: root.measureColumns()
        onResetNaturalWidthChanged: root.measureColumns()

        Text {
            textFormat: Text.PlainText
            text: root.label(row.action)
            color: Theme.textNormal
            font.pixelSize: Theme.fontMd
            wrapMode: root.stackedRows ? Text.WordWrap : Text.NoWrap
            elide: root.stackedRows ? Text.ElideNone : Text.ElideRight
            Layout.fillWidth: true
            Layout.minimumWidth: 0
        }

        GridLayout {
            id: controlsGrid
            readonly property bool wrapActions: root.stackedRows
                && row.recorderNaturalWidth + root.clearColumnWidth + root.resetColumnWidth + 2 * Theme.space8 > row.width
            columns: wrapActions ? 1 : 2
            columnSpacing: Theme.space8
            rowSpacing: Theme.space4
            Layout.fillWidth: root.stackedRows

            Rectangle {
                id: recorder
                objectName: "keybindRecorder"
                implicitWidth: row.recorderNaturalWidth
                Layout.preferredWidth: root.stackedRows
                    ? Math.min(row.recorderNaturalWidth, Math.max(1, row.width))
                    : root.recorderColumnWidth
                Layout.fillWidth: root.stackedRows
                Layout.minimumWidth: controlsGrid.wrapActions ? 0 : Math.min(row.recorderNaturalWidth, row.width)
                implicitHeight: Math.max(34, Theme.controlHeightCompact,
                    (caps.visible ? caps.implicitHeight : recorderPlaceholder.implicitHeight) + Theme.space12)
                Layout.preferredHeight: implicitHeight
                Layout.minimumHeight: implicitHeight
                clip: true
                radius: Theme.radiusControl
                color: Theme.bgTertiary
                activeFocusOnTab: true
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Change the shortcut for %1").arg(root.label(row.action))
                border {
                    width: row.recording ? 2 : 1
                    color: row.recording ? Theme.red : recorderHover.hovered ? Theme.bgSelected : Theme.bgTertiary
                }
                Behavior on border.color {
                    ColorAnimation {
                        duration: Theme.animFast
                        easing.type: Theme.easeStandard
                    }
                }

                Flow {
                    id: caps
                    objectName: "keybindCapsFlow"
                    width: Math.min(row.capsNaturalWidth, Math.max(1, recorder.width - Theme.space16))
                    anchors.centerIn: parent
                    spacing: Theme.space4
                    visible: !row.recording && row.keys.length > 0
                    Repeater {
                        id: capsRepeater
                        model: row.keys
                        delegate: KeyCap {
                            required property string modelData
                            text: modelData
                        }
                    }
                }
                Text {
                    id: recorderPlaceholder
                    anchors.centerIn: parent
                    visible: !caps.visible
                    text: row.recording ? qsTr("Press key or button…") : qsTr("Not set")
                    color: row.recording ? Theme.textStrong : Theme.textMuted
                    font.pixelSize: Theme.fontBody
                }

                HoverHandler {
                    id: recorderHover
                    cursorShape: Qt.PointingHandCursor
                }
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.AllButtons
                    onPressed: mouse => {
                        if (row.recording) {
                            if (root.keybinds.recordMouse(row.action, mouse.button, mouse.modifiers))
                                root.recordingAction = -1;
                        } else if (mouse.button === Qt.LeftButton) {
                            root.recordingAction = row.action;
                            recorder.forceActiveFocus();
                        } else {
                            mouse.accepted = false;
                        }
                    }
                }

                // While recording, every key is ours: the window's
                // shortcuts and the dialog's Escape wait.
                Keys.onShortcutOverride: event => event.accepted = row.recording
                onActiveFocusChanged: {
                    if (!activeFocus && row.recording)
                        root.recordingAction = -1;
                }
            }

            RowLayout {
                spacing: Theme.space8
                Layout.alignment: controlsGrid.wrapActions ? Qt.AlignRight : Qt.AlignVCenter
                IconButton {
                    id: clearButton
                    objectName: "keybindClearButton"
                    hoverEnabled: true
                    icon.source: "qrc:/icons/x.svg"
                    iconSize: 14
                    enabled: row.keys.length > 0
                    opacity: enabled ? 1 : 0.3
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Remove the shortcut")
                    Layout.preferredWidth: root.clearColumnWidth
                    onClicked: root.keybinds.unbind(row.action)
                }
                DiscordButton {
                    id: resetButton
                    objectName: "keybindResetButton"
                    text: qsTr("Reset")
                    variant: "neutral"
                    compact: true
                    opacity: row.customized ? 1 : 0
                    enabled: row.customized
                    Layout.preferredWidth: root.resetColumnWidth
                    onClicked: root.keybinds.reset(row.action)
                }
            }
        }
    }

    Text {
        objectName: "keybindsHelpText"
        text: root.keybinds.globalShortcutsSupported ? qsTr("On Windows, keyboard shortcuts and mouse buttons 1–5 also work while Driscord is minimized or another app is active. Click a shortcut and press a key or mouse button; Esc cancels.") : qsTr("Shortcuts work while the Driscord window is focused. Click a shortcut and press a key or mouse button; Esc cancels.")
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        wrapMode: Text.Wrap
        Layout.fillWidth: true
    }

    SettingsCard {
        spacing: 0

        Repeater {
            id: keybindRows
            model: root.keybinds
            onItemAdded: root.measureColumns()
            onItemRemoved: root.measureColumns()
            delegate: KeybindRow {}
        }

        GridLayout {
            columns: root.stackedRows ? 1 : 2
            columnSpacing: Theme.space8
            rowSpacing: Theme.space4
            Layout.fillWidth: true
            Layout.minimumHeight: 44
            Layout.topMargin: root.stackedRows ? Theme.space4 : 0
            Text {
                text: qsTr("Close popups and dialogs, leave the enlarged view")
                color: Theme.textMuted
                font.pixelSize: Theme.fontMd
                wrapMode: root.stackedRows ? Text.WordWrap : Text.NoWrap
                elide: root.stackedRows ? Text.ElideNone : Text.ElideRight
                Layout.fillWidth: true
                Layout.minimumWidth: 0
            }
            RowLayout {
                spacing: Theme.space8
                Layout.fillWidth: root.stackedRows
                Item {
                    Layout.preferredWidth: root.stackedRows ? -1 : root.recorderColumnWidth
                    Layout.fillWidth: root.stackedRows
                    implicitHeight: 22
                    KeyCap {
                        anchors.centerIn: parent
                        text: qsTr("Esc")
                    }
                }
                Item {
                    Layout.preferredWidth: root.clearColumnWidth
                }
                Item {
                    Layout.preferredWidth: root.resetColumnWidth
                }
            }
        }
    }

    function resetAll() {
        recordingAction = -1;
        keybinds.resetAll();
    }

    function measureColumns() {
        let recorderWidth = minimumRecorderWidth;
        for (let index = 0; index < keybindRows.count; ++index) {
            const row = keybindRows.itemAt(index) as KeybindRow;
            if (row)
                recorderWidth = Math.max(recorderWidth, row.recorderNaturalWidth);
        }
        recorderColumnWidth = recorderWidth;
        const firstRow = keybindRows.itemAt(0) as KeybindRow;
        if (firstRow) {
            clearColumnWidth = firstRow.clearNaturalWidth;
            resetColumnWidth = firstRow.resetNaturalWidth;
        }
    }

    function label(action: int): string {
        return qsTranslate("KeybindsSettingsPage", root.searchDefinition.labelSource(action));
    }
}
