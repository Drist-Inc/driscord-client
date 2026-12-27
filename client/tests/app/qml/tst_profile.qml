import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "MemberProfile"

    function test_detailsAreDisplayedAsPlainText() {
        setupProfile()
        const previousCatalog = Theme.catalog
        Theme.catalog = application.appearance.catalog
        const pronouns = "<b>they</b>"
        const bio = "About me\n<img src=\"example.png\">"
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            pronouns: pronouns, bio: bio, avatarFrame: "gold", appearanceAccent: "#445588"
        }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        try {
            popup.openFor(9)
            const pronounField = child(popup, "memberProfilePronouns")
            const bioField = child(popup, "memberProfileBio")
            tryCompare(pronounField, "text", pronouns)
            compare(pronounField.textFormat, Text.PlainText)
            tryCompare(bioField, "text", bio)
            compare(bioField.textFormat, TextEdit.PlainText)
            compare(child(popup, "memberProfileAvatar").decoration, "gold")
            verify(child(popup, "avatarDecoration").visible)
        } finally {
            Theme.catalog = previousCatalog
            popup.destroy()
        }
    }

    function test_profileGeometryUsesThemeCornerRadius() {
        const previousCatalog = Theme.catalog
        const previousAppearanceState = Theme.captureAppearanceState()
        const frame = { id: "profile-geometry-frame", name: "Profile geometry frame", style: "tech", color: "#e4ad64" }
        Theme.catalog = Object.assign({}, application.appearance.catalog, { profileFrames: [frame] })
        Theme.applyAppearance({ reducedMotion: true }, "dark", "classic-98")
        setupProfile()
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], { profileFrame: frame.id }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        try {
            popup.openFor(9)
            tryCompare(popup, "opened", true)
            tryCompare(popup, "sizingFrames", 0)
            const background = child(popup, "memberProfileBackground")
            const banner = child(popup, "memberProfileBanner")
            const voice = child(popup, "memberProfileVoiceCard")
            const roles = child(popup, "memberRoleChip_2")
            const avatarFrame = child(popup, "memberProfileAvatarFrame")
            const bannerImage = child(popup, "memberProfileBannerImage")
            const frameOrnament = child(popup, "memberProfileFrameOrnament")
            const status = child(child(popup, "memberProfileAvatar"), "avatarStatusIndicator")
            tryCompare(frameOrnament, "frameVisible", true)
            compare(background.radius, 0)
            compare(banner.radius, 0)
            compare(voice.radius, 0)
            compare(roles.radius, 0)
            compare(avatarFrame.radius, 0)
            compare(bannerImage.height, banner.height)
            compare(status.radius, 0)
            compare(background.border.width, 0)

            popup.close()
            tryCompare(popup, "visible", false)
            directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], { profileFrame: "" }) }
            Theme.applyAppearance(previousAppearanceState.appearance, previousAppearanceState.paletteMode, "dark")
            popup.openFor(9)
            tryCompare(popup, "opened", true)
            tryCompare(frameOrnament, "frameVisible", false)
            tryCompare(status, "radius", status.width / 2)
            compare(background.radius, Theme.radiusSurface)
            compare(banner.radius, Theme.radiusSurface)
            compare(voice.radius, Theme.radiusSurface)
            compare(roles.radius, roles.height / 2)
            compare(avatarFrame.radius, avatarFrame.width / 2)
            compare(bannerImage.height, banner.height)
            compare(background.border.width, Theme.popupOutlineWidth)
        } finally {
            popup.destroy()
            Theme.catalog = previousCatalog
            Theme.restoreAppearanceState(previousAppearanceState)
        }
    }

    function test_selfProfileCardAndBannerUseThemeCornerRadius() {
        const appearanceState = Theme.captureAppearanceState()
        Theme.applyAppearance(appearanceState.appearance, "dark", "classic-98")
        const panel = load("SelfPanel", {
            audio: audio,
            avatarTint: avatarTint,
            profile: profile,
            inCall: false
        }, testCase.Window.contentItem)
        const menu = child(panel, "selfProfileMenu")
        try {
            compare(panel.radius, 0)
            menu.open()
            tryCompare(menu, "opened", true)
            const banner = child(menu, "selfProfileBanner")
            compare(banner.parent.radius, 0)

            Theme.applyAppearance(appearanceState.appearance, "dark", "dark")
            compare(panel.radius, Theme.radiusSurface)
            compare(banner.parent.radius, Theme.radiusControl)
        } finally {
            menu.close()
            panel.destroy()
            Theme.restoreAppearanceState(appearanceState)
        }
    }

    function test_catalogFrameCanBePreviewedSavedAndRemovedFromTheCatalog() {
        const previousCatalog = Theme.catalog
        const catalog = application.appearance.catalog
        const frame = {id: "emerald-rift", name: "Emerald rift", nameRu: "Изумрудный разлом",
            color: "#19b97c", rings: 2, marker: true}
        profile.avatarFrame = frame.id
        Theme.catalog = Qt.binding(() => application.appearance.catalog)
        const settings = profileAppearanceSettings()
        const page = child(settings, "profileAppearanceSettingsPage")
        try {
            const dialog = openProfileAppearance(page)
            const preview = child(dialog, "profileAppearanceAvatar")
            const choices = child(dialog, "profileAppearanceOptions")
            const save = child(dialog, "profileAppearanceSave")
            compare(findChild(preview, "avatarDecoration"), null)
            compare(findChild(page, "avatarDecoration"), null, "A stored ID waits for its catalog metadata")
            compare(choices.count, catalog.avatarFrames.length + 1)
            compare(profile.avatarFrame, frame.id)

            application.appearance.catalog = Object.assign({}, catalog, {
                avatarFrames: Array.from(catalog.avatarFrames).concat([frame])
            })
            tryVerify(() => findChild(page, "avatarDecoration") !== null)
            tryVerify(() => findChild(preview, "avatarDecoration") !== null)
            const decoration = child(page, "avatarDecoration")
            const previewDecoration = child(preview, "avatarDecoration")
            tryCompare(decoration, "visible", true)
            tryCompare(previewDecoration, "visible", true)
            verify(Qt.colorEqual(decoration.border.color, frame.color))
            verify(child(decoration, "avatarDecorationInnerRing").visible)
            verify(child(decoration, "avatarDecorationMarker").visible)
            const option = profileAppearanceOption(dialog, frame.id)
            verify([frame.name, frame.nameRu].includes(option.text))
            verify(option.checked)
            verify(!save.enabled)

            profile.avatarFrame = ""
            option.clicked()
            compare(profile.avatarFrame, "", "Choosing a frame changes only the preview")
            verify(child(preview, "avatarDecoration").visible)
            verify(save.enabled)
            save.clicked()
            tryCompare(dialog, "visible", false)
            compare(profile.avatarFrame, frame.id)

            application.appearance.catalog = catalog
            tryVerify(() => findChild(page, "avatarDecoration") === null)
            compare(profile.avatarFrame, frame.id, "Removing a catalog item does not rewrite the user's choice")
        } finally {
            Theme.catalog = previousCatalog
            application.appearance.catalog = catalog
            settings.destroy()
        }
    }

    function profileAppearanceSettings() {
        const settings = load("SettingsDialog", {profile: profile, mobile: false})
        settings.openProfileAppearance()
        tryCompare(settings, "opened", true)
        return settings
    }

    function openProfileAppearance(page) {
        const button = child(page, "profileAppearanceButton")
        verify(button.enabled)
        button.clicked()
        const dialog = child(page, "profileAppearanceDialog")
        tryCompare(dialog, "opened", true)
        return dialog
    }

    function profileAppearanceOption(dialog, id) {
        const choices = child(dialog, "profileAppearanceOptions")
        const objectName = "profileAppearanceOption-" + (id || "none")
        tryVerify(() => visualChild(choices, objectName) !== null)
        return child(choices, objectName)
    }

    function test_compactProfileCoverEndsOnTheSameRowAsTheEffect() {
        const previousCatalog = Theme.catalog
        Theme.catalog = application.appearance.catalog
        const settings = profileAppearanceSettings()
        try {
            const page = child(settings, "profileAppearanceSettingsPage")
            const dialog = openProfileAppearance(page)
            const preview = child(dialog, "profileAppearancePreview")
            const avatar = child(preview, "profileAppearanceAvatar")
            const effect = child(preview, "profileEffectAsset")
            dialog.preferredWidth = Theme.dp(392)
            for (const height of [620, 573, 507]) {
                dialog.preferredHeight = Theme.dp(height)
                tryVerify(() => preview.height > 0 && preview.height < dialog.cardHeight
                          && Math.abs(preview.height - dialog.compactPreviewHeight) < 1)
                const edge = Math.round(dialog.cardBannerHeight * preview.height / dialog.cardHeight)
                compare(effect.height, edge)
                compare(avatar.y + avatar.height / 2, edge)
            }
        } finally {
            Theme.catalog = previousCatalog
            settings.destroy()
        }
    }

    function test_twoColumnProfilePreviewFitsShortWindowAndKeepsCompactSizing() {
        const previousCatalog = Theme.catalog
        const previousPalette = Theme.paletteMode
        const previousLanguage = languageSettings.language
        const window = Window.window
        const oldWidth = window.width
        const oldHeight = window.height
        Theme.catalog = application.appearance.catalog
        Theme.paletteMode = "dark"
        languageSettings.language = "ru"
        let settings
        try {
            window.width = 780
            window.height = 360
            settings = profileAppearanceSettings()
            const page = child(settings, "profileAppearanceSettingsPage")
            const dialog = openProfileAppearance(page)
            const preview = child(dialog, "profileAppearancePreview")
            const editor = preview.parent
            const footer = dialog.footer
            tryVerify(() => Math.abs(preview.height - dialog.twoColumnPreviewHeight) < 1)
            compare(Math.round(preview.height), 148)
            const previewBottom = preview.mapToItem(Window.window.contentItem, 0, preview.height).y
            const footerTop = footer.mapToItem(Window.window.contentItem, 0, 0).y
            compare(Math.round(footerTop - previewBottom), 16)
            verify(preview.height <= editor.height)

            dialog.close()
            tryCompare(dialog, "visible", false)
            dialog.preferredWidth = Theme.dp(392)
            child(page, "profileAppearanceButton").clicked()
            tryCompare(dialog, "opened", true)
            tryVerify(() => preview.height > 0 && preview.height < dialog.cardHeight)
            tryVerify(() => Math.abs(preview.height - dialog.compactPreviewHeight) < 1)
        } finally {
            if (settings)
                settings.destroy()
            Theme.catalog = previousCatalog
            Theme.paletteMode = previousPalette
            languageSettings.language = previousLanguage
            window.width = oldWidth
            window.height = oldHeight
        }
    }

    function test_profileArtworkUsesCatalogFilesAndKeepsTheBuiltInFallback() {
        const previousCatalog = Theme.catalog
        const previousAppearance = Theme.appearance
        const previousPalette = Theme.paletteMode
        const catalog = application.appearance.catalog
        const tile = uiTestHarness.makeImage(48, 48, "transparent").toString()
        const atlas = uiTestHarness.makeImage(120, 40, "teal").toString()
        const avatar = Object.assign({}, catalog.avatarFrames[0], {asset: {url: tile}})
        const frame = Object.assign({}, catalog.profileFrames[0], {asset: {url: tile, slice: 4}})
        const effect = Object.assign({}, catalog.profileEffects[0], {asset: {url: atlas, frames: 3, fps: 8}})
        Theme.catalog = Object.assign({}, catalog, {avatarFrames: [avatar], profileFrames: [frame], profileEffects: [effect]})
        Theme.paletteMode = "dark"
        Theme.appearance = Object.assign({}, previousAppearance, {simpleAppearance: false, reducedMotion: false})
        const settings = profileAppearanceSettings()
        try {
            const dialog = openProfileAppearance(child(settings, "profileAppearanceSettingsPage"))
            const avatarPreview = child(dialog, "profileAppearanceAvatar")
            const cardPreview = child(dialog, "profileAppearancePreview")
            const ornament = child(cardPreview, "profileEffectAsset").parent

            profileAppearanceOption(dialog, avatar.id).clicked()
            tryCompare(avatarPreview, "frameAssetReady", true)
            compare(findChild(avatarPreview, "avatarDecoration"), null)
            child(dialog, "profileAppearanceTab-profileFrame").clicked()
            const frameTile = profileAppearanceOption(dialog, frame.id)
            const frameCard = child(frameTile, "profileAppearanceOptionCard")
            const frameOrnament = child(frameCard, "profileAppearanceOptionOrnament")
            tryVerify(() => frameTile.width > frameTile.height && frameCard.width > frameCard.height)
            verify(Math.abs(frameCard.width / frameCard.height - frameOrnament.width / frameOrnament.height) < 0.01)
            verify(frameOrnament.scale > 0 && frameOrnament.scale < 1)
            tryCompare(frameOrnament, "frameAssetReady", true)
            compare(frameOrnament.frameAssetScale, 1)
            frameTile.clicked()
            tryCompare(ornament, "frameAssetReady", true)
            compare(child(cardPreview, "profileFrameArtwork").visible, false)
            child(dialog, "profileAppearanceTab-profileEffect").clicked()
            const effectTile = profileAppearanceOption(dialog, effect.id)
            const effectOrnament = child(effectTile, "profileAppearanceOptionOrnament")
            tryVerify(() => effectTile.width > effectTile.height)
            compare(effectOrnament.effectHeight, ornament.effectHeight)
            verify(effectOrnament.effectHeight < effectOrnament.height)
            effectTile.clicked()
            tryCompare(ornament, "effectAssetReady", true)
            compare(child(cardPreview, "profileEffectArtwork").visible, false)
            tryVerify(() => ornament.effectFrame > 0)

            Theme.appearance = Object.assign({}, Theme.appearance, {reducedMotion: true})
            tryCompare(ornament, "effectFrame", 0)
            compare(ornament.effectAssetReady, true)
            compare(ornament.playing, false)

            const invalidAtlas = Object.assign({}, effect, {asset: {url: atlas, frames: 7, fps: 8}})
            Theme.catalog = Object.assign({}, Theme.catalog, {profileEffects: [invalidAtlas]})
            tryCompare(ornament, "effectAssetReady", false)
            tryCompare(child(cardPreview, "profileEffectArtwork"), "visible", true)
        } finally {
            Theme.appearance = previousAppearance
            Theme.paletteMode = previousPalette
            Theme.catalog = previousCatalog
            settings.destroy()
        }
    }

    function test_profileAppearancePreviewsSavesAndClearsAllChoices() {
        const previousCatalog = Theme.catalog
        const catalog = application.appearance.catalog
        const avatar = {id: "rose-cat", name: "Rose cat", color: "#f786a4", rings: 1,
            marker: false, shape: "cat-ears"}
        const serif = {id: "velvet-type", name: "Velvet type", style: "shadow",
            font: "serif", color: "#d8aeed", accent: "#a87bdd"}
        const effect = catalog.profileEffects[0]
        const frame = catalog.profileFrames[0]
        const style = catalog.displayNameStyles[0]
        Theme.catalog = Object.assign({}, catalog, {avatarFrames: [avatar],
            displayNameStyles: [style, serif]})
        profile.displayName = "Alice"
        const settings = profileAppearanceSettings()
        const page = child(settings, "profileAppearanceSettingsPage")
        try {
            const dialog = openProfileAppearance(page)
            const avatarPreview = child(dialog, "profileAppearanceAvatar")
            const cardPreview = child(dialog, "profileAppearancePreview")
            const effectPreview = child(cardPreview, "profileEffectArtwork")
            const framePreview = child(cardPreview, "profileFrameArtwork")
            const namePreview = child(dialog, "profileAppearanceName")
            const save = child(dialog, "profileAppearanceSave")
            verify(!save.enabled)

            profileAppearanceOption(dialog, avatar.id).clicked()
            tryCompare(avatarPreview, "decoration", avatar.id)
            tryCompare(child(avatarPreview, "avatarOrnament"), "visible", true)
            compare(avatarPreview.ornamentShape, avatar.shape)
            child(dialog, "profileAppearanceTab-profileEffect").clicked()
            const effectOption = profileAppearanceOption(dialog, effect.id)
            verify(!child(effectOption, "appearanceOptionName").visible)
            compare(effectOption.Accessible.name, Theme.catalogName(effect))
            effectOption.clicked()
            tryCompare(effectPreview, "visible", true)
            child(dialog, "profileAppearanceTab-profileFrame").clicked()
            profileAppearanceOption(dialog, frame.id).clicked()
            tryCompare(framePreview, "visible", true)
            child(dialog, "profileAppearanceTab-displayNameStyle").clicked()
            profileAppearanceOption(dialog, style.id).clicked()
            compare(namePreview.decoration.style, style.style)
            compare(namePreview.decoration.font, style.font)

            const font = child(dialog, "profileAppearanceNameFont")
            const serifIndex = dialog.fontIds.indexOf(serif.font)
            verify(serifIndex > 0)
            font.popup.open()
            tryCompare(font.popup, "opened", true)
            const serifOption = font.popup.contentItem.itemAtIndex(serifIndex)
            verify(!!serifOption)
            compare(serifOption.Accessible.name, Theme.displayNameFontLabel(serif.font))
            verify(serifOption.contentItem.text !== serifOption.Accessible.name)
            compare(serifOption.contentItem.font.family, Theme.displayNameFontFamily(serif.font))
            mouseClick(serifOption)
            tryCompare(font, "currentIndex", serifIndex)
            tryCompare(font.contentItem, "text", Theme.displayNameFontPreview(serif.font).text)
            const color = child(dialog, "profileAppearanceNameColor")
            color.text = "#d4f590"
            color.textEdited()
            compare(namePreview.decoration.style, style.style)
            compare(namePreview.decoration.font, serif.font)
            verify(Qt.colorEqual(namePreview.decoration.color, color.text))

            const selections = {avatarFrame: avatar.id, profileEffect: effect.id, profileFrame: frame.id,
                displayNameStyle: style.id, displayNameFont: serif.font, displayNameColor: "#D4F590"}
            for (const key of Object.keys(selections))
                compare(profile[key], "")
            verify(save.enabled)
            save.clicked()
            tryCompare(dialog, "visible", false)
            for (const key of Object.keys(selections))
                compare(profile[key], selections[key])

            compare(openProfileAppearance(page), dialog)
            for (const key of ["avatarFrame", "profileEffect", "profileFrame", "displayNameStyle"]) {
                child(dialog, "profileAppearanceTab-" + key).clicked()
                profileAppearanceOption(dialog, "").clicked()
            }
            font.activated(0)
            color.text = ""
            color.textEdited()
            tryCompare(avatarPreview, "decoration", "")
            tryCompare(effectPreview, "visible", false)
            tryCompare(framePreview, "visible", false)
            compare(namePreview.decoration, null)
            for (const key of Object.keys(selections))
                compare(profile[key], selections[key])
            verify(save.enabled)
            save.clicked()
            tryCompare(dialog, "visible", false)
            for (const key of Object.keys(selections))
                compare(profile[key], "")
        } finally {
            Theme.catalog = previousCatalog
            settings.destroy()
        }
    }

    function test_profileNameColorPickerPreviewStaysTransientUntilDialogApply() {
        const previousCatalog = Theme.catalog
        const catalog = application.appearance.catalog
        const style = {id: "preview-name-color", name: "Preview name", style: "shadow", font: "serif",
            color: "#d8aeed", accent: "#a87bdd"}
        Theme.catalog = Object.assign({}, catalog, {displayNameStyles: [style]})
        const settings = profileAppearanceSettings()
        const page = child(settings, "profileAppearanceSettingsPage")
        try {
            const dialog = openProfileAppearance(page)
            const namePreview = child(dialog, "profileAppearanceName")
            const savedColor = profile.displayNameColor
            child(dialog, "profileAppearanceTab-displayNameStyle").clicked()
            profileAppearanceOption(dialog, style.id).clicked()

            const color = child(dialog, "profileAppearanceNameColor")
            color.text = "#456789"
            color.textEdited()
            compare(dialog.draft.displayNameColor, "#456789")
            verify(Qt.colorEqual(namePreview.decoration.color, "#456789"))

            const palette = child(dialog, "colorPickerPalette")
            mouseClick(child(dialog, "colorPickerSwatchButton"))
            tryCompare(palette, "opened", true)
            mouseClick(child(palette.contentItem, "colorPickerCustomButton"))
            const custom = child(palette.contentItem, "colorPickerCustomPanel")
            tryCompare(custom, "visible", true)
            verify(waitForRendering(custom))
            const plane = child(custom, "colorSelectionPlane")
            mousePress(plane, plane.width * 0.2, plane.height * 0.2)
            mouseMove(plane, plane.width * 0.8, plane.height * 0.35, 30)
            const previewed = custom.selectedHex
            verify(previewed !== "#456789")
            tryVerify(() => Qt.colorEqual(namePreview.decoration.color, previewed))
            compare(color.text, "#456789", "The drag changes only the transient display name preview")
            compare(dialog.draft.displayNameColor, "#456789")
            compare(profile.displayNameColor, savedColor)
            mouseRelease(plane, plane.width * 0.8, plane.height * 0.35)
            const hue = child(custom, "colorSelectionHueSlider")
            mouseClick(hue, hue.width * 0.3, hue.height / 2)
            tryVerify(() => custom.selectedHex !== previewed && Qt.colorEqual(namePreview.decoration.color, custom.selectedHex))
            compare(dialog.draft.displayNameColor, "#456789")
            compare(profile.displayNameColor, savedColor)
            keyClick(Qt.Key_Escape)
            tryCompare(palette, "visible", false)
            tryVerify(() => Qt.colorEqual(namePreview.decoration.color, "#456789"))
            compare(dialog.draft.displayNameColor, "#456789")
            compare(profile.displayNameColor, savedColor)

            mouseClick(child(dialog, "colorPickerSwatchButton"))
            tryCompare(palette, "opened", true)
            mouseClick(child(palette.contentItem, "colorPickerCustomButton"))
            tryCompare(custom, "visible", true)
            verify(waitForRendering(custom))
            mouseClick(plane, plane.width * 0.25, plane.height * 0.7)
            const accepted = custom.selectedHex
            verify(accepted !== "#456789")
            mouseClick(child(custom, "colorSelectionApplyButton"))
            tryCompare(palette, "visible", false)
            compare(dialog.draft.displayNameColor, accepted)
            verify(Qt.colorEqual(namePreview.decoration.color, accepted))
            compare(profile.displayNameColor, savedColor, "Accepting the picker updates only the dialog draft")

            dialog.reject()
            tryCompare(dialog, "visible", false)
            compare(profile.displayNameColor, savedColor, "Only the main Apply action can save the profile color")
        } finally {
            Theme.catalog = previousCatalog
            settings.destroy()
        }
    }

    function test_profileBannerPreviewsSavesAndRespectsSimplifiedAppearance() {
        setupProfile()
        const previousAppearance = Theme.appearance
        const previousPalette = Theme.paletteMode
        Theme.paletteMode = "dark"
        Theme.appearance = Object.assign({}, previousAppearance, {simpleAppearance: false})
        const picture = uiTestHarness.makeImage(450, 150, "teal").toString()
        const settings = profileAppearanceSettings()
        const page = child(settings, "profileAppearanceSettingsPage")
        let popup = null
        try {
            const preview = child(page, "profileBannerPreview")
            const save = child(page, "profileBannerSave")
            const remove = child(page, "profileBannerRemove")
            compare(preview.source.toString(), "")

            page.draftBanner = picture
            tryCompare(preview, "status", Image.Ready)
            compare(profile.bannerUrl, "")
            verify(save.enabled)
            save.clicked()
            compare(page.draftBanner.toString(), "")
            compare(profile.bannerUrl, picture)
            tryCompare(preview, "status", Image.Ready)

            directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
                profileBannerUrl: profile.bannerUrl
            }) }
            popup = load("ServerMemberDialog", { directory: directory })
            popup.openFor(9)
            const banner = child(popup, "memberProfileBannerImage")
            tryCompare(banner, "status", Image.Ready)
            compare(popup.background.border.width, 1)
            Theme.paletteMode = "amoled"
            compare(popup.background.border.width, 0)
            Theme.paletteMode = "contrast"
            compare(popup.background.border.width, 0)
            Theme.paletteMode = "dark"
            Theme.appearance = Object.assign({}, previousAppearance, {simpleAppearance: true})
            tryCompare(banner, "status", Image.Null)
            tryCompare(preview, "status", Image.Null)
            compare(profile.bannerUrl, picture)
            Theme.appearance = Object.assign({}, previousAppearance, {simpleAppearance: false})
            tryCompare(preview, "status", Image.Ready)
            remove.clicked()
            compare(profile.bannerUrl, "")
            tryCompare(preview, "status", Image.Null)
        } finally {
            Theme.appearance = previousAppearance
            Theme.paletteMode = previousPalette
            if (popup !== null)
                popup.destroy()
            settings.destroy()
        }
    }

    function test_profileNamesCanBeSelectedAndCopiedAsPlainText() {
        setupProfile()
        const fullName = "<b>Bob</b> " + "Long display name ".repeat(5)
        const username = "bob_" + "long_username_".repeat(12)
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            displayName: fullName, username: username
        }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        const clipboard = Qt.createQmlObject("import QtQuick; TextEdit { visible: false }", testCase.Window.contentItem)
        clipboard.paste()
        const previous = clipboard.text
        try {
            popup.openFor(9)
            tryCompare(popup, "opened", true)
            tryCompare(popup, "sizingFrames", 0)
            const name = child(popup, "memberProfileName")
            const handle = child(popup, "memberProfileUsername")
            compare(name.textFormat, Text.PlainText)
            compare(handle.textFormat, Text.PlainText)
            compare(name.readOnly, true)
            compare(name.wrapMode, Text.Wrap)
            verify(handle.implicitWidth > handle.width)
            const size = Qt.size(name.width, name.height)
            mousePress(name, 2, name.font.pixelSize / 2)
            mouseMove(name, Math.min(100, name.width - 2), name.font.pixelSize / 2, 30)
            mouseRelease(name, Math.min(100, name.width - 2), name.font.pixelSize / 2)
            verify(name.selectedText.length > 0)
            keyClick(Qt.Key_A, Qt.ControlModifier)
            compare(name.selectedText, fullName)
            keyClick(Qt.Key_C, Qt.ControlModifier)
            clipboard.text = ""
            clipboard.paste()
            compare(clipboard.text, fullName)
            compare(Qt.size(name.width, name.height), size)

            mousePress(handle, 2, handle.height / 2)
            mouseMove(handle, Math.min(80, handle.width - 2), handle.height / 2, 30)
            mouseRelease(handle, Math.min(80, handle.width - 2), handle.height / 2)
            verify(handle.selectedText.length > 0)
            keyClick(Qt.Key_A, Qt.ControlModifier)
            compare(handle.selectedText, username)
            keyClick(Qt.Key_C, Qt.ControlModifier)
            clipboard.text = ""
            clipboard.paste()
            compare(clipboard.text, username, "copy includes the complete elided username")

            popup.close()
            tryCompare(popup, "visible", false)
            compare(name.selectedText, "")
            compare(handle.selectedText, "")
        } finally {
            clipboard.text = previous
            clipboard.selectAll()
            clipboard.copy()
            clipboard.destroy()
            popup.destroy()
        }
    }

    function test_nicknameSingleTapsToggleTheOpenProfile() {
        setupProfile()
        directory.servers = [{ id: 1, name: "Team" }]
        directory.members = [{
            id: 9, displayName: "Bob", username: "bob", avatarUrl: "", isYou: false,
            status: "online", inVoice: false, channelName: "", section: "Online",
            serverTag: "", serverTagIcon: "shield", serverTagColor: "", serverTagServerName: ""
        }]
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 }, testCase.Window.contentItem)
        try {
            const list = child(screen, "serverMembersList")
            tryVerify(() => list.itemAtIndex(0) !== null)
            const nickname = child(list.itemAtIndex(0), "serverMemberName")
            mouseClick(nickname, 12, nickname.height / 2)
            const popup = child(screen, "serverMemberDialog")
            tryCompare(popup, "opened", true)
            compare(popup.userId, 9)
            mouseClick(nickname, 12, nickname.height / 2)
            tryCompare(popup, "visible", false)
            mouseClick(nickname, 12, nickname.height / 2)
            tryCompare(popup, "opened", true)
            compare(popup.userId, 9)
        } finally {
            screen.destroy()
        }
    }

    function setupProfile() {
        directory.selectedServerId = 1
        directory.selectedServerOwnerId = 1
        directory.canManageSelectedRoles = true
        directory.memberProfiles = {
            "9": { id: 9, displayName: "<b>Bob</b>", username: "bob", avatarUrl: "", status: "online",
                isOwner: false, isYou: false, rolesSupported: true, roleColor: "#7db7ff",
                inVoice: true, channelId: 10, channelName: "<i>Lounge</i>",
                activity: { voiceChannelId: 10, streaming: true, watching: false },
                roles: [{ id: 2, name: "Builders", color: "#7db7ff" }, { id: 3, name: "Managers", color: "" }],
                assignableRoles: [
                    { id: 2, name: "Builders", color: "#7db7ff", assigned: true, canAssign: true },
                    { id: 3, name: "Managers", color: "", assigned: true, canAssign: false },
                    { id: 4, name: "Players", color: "#faa61a", assigned: false, canAssign: true },
                    { id: 5, name: "Administrators", color: "", assigned: false, canAssign: false }
                ] }
        }
    }

    function makeRoleList(firstId, count) {
        const roles = []
        for (let at = 0; at < count; ++at)
            roles.push({ id: firstId + at, name: "Role " + (firstId + at), color: "" })
        return roles
    }

    function visibleRoleCount(popup, roles) {
        let count = 0
        for (const role of roles) {
            const chip = child(popup, "memberRoleChip_" + role.id)
            if (chip.visible)
                ++count
        }
        return count
    }

    function visibleRoleRows(popup, roles) {
        const flow = child(popup, "memberRoleChips")
        const rows = []
        for (const role of roles) {
            const chip = child(popup, "memberRoleChip_" + role.id)
            if (!chip.visible)
                continue
            const y = chip.mapToItem(flow, 0, 0).y
            if (!rows.some(rowY => Math.abs(rowY - y) < 1))
                rows.push(y)
        }
        return rows.length
    }

    function setupStreamingProfiles(inCall) {
        setupProfile()
        directory.memberProfiles = Object.assign({}, directory.memberProfiles, {
            "9": Object.assign({}, directory.memberProfiles["9"], { peerKey: "room-peer-9" }),
            "10": { id: 10, displayName: "Carol", username: "carol", avatarUrl: "", status: "online",
                isYou: false, rolesSupported: true, inVoice: true, channelId: 10, channelName: "Lounge",
                peerKey: "room-peer-10", roles: [], assignableRoles: [],
                activity: { voiceChannelId: 10, streaming: true, watching: false } },
            "11": { id: 11, displayName: "Dave", username: "dave", avatarUrl: "", status: "online",
                isYou: false, rolesSupported: true, inVoice: false, channelId: -1, channelName: "",
                roles: [], assignableRoles: [], activity: { voiceChannelId: 0, streaming: false, watching: false } }
        })
        const started = session.startCall(1, inCall ? 10 : 11)
        started.state = App.Call.Connected
        started.setRow({ key: "me", label: "Alice", isYou: true })
        if (inCall) {
            started.setRow({ key: "u:9", label: "Bob", streaming: true })
            started.setRow({ key: "u:10", label: "Carol", streaming: true })
        } else {
            started.setRow({ key: "p2", label: "Jane", streaming: true, watching: true })
        }
        return started
    }

    function test_profilesDoNotSubscribeToStreamPreviews_data() {
        return [{ tag: "joined", inCall: true }, { tag: "other-room", inCall: false }]
    }

    function test_profilesDoNotSubscribeToStreamPreviews(data) {
        const started = setupStreamingProfiles(data.inCall)
        const popup = load("ServerMemberDialog", { directory: directory })
        let joinedChannel = -1
        popup.joinRequested.connect(channelId => joinedChannel = channelId)
        try {
            for (const userId of [9, 10, 11, 9]) {
                popup.openFor(userId)
                tryCompare(popup, "opened", true)
                tryCompare(popup, "sizingFrames", 0)
                compare(popup.userId, userId)
                compare(visualChild(popup, "memberProfileStreamPreviewLoader"), null)
                compare(visualChild(popup, "memberProfileStreamPreview"), null)
                compare(child(popup, "memberProfileStreamingRow").visible, userId !== 11)
                compare(started.streamPreviewCount(), 0)
                compare(session.roomStreamPreviewCount(), 0)
                for (const key of ["u:9", "u:10", "room-peer-9", "room-peer-10"])
                    compare(videoSinks.sinkCount("preview:" + key), 0)
            }
            const joinButton = child(popup, "joinMemberVoiceButton")
            verify(joinButton.visible)
            mouseClick(joinButton)
            tryCompare(popup, "visible", false)
            compare(joinedChannel, 10)
            popup.openFor(9)
            tryCompare(popup, "opened", true)
            compare(started.streamPreviewCount(), 0)
            compare(session.roomStreamPreviewCount(), 0)
        } finally {
            popup.destroy()
        }
    }

    function test_roleChipsWaitForConfirmedDocumentAndDoNotJumpOnFailure() {
        setupProfile()
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(child(popup, "memberProfileName").textFormat, Text.PlainText)
        compare(child(popup, "memberProfileVoiceChannel").textFormat, Text.PlainText)
        compare(child(popup, "memberRoleChip_2").visible, true)
        compare(child(popup, "removeMemberRole_2").visible, true)
        compare(child(popup, "removeMemberRole_3").visible, false)
        const before = { x: popup.x, y: popup.y, width: popup.width, height: popup.height }
        child(popup, "removeMemberRole_2").clicked()
        compare(directory.lastRoleCall.action, "assign")
        compare(directory.lastRoleCall.assigned, false)
        compare(child(popup, "memberRoleChip_2").visible, true)
        directory.roleSaving = true
        compare(child(popup, "removeMemberRole_2").enabled, false)
        compare(child(popup, "addMemberRoleButton").enabled, false)
        directory.roleError = "Failed to change server roles."
        directory.roleSaving = false
        compare(child(popup, "memberRoleChip_2").visible, true)
        compare(popup.x, before.x)
        compare(popup.y, before.y)
        compare(popup.width, before.width)
        compare(popup.height, before.height)
        const profile = Object.assign({}, directory.memberProfiles["9"], {
            roles: [{ id: 3, name: "Managers", color: "" }]
        })
        directory.memberProfiles = { "9": profile }
        tryVerify(() => visualChild(popup, "memberRoleChip_2") === null)
        compare(child(popup, "memberRoleChip_3").visible, true)
        compare(popup.height, before.height)
        popup.destroy()
    }

    function test_addRolePickerShowsUnassignedRolesAndSearches() {
        setupProfile()
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        child(popup, "addMemberRoleButton").clicked()
        const picker = child(popup, "memberRolePicker")
        tryCompare(picker, "opened", true)
        const list = child(picker, "memberRolePickerList")
        compare(list.count, 1)
        verify(visualChild(picker, "assignMemberRole_5") === null)
        verify(visualChild(picker, "memberRoleAssignmentReason_5") === null)
        child(picker, "memberRoleSearchField").text = "admin"
        tryCompare(list, "count", 0)
        verify(visualChild(picker, "assignMemberRole_5") === null)
        child(picker, "memberRoleSearchField").text = "PLAY"
        tryCompare(list, "count", 1)
        tryVerify(() => visualChild(picker, "assignMemberRole_4") !== null)
        compare(child(picker, "assignMemberRole_4").contentItem.textFormat, Text.PlainText)
        child(picker, "assignMemberRole_4").clicked()
        compare(directory.lastRoleCall.userId, 9)
        compare(directory.lastRoleCall.roleId, 4)
        compare(directory.lastRoleCall.assigned, true)
        tryCompare(picker, "opened", false)
        compare(visualChild(popup, "memberRoleChip_4"), null)
        directory.canManageSelectedRoles = false
        compare(child(popup, "removeMemberRole_2").visible, false)
        compare(child(popup, "addMemberRoleButton").visible, false)
        compare(child(popup, "memberRoleChip_2").visible, true)
        popup.destroy()
    }

    function test_unknownStatusKeepsLegacyVoiceAndInvisibleHidesActivity() {
        setupProfile()
        directory.selectedServerOwnerId = 0
        directory.canManageSelectedRoles = false
        directory.memberProfiles = { "9": {
            id: 9, displayName: "Bob", username: "bob", avatarUrl: "", status: "unknown",
            isOwner: false, rolesSupported: false, inVoice: true, channelId: 10, channelName: "Lounge",
            activity: { voiceChannelId: 10, streaming: false, watching: false }, roles: [], assignableRoles: []
        } }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(child(popup, "memberProfileStatus").text, "Status unavailable")
        compare(child(popup, "avatarStatusIndicator").visible, false)
        compare(child(popup, "memberProfileRoles").visible, false)
        compare(child(popup, "memberProfileVoiceCard").visible, true)
        let joined = -1
        popup.joinRequested.connect(channelId => joined = channelId)
        child(popup, "joinMemberVoiceButton").clicked()
        compare(joined, 10)
        tryCompare(popup, "opened", false)
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            status: "invisible", activity: { voiceChannelId: 10, streaming: true, watching: true }
        }) }
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(child(popup, "memberProfileVoiceCard").visible, false)
        compare(child(popup, "joinMemberVoiceButton").visible, false)
        popup.destroy()
    }

    function test_doNotDisturbStatusUsesRedMinusAvatarBadge() {
        setupProfile()
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], { status: "dnd" }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(child(popup, "memberProfileStatus").text, "Do not disturb")
        const badge = child(popup, "avatarStatusIndicator")
        verify(Qt.colorEqual(badge.color, Theme.red))
        const mark = child(badge, "avatarStatusMark")
        verify(mark.width > mark.height, "DND badge uses a horizontal mark")
        popup.destroy()
    }

    function test_ownVoiceProfileAppearsImmediatelyWithoutAJoinButton() {
        setupProfile()
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], { isYou: true }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        compare(popup.opacity, 1)
        tryCompare(popup, "sizingFrames", 0)
        compare(child(popup, "memberProfileVoiceCard").visible, true)
        compare(child(popup, "joinMemberVoiceButton").visible, false)
        popup.destroy()
    }

    function test_lateVoicePresenceGrowsTheOpenProfile() {
        setupProfile()
        directory.canManageSelectedRoles = false
        const inactive = { id: 9, displayName: "Bob", username: "bob", status: "online", isYou: true,
            rolesSupported: false, inVoice: false, channelId: -1, channelName: "",
            activity: { voiceChannelId: 0, streaming: false, watching: false }, roles: [], assignableRoles: [] }
        directory.memberProfiles = { "9": inactive }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        const compactHeight = popup.height
        directory.memberProfiles = { "9": Object.assign({}, inactive, {
            inVoice: true, channelId: 10, channelName: "Lounge",
            activity: { voiceChannelId: 10, streaming: false, watching: false }
        }) }
        tryCompare(child(popup, "memberProfileVoiceCard"), "visible", true)
        compare(popup.opacity, 1)
        tryVerify(() => popup.height >= compactHeight + Theme.headerHeight)
        const viewport = child(popup, "memberProfileScroll").contentItem
        tryVerify(() => viewport.contentHeight <= viewport.height + 1)
        popup.destroy()
    }

    function test_rolePickerShowsHostileMarkupAsLiteralText() {
        setupProfile()
        const hostileName = '<img src="https://example.invalid/avatar"> Players'
        const entry = Object.assign({}, directory.memberProfiles["9"], {
            assignableRoles: [{ id: 4, name: hostileName, color: "", assigned: false, canAssign: true }]
        })
        directory.memberProfiles = { "9": entry }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        child(popup, "addMemberRoleButton").clicked()
        const picker = child(popup, "memberRolePicker")
        tryCompare(picker, "opened", true)
        tryVerify(() => visualChild(picker, "assignMemberRole_4") !== null)
        const label = child(picker, "assignMemberRole_4").contentItem
        compare(label.text, hostileName)
        compare(label.textFormat, Text.PlainText)
        popup.destroy()
    }

    function test_theProfileAvatarOpensLarge() {
        setupProfile()
        const picture = uiTestHarness.makeImage(256, 256, "teal").toString()
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            avatarUrl: twoFrameAvatar(picture)
        }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        const view = child(popup, "memberAvatarView")
        const avatar = child(popup, "memberProfileAvatar")
        verifyAvatarFrames(avatar)
        mouseClick(avatar)
        tryCompare(view, "opened", true)
        compare(view.shown.source, avatar.avatarUrl)
        compare(view.shown.preview, avatar.posterSource.toString())
        compare(child(view, "lightboxPreview").sourceSize, Qt.size(avatar.sourcePixelSize, avatar.sourcePixelSize))
        const enlarged = child(view, "lightboxAvatar")
        verifyAvatarFrames(enlarged)
        compare(avatar.animating, false)
        compare(view.shown.name, "<b>Bob</b>")
        compare(child(view, "lightboxName").textFormat, Text.PlainText)
        compare(child(view, "lightboxSaveButton").visible, false)
        mouseClick(child(view, "lightboxFrame"))
        wait(50)
        compare(view.opened, true)
        compare(popup.opened, true)
        keyClick(Qt.Key_Escape)
        tryCompare(view, "visible", false)
        compare(view.attachment, null)
        compare(popup.opened, true)
        tryCompare(avatar, "animating", true)
        popup.destroy()
    }

    function test_profileShowsThePoster_data() {
        return [{tag: "static", reducedMotion: false}, {tag: "reduced-motion", reducedMotion: true}]
    }

    function test_profileShowsThePoster(data) {
        setupProfile()
        const appearance = Theme.appearance
        const picture = uiTestHarness.makeImage(256, 256, "teal").toString()
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            avatarUrl: data.reducedMotion ? picture + "#reel=4,30," + picture : picture
        }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        try {
            Theme.appearance = Object.assign({}, appearance, {reducedMotion: data.reducedMotion})
            popup.openFor(9)
            const avatar = child(popup, "memberProfileAvatar")
            tryCompare(popup, "opened", true)
            tryCompare(avatar, "imageReady", true)
            compare(avatar.reelWanted, false)
            mouseClick(avatar)
            const view = child(popup, "memberAvatarView")
            tryCompare(view, "opened", true)
            const enlarged = child(view, "lightboxAvatar")
            tryCompare(enlarged, "imageReady", true)
            compare(enlarged.reelWanted, false)
            compare(enlarged.showingReel, false)
        } finally {
            popup.destroy()
            Theme.appearance = appearance
        }
    }

    function test_profileUsesACommonInsetAndCentredRoleChipContents() {
        setupProfile()
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        const content = popup.contentItem
        const avatarFrame = child(popup, "memberProfileAvatarFrame")
        const avatar = child(popup, "memberProfileAvatar")
        const statusIndicator = child(avatar, "avatarStatusIndicator")
        const name = child(popup, "memberProfileName")
        const username = child(popup, "memberProfileUsername")
        const status = child(popup, "memberProfileStatus")
        const activity = child(popup, "memberProfileVoiceCard")
        const roles = child(popup, "memberRoleChips")
        compare(avatarFrame.mapToItem(content, 0, 0).x, Theme.space16)
        compare(statusIndicator.width, Theme.space16)
        compare(statusIndicator.height, Theme.space16)
        compare(avatar.statusIndicatorInset, Theme.space4)
        const indicatorCentre = statusIndicator.mapToItem(avatar, statusIndicator.width / 2, statusIndicator.height / 2)
        const distance = Math.hypot(indicatorCentre.x - avatar.width / 2, indicatorCentre.y - avatar.height / 2)
        verify(Math.abs(distance - avatar.width / 2) <= 1)
        compare(name.mapToItem(content, 0, 0).x, Theme.space16)
        compare(username.mapToItem(content, 0, 0).x, Theme.space16)
        compare(status.mapToItem(content, 0, 0).x, Theme.space16)
        compare(activity.mapToItem(content, 0, 0).x, Theme.space16)
        compare(roles.mapToItem(content, 0, 0).x, Theme.space16)
        const chip = child(popup, "memberRoleChip_2")
        const dot = child(popup, "memberRoleDot_2")
        const label = child(popup, "memberRoleLabel_2")
        const remove = child(popup, "removeMemberRole_2")
        const plus = child(popup, "addMemberRoleButton")
        verify(Math.abs(dot.mapToItem(chip, 0, dot.height / 2).y - chip.height / 2) <= 0.5)
        verify(Math.abs(label.mapToItem(chip, 0, label.height / 2).y - chip.height / 2) <= 0.5)
        verify(Math.abs(remove.mapToItem(chip, 0, remove.height / 2).y - chip.height / 2) <= 0.5)
        compare(plus.height, chip.height)
        child(popup, "addMemberRoleButton").clicked()
        const picker = child(popup, "memberRolePicker")
        tryCompare(picker, "opened", true)
        compare(picker.x, Theme.space16)
        compare(picker.x + picker.width, popup.availableWidth - Theme.space16)
        popup.destroy()
    }

    function test_voiceActivityRowsShareIconAndTextInsetsAndCentres() {
        setupProfile()
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            activity: { voiceChannelId: 10, streaming: true, watching: true }
        }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        const card = child(popup, "memberProfileVoiceCard")
        const content = child(popup, "memberProfileVoiceContent")
        const heading = child(popup, "memberProfileVoiceHeading")
        const button = child(popup, "joinMemberVoiceButton")
        compare(content.mapToItem(card, 0, 0).x, Theme.space12)
        compare(heading.mapToItem(content, 0, 0).x, 0)
        compare(button.mapToItem(content, 0, 0).x, 0)
        compare(button.mapToItem(content, button.width, 0).x, content.width)
        const rows = [child(popup, "memberProfileVoiceRow"), child(popup, "memberProfileStreamingRow"),
                      child(popup, "memberProfileWatchingRow")]
        const labels = [child(popup, "memberProfileVoiceChannel"), child(popup, "memberProfileStreamingLabel"),
                        child(popup, "memberProfileWatchingLabel")]
        for (let at = 0; at < rows.length; ++at) {
            compare(rows[at].mapToItem(content, 0, 0).x, 0)
            compare(rows[at].width, content.width)
            compare(labels[at].mapToItem(rows[at], 0, 0).x, Theme.fontTitle + Theme.space8)
            verify(Math.abs(labels[at].mapToItem(rows[at], 0, labels[at].height / 2).y - rows[at].height / 2) <= 0.5)
        }
        popup.destroy()
    }

    function test_roleChipLabelsFitShortNamesAndBoundLongNames_data() {
        return [{ tag: "normal-font", fontScale: 1 }, { tag: "larger-font", fontScale: 1.5 }]
    }

    function test_roleChipLabelsFitShortNamesAndBoundLongNames(data) {
        setupProfile()
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            roles: [{ id: 2, name: "sosal", color: "#7db7ff" },
                    { id: 3, name: "sosal", color: "" },
                    { id: 6, name: "A very long server role name ".repeat(3), color: "" }],
            assignableRoles: [{ id: 2, name: "sosal", assigned: true, canAssign: true },
                              { id: 3, name: "sosal", assigned: true, canAssign: false },
                              { id: 6, name: "A very long server role name ".repeat(3), assigned: true, canAssign: true }]
        }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        const shortLabel = child(popup, "memberRoleLabel_2")
        const readonlyLabel = child(popup, "memberRoleLabel_3")
        const longLabel = child(popup, "memberRoleLabel_6")
        const longChip = child(popup, "memberRoleChip_6")
        const expandRoles = child(popup, "expandMemberRolesButton")
        if (expandRoles.visible)
            expandRoles.clicked()
        tryCompare(longChip, "visible", true)
        for (const label of [shortLabel, readonlyLabel, longLabel])
            label.font.pixelSize = Math.round(Theme.fontBody * data.fontScale)
        tryCompare(shortLabel, "truncated", false)
        tryCompare(readonlyLabel, "truncated", false)
        tryCompare(longLabel, "truncated", true)
        verify(shortLabel.width >= shortLabel.implicitWidth)
        verify(readonlyLabel.width >= readonlyLabel.implicitWidth)
        const flow = child(popup, "memberRoleChips")
        verify(longChip.width <= flow.width)
        verify(longChip.x + longChip.width <= flow.width)
        const remove = child(popup, "removeMemberRole_6")
        const dot = child(popup, "memberRoleDot_6")
        verify(remove.mapToItem(longChip, remove.width, 0).x <= longChip.width)
        verify(dot.mapToItem(longChip, 0, 0).x >= 0)
        popup.destroy()
    }

    function test_inactiveOwnProfileIsCompactAndAnotherMemberRemeasuresHeight() {
        setupProfile()
        directory.memberProfiles = Object.assign({}, directory.memberProfiles, { "10": {
            id: 10, displayName: "Alice", username: "alice", avatarUrl: "", status: "online", isYou: true,
            isOwner: false, rolesSupported: true, inVoice: false, channelId: -1, channelName: "",
            activity: { voiceChannelId: 0, streaming: false, watching: false },
            roles: [{ id: 2, name: "sosal", color: "" }],
            assignableRoles: [{ id: 2, name: "sosal", assigned: true, canAssign: false }]
        } })
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(10)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(popup.width, 308)
        compare(child(popup, "memberProfileVoiceCard").visible, false)
        const compactHeight = popup.height
        verify(compactHeight < 500)
        directory.roleError = "Failed to change server roles."
        directory.roleSaving = true
        directory.roleSaving = false
        compare(popup.height, compactHeight)
        directory.roleError = ""
        popup.openFor(9)
        tryCompare(popup, "sizingFrames", 0)
        tryVerify(() => popup.height >= compactHeight + Theme.headerHeight)
        compare(child(popup, "memberProfileVoiceCard").visible, true)
        compare(child(popup, "memberProfileName").text, "<b>Bob</b>")
        popup.openFor(10)
        tryCompare(popup, "sizingFrames", 0)
        tryCompare(popup, "height", compactHeight)
        compare(child(popup, "memberProfileVoiceCard").visible, false)
        popup.destroy()
    }

    function test_openingAnotherMemberResetsScrollWithoutResettingRoleRefresh() {
        setupProfile()
        const longRoles = makeRoleList(10, 55)
        directory.memberProfiles = {
            "9": Object.assign({}, directory.memberProfiles["9"], { roles: longRoles, assignableRoles: [] }),
            "10": { id: 10, displayName: "Carol", username: "carol", avatarUrl: "", status: "online",
                rolesSupported: true, roles: longRoles, assignableRoles: [],
                activity: { voiceChannelId: 0, streaming: false, watching: false } }
        }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        const scroll = child(popup, "memberProfileScroll")
        const viewport = scroll.contentItem
        const expandRoles = child(popup, "expandMemberRolesButton")
        verify(expandRoles.visible)
        compare(visibleRoleRows(popup, longRoles), 2)
        expandRoles.clicked()
        tryVerify(() => visibleRoleCount(popup, longRoles) === longRoles.length)
        tryVerify(() => viewport.contentHeight > viewport.height)
        compare(popup.width, 308)
        verify(scroll.rightPadding > 0)
        verify(scroll.contentWidth <= scroll.availableWidth + 1)
        verify(viewport.contentWidth <= viewport.width + 1)
        verify(child(popup, "memberProfileContent").width <= scroll.availableWidth + 1)
        viewport.contentY = 100
        tryCompare(viewport, "contentY", 100)
        directory.roleSaving = true
        directory.roleSaving = false
        compare(viewport.contentY, 100)
        popup.close()
        tryCompare(popup, "opened", false)
        popup.openFor(10)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(viewport.contentY, 0)
        verify(child(popup, "expandMemberRolesButton").visible)
        compare(child(popup, "collapseMemberRolesButton").visible, false)
        compare(visibleRoleRows(popup, longRoles), 2)
        child(popup, "expandMemberRolesButton").clicked()
        tryVerify(() => visibleRoleCount(popup, longRoles) === longRoles.length)
        tryVerify(() => viewport.contentHeight > viewport.height)
        viewport.contentY = 100
        tryCompare(viewport, "contentY", 100)
        child(popup, "collapseMemberRolesButton").clicked()
        tryCompare(viewport, "contentY", 0)
        verify(child(popup, "expandMemberRolesButton").visible)
        compare(visibleRoleRows(popup, longRoles), 2)
        compare(child(popup, "memberProfileName").text, "Carol")
        popup.destroy()
    }

    function test_roleOverflowShowsAccurateCountAndExpandsToAllRoles() {
        setupProfile()
        const roles = makeRoleList(20, 24)
        const assignableRoles = roles.map(role => Object.assign({}, role, { assigned: true, canAssign: true }))
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            roles: roles, assignableRoles: assignableRoles
        }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        tryVerify(() => child(popup, "expandMemberRolesButton").visible)
        const visibleCount = visibleRoleCount(popup, roles)
        const expand = child(popup, "expandMemberRolesButton")
        compare(expand.text, "+" + (roles.length - visibleCount))
        compare(visibleCount + Number(expand.text.slice(1)), roles.length)
        compare(visibleRoleRows(popup, roles), 2)
        for (let at = 0; at < visibleCount; ++at)
            compare(child(popup, "memberRoleChip_" + roles[at].id).visible, true)
        for (let at = visibleCount; at < roles.length; ++at)
            compare(child(popup, "memberRoleChip_" + roles[at].id).visible, false)

        expand.clicked()
        tryVerify(() => visibleRoleCount(popup, roles) === roles.length)
        compare(child(popup, "collapseMemberRolesButton").visible, true)
        tryVerify(() => visibleRoleRows(popup, roles) > 2)
        popup.destroy()
    }

    function test_roleDelegatesKeepIdentityAndExpandedStateAcrossProfileRefresh() {
        setupProfile()
        const roles = makeRoleList(20, 14)
        const assignableRoles = roles.map(role => Object.assign({}, role, { assigned: true, canAssign: true }))
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            roles: roles, assignableRoles: assignableRoles
        }) }
        const popup = load("ServerMemberDialog", { directory: directory })
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        child(popup, "expandMemberRolesButton").clicked()
        tryVerify(() => visibleRoleCount(popup, roles) === roles.length)
        const stableChip = child(popup, "memberRoleChip_20")
        const stableDot = child(popup, "memberRoleDot_20")
        const removedChip = child(popup, "memberRoleChip_21")

        const updatedRoles = roles.filter(role => role.id !== 21).map(role => role.id === 20
            ? { id: 20, name: "Renamed role", color: "#12ab34" } : role)
        updatedRoles.push({ id: 40, name: "New role", color: "#abcdef" })
        const updatedAssignableRoles = updatedRoles.map(role => Object.assign({}, role, { assigned: true, canAssign: true }))
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], {
            roles: updatedRoles, assignableRoles: updatedAssignableRoles
        }) }
        directory.rolesChanged()

        compare(child(popup, "memberRoleChip_20"), stableChip)
        compare(child(popup, "memberRoleDot_20"), stableDot)
        compare(child(popup, "memberRoleLabel_20").text, "Renamed role")
        compare(stableDot.color, Qt.color("#12ab34"))
        tryVerify(() => visualChild(popup, "memberRoleChip_21") === null)
        verify(removedChip !== visualChild(popup, "memberRoleChip_21"))
        compare(child(popup, "memberRoleChip_40").visible, true)
        compare(child(popup, "collapseMemberRolesButton").visible, true)
        compare(child(popup, "expandMemberRolesButton").visible, false)
        compare(visibleRoleCount(popup, updatedRoles), updatedRoles.length)
        popup.destroy()
    }

    function test_memberListAndVoiceChannelClicksToggleProfile() {
        setupProfile()
        directory.memberProfiles = Object.assign({}, directory.memberProfiles, {
            "10": Object.assign({}, directory.memberProfiles["9"], { id: 10, displayName: "Carol", username: "carol" })
        })
        directory.servers = [{ id: 1, name: "Team" }]
        directory.voiceChannels = [{ id: 10, name: "Lounge" }]
        directory.members = [
            { id: 9, displayName: "Bob", username: "bob", avatarUrl: "", isYou: false,
              status: "online", inVoice: true, channelId: 10, channelName: "Lounge", section: "Online",
              serverTag: "", serverTagIcon: "shield", serverTagColor: "", serverTagServerName: "" },
            { id: 10, displayName: "Carol", username: "carol", avatarUrl: "", isYou: false,
              status: "online", inVoice: true, channelId: 10, channelName: "Lounge", section: "Online",
              serverTag: "", serverTagIcon: "shield", serverTagColor: "", serverTagServerName: "" }
        ]
        session.setRooms({ "10": { members: [{ id: "u:9", label: "Bob", avatarUrl: "" }] } })
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 }, testCase.Window.contentItem)
        const memberList = child(screen, "serverMembersList")
        tryVerify(() => memberList.itemAtIndex(1) !== null)
        const member = memberList.itemAtIndex(0)
        mouseClick(child(member, "serverMemberBackground"))
        const popup = child(screen, "serverMemberDialog")
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(popup.userId, 9)
        verify(popup.anchorItem !== null)
        mouseClick(child(popup, "addMemberRoleButton"))
        const picker = child(popup, "memberRolePicker")
        tryCompare(picker, "opened", true)
        mouseClick(child(picker, "memberRoleSearchField"))
        for (const key of [Qt.Key_P, Qt.Key_L, Qt.Key_A, Qt.Key_Y])
            keyClick(key)
        compare(child(picker, "memberRolePickerList").count, 1)
        verify(popup.visible)
        mouseClick(child(member, "serverMemberBackground"))
        tryCompare(popup, "visible", false)
        tryCompare(picker, "visible", false)
        mouseClick(child(member, "serverMemberBackground"))
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(popup.userId, 9)
        const voiceMember = child(screen, "memberRow")
        mouseClick(voiceMember)
        tryCompare(popup, "visible", false)
        mouseClick(voiceMember)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        mouseClick(child(member, "serverMemberBackground"))
        tryCompare(popup, "visible", false)
        mouseClick(child(member, "serverMemberBackground"))
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        const otherMember = child(memberList.itemAtIndex(1), "serverMemberBackground")
        mouseClick(otherMember)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(popup.userId, 10)
        compare(child(popup, "memberProfileName").text, "Carol")
        mouseClick(otherMember)
        tryCompare(popup, "visible", false)
        mouseClick(otherMember)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        mouseClick(screen, screen.width / 2, screen.height - Theme.space16)
        tryCompare(popup, "opened", false)
        compare(voiceMember.inCall, false)
        mouseClick(voiceMember)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(popup.userId, 9)
        compare(popup.anchorItem, voiceMember)
        const position = popup.parent.mapToItem(screen, popup.x, popup.y)
        verify(position.x >= Theme.space16)
        verify(position.x + popup.width <= screen.width)
        mouseClick(voiceMember)
        tryCompare(popup, "visible", false)
        mouseClick(voiceMember)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        compare(popup.userId, 9)
        mouseClick(screen, screen.width / 2, screen.height - Theme.space16)
        tryCompare(popup, "visible", false)
        mouseClick(voiceMember)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        keyClick(Qt.Key_Escape)
        tryCompare(popup, "visible", false)
        mouseClick(voiceMember)
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        mousePress(voiceMember, 40, voiceMember.height / 2)
        mouseMove(voiceMember, 80, voiceMember.height / 2, 20)
        mouseRelease(voiceMember, 80, voiceMember.height / 2)
        tryCompare(popup, "visible", false)
        mouseClick(voiceMember)
        tryCompare(popup, "opened", true)
        directory.selectedServerId = 2
        tryCompare(popup, "opened", false)
        screen.destroy()
    }

    function test_messageClosesMemberProfileBeforeLeavingServer() {
        setupProfile()
        directory.servers = [{ id: 1, name: "Team" }]
        directory.members = [Object.assign({}, directory.memberProfiles["9"], {
            section: "Online", serverTag: "", serverTagIcon: "shield", serverTagColor: "", serverTagServerName: ""
        })]
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 }, testCase.Window.contentItem)
        const list = child(screen, "serverMembersList")
        tryVerify(() => list.itemAtIndex(0) !== null)
        mouseClick(child(list.itemAtIndex(0), "serverMemberBackground"))
        const popup = child(screen, "serverMemberDialog")
        tryCompare(popup, "opened", true)
        tryCompare(popup, "sizingFrames", 0)
        verify(popup.anchorItem !== null)

        let visibleOnRequest = null
        popup.messageRequested.connect(() => {
            visibleOnRequest = popup.visible
            // Mirror Session.openDirect dropping the server and its member list.
            directory.selectServer(-1)
        })
        mouseClick(child(popup, "messageMemberButton"))
        tryCompare(session, "openDirectCalls", 1)
        compare(session.lastDirectUserId, 9)
        tryVerify(() => findChild(screen, "serverMembersList") === null)
        tryCompare(popup, "visible", false)
        compare(visibleOnRequest, false)
        screen.destroy()
    }

    function test_switchingProfilesDuringCloseCancelsMessage() {
        setupStreamingProfiles(true)
        const popup = load("ServerMemberDialog", { directory: directory })
        let requested = -1
        popup.messageRequested.connect(userId => requested = userId)
        popup.openFor(9)
        tryCompare(popup, "opened", true)
        child(popup, "messageMemberButton").clicked()
        popup.openFor(10)
        tryCompare(popup, "opened", true)
        compare(popup.userId, 10)
        popup.close()
        tryCompare(popup, "visible", false)
        compare(requested, -1)
        popup.destroy()
    }

    function test_memberInAnotherVoiceRoomOpensItsAccountProfile() {
        setupProfile()
        directory.voiceChannels = [{ id: 10, name: "Lounge" }]
        directory.memberProfiles = { "9": Object.assign({}, directory.memberProfiles["9"], { peerKey: "opaque-peer-sid" }) }
        const started = session.startCall(1, 11)
        started.state = App.Call.Connected
        started.setRow({ key: "u:42", label: "Alice", isYou: true })
        session.setRooms({ "10": { members: [
            { id: "opaque-peer-sid", userId: 9, label: "Bob", avatarUrl: "", streaming: true }
        ] } })
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 }, testCase.Window.contentItem)
        const member = child(screen, "memberRow")
        verify(waitForRendering(screen))
        compare(member.key, "opaque-peer-sid")
        compare(member.userId, 9)
        compare(member.inCall, false)
        const nickname = child(member, "memberNickname")
        mouseClick(nickname, 12, nickname.height / 2)
        const popup = child(screen, "serverMemberDialog")
        compare(popup.visible, true)
        tryCompare(popup, "opened", true)
        compare(popup.userId, 9)
        compare(popup.member.displayName, "<b>Bob</b>")
        screen.destroy()
    }

    function test_memberDialogMessagesAndBlocksOthers() {
        directory.selectedServerId = 1
        directory.memberProfiles = {
            "9": { id: 9, displayName: "Bob", username: "bob", status: "online", isYou: false,
                   isOwner: false, canKick: false, rolesSupported: false,
                   activity: { streaming: false, watching: false }, roles: [], assignableRoles: [] },
            "1": { id: 1, displayName: "Alice", username: "alice", status: "online", isYou: true,
                   isOwner: false, canKick: false, rolesSupported: false,
                   activity: { streaming: false, watching: false }, roles: [], assignableRoles: [] }
        }
        const popup = load("ServerMemberDialog", { directory: directory })
        let requested = -1
        popup.messageRequested.connect(userId => requested = userId)
        try {
            popup.openFor(1)
            tryCompare(popup, "opened", true)
            compare(child(popup, "messageMemberButton").visible, false)
            compare(child(popup, "blockMemberButton").visible, false)
            popup.close()
            tryCompare(popup, "visible", false)

            popup.openFor(9)
            tryCompare(popup, "opened", true)
            const block = child(popup, "blockMemberButton")
            compare(block.text, "Block")
            block.clicked()
            compare(session.messages.callsTo("block").length, 1)
            compare(session.messages.callsTo("block")[0][0], 9)
            session.messages.fillBlockedUsers([{ id: 9, displayName: "Bob", username: "bob" }])
            tryCompare(block, "text", "Unblock")
            block.clicked()
            compare(session.messages.callsTo("unblock")[0][0], 9)
            session.messages.fillBlockedUsers([])
            tryCompare(block, "text", "Block")

            child(popup, "messageMemberButton").clicked()
            tryCompare(popup, "visible", false)
            compare(requested, 9)
        } finally {
            popup.destroy()
        }
    }

    function test_profileAppearanceOptionsScrollWithoutMovingPreview() {
        const previousCatalog = Theme.catalog
        const catalog = application.appearance.catalog
        Theme.catalog = Object.assign({}, catalog, {
            avatarFrames: Array.from({length: 24}, (_, index) => ({
                id: "scroll-frame-" + index,
                name: "Scroll frame " + index,
                color: "#445588",
                rings: 0,
                marker: false
            }))
        })
        const settings = profileAppearanceSettings()
        try {
            const page = child(settings, "profileAppearanceSettingsPage")
            const dialog = openProfileAppearance(page)
            const preview = child(dialog, "profileAppearancePreview")
            const tab = child(dialog, "profileAppearanceTab-avatarFrame")
            const choicesScroll = child(dialog, "profileAppearanceChoicesScroll")
            const grid = child(dialog, "profileAppearanceOptions")

            dialog.preferredWidth = 780
            dialog.preferredHeight = 500
            tryVerify(() => grid.mapToItem(dialog.contentItem, 0, 0).x > preview.width)
            tryCompare(grid, "count", 25)
            const widePreviewY = preview.mapToItem(dialog.contentItem, 0, 0).y
            const wideTabY = tab.mapToItem(dialog.contentItem, 0, 0).y
            grid.positionViewAtEnd()
            tryVerify(() => grid.contentY > 0)
            compare(choicesScroll.contentItem.contentY, 0)
            compare(preview.mapToItem(dialog.contentItem, 0, 0).y, widePreviewY)
            compare(tab.mapToItem(dialog.contentItem, 0, 0).y, wideTabY)

            dialog.preferredWidth = 420
            dialog.preferredHeight = 420
            tryVerify(() => grid.mapToItem(dialog.contentItem, 0, 0).y > preview.height)
            verify(dialog.compactPreviewHeight < dialog.cardHeight)
            const compactPreviewY = preview.mapToItem(dialog.contentItem, 0, 0).y
            const compactTabY = tab.mapToItem(dialog.contentItem, 0, 0).y
            grid.positionViewAtEnd()
            tryVerify(() => grid.contentY > 0)
            compare(preview.mapToItem(dialog.contentItem, 0, 0).y, compactPreviewY)
            compare(tab.mapToItem(dialog.contentItem, 0, 0).y, compactTabY)

            child(dialog, "profileAppearanceTab-displayNameStyle").clicked()
            const nameFont = child(dialog, "profileAppearanceNameFont")
            const nameColor = child(dialog, "profileAppearanceNameColor")
            nameFont.forceActiveFocus()
            tryVerify(() => nameFont.activeFocus)
            nameColor.forceActiveFocus()
            tryVerify(() => nameColor.activeFocus)
            tryVerify(() => choicesScroll.contentItem.contentY > 0)
        } finally {
            Theme.catalog = previousCatalog
            settings.destroy()
        }
    }
}
