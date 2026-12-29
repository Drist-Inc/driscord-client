import QtQuick
import QtTest
import QtQuick.Dialogs
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "Settings"

    function openAppearanceCatalog(editor) {
        mouseClick(child(editor, "appearanceCatalogButton"));
        const dialog = child(editor, "appearanceCatalogDialog");
        tryCompare(dialog, "opened", true);
        return dialog;
    }

    function test_appearanceEditorUsesTheThemeCatalog() {
        const previousCatalog = Theme.catalog;
        const previousScale = Theme.uiScale;
        const appearance = application.appearance;
        const catalog = {
            themes: Array.from(appearance.catalog.themes),
            avatarFrames: Array.from(appearance.catalog.avatarFrames)
        };
        const theme = {id: "harbor-night", name: "Harbor night", nameRu: "Ночь в гавани",
            base: "dark", colors: {bgPrimary: "#123344"}};
        const system = {id: "follow-os", name: "System", nameRu: "Системная", base: "system", colors: {}};
        Theme.catalog = Qt.binding(() => appearance.catalog);
        appearance.catalog = {};
        appearance.catalogLoading = true;
        const editor = load("AppearanceControls", {appearance: appearance, width: 640},
                            testCase.Window.contentItem);
        try {
            const openButton = child(editor, "appearanceCatalogButton");
            const status = child(editor, "appearanceCatalogStatus");
            const retry = child(editor, "appearanceCatalogRetry");
            verify(!openButton.visible);
            verify(status.visible);
            verify(!retry.visible);
            compare(editor.modeControl, null);
            appearance.catalogLoading = false;
            verify(retry.visible);
            appearance.catalog = Object.assign({}, catalog, {themes: [catalog.themes[0], theme, system]});
            tryVerify(() => openButton.visible);
            verify(!status.visible);
            verify(!retry.visible);
            compare(editor.modeControl, openButton);
            let dialog = openAppearanceCatalog(editor);
            const gallery = child(dialog, "appearanceCatalog");
            tryCompare(gallery, "count", 3);
            tryVerify(() => gallery.itemAtIndex(2) !== null);
            const baseCard = child(gallery, "appearanceThemeCard-dark");
            const themeCard = child(gallery, "appearanceThemeCard-" + theme.id);
            const systemCard = child(gallery, "appearanceThemeCard-" + system.id);
            verify(baseCard.checked);
            verify([theme.name, theme.nameRu].includes(themeCard.text));
            verify(Qt.colorEqual(child(themeCard, "appearanceThemeThumbnail").color, theme.colors.bgPrimary));
            const systemPalette = Qt.styleHints.colorScheme === Qt.Light ? "light" : "dark";
            verify(Qt.colorEqual(child(systemCard, "appearanceThemeThumbnail").color,
                                 Theme.paletteColor(systemPalette, "bgPrimary")));
            mouseClick(systemCard);
            tryCompare(dialog, "visible", false);
            compare(editor.previewId, systemPalette);
            compare(appearance.values.mode, "dark");
            dialog = openAppearanceCatalog(editor);
            const reopenedGallery = child(dialog, "appearanceCatalog");
            tryVerify(() => reopenedGallery.itemAtIndex(2) !== null);
            verify(child(reopenedGallery, "appearanceThemeCard-" + system.id).checked);
            verify(!child(reopenedGallery, "appearanceThemeCard-dark").checked);
            child(reopenedGallery, "appearanceThemeCard-" + theme.id).forceActiveFocus();
            keyClick(Qt.Key_Space);
            tryCompare(dialog, "visible", false);
            compare(editor.previewId, theme.id);
            compare(editor.previewMode, theme.base);
            verify(Qt.colorEqual(child(editor, "appearanceThemeSample").color, theme.colors.bgPrimary));
            child(editor, "appearancePreviewDialogTab").clicked();
            verify(child(editor, "appearanceThemeDialog").visible);
            compare(appearance.palette, "dark", "Preview does not apply the selected theme");
            const apply = child(editor, "appearanceApply");
            verify(apply.enabled);
            apply.clicked();
            compare(appearance.palette, theme.id);
            compare(appearance.paletteBase, theme.base);
            editor.width = 366;
            Theme.uiScale = 1.5;
            const preview = child(editor, "appearancePreview");
            tryVerify(() => preview.x + preview.width <= editor.width - 2 * Theme.space16 + 1);
        } finally {
            Theme.uiScale = previousScale;
            Theme.catalog = previousCatalog;
            appearance.catalog = catalog;
            appearance.catalogLoading = false;
            appearance.apply(appearance.defaults());
            editor.destroy();
        }
    }

    function test_largeAppearanceCatalogScrollsAndSearchesWithoutGrowingSettings() {
        const appearance = application.appearance;
        const catalog = appearance.catalog;
        const previousCatalog = Theme.catalog;
        const previousScale = Theme.uiScale;
        const window = testCase.Window.window;
        const previousSize = Qt.size(window.width, window.height);
        const themes = [catalog.themes[0]];
        for (let index = 1; index < 64; ++index) {
            themes.push({id: "palette-" + index, name: "Palette " + index, nameRu: "Палитра " + index,
                base: "dark", colors: {}});
        }

        Theme.catalog = Qt.binding(() => appearance.catalog);
        Theme.uiScale = 1.5;
        window.width = 366;
        window.height = 640;
        const editor = load("AppearanceControls", {appearance: appearance, width: 366},
                            testCase.Window.contentItem);
        try {
            waitForPolish(editor);
            const settingsHeight = editor.implicitHeight;
            appearance.catalog = Object.assign({}, catalog, {themes: themes});
            waitForPolish(editor);
            compare(editor.implicitHeight, settingsHeight);

            const dialog = openAppearanceCatalog(editor);
            const gallery = child(dialog, "appearanceCatalog");
            const search = child(dialog, "appearanceCatalogSearch");
            const empty = child(dialog, "appearanceCatalogEmpty");
            verify(dialog.width <= window.width && dialog.height <= window.height);
            tryCompare(gallery, "count", themes.length);
            tryVerify(() => gallery.height > 0 && gallery.contentHeight > gallery.height);
            tryVerify(() => gallery.itemAtIndex(0) !== null);
            compare(gallery.itemAtIndex(themes.length - 1), null);
            gallery.positionViewAtIndex(themes.length - 1, GridView.Contain);
            tryVerify(() => gallery.itemAtIndex(themes.length - 1) !== null);
            verify(gallery.contentY > gallery.originY);
            const lastCard = child(gallery, "appearanceThemeCard-palette-63");
            verify(lastCard.mapToItem(gallery, lastCard.width, 0).x <= gallery.width + 1);

            search.text = "no such theme";
            tryCompare(gallery, "count", 0);
            verify(empty.visible);
            search.text = "  пАлИтРа 63  ";
            tryCompare(gallery, "count", 1);
            verify(!empty.visible);
            tryVerify(() => gallery.itemAtIndex(0) !== null);
            compare(gallery.itemAtIndex(0).objectName, "appearanceThemeCard-palette-63");
            search.text = "";
            tryCompare(gallery, "count", themes.length);
            search.text = "PALETTE-63";
            tryCompare(gallery, "count", 1);
            tryVerify(() => gallery.itemAtIndex(0) !== null);
            mouseClick(child(gallery, "appearanceThemeCard-palette-63"));
            tryCompare(dialog, "visible", false);
            compare(editor.previewId, "palette-63");
            compare(appearance.values.mode, "dark");
        } finally {
            editor.destroy();
            Theme.catalog = previousCatalog;
            Theme.uiScale = previousScale;
            appearance.catalog = catalog;
            window.width = previousSize.width;
            window.height = previousSize.height;
        }
    }

    function test_accentPickerAlignsWithSettingRows() {
        const previousScale = Theme.uiScale;
        const previousLanguage = languageSettings.language;
        const editor = load("AppearanceControls", {appearance: application.appearance, width: 980},
                            testCase.Window.contentItem);
        const topY = item => item.mapToItem(editor, 0, 0).y;
        const centerY = item => item.mapToItem(editor, 0, item.height / 2).y;
        try {
            const field = child(editor, "appearanceAccent");
            const picker = field.parent.parent;
            const swatch = child(picker, "colorPickerSwatchButton");
            const reset = child(picker, "colorPickerDefaultButton");
            const accentTitle = child(picker.parent, "settingTextTitle");
            const accentLabel = accentTitle.parent;
            const schedule = child(editor, "appearanceSchedule");
            const scheduleTitle = child(schedule.parent, "settingTextTitle");
            tryVerify(() => swatch.width > 0 && schedule.width > 0);
            tryVerify(() => Math.abs(centerY(swatch) - centerY(field)) <= 1);
            tryVerify(() => Math.abs(centerY(reset) - centerY(field)) <= 1);
            tryVerify(() => Math.abs(centerY(accentLabel) - centerY(picker)) <= 1);
            tryVerify(() => Math.abs(centerY(scheduleTitle) - centerY(schedule)) <= 1);

            Theme.uiScale = 1.5;
            languageSettings.language = "ru";
            editor.width = 900;
            tryVerify(() => topY(reset) >= topY(field) + field.height);
            verify(picker.x > accentLabel.x + accentLabel.width);
            tryVerify(() => Math.abs(centerY(accentTitle) - centerY(field)) <= 1);

            Theme.uiScale = previousScale;
            languageSettings.language = previousLanguage;
            editor.width = 344;
            tryVerify(() => accentLabel.mapToItem(editor, 0, accentLabel.height).y <= picker.mapToItem(editor, 0, 0).y);
            tryVerify(() => Math.abs(centerY(swatch) - centerY(field)) <= 1);
            for (const control of [swatch, field, reset])
                verify(control.mapToItem(editor, control.width, 0).x <= editor.width - Theme.space16 + 1);
        } finally {
            editor.destroy();
            Theme.uiScale = previousScale;
            languageSettings.language = previousLanguage;
        }
    }

    function test_wallpaperPreview_data() {
        return [{tag: "100%", scale: 1}, {tag: "200%", scale: 2}];
    }

    function test_wallpaperPreview(data) {
        const appearance = application.appearance;
        const previousScale = Theme.uiScale;
        const previousWallpaper = appearance.values.wallpaper;
        Theme.uiScale = data.scale;
        const editor = load("AppearanceControls", {appearance: appearance, width: 530 * data.scale},
                            testCase.Window.contentItem);
        try {
            editor.change("wallpaper", "qrc:/icons/smile.svg");
            editor.change("wallpaperScope", "client");
            editor.change("blur", 0.6);
            const preview = child(editor, "appearanceWallpaperPreview");
            tryCompare(preview, "ready", true);
            compare(preview.blurAmount, 0.6);
            const picture = preview.item.children.find(item => item.fillMode === Image.PreserveAspectCrop);
            verify(!!picture);
            verify(preview.item.clip);
            const pixels = Math.ceil(Math.max(preview.width, preview.height) * preview.Screen.devicePixelRatio);
            const size = picture.sourceSize.width;
            verify(size >= Math.min(pixels, 1920));
            verify(size <= Math.min(1920, pixels + 255), "a small preview should not decode a full wallpaper");
            editor.replaceDraft(null);
            compare(preview.sourceUrl.toString(), previousWallpaper);
            compare(appearance.values.wallpaper, previousWallpaper);
        } finally {
            editor.destroy();
            Theme.uiScale = previousScale;
        }
    }

    function test_wallpaperScopeAndOpacityApplyTogether() {
        const appearance = application.appearance;
        const previousAppearance = Theme.appearance;
        const previousValues = appearance.values;
        Theme.appearance = Qt.binding(() => appearance.values);
        appearance.apply(Object.assign({}, appearance.defaults(), {wallpaper: "qrc:/icons/smile.svg"}));
        const editor = load("AppearanceControls", {appearance: appearance, width: 640},
                            testCase.Window.contentItem);
        try {
            const scope = child(editor, "wallpaperAreaCombo");
            const opacity = child(editor, "wallpaperTintSlider");
            verify(scope.visible);
            compare(scope.currentIndex, 0);
            verify(!opacity.visible);
            scope.activated(1);
            verify(opacity.visible);
            opacity.value = 0.8;
            opacity.moved();
            verify(!Theme.clientWallpaperEnabled);
            const apply = child(editor, "appearanceApply");
            verify(apply.enabled);
            apply.clicked();
            verify(Theme.clientWallpaperEnabled);
            compare(Theme.wallpaperTintOpacity, 0.8);
            compare(appearance.values.wallpaperScope, "client");
            compare(appearance.values.wallpaper, "qrc:/icons/smile.svg");
        } finally {
            editor.destroy();
            appearance.apply(previousValues);
            Theme.appearance = previousAppearance;
        }
    }

    function test_profileAppearanceHasItsOwnSettingsPage() {
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        window.width = 1400;
        window.height = 900;
        const settings = load("SettingsDialog", {profile: profile, mobile: false});
        try {
            settings.open();
            tryCompare(settings, "opened", true);
            const heading = child(settings, "settingsProfileHeading");
            const account = child(settings, "settingsNavigation-account");
            const cosmetics = child(settings, "settingsNavigation-profile-appearance");
            const client = child(settings, "settingsNavigation-appearance");
            verify(heading.visible && account.visible && cosmetics.visible);
            compare(settings.navigationPages.slice(0, 2), [0, settings.profileAppearancePage]);
            verify(account.selected);
            compare(findChild(settings, "profileChooseBannerButton"), null);
            compare(findChild(settings, "profileAppearanceButton"), null);
            compare(findChild(settings, "appearanceAccent"), null);

            cosmetics.clicked();
            tryCompare(cosmetics, "selected", true);
            const banner = child(settings, "profileChooseBannerButton");
            const editor = child(settings, "profileAppearanceButton");
            tryVerify(() => banner.visible && editor.visible && findChild(settings, "appearanceAccent") === null);

            client.clicked();
            tryCompare(client, "selected", true);
            const clientAccent = child(settings, "appearanceAccent");
            tryVerify(() => clientAccent.visible && !banner.visible && !editor.visible);
        } finally {
            settings.destroy();
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function test_settingsFrameFollowsTheme() {
        const saved = Theme.captureAppearanceState();
        const dialog = load("SettingsDialog", {profile: profile, mobile: false});
        try {
            dialog.open();
            tryCompare(dialog, "opened", true);
            for (const [palette, edge] of [["classic-98", 2], ["classic-98-graphite", 2], ["classic-hl1", 1], ["dark", 0]]) {
                Theme.applyAppearance({}, palette === "classic-98" ? "light" : "dark", palette);
                const radius = edge ? 0 : Theme.radiusSurface;
                compare(dialog.header.radius, radius);
                compare(dialog.footer.radius, radius);
                tryCompare(dialog.background, "x", -edge);
                compare(dialog.background.y, -edge);
                compare(dialog.background.width, dialog.width + 2 * edge);
                compare(dialog.background.height, dialog.height + 2 * edge);
            }
        } finally {
            dialog.destroy();
            Theme.restoreAppearanceState(saved);
        }
    }

    function test_settingsDialogsFollowDesktopViewport_data() {
        return [{tag: "user", dialogType: "SettingsDialog"},
            {tag: "server", dialogType: "ServerSettingsDialog"},
            {tag: "channel", dialogType: "ChannelSettingsDialog"}];
    }

    function test_settingsDialogsFollowDesktopViewport(data) {
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        let dialog;
        try {
            Theme.uiScale = 1.25;
            window.width = 1061;
            window.height = 500;
            directory.selectedServerId = 1;
            directory.canManageSelectedServer = true;
            const props = data.dialogType === "SettingsDialog"
                ? {application: application, profile: profile, mobile: false}
                : {directory: directory, mobile: false};
            dialog = load(data.dialogType, props);
            if (data.dialogType === "ChannelSettingsDialog")
                dialog.openFor(10, "Lounge");
            else
                dialog.open();
            tryCompare(dialog, "opened", true);
            compare(dialog.header.radius, Theme.radiusSurface);
            compare(dialog.header.bottomLeftRadius, 0);
            compare(dialog.header.bottomRightRadius, 0);
            verify(dialog.width < window.width && dialog.height < window.height);
            const small = Qt.size(dialog.width, dialog.height);
            if (data.dialogType === "SettingsDialog") {
                const page = dialog.sectionIds.indexOf("appearance");
                dialog.currentPage = page;
                const navigation = child(dialog, "settingsNavigationScroll");
                const selected = navigationItem(dialog, page);
                verify(selected !== null);
                tryVerify(() => navigation.contentHeight > navigation.height && navigation.contentY > 0);
                tryVerify(() => {
                    const top = selected.mapToItem(navigation, 0, 0).y;
                    return top >= 0 && top + selected.height <= navigation.height + 1;
                });
            }

            window.width = 1600;
            window.height = 1100;
            tryVerify(() => dialog.width > small.width && dialog.height > small.height);
            verify(dialog.width < window.width && dialog.height < window.height);

            window.width = 1061;
            window.height = 500;
            tryCompare(dialog, "width", small.width);
            tryCompare(dialog, "height", small.height);
            verify(dialog.opened);
        } finally {
            if (dialog)
                dialog.destroy();
            Theme.uiScale = oldScale;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function navigationItem(dialog, page) {
        const pending = [dialog.contentItem];
        while (pending.length > 0) {
            const item = pending.pop();
            if (typeof item.selected === "boolean" && item.text === dialog.pageTitles[page])
                return item;
            for (const next of item.children ?? [])
                pending.push(next);
        }
        return null;
    }

    function test_leftMenuKeyboardNavigation_data() {
        const rows = [];
        for (const language of ["en", "ru"]) {
            for (const scale of [0.8, 1, 1.5])
                rows.push({tag: language + "-" + scale + "-wide", language: language,
                    scale: scale, width: 1600, height: 1100, mobile: false, sidebar: true, spaces: true});
            rows.push({tag: language + "-minimum", language: language, scale: 1,
                width: 1061, height: 500, mobile: false, sidebar: true, spaces: true});
            rows.push({tag: language + "-compact", language: language, scale: 1,
                width: 460, height: 640, mobile: false, sidebar: false, spaces: true});
            rows.push({tag: language + "-mobile", language: language, scale: 1,
                width: 360, height: 640, mobile: true, sidebar: false, spaces: true});
        }
        rows.push({tag: "en-hidden-spaces", language: "en", scale: 1,
            width: 1600, height: 1100, mobile: false, sidebar: true, spaces: false});
        return rows;
    }

    function test_leftMenuKeyboardNavigation(data) {
        failOnWarning(/.*/);
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        const oldSpaces = directory.spacesEnabled;
        let dialog;
        const capture = stage => {
            const directory = uiTestHarness.captureDirectory();
            if (!directory)
                return;
            window.update();
            verify(waitForRendering(window.contentItem));
            grabImage(window.contentItem).save(directory + "/nav-" + data.tag + "-" + stage + ".png");
            console.info("SETTINGS_NAV_CAPTURE", JSON.stringify({tag: data.tag, stage: stage,
                language: data.language, scale: data.scale, window: [window.width, window.height],
                dialog: [dialog.width, dialog.height], os: "Linux Qt6.11.3 offscreen/software"}));
        };
        try {
            Theme.uiScale = data.scale;
            languageSettings.language = data.language;
            directory.spacesEnabled = data.spaces;
            window.width = data.width;
            window.height = data.height;
            window.update();
            verify(waitForRendering(window.contentItem));
            dialog = load("SettingsDialog", {profile: profile, mobile: data.mobile,
                preferredWidth: Math.min(Theme.dp(920), data.width - Theme.space16),
                preferredHeight: Math.min(Theme.dp(640), data.height - Theme.space16)});
            dialog.open();
            tryCompare(dialog, "opened", true);
            waitForPolish(dialog.contentItem);
            const input = child(dialog, "settingsSearchInput");
            const profileAppearance = dialog.sectionIds.indexOf("profile-appearance");
            const pages = data.mobile ? [0, profileAppearance, 1, 2, 3, 5] : [0, profileAppearance, 1, 2, 3, 4, 5];
            if (data.spaces)
                pages.push(6);
            else
                compare(navigationItem(dialog, 6), null, "Feature-hidden Spaces is not a tab stop");
            pages.push(7);
            const items = pages.map(page => navigationItem(dialog, page));
            verify(items.every(item => item !== null));
            input.forceActiveFocus(Qt.TabFocusReason);
            if (!data.sidebar) {
                verify(items.every(item => !item.visible));
                for (let step = 0; step < 24; ++step) {
                    keyClick(Qt.Key_Tab);
                    verify(items.every(item => !item.activeFocus), "Hidden sidebar never receives Tab focus");
                }
                capture("hidden-sidebar");
                return;
            }
            verify(!dialog.compactLayout && !dialog.mobile);
            const geometry = items.map(item => Qt.rect(item.x, item.y, item.width, item.height));
            for (let index = 0; index < items.length; ++index) {
                keyClick(Qt.Key_Tab);
                const item = items[index];
                verify(item.activeFocus, "Tab reaches left-menu page " + pages[index] + " in visual order");
                compare(dialog.currentPage, index === 0 ? 0 : pages[index - 1], "Focus alone never selects a page");
                verify(item.visualFocus, "Keyboard navigation has visible focus");
                compare(item.background.border.width, 1);
                tryVerify(() => Qt.colorEqual(item.background.border.color, Theme.focusRing));
                compare(Qt.rect(item.x, item.y, item.width, item.height), geometry[index], "Focus does not resize or move menu items");
                compare(item.Accessible.name, dialog.pageTitles[pages[index]]);
                compare(item.font.pixelSize, Theme.fontMd);
                compare(item.height, Theme.controlHeightCompact);
                if (index === 1)
                    capture("unselected-focus");
                keyClick([Qt.Key_Space, Qt.Key_Return, Qt.Key_Enter][index % 3]);
                compare(dialog.currentPage, pages[index], "Space/Return/Enter opens the focused section");
                verify(item.activeFocus && item.visualFocus, "Activation retains visible menu focus");
                if (index === 1)
                    capture("selected-focus");
            }
            keyClick(Qt.Key_Tab);
            verify(items.every(item => !item.activeFocus), "Tab leaves the menu for the current page controls");
            keyClick(Qt.Key_Backtab);
            for (let index = items.length - 1; index >= 0; --index) {
                verify(items[index].activeFocus && items[index].visualFocus, "Shift+Tab reverses the menu order");
                keyClick(Qt.Key_Backtab);
            }
            verify(input.activeFocus, "Shift+Tab returns from the first menu item to search");
            compare(dialog.currentPage, pages[pages.length - 1], "Reverse focus traversal does not activate a page");
        } finally {
            if (dialog)
                dialog.destroy();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
            directory.spacesEnabled = oldSpaces;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function test_languageChangesInTheOpenSettingsWithoutRestarting() {
        const settings = load("SettingsDialog", { profile: profile });
        settings.currentPage = 1;
        settings.open();
        tryCompare(settings, "opened", true);
        const picker = child(settings, "languageBox");
        const closeButton = child(settings, "settingsCloseButton");
        compare(picker.currentValue, "en");
        compare(closeButton.text, "Close");
        picker.currentIndex = 0;
        picker.activated(0);
        tryCompare(languageSettings, "language", "ru");
        compare(settings.title, "Настройки");
        compare(closeButton.text, "Закрыть");
        compare(settings.currentPage, 1);
        verify(settings.opened);
        picker.currentIndex = 1;
        picker.activated(1);
        tryCompare(languageSettings, "language", "en");
        compare(settings.title, "Settings");
        compare(closeButton.text, "Close");
        settings.close();
        settings.destroy();
    }

    function test_notificationPickersSelectDismissAndSwitchAfterScrolling() {
        const window = testCase.Window.window;
        const originalSize = Qt.size(window.width, window.height);
        window.width = 600;
        window.height = 500;
        const page = load("GeneralSettingsPage", { width: 600, height: 500 }, testCase.Window.contentItem);
        try {
            waitForPolish(page);
            verify(waitForRendering(page), "The first rendered layout is ready before calculating the scroll endpoint");
            page.contentItem.contentY = page.contentItem.contentHeight - page.contentItem.height;
            waitForPolish(page);
            const mode = child(page, "messageNotificationModeBox");
            const corner = child(page, "notificationCornerBox");
            const position = mode.mapToItem(testCase.Window.contentItem, 0, 0);
            verify(position.y >= 0 && position.y + mode.height <= window.height);

            for (let cycle = 0; cycle < 3; ++cycle) {
                mouseClick(mode, mode.width / 2, mode.height / 2);
                tryCompare(mode.popup, "opened", true);
                mouseClick(mode, mode.width / 2, mode.height / 2);
                tryCompare(mode.popup, "visible", false);
            }
            mouseClick(mode, mode.width / 2, mode.height / 2);
            tryCompare(mode.popup, "opened", true);
            const option = mode.popup.contentItem.itemAtIndex(1);
            verify(option !== null);
            mouseClick(option, option.width / 2, option.height / 2);
            tryCompare(tray, "notificationMode", App.Tray.Mentions);
            compare(mode.currentValue, App.Tray.Mentions);
            tryCompare(mode.popup, "visible", false);

            mouseClick(mode, mode.width / 2, mode.height / 2);
            tryCompare(mode.popup, "opened", true);
            keyClick(Qt.Key_Escape);
            tryCompare(mode.popup, "visible", false);
            mouseClick(mode, mode.width / 2, mode.height / 2);
            tryCompare(mode.popup, "opened", true);
            mouseClick(page, 10, 10);
            tryCompare(mode.popup, "visible", false);

            mouseClick(mode, mode.width / 2, mode.height / 2);
            tryCompare(mode.popup, "opened", true);
            for (const picker of [mode, corner]) {
                const point = picker.mapToItem(testCase.Window.contentItem, 0, 0);
                verify(picker.visible && point.x >= 0 && point.x + picker.width <= window.width
                    && point.y >= 0 && point.y + picker.height <= window.height,
                    "Both notification pickers are fully visible before switching");
            }
            mouseClick(corner, corner.width / 2, corner.height / 2);
            tryCompare(mode.popup, "visible", false);
            tryCompare(corner.popup, "opened", true);
            keyClick(Qt.Key_Escape);
            tryCompare(corner.popup, "visible", false);
        } finally {
            page.destroy();
            window.width = originalSize.width;
            window.height = originalSize.height;
        }
    }

    function test_settingsPagesUseNativeScrollPolicyAndWheelMotion() {
        const window = testCase.Window.window;
        const originalSize = Qt.size(window.width, window.height);
        window.width = 600;
        window.height = 500;

        try {
            for (const name of ["GeneralSettingsPage", "AudioSettingsPage"]) {
                const page = load(name, { width: 600, height: 500 }, testCase.Window.contentItem);
                try {
                    waitForPolish(page);
                    verify(waitForRendering(page), name + " renders before wheel geometry is measured");
                    const flickable = page.contentItem;
                    verify(flickable.contentHeight > flickable.height,
                           name + " has enough content to exercise vertical scrolling");
                    compare(flickable.boundsBehavior, Flickable.DragAndOvershootBounds,
                            name + " keeps the native ScrollView bounds policy used by server overview");

                    const bar = child(page, "settingsScrollBar");
                    const barPosition = bar.mapToItem(page, 0, 0);
                    verify(Math.abs(barPosition.x + bar.width - page.width) <= 1,
                           "settings scrollbar is flush with the viewport edge");
                    verify(Math.abs(barPosition.y - page.topPadding) <= 1
                        && Math.abs(bar.height - page.availableHeight) <= 1,
                        "settings scrollbar spans the available viewport");
                    compare(page.rightPadding, bar.overflowing ? bar.width + Theme.space8 : 0,
                            "page content reserves scrollbar space only when it overflows");

                    const minimumY = flickable.originY;
                    const maximumY = minimumY + flickable.contentHeight - flickable.height;
                    verify(maximumY > minimumY);
                    flickable.contentY = (minimumY + maximumY) / 2;
                    waitForPolish(page);

                    const start = flickable.contentY;
                    const wheelX = Math.min(Theme.space8, page.width / 2);
                    mouseWheel(page, wheelX, page.height / 2, 0, 120);
                    tryVerify(() => flickable.moving && Math.abs(flickable.contentY - start) > 1);
                    tryVerify(() => !flickable.moving);
                    const afterForward = flickable.contentY;
                    verify(Math.abs(afterForward - start) > 1,
                           "a wheel event moves the settings page before it settles");
                    verify(afterForward >= minimumY - 1 && afterForward <= maximumY + 1,
                           "the settled wheel movement remains within the page bounds");

                    mouseWheel(page, wheelX, page.height / 2, 0, -120);
                    tryVerify(() => flickable.moving && Math.abs(flickable.contentY - afterForward) > 1);
                    tryVerify(() => !flickable.moving);
                    verify(Math.abs(flickable.contentY - afterForward) > 1,
                           "the opposite wheel direction also moves the settings page");
                    verify(flickable.contentY >= minimumY - 1 && flickable.contentY <= maximumY + 1,
                           "the opposite settled wheel movement remains within the page bounds");

                    for (const delta of [12000, -12000]) {
                        const beforeEdge = flickable.contentY;
                        mouseWheel(page, wheelX, page.height / 2, 0, delta);
                        tryVerify(() => flickable.moving
                            && Math.abs(flickable.contentY - beforeEdge) > 1);
                        tryVerify(() => !flickable.moving);
                        verify(flickable.contentY >= minimumY - 1
                            && flickable.contentY <= maximumY + 1,
                            "large wheel movement settles within the page bounds");
                    }
                } finally {
                    page.destroy();
                }
            }
        } finally {
            window.width = originalSize.width;
            window.height = originalSize.height;
        }
    }

    function test_notificationPickerReopensImmediatelyAfterDismissal_data() {
        const cases = [];
        for (const dismissal of ["click", "escape", "option"]) {
            for (const pause of [0, 20, 50])
                cases.push({ tag: dismissal + "-" + pause + "ms", dismissal: dismissal, pause: pause });
        }
        return cases;
    }

    function test_notificationPickerReopensImmediatelyAfterDismissal(data) {
        const window = testCase.Window.window;
        const originalSize = Qt.size(window.width, window.height);
        window.width = 600;
        window.height = 500;
        const page = load("GeneralSettingsPage", { width: 600, height: 500 }, testCase.Window.contentItem);
        try {
            waitForPolish(page);
            page.contentItem.contentY = page.contentItem.contentHeight - page.contentItem.height;
            waitForPolish(page);
            const mode = child(page, "messageNotificationModeBox");
            mouseClick(mode, mode.width / 2, mode.height / 2);
            tryCompare(mode.popup, "opened", true);
            if (data.dismissal === "escape")
                keyClick(Qt.Key_Escape);
            else if (data.dismissal === "click")
                mouseClick(mode, mode.width / 2, mode.height / 2);
            else {
                const option = mode.popup.contentItem.itemAtIndex(1);
                verify(option !== null);
                mouseClick(option, option.width / 2, option.height / 2);
                compare(mode.currentValue, App.Tray.Mentions);
            }
            wait(data.pause);
            mouseClick(mode, mode.width / 2, mode.height / 2);
            tryCompare(mode.popup, "opened", true);
            keyClick(Qt.Key_Escape);
            tryCompare(mode.popup, "visible", false);
        } finally {
            page.destroy();
            window.width = originalSize.width;
            window.height = originalSize.height;
        }
    }

    function test_notificationPickerDragCancelDuringExitDoesNotReopen() {
        const window = testCase.Window.window;
        const originalSize = Qt.size(window.width, window.height);
        window.width = 600;
        window.height = 500;
        const page = load("GeneralSettingsPage", { width: 600, height: 500 }, testCase.Window.contentItem);
        try {
            waitForPolish(page);
            page.contentItem.contentY = page.contentItem.contentHeight - page.contentItem.height;
            waitForPolish(page);
            const mode = child(page, "messageNotificationModeBox");
            mouseClick(mode, mode.width / 2, mode.height / 2);
            tryCompare(mode.popup, "opened", true);

            keyClick(Qt.Key_Escape);
            tryCompare(mode.popup, "opened", false);
            verify(mode.popup.visible, "the popup remains visible during its exit transition");

            mousePress(mode, mode.width / 2, mode.height / 2);
            mouseMove(page, 10, 10, 20);
            mouseRelease(page, 10, 10);
            tryCompare(mode.popup, "visible", false);
            compare(mode.popup.opened, false, "a canceled press does not reopen the closing popup");
        } finally {
            page.destroy();
            window.width = originalSize.width;
            window.height = originalSize.height;
        }
    }

    function test_spaceMovementSettingsFollowFeatureFlag() {
        const page = load("SettingsDialog", {profile: profile});
        directory.spacesEnabled=false;
        compare(page.navigationPages.indexOf(6), -1);
        directory.spacesEnabled=true;
        verify(page.navigationPages.indexOf(6) >= 0);
        page.currentPage = 6;
        const picker = child(page, "spaceMovementMode");
        compare(picker.currentIndex, session.spaceScene.movementMode);
        picker.activated(0);
        compare(session.spaceScene.movementMode, 0);
        picker.activated(1);
        compare(session.spaceScene.movementMode, 1);
        const autojoin = child(page, "spaceAutoJoinVoice");
        compare(autojoin.checked, true);
        autojoin.toggle();
        autojoin.toggled();
        compare(session.spaceScene.autoJoinVoice, false);
        autojoin.toggle();
        autojoin.toggled();
        compare(session.spaceScene.autoJoinVoice, true);
        page.destroy();
    }
    function test_voiceOverlayPreferencesApplyImmediately() {
        const page = load("GeneralSettingsPage", { width: 600, height: 700 });
        const enabled = child(page, "voiceOverlaySwitch");
        const corner = child(page, "overlayCornerBox");
        const speakers = child(page, "overlayOnlySpeakingSwitch");
        compare(enabled.checked, false);
        compare(corner.currentValue, App.OverlaySettings.TopLeft);
        compare(speakers.checked, false);

        enabled.toggle();
        enabled.toggled();
        compare(overlaySettings.enabled, true);
        compare(corner.enabled, true);
        compare(speakers.enabled, true);
        corner.activated(corner.indexOfValue(App.OverlaySettings.BottomRight));
        compare(overlaySettings.corner, App.OverlaySettings.BottomRight);
        speakers.toggle();
        speakers.toggled();
        compare(overlaySettings.onlySpeaking, true);
        enabled.toggle();
        enabled.toggled();
        compare(overlaySettings.enabled, false);
        compare(corner.enabled, false);
        compare(speakers.enabled, false);
        enabled.toggle();
        enabled.toggled();
        compare(enabled.checked, true);
        compare(overlaySettings.enabled, true);
        compare(corner.enabled, true);
        page.destroy();
    }

    function test_voiceOverlayCanBePositionedWhileDisabled() {
        const page = load("GeneralSettingsPage", { width: 600, height: 700 });
        const edit = child(page, "voiceOverlayEditButton");
        const corner = child(page, "overlayCornerBox");
        compare(overlaySettings.enabled, false);
        compare(edit.enabled, true);
        edit.clicked();
        compare(overlaySettings.editing, true);
        compare(edit.text, "Done");
        compare(overlaySettings.enabled, false);
        overlaySettings.setPosition(Qt.point(100, 80), Qt.rect(0, 0, 400, 300), Qt.size(100, 100));
        verify(overlaySettings.position.x > 0);
        edit.clicked();
        compare(overlaySettings.editing, false);
        compare(overlaySettings.enabled, false);

        overlaySettings.enabled = true;
        corner.activated(corner.indexOfValue(App.OverlaySettings.TopLeft));
        compare(overlaySettings.position, Qt.point(0, 0));
        page.destroy();
    }

    function test_inputSensitivityMeterShowsWhatIsSent() {
        const meter = load("InputSensitivityMeter",
                           { width: 200, value: -40, level: -60, sending: true },
                           testCase.Window.contentItem)
        const bar = child(meter, "inputLevelBar")
        verify(Qt.colorEqual(bar.color, Theme.green))
        meter.sending = false
        verify(Qt.colorEqual(bar.color, Theme.yellow))
        verify(meter.handle.visible)

        meter.automatic = true
        compare(meter.enabled, false)
        verify(!meter.handle.visible)
        meter.destroy()
    }

    function test_activityAudioAutomaticListeningDefaultsOffAndFollowsThePreference() {
        compare(session.activities.autoListen, false)
        const page = load("AudioSettingsPage", {width:600,height:650}, testCase.Window.contentItem)
        const toggle = child(page, "activityAutoListenSwitch")
        compare(toggle.checked, false)
        const card = child(page, "activityAudioSettingsCard")
        verify(card.visible)
        session.activities.supported = false
        compare(card.visible, false, "Unsupported Activity platforms hide the card")
        compare(session.activities.autoListen, false)
        session.activities.supported = true
        compare(card.visible, true)
        verify(child(page, "activityAutoListenHint").text.indexOf("voice chat") >= 0)
        verify(child(page, "activityAutoListenHint").text.indexOf("Space room") >= 0)
        verify(child(page, "activityAutoListenHint").text.indexOf("manually") >= 0)
        waitForPolish(page)
        page.contentItem.contentY = Math.max(0, page.contentItem.contentHeight - page.contentItem.height)
        waitForRendering(page)
        mouseClick(toggle)
        compare(session.activities.autoListen, true)
        page.destroy()

        const reopened = load("AudioSettingsPage", {width:600,height:650}, testCase.Window.contentItem)
        const remembered = child(reopened, "activityAutoListenSwitch")
        compare(remembered.checked, true)
        session.activities.autoListen = false
        compare(remembered.checked, false, "The switch keeps following external preference changes")
        reopened.destroy()
    }

    function test_activityAudioPreferenceInMainScreenIsSharedAcrossRoomKinds_data() {
        return [{tag:"normal-voice",space:false},{tag:"space-room",space:true}]
    }
    function test_activityAudioPreferenceInMainScreenIsSharedAcrossRoomKinds(data) {
        directory.selectServer(1)
        const started = session.startCall(1,10)
        started.state = App.Call.Connected
        if (data.space) {
            session.configureSpace(false)
            started.spaceChannelId = 12
            started.spaceRoomId = session.spaceScene.voiceRooms.find(room=>room.global).id
            session.content = App.Session.Content.SpaceChannel
        }
        const screen = load("MainScreen", {session:session,width:1100,height:700}, testCase.Window.contentItem)
        const dialog = screen.ensureSettingsDialog()
        compare(dialog.activities, session.activities)
        dialog.currentPage = 2
        dialog.open()
        tryCompare(dialog, "opened", true)
        const toggle = child(dialog, "activityAutoListenSwitch")
        compare(toggle.checked, false)
        toggle.toggle()
        toggle.toggled()
        compare(session.activities.autoListen, true)
        dialog.close()
        tryCompare(dialog, "visible", false)
        session.leaveCall()
        compare(session.activities.autoListen, true, "Leaving a call does not reset the preference")
        dialog.open()
        tryCompare(dialog, "opened", true)
        compare(toggle.checked, true)
        dialog.close()
        screen.destroy()
    }

    function test_audioSettingsBindTheEnginesSettings() {
        audio.noiseSuppression = "off"
        audio.inputSensitivityAutomatic = false
        audio.inputSensitivity = -35
        const page = load("AudioSettingsPage", { width: 600, height: 700 })
        const echo = child(page, "echoCancellationSwitch")
        const noise = child(page, "noiseSuppressionBox")
        const gain = child(page, "autoGainControlSwitch")
        const meter = child(page, "inputSensitivityMeter")
        const rnnoiseThreshold = child(page, "rnnoiseThresholdSlider")
        compare(echo.checked, true)
        compare(noise.currentValue, "off")
        compare(gain.checked, true)
        compare(meter.value, -35)
        compare(meter.from, audio.silenceLevel)
        compare(meter.automatic, false)
        compare(child(page, "inputSensitivityValue").text, "-35 dB")
        compare(rnnoiseThreshold.value, 80)

        echo.toggle()
        echo.toggled()
        compare(audio.echoCancellation, false)
        audio.echoCancellation = true
        compare(echo.checked, true)
        audio.autoGainControl = false
        compare(gain.checked, false)

        noise.activated(noise.indexOfValue("webrtc"))
        compare(audio.noiseSuppression, "webrtc")
        compare(noise.currentValue, "webrtc")
        compare(meter.automatic, true)
        compare(child(page, "inputSensitivityValue").text, "Automatic")
        verify(child(page, "noiseSuppressionHint").text.length > 0)
        audio.inputSensitivityAutomatic = false
        compare(meter.automatic, false)

        noise.activated(noise.indexOfValue("rnnoise"))
        rnnoiseThreshold.value = 30
        rnnoiseThreshold.moved()
        compare(audio.rnnoiseThreshold, 30)

        meter.value = -20
        meter.moved()
        compare(audio.inputSensitivity, -20)
        page.destroy()
    }

    function test_audioSettingsDefaultToRnnoise() {
        const page = load("AudioSettingsPage", { width: 600, height: 700 })
        compare(child(page, "noiseSuppressionBox").currentValue, "rnnoise")
        compare(child(page, "inputSensitivityMeter").automatic, true)
        page.destroy()
    }

    function test_audioSettingsMeterIsTheEnginesWhileThePageShows() {
        const page = load("AudioSettingsPage", { width: 600, height: 700 },
                          testCase.Window.contentItem)
        const meter = child(page, "inputSensitivityMeter")
        const bar = child(page, "microphoneTestMeter")
        const hint = child(page, "inputSensitivityHint")
        compare(audio.meterEnabled, true)
        compare(bar.from, audio.silenceLevel)
        compare(meter.level, audio.silenceLevel)
        verify(hint.text.indexOf("Run the mic test") === 0)

        audio.inputLevel = -92
        compare(meter.level, audio.silenceLevel)
        compare(bar.litSegments, 0)

        audio.setNoiseSuppression("off")
        compare(meter.level, audio.silenceLevel)
        compare(bar.litSegments, 0)
        audio.setInputSensitivity(-95)
        compare(meter.level, -92)
        compare(bar.level, -92)
        verify(bar.litSegments > 0)

        audio.setInputSensitivity(-50)
        audio.inputLevel = -70
        compare(meter.level, -70)
        compare(bar.level, -70)

        audio.inputLevel = -12
        audio.inputGateOpen = true
        compare(meter.level, -12)
        compare(meter.sending, true)
        compare(bar.level, -12)
        compare(bar.sending, true)
        verify(bar.litSegments > 0)

        page.inCall = true
        verify(hint.text.indexOf("Run the mic test") !== 0)

        page.visible = false
        compare(audio.meterEnabled, false)
        page.visible = true
        compare(audio.meterEnabled, true)
        page.destroy()
    }

    function test_audioSettingsMeterPausesWhenWindowMinimizedOrHidden() {
        const win = Qt.createQmlObject(
            'import QtQuick; import QtQuick.Window; Window { width: 640; height: 700; visible: true }',
            testCase
        )
        const page = load("AudioSettingsPage", { width: 600, height: 700 }, win.contentItem)
        try {
            tryCompare(audio, "meterEnabled", true)
            win.visibility = Window.Minimized
            tryCompare(audio, "meterEnabled", false)
            win.visibility = Window.Windowed
            tryCompare(audio, "meterEnabled", true)
            win.visible = false
            tryCompare(audio, "meterEnabled", false)
            win.visible = true
            tryCompare(audio, "meterEnabled", true)
        } finally {
            page.destroy()
            win.destroy()
        }
    }

    function test_audioSettingsApplyDevicesOnSelection() {
        audio.masterVolume = 0.4
        audio.notificationVolume = 0.25
        audio.inputVolume = 1.5
        const page = load("AudioSettingsPage", { width: 600, height: 400 },
                          testCase.Window.contentItem)
        fuzzyCompare(child(page, "masterVolumeSlider").value, 0.4, 0.001)
        fuzzyCompare(child(page, "notificationVolumeSlider").value, 0.25, 0.001)
        fuzzyCompare(child(page, "inputVolumeSlider").value, 1.5, 0.001)
        compare(findChild(page, "applyAudioButton"), null)

        const input = child(page, "inputDeviceBox")
        const output = child(page, "outputDeviceBox")
        compare(input.currentValue, "default")
        input.forceActiveFocus()
        keyClick(Qt.Key_Down)
        compare(audio.lastInputDevice, "usb")
        tryCompare(audio, "inputDevice", "usb")
        compare(input.currentValue, "usb")
        compare(audio.deviceError, "")

        audio.outputDeviceSucceeds = false
        output.forceActiveFocus()
        keyClick(Qt.Key_Down)
        compare(audio.lastOutputDevice, "usb")
        tryVerify(() => child(page, "audioDeviceError").text.indexOf("USB Audio") !== -1)
        compare(output.currentValue, "default")
        compare(input.currentValue, "usb")

        audio.inputDevice = "default"
        compare(input.currentValue, "default")
        page.destroy()
    }

    function test_audioSettingsVolumesApplyOnMove() {
        const page = load("AudioSettingsPage", { width: 600, height: 400 })
        const microphone = child(page, "inputVolumeSlider")
        microphone.value = 1.8
        microphone.moved()
        fuzzyCompare(audio.inputVolume, 1.8, 0.001)
        const speaker = child(page, "masterVolumeSlider")
        speaker.value = 0.5
        speaker.moved()
        fuzzyCompare(audio.masterVolume, 0.5, 0.001)
        const notifications = child(page, "notificationVolumeSlider")
        compare(notifications.from, 0)
        compare(notifications.to, 1)
        notifications.value = 0.25
        notifications.moved()
        fuzzyCompare(audio.notificationVolume, 0.25, 0.001)
        fuzzyCompare(audio.masterVolume, 0.5, 0.001)
        fuzzyCompare(audio.inputVolume, 1.8, 0.001)
        notifications.value = 0
        notifications.moved()
        compare(audio.notificationVolume, 0)
        page.destroy()
    }

    function test_audioSettingsAdvancedSectionIsCollapsedByDefault() {
        const page = load("AudioSettingsPage", { width: 600, height: 700 },
                          testCase.Window.contentItem)
        const section = child(page, "advancedVoiceSettings")
        const noise = child(page, "noiseSuppressionBox")
        compare(section.expanded, false)
        verify(!noise.visible)
        section.expanded = true
        verify(noise.visible)
        verify(child(page, "inputSensitivityMeter").visible)
        verify(child(page, "echoCancellationSwitch").visible)
        verify(child(page, "autoGainControlSwitch").visible)
        page.destroy()
    }

    function test_audioSettingsMicTestShowsTheEnginesState() {
        const page = load("AudioSettingsPage", { width: 600, height: 700 },
                          testCase.Window.contentItem)
        const button = child(page, "micTestButton")
        const hint = child(page, "micTestHint")
        compare(button.text, "Mic Test")

        button.clicked()
        compare(audio.startTestCalls, 1)
        compare(audio.microphoneTest, App.MicrophoneTest.Starting)
        compare(button.enabled, false)
        tryCompare(audio, "microphoneTest", App.MicrophoneTest.On)
        compare(page.micTesting, true)
        compare(button.enabled, true)
        compare(button.text, "Stop Testing")

        button.clicked()
        compare(audio.stopTestCalls, 1)
        tryCompare(audio, "microphoneTest", App.MicrophoneTest.Off)
        compare(button.text, "Mic Test")

        button.clicked()
        tryCompare(audio, "microphoneTest", App.MicrophoneTest.On)
        page.visible = false
        compare(audio.stopTestCalls, 2)
        tryCompare(audio, "microphoneTest", App.MicrophoneTest.Off)
        page.visible = true

        audio.microphoneTestSucceeds = false
        button.clicked()
        tryCompare(audio, "microphoneTest", App.MicrophoneTest.Failed)
        compare(button.enabled, true)
        compare(button.text, "Mic Test")
        verify(hint.text.indexOf("Could not") === 0)

        audio.microphoneTestSucceeds = true
        button.clicked()
        tryCompare(audio, "microphoneTest", App.MicrophoneTest.On)
        verify(hint.text.indexOf("Could not") !== 0)
        audio.stopMicrophoneTest()
        tryCompare(audio, "microphoneTest", App.MicrophoneTest.Off)
        verify(hint.text.indexOf("Could not") !== 0)
        page.destroy()
    }

    function test_videoSettingsChooseTheWindowCaptureMethod() {
        const page = load("VideoSettingsPage", { width: 600, height: 400 })
        const method = child(page, "windowCaptureMethodBox")
        compare(method.currentValue, "wgc")
        const wgcHint = child(page, "windowCaptureMethodHint").text

        method.currentIndex = method.indexOfValue("gdi")
        method.activated(method.currentIndex)
        compare(media.windowCaptureMethod, "gdi")
        verify(child(page, "windowCaptureMethodHint").text !== wgcHint)

        media.windowCaptureMethod = "wgc"
        page.reset()
        compare(method.currentValue, "wgc")
        page.destroy()
    }

    function test_videoSettingsChoosesAndRemembersTheEncoder() {
        const page = load("VideoSettingsPage", { width: 600, height: 400 },
                          testCase.Window.contentItem)
        const box = child(page, "videoEncoderBox")
        verify(box.visible)
        compare(box.currentValue, "auto")
        box.activated(box.indexOfValue("nvenc:1"))
        compare(media.videoEncoder, "nvenc:1")
        compare(box.currentValue, "nvenc:1")
        box.activated(box.indexOfValue("mf:123"))
        compare(media.videoEncoder, "mf:123")
        media.videoEncoder = "software"
        compare(box.currentValue, "software")
        box.popup.open()
        tryVerify(() => box.popup.contentItem.itemAtIndex(4) !== null)
        compare(box.popup.contentItem.itemAtIndex(4).enabled, false)
        box.popup.close()
        page.destroy()
    }

    function test_streamEncoderChoiceIsIndependentOfVideoAcceleration() {
        const page = load("VideoSettingsPage", { width: 700, height: 650 }, testCase.Window.contentItem)
        const box = child(page, "screenEncoderBox")
        verify(box.visible)
        compare(box.currentValue, App.ScreenEncoder.Automatic)
        compare(box.currentText, "Auto")
        const hint = child(page, "screenEncoderHint")
        verify(hint.text.includes("AV1 (NVENC on supported NVIDIA GPUs), then HybridTile, then H.264"))
        verify(hint.text.includes("On the CPU, Auto uses AV1"))
        media.videoEncoder = "nvenc:1"
        compare(box.currentText, "Auto (NVENC)")
        box.activated(box.indexOfValue(App.ScreenEncoder.H264))
        compare(media.screenEncoder, App.ScreenEncoder.H264)
        compare(media.videoEncoder, "nvenc:1")
        box.activated(box.indexOfValue(App.ScreenEncoder.HybridTile))
        compare(media.screenEncoder, App.ScreenEncoder.HybridTile)
        verify(hint.text.includes("If the server does not support HybridTile, the stream uses H.264"))
        media.videoEncoder = "mf:123"
        compare(box.currentValue, App.ScreenEncoder.HybridTile)
        page.destroy()

        const reopened = load("VideoSettingsPage", { width: 700, height: 650 }, testCase.Window.contentItem)
        const restored = child(reopened, "screenEncoderBox")
        compare(restored.currentValue, App.ScreenEncoder.HybridTile)
        media.screenEncoder = App.ScreenEncoder.Automatic
        compare(restored.currentText, "Auto")
        compare(media.videoEncoder, "mf:123")
        reopened.destroy()
    }

    function test_streamEncoderWithoutH264KeepsAutoAndAv1Available() {
        media.screenH264Available = false
        const page = load("VideoSettingsPage", { width: 700, height: 650 }, testCase.Window.contentItem)
        const box = child(page, "screenEncoderBox")
        compare(box.count, 2)
        compare(box.currentValue, App.ScreenEncoder.Automatic)
        compare(box.indexOfValue(App.ScreenEncoder.H264), -1)
        compare(box.indexOfValue(App.ScreenEncoder.HybridTile), -1)
        box.forceActiveFocus()
        keyClick(Qt.Key_Down)
        compare(media.screenEncoder, App.ScreenEncoder.Av1)
        compare(box.currentText, "AV1")
        page.destroy()
    }

    function test_videoSettingsApplyBitrateModeAndFollowChanges() {
        const page = load("VideoSettingsPage", { width: 600, height: 400 },
                          testCase.Window.contentItem)
        const mode = child(page, "bitrateModeBox")
        compare(mode.currentValue, App.VideoBitrateMode.Static)
        compare(mode.currentIndex, 1)
        compare(mode.currentText, "Static")
        compare(mode.displayText, "Static")
        verify(mode.visible)
        const staticHint = child(page, "bitrateModeHint").text

        mode.activated(mode.indexOfValue(App.VideoBitrateMode.Adaptive))
        compare(media.bitrateMode, App.VideoBitrateMode.Adaptive)
        compare(mode.currentValue, App.VideoBitrateMode.Adaptive)
        compare(mode.currentText, "Adaptive")
        compare(mode.displayText, "Adaptive")
        verify(child(page, "bitrateModeHint").text !== staticHint)
        page.destroy()

        const reopened = load("VideoSettingsPage", { width: 600, height: 400 })
        compare(child(reopened, "bitrateModeBox").currentValue, App.VideoBitrateMode.Adaptive)
        compare(child(reopened, "bitrateModeBox").displayText, "Adaptive")
        media.bitrateMode = App.VideoBitrateMode.Static
        compare(child(reopened, "bitrateModeBox").currentValue, App.VideoBitrateMode.Static)
        compare(child(reopened, "bitrateModeBox").displayText, "Static")
        reopened.destroy()
    }

    function test_activityVideoSettingsApplyResolutionAndFps() {
        const page = load("VideoSettingsPage", { width: 700, height: 650 }, testCase.Window.contentItem);
        const resolution = child(page, "activityVideoResolutionBox");
        const fps = child(page, "activityVideoFpsBox");
        compare(fps.currentValue, 30);
        resolution.activated(3);
        compare(media.activityVideoResolution, Qt.size(1920, 1080));
        fps.activated(0);
        compare(media.activityVideoFps, 0);
        child(page, "activityVideoWidth").text = "800";
        child(page, "activityVideoHeight").text = "600";
        child(page, "applyActivityVideoSize").clicked();
        compare(media.activityVideoResolution, Qt.size(800, 600));
        child(page, "activityVideoWidth").text = "3840";
        child(page, "activityVideoHeight").text = "2160";
        verify(!child(page, "applyActivityVideoSize").enabled);
        page.destroy();
    }

    function test_videoSettingsDisableDynamicHoverPreviews() {
        const page = load("VideoSettingsPage", { width: 700, height: 650 },
                          testCase.Window.contentItem)
        const checkbox = child(page, "disableDynamicStreamPreviewCheckBox")
        compare(checkbox.checked, false)
        mouseClick(checkbox)
        compare(media.dynamicStreamPreviewDisabled, true)
        page.destroy()

        const reopened = load("VideoSettingsPage", { width: 700, height: 650 },
                              testCase.Window.contentItem)
        const remembered = child(reopened, "disableDynamicStreamPreviewCheckBox")
        compare(remembered.checked, true)
        media.dynamicStreamPreviewDisabled = false
        compare(remembered.checked, false)
        mouseClick(remembered)
        compare(media.dynamicStreamPreviewDisabled, true)
        reopened.destroy()
    }

    function test_generalSettingsKeepTheDisplaysOnOnlyWithTheComputerAwake() {
        const page = load("GeneralSettingsPage", { width: 700, height: 400 },
                          testCase.Window.contentItem)
        const system = child(page, "keepSystemAwakeCheckBox")
        const displays = child(page, "keepDisplaysOnCheckBox")
        if (Platform.isWeb) {
            verify(!system.visible)
            verify(displays.checked && displays.enabled)
            mouseClick(displays)
            compare(sleepBlocker.keepAwake, App.SleepBlocker.Off)
            compare(page.searchDefinition.displays.availability, App.SettingsSearchEntry.Available)
            mouseClick(displays)
            compare(sleepBlocker.keepAwake, App.SleepBlocker.SystemAndDisplays)
            page.destroy()
            return
        }
        verify(system.checked && displays.checked && displays.enabled)

        const displaysBottom = displays.mapToItem(page, 0, displays.height).y
        if (displaysBottom > page.height)
            page.contentItem.contentY += displaysBottom - page.height
        const displaysTop = displays.mapToItem(page, 0, 0).y
        verify(displaysTop >= 0 && displaysTop + displays.height <= page.height)

        mouseClick(displays)
        compare(sleepBlocker.keepAwake, App.SleepBlocker.System)
        verify(system.checked && !displays.checked)

        mouseClick(displays)
        compare(sleepBlocker.keepAwake, App.SleepBlocker.SystemAndDisplays)
        mouseClick(system)
        compare(sleepBlocker.keepAwake, App.SleepBlocker.Off)
        verify(!displays.checked && !displays.enabled)
        mouseClick(displays)
        compare(sleepBlocker.keepAwake, App.SleepBlocker.Off)

        mouseClick(system)
        compare(sleepBlocker.keepAwake, App.SleepBlocker.System)
        verify(displays.enabled && !displays.checked)
        sleepBlocker.keepAwake = App.SleepBlocker.SystemAndDisplays
        verify(displays.checked)
        page.destroy()
    }

    function test_generalSettingsControlsAutomaticChatMedia() {
        const page = load("GeneralSettingsPage", { width: 700, height: 700 },
                          testCase.Window.contentItem)
        const control = child(page, "autoPlayMediaSwitch")
        compare(control.checked, false)
        verify(control.Accessible.name !== "")
        mouseClick(control)
        compare(session.messages.autoPlayMedia, true)
        session.messages.autoPlayMedia = false
        compare(control.checked, false)
        page.destroy()
    }

    function test_generalSettingsMessageNotificationModesAndPosition() {
        const page = load("GeneralSettingsPage", { width: 700, height: 700 },
                          testCase.Window.contentItem)
        const mode = child(page, "messageNotificationModeBox")
        const corner = child(page, "notificationCornerBox")
        compare(mode.currentValue, App.Tray.All)
        verify(tray.notifications && corner.enabled)
        compare(corner.currentValue, App.Tray.BottomRight)

        mode.activated(mode.indexOfValue(App.Tray.Mentions))
        compare(tray.notificationMode, App.Tray.Mentions)
        verify(tray.notifications)
        corner.activated(corner.indexOfValue(App.Tray.TopLeft))
        compare(tray.corner, App.Tray.TopLeft)
        tray.corner = App.Tray.BottomLeft
        compare(corner.currentValue, App.Tray.BottomLeft)

        mode.activated(mode.indexOfValue(App.Tray.All))
        compare(tray.notificationMode, App.Tray.All)
        tray.notifications = true
        compare(tray.notificationMode, App.Tray.All)
        tray.notifications = false
        compare(tray.notificationMode, App.Tray.None)
        verify(!tray.notifications && corner.enabled)
        page.destroy()
    }

    function test_accountPageOffersOtherSavedAccounts() {
        authManager.accountSwitchingAvailable = true
        const current = profile.id
        const other = current + 1
        authManager.savedAccounts = [{ id: current, name: "Current" }, { id: other, name: "Other" }]
        const page = load("AccountSettingsPage", { profile: profile, width: 600, height: 700 },
                          testCase.Window.contentItem)
        try {
            const choice = child(page, "accountSwitcher")
            tryCompare(choice, "count", 1)
            compare(choice.textAt(0), "Other")
            choice.activated(0)
            compare(authManager.switchedAccountId(), other)
        } finally {
            page.destroy()
            authManager.savedAccounts = []
            authManager.accountSwitchingAvailable = false
        }
    }

    function test_accountAvatarFrameKeepsTheDetailsCardClear() {
        const previousCatalog = Theme.catalog
        const previousAppearance = Theme.appearance
        const previousPalette = Theme.paletteMode
        const previousScale = Theme.uiScale
        const previousFrame = profile.avatarFrame
        const asset = uiTestHarness.makeImage(128, 128, "transparent").toString()
        Theme.uiScale = 1.5
        Theme.paletteMode = "dark"
        Theme.appearance = Object.assign({}, previousAppearance, {simpleAppearance: false})
        Theme.catalog = Object.assign({}, previousCatalog, {avatarFrames: [
            {id: "asset-frame", color: "#bc9558", rings: 1, asset: {url: asset}},
            {id: "orbit-frame", color: "#bc9558", rings: 1, shape: "orbit"}
        ]})
        profile.avatarFrame = ""
        const page = load("AccountSettingsPage", {profile: profile, width: 900, height: 900}, testCase.Window.contentItem)
        try {
            const holder = child(page, "accountAvatarHolder")
            const details = child(page, "accountDetailsCard")
            compare(findChild(holder, "avatarFrameAsset"), null)
            tryCompare(holder, "height", Theme.dp(80))

            profile.avatarFrame = "asset-frame"
            const imageFrame = child(holder, "avatarFrameAsset")
            tryCompare(imageFrame, "status", Image.Ready)
            tryVerify(() => imageFrame.mapToItem(details, 0, imageFrame.height).y <= 1 - Theme.space8)
            verify(imageFrame.mapToItem(holder, 0, 0).x >= -1)

            profile.avatarFrame = "orbit-frame"
            const ornament = child(holder, "avatarOrnament")
            tryCompare(ornament, "visible", true)
            tryVerify(() => ornament.mapToItem(details, 0, ornament.height).y <= 1 - Theme.space8)
        } finally {
            page.destroy()
            profile.avatarFrame = previousFrame
            Theme.catalog = previousCatalog
            Theme.appearance = previousAppearance
            Theme.paletteMode = previousPalette
            Theme.uiScale = previousScale
        }
    }

    function test_accountPageSavesOnlyANewName() {
        profile.customDisplayName = "Neo"
        profile.displayName = "Neo"
        profile.email = "alice@example.test"
        const page = load("AccountSettingsPage", { profile: profile, width: 600, height: 700 },
                          testCase.Window.contentItem)
        child(page, "displayNameChangeButton").clicked()
        const field = child(page, "displayNameField")
        const save = child(page, "displayNameSaveButton")
        compare(field.maximumLength, 64)
        compare(field.text, "Neo")
        compare(save.enabled, false)
        field.text = "   "
        compare(save.enabled, false)
        field.text = " Trinity "
        compare(save.enabled, true)
        save.clicked()
        compare(profile.lastDisplayName, "Trinity")
        compare(profile.maskedEmail, "*****@example.test")
        page.destroy()
    }

    function test_accountPageCanVerifyEmailForPasswordRecovery() {
        profile.email = "unverified@example.test";
        const page = load("AccountSettingsPage", {profile: profile, width: 600, height: 700},
                          testCase.Window.contentItem);
        try {
            const changeEmail = child(page, "changeAccountEmailButton");
            const verifiedIcon = child(child(page, "accountEmailRow"), "valueStatusIcon");
            compare(changeEmail.text, "Add");
            verify(!verifiedIcon.visible);
            mouseClick(changeEmail);
            const dialog = child(page, "emailChangeDialog");
            tryCompare(dialog, "opened", true);
            compare(dialog.title, "Add an email address");
            const email = child(dialog, "accountEmailAddressField");
            const password = child(dialog, "accountEmailCurrentPasswordField");
            const sendCode = child(dialog, "requestAccountEmailVerificationButton");
            email.text = "alice@example.test";
            password.text = "current-password";
            sendCode.clicked();
            tryCompare(profile, "emailVerificationCodeRequested", true);
            const code = child(dialog, "accountEmailVerificationCodeField");
            const confirm = child(dialog, "confirmAccountEmailVerificationButton");
            tryCompare(email, "visible", false);
            tryCompare(password, "visible", false);
            compare(code.visible, true, "email code remains visible during cooldown");
            compare(code.enabled, true, "email code remains editable during cooldown");
            verify(confirm.visible);
            tryVerify(() => dialog.contentItem.contentHeight <= dialog.contentItem.availableHeight + 1,
                      5000, "the verification step fits without scrolling");
            compare(sendCode.enabled, false, "cooldown disables resend");
            compare(sendCode.text.indexOf("60") >= 0, true, "cooldown shows remaining seconds");
            code.text = "12345678";
            mouseClick(child(dialog, "emailVerificationBackButton"));
            tryCompare(email, "visible", true);
            tryCompare(password, "visible", true);
            tryCompare(code, "visible", false);
            compare(email.text, "alice@example.test");
            compare(sendCode.text, "Enter code");
            mouseClick(sendCode);
            tryCompare(code, "visible", true);
            compare(code.text, "12345678", "returning to the issued code preserves the input");
            profile.emailVerificationCooldownSeconds = 0;
            verify(sendCode.enabled, "resend becomes available when cooldown expires");
            verify(code.visible, "code entry stays available after cooldown expires");
            profile.holdEmailVerificationRequest = true;
            sendCode.clicked();
            tryCompare(profile, "accountSecurityPending", true);
            compare(code.text, "12345678", "resending keeps the entered code in place");
            verify(code.visible, "resending keeps the code stage visible");
            verify(code.enabled, "code entry remains available while a resend is pending");
            profile.completeEmailVerificationRequest();
            tryCompare(profile, "accountSecurityPending", false);
            compare(code.text, "12345678", "a resend response keeps the entered code in place");
            confirm.clicked();
            tryCompare(profile, "emailVerified", true);
            compare(profile.email, "alice@example.test");
            tryCompare(child(dialog, "accountEmailVerificationComplete"), "visible", true);
            verify(!sendCode.visible, "verification completion hides sending");
            verify(!confirm.visible);
            compare(password.text, "");
            compare(code.text, "");
            mouseClick(child(dialog, "dialogHeaderCloseButton"));
            tryCompare(dialog, "opened", false);
            tryCompare(password, "text", "");
            tryCompare(code, "text", "");
            tryCompare(dialog, "visible", false);
            verify(verifiedIcon.visible);
            compare(changeEmail.text, "Change email");
            mouseClick(changeEmail);
            tryCompare(dialog, "opened", true);
            compare(dialog.title, "Change email address");
            profile.emailVerificationCooldownSeconds = 0;
            password.text = "current-password";
            verify(!sendCode.enabled, "the same confirmed address cannot request another code");
        } finally {
            page.destroy();
        }
    }

    function test_accountPageShowsRecoveryCodeOnceAndClearsItOnClose() {
        const page = load("AccountSettingsPage", {profile: profile, width: 600, height: 700},
                          testCase.Window.contentItem);
        const clipboard = Qt.createQmlObject("import QtQuick; TextEdit { visible: false }", page);
        clipboard.paste();
        const previousClipboard = clipboard.text;
        try {
            mouseClick(child(page, "createAccountRecoveryCodeButton"));
            const dialog = child(page, "recoveryCodeDialog");
            tryCompare(dialog, "opened", true);
            const initialHeight = dialog.height;
            child(dialog, "recoveryCurrentPasswordField").text = "current-password";
            child(dialog, "issueRecoveryCodeButton").clicked();
            tryCompare(profile, "issuedRecoveryCode", "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
            const recoveryCode = child(dialog, "issuedRecoveryCodeDisplay");
            const copyButton = child(dialog, "copyRecoveryCodeButton");
            verify(recoveryCode.visible);
            tryVerify(() => dialog.height < initialHeight, 5000, "the issued code uses a compact dialog");
            compare(copyButton.height, recoveryCode.height);
            const copyButtonWidth = copyButton.width;
            mouseClick(recoveryCode);
            clipboard.text = "";
            clipboard.paste();
            compare(clipboard.text, profile.issuedRecoveryCode);
            compare(copyButton.text, "Copied");
            compare(copyButton.width, copyButtonWidth);
            tryCompare(copyButton, "text", "Copy", 5000);
            mouseClick(copyButton);
            compare(copyButton.text, "Copied");
            compare(copyButton.width, copyButtonWidth);
            mouseClick(child(dialog, "dialogHeaderCloseButton"));
            tryCompare(dialog, "opened", false);
            tryCompare(profile, "issuedRecoveryCode", "");
        } finally {
            clipboard.text = previousClipboard;
            clipboard.selectAll();
            clipboard.copy();
            page.destroy();
        }
    }

    function test_accountPasswordRequiresConfirmationAndClearsOnClose() {
        const page = load("AccountSettingsPage", { profile: profile, width: 600, height: 700 },
                          testCase.Window.contentItem)
        const dialog = child(page, "changePasswordDialog")
        child(page, "changePassword").clicked()
        tryCompare(dialog, "opened", true)
        const current = child(dialog, "currentPassword")
        const replacement = child(dialog, "newPassword")
        const confirmation = child(dialog, "confirmPassword")
        const save = child(dialog, "savePassword")
        verify(!save.enabled)
        current.text = "old-secret"
        replacement.text = "new-secret"
        confirmation.text = "does-not-match"
        verify(!save.enabled)
        confirmation.text = replacement.text
        verify(save.enabled)
        const saveWidth = save.width
        mouseClick(save)
        compare(profile.passwordChanges, 1)
        verify(!save.enabled && !confirmation.enabled)
        tryCompare(save, "text", "Saving…")
        compare(save.width, saveWidth, "the save button keeps its width while saving")
        profile.passwordChangePending = false
        profile.passwordChangeFailed("Incorrect password")
        compare(child(dialog, "passwordChangeError").text, "Incorrect password")
        mouseClick(save)
        compare(profile.passwordChanges, 2)
        profile.passwordChangePending = false
        profile.passwordChangeSucceeded()
        tryCompare(dialog, "visible", false)
        compare(current.text, "")
        compare(replacement.text, "")
        compare(confirmation.text, "")
        page.destroy()
    }

    function test_accountPageOffersOnlyConfiguredMembershipTags() {
        directory.servers = [
            { id: 41, name: "Fox Den", serverTag: "FOX", serverTagIcon: "star", serverTagColor: "#faa61a" },
            { id: 42, name: "No tag", serverTag: "", serverTagIcon: "", serverTagColor: "" },
            { id: 43, name: "Wolves", serverTag: "WOLF", serverTagIcon: "shield", serverTagColor: "#5865f2" }
        ];
        const page = load("AccountSettingsPage", {
            profile: profile,
            width: 600,
            height: 700
        }, testCase.Window.contentItem);
        const choice = child(page, "serverTagChoice");
        compare(choice.count, 3);
        compare(choice.currentIndex, 0);
        compare(choice.valueAt(1), 41);
        compare(choice.valueAt(2), 43);
        choice.activated(2);
        compare(profile.lastSelectedServerTagId, 43);
        compare(choice.currentIndex, 2);
        page.destroy();
    }

    function test_accountServerTagSavingDisablesChoiceWithoutStatusText() {
        directory.servers = [
            { id: 41, name: "Fox Den", serverTag: "FOX", serverTagIcon: "star", serverTagColor: "#faa61a" }
        ];
        profile.serverTagSaving = true;
        const page = load("AccountSettingsPage", {
            profile: profile,
            width: 600,
            height: 700
        }, testCase.Window.contentItem);
        const choice = child(page, "serverTagChoice");
        compare(choice.enabled, false, "the choice stays disabled during the save");
        compare(findChild(page, "searchReason-user.account.server-tag"), null, "there is no temporary saving status");

        profile.serverTagSaving = false;
        tryCompare(choice, "enabled", true);
        choice.activated(1);
        compare(profile.lastSelectedServerTagId, 41, "selection works again after the save completes");
        page.destroy();
    }

    function test_avatarCropSavesTheShownImage() {
        const page = load("AccountSettingsPage", { profile: profile, width: 600, height: 700 },
                          testCase.Window.contentItem)
        const dialog = child(page, "avatarCropDialog")
        dialog.open()
        tryCompare(dialog, "opened", true)
        const save = child(dialog, "avatarSaveButton")
        compare(save.enabled, false)

        dialog.initialUrl = uiTestHarness.makeImage(300, 200, "red").toString()
        tryCompare(save, "enabled", true)
        dialog.accept()
        compare(profile.uploadAvatarCalls, 1)

        dialog.open()
        tryCompare(dialog, "opened", true)
        dialog.selectImage(uiTestHarness.makeImage(300, 200, "blue"))
        tryCompare(save, "enabled", true)
        dialog.accept()
        compare(profile.uploadAvatarCalls, 2)
        tryCompare(dialog, "visible", false)
        compare(dialog.hasImage, false)
        compare(dialog.acceptEnabled, false)
        page.destroy()
    }

    function test_avatarCropZoomResetsOnReopen() {
        const dialog = load("AvatarCropDialog", {
            initialUrl: uiTestHarness.makeImage(400, 200, "red").toString()
        })
        const zoom = child(dialog, "avatarZoomSlider")
        const fitScale = 256 / 200
        dialog.open()
        tryCompare(dialog, "opened", true)
        fuzzyCompare(zoom.value, fitScale, 0.001)

        zoom.value = zoom.to
        dialog.close()
        tryCompare(dialog, "visible", false)
        dialog.open()
        tryCompare(dialog, "opened", true)
        fuzzyCompare(zoom.value, fitScale, 0.001)
        dialog.destroy()
    }

    function test_avatarCropZoomsAroundThePointerAndPans() {
        const dialog = load("AvatarCropDialog", {
            initialUrl: uiTestHarness.makeImage(400, 200, "red").toString()
        }, testCase.Window.contentItem)
        dialog.open()
        tryCompare(dialog, "opened", true)
        const zoom = child(dialog, "avatarZoomSlider")
        const area = child(dialog, "avatarCropArea")
        tryCompare(area, "enabled", true)
        const fitScale = 256 / 200
        const imageX = x => (x - area.width / 2 - dialog.offsetX) / dialog.cropScale
        const imageY = y => (y - area.height / 2 - dialog.offsetY) / dialog.cropScale

        const pointX = imageX(220)
        const pointY = imageY(120)
        mouseWheel(area, 220, 120, 0, 240)
        verify(zoom.value > fitScale * 1.4)
        fuzzyCompare(imageX(220), pointX, 0.01)
        fuzzyCompare(imageY(120), pointY, 0.01)

        const offsetX = dialog.offsetX
        mouseWheel(area, 160, 160, -30, 0)
        fuzzyCompare(dialog.offsetX, offsetX - 15, 0.01)
        mouseDrag(area, 160, 160, 40, 20)
        fuzzyCompare(dialog.offsetX, offsetX + 25, 1)

        area.panned(10000, 10000)
        fuzzyCompare(dialog.offsetX, (400 * zoom.value - 256) / 2, 0.01)
        fuzzyCompare(dialog.offsetY, (200 * zoom.value - 256) / 2, 0.01)

        mouseDoubleClickSequence(area, 160, 160)
        fuzzyCompare(zoom.value, fitScale, 0.001)
        compare([dialog.offsetX, dialog.offsetY], [0, 0])
        dialog.destroy()
    }

    function test_theAvatarPickerOffersEveryPictureTypeIncludingAnimatedOnes() {
        const dialog = load("AvatarCropDialog", {})
        const offered = child(dialog, "avatarFilePicker").nameFilters.join(" ")
        for (const type of ["*.png", "*.jpg", "*.jpeg", "*.gif"])
            verify(offered.includes(type), type + " is missing from: " + offered)
        dialog.destroy()
    }

    function test_updatePageShowsAllReleaseNotesAsMarkdown() {
        updateManager.track = "beta"
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const box = child(page, "updateNotesBox")
        const history = child(page, "releaseNotesList")
        compare(box.visible, false)
        compare(history.count, 0)

        updateManager.releaseNotes = [
            { version: "1.1.0", channel: "stable", notes: "## Changes\n\n- **one**\n- `two`" },
            { version: "1.1.0-rc.1", channel: "beta", notes: "- Beta changes" },
            { version: "1.0.0", channel: "stable", notes: "- Older changes" }
        ]
        tryCompare(history, "count", 3)
        compare(box.visible, true)
        for (let i = 0; i < history.count; ++i) {
            const entry = history.itemAt(i)
            const release = updateManager.releaseNotes[i]
            const heading = child(entry, "updateNotesHeading")
            const notes = child(entry, "updateNotes")
            compare(heading.visible, true)
            compare(heading.text, "Changes in version " + release.version
                    + (release.channel === "beta" ? " (beta)" : ""))
            compare(heading.textFormat, Text.PlainText)
            compare(notes.visible, true)
            compare(notes.text, release.notes)
            compare(notes.textFormat, Text.MarkdownText)
        }

        updateManager.releaseNotes = []
        tryCompare(history, "count", 0)
        compare(box.visible, false)
        page.destroy()
    }

    function test_updateHistorySurvivesDownloadsRechecksAndErrors() {
        updateManager.latestVersion = "1.1.0"
        updateManager.releaseNotes = [
            { version: "1.1.0", channel: "stable", notes: "- Latest changes" },
            { version: "1.0.0", channel: "stable", notes: "- Older changes" }
        ]
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const box = child(page, "updateNotesBox")
        const history = child(page, "releaseNotesList")

        for (const state of [App.UpdateState.Checking, App.UpdateState.UpToDate,
                             App.UpdateState.UpdateAvailable, App.UpdateState.Downloading,
                             App.UpdateState.Verifying, App.UpdateState.Extracting,
                             App.UpdateState.ReadyToApply, App.UpdateState.Applying,
                             App.UpdateState.Error]) {
            updateManager.latestVersion = ""
            updateManager.state = state
            compare(box.visible, true)
            compare(history.count, 2)
            compare(child(history.itemAt(0), "updateNotesHeading").text, "Changes in version 1.1.0")
            compare(child(history.itemAt(0), "updateNotes").text, "- Latest changes")
            compare(child(history.itemAt(1), "updateNotesHeading").text, "Changes in version 1.0.0")
            compare(child(history.itemAt(1), "updateNotes").text, "- Older changes")
        }
        page.destroy()
    }

    function test_updateControlsAppearAboveTheHistory() {
        updateManager.releaseNotes = [
            { version: "1.1.0", channel: "stable", notes: "- Latest changes" }
        ]
        const page = load("UpdateSettingsPage", { width: 600, height: 700 },
                          testCase.Window.contentItem)
        const notes = child(page, "updateNotesBox")
        const track = child(page, "updateTrackBox")
        const automatic = child(page, "automaticUpdatesCheckBox")
        compare(automatic.contentItem.color, Theme.textNormal)
        tryVerify(() => automatic.x >= track.x + track.width
                  && Math.abs(automatic.y + automatic.height / 2 - track.y - track.height / 2) <= 1)
        for (const name of ["updateTrackBox", "automaticUpdatesCheckBox", "releaseBox", "updateActionButton"]) {
            const control = child(page, name)
            tryVerify(() => control.mapToItem(page, 0, control.height).y <= notes.mapToItem(page, 0, 0).y,
                      5000, name + " appears above the patch notes")
        }
        page.destroy()
    }

    function test_checkForUpdatesAlsoRefreshesTheHistory() {
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const button = child(page, "updateActionButton")
        compare(button.text, "Check for updates")
        button.clicked()
        compare(updateManager.checkCount, 1)
        compare(updateManager.loadReleasesCount, 1)

        updateManager.latestVersion = "1.2.0"
        updateManager.state = App.UpdateState.UpdateAvailable
        compare(button.text, "Download 1.2.0")
        button.clicked()
        compare(updateManager.downloadCount, 1)
        page.destroy()
    }

    function test_selectingAReleaseDownloadsItThroughTheSharedAction() {
        updateManager.latestVersion = "1.2.0"
        updateManager.state = App.UpdateState.UpdateAvailable
        updateManager.releases = [
            { version: "1.1.0", channel: "stable", installed: false },
            { version: "1.0.0", channel: "stable", installed: true }
        ]
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const releases = child(page, "releaseBox")
        const action = child(page, "updateActionButton")

        compare(releases.currentText, "By update channel")
        compare(action.text, "Download 1.2.0")
        releases.currentIndex = 1
        releases.activated(1)
        compare(action.text, "Download 1.1.0")
        action.clicked()
        compare(updateManager.lastInstalled, "1.1.0@stable")
        compare(updateManager.downloadCount, 0)

        page.destroy()
    }

    function test_sharedUpdateActionUsesThePackageReadyToApply() {
        updateManager.releases = [
            { version: "1.1.0", channel: "stable", installed: false }
        ]
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const action = child(page, "updateActionButton")

        updateManager.canApply = true
        updateManager.state = App.UpdateState.ReadyToApply
        compare(action.enabled, true)
        action.clicked()
        compare(updateManager.applyCount, 1)
        compare(updateManager.lastInstalled, "")
        compare(updateManager.downloadCount, 0)

        updateManager.canApply = false
        updateManager.state = App.UpdateState.Downloading
        updateManager.busy = true
        verify(!action.enabled)
        page.destroy()
    }

    function test_releaseSelectionFollowsItsVersionAndChannel() {
        updateManager.track = "beta"
        updateManager.releases = [
            { version: "1.1.0", channel: "stable", installed: false },
            { version: "1.1.0-rc.1", channel: "beta", installed: false }
        ]
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const releases = child(page, "releaseBox")

        releases.currentIndex = 2
        releases.activated(2)
        compare(releases.currentText, "1.1.0-rc.1 (beta)")

        updateManager.releases = [
            { version: "1.1.0-rc.1", channel: "beta", installed: false },
            { version: "1.1.0", channel: "stable", installed: false }
        ]
        compare(releases.currentIndex, 1)
        compare(releases.currentText, "1.1.0-rc.1 (beta)")

        updateManager.releases = [
            { version: "1.1.0", channel: "stable", installed: false }
        ]
        compare(releases.currentIndex, 0)
        compare(releases.currentText, "By update channel")
        compare(page.selectedReleaseKey, "")
        page.destroy()
    }

    function test_updateActionAndProgressKeepTheirPositionDuringDownload() {
        const appearance = application.appearance
        const previousAppearance = Theme.appearance
        const previousValues = appearance.values
        const previousPalette = Theme.paletteMode
        const previousPaletteId = Theme.paletteId
        Theme.appearance = Qt.binding(() => appearance.values)
        Theme.paletteMode = "amoled"
        Theme.paletteId = "amoled"
        appearance.apply(Object.assign({}, appearance.values, {accent: "#000001"}))
        const directory = uiTestHarness.captureDirectory()
        let page = null
        try {
            page = load("UpdateSettingsPage", { width: 600, height: 650 },
                        testCase.Window.contentItem)
            const action = child(page, "updateActionButton")
            const progress = child(page, "updateDownloadProgress")
            const fill = child(page, "updateDownloadFill")
            waitForPolish(page)
            tryVerify(() => progress.width > 0 && progress.height > 0)
            testCase.Window.window.update()
            verify(waitForRendering(page))
            const actionPosition = action.mapToItem(page, 0, 0)
            const progressPosition = progress.mapToItem(page, 0, 0)
            if (directory)
                grabImage(page).save(directory + "/updates-default.png")

            updateManager.latestVersion = "1.2.0"
            updateManager.downloadProgress = 0.48
            updateManager.state = App.UpdateState.Downloading
            updateManager.busy = true
            tryVerify(() => action.text.includes("48%"))
            waitForPolish(page)
            tryVerify(() => fill.width > 0 && progress.opacity > 0)
            testCase.Window.window.update()
            verify(waitForRendering(progress))
            const downloadingActionPosition = action.mapToItem(page, 0, 0)
            const downloadingProgressPosition = progress.mapToItem(page, 0, 0)
            compare(downloadingActionPosition.x, actionPosition.x)
            compare(downloadingActionPosition.y, actionPosition.y)
            compare(downloadingProgressPosition.x, progressPosition.x)
            compare(downloadingProgressPosition.y, progressPosition.y)
            fuzzyCompare(fill.width, progress.width * 0.48, 0.5)

            const fillLight = Theme.luminance(fill.color)
            const trackLight = Theme.luminance(progress.color)
            verify((Math.max(fillLight, trackLight) + 0.05) / (Math.min(fillLight, trackLight) + 0.05) >= 3,
                   "The fill is distinguishable from the track with a nearly black accent")
            const image = grabImage(page)
            if (directory)
                image.save(directory + "/updates-downloading-48.png")
            const progressPixel = fraction => {
                const point = progress.mapToItem(page, progress.width * fraction, progress.height / 2)
                return image.pixel(Math.floor(point.x * image.width / page.width), Math.floor(point.y * image.height / page.height))
            }
            const pixel = progressPixel(0.24)
            const remainder = progressPixel(0.75)
            const filledLight = Theme.luminance(pixel)
            const remainingLight = Theme.luminance(remainder)
            verify((Math.max(filledLight, remainingLight) + 0.05) / (Math.min(filledLight, remainingLight) + 0.05) >= 3,
                   "The rendered fill (" + pixel + ") contrasts with the remaining track (" + remainder + ")")

            updateManager.downloadProgress = 0.72
            tryVerify(() => action.text.includes("72%"))
            waitForPolish(page)
            fuzzyCompare(fill.width, progress.width * 0.72, 0.5)
            if (directory)
                grabImage(page).save(directory + "/updates-downloading-72.png")
        } finally {
            if (page)
                page.destroy()
            appearance.apply(previousValues)
            Theme.appearance = previousAppearance
            Theme.paletteMode = previousPalette
            Theme.paletteId = previousPaletteId
        }
    }

    function test_updateControlsStackAndStayInsideANarrowPage() {
        const page = load("UpdateSettingsPage", { width: 340, height: 620 },
                          testCase.Window.contentItem)
        const track = child(page, "updateTrackBox")
        const automatic = child(page, "automaticUpdatesCheckBox")
        const releases = child(page, "releaseBox")
        const action = child(page, "updateActionButton")
        const progress = child(page, "updateDownloadProgress")
        const releasesPosition = releases.mapToItem(page, 0, 0)
        const actionPosition = action.mapToItem(page, 0, 0)
        const progressPosition = progress.mapToItem(page, 0, 0)

        tryVerify(() => automatic.x === track.x && automatic.y >= track.y + track.height)
        verify(actionPosition.y >= releasesPosition.y + releases.height)
        for (const item of [track, automatic, releases, action, progress]) {
            const position = item.mapToItem(page, 0, 0)
            verify(position.x >= 0 && position.x + item.width <= page.width)
        }
        verify(progressPosition.y >= actionPosition.y + action.height)
        page.destroy()
    }

    function test_advancedDiagnosticsDefaultOnAndToggleIndependently() {
        const page = load("UpdateSettingsPage", { width: 600, height: 700 }, testCase.Window.contentItem)
        const toggle = child(page, "telemetryEnabledSwitch")
        const media = child(page, "mediaTelemetryEnabledSwitch")
        const infoButtons = [child(page, "telemetryInfo"), child(page, "mediaTelemetryInfo")]
        const controls = [toggle, media, ...infoButtons]
        for (const control of controls)
            verify(!control.visible)
        logExporter.telemetryAvailable = true
        for (const control of controls)
            tryCompare(control, "visible", true)
        waitForPolish(page)
        verify(waitForRendering(page))
        verify(toggle.checked)
        verify(media.checked)
        for (const button of infoButtons) {
            const tip = child(button, button.objectName + "Tip")
            mouseClick(button)
            tryCompare(tip, "visible", true)
            verify(tip.text.length > 0)
            keyClick(Qt.Key_Escape)
            tryCompare(tip, "visible", false)
            verify(toggle.checked && media.checked)
            verify(logExporter.telemetryEnabled && logExporter.mediaTelemetryEnabled)
        }
        for (const enabled of [false, true]) {
            toggle.toggle()
            toggle.toggled()
            compare(logExporter.telemetryEnabled, enabled)
            compare(logExporter.mediaTelemetryEnabled, !enabled)
            media.toggle()
            media.toggled()
            compare(logExporter.mediaTelemetryEnabled, enabled)
            compare(logExporter.telemetryEnabled, enabled)
        }
        compare(logExporter.sendCount, 0)
        page.destroy()
    }

    function test_advancedSendsDescriptionAndOnlyClearsItOnSuccess() {
        const page = load("UpdateSettingsPage", { width: 600, height: 700 }, testCase.Window.contentItem)
        const description = child(page, "logProblemDescription")
        const send = child(page, "sendLogsButton")
        const exportButton = child(page, "exportLogsButton")
        description.text = "Audio stopped"
        send.clicked()
        compare(logExporter.sendCount, 1)
        compare(logExporter.sentDescription, "Audio stopped")
        verify(!send.enabled && !exportButton.enabled && !description.enabled)
        verify(!child(page, "saveLogsDialog").visible)
        logExporter.finishSend(false)
        compare(description.text, "Audio stopped")
        verify(send.enabled && exportButton.enabled)
        send.clicked()
        logExporter.finishSend(true)
        compare(description.text, "")
        send.clicked()
        compare(logExporter.sentDescription, "")
        page.destroy()
    }

    function test_logDescriptionScrollsAndButtonsFitOnNarrowScreens() {
        const page = load("UpdateSettingsPage", { width: 340, height: 700 }, testCase.Window.contentItem)
        const description = child(page, "logProblemDescription")
        const scroll = child(page, "logProblemScroll")
        description.text = "<b>not markup</b>\n".repeat(30)
        compare(description.textFormat, TextEdit.PlainText)
        tryVerify(() => scroll.contentHeight > scroll.height)
        verify(scroll.clip)
        for (const name of ["sendLogsButton", "exportLogsButton"]) {
            const button = child(page, name)
            const point = button.mapToItem(page, 0, 0)
            verify(point.x >= 0 && point.x + button.width <= page.width)
        }
        page.destroy()
    }

    function test_advancedExportsLogsBeforeOpeningSaveDialog() {
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const button = child(page, "exportLogsButton")
        const dialog = child(page, "saveLogsDialog")
        compare(dialog.fileMode, FileDialog.SaveFile)
        compare(dialog.defaultSuffix, "zip")
        compare(dialog.options & FileDialog.DontUseNativeDialog, 0)
        verify(!dialog.visible)
        button.clicked()
        compare(logExporter.prepareCount, 1)
        compare(button.enabled, false)
        verify(!dialog.visible)
        logExporter.ready()
        tryCompare(dialog, "visible", true)
        compare(dialog.selectedFile, logExporter.suggestedFile)
        dialog.reject()
        tryCompare(dialog, "visible", false)
        testCase.Window.window.requestActivate()
        tryCompare(testCase.Window.window, "active", true)
        compare(logExporter.discardCount, 1)
        compare(button.enabled, true)
        page.destroy()
    }

    function test_advancedShowsExportFailureAsPlainText() {
        logExporter.failed = true
        logExporter.statusText = "Could not save <logs>"
        const page = load("UpdateSettingsPage", { width: 600, height: 500 })
        const status = child(page, "logExportStatus")
        compare(status.text, "Could not save <logs>")
        compare(status.textFormat, Text.PlainText)
        verify(Qt.colorEqual(status.color, Theme.dangerText))
        page.destroy()
    }

    function test_hidingAdvancedCancelsPreparationAndIgnoresLateReady() {
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const button = child(page, "exportLogsButton")
        const dialog = child(page, "saveLogsDialog")
        button.clicked()
        const discarded = logExporter.discardCount
        page.visible = false
        compare(logExporter.discardCount, discarded + 1)
        logExporter.ready()
        verify(!dialog.visible)
        page.destroy()
    }

    function test_advancedPassesTheSelectedSaveLocationToExporter() {
        const page = load("UpdateSettingsPage", { width: 600, height: 500 })
        const dialog = child(page, "saveLogsDialog")
        const destination = "file:///tmp/driscord-selected-logs.zip"
        dialog.selectedFile = destination
        dialog.accepted()
        compare(logExporter.savedFile.toString(), destination)
        page.destroy()
    }

    function test_updatePagePicksAChannelAndABuild() {
        updateManager.releases = [
            { version: "1.1.0", channel: "stable", installed: false },
            { version: "1.1.0-rc.1", channel: "beta", installed: false },
            { version: "1.0.0", channel: "stable", installed: true }
        ]
        updateManager.releaseNotes = [
            { version: "1.1.0", channel: "stable", notes: "- Stable changes" },
            { version: "1.1.0-rc.1", channel: "beta", notes: "- Beta changes" },
            { version: "1.0.0", channel: "stable", notes: "- Older changes" }
        ]
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const releases = child(page, "releaseBox")
        const history = child(page, "releaseNotesList")
        compare(releases.count, 3)
        compare(releases.currentText, "By update channel")
        compare(history.count, 2)
        compare(child(history.itemAt(0), "updateNotes").text, "- Stable changes")
        compare(child(history.itemAt(1), "updateNotes").text, "- Older changes")
        const install = child(page, "updateActionButton")
        compare(install.text, "Check for updates")
        verify(install.enabled)
        releases.currentIndex = 1
        releases.activated(1)
        compare(install.text, "Download 1.1.0")
        install.clicked()
        compare(updateManager.lastInstalled, "1.1.0@stable")

        const installedIndex = releases.indexOfValue("1.0.0@stable")
        verify(installedIndex >= 0)
        releases.currentIndex = installedIndex
        releases.activated(installedIndex)
        compare(releases.currentText, "1.0.0 - installed")
        compare(install.enabled, false)

        const track = child(page, "updateTrackBox")
        track.currentIndex = 1
        track.activated(1)
        compare(updateManager.track, "beta")
        compare(releases.count, 4)
        compare(history.count, 3)
        releases.currentIndex = 2
        releases.activated(2)
        compare(releases.currentText, "1.1.0-rc.1 (beta)")

        track.currentIndex = 0
        track.activated(0)
        compare(updateManager.track, "stable")
        compare(releases.count, 3)
        compare(releases.currentIndex, 0)
        compare(page.selectedReleaseKey, "")
        compare(history.count, 2)
        page.destroy()
    }

    function test_selectingABuildKeepsAllNotesAndDoesNotFetchThem() {
        updateManager.track = "beta"
        updateManager.latestVersion = "1.1.0"
        updateManager.releaseNotes = [
            { version: "1.1.0", channel: "stable", notes: "- Latest changes" },
            { version: "1.1.0-rc.1", channel: "beta", notes: "- Beta changes" }
        ]
        updateManager.releases = [
            { version: "1.1.0", channel: "stable", installed: false },
            { version: "1.1.0-rc.1", channel: "beta", installed: false },
            { version: "1.0.0", channel: "stable", installed: true }
        ]
        const page = load("UpdateSettingsPage", { width: 600, height: 500 },
                          testCase.Window.contentItem)
        const releases = child(page, "releaseBox")
        const history = child(page, "releaseNotesList")
        compare(releases.currentIndex, 0)

        updateManager.state = App.UpdateState.Downloading
        updateManager.busy = true
        verify(releases.enabled)
        compare(child(page, "updateActionButton").enabled, false)
        releases.currentIndex = 2
        releases.activated(2)
        compare(updateManager.lastNotesRequested, "")
        compare(updateManager.lastInstalled, "")
        compare(history.count, 2)
        compare(child(history.itemAt(0), "updateNotes").text, "- Latest changes")
        compare(child(history.itemAt(1), "updateNotes").text, "- Beta changes")

        updateManager.releaseNotes = [
            { version: "1.1.0", channel: "stable", notes: "- Latest changes" },
            { version: "1.1.0-rc.1", channel: "beta", notes: "- Beta changes" },
            { version: "1.0.0", channel: "stable", notes: "- Older changes" }
        ]
        tryCompare(history, "count", 3)
        compare(releases.currentIndex, 2)
        compare(child(history.itemAt(0), "updateNotes").text, "- Latest changes")
        compare(child(history.itemAt(1), "updateNotes").text, "- Beta changes")
        compare(child(history.itemAt(2), "updateNotes").text, "- Older changes")
        compare(updateManager.latestVersion, "1.1.0")
        compare(updateManager.state, App.UpdateState.Downloading)

        updateManager.state = App.UpdateState.UpdateAvailable
        updateManager.busy = false
        compare(releases.currentIndex, 2)
        compare(child(page, "updateActionButton").text, "Download 1.1.0-rc.1")
        child(page, "updateActionButton").clicked()
        compare(updateManager.lastInstalled, "1.1.0-rc.1@beta")
        compare(updateManager.lastNotesRequested, "")
        compare(history.count, 3)
        page.destroy()
    }


    function keybindRows(page) {
        const found = []
        const collect = (item) => {
            if (item.objectName === "keybindRow")
                found.push(item)
            for (let i = 0; i < item.children.length; ++i)
                collect(item.children[i])
        }
        collect(page)
        return found
    }

    function test_keybindsRecordANewShortcut() {
        const settings = load("SettingsDialog", { profile: profile })
        settings.openKeybinds()
        tryCompare(settings, "opened", true)
        const page = child(settings, "keybindsSettingsPage")
        tryVerify(() => keybindRows(page).length === 10)
        const help = child(page, "keybindsHelpText")
        if (keybinds.globalShortcutsSupported)
            verify(help.text.startsWith("On Windows,"))
        else
            verify(help.text.indexOf("window is focused") !== -1)
        const mute = keybindRows(page)[0]
        compare(mute.action, App.Keybinds.ToggleMute)
        compare(mute.keys, ["Ctrl", "Shift", "M"])
        compare(mute.customized, false)

        mouseClick(child(mute, "keybindRecorder"))
        compare(page.recordingAction, App.Keybinds.ToggleMute)
        keyClick(Qt.Key_Control, Qt.ControlModifier)
        compare(page.recordingAction, App.Keybinds.ToggleMute, "a lone modifier keeps recording")
        keyClick(Qt.Key_F8, Qt.AltModifier)
        compare(page.recordingAction, -1)
        compare(mute.keys, ["Alt", "F8"])
        compare(mute.customized, true)

        mouseClick(child(mute, "keybindRecorder"))
        keyClick(Qt.Key_Escape)
        compare(page.recordingAction, -1)
        compare(mute.keys, ["Alt", "F8"], "Escape cancels")

        mouseClick(child(mute, "keybindResetButton"))
        compare(mute.keys, ["Ctrl", "Shift", "M"])
        mouseClick(child(mute, "keybindClearButton"))
        compare(mute.keys, [])
        mouseClick(child(settings, "keybindsResetAllButton"))
        tryVerify(() => keybindRows(page).length === 10 && keybindRows(page)[0].keys.length === 3)
        settings.currentPage = 0
        tryCompare(child(settings, "keybindsResetAllButton"), "visible", false)
        mouseClick(child(settings, "settingsCloseButton"))
        tryCompare(settings, "visible", false)
        settings.destroy()
    }

    function test_keybindsRecordAMouseButton() {
        const settings = load("SettingsDialog", { profile: profile })
        settings.openKeybinds()
        tryCompare(settings, "opened", true)
        const page = child(settings, "keybindsSettingsPage")
        const mute = keybindRows(page)[0]
        const recorder = child(mute, "keybindRecorder")
        mouseClick(recorder)
        compare(page.recordingAction, App.Keybinds.ToggleMute)
        mouseClick(recorder, recorder.width / 2, recorder.height / 2, Qt.BackButton, Qt.ControlModifier)
        compare(page.recordingAction, -1)
        compare(mute.keys, ["Ctrl", "Mouse 4"])
        settings.close()
        settings.destroy()
    }

    function test_escapeWhileRecordingKeepsTheSettingsOpen() {
        const settings = load("SettingsDialog", { profile: profile })
        settings.openKeybinds()
        tryCompare(settings, "opened", true)
        const rows = keybindRows(settings.contentItem)
        verify(rows.length === 10)
        mouseClick(child(rows[1], "keybindRecorder"))
        keyClick(Qt.Key_Escape)
        wait(50)
        compare(settings.visible, true)
        keyClick(Qt.Key_Escape)
        tryCompare(settings, "visible", false)
        settings.destroy()
    }

    function test_accountPageListsBlockedUsersAndUnblocks() {
        const page = load("AccountSettingsPage", { profile: profile, width: 600, height: 700 },
                          testCase.Window.contentItem)
        const empty = child(page, "blockedUsersEmpty")
        compare(empty.visible, true)
        session.messages.fillBlockedUsers([
            { id: 4, displayName: "<b>Eve</b>", username: "eve" },
            { id: 5, displayName: "Mal", username: "mal" }
        ])
        compare(empty.visible, false)
        const list = child(page, "blockedUsersList")
        compare(list.count, 2)
        const button = findChild(list.itemAt(0), "unblockUserButton")
        verify(button !== null)
        button.clicked()
        compare(session.messages.callsTo("unblock").length, 1)
        compare(session.messages.callsTo("unblock")[0][0], 4)
        page.destroy()
    }

    function test_accountPageShowsTheTelegramLinkAndUnlinksIt() {
        profile.telegramLinked = false
        const before = profile.telegramRefreshes
        const page = load("AccountSettingsPage", { profile: profile, width: 600, height: 700 },
                          testCase.Window.contentItem)
        verify(profile.telegramRefreshes > before)
        compare(child(page, "telegramHint").visible, true)
        compare(child(page, "telegramHint").text.indexOf("/login") >= 0, true)
        compare(child(page, "telegramUnlinkButton").visible, false)

        profile.telegramUsername = "<b>neo</b>"
        profile.telegramLinkedAt = "10/16/26"
        profile.telegramLinked = true
        compare(child(page, "telegramHint").visible, false)
        const text = child(page, "telegramLinkedText")
        compare(text.textFormat, Text.PlainText)
        compare(text.text.indexOf("@<b>neo</b>") === 0, true)
        compare(text.text.indexOf("10/16/26") > 0, true)
        const unlink = child(page, "telegramUnlinkButton")
        compare(unlink.visible, true)
        unlink.clicked()
        compare(profile.telegramUnlinks, 1)
        page.destroy()
    }

    function test_themeSwitchPropagatesWindowPaletteOnce() {
        const previousValues = Object.assign({}, application.appearance.values);
        const window = load("Main", {}, null);
        let paletteChanges = 0;
        let revisionChanges = 0;
        const onPaletteChanged = () => { paletteChanges += 1; };
        const onRevisionChanged = () => { revisionChanges += 1; };
        window.paletteChanged.connect(onPaletteChanged);
        Theme.paletteRevisionChanged.connect(onRevisionChanged);
        try {
            const checkAllRoles = () => {
                const expected = {
                    window: Theme.popup,
                    windowText: Theme.textNormal,
                    base: Theme.bgTertiary,
                    alternateBase: Theme.bgSecondary,
                    text: Theme.textNormal,
                    placeholderText: Theme.textDim,
                    button: Theme.neutral,
                    buttonText: Theme.textStrong,
                    brightText: Theme.textOnAccent,
                    light: Theme.neutralHover,
                    midlight: Theme.bgSelected,
                    mid: Theme.divider,
                    dark: Theme.popupBorder,
                    shadow: Theme.bgDeepest,
                    highlight: Theme.brand,
                    highlightedText: Theme.textOnAccent,
                    accent: Theme.brand,
                    toolTipBase: Theme.popup,
                    toolTipText: Theme.textStrong,
                    link: Theme.link,
                    linkVisited: Theme.link
                };
                for (const role in expected)
                    verify(Qt.colorEqual(window.palette[role], expected[role]), role + ": " + window.palette[role] + " != " + expected[role]);
            };
            checkAllRoles();

            paletteChanges = 0;
            revisionChanges = 0;
            application.appearance.apply(Object.assign({}, application.appearance.defaults(), { mode: "light" }));
            compare(revisionChanges, 1, "Theme must resolve palette once per switch");
            compare(paletteChanges, 1, "ApplicationWindow palette must propagate in a single pass");
            checkAllRoles();

            paletteChanges = 0;
            revisionChanges = 0;
            application.appearance.apply(Object.assign({}, application.appearance.defaults(), { mode: "dark", accent: "#e91e63" }));
            compare(revisionChanges, 1, "Custom accent switch must resolve once");
            compare(paletteChanges, 1, "Custom accent switch must propagate palette once");
            checkAllRoles();

            paletteChanges = 0;
            revisionChanges = 0;
            application.appearance.apply(Object.assign({}, application.appearance.values, { compactLayout: true, chatTextScale: 1.2 }));
            compare(revisionChanges, 0, "Non-color appearance updates must not trigger palette rebuild");
            compare(paletteChanges, 0, "Non-color appearance updates must not propagate window palette");
        } finally {
            window.paletteChanged.disconnect(onPaletteChanged);
            Theme.paletteRevisionChanged.disconnect(onRevisionChanged);
            application.appearance.apply(previousValues);
            window.close();
            window.destroy();
        }
    }

    function test_themeSwitchSuppressesButtonColorAnimations() {
        const saved = Theme.captureAppearanceState();
        const button = load("DiscordButton", { text: "Apply", variant: "neutral" }, testCase.Window.contentItem);
        const iconBtn = load("IconButton", { restColor: Theme.neutral }, testCase.Window.contentItem);
        iconBtn.restColor = Qt.binding(() => Theme.neutral);
        try {
            Theme.applyAppearance(Object.assign({}, saved.appearance, { reducedMotion: false }), "dark", "dark");
            tryCompare(Theme, "themeTransitioning", false);
            compare(Theme.reducedMotion, false);
            verify(Qt.colorEqual(button.background.color, Theme.neutral));
            verify(Qt.colorEqual(iconBtn.background.color, Theme.neutral));

            Theme.applyAppearance(Object.assign({}, saved.appearance, { reducedMotion: false }), "light", "light");
            compare(Theme.themeTransitioning, true, "themeTransitioning must suppress ColorAnimation during switch");
            verify(Qt.colorEqual(button.background.color, Theme.neutral), "DiscordButton must snap immediately on theme switch");
            verify(Qt.colorEqual(iconBtn.background.color, Theme.neutral), "IconButton must snap immediately on theme switch");
            tryCompare(Theme, "themeTransitioning", false);
        } finally {
            button.destroy();
            iconBtn.destroy();
            Theme.restoreAppearanceState(saved);
        }
    }

    function test_settingsDialogUnloadsDeferredPagesAfterGracePeriod() {
        const settings = load("SettingsDialog", {
            profile: profile,
            mobile: false,
            deferContent: true,
            unloadDelayMs: 60
        });
        try {
            compare(settings.contentLoaded, false);
            compare(findChild(settings, "appearanceAccent"), null);

            settings.open();
            tryCompare(settings, "opened", true);
            compare(settings.contentLoaded, true);
            settings.currentPage = settings.sectionIds.indexOf("appearance");
            tryVerify(() => findChild(settings, "appearanceAccent") !== null);

            // Immediate close and reopen within the grace window keeps pages resident.
            settings.close();
            tryCompare(settings, "visible", false);
            settings.open();
            tryCompare(settings, "opened", true);
            compare(settings.contentLoaded, true);
            verify(findChild(settings, "appearanceAccent") !== null);

            // Staying closed past unloadDelayMs destroys loaded pages and frees them.
            settings.close();
            tryCompare(settings, "visible", false);
            tryCompare(settings, "contentLoaded", false);
            compare(findChild(settings, "appearanceAccent"), null);

            // Reopening after unload reloads the selected page synchronously.
            settings.open();
            tryCompare(settings, "opened", true);
            compare(settings.contentLoaded, true);
            verify(findChild(settings, "appearanceAccent") !== null);
            verify(findChild(settings, "appearanceAccent").visible);
        } finally {
            settings.close();
            settings.destroy();
        }
    }
}
