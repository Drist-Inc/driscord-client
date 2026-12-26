pragma ComponentBehavior: Bound

import QtQuick
import QtQml.Models
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root

    required property App.Directory directory
    property ServerTagSearchDefinition searchDefinition: ServerTagSearchDefinition {
        directory: root.directory
    }
    property SettingsSearchSession searchSession
    property Item searchViewport: root
    readonly property bool editable: root.searchDefinition.editable
    function entryTitle(entry: App.SettingsSearchEntry): string {
        return qsTranslate(entry.translationContext, entry.titleSource);
    }
    function entryHint(entry: App.SettingsSearchEntry): string {
        return qsTranslate(entry.translationContext, entry.hintSource);
    }
    readonly property var tagPacks: Theme.serverTagPacks
    readonly property var activeTagPack: root.tagPacks.find(pack => pack.id === root.tagPack) || root.tagPacks[0]
    readonly property var tagIcons: root.activeTagPack.icons
    readonly property var tagColors: Theme.serverTagColors
    property string tagPack: "basic"
    property string tagIcon: "shield"
    property string tagColor: Theme.serverTagDefaultColor.toString()
    property int tagBaselineServerId: 0
    property string tagBaselineText: ""
    property string tagBaselineIcon: "shield"
    property string tagBaselineColor: ""

    readonly property bool dirty: tagField.text !== tagBaselineText || tagIcon !== tagBaselineIcon
        || tagColor.toUpperCase() !== (tagBaselineColor || Theme.serverTagDefaultColor.toString()).toUpperCase()

    spacing: Theme.space12

    ColumnLayout {
        id: tagRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.text)
            color: Theme.textMuted
            font {
                pixelSize: Theme.fontCaption
                bold: true
            }
        }
        RowLayout {
            spacing: Theme.space8
            Layout.fillWidth: true
            DiscordTextField {
                id: tagField
                objectName: "serverTagTextField"
                readOnly: !root.editable
                opacity: readOnly ? 0.5 : 1
                placeholderText: qsTr("Up to %1 Latin letters or numbers").arg(root.directory.serverTagMaxLength)
                maximumLength: root.directory.serverTagMaxLength
                inputMethodHints: Qt.ImhNoPredictiveText
                validator: RegularExpressionValidator {
                    regularExpression: /[A-Za-z0-9]*/
                }
                Layout.fillWidth: true
                onAccepted: if (root.directory.canSetServerTag(text, root.tagIcon, root.tagColor))
                    root.directory.setServerTag(text, root.tagIcon, root.tagColor)
            }
            DiscordButton {
                objectName: "serverTagSaveButton"
                variant: "primary"
                visible: root.editable
                text: qsTr("Save")
                enabled: root.directory.canSetServerTag(tagField.text, root.tagIcon, root.tagColor)
                onClicked: root.directory.setServerTag(tagField.text, root.tagIcon, root.tagColor)
            }
            DiscordButton {
                objectName: "serverTagCancelButton"
                visible: root.editable && root.dirty
                text: qsTr("Cancel")
                variant: "neutral"
                onClicked: root.reset()
            }
            DiscordButton {
                objectName: "serverTagClearButton"
                visible: root.editable && !root.dirty && root.directory.selectedServerTag !== ""
                text: qsTr("Clear")
                variant: "neutral"
                onClicked: root.directory.clearServerTag()
            }
        }
        RowLayout {
            spacing: Theme.space12
            Layout.fillWidth: true
            Text {
                text: qsTr("Preview")
                color: Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
            Rectangle {
                Layout.minimumWidth: Theme.controlHeight
                Layout.preferredWidth: Math.max(Theme.controlHeight, previewBadge.implicitWidth + 2 * Theme.space12)
                Layout.preferredHeight: Theme.controlHeight
                radius: Theme.radiusControl
                color: Theme.bgSecondary
                border.color: Theme.popupBorder
                ServerTagBadge {
                    id: previewBadge
                    objectName: "serverTagPreview"
                    anchors.centerIn: parent
                    visible: tagField.text.trim() !== ""
                    tagText: tagField.text.trim()
                    icon: root.tagIcon
                    tagColor: root.tagColor
                    serverName: root.directory.selectedServerName
                }
            }
            Item {
                Layout.fillWidth: true
            }
        }
        Text {
            textFormat: Text.PlainText
            text: root.entryHint(root.searchDefinition.text)
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
            wrapMode: Text.Wrap
            Layout.fillWidth: true
        }
        SettingsSearchReason {
            entry: root.searchDefinition.text
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.text
                targetItem: tagRow
                viewport: root.searchViewport
                focusItem: tagField
            }
        }
    }

    ColumnLayout {
        id: packRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.pack)
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
        }
        Flow {
            id: packPalette
            objectName: "serverTagPackPalette"
            Layout.fillWidth: true
            spacing: Theme.space4
            Repeater {
                model: root.tagPacks
                delegate: DiscordButton {
                    id: packChoice
                    required property var modelData
                    objectName: "serverTagPackChoice_" + modelData.id
                    text: modelData.label
                    readonly property bool selected: root.tagPack === modelData.id
                    compact: true
                    variant: selected ? "neutral" : "secondary"
                    enabled: root.editable
                    onClicked: {
                        root.tagPack = modelData.id;
                        if (!modelData.icons.includes(root.tagIcon))
                            root.tagIcon = modelData.icons[0];
                    }
                }
            }
        }
        SettingsSearchReason {
            entry: root.searchDefinition.pack
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.pack
                targetItem: packRow
                viewport: root.searchViewport
                focusItem: packPalette
            }
        }
    }

    ColumnLayout {
        id: iconRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.icon)
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
        }
        Flow {
            id: iconPalette
            objectName: "serverTagIconPalette"
            Layout.fillWidth: true
            spacing: Theme.space4
            Repeater {
                model: root.tagIcons
                delegate: IconButton {
                    id: iconChoice
                    required property string modelData
                    objectName: "serverTagIconChoice_" + modelData
                    width: Theme.controlHeightCompact
                    height: width
                    enabled: root.editable
                    opacity: !enabled ? 0.5 : 1
                    checkable: true
                    checked: root.tagIcon === modelData
                    restColor: checked ? Theme.bgSelected : Theme.bgTertiary
                    hoverColor: checked ? Theme.bgSelected : Theme.bgHover
                    Accessible.name: qsTr("Tag icon: %1").arg(modelData)
                    onClicked: root.tagIcon = modelData
                    contentItem: ServerTagIcon {
                        anchors.centerIn: parent
                        icon: iconChoice.modelData
                        color: root.tagColor
                        size: Theme.fontLg
                    }
                    Rectangle {
                        anchors.fill: parent
                        z: 1
                        color: "transparent"
                        radius: Theme.radiusControl
                        border.width: iconChoice.checked || iconChoice.visualFocus ? 2 : 1
                        border.color: iconChoice.visualFocus ? Theme.focusRing : iconChoice.checked ? Theme.focusRing : Theme.popupBorder
                    }
                }
            }
        }
        SettingsSearchReason {
            entry: root.searchDefinition.icon
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.icon
                targetItem: iconRow
                viewport: root.searchViewport
                focusItem: iconPalette
            }
        }
    }

    ColumnLayout {
        id: colourRow
        spacing: Theme.space8
        Layout.fillWidth: true
        Text {
            textFormat: Text.PlainText
            text: root.entryTitle(root.searchDefinition.colour)
            color: Theme.textMuted
            font.pixelSize: Theme.fontCaption
        }
        Flow {
            id: colourPalette
            objectName: "serverTagColorPalette"
            Layout.fillWidth: true
            spacing: Theme.space8
            Repeater {
                model: root.tagColors
                delegate: IconButton {
                    id: colorChoice
                    required property string modelData
                    objectName: "serverTagColorChoice_" + modelData.slice(1)
                    width: Theme.controlHeightCompact - Theme.space8
                    height: width
                    enabled: root.editable
                    opacity: !enabled ? 0.5 : 1
                    checkable: true
                    checked: root.tagColor.toLowerCase() === modelData.toLowerCase()
                    surfaceRadius: width / 2
                    restColor: checked ? Theme.bgSelected : "transparent"
                    hoverColor: Theme.bgHover
                    Accessible.name: qsTr("Tag colour %1").arg(modelData)
                    onClicked: root.tagColor = modelData
                    contentItem: Rectangle {
                        anchors.centerIn: parent
                        width: parent.width - Theme.space8
                        height: width
                        radius: width / 2
                        color: colorChoice.modelData
                        border.width: 1
                        border.color: Theme.popupBorder
                    }
                    Rectangle {
                        anchors.fill: parent
                        z: 1
                        color: "transparent"
                        radius: width / 2
                        border.width: colorChoice.checked || colorChoice.visualFocus ? 2 : 0
                        border.color: colorChoice.visualFocus ? Theme.focusRing : Theme.textStrong
                    }
                }
            }
        }
        SettingsSearchReason {
            entry: root.searchDefinition.colour
        }
        Instantiator {
            model: root.searchSession ? 1 : 0
            delegate: SettingsSearchAnchor {
                session: root.searchSession
                entry: root.searchDefinition.colour
                targetItem: colourRow
                viewport: root.searchViewport
                focusItem: colourPalette
            }
        }
    }

    Item {
        Layout.fillHeight: true
    }

    Connections {
        target: root.directory
        function onSelectedServerChanged() {
            if (root.directory.selectedServerId !== root.tagBaselineServerId || root.directory.selectedServerTag !== root.tagBaselineText || root.directory.selectedServerTagIcon !== root.tagBaselineIcon || root.directory.selectedServerTagColor !== root.tagBaselineColor)
                root.reset();
        }
    }

    function reset() {
        tagField.text = root.directory.selectedServerTag;
        tagIcon = root.directory.selectedServerTagIcon || "shield";
        tagPack = root.tagPacks.find(pack => pack.icons.includes(tagIcon))?.id || "basic";
        tagColor = root.directory.selectedServerTagColor || Theme.serverTagDefaultColor.toString();
        tagBaselineServerId = root.directory.selectedServerId;
        tagBaselineText = root.directory.selectedServerTag;
        tagBaselineIcon = root.directory.selectedServerTagIcon || "shield";
        tagBaselineColor = root.directory.selectedServerTagColor;
    }

    Component.onCompleted: root.reset()
}
