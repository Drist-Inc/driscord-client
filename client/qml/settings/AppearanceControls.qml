pragma ComponentBehavior: Bound
import QtQuick
import QtQuick as Quick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import driscord
import driscord as App

SettingsCard {
    id: root

    required property App.AppearanceSettings appearance
    readonly property var draft: root.edited ?? root.appearance?.values ?? ({})
    readonly property string draftAccent: root.draft.accent ?? ""
    readonly property var selectedTheme: Theme.themeById(root.draft.mode ?? "")
    readonly property bool catalogAvailable: Theme.themeDefinitions.length > 0
    readonly property Item modeControl: root.catalogAvailable ? catalogButton : null
    readonly property string systemPalette: Quick.Application.styleHints.colorScheme === Qt.Light ? "light" : "dark"
    readonly property string previewId: {
        const current = root.appearance?.palette ?? "dark";
        if (!root.catalogAvailable && root.edited === null)
            return current;
        if (Theme.paletteBaseFor(root.draft.mode ?? "") === "system" && !root.draft.scheduled)
            return root.systemPalette;
        return root.appearance?.previewPalette(root.draft) ?? current;
    }
    readonly property string previewMode: Theme.paletteBaseFor(root.previewId)
    readonly property bool schedulingAllowed: Theme.paletteBaseFor(root.draft.mode ?? "") !== "contrast"
    readonly property bool scheduleVisible: root.schedulingAllowed && (root.draft.scheduled ?? false)
    readonly property bool validSchedule: !root.scheduleVisible
        || (lightTime.acceptableInput && darkTime.acceptableInput && lightTime.text !== darkTime.text)
    readonly property bool accentEditable: root.previewMode !== "contrast" && !root.draft.simpleAppearance
    readonly property bool valid: (!root.accentEditable || accentPicker.valid) && root.validSchedule
    readonly property bool previewClientWallpaper: root.draft.wallpaperScope === "client"
    readonly property real availableContentWidth: Math.max(0, root.width - 2 * Theme.space16)
    property var edited: null
    property string notice: ""

    onDraftAccentChanged: if (accentPicker)
        accentPicker.color = root.draftAccent
    onVisibleChanged: if (!root.visible && themeCatalog?.visible)
        themeCatalog.close()
    Component.onCompleted: accentPicker.color = root.draftAccent

    function replaceDraft(values: var): void {
        root.edited = values;
        accentPicker.color = root.draftAccent;
        root.notice = "";
    }

    function change(key: string, value: var): void {
        const updated = Object.assign({}, root.draft);
        updated[key] = value;
        root.edited = updated;
        root.notice = "";
    }
    function timeLabel(minutes: int): string {
        return ("0" + Math.floor(minutes / 60)).slice(-2) + ":" + ("0" + minutes % 60).slice(-2);
    }
    function minutes(label: string): int {
        return Number(label.slice(0, 2)) * 60 + Number(label.slice(3, 5));
    }

    enabled: root.appearance !== null
    visible: root.appearance !== null

    SettingCaption { text: qsTr("Theme editor") }

    Text {
        objectName: "appearanceCatalogStatus"
        visible: root.selectedTheme === null
        text: root.catalogAvailable ? qsTr("Saved theme unavailable")
            : (root.appearance?.catalogLoading ? qsTr("Loading customization options…") : qsTr("Customization options unavailable"))
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
        Layout.maximumWidth: root.availableContentWidth
        Layout.alignment: Qt.AlignLeft
    }
    DiscordButton {
        objectName: "appearanceCatalogRetry"
        visible: !root.catalogAvailable && !(root.appearance?.catalogLoading ?? false)
        text: qsTr("Retry")
        compact: true
        onClicked: root.appearance?.refreshCatalog()
    }
    RowLayout {
        visible: root.catalogAvailable
        spacing: Theme.space8
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.maximumWidth: root.availableContentWidth
        Text {
            objectName: "appearanceCurrentTheme"
            text: root.selectedTheme ? Theme.catalogName(root.selectedTheme) : ""
            textFormat: Text.PlainText
            color: Theme.textStrong
            font.pixelSize: Theme.fontBody
            elide: Text.ElideRight
            Layout.fillWidth: true
        }
        DiscordButton {
            id: catalogButton
            objectName: "appearanceCatalogButton"
            text: qsTr("Browse themes")
            compact: true
            onClicked: themeCatalog.open()
        }
    }

    DiscordDialog {
        id: themeCatalog
        objectName: "appearanceCatalogDialog"
        parent: Overlay.overlay
        title: qsTr("Theme catalog")
        preferredWidth: Math.max(1, Math.min(Theme.dp(752), (parent?.width ?? Theme.dp(768)) - Theme.space16))
        preferredHeight: Math.max(1, Math.min(Theme.dp(600), (parent?.height ?? Theme.dp(616)) - Theme.space16))
        acceptText: qsTr("Close")
        acceptVariant: "neutral"

        readonly property var matches: {
            const query = themeQuery.text.trim().toLowerCase();
            if (query === "")
                return Theme.themeDefinitions;
            return Theme.themeDefinitions.filter(theme => [theme.id, theme.name, theme.nameRu]
                                                 .some(name => (name ?? "").toLowerCase().includes(query)));
        }

        function choose(theme: var): void {
            if (!theme)
                return;
            if (root.draft.mode !== theme.id)
                root.change("mode", theme.id);
            themeCatalog.close();
        }

        onAboutToShow: themeQuery.clear()
        onOpened: {
            const selectedIndex = themeCatalog.matches.findIndex(theme => theme.id === root.draft.mode);
            if (themeGrid.count > 0) {
                themeGrid.currentIndex = Math.max(0, selectedIndex);
                themeGrid.positionViewAtIndex(themeGrid.currentIndex, GridView.Contain);
            }
            themeQuery.forceActiveFocus();
        }
        onClosed: if (catalogButton.visible)
            catalogButton.forceActiveFocus(Qt.PopupFocusReason)

        contentItem: ColumnLayout {
            spacing: Theme.space12

            DiscordTextField {
                id: themeQuery
                objectName: "appearanceCatalogSearch"
                placeholderText: qsTr("Search themes")
                Accessible.name: themeQuery.placeholderText
                Layout.fillWidth: true
                onTextChanged: {
                    themeGrid.currentIndex = themeCatalog.matches.length === 0 ? -1 : 0;
                    themeGrid.positionViewAtBeginning();
                }
                onAccepted: themeCatalog.choose(themeCatalog.matches[themeGrid.currentIndex])
                Keys.onDownPressed: if (themeGrid.count > 0)
                    themeGrid.forceActiveFocus(Qt.TabFocusReason)
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                GridView {
                    id: themeGrid
                    objectName: "appearanceCatalog"
                    readonly property int gap: themeBar.width + Theme.space4
                    readonly property int columns: Math.max(1, Math.floor(width / (Theme.dp(92) + gap)))
                    anchors.fill: parent
                    model: themeCatalog.visible ? themeCatalog.matches : []
                    cellWidth: Math.max(1, Math.floor(width / columns))
                    cellHeight: Theme.dp(128)
                    cacheBuffer: 0
                    clip: true
                    activeFocusOnTab: count > 0
                    Keys.onReturnPressed: themeCatalog.choose(themeCatalog.matches[themeGrid.currentIndex])
                    Keys.onEnterPressed: themeCatalog.choose(themeCatalog.matches[themeGrid.currentIndex])

                    ScrollBar.vertical: DiscordScrollBar {
                        id: themeBar
                        enabled: overflowing
                    }

                    delegate: ThemeCard {
                        required property var modelData

                        objectName: "appearanceThemeCard-" + modelData.id
                        width: Math.max(1, themeGrid.cellWidth - themeGrid.gap)
                        height: themeGrid.cellHeight - Theme.space8
                        focus: GridView.isCurrentItem
                        activeFocusOnTab: false
                        thumbnailPalette: modelData.base === "system" ? root.systemPalette : modelData.id
                        text: Theme.catalogName(modelData)
                        checked: root.draft.mode === modelData.id
                        onClicked: themeCatalog.choose(modelData)
                    }
                }

                Text {
                    objectName: "appearanceCatalogEmpty"
                    anchors.centerIn: parent
                    width: parent.width
                    visible: themeCatalog.visible && themeGrid.count === 0
                    text: qsTr("No matching themes")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                }
            }
        }
    }

    AppearancePreview {
        paletteId: root.previewId
        values: root.draft
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        Layout.maximumWidth: root.availableContentWidth
        Layout.alignment: Qt.AlignLeft
    }

    SettingRow {
        id: accentRow
        title: qsTr("Accent color")
        hint: qsTr("Enter a hex color or leave it blank to use the theme accent.")
        primaryControlHeight: accentPicker.width < accentPicker.minimumRowWidth ? accentPicker.focusItem.implicitHeight : 0
        ColorPicker {
            id: accentPicker
            fieldObjectName: "appearanceAccent"
            defaultColor: Theme.paletteColor(root.previewId, "brand")
            swatchAccessibleName: qsTr("Choose color")
            fieldAccessibleName: qsTr("Accent color")
            resetAccessibleDescription: accentPicker.defaultColorLabel
            Layout.fillWidth: true
            Layout.alignment: accentRow.alignToPrimaryControl ? Qt.AlignTop : Qt.AlignVCenter
            editable: root.accentEditable
            onColorEdited: value => {
                if (accentPicker.valid)
                    root.change("accent", value.trim());
            }
        }
    }
    SettingRow {
        title: qsTr("Light and dark schedule")
        DiscordSwitch {
            objectName: "appearanceSchedule"
            checked: root.draft.scheduled ?? false
            enabled: root.schedulingAllowed
            Accessible.name: qsTr("Light and dark schedule")
            onToggled: root.change("scheduled", checked)
        }
    }
    SettingRow {
        visible: root.scheduleVisible
        title: qsTr("Switch to light at")
        DiscordTextField {
            id: lightTime
            objectName: "appearanceLightAt"
            text: root.timeLabel(root.draft.lightAt ?? 420)
            placeholderText: "07:00"
            Accessible.name: qsTr("Switch to light at")
            Layout.preferredWidth: Theme.dp(100)
            validator: RegularExpressionValidator { regularExpression: /^([01][0-9]|2[0-3]):[0-5][0-9]$/ }
            onTextEdited: if (acceptableInput) root.change("lightAt", root.minutes(text))
        }
    }
    SettingRow {
        visible: root.scheduleVisible
        title: qsTr("Switch to dark at")
        DiscordTextField {
            id: darkTime
            objectName: "appearanceDarkAt"
            text: root.timeLabel(root.draft.darkAt ?? 1140)
            placeholderText: "19:00"
            Accessible.name: qsTr("Switch to dark at")
            Layout.preferredWidth: Theme.dp(100)
            validator: RegularExpressionValidator { regularExpression: /^([01][0-9]|2[0-3]):[0-5][0-9]$/ }
            onTextEdited: if (acceptableInput) root.change("darkAt", root.minutes(text))
        }
    }
    SettingRow {
        title: qsTr("Wallpaper")
        RowLayout {
            spacing: Theme.space8
            DiscordButton {
                text: qsTr("Choose image")
                compact: true
                onClicked: wallpaperDialog.open()
            }
            DiscordButton {
                text: qsTr("Remove")
                compact: true
                enabled: !!root.draft.wallpaper
                onClicked: root.change("wallpaper", "")
            }
        }
    }
    SettingRow {
        title: qsTr("Wallpaper area")
        visible: !!root.draft.wallpaper
        DiscordComboBox {
            objectName: "wallpaperAreaCombo"
            Accessible.name: qsTr("Wallpaper area")
            model: [qsTr("Chat only"), qsTr("Entire client")]
            currentIndex: root.previewClientWallpaper ? 1 : 0
            Layout.fillWidth: true
            onActivated: index => root.change("wallpaperScope", index === 1 ? "client" : "chat")
        }
    }
    SettingRow {
        title: qsTr("Wallpaper brightness")
        visible: !!root.draft.wallpaper
        DiscordSlider {
            from: 0.3
            to: 1
            stepSize: 0.05
            value: root.draft.brightness ?? 1
            Accessible.name: qsTr("Wallpaper brightness")
            onMoved: root.change("brightness", value)
        }
    }
    SettingRow {
        title: qsTr("Wallpaper blur")
        visible: !!root.draft.wallpaper
        DiscordSlider {
            from: 0
            to: 1
            stepSize: 0.05
            value: root.draft.blur ?? 0
            Accessible.name: qsTr("Wallpaper blur")
            onMoved: root.change("blur", value)
        }
    }
    SettingRow {
        title: qsTr("Panel opacity")
        hint: qsTr("The client raises panel opacity when needed to keep text readable.")
        visible: !!root.draft.wallpaper && root.previewClientWallpaper
        DiscordSlider {
            objectName: "wallpaperTintSlider"
            from: 0.78
            to: 1
            stepSize: 0.02
            value: root.draft.wallpaperTint ?? 0.88
            Accessible.name: qsTr("Panel opacity")
            onMoved: root.change("wallpaperTint", value)
        }
    }

    SettingCaption { text: qsTr("Accessibility") }

    SettingRow {
        title: qsTr("Chat text size")
        DiscordComboBox {
            objectName: "chatTextScale"
            readonly property var sizes: [0.8, 0.9, 1, 1.1, 1.25, 1.5]
            model: sizes.map(scale => Math.round(scale * 100) + "%")
            currentIndex: sizes.indexOf(root.draft.chatTextScale ?? 1)
            Accessible.name: qsTr("Chat text size")
            Layout.preferredWidth: Theme.dp(135)
            onActivated: index => root.change("chatTextScale", sizes[index])
        }
    }
    SettingRow {
        title: qsTr("Compact layout")
        DiscordSwitch {
            checked: root.draft.compactLayout ?? false
            Accessible.name: qsTr("Compact layout")
            onToggled: root.change("compactLayout", checked)
        }
    }
    SettingRow {
        title: qsTr("Reduce motion")
        hint: qsTr("Reduces interface transitions, shows static avatars, and stops GIFs and videos from playing automatically.")
        DiscordSwitch {
            checked: root.draft.reducedMotion ?? false
            Accessible.name: qsTr("Reduce motion")
            onToggled: root.change("reducedMotion", checked)
        }
    }
    SettingRow {
        title: qsTr("Simplified appearance")
        hint: qsTr("Hides custom wallpaper, profile banners, avatar frames, and decorative accents in profiles, rooms, and invitations.")
        DiscordSwitch {
            checked: root.draft.simpleAppearance ?? false
            Accessible.name: qsTr("Simplified appearance")
            onToggled: root.change("simpleAppearance", checked)
        }
    }

    Flow {
        Layout.fillWidth: true
        spacing: Theme.space8

        DiscordButton {
            text: qsTr("Import preset")
            compact: true
            onClicked: importDialog.open()
        }
        DiscordButton {
            text: qsTr("Export preset")
            compact: true
            enabled: root.valid
            onClicked: exportDialog.open()
        }
        DiscordButton {
            text: qsTr("Reset theme")
            compact: true
            onClicked: root.replaceDraft(root.appearance.defaults())
        }
        DiscordButton {
            objectName: "appearanceApply"
            text: qsTr("Apply")
            variant: "primary"
            compact: true
            enabled: root.edited !== null && root.valid
            onClicked: {
                root.appearance.apply(root.draft);
                root.replaceDraft(null);
            }
        }
    }
    Text {
        textFormat: Text.PlainText
        Layout.fillWidth: true
        visible: text !== ""
        text: !root.validSchedule ? qsTr("Enter two different times in 24-hour format.") : root.notice
        color: Theme.dangerText
        font.pixelSize: Theme.fontBody
        wrapMode: Text.WordWrap
    }

    FileDialog {
        id: wallpaperDialog
        title: qsTr("Choose wallpaper")
        nameFilters: [qsTr("Images (*.png *.jpg *.jpeg *.webp)")]
        onAccepted: {
            const file = root.appearance.wallpaperFile(selectedFile);
            if (file !== "")
                root.change("wallpaper", file);
            else
                root.notice = qsTr("Unable to open this image.");
        }
    }
    FileDialog {
        id: importDialog
        title: qsTr("Import theme preset")
        nameFilters: [qsTr("Theme presets (*.json)")]
        onAccepted: {
            const preset = root.appearance.importPreset(selectedFile);
            if (!preset.mode) {
                root.notice = qsTr("This theme preset is invalid or unsupported.");
                return;
            }
            root.replaceDraft(Object.assign({}, root.draft, preset));
        }
    }
    FileDialog {
        id: exportDialog
        title: qsTr("Export theme preset")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("Theme presets (*.json)")]
        defaultSuffix: "json"
        onAccepted: {
            root.notice = root.appearance.exportPreset(selectedFile, root.draft) ? "" : qsTr("Unable to save the theme preset.");
        }
    }

    component ThemeCard: DiscordButton {
        id: card

        required property string thumbnailPalette
        readonly property bool classicThumbnail: Theme.isClassicTheme(card.thumbnailPalette)

        function swatch(token: string): color {
            return Theme.paletteColor(card.thumbnailPalette, token);
        }

        padding: Theme.space8
        leftPadding: padding
        rightPadding: padding
        compact: true
        variant: checked ? "primary" : "neutral"
        Accessible.role: Accessible.RadioButton
        Accessible.checkable: true
        Accessible.checked: checked
        Accessible.name: text

        contentItem: ColumnLayout {
            spacing: Theme.space4

            Rectangle {
                objectName: "appearanceThemeThumbnail"
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.dp(60)
                color: card.swatch("bgPrimary")
                radius: card.classicThumbnail ? 0 : Theme.radiusSmall
                clip: true
                Accessible.ignored: true

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    Rectangle {
                        visible: card.classicThumbnail
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.space8 + Theme.space2
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0.0; color: Theme.classicToken(card.thumbnailPalette, "titleStart") }
                            GradientStop { position: 1.0; color: Theme.classicToken(card.thumbnailPalette, "titleEnd") }
                        }

                        ClassicLed {
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter; rightMargin: 3 }
                            paletteId: card.thumbnailPalette
                            size: 6
                            lit: true
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        spacing: 0

                        Rectangle {
                            Layout.preferredWidth: Theme.space24
                            Layout.fillHeight: true
                            color: card.swatch("bgSecondary")
                            radius: card.classicThumbnail ? 0 : Theme.radiusSmall
                            topRightRadius: 0
                            bottomRightRadius: 0

                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: card.classicThumbnail ? Theme.space4 : Theme.space8
                                width: Theme.space16
                                height: width
                                radius: card.classicThumbnail ? 0 : Theme.radiusSmall
                                color: card.swatch("brand")
                            }
                            Rectangle {
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: card.classicThumbnail ? Theme.space24 : Theme.space24 + Theme.space4
                                width: Theme.space16
                                height: Theme.space4
                                radius: card.classicThumbnail ? 0 : Theme.radiusSmall
                                color: card.swatch("bgSelected")
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.margins: Theme.space8
                            spacing: Theme.space4

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: Theme.space4
                                radius: card.classicThumbnail ? 0 : Theme.radiusSmall
                                color: card.swatch("textStrong")
                            }
                            Rectangle {
                                Layout.preferredWidth: Math.round(parent.width * 0.6)
                                Layout.preferredHeight: Theme.space4
                                radius: card.classicThumbnail ? 0 : Theme.radiusSmall
                                color: card.swatch("textMuted")
                            }
                            Item { Layout.fillHeight: true }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.space4
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Theme.space12
                                    radius: card.classicThumbnail ? 0 : Theme.radiusSmall
                                    color: card.classicThumbnail
                                        ? Theme.classicToken(card.thumbnailPalette, "fieldBg")
                                        : card.swatch("bgTertiary")
                                }
                                Rectangle {
                                    Layout.preferredWidth: Theme.space12
                                    Layout.preferredHeight: Theme.space12
                                    radius: card.classicThumbnail ? 0 : Theme.radiusSmall
                                    color: card.swatch("brand")
                                }
                            }
                        }
                    }
                }

                ClassicBevel {
                    anchors.fill: parent
                    visible: card.classicThumbnail
                    paletteId: card.thumbnailPalette
                    raised: true
                    singleLine: true
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space4

                Text {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredHeight: 2 * (font.pixelSize + Theme.space4)
                    text: card.text
                    textFormat: Text.PlainText
                    color: card.textColor
                    font: card.font
                    maximumLineCount: 2
                    wrapMode: Text.Wrap
                    elide: Text.ElideRight
                    verticalAlignment: Text.AlignVCenter
                }
                IconBox {
                    visible: card.checked
                    size: Theme.space12
                    Layout.preferredWidth: size
                    Layout.preferredHeight: size
                    source: "qrc:/icons/check.svg"
                    color: card.textColor
                }
            }
        }
    }
}
