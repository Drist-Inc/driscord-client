import QtQuick
import QtQuick.Layouts
import driscord

ColumnLayout {
    id: root

    required property string fallbackLabel
    property string savedValue: ""
    property string previousValue: ""
    property alias draft: picker.color
    readonly property string normalizedDraft: root.draft.trim().toUpperCase()
    readonly property bool dirty: root.valid && root.normalizedDraft !== root.savedValue.toUpperCase()
    readonly property bool valid: picker.valid
    signal applyRequested(string value)

    spacing: Theme.space8

    function reset(): void {
        root.draft = root.savedValue;
        root.previousValue = root.savedValue;
    }

    onSavedValueChanged: {
        if (root.normalizedDraft === root.previousValue.toUpperCase()
                || root.normalizedDraft === root.savedValue.toUpperCase())
            root.draft = root.savedValue;
        root.previousValue = root.savedValue;
    }

    SettingCaption {
        text: qsTr("Appearance accent")
    }

    GridLayout {
        Layout.fillWidth: true
        columns: width < Theme.dp(480) ? 1 : 2
        columnSpacing: Theme.space8
        rowSpacing: Theme.space8

        ColorPicker {
            id: picker
            Layout.fillWidth: true
            fieldObjectName: "appearanceAccentValue"
            defaultColor: Theme.brand
            defaultColorLabel: root.fallbackLabel
            resetAccessibleDescription: root.fallbackLabel
            swatchAccessibleName: qsTr("Choose color")
            fieldAccessibleName: qsTr("Appearance accent")
        }

        DiscordButton {
            Layout.alignment: Qt.AlignRight
            text: qsTr("Save")
            enabled: root.dirty
            onClicked: root.applyRequested(root.normalizedDraft)
        }
    }

    Connections {
        target: picker.focusItem
        function onAccepted() {
            if (root.dirty)
                root.applyRequested(root.normalizedDraft);
        }
    }
}
