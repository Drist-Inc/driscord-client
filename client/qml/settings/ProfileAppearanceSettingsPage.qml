pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import driscord
import driscord as App

SettingsPage {
    id: root

    required property App.SettingsSearchEntry bannerEntry
    required property App.SettingsSearchEntry cosmeticsEntry
    required property SettingsSearchSession searchSession
    required property App.AvatarTint avatarTint
    required property App.Profile profile
    property App.AppearanceSettings appearance: null
    property url draftBanner: ""
    readonly property bool bannerEditing: root.draftBanner.toString() !== ""
    readonly property bool showBannerPreview: root.bannerEditing || (!Theme.simpleAppearance && root.profile.bannerUrl !== "")
    readonly property bool decorationsAvailable: Theme.avatarFrameCatalogAvailable || Theme.profileEffectDefinitions.length > 0
        || Theme.profileFrameDefinitions.length > 0 || Theme.displayNameStyleDefinitions.length > 0

    function clearBannerDraft() {
        root.draftBanner = "";
        if (Platform.isWeb)
            browserBannerPicker?.clear();
    }

    onVisibleChanged: {
        if (root.visible) {
            profileAccent?.reset();
            root.clearBannerDraft();
        } else {
            if (appearanceDialog?.visible)
                appearanceDialog.close();
            if (bannerPicker?.visible)
                bannerPicker.close();
            if (Platform.isWeb)
                root.clearBannerDraft();
        }
    }

    Connections {
        target: root.profile
        function onBannerSaved() { root.clearBannerDraft(); }
    }

    ProfileAppearanceDialog {
        id: appearanceDialog
        profile: root.profile
        avatarTint: root.avatarTint
    }

    App.BrowserAvatarPicker {
        id: browserBannerPicker
        onSelected: function(file) { root.draftBanner = file; }
    }

    FileDialog {
        id: bannerPicker
        objectName: "profileBannerFilePicker"
        title: qsTranslate("AccountSettingsPage", "Choose banner image…")
        nameFilters: [qsTranslate("AvatarCropDialog", "Images (*.png *.jpg *.jpeg *.gif *.webp)")]
        onAccepted: root.draftBanner = selectedFile
    }

    GridLayout {
        columns: width >= Theme.dp(680) ? 2 : 1
        columnSpacing: Theme.space16
        rowSpacing: Theme.space16
        Layout.fillWidth: true

        Rectangle {
            id: preview
            Layout.fillWidth: true
            Layout.preferredWidth: Theme.dp(320)
            Layout.maximumWidth: Theme.dp(400)
            Layout.alignment: Qt.AlignTop | Qt.AlignLeft
            implicitHeight: cover.height + Theme.dp(72)
            color: Theme.bgCard
            radius: Theme.cornerRadius(Theme.radiusSurface)

            Rectangle {
                id: cover
                width: parent.width
                height: Math.max(Theme.dp(80), Math.round(width / 3))
                radius: preview.radius
                bottomLeftRadius: 0
                bottomRightRadius: 0
                color: !Theme.simpleAppearance && profileAccent.valid && profileAccent.draft !== ""
                    ? profileAccent.draft : Theme.brand

                RoundedClip {
                    width: parent.width
                    height: parent.height + radius
                    radius: preview.radius
                    visible: root.showBannerPreview
                    Image {
                        id: bannerPreview
                        objectName: "profileBannerPreview"
                        width: parent.width
                        height: cover.height
                        source: root.bannerEditing ? root.draftBanner : !root.showBannerPreview ? ""
                            : (root.avatarTint.images ? root.avatarTint.images.source(root.profile.bannerUrl, String(root.avatarTint.images.epoch))
                                                     : root.profile.bannerUrl)
                        sourceSize.width: root.bannerEditing ? Theme.dp(768) : -1
                        sourceSize.height: root.bannerEditing ? Theme.dp(768) : -1
                        fillMode: Image.PreserveAspectCrop
                        clip: true
                        autoTransform: true
                        cache: !Platform.isWeb || !root.bannerEditing
                        asynchronous: true
                    }
                }
            }

            ProfileOrnament {
                anchors.fill: parent
                effectHeight: cover.height
                effect: Theme.decorationById(Theme.profileEffectDefinitions, root.profile.profileEffect)
                frame: Theme.decorationById(Theme.profileFrameDefinitions, root.profile.profileFrame)
                motionActive: root.visible
            }

            AvatarBox {
                id: avatar
                x: Theme.space16
                y: cover.height - size / 2
                size: Theme.dp(64)
                avatarTint: root.avatarTint
                displayName: root.profile.displayName
                avatarUrl: root.profile.avatarUrl
                decoration: root.profile.avatarFrame
            }

            DisplayNameText {
                anchors {
                    left: avatar.right
                    right: parent.right
                    top: cover.bottom
                    margins: Theme.space16
                }
                text: root.profile.displayName
                decoration: Theme.displayNameDecoration(root.profile.displayNameStyle, root.profile.displayNameFont, root.profile.displayNameColor)
                surfaceColor: preview.color
                font { pixelSize: Theme.fontTitle; bold: true }
                elide: Text.ElideRight
            }
        }

        SettingsCard {
            objectName: "profileAppearanceSettings"
            Layout.alignment: Qt.AlignTop
            spacing: Theme.space12

            SettingCaption {
                id: bannerCaption
                text: root.entryTitle(root.bannerEntry)
                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.bannerEntry
                    targetItem: bannerCaption
                    focusItem: chooseBanner
                    viewport: root.contentItem
                }
            }
            Text {
                Layout.fillWidth: true
                text: qsTranslate("AccountSettingsPage", "The banner uses a center crop. Choose a static PNG, JPEG, WebP or GIF up to 5 MB.")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
            }
            Flow {
                Layout.fillWidth: true
                spacing: Theme.space8

                DiscordButton {
                    id: chooseBanner
                    objectName: "profileChooseBannerButton"
                    touch: root.mobile || root.width < Theme.dp(440)
                    width: Math.min(implicitWidth, parent.width)
                    text: root.profile.bannerUrl === "" ? qsTranslate("AccountSettingsPage", "Choose banner image…")
                        : qsTranslate("AccountSettingsPage", "Replace banner image…")
                    enabled: !root.profile.bannerSaving && !browserBannerPicker.pending
                    variant: "neutral"
                    onClicked: Platform.isWeb ? browserBannerPicker.open() : bannerPicker.open()
                }
                DiscordButton {
                    objectName: "profileBannerSave"
                    visible: root.bannerEditing
                    enabled: !root.profile.bannerSaving && !browserBannerPicker.pending && bannerPreview.status === Image.Ready
                    text: qsTranslate("AccountSettingsPage", "Save")
                    variant: "primary"
                    onClicked: root.profile.uploadBanner(root.draftBanner)
                }
                DiscordButton {
                    visible: root.bannerEditing
                    enabled: !root.profile.bannerSaving
                    text: qsTranslate("AccountSettingsPage", "Cancel")
                    variant: "neutral"
                    onClicked: root.clearBannerDraft()
                }
                DiscordButton {
                    objectName: "profileBannerRemove"
                    touch: root.mobile || root.width < Theme.dp(440)
                    width: Math.min(implicitWidth, parent.width)
                    visible: !root.bannerEditing && root.profile.bannerUrl !== ""
                    enabled: !root.profile.bannerSaving
                    text: qsTranslate("AccountSettingsPage", "Remove banner image")
                    variant: "neutral"
                    onClicked: root.profile.removeBanner()
                }
            }
            Text {
                visible: root.bannerEditing && bannerPreview.status === Image.Error
                Layout.fillWidth: true
                text: qsTranslate("AccountSettingsPage", "The selected banner could not be previewed.")
                color: Theme.red
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                visible: browserBannerPicker.error !== ""
                text: browserBannerPicker.error
                textFormat: Text.PlainText
                color: Theme.dangerText
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
            }

            AppearanceAccentField {
                id: profileAccent
                Layout.fillWidth: true
                enabled: !root.profile.detailsSaving
                fallbackLabel: qsTranslate("AccountSettingsPage", "Use client accent")
                savedValue: root.profile.appearanceAccent
                onApplyRequested: value => root.profile.setAppearanceAccent(value)
            }

            DiscordButton {
                id: customize
                objectName: "profileAppearanceButton"
                text: qsTranslate("AccountSettingsPage", "Customize profile")
                enabled: root.decorationsAvailable && !root.profile.detailsSaving
                variant: "neutral"
                onClicked: appearanceDialog.open()

                property SettingsSearchAnchor searchAnchor: SettingsSearchAnchor {
                    session: root.searchSession
                    entry: root.cosmeticsEntry
                    targetItem: customize
                    focusItem: customize
                    viewport: root.contentItem
                }
            }
            Text {
                visible: !root.decorationsAvailable
                text: root.appearance?.catalogLoading ? qsTranslate("AppearanceControls", "Loading customization options…")
                    : qsTranslate("AppearanceControls", "Customization options unavailable")
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            DiscordButton {
                visible: !root.decorationsAvailable && root.appearance !== null && !root.appearance.catalogLoading
                text: qsTranslate("AppearanceControls", "Retry")
                compact: true
                onClicked: root.appearance?.refreshCatalog()
            }
        }
    }
}
