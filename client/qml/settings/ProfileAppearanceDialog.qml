pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Profile profile
    required property App.AvatarTint avatarTint
    parent: Overlay.overlay

    readonly property var saved: ({avatarFrame: profile.avatarFrame, profileEffect: profile.profileEffect,
        profileFrame: profile.profileFrame, displayNameStyle: profile.displayNameStyle,
        displayNameFont: profile.displayNameFont, displayNameColor: profile.displayNameColor})
    property var edits: ({})
    readonly property var draft: Object.assign({}, saved, edits)
    property int categoryIndex: 0
    property bool applying: false
    readonly property var categories: [
        {key: "avatarFrame", label: qsTr("Avatar frame"), entries: Theme.avatarFrameDefinitions},
        {key: "profileEffect", label: qsTr("Profile effect"), entries: Theme.profileEffectDefinitions},
        {key: "profileFrame", label: qsTr("Profile frame"), entries: Theme.profileFrameDefinitions},
        {key: "displayNameStyle", label: qsTr("Display name style"), entries: Theme.displayNameStyleDefinitions}
    ]
    readonly property var category: categories[categoryIndex]
    readonly property var options: [{id: ""}].concat(category.entries)
    readonly property bool editingName: category.key === "displayNameStyle"
    readonly property bool cardOptions: category.key === "profileEffect" || category.key === "profileFrame"
    readonly property int cardWidth: Theme.dp(300)
    readonly property int cardHeight: Theme.dp(204)
    readonly property int cardBannerHeight: Theme.dp(100)
    readonly property real cardAspect: cardWidth / cardHeight
    readonly property real compactPreviewHeight: Math.min(cardHeight,
        Math.max(0, (body.height - tabs.implicitHeight - 2 * body.spacing) * 0.48))
    readonly property real twoColumnPreviewHeight: Math.min(cardHeight,
        Math.max(0, body.height - tabs.height - body.spacing))
    readonly property real previewScale: preview.height / cardHeight
    readonly property bool hasChanges: Object.keys(edits).some(key => saved[key] !== edits[key])
    readonly property var fontIds: Theme.displayNameFontIds
    readonly property var nameDecoration: Theme.displayNameDecoration(draft.displayNameStyle, draft.displayNameFont,
        nameColor.customPreview || draft.displayNameColor)

    objectName: "profileAppearanceDialog"
    title: qsTr("Profile appearance")
    preferredWidth: Math.max(1, Math.min(Theme.dp(780), (parent?.width ?? Theme.dp(796)) - Theme.space16))
    preferredHeight: Math.max(1, Math.min(Theme.dp(620), (parent?.height ?? Theme.dp(636)) - Theme.space16))
    rejectText: qsTr("Cancel")
    acceptText: qsTr("Apply")
    acceptObjectName: "profileAppearanceSave"
    acceptKeepsOpen: true
    acceptEnabled: root.hasChanges && !root.profile.detailsSaving && nameColor.valid

    onAboutToShow: {
        root.categoryIndex = 0;
        root.edits = {};
        nameColor.color = root.draft.displayNameColor;
        root.resetChoiceScroll();
    }
    onClosed: root.applying = false
    onAcceptAction: {
        root.applying = true;
        root.profile.setProfileCosmetics(root.edits);
        Qt.callLater(root.finishSave);
    }

    function finishSave(): void {
        if (!root.applying || root.profile.detailsSaving)
            return;
        root.applying = false;
        if (!root.hasChanges)
            root.close();
    }

    function choose(key: string, id: string): void {
        if (root.profile.detailsSaving || root.draft[key] === id)
            return;
        const updated = Object.assign({}, root.edits);
        if (root.saved[key] === id)
            delete updated[key];
        else
            updated[key] = id;
        root.edits = updated;
    }

    function revealChoiceItem(item: Item): void {
        const flickable = choicesScroll.contentItem as Flickable;
        if (!flickable || !item)
            return;
        const top = item.mapToItem(choicesContent, 0, 0).y;
        const bottom = top + item.height;
        const visibleTop = flickable.contentY;
        const visibleBottom = visibleTop + choicesScroll.availableHeight;
        if (top < visibleTop)
            flickable.contentY = top;
        else if (bottom > visibleBottom)
            flickable.contentY = Math.max(0, bottom - choicesScroll.availableHeight);
    }

    function resetChoiceScroll(): void {
        optionsGrid.positionViewAtBeginning();
        const flickable = choicesScroll.contentItem as Flickable;
        if (flickable)
            flickable.contentY = 0;
    }

    Connections {
        target: root.profile
        function onChanged() { Qt.callLater(root.finishSave); }
    }

    contentItem: ColumnLayout {
        id: body
        spacing: Theme.space12

        Flow {
            id: tabs
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            spacing: Theme.space4

            Repeater {
                model: root.categories
                delegate: DiscordButton {
                    required property int index
                    required property var modelData

                    objectName: "profileAppearanceTab-" + modelData.key
                    compact: true
                    text: modelData.label
                    variant: root.categoryIndex === index ? "neutral" : "secondary"
                    Accessible.selected: root.categoryIndex === index
                    onClicked: {
                        root.categoryIndex = index;
                        root.resetChoiceScroll();
                    }
                }
            }
        }

        GridLayout {
            id: editor
            columns: width >= Theme.dp(560) ? 2 : 1
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            Layout.minimumWidth: 0
            columnSpacing: Theme.space16
            rowSpacing: Theme.space12

            Rectangle {
                id: preview
                objectName: "profileAppearancePreview"
                Layout.fillWidth: true
                Layout.preferredWidth: Math.min(root.cardWidth, editor.width)
                Layout.minimumWidth: Math.min(root.cardWidth, editor.width)
                Layout.maximumWidth: root.cardWidth
                Layout.preferredHeight: editor.columns === 1 ? root.compactPreviewHeight : root.twoColumnPreviewHeight
                Layout.minimumHeight: 0
                Layout.alignment: editor.columns === 1 ? Qt.AlignHCenter : Qt.AlignTop
                clip: true
                radius: Theme.cornerRadius(Theme.radiusSurface)
                color: Theme.bgCard

                Rectangle {
                    id: banner
                    anchors { left: parent.left; right: parent.right; top: parent.top }
                    // The accent, image and effect must end on the same row at compact sizes.
                    height: Math.round(root.cardBannerHeight * root.previewScale)
                    radius: preview.radius
                    bottomLeftRadius: 0
                    bottomRightRadius: 0
                    color: root.profile.appearanceAccent || Theme.brand
                    opacity: Theme.simpleAppearance ? 0.25 : 0.65
                }
                RoundedClip {
                    width: parent.width
                    height: banner.height + radius
                    radius: preview.radius
                    visible: image.source.toString() !== ""
                    Image {
                        id: image
                        width: parent.width
                        height: banner.height
                        source: Theme.simpleAppearance ? "" : root.profile.bannerUrl
                        fillMode: Image.PreserveAspectCrop
                        clip: true
                        asynchronous: true
                    }
                }
                ProfileOrnament {
                    anchors.fill: parent
                    effectHeight: banner.height
                    effect: Theme.decorationById(Theme.profileEffectDefinitions, root.draft.profileEffect)
                    frame: Theme.decorationById(Theme.profileFrameDefinitions, root.draft.profileFrame)
                    motionActive: root.opened
                }
                AvatarBox {
                    id: avatar
                    objectName: "profileAppearanceAvatar"
                    x: Theme.space16 * root.previewScale
                    y: banner.height - size / 2
                    avatarTint: root.avatarTint
                    displayName: root.profile.displayName
                    avatarUrl: root.profile.avatarUrl
                    decoration: root.draft.avatarFrame
                    size: Theme.dp(64) * root.previewScale
                }
                DisplayNameText {
                    objectName: "profileAppearanceName"
                    anchors { left: parent.left; right: parent.right; top: avatar.bottom; margins: Theme.space16 * root.previewScale }
                    text: root.profile.displayName
                    decoration: root.nameDecoration
                    baseColor: Theme.textStrong
                    surfaceColor: preview.color
                    elide: Text.ElideRight
                    font { pixelSize: Theme.fontTitle * root.previewScale; bold: true }
                }
            }

            ScrollView {
                id: choicesScroll
                objectName: "profileAppearanceChoicesScroll"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 1
                Layout.minimumWidth: 0
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ScrollBar.vertical: DiscordScrollBar { thin: true }

                ColumnLayout {
                    id: choicesContent
                    width: choicesScroll.availableWidth
                    spacing: Theme.space8
                    onHeightChanged: if (nameColor.focusItem.activeFocus)
                        Qt.callLater(() => root.revealChoiceItem(nameColorRow))

                    GridView {
                        id: optionsGrid
                        objectName: "profileAppearanceOptions"
                        Layout.fillWidth: true
                        // Keep a scrollable row when the name controls need more than the remaining height.
                        Layout.preferredHeight: Math.min(rowsHeight, Math.max(minimumRowHeight, availableHeight))
                        readonly property real minimumRowHeight: Math.min(cellHeight, choicesScroll.availableHeight)
                        clip: true
                        readonly property int gap: optionBar.width + Theme.space4
                        readonly property int minimumTileWidth: Theme.dp(root.cardOptions ? 144 : 100)
                        readonly property int columns: Math.max(1, Math.floor(width / (minimumTileWidth + gap)))
                        readonly property int rowsHeight: Math.ceil(root.options.length / columns) * cellHeight
                        readonly property real availableHeight: choicesScroll.availableHeight
                            - (root.editingName ? nameFontRow.implicitHeight + nameColorRow.implicitHeight + 2 * choicesContent.spacing : 0)
                        cellWidth: Math.max(1, Math.floor(width / columns))
                        cellHeight: root.cardOptions
                            ? Math.max(Theme.dp(64), Math.ceil((cellWidth - gap) / root.cardAspect)) + Theme.space8
                            : Theme.dp(110)
                        model: root.visible ? root.options : []
                        cacheBuffer: 0
                        activeFocusOnTab: count > 0
                        interactive: height < rowsHeight
                        keyNavigationEnabled: true
                        ScrollBar.vertical: DiscordScrollBar {
                            id: optionBar
                            enabled: overflowing
                        }
                        onCurrentIndexChanged: if (activeFocus)
                            Qt.callLater(() => root.revealChoiceItem(optionsGrid.currentItem))

                        delegate: DiscordButton {
                            id: tile
                            required property var modelData
                            readonly property bool showLabel: !modelData.id

                            objectName: "profileAppearanceOption-" + (modelData.id || "none")
                            width: Math.max(1, optionsGrid.cellWidth - optionsGrid.gap)
                            height: optionsGrid.cellHeight - Theme.space8
                            focus: GridView.isCurrentItem
                            activeFocusOnTab: false
                            compact: true
                            enabled: !root.profile.detailsSaving
                            text: modelData.id ? Theme.catalogName(modelData) : qsTr("None")
                            checked: root.draft[root.category.key] === modelData.id
                            variant: checked ? "primary" : "neutral"
                            Accessible.role: Accessible.RadioButton
                            Accessible.name: text
                            Accessible.checkable: true
                            Accessible.checked: checked
                            onClicked: root.choose(root.category.key, modelData.id)
                            Keys.onReturnPressed: root.choose(root.category.key, modelData.id)

                            contentItem: ColumnLayout {
                                Item {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: !tile.showLabel
                                    Layout.preferredHeight: Theme.dp(48)
                                    visible: !root.cardOptions || !tile.showLabel

                                    Loader {
                                        anchors.centerIn: parent
                                        active: root.category.key === "avatarFrame"
                                        sourceComponent: AvatarBox {
                                            avatarTint: root.avatarTint
                                            avatarUrl: root.profile.avatarUrl
                                            displayName: root.profile.displayName
                                            decoration: tile.modelData.id
                                            size: Theme.dp(36)
                                        }
                                    }
                                    Rectangle {
                                        id: artwork
                                        objectName: "profileAppearanceOptionCard"
                                        anchors.centerIn: parent
                                        width: Math.min(parent.width, parent.height * root.cardAspect)
                                        height: width / root.cardAspect
                                        visible: root.cardOptions && !tile.showLabel
                                        radius: ornament.cornerRadius * ornament.scale
                                        color: Theme.bgPrimary
                                        ProfileOrnament {
                                            id: ornament
                                            objectName: "profileAppearanceOptionOrnament"
                                            // Scale the entire card so that slices, strokes and the banner keep their proportions.
                                            anchors.centerIn: parent
                                            width: root.cardWidth
                                            height: root.cardHeight
                                            scale: artwork.width / width
                                            effectHeight: root.cardBannerHeight
                                            appearancePreview: true
                                            motionActive: !Theme.simpleAppearance
                                            effect: root.category.key === "profileEffect" && tile.modelData.id ? tile.modelData : null
                                            frame: root.category.key === "profileFrame" && tile.modelData.id ? tile.modelData : null
                                        }
                                    }
                                    DisplayNameText {
                                        anchors.fill: parent
                                        visible: root.editingName
                                        appearancePreview: true
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                        text: root.profile.displayName
                                        decoration: Theme.displayNameDecoration(tile.modelData.id, root.draft.displayNameFont, root.draft.displayNameColor)
                                        baseColor: tile.textColor
                                        surfaceColor: tile.checked ? Theme.brand : Theme.neutral
                                        elide: Text.ElideRight
                                        font.pixelSize: Theme.fontBody
                                    }
                                }
                                Text {
                                    objectName: "appearanceOptionName"
                                    Layout.fillWidth: true
                                    Layout.fillHeight: root.cardOptions
                                    visible: tile.showLabel
                                    text: tile.text
                                    textFormat: Text.PlainText
                                    color: tile.textColor
                                    font.pixelSize: Theme.fontCaption
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    maximumLineCount: 2
                                    wrapMode: Text.Wrap
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }

                    SettingRow {
                        id: nameFontRow
                        visible: root.editingName
                        title: qsTr("Font")
                        DiscordComboBox {
                            objectName: "profileAppearanceNameFont"
                            model: root.fontIds.map(id => id ? Theme.displayNameFontLabel(id) : qsTr("Use style font"))
                            currentIndex: root.fontIds.indexOf(root.draft.displayNameFont)
                            previewAt: index => Theme.displayNameFontPreview(root.fontIds[index])
                            Accessible.name: qsTr("Font")
                            Accessible.description: currentText
                            enabled: !root.profile.detailsSaving
                            Layout.fillWidth: true
                            onActiveFocusChanged: if (activeFocus)
                                Qt.callLater(() => root.revealChoiceItem(nameFontRow))
                            onActivated: index => root.choose("displayNameFont", root.fontIds[index])
                        }
                    }
                    SettingRow {
                        id: nameColorRow
                        visible: root.editingName
                        title: qsTr("Name color")
                        ColorPicker {
                            id: nameColor
                            fieldObjectName: "profileAppearanceNameColor"
                            paletteKeepVisibleItem: editor.columns === 1 ? preview : null
                            defaultColor: Theme.decorationById(Theme.displayNameStyleDefinitions, root.draft.displayNameStyle)?.color || Theme.textStrong
                            fieldAccessibleName: qsTr("Name color")
                            editable: !root.profile.detailsSaving
                            Layout.fillWidth: true
                            onColorEdited: value => {
                                if (nameColor.valid)
                                    root.choose("displayNameColor", value.trim().toUpperCase());
                            }
                        }
                    }
                }
                Connections {
                    target: nameColor.focusItem
                    function onActiveFocusChanged() {
                        if (nameColor.focusItem.activeFocus)
                            Qt.callLater(() => root.revealChoiceItem(nameColorRow));
                    }
                }
            }
        }
    }
}
