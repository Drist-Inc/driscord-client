pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQml.Models
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "SettingsSearch"

    function test_permanentSearchCaption_data() {
        const rows = [];
        for (const language of ["en", "ru"])
            for (const scale of [0.8, 1, 1.5])
                for (const host of ["user", "server", "channel"])
                    for (const layout of [{name: "desktop", width: 1400, height: 1000, mobile: false},
                            {name: "minimum", width: 1061, height: 500, mobile: false},
                            {name: "compact", width: 460, height: 640, mobile: false},
                            {name: "mobile", width: 360, height: 640, mobile: true}])
                        rows.push({tag: language + "-" + Math.round(scale * 100) + "-" + host + "-" + layout.name,
                            language: language, scale: scale, host: host, layout: layout});
        return rows;
    }

    function assertSearchCaption(dialog, state) {
        const input = child(dialog, "settingsSearchInput");
        const caption = visibleText(dialog.contentItem, input.Accessible.name);
        verify(caption !== null, state + ": persistent visible search caption");
        for (const item of [caption, input]) {
            const point = item.mapToItem(dialog.contentItem.parent, 0, 0);
            verify(item.width > 0 && item.height > 0 && point.x >= -1 && point.y >= -1
                && point.x + item.width <= dialog.width + 1 && point.y + item.height <= dialog.height + 1,
                state + ": caption/input fully inside dialog");
        }
        compare(caption.font.pixelSize, Theme.fontMd);
        compare(caption.textFormat, Text.PlainText);
        verify(!caption.truncated, state + ": permanent caption is legible");
    }

    function test_permanentSearchCaption(data) {
        failOnWarning(/.*/);
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        let dialog;
        let observedDialog;
        let firstFrame;
        const observeFrame = () => {
            if (firstFrame || !observedDialog || !observedDialog.visible || observedDialog.opacity <= 0)
                return;
            const caption = findChild(observedDialog, "settingsSearchCaption");
            const input = findChild(observedDialog, "settingsSearchInput");
            firstFrame = {captionVisible: caption !== null && caption.visible && caption.width >= caption.implicitWidth && caption.height > 0,
                inputVisible: input !== null && input.visible && input.width > 0 && input.height > 0,
                opacity: observedDialog.opacity};
        };
        window.frameSwapped.connect(observeFrame);
        try {
            window.width = data.layout.width;
            window.height = data.layout.height;
            Theme.uiScale = data.scale;
            languageSettings.language = data.language;
            dialog = data.host === "user" ? userSettings({mobile: data.layout.mobile,
                    width: Math.min(920, data.layout.width), height: Math.min(640, data.layout.height)}, candidate => { observedDialog = candidate; })
                : data.host === "server" ? serverSettings({mobile: data.layout.mobile}, candidate => { observedDialog = candidate; })
                : channelSettings({mobile: data.layout.mobile}, undefined, candidate => { observedDialog = candidate; });
            verify(firstFrame !== undefined && firstFrame.captionVisible && firstFrame.inputVisible,
                "caption and input exist in the first rendered frame with nonzero popup opacity");
            console.info("SETTINGS_SEARCH_FIRST_FRAME", data.tag, JSON.stringify(firstFrame));
            assertSearchCaption(dialog, "empty");
            const key = data.host === "user" ? "user.audio.input-device"
                : data.host === "server" ? "server.overview.name" : "channel.general.name";
            dialog.searchModel.query = dialog.searchModel.entry(key).title;
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            assertSearchCaption(dialog, "filled results");
            dialog.searchSession.activate(key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            assertSearchCaption(dialog, "destination");
            const marker = dialog.searchSession.anchors[key];
            const captures = uiTestHarness.captureDirectory();
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/caption-destination-" + data.tag + ".png");
            assertInViewport(marker.targetItem, marker.viewport, "full labelled destination " + data.tag);
            const back = child(dialog, "settingsSearchBack");
            verify(back.visible && back.enabled);
            mouseClick(back, back.width / 2, back.height / 2);
            compare(dialog.searchSession.mode, SettingsSearchSession.Results);
            assertSearchCaption(dialog, "returned results");
            if (data.host !== "user") {
                const targetKey = data.host === "server" ? "server.roles.permission/view_channel" : "channel.permissions/view_channel";
                dialog.searchModel.query = dialog.searchModel.entry(targetKey).title;
                dialog.searchSession.activate(targetKey);
                compare(dialog.searchSession.mode, SettingsSearchSession.ChoosingTarget);
                assertSearchCaption(dialog, "target picker");
                if (data.host === "channel") {
                    child(dialog, "channelOverwriteTarget").popup.close();
                } else {
                    verify(dialog.searchSession.handleEscape());
                }
                compare(dialog.searchSession.mode, SettingsSearchSession.Results);
            }
            console.info("SETTINGS_SEARCH_CAPTION", data.tag, "PASS", "window=" + window.width + "x" + window.height,
                "dialog=" + dialog.width + "x" + dialog.height, "compact=" + dialog.compactLayout);
        } finally {
            window.frameSwapped.disconnect(observeFrame);
            if (dialog)
                dialog.close();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function visibleText(root, text) {
        if (root.text !== undefined && root.text === text && root.visible)
            return root;
        for (const item of root.children ?? []) {
            const found = visibleText(item, text);
            if (found)
                return found;
        }
        return null;
    }

    function stateEvidence(data, dialog, state, details) {
        const captures = uiTestHarness.captureDirectory();
        const hostWindow = dialog.contentItem.Window.window;
        const file = "state-" + data.tag + "-" + state + ".png";
        // State assertions need a rendered frame even when PNG output is disabled.
        waitForPolish(hostWindow.contentItem);
        hostWindow.update();
        verify(waitForRendering(hostWindow.contentItem));
        if (captures)
            grabImage(hostWindow.contentItem).save(captures + "/" + file);
        console.info("SETTINGS_SEARCH_STATE", JSON.stringify({tag: data.tag, host: data.host, language: data.language,
            scale: data.scale, layout: data.layout.name, os: "Linux WSL Qt6.11.3 offscreen/software",
            window: [hostWindow.width, hostWindow.height],
            dialog: [dialog.width, dialog.height], compact: dialog.compactLayout,
            mode: dialog.searchSession.mode, paletteContext: hostWindow.objectName === "mainWindow" ? "Main" : "host-own-Theme",
            inputHoverEnabled: child(dialog, "settingsSearchInput").hoverEnabled,
            state: state, status: "PASS", screenshot: captures ? file : null, details: details}));
    }

    function test_searchControlStates_data() { return test_permanentSearchCaption_data(); }

    function test_searchControlStates(data) {
        failOnWarning(/.*/);
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        let dialog;
        let paletteWindow;
        try {
            window.width = data.layout.width;
            window.height = data.layout.height;
            Theme.uiScale = data.scale;
            languageSettings.language = data.language;
            // Obtain the real production ApplicationWindow palette. QuickTest's
            // standalone window otherwise supplies Qt's default tooltip palette.
            paletteWindow = load("Main", {minimumWidth: data.layout.width < 1061 ? 0 : 1061,
                minimumHeight: data.layout.height < 500 ? 0 : 500,
                width: data.layout.width, height: data.layout.height}, null);
            Theme.uiScale = data.scale;
            paletteWindow.requestActivate();
            tryVerify(() => paletteWindow.active);
            dialog = data.host === "user" ? userSettings({mobile: data.layout.mobile,
                    width: Math.min(920, data.layout.width), height: Math.min(640, data.layout.height), parent: paletteWindow.contentItem})
                : data.host === "server" ? serverSettings({mobile: data.layout.mobile, parent: paletteWindow.contentItem})
                : channelSettings({mobile: data.layout.mobile, parent: paletteWindow.contentItem});
            const input = child(dialog, "settingsSearchInput");
            const caption = child(dialog, "settingsSearchCaption");
            compare(input.height, Theme.controlHeight);
            compare(input.leftPadding, Theme.space12);
            compare(input.font.pixelSize, Theme.fontMd);
            compare(input.background.radius, Theme.radiusControl);
            verify(Qt.colorEqual(input.background.color, Theme.bgTertiary));
            verify(Qt.colorEqual(input.color, Theme.textStrong));
            verify(Qt.colorEqual(input.placeholderTextColor, Theme.textDim));
            verify(Qt.colorEqual(caption.color, Theme.textNormal));
            assertSearchCaption(dialog, "normal empty");
            stateEvidence(data, dialog, "empty", "Permanent caption and 40dp shared input; no asynchronous search loading/error state.");
            mouseMove(input, input.width / 2, input.height / 2);
            tryCompare(input, "hovered", input.hoverEnabled);
            mousePress(input, input.width / 2, input.height / 2);
            mouseRelease(input, input.width / 2, input.height / 2);
            verify(input.activeFocus);
            compare(input.background.border.width, 1);
            verify(Qt.colorEqual(input.background.border.color, Theme.focusRing));
            const key = data.host === "user" ? "user.audio.input-device"
                : data.host === "server" ? "server.overview.name" : "channel.general.name";
            const entry = dialog.searchModel.entry(key);
            dialog.searchModel.query = entry.title;
            input.selectAll();
            compare(input.selectedText, entry.title);
            verify(Qt.colorEqual(input.selectionColor, Theme.brand));
            verify(Qt.colorEqual(input.selectedTextColor, Theme.textOnAccent));
            assertSearchCaption(dialog, "filled selected input");
            stateEvidence(data, dialog, "input-selection", "Real hover/press/release focuses input; selection and focus use Theme; no separate hover/pressed field palette.");
            const list = child(dialog, "settingsSearchResultsList");
            waitForPolish(list);
            tryVerify(() => list.itemAtIndex(0) !== null);
            const row = child(dialog, "settingsSearchResult-" + key);
            list.positionViewAtIndex(dialog.searchSession.selectionIndex(), ListView.Contain);
            waitForPolish(list);
            dialog.searchSession.selectedKey = "";
            mouseMove(input, 1, 1);
            tryCompare(row, "hovered", false);
            verify(Qt.colorEqual(row.background.color, "transparent"));
            compare(row.leftPadding, Theme.space12);
            compare(row.background.radius, Theme.radiusControl);
            mouseMove(row, row.width / 2, row.height / 2);
            tryCompare(row, "hovered", true);
            verify(Qt.colorEqual(row.background.color, Theme.bgHover));
            mousePress(row, row.width / 2, row.height / 2);
            verify(row.down && row.pressed);
            verify(Qt.colorEqual(row.background.color, Theme.bgHover));
            stateEvidence(data, dialog, "result-pressed", "Real down/pressed; row family retains hover fill; no mandated separate pressed color.");
            mouseMove(input, 1, 1);
            mouseRelease(input, 1, 1);
            compare(dialog.searchSession.mode, SettingsSearchSession.Results, "release outside cancels activation");
            verify(!row.down && !row.pressed);
            input.forceActiveFocus();
            keyClick(Qt.Key_Down);
            compare(dialog.searchSession.selectedKey, key);
            verify(Qt.colorEqual(row.background.color, Theme.bgSelected));
            keyClick(Qt.Key_Tab);
            verify(row.activeFocus && row.visualFocus, "actual Tab reaches the visible result");
            compare(row.background.border.width, 1);
            verify(Qt.colorEqual(row.background.border.color, Theme.focusRing));
            stateEvidence(data, dialog, "result-keyboard-focus", "Real Down selects and Tab focuses result; 1px focus ring does not change geometry.");
            keyClick(Qt.Key_Return);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            const marker = dialog.searchSession.anchors[key];
            verify(marker.highlighted);
            verify(Qt.colorEqual(marker.highlight.color, "transparent"));
            verify(Qt.colorEqual(marker.highlight.border.color, Theme.focusRing));
            compare(marker.highlight.radius, Theme.radiusControl);
            assertInViewport(marker.targetItem, marker.viewport, "keyboard destination");
            const back = child(dialog, "settingsSearchBack");
            mouseMove(input, 1, 1);
            tryCompare(back, "hovered", false);
            tryVerify(() => Qt.colorEqual(back.background.color, dialog.compactLayout ? "transparent" : Theme.neutral));
            const originalQuery = dialog.searchModel.query;
            mouseMove(back, back.width / 2, back.height / 2);
            tryCompare(back, "hovered", true);
            tryVerify(() => Qt.colorEqual(back.background.color, dialog.compactLayout ? Theme.bgHover : Theme.neutralHover));
            if (dialog.compactLayout) {
                tryVerify(() => back.ToolTip.visible);
                compare(back.ToolTip.text, back.Accessible.name);
                const tip = back.ToolTip.toolTip;
                tryVerify(() => tip.visible && tip.opacity > 0);
                compare(tip.contentItem.text, back.Accessible.name);
                verify(Qt.colorEqual(tip.palette.toolTipBase, Theme.popup));
                verify(Qt.colorEqual(tip.palette.toolTipText, Theme.textStrong));
                const point = tip.contentItem.mapToItem(paletteWindow.contentItem, 0, 0);
                verify(point.x >= -1 && point.y >= -1 && point.x + tip.contentItem.width <= paletteWindow.width + 1
                    && point.y + tip.contentItem.height <= paletteWindow.height + 1, "actual tooltip text fits viewport");
                stateEvidence(data, dialog, "back-tooltip", "Actual attached Qt ToolTip; visible translated text, inherited Main palette, viewport bounds; Qt transitions/delay retained.");
            }
            mousePress(back, back.width / 2, back.height / 2);
            verify(back.down && back.pressed);
            tryVerify(() => Qt.colorEqual(back.background.color, Theme.bgSelected));
            stateEvidence(data, dialog, "back-pressed", "Compact icon or desktop neutral text action uses inherited pressed bgSelected.");
            mouseMove(input, 1, 1);
            mouseRelease(input, 1, 1);
            compare(dialog.searchSession.mode, SettingsSearchSession.Page, "Back release outside cancels");
            verify(!back.down);
            if (dialog.compactLayout)
                tryVerify(() => !back.ToolTip.visible);
            input.forceActiveFocus();
            keyClick(dialog.compactLayout ? Qt.Key_Backtab : Qt.Key_Tab);
            if (!back.activeFocus) {
                input.forceActiveFocus();
                keyClick(Qt.Key_Tab);
            }
            verify(back.activeFocus && back.visualFocus, "real Tab/Backtab reaches fixed Back from input");
            verify(back.Accessible.name.length > 0 || back.text.length > 0);
            if (dialog.compactLayout) {
                const focusFrame = child(back, "settingsSearchBackFocus");
                compare(focusFrame.border.width, 1);
                verify(Qt.colorEqual(focusFrame.border.color, Theme.focusRing));
                compare(focusFrame.width, back.width);
                compare(focusFrame.height, back.height);
            } else {
                compare(back.background.border.width, 1);
            }
            stateEvidence(data, dialog, "back-keyboard-focus", "Real Backtab focuses Back; accessible name/text present.");
            keyClick(Qt.Key_Space);
            compare(dialog.searchSession.mode, SettingsSearchSession.Results);
            compare(dialog.searchModel.query, originalQuery);
            compare(dialog.searchSession.selectedKey, key);
            input.forceActiveFocus();
            keyClick(Qt.Key_Escape);
            compare(dialog.searchModel.query, "");
            verify(dialog.opened);
            waitForPolish(dialog.contentItem);
            paletteWindow.update();
            verify(waitForRendering(paletteWindow.contentItem));
            if (data.host !== "user") {
                const nav = child(dialog, data.host === "server" ? "serverRolesTab" : "channelPermissionsTab");
                input.forceActiveFocus();
                for (let index = 0; index < 50 && !nav.activeFocus; ++index)
                    keyClick(Qt.Key_Tab);
                verify(nav.visualFocus, "real Tab reaches ordinary host navigation");
                compare(nav.background.border.width, 1);
                mouseMove(nav, nav.width / 2, nav.height / 2);
                tryCompare(nav, "hovered", true);
                mousePress(nav, nav.width / 2, nav.height / 2);
                if (!nav.down && data.host === "channel") {
                    const bar = child(dialog, "channelSettingsTabsScrollBar");
                    const centerDown = nav.down;
                    mouseRelease(nav, nav.width / 2, nav.height / 2);
                    mousePress(nav, nav.width / 2, 1);
                    console.info("SETTINGS_SEARCH_HIDDEN_BAR", "centerDown", centerDown, "upperEdgeDown", nav.down,
                        "bar", bar.y, bar.height, bar.size, bar.visible, bar.background.opacity);
                    mouseRelease(nav, nav.width / 2, 1);
                    verify(centerDown, "transparent nonoverflow scrollbar must not intercept a navigation center press");
                }
                verify(nav.down, "nav pointer press at " + nav.mapToItem(paletteWindow.contentItem, nav.width / 2, nav.height / 2)
                    + " control=" + nav.width + "x" + nav.height + " active=" + nav.activeFocus + " focusReason=" + nav.focusReason);
                mouseRelease(nav, nav.width / 2, nav.height / 2);
                compare(nav.variant, "neutral");
                stateEvidence(data, dialog, "navigation-selected", "Real Tab/focus ring and pointer hover/press/release retain ordinary selected host tabs.");
            } else if (!data.layout.mobile && dialog.compactLayout) {
                const nav = child(dialog, "mobileSettingsNavigation");
                verify(nav.visible);
                mouseClick(nav, nav.width / 2, nav.height / 2);
                tryCompare(nav.popup, "opened", true);
                keyClick(Qt.Key_Down);
                keyClick(Qt.Key_Return);
                tryCompare(nav.popup, "visible", false);
                compare(nav.contentItem.textFormat, Text.PlainText);
                stateEvidence(data, dialog, "navigation-selected", "Real compact navigation combo click, Down/Enter selection and popup dismissal; ordinary navigation remains available.");
            } else if (!data.layout.mobile) {
                const nav = visibleText(dialog.contentItem, dialog.pageTitles[1]);
                verify(nav !== null);
                input.forceActiveFocus();
                for (let index = 0; index < 50 && !nav.activeFocus; ++index)
                    keyClick(Qt.Key_Tab);
                verify(nav.activeFocus && nav.visualFocus, "Real Tab reaches desktop user navigation");
                compare(nav.background.border.width, 1);
                tryVerify(() => Qt.colorEqual(nav.background.border.color, Theme.focusRing));
                mouseMove(nav, nav.width / 2, nav.height / 2);
                mousePress(nav, nav.width / 2, nav.height / 2);
                verify(nav.down);
                mouseRelease(nav, nav.width / 2, nav.height / 2);
                compare(dialog.currentPage, 1);
                compare(nav.variant, "neutral");
                stateEvidence(data, dialog, "navigation-selected", "Real desktop user-menu Tab/focus and pointer press/release select the section using the shared button states.");
            }
            dialog.searchModel.query = "zzzz-no-such-setting-" + "x".repeat(512);
            compare(dialog.searchSession.resultCount, 0);
            verify(child(dialog, "settingsSearchEmpty").visible);
            assertSearchCaption(dialog, "empty results long query");
            stateEvidence(data, dialog, "no-results-long-query", "Synchronous zero-result text and counter remain visible with long query; Escape/query clearing tested.");
            const close = child(dialog, data.host === "user" ? (data.layout.mobile ? "mobileSettingsBack" : "settingsCloseButton")
                : data.host === "server" ? "closeServerRolesButton" : "closeChannelSettingsButton");
            mouseMove(close, close.width / 2, close.height / 2);
            tryCompare(close, "hovered", close.hoverEnabled);
            mousePress(close, close.width / 2, close.height / 2);
            verify(close.down);
            tryVerify(() => Qt.colorEqual(close.background.color, Theme.bgSelected));
            stateEvidence(data, dialog, "close-pressed", "Actual fixed Close or mobile Back action remains available and receives a real pointer press.");
            mouseMove(input, 1, 1);
            mouseRelease(input, 1, 1);
            verify(dialog.opened, "release outside cancels close");
            if (!(data.host === "user" && data.layout.mobile)) {
                input.forceActiveFocus();
                for (let index = 0; index < 30 && !close.activeFocus; ++index)
                    keyClick(Qt.Key_Tab);
                verify(close.visualFocus);
                compare(close.background.border.width, 1);
                stateEvidence(data, dialog, "close-keyboard-focus", "Actual Tab reaches fixed neutral Close with visible focus ring; Space closes the host.");
                keyClick(Qt.Key_Space);
                tryCompare(dialog, "opened", false);
            }
        } finally {
            if (dialog)
                dialog.close();
            if (paletteWindow)
                paletteWindow.close();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function test_permissionIdentitySurvivesChangingOptions_data() {
        return [{tag: "role-choosing", channel: false, revealing: false}, {tag: "role-revealing", channel: false, revealing: true},
            {tag: "channel-choosing", channel: true, revealing: false}, {tag: "channel-revealing", channel: true, revealing: true}];
    }

    function test_tooltipFamilies_data() {
        return test_permanentSearchCaption_data().filter(row => row.host === "user");
    }

    function tooltipEvidence(data, window, name, text, details) {
        const captures = uiTestHarness.captureDirectory();
        const file = "tooltip-" + data.tag + "-" + name + ".png";
        window.update();
        verify(waitForRendering(window.contentItem));
        if (captures)
            grabImage(window.contentItem).save(captures + "/" + file);
        console.info("SETTINGS_SEARCH_STATE", JSON.stringify({tag: data.tag, host: "shared-tooltip-family", language: data.language,
            scale: data.scale, layout: data.layout.name, os: "Linux WSL Qt6.11.3 offscreen/software",
            window: [window.width, window.height], dialog: [window.width, window.height],
            mode: "family representative", paletteContext: "Main", state: name, status: "PASS",
            screenshot: captures ? file : null, text: text, details: details}));
    }

    function assertTooltip(tip, window, expected) {
        tryVerify(() => tip.visible && tip.opacity > 0);
        compare(tip.contentItem.text, expected);
        verify(Qt.colorEqual(tip.palette.toolTipBase, Theme.popup));
        verify(Qt.colorEqual(tip.palette.toolTipText, Theme.textStrong));
        const point = tip.background.mapToItem(window.contentItem, 0, 0);
        const bottomRight = tip.background.mapToItem(window.contentItem, tip.background.width, tip.background.height);
        verify(point.x >= -1 && point.y >= -1 && bottomRight.x <= window.width + 1
            && bottomRight.y <= window.height + 1,
            "tooltip viewport bounds " + point.x + "," + point.y + " " + tip.width + "x" + tip.height);
    }

    function test_tooltipFamilies(data) {
        failOnWarning(/.*/);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        let window;
        try {
            languageSettings.language = data.language;
            window = load("Main", {minimumWidth: data.layout.width < 1061 ? 0 : 1061,
                minimumHeight: 500, width: data.layout.width, height: data.layout.height}, null);
            Theme.uiScale = data.scale;
            window.requestActivate();
            tryVerify(() => window.active);
            const picker = load("ColorPicker", {x: Theme.space16, y: window.height / 2,
                width: window.width - Theme.space32, height: Theme.controlHeight,
                mobile: data.layout.mobile}, window.contentItem);
            const swatch = child(picker, "colorPickerSwatchButton");
            mouseMove(swatch, swatch.width / 2, swatch.height / 2);
            tryVerify(() => swatch.ToolTip.visible);
            assertTooltip(swatch.ToolTip.toolTip, window, data.language === "ru" ? "Выбрать цвет" : "Choose a colour");
            tooltipEvidence(data, window, "colour-trigger", swatch.ToolTip.text, "Actual shared ColorPicker trigger, Main palette; family representative for the search role-colour destination.");
            mouseMove(window.contentItem, 0, 0);
            tryVerify(() => !swatch.ToolTip.visible);
            picker.editable = false;
            mouseMove(swatch, swatch.width / 2, swatch.height / 2);
            verify(!swatch.enabled);
            verify(!swatch.activeFocus);
            picker.visible = false;

            const badge = load("ServerTagBadge", {x: Theme.space16, y: window.height / 2,
                tagText: "TEST", serverName: "<b>Account-controlled server</b> " + "Long server name. ".repeat(8)}, window.contentItem);
            compare(findChild(badge, "serverTagTooltip"), null);
            mouseMove(badge, badge.width / 2, badge.height / 2);
            tryVerify(() => findChild(badge, "serverTagTooltip") !== null);
            const tip = child(badge, "serverTagTooltip");
            assertTooltip(tip, window, badge.serverName);
            compare(tip.contentItem.textFormat, Text.PlainText);
            verify(Qt.colorEqual(tip.contentItem.color, Theme.textNormal));
            compare(tip.contentItem.font.pixelSize, Theme.fontCaption);
            verify(tip.enter !== null && tip.exit !== null, "explicit badge tooltip uses the project surface transition family");
            compare(tip.enter.startScale, Theme.surfaceStartScale);
            compare(tip.exit.startScale, Theme.surfaceStartScale);
            tryCompare(tip, "opened", true);
            compare(tip.scale, 1);
            compare(tip.opacity, 1);
            tooltipEvidence(data, window, "server-tag-long-name", tip.text,
                "Actual shared ServerTagBadge explicit tooltip; dynamic PlainText long name, Main palette and project transitions.");
            mouseMove(window.contentItem, 0, 0);
            tryVerify(() => findChild(badge, "serverTagTooltip") === null);
            badge.serverName = "";
            mouseMove(badge, badge.width / 2, badge.height / 2);
            compare(findChild(badge, "serverTagTooltip"), null, "empty server identity has no tooltip");
            badge.visible = false;

            const combo = load("DiscordComboBox", {x: Theme.space16, y: window.height / 2,
                width: Math.min(Theme.dp(300), window.width - Theme.space32),
                textRole: "text", enabledRole: "available", tooltipRole: "unavailableReason",
                model: [{text: "CPU", available: true, unavailableReason: ""},
                    {text: "Unavailable encoder", available: false, unavailableReason: "Driver unavailable. " + "Long reason. ".repeat(5)}]}, window.contentItem);
            mouseClick(combo, combo.width / 2, combo.height / 2);
            tryCompare(combo.popup, "opened", true);
            const options = combo.popup.contentItem;
            tryVerify(() => options.itemAtIndex(1) !== null);
            const unavailable = options.itemAtIndex(1);
            verify(!unavailable.enabled);
            mouseMove(unavailable, unavailable.width / 2, unavailable.height / 2);
            tryVerify(() => findChild(unavailable, "comboItemTooltip") !== null);
            const comboTip = child(unavailable, "comboItemTooltip");
            assertTooltip(comboTip, window, unavailable.modelData.unavailableReason);
            compare(comboTip.contentItem.textFormat, Text.PlainText);
            tooltipEvidence(data, window, "unavailable-combo-option", comboTip.text,
                "Actual DiscordComboBox disabled popup option with production Video tooltipRole/enabledRole contract; lazy PlainToolTip.");
            mouseMove(window.contentItem, 0, 0);
            tryVerify(() => findChild(unavailable, "comboItemTooltip") === null);
            keyClick(Qt.Key_Escape);
            tryCompare(combo.popup, "visible", false);
            combo.visible = false;

            if (!data.layout.mobile) {
                const action = originalActions.objectAt(0).action;
                keybinds.record(action, Qt.Key_K, Qt.NoModifier);
                const dialog = userSettings({parent: window.contentItem,
                    width: Math.min(920, window.width), height: Math.min(640, window.height)});
                const key = "user.keybinds/" + action;
                dialog.searchModel.query = dialog.searchModel.entry(key).title;
                dialog.searchSession.activate(key);
                tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
                const clear = child(dialog.searchSession.anchors[key].targetItem, "keybindClearButton");
                verify(clear.enabled);
                mouseMove(clear, clear.width / 2, clear.height / 2);
                tryVerify(() => clear.ToolTip.visible);
                assertTooltip(clear.ToolTip.toolTip, window, clear.ToolTip.text);
                tooltipEvidence(data, window, "keybind-clear", clear.ToolTip.text,
                    "Actual searchable keybind row; enabled shortcut clear action, real hover/dismissal, inherited Main palette.");
                mouseMove(window.contentItem, 0, 0);
                tryVerify(() => !clear.ToolTip.visible);
                keybinds.unbind(action);
                verify(!clear.enabled && !clear.activeFocus);
                mouseMove(clear, clear.width / 2, clear.height / 2);
                tooltipEvidence(data, window, "keybind-clear-disabled", clear.ToolTip.text,
                    "Actual unbound shortcut: disabled clear does not hold active focus; hovered=" + clear.hovered + ", tooltipVisible=" + clear.ToolTip.visible + ", opacity=" + clear.opacity);
                dialog.close();
                keybinds.reset(action);
            } else {
                console.info("SETTINGS_SEARCH_STATE", JSON.stringify({tag: data.tag, host: "shared-tooltip-family", language: data.language,
                    scale: data.scale, layout: data.layout.name, state: "keybind-clear", status: "N/A",
                    details: "Production mobile navigation and search exclude desktop keybinds; no clear action exists."}));
            }

        } finally {
            if (window)
                window.close();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
        }
    }

    function test_hostPickerStates_data() {
        return test_permanentSearchCaption_data().filter(row => row.host !== "user");
    }

    function test_hostPickerStates(data) {
        failOnWarning(/.*/);
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        let dialog;
        try {
            window.width = data.layout.width;
            window.height = data.layout.height;
            Theme.uiScale = data.scale;
            languageSettings.language = data.language;
            dialog = data.host === "server" ? serverSettings({mobile: data.layout.mobile})
                : channelSettings({mobile: data.layout.mobile});
            const key = data.host === "server" ? "server.roles.permission/view_channel" : "channel.permissions/view_channel";
            const rawName = "<b>Very long target name</b> ".repeat(8);
            if (data.host === "server")
                directory.roles = directory.roles.map(role => Object.assign({}, role, {name: rawName}));
            else
                directory.overwriteTargetRows = directory.overwriteTargetRows.map(target => Object.assign({}, target, {label: rawName}));
            const entry = dialog.searchModel.entry(key);
            dialog.searchModel.query = entry.title;
            const list = child(dialog, "settingsSearchResultsList");
            waitForPolish(list);
            tryVerify(() => list.itemAtIndex(0) !== null);
            let row = child(dialog, "settingsSearchResult-" + key);
            compare(row.availability, App.SettingsSearchEntry.NeedsTarget);
            verify(child(row, "settingsSearchAvailability-" + key).visible);
            mouseMove(row, row.width / 2, row.height / 2);
            mousePress(row, row.width / 2, row.height / 2);
            verify(row.down);
            mouseRelease(row, row.width / 2, row.height / 2);
            compare(dialog.searchSession.mode, SettingsSearchSession.ChoosingTarget);
            assertSearchCaption(dialog, "picker");
            stateEvidence(data, dialog, "needs-target-picker", "Real result press/release opens existing explicit target chooser; names remain PlainText and actions stay fixed.");
            if (data.host === "channel") {
                const picker = child(dialog, "channelOverwriteTarget");
                tryCompare(picker.popup, "opened", true);
                const popupPoint = picker.popup.background.mapToItem(window.contentItem, 0, 0);
                verify(popupPoint.x >= -1 && popupPoint.y >= -1
                    && popupPoint.x + picker.popup.width <= window.width + 1
                    && popupPoint.y + picker.popup.height <= window.height + 1,
                    "target popup " + popupPoint.x + "," + popupPoint.y + " " + picker.popup.width + "x" + picker.popup.height
                        + " in " + window.width + "x" + window.height);
                compare(picker.contentItem.textFormat, Text.PlainText);
                verify(Qt.colorEqual(picker.popup.background.color, Theme.popup));
                keyClick(Qt.Key_Down);
                keyClick(Qt.Key_Return);
                tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
                compare(child(dialog, "channelPermissionEditor").explicitTargetId, 2);
                // The second visible member is read only, but remains selectable.
                if (entry.availability !== App.SettingsSearchEntry.Disabled) {
                    dialog.searchSession.backToResults();
                    dialog.searchSession.activate(key);
                    pickChannelTarget(dialog, 1);
                }
            } else {
                const help = child(dialog, "roleHierarchyHelpButton");
                mouseMove(help, help.width / 2, help.height / 2);
                tryCompare(help, "hovered", true);
                tryVerify(() => Qt.colorEqual(help.background.color, Theme.bgHover));
                mousePress(help, help.width / 2, help.height / 2);
                verify(help.down);
                tryVerify(() => Qt.colorEqual(help.background.color, Theme.bgSelected));
                mouseRelease(help, help.width / 2, help.height / 2);
                const popup = child(dialog, "roleHierarchyHelpPopup");
                tryCompare(popup, "opened", true);
                compare(child(dialog, "roleHierarchyExplanation").text, dialog.roleHelpText);
                verify(Qt.colorEqual(popup.background.color, Theme.popup));
                verify(Qt.colorEqual(popup.background.border.color, Theme.popupBorder));
                compare(popup.background.radius, Theme.radiusSurface);
                const point = popup.background.mapToItem(window.contentItem, 0, 0);
                console.info("SETTINGS_SEARCH_HELP_GEOMETRY", data.tag, "popup", popup.x, popup.y, popup.width, popup.height,
                    "content", dialog.contentItem.width, dialog.contentItem.height, "button", help.mapToItem(dialog.contentItem, 0, 0),
                    "window", window.width, window.height, "visualFocus", help.visualFocus);
                const captures = uiTestHarness.captureDirectory();
                if (captures)
                    grabImage(window.contentItem).save(captures + "/probe-help-" + data.tag + ".png");
                verify(point.x >= -1 && point.y >= -1 && point.x + popup.width <= window.width + 1
                    && point.y + popup.height <= window.height + 1, "real help popup fits window: "
                        + point.x + "," + point.y + " " + popup.width + "x" + popup.height + " in " + window.width + "x" + window.height);
                stateEvidence(data, dialog, "help-popup", "Explanatory action popup (not attached tooltip): actual text, click trigger, Theme surface, allowed enter/exit family, viewport bounds.");
                keyClick(Qt.Key_Escape);
                tryCompare(popup, "visible", false);
                tryCompare(popup.background, "visible", false);
                child(dialog, "settingsSearchInput").forceActiveFocus();
                for (let index = 0; index < 40 && !help.activeFocus; ++index)
                    keyClick(Qt.Key_Tab);
                verify(help.visualFocus);
                verify(Qt.colorEqual(help.contentItem.children[0].border.color, Theme.focusRing),
                    "role help has a visible keyboard focus indicator");
                keyClick(Qt.Key_Return);
                tryCompare(popup, "opened", true);
                keyClick(Qt.Key_Escape);
                tryCompare(popup, "visible", false);
                const roleList = child(dialog, "serverRolesList");
                roleList.positionViewAtIndex(1, ListView.Contain);
                waitForPolish(roleList);
                tryVerify(() => roleList.itemAtIndex(1) !== null);
                const target = roleList.itemAtIndex(1);
                verify(target.contentItem.children.length > 0);
                mouseMove(target, target.width / 2, target.height / 2);
                mousePress(target, target.width / 2, target.height / 2);
                verify(target.down && target.enabled);
                mouseRelease(target, target.width / 2, target.height / 2);
            }
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            if (data.host === "channel")
                tryCompare(child(dialog, "channelOverwriteTarget").popup.background, "visible", false);
            compare(entry.availability, App.SettingsSearchEntry.Disabled);
            const marker = dialog.searchSession.anchors[key];
            const reason = child(dialog, "searchReason-" + key);
            verify(reason.visible && reason.text.length > 0);
            compare(reason.text, entry.disabledReason);
            compare(reason.textFormat, Text.PlainText);
            compare(reason.font.pixelSize, Theme.fontCaption);
            verify(Qt.colorEqual(reason.color, Theme.textMuted));
            verify(!marker.focusItem.enabled && !marker.focusItem.activeFocus);
            assertInViewport(marker.targetItem, marker.viewport, "full unavailable destination");
            assertInViewport(reason, marker.viewport, "inline unavailable reason");
            stateEvidence(data, dialog, "unavailable-destination", "Read-only target chosen explicitly; disabled actual editor has no focus; full highlighted title/control/reason fits.");
            dialog.searchSession.backToResults();
            waitForPolish(list);
            tryVerify(() => list.itemAtIndex(0) !== null);
            row = child(dialog, "settingsSearchResult-" + key);
            verify(row.enabled);
            compare(row.availability, App.SettingsSearchEntry.Disabled);
            const hitY = Math.max(1, Math.min(row.height - 1, list.contentY + list.height / 2 - row.y));
            console.info("SETTINGS_SEARCH_UNAVAILABLE_HIT", data.tag, "list", list.width, list.height, list.contentY,
                "row", row.y, row.height, "hit", hitY, row.mapToItem(window.contentItem, row.width / 2, hitY));
            mouseMove(row, row.width / 2, hitY);
            mousePress(row, row.width / 2, hitY);
            verify(row.down);
            stateEvidence(data, dialog, "unavailable-result-pressed", "Unavailable result stays clickable, with inline reason and PlainText target identity; real pressed state.");
            mouseRelease(row, row.width / 2, hitY);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            compare(directory.roleCallCount, data.host === "server" ? 0 : 1);
        } finally {
            if (dialog)
                dialog.close();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function test_permissionIdentitySurvivesChangingOptions(data) {
        failOnWarning(/.*/);
        const dialog = data.channel ? channelSettings() : serverSettings();
        const key = data.channel ? "channel.permissions/view_channel" : "server.roles.permission/view_channel";
        const entry = dialog.searchModel.entry(key);
        const editor = data.channel ? child(dialog, "channelPermissionEditor") : null;
        if (data.channel)
            editor.setPermission("view_channel", 2);
        else {
            child(dialog, "serverRolesTab").clicked();
        }
        if (data.revealing) {
            if (data.channel)
                pickChannelTarget(dialog, 0);
            else
                child(dialog, "serverRole_2").clicked();
            const marker = dialog.searchSession.anchors[key];
            marker.viewport.visible = false;
        }
        if (!data.channel) {
            child(dialog, "serverRoleNameField").text = "Unsaved stable role draft";
            dialog.permissions = [];
        }
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate(key);
        const generation = dialog.searchSession.generation;
        const mode = data.revealing ? SettingsSearchSession.Revealing : SettingsSearchSession.ChoosingTarget;
        compare(dialog.searchSession.mode, mode, "real host waits for original choice or geometry");
        let previousLabel = directory.permissionOptions[0].label;
        let previousDescription = directory.permissionOptions[0].description;
        for (const language of ["ru", "en"]) {
            languageSettings.language = language;
            verify(directory.permissionOptions[0].label !== previousLabel, "producer returns genuinely translated captions");
            verify(directory.permissionOptions[0].description !== previousDescription, "producer returns genuinely translated help");
            previousLabel = directory.permissionOptions[0].label;
            previousDescription = directory.permissionOptions[0].description;
            compare(dialog.searchModel.entry(key), entry, "same permission QObject after locale update");
            compare(dialog.searchSession.pendingEntry, entry);
            compare(dialog.searchSession.generation, generation);
            compare(dialog.searchSession.mode, mode);
            compare(dialog.searchSession.selectedKey, key);
            compare(dialog.searchModel.query, "View channels");
        }
        directory.permissionOptions = directory.permissionOptions.map(option => Object.assign({}, option, {grantable: false}));
        compare(dialog.searchModel.entry(key), entry, "grantable metadata updates in place");
        compare(dialog.searchSession.generation, generation);
        if (data.revealing)
            dialog.searchSession.anchors[key].viewport.visible = true;
        else if (data.channel) {
            compare(editor.explicitTargetId, -1, "no automatic search target choice");
            pickChannelTarget(dialog, 0);
        } else {
            compare(dialog.explicitSearchRoleId, -1, "no automatic search role choice");
            child(dialog, "serverRole_2").clicked();
        }
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(dialog.searchSession.generation, generation);
        compare(entry.availability, App.SettingsSearchEntry.Disabled);
        compare(child(dialog, "searchReason-" + key).text, entry.disabledReason);
        verify(!dialog.searchSession.anchors[key].focusItem.activeFocus);
        if (data.channel) {
            compare(editor.deny, ["view_channel"], "same-target overwrite draft survives");
            compare(directory.roleCallCount, 1, "no reload or write");
        } else {
            compare(child(dialog, "serverRoleNameField").text, "Unsaved stable role draft");
            compare(dialog.permissions, []);
            compare(directory.roleCallCount, 0);
        }
        const captures = uiTestHarness.captureDirectory();
        if (captures)
            grabImage(dialog.contentItem.parent).save(captures + "/whole-fix-identity-" + data.tag + ".png");
    }

    function test_permissionMembershipChangesPreserveOtherEntries_data() {
        return [{tag: "role", channel: false}, {tag: "channel", channel: true}];
    }

    function test_permissionMembershipChangesPreserveOtherEntries(data) {
        failOnWarning(/.*/);
        const dialog = data.channel ? channelSettings() : serverSettings();
        const key = data.channel ? "channel.permissions/view_channel" : "server.roles.permission/view_channel";
        const entry = dialog.searchModel.entry(key);
        const original = directory.permissionOptions;
        directory.permissionOptions = [{id: "connect", sourceLabel: "Connect", sourceDescription: "Join voice channels.", channel: true, grantable: true}].concat(original);
        compare(dialog.searchModel.entry(key), entry, "inserting another permission preserves identity");
        directory.permissionOptions = original;
        compare(dialog.searchModel.entry(key), entry, "removing another permission preserves identity");
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate(key);
        const generation = dialog.searchSession.generation;
        directory.permissionOptions = [];
        compare(dialog.searchModel.entry(key), null, "true removal removes the descriptor");
        verify(dialog.searchSession.generation > generation);
        compare(dialog.searchSession.pendingKey, "");
        directory.permissionOptions = original;
        verify(dialog.searchModel.entry(key) !== entry, "reinsertion creates a new membership identity");
        dialog.searchSession.resume(generation);
        compare(dialog.searchSession.mode, SettingsSearchSession.Results, "late callback cannot revive removed entry");
    }

    function assertInViewport(item, viewport, label) {
        verify(item !== null, label + " exists");
        const point = item.mapToItem(viewport, 0, 0);
        verify(item.visible && point.y >= -1 && point.y + item.height <= viewport.height + 1,
            label + " y=" + point.y + " height=" + item.height + " viewport=" + viewport.height);
    }

    function test_upwardRevealIncludesPermanentCaption_data() {
        const rows = [];
        for (const language of ["en", "ru"])
            for (const key of ["user.audio.input-device", "user.audio.output-device", "user.audio.mic-volume",
                    "user.audio.master-volume", "user.audio.notification-volume", "user.video.camera-background-mode"])
                rows.push({tag: language + "-" + key, language: language, key: key});
        return rows;
    }

    function test_upwardRevealIncludesPermanentCaption(data) {
        failOnWarning(/.*/);
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const scale = Theme.uiScale;
        let dialog;
        try {
            window.width = 600;
            window.height = 640;
            Theme.uiScale = 1.5;
            languageSettings.language = data.language;
            dialog = userSettings({width: 600, height: 640});
            const deeper = data.key.startsWith("user.audio.") ? "user.audio.input-sensitivity" : "user.video.activity-fps";
            dialog.searchSession.activate(deeper);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            const viewport = dialog.searchSession.anchors[deeper].viewport;
            viewport.contentY = viewport.contentHeight - viewport.height;
            verify(viewport.contentY > Theme.dp(100), "retain genuine deep scroll");
            const entry = dialog.searchModel.entry(data.key);
            dialog.searchModel.query = entry.title;
            dialog.searchSession.activate(data.key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            const marker = dialog.searchSession.anchors[data.key];
            assertInViewport(visibleText(viewport.contentItem, entry.title), viewport, "permanent caption " + data.key);
            assertInViewport(marker.focusItem, viewport, "actual control " + data.key);
            verify(marker.focusItem.activeFocus, "actual enabled destination has focus");
            const captures = uiTestHarness.captureDirectory();
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/whole-fix-upward-" + data.tag + ".png");
        } finally {
            if (dialog)
                dialog.close();
            Theme.uiScale = scale;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function test_streamEncoderSearch_data() {
        return [{tag: "en", language: "en", query: "Кодировщик трансляции", title: "Stream encoder", automatic: "Auto"},
            {tag: "ru", language: "ru", query: "HybridTile", title: "Кодировщик трансляции", automatic: "Авто"}];
    }

    function test_streamEncoderSearch(data) {
        failOnWarning(/.*/);
        languageSettings.language = data.language;
        const dialog = userSettings();
        const key = "user.video.screen-encoder";
        dialog.searchModel.query = data.query;
        tryVerify(() => dialog.searchSession.keyAt(0) === key);
        compare(media.ensureVideoEncodersCalls, 0);
        dialog.searchSession.activate(key);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        const anchor = dialog.searchSession.anchors[key];
        compare(anchor.focusItem, child(dialog, "screenEncoderBox"));
        compare(anchor.focusItem.Accessible.name, data.title);
        compare(anchor.focusItem.currentText, data.automatic);
        verify(visibleText(anchor.targetItem, data.title) !== null);
        compare(media.screenEncoder, App.ScreenEncoder.Automatic);
    }

    function test_dynamicPreviewSharedEnglishRussianDisplay_data() {
        return [{tag: "en", language: "en", title: "Disable dynamic preview on hover", hint: "Show a single frame instead of updating the video."},
            {tag: "ru", language: "ru", title: "Выключить динамическое превью при наведении", hint: "Показывать один кадр вместо обновляющегося видео."}];
    }

    function test_dynamicPreviewSharedEnglishRussianDisplay(data) {
        failOnWarning(/.*/);
        languageSettings.language = data.language;
        const dialog = userSettings();
        const key = "user.video.dynamic-preview";
        dialog.searchModel.query = "dynamic stream preview hover";
        const list = child(dialog, "settingsSearchResultsList");
        tryCompare(list, "count", 1);
        tryVerify(() => list.itemAtIndex(0) !== null);
        verify(visibleText(list.itemAtIndex(0), data.title) !== null, "actual result displays current-language title");
        verify(visibleText(list.itemAtIndex(0), data.hint) !== null, "actual result displays current-language hint");
        dialog.searchSession.activate(key);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        const target = dialog.searchSession.anchors[key].targetItem;
        verify(visibleText(target, data.title) !== null, "shared form title");
        verify(visibleText(target, data.hint) !== null, "shared form hint");
        compare(child(dialog, "disableDynamicStreamPreviewCheckBox").Accessible.name, data.title);
        compare(media.dynamicStreamPreviewDisabled, false, "navigation preserves toggle value");
    }

    // These expectations are independent test inventories of the editable forms.
    // A missing descriptor/fixture registration or an unknown entry must fail.
    function assertCoverage(model, expected, label, silentlyDisabled = []) {
        const actual = model.includedKeys();
        console.info("SETTINGS_SEARCH_DOCUMENTS", label, actual.length);
        compare(new Set(expected).size, expected.length, label + " expected keys are unique");
        compare(new Set(actual).size, actual.length, label + " actual keys are unique");
        const registered = [];
        for (const section of model.sections)
            for (const entry of section.entries)
                if (entry.included)
                    registered.push(entry.key);
        compare(new Set(registered).size, registered.length, label + " raw registrations are unique");
        compare(registered.slice().sort(), actual.slice().sort(), label + " no registration was silently deduplicated");
        const missing = expected.filter(key => !actual.includes(key));
        const extra = actual.filter(key => !expected.includes(key));
        compare(missing, [], label + " missing keys: " + missing.join(", "));
        compare(extra, [], label + " unknown keys: " + extra.join(", "));
        compare(actual.slice().sort(), expected.slice().sort(), label + " exact membership");
        for (const key of expected) {
            const entry = model.entry(key);
            verify(entry !== null, key + " descriptor");
            verify(entry.titleSource.length > 0, key + " source caption");
            if (silentlyDisabled.includes(key)) {
                compare(entry.availability, App.SettingsSearchEntry.Disabled, key + " availability");
                compare(entry.disabledReason, "", key + " hides the permission notice");
            } else if (entry.availability === App.SettingsSearchEntry.Disabled) {
                verify(entry.disabledReason.length > 0, key + " disabled reason");
            }
        }
    }

    function test_needsTargetPromptHasSpecificContext_data() {
        return [{tag: "en", language: "en", role: "Choose a role", overwrite: "Choose a role or member"},
            {tag: "ru", language: "ru", role: "Выберите роль", overwrite: "Выберите роль или участника"}];
    }

    function test_needsTargetPromptHasSpecificContext(data) {
        languageSettings.language = data.language;
        const server = serverSettings();
        server.searchModel.query = "Name colour";
        const serverList = child(server, "settingsSearchResultsList");
        tryCompare(serverList, "count", 1);
        tryVerify(() => serverList.itemAtIndex(0) !== null);
        const rolePrompt = child(serverList.itemAtIndex(0), "settingsSearchAvailability-server.roles.colour");
        compare(rolePrompt.text, data.role);
        compare(rolePrompt.textFormat, Text.PlainText);
        server.close();
        const channel = channelSettings();
        channel.searchModel.query = "View channels";
        const channelList = child(channel, "settingsSearchResultsList");
        tryCompare(channelList, "count", 1);
        tryVerify(() => channelList.itemAtIndex(0) !== null);
        const overwritePrompt = child(channelList.itemAtIndex(0), "settingsSearchAvailability-channel.permissions/view_channel");
        compare(overwritePrompt.text, data.overwrite);
        compare(overwritePrompt.textFormat, Text.PlainText);
    }

    // Reads the original action model, not SearchDefinition or includedKeys().
    Instantiator {
        id: originalActions
        model: testCase.keybinds
        delegate: QtObject { required property int action }
    }

    function expectedUserKeys(mobile) {
        let keys = [
            "user.account.avatar", "user.account.profile-banner", "user.account.display-name", "user.account.username", "user.account.email",
            "user.account.password", "user.account.server-tag", "user.account.blocked-users", "user.account.telegram",
            "user.profile-appearance.customize",
            "user.appearance.theme",
            "user.general.scale", "user.general.language", "user.general.autoplay",
            "user.general.keep-displays-on",
            "user.audio.input-device", "user.audio.output-device", "user.audio.mic-volume",
            "user.audio.master-volume", "user.audio.notification-volume", "user.audio.mic-test",
            "user.audio.noise-suppression", "user.audio.input-sensitivity", "user.audio.echo-cancellation",
            "user.audio.auto-gain-control", "user.video.camera-background-mode", "user.video.bitrate-mode",
            "user.advanced.client-logs"];
        if (!Platform.isWeb)
            keys.push("user.general.keep-awake", "user.general.call-proxy");
        if (Platform.supportsSeparateWindows)
            keys = keys.concat(["user.general.overlay-enabled", "user.general.overlay-move",
                "user.general.overlay-corner", "user.general.overlay-only-speakers",
                "user.general.notification-mode", "user.general.notification-corner"]);
        if (audio.noiseSuppression === "rnnoise")
            keys.push("user.audio.rnnoise-threshold");
        if (session.activities.supported)
            keys.push("user.audio.activity-auto-listen");
        if (media.cameraBackgroundMode === "image")
            keys.push("user.video.camera-background-image");
        if (!Platform.isMobile)
            keys = keys.concat(["user.video.acceleration", "user.video.dynamic-preview",
                "user.video.activity-resolution", "user.video.activity-size", "user.video.activity-fps",
                "user.video.local-preview-fps"]);
        if (!Platform.isWeb && !Platform.isMobile)
            keys.push("user.video.screen-encoder");
        if (Platform.isWindows)
            keys.push("user.video.window-capture");
        if (!mobile) {
            compare(originalActions.count, 10, "All original actions must be present");
            for (let index = 0; index < originalActions.count; ++index)
                keys.push("user.keybinds/" + originalActions.objectAt(index).action);
        }
        if (!Platform.isWeb && updateManager.state !== App.UpdateState.Disabled)
            keys = keys.concat(["user.advanced.channel", "user.advanced.version", "user.advanced.update-actions"]);
        if (directory.spacesEnabled)
            keys = keys.concat(["user.spaces.monitor-playback", "user.spaces.movement", "user.spaces.auto-join-voice"]);
        return keys;
    }

    function originalPermissionFixture() {
        // Independent fixture of Directory's source Option inventory. Expected keys
        // are then derived from the same original permissionOptions the forms consume.
        const channel = ["view_channel", "connect", "speak", "video", "stream", "send_messages",
            "attach_files", "manage_messages", "manage_channels"];
        const server = ["manage_space_rooms", "edit_spaces", "create_invite", "manage_invites",
            "manage_server", "manage_roles", "add_members", "kick_members", "administrator"];
        return channel.concat(server).map(id => ({id: id, label: id.replace(/_/g, " "),
            sourceLabel: id.replace(/_/g, " "), description: "Permission fixture",
            sourceDescription: "Permission fixture", translationContext: "Directory",
            channel: channel.includes(id), grantable: id !== "administrator"}));
    }

    function expectedServerKeys() {
        let keys = ["server.overview.name", "server.overview.username", "server.overview.description",
            "server.overview.system-channel", "server.overview.afk-timeout", "server.tag.text", "server.tag.pack", "server.tag.icon",
            "server.tag.colour", "server.notifications.mode", "server.members"];
        if (directory.canEditSelectedServer)
            keys.push("server.overview.avatar");
        if (directory.roles.length > 0) {
            keys = keys.concat(["server.roles.name", "server.roles.colour", "server.roles.hoist"]);
            keys = keys.concat(directory.permissionOptions.map(option => "server.roles.permission/" + option.id));
        }
        if (directory.canViewSelectedInvites)
            keys.push("server.invites");
        if (!directory.selectedServerRolesEnabled && directory.isSelectedServerOwner) {
            keys.push("server.activation.preview");
            if (directory.activationPreview.everyonePermissions !== undefined)
                keys = keys.concat(directory.permissionOptions.map(option => "server.activation.permissions/" + option.id));
        }
        return keys;
    }

    function expectedChannelKeys(voice, manage, permissions) {
        let keys = ["channel.general.name"];
        if (voice && manage)
            keys = keys.concat(["channel.media.voice-bitrate", "channel.media.stream-audio-bitrate",
                "channel.media.stream-max-bitrate", "channel.media.stream-max-height", "channel.media.stream-max-fps",
                "channel.media.voice-region"]);
        if (permissions && directory.overwriteTargetRows.length > 0)
            keys = keys.concat(directory.permissionOptions.filter(option => option.channel)
                .map(option => "channel.permissions/" + option.id));
        return keys;
    }

    function assertEntryRoutes(dialog, expected) {
        for (const key of expected) {
            const entry = dialog.searchModel.entry(key);
            dialog.searchModel.query = entry.title;
            dialog.searchSession.activate(key);
            if (entry.availability === App.SettingsSearchEntry.NeedsTarget) {
                compare(dialog.searchSession.mode, SettingsSearchSession.ChoosingTarget, key + " waits for explicit target");
                verify(entry.targetKind !== App.SettingsSearchEntry.Direct, key + " nested target kind");
                dialog.searchSession.backToResults();
            } else {
                tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page, 5000, key + " actual route");
                const anchor = dialog.searchSession.anchors[key];
                verify(anchor !== undefined, key + " anchor exists");
                compare(anchor.entry, entry, key + " same descriptor");
                compare(anchor.registeredKey, key, key + " registered once by key");
                verify(anchor.targetItem !== null && anchor.viewport !== null, key + " real destination");
                verify(anchor.targetItem.visible, key + " visible destination");
                verify(anchor.highlighted, key + " revealed");
            }
        }
    }

    function isInside(item, ancestor) {
        for (let current = item; current; current = current.parent) {
            if (current === ancestor)
                return true;
        }
        return false;
    }

    function assertControlFixtures(dialog, fixtures, expected) {
        for (const fixture of fixtures) {
            const key = fixture[0];
            if (!expected.includes(key))
                continue;
            const entry = dialog.searchModel.entry(key);
            verify(entry !== null, key + " editable control descriptor");
            if (!entry.included)
                continue;
            dialog.searchModel.query = entry.title;
            dialog.searchSession.activate(key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            const anchor = dialog.searchSession.anchors[key];
            verify(anchor !== undefined && anchor.targetItem !== null, key + " control anchor");
            if (fixture.length === 1)
                verify(anchor.focusItem !== null && anchor.focusItem.checked !== undefined,
                    key + " actual unnamed checkbox is the focus control");
            for (const name of fixture.slice(1)) {
                const control = anchor.targetItem.objectName === name ? anchor.targetItem : child(anchor.targetItem, name);
                verify(control !== null, name + " real editable control");
                verify(isInside(control, anchor.targetItem), name + " belongs to " + key + " anchor");
                compare(anchor.entry, entry, name + " uses the registered descriptor");
            }
        }
    }

    function test_independentUserCoverageConditions_data() {
        return [
            {tag: "rnnoise", suppression: "rnnoise", background: "off", mobile: false, spaces: true, activities: true, updates: true},
            {tag: "off-minimal-mobile", suppression: "off", background: "blur", mobile: true, spaces: false, activities: false, updates: false},
            {tag: "webrtc-image", suppression: "webrtc", background: "image", mobile: false, spaces: false, activities: false, updates: true}];
    }

    function test_independentUserCoverageConditions(data) {
        audio.noiseSuppression = data.suppression;
        media.cameraBackgroundMode = data.background;
        directory.spacesEnabled = data.spaces;
        session.activities.supported = data.activities;
        updateManager.state = data.updates ? 1 : App.UpdateState.Disabled;
        const dialog = userSettings({mobile: data.mobile});
        const expected = expectedUserKeys(data.mobile);
        assertCoverage(dialog.searchModel, expected, data.tag);
        assertEntryRoutes(dialog, expected);
        compare(dialog.searchSession.anchors["user.account.profile-banner"].focusItem,
                child(dialog, "profileChooseBannerButton"));
        for (const key of ["user.account.profile-banner", "user.profile-appearance.customize"]) {
            dialog.searchModel.query = dialog.searchModel.entry(key).title;
            dialog.searchSession.activate(key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            compare(dialog.sectionIds[dialog.currentPage], "profile-appearance");
        }
        assertControlFixtures(dialog, [
            ["user.account.display-name", "displayNameField"], ["user.account.server-tag", "serverTagChoice"],
            ["user.account.password", "changePassword"],
            ["user.profile-appearance.customize", "profileAppearanceButton"],
            ["user.appearance.theme", "appearanceCatalogButton"],
            ["user.general.scale", "interfaceScaleBox"], ["user.general.language", "languageBox"],
            ["user.general.autoplay", "autoPlayMediaSwitch"], ["user.general.call-proxy", "callProxyButton"],
            ["user.general.overlay-enabled", "voiceOverlaySwitch"], ["user.general.overlay-move", "voiceOverlayEditButton"],
            ["user.general.overlay-corner", "overlayCornerBox"], ["user.general.overlay-only-speakers", "overlayOnlySpeakingSwitch"],
            ["user.general.notification-mode", "messageNotificationModeBox"], ["user.general.notification-corner", "notificationCornerBox"], ["user.general.keep-awake", "keepSystemAwakeCheckBox"],
            ["user.general.keep-displays-on", "keepDisplaysOnCheckBox"],
            ["user.audio.input-device", "inputDeviceBox"], ["user.audio.output-device", "outputDeviceBox"],
            ["user.audio.mic-volume", "inputVolumeSlider"], ["user.audio.master-volume", "masterVolumeSlider"],
            ["user.audio.notification-volume", "notificationVolumeSlider"], ["user.audio.mic-test", "micTestButton"],
            ["user.audio.noise-suppression", "noiseSuppressionBox"],
            ["user.audio.rnnoise-threshold", "rnnoiseThresholdSlider"],
            ["user.audio.echo-cancellation"], ["user.audio.auto-gain-control"],
            ["user.audio.activity-auto-listen", "activityAutoListenSwitch"], ["user.audio.input-sensitivity", "inputSensitivityMeter"],
            ["user.video.camera-background-mode", "cameraBackgroundModeBox"],
            ["user.video.camera-background-image", "cameraBackgroundImageButton"], ["user.video.bitrate-mode", "bitrateModeBox"],
            ["user.video.acceleration", "videoEncoderBox", "refreshVideoEncodersButton"],
            ["user.video.screen-encoder", "screenEncoderBox"],
            ["user.video.dynamic-preview", "disableDynamicStreamPreviewCheckBox"],
            ["user.video.window-capture", "windowCaptureMethodBox"], ["user.video.activity-resolution", "activityVideoResolutionBox"],
            ["user.video.activity-size", "activityVideoWidth", "activityVideoHeight", "applyActivityVideoSize"],
            ["user.video.activity-fps", "activityVideoFpsBox"], ["user.video.local-preview-fps", "localPreviewFpsBox"],
            ["user.advanced.client-logs", "logProblemDescription", "sendLogsButton", "exportLogsButton"],
            ["user.advanced.channel", "updateTrackBox"], ["user.advanced.version", "releaseBox"],
            ["user.advanced.update-actions", "updateActionButton"],
            ["user.spaces.monitor-playback", "spaceMonitorPlayback"], ["user.spaces.movement", "spaceMovementMode"],
            ["user.spaces.auto-join-voice", "spaceAutoJoinVoice"]], expected);
        // Record/clear/reset are related actions in each original action row.
        if (!data.mobile) {
            for (let index = 0; index < originalActions.count; ++index) {
                const key = "user.keybinds/" + originalActions.objectAt(index).action;
                dialog.searchSession.activate(key);
                tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
                const row = dialog.searchSession.anchors[key].targetItem;
                for (const name of ["keybindRecorder", "keybindClearButton", "keybindResetButton"])
                    verify(child(row, name) !== null, key + " owns " + name);
            }
        }
    }

    function test_independentServerCoverageConditions() {
        const dialog = serverSettings();
        directory.permissionOptions = originalPermissionFixture();
        assertCoverage(dialog.searchModel, expectedServerKeys(), "server default");
        assertEntryRoutes(dialog, expectedServerKeys());
        assertControlFixtures(dialog, [["server.overview.avatar", "serverAvatarButton"],
            ["server.overview.name", "serverNameSettingField"], ["server.overview.username", "serverUsernameSettingField"],
            ["server.overview.description", "serverDescriptionSettingField"], ["server.overview.system-channel", "systemChannelBox"],
            ["server.overview.afk-timeout", "serverAfkTimeoutField"],
            ["server.tag.text", "serverTagTextField"], ["server.tag.pack", "serverTagPackPalette"],
            ["server.tag.icon", "serverTagIconPalette"], ["server.tag.colour", "serverTagColorPalette"],
            ["server.notifications.mode", "messageNotificationModeBox"]], expectedServerKeys());
        dialog.chooseRole(directory.roles[0]);
        const roleFixtures = [["server.roles.name", "serverRoleNameField"], ["server.roles.colour", "serverRoleColorPicker"],
            ["server.roles.hoist", "serverRoleHoistSwitch"]];
        for (const option of directory.permissionOptions)
            roleFixtures.push(["server.roles.permission/" + option.id, "rolePermission_" + option.id]);
        assertControlFixtures(dialog, roleFixtures, expectedServerKeys());
        directory.selectedServerRolesEnabled = false;
        directory.activationPreview = {everyonePermissions: []};
        assertCoverage(dialog.searchModel, expectedServerKeys(), "server full activation with role targets");
        assertEntryRoutes(dialog, expectedServerKeys());
        for (const option of directory.permissionOptions) {
            const key = "server.activation.permissions/" + option.id;
            dialog.searchSession.activate(key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            const anchor = dialog.searchSession.anchors[key];
            verify(child(anchor.targetItem, "rolePermission_" + option.id) !== null, key + " real activation control");
        }
        directory.activationPreview = {};
        assertCoverage(dialog.searchModel, expectedServerKeys(), "activation preview not loaded");
        directory.selectedServerRolesEnabled = true;
        directory.canEditSelectedServer = false;
        directory.canCreateSelectedInvite = false;
        directory.canManageSelectedInvites = false;
        const readOnlyServerFields = ["server.overview.name", "server.overview.username", "server.overview.description",
            "server.overview.system-channel", "server.overview.afk-timeout", "server.tag.text", "server.tag.pack", "server.tag.icon", "server.tag.colour"];
        assertCoverage(dialog.searchModel, expectedServerKeys(), "server view-only invites", readOnlyServerFields);
        directory.canViewSelectedInvites = false;
        directory.roles = [];
        assertCoverage(dialog.searchModel, expectedServerKeys(), "server hidden avatar/invites/roles", readOnlyServerFields);
        assertEntryRoutes(dialog, expectedServerKeys());
        directory.selectedServerRolesEnabled = false;
        directory.activationPreview = {everyonePermissions: []};
        assertCoverage(dialog.searchModel, expectedServerKeys(), "server owner activation", readOnlyServerFields);
        assertEntryRoutes(dialog, expectedServerKeys());
        directory.isSelectedServerOwner = false;
        assertCoverage(dialog.searchModel, expectedServerKeys(), "server nonowner activation hidden", readOnlyServerFields);
    }

    function test_independentChannelCoverageConditions() {
        const dialog = channelSettings();
        directory.permissionOptions = originalPermissionFixture();
        assertCoverage(dialog.searchModel, expectedChannelKeys(true, true, true), "voice default");
        assertEntryRoutes(dialog, expectedChannelKeys(true, true, true));
        pickChannelTarget(dialog, 0);
        const fixtures = [["channel.general.name", "channelSettingsNameField"],
            ["channel.media.voice-bitrate", "channelVoiceBitrate"], ["channel.media.stream-audio-bitrate", "channelStreamAudioBitrate"],
            ["channel.media.stream-max-bitrate", "channelStreamMaxBitrate"], ["channel.media.stream-max-height", "channelStreamMaxHeight"],
            ["channel.media.stream-max-fps", "channelStreamMaxFps"], ["channel.media.voice-region", "channelVoiceRegion"]];
        for (const option of directory.permissionOptions.filter(option => option.channel))
            fixtures.push(["channel.permissions/" + option.id, "channelPermission_" + option.id]);
        assertControlFixtures(dialog, fixtures, expectedChannelKeys(true, true, true));
        dialog.openFor(11, "Text value never indexed");
        assertCoverage(dialog.searchModel, expectedChannelKeys(false, true, true), "text media hidden");
        directory.canManageSelectedServer = false;
        const readOnlyChannelFields = ["channel.general.name"];
        assertCoverage(dialog.searchModel, expectedChannelKeys(false, false, true), "text read-only", readOnlyChannelFields);
        directory.canEditSelectedChannelOverwrites = false;
        assertCoverage(dialog.searchModel, expectedChannelKeys(false, false, false), "permissions hidden", readOnlyChannelFields);
        directory.canEditSelectedChannelOverwrites = true;
        directory.overwriteTargetRows = [];
        assertCoverage(dialog.searchModel, expectedChannelKeys(false, false, true), "no visible targets", readOnlyChannelFields);
    }

    function test_realInputBilingualAndLongQueryResponsiveness_data() {
        return [{tag: "en", language: "en"}, {tag: "ru", language: "ru"}];
    }

    function test_realInputBilingualAndLongQueryResponsiveness(data) {
        failOnWarning(/DelegateModel.*cancel/i);
        languageSettings.language = data.language;
        const dialog = userSettings();
        const input = child(dialog, "settingsSearchInput");
        const samples = [];
        // First pass warms Qt controls, the actual model and rendered delegates.
        for (let repeat = 0; repeat < 4; ++repeat) {
            for (const query of ["microphone", "микрофон", "микор", "vbrjh"]) {
                input.forceActiveFocus();
                keyClick(Qt.Key_A, Qt.ControlModifier);
                keyClick(Qt.Key_Backspace);
                waitForPolish(dialog.contentItem);
                verify(waitForRendering(dialog.contentItem));
                const start = Date.now();
                if (/^[a-z]+$/.test(query)) {
                    for (const character of query)
                        keyClick(character, Qt.NoModifier, 0);
                } else {
                    input.insert(0, query);
                    keyClick(Qt.Key_Space, Qt.NoModifier, 0);
                }
                compare(dialog.searchModel.query.trim(), query, "Real key input reaches the actual model");
                const matched = [];
                for (let index = 0; index < dialog.searchSession.resultCount; ++index)
                    matched.push(dialog.searchSession.keyAt(index));
                verify(matched.includes("user.audio.input-device"), query + " matches the actual input-device result in " + data.language);
                verify(waitForRendering(dialog.contentItem));
                if (repeat > 0)
                    samples.push(Date.now() - start);
            }
        }
        const captures = uiTestHarness.captureDirectory();
        if (captures)
            grabImage(dialog.contentItem.parent).save(captures + "/user-real-input-" + data.language + ".png");
        const longWord = "a".repeat(32760);
        const longQuery = longWord + "x";
        const window = dialog.contentItem.Window.window;
        input.remove(0, input.length);
        input.insert(0, longWord);
        keyClick(Qt.Key_End);
        // Render the prepared text before timing the next native key event.
        verify(waitForPolish(window));
        window.update();
        verify(waitForRendering(dialog.contentItem));

        let renderedTime = 0;
        let callbackTime = 0;
        const observeFrame = () => {
            if (renderedTime === 0 && dialog.searchModel.query === longQuery)
                renderedTime = Date.now();
        };
        // QtTest can deliver the response frame inside keyClick().
        window.frameSwapped.connect(observeFrame);
        try {
            const start = Date.now();
            keyClick(Qt.Key_X, Qt.NoModifier, 0);
            const keyLatency = Date.now() - start;
            compare(dialog.searchModel.query.length, 32761, "Qt native input delivers the full long query");
            verify(dialog.searchModel.query === longQuery, "Search never truncates the native field text");
            Qt.callLater(() => { callbackTime = Date.now(); });
            tryVerify(() => callbackTime !== 0 && renderedTime !== 0, 1000,
                "The long query runs the next callback and renders a frame");
            const longLatency = Math.max(renderedTime, callbackTime) - start;
            console.info("SETTINGS_SEARCH_INPUT_MS", data.language, "typed-query-render samples", JSON.stringify(samples),
                "32761-units-event-and-render", longLatency, "actual-documents", dialog.searchModel.includedKeys().length,
                "key-event", keyLatency, "next-callback", callbackTime - start, "frame", renderedTime - start);
            verify(longLatency < 250, "One native long-query key event and rendered response must finish within 250 ms; got " + longLatency + " ms");
        } finally {
            window.frameSwapped.disconnect(observeFrame);
        }
    }

    function test_fixtureRegistrationInventory() {
        const item = fixture();
        assertCoverage(item.model, ["input", "volume", "permission"], "fixture");
    }

    function channelSettings(properties, channelId, beforeOpen) {
        directory.selectedServerId = 1;
        directory.canManageSelectedServer = true;
        directory.canEditSelectedChannelOverwrites = true;
        directory.voiceChannels = [{id: 10, name: "Lounge"}];
        directory.voiceRegionOptions = [{value: "cz", label: "Czechia"}];
        directory.voiceRegionsAvailable = true;
        directory.permissionOptions = [
            {id: "view_channel", label: "View channels", sourceLabel: "View channels", description: "See channels and their members.", sourceDescription: "See channels and their members.", translationContext: "Directory", channel: true, grantable: true},
            {id: "manage_server", label: "Manage server", sourceLabel: "Manage server", description: "Manage the server.", sourceDescription: "Manage the server.", translationContext: "Directory", channel: false, grantable: true}];
        directory.overwriteTargetRows = [{targetType: "role", targetId: 2, label: "Builders", canEdit: true}, {targetType: "member", targetId: 2, label: "Visible read-only", canEdit: false}];
        directory.channelOverwrites = [{targetType: "role", targetId: 2, allow: ["view_channel"], deny: []}];
        directory.channelOverwritesChannelId = channelId ?? 10;
        const dialog = load("ChannelSettingsDialog", Object.assign({directory: directory}, properties ?? {}));
        if (beforeOpen)
            beforeOpen(dialog);
        dialog.openFor(channelId ?? 10, "Lounge");
        tryCompare(dialog, "opened", true);
        verify(dialog.searchModel !== undefined, "Channel settings owns its local search model");
        return dialog;
    }

    function pickChannelTarget(dialog, index) {
        const picker = child(dialog, "channelOverwriteTarget");
        picker.currentIndex = index;
        picker.activated(index);
    }

    function test_channelPickerRetainsTupleThroughReorderRenameAndLanguage() {
        failOnWarning(/Binding loop detected|TypeError/);
        const dialog = channelSettings();
        const editor = child(dialog, "channelPermissionEditor");
        const picker = child(dialog, "channelOverwriteTarget");
        directory.overwriteTargetRows = [
            {targetType: "role", targetId: 2, label: "Role A", canEdit: true},
            {targetType: "member", targetId: 3, label: "Member B", canEdit: true},
            {targetType: "role", targetId: 4, label: "Role C", canEdit: true}];
        pickChannelTarget(dialog, 1);
        editor.setPermission("view_channel", 2);
        const initialCalls = directory.roleCallCount;
        let explicitChoices = 0;
        const countChoice = () => ++explicitChoices;
        editor.targetChosenExplicitly.connect(countChoice);
        try {
            directory.overwriteTargetRows = [
                {targetType: "role", targetId: 4, label: "Role C renamed", canEdit: true},
                {targetType: "role", targetId: 2, label: "Role A", canEdit: true},
                {targetType: "member", targetId: 3, label: "Member B renamed", canEdit: true}];
            compare(picker.currentIndex, 2, "Refresh aligns the picker with the retained member tuple");
            for (const language of ["ru", "en"]) {
                languageSettings.language = language;
                const expected = (language === "ru" ? "Участник: " : "Member: ") + "Member B renamed";
                compare(picker.currentIndex, 2, "A localized display model also retains the selected tuple");
                compare(picker.currentText, expected);
                compare(dialog.searchModel.entry("channel.permissions/view_channel").targetLabel, expected);
                compare(editor.targetType, "member");
                compare(editor.targetId, 3);
                compare(editor.explicitTargetType, "member");
                compare(editor.explicitTargetId, 3);
                compare(editor.allow, []);
                compare(editor.deny, ["view_channel"]);
                verify(editor.draftDirty);
            }
            compare(explicitChoices, 0, "Refresh and translation do not choose a target");
            compare(directory.roleCallCount, initialCalls, "Refresh and translation do not load or write");
            child(dialog, "saveChannelOverwriteButton").clicked();
            compare(directory.lastRoleCall.action, "overwrite");
            compare(directory.lastRoleCall.targetType, "member");
            compare(directory.lastRoleCall.targetId, 3, "Save uses exactly the tuple displayed by the picker");
            compare(directory.lastRoleCall.deny, ["view_channel"]);
        } finally {
            editor.targetChosenExplicitly.disconnect(countChoice);
        }
    }

    function test_channelSelectedIdentityInResults_data() {
        return [
            {tag: "available-en", language: "en", index: 0, prefix: "Role: ", editable: true},
            {tag: "disabled-en", language: "en", index: 1, prefix: "Member: ", editable: false},
            {tag: "available-ru", language: "ru", index: 0, prefix: "Роль: ", editable: true},
            {tag: "disabled-ru", language: "ru", index: 1, prefix: "Участник: ", editable: false}];
    }

    function test_channelSelectedIdentityInResults(data) {
        failOnWarning(/Binding loop detected|TypeError/);
        const dialog = channelSettings();
        const rawName = "<b>TargetZebraQuasar</b>";
        directory.overwriteTargetRows = [
            {targetType: "role", targetId: 2, label: rawName, canEdit: true},
            {targetType: "member", targetId: 2, label: rawName, canEdit: false}];
        languageSettings.language = data.language;
        pickChannelTarget(dialog, data.index);
        const entry = dialog.searchModel.entry("channel.permissions/view_channel");
        const expected = data.prefix + rawName;
        dialog.searchModel.query = "View channels";
        const list = child(dialog, "settingsSearchResultsList");
        tryCompare(list, "count", 1);
        tryVerify(() => list.itemAtIndex(0) !== null);
        const row = list.itemAtIndex(0);
        const identity = child(row, "settingsSearchTarget-" + entry.key);
        verify(identity !== null, "Selected target identity is a distinct result line");
        verify(identity.visible);
        compare(identity.text, expected);
        compare(identity.textFormat, Text.PlainText, "Account-controlled target name stays plain text");
        compare(entry.targetLabel, expected);
        const picker = child(dialog, "channelOverwriteTarget");
        compare(picker.currentText, expected, "Picker and metadata use the same localized display value");
        compare(picker.contentItem.textFormat, Text.PlainText);
        compare(entry.availability, data.editable ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled);
        if (!data.editable) {
            const reason = child(row, "settingsSearchAvailability-" + entry.key);
            verify(reason.visible, "Disabled identity does not replace its reason");
            verify(reason.text.includes(entry.disabledReason));
            verify(entry.disabledReason.length > 0);
        }
        verify(row.Accessible.description.includes(expected));
        const captures = uiTestHarness.captureDirectory();
        if (captures) {
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            grabImage(dialog.contentItem.parent).save(captures + "/channel-selected-" + data.tag + ".png");
        }
        dialog.searchModel.query = "TargetZebraQuasar";
        compare(dialog.searchSession.resultCount, 0, "Even explicit display identity never enters match documents");
        compare(directory.roleCallCount, 1);
    }

    function test_channelScopeAndInstanceIsolation() {
        const first = channelSettings();
        const second = channelSettings({}, 11);
        verify(first.searchModel !== second.searchModel);
        verify(first.searchModel.includedKeys().every(key => key.startsWith("channel.")));
        for (const query of ["microphone", "Builders", "Visible read-only", "Lounge"]) {
            first.searchModel.query = query;
            compare(first.searchSession.resultCount, 0, "Values and other settings scopes are not indexed");
        }
        compare(second.searchModel.query, "");
        compare(directory.roleCallCount, 2, "Only the existing open loads are allowed");
    }

    function test_textChannelHidesVoiceMedia() {
        const dialog = channelSettings({}, 11);
        verify(!dialog.searchModel.includedKeys().some(key => key.startsWith("channel.media.")));
        dialog.openFor(10, "Lounge");
        verify(dialog.searchModel.includedKeys().includes("channel.media.voice-bitrate"));
        directory.canManageSelectedServer = false;
        verify(!dialog.searchModel.includedKeys().some(key => key.startsWith("channel.media.")));
        compare(dialog.searchModel.entry("channel.general.name").availability, App.SettingsSearchEntry.Disabled);
        verify(dialog.searchModel.entry("channel.general.name").included);
        directory.canEditSelectedChannelOverwrites = false;
        verify(!dialog.searchModel.includedKeys().some(key => key.startsWith("channel.permissions/")));
        verify(!child(dialog, "channelPermissionsTab").visible);
    }

    function test_allChannelControlsCovered() {
        const dialog = channelSettings();
        const keys = dialog.searchModel.includedKeys();
        for (const key of ["channel.general.name", "channel.media.voice-bitrate", "channel.media.stream-audio-bitrate", "channel.media.stream-max-bitrate", "channel.media.stream-max-height", "channel.media.stream-max-fps", "channel.media.voice-region", "channel.permissions/view_channel"])
            verify(keys.includes(key), key + " exists before visiting its page");
        verify(!keys.includes("channel.permissions/manage_server"));
        dialog.searchModel.query = "View channels";
        compare(dialog.searchSession.resultCount, 1, "One permission result for both targets");
        for (const key of keys.filter(key => !key.startsWith("channel.permissions/"))) {
            dialog.searchModel.query = dialog.searchModel.entry(key).title;
            dialog.searchSession.activate(key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            verify(dialog.searchSession.anchors[key].highlighted, key);
            verify(dialog.searchSession.anchors[key].focusItem.activeFocus, key + " focuses the existing control");
        }
    }

    function test_defaultOverwriteTargetIsNotExplicit() {
        const dialog = channelSettings();
        const editor = child(dialog, "channelPermissionEditor");
        compare(editor.targetType, "role");
        compare(editor.targetId, 2);
        compare(editor.explicitTargetType, "");
        compare(editor.explicitTargetId, -1);
        compare(dialog.searchModel.entry("channel.permissions/view_channel").availability, App.SettingsSearchEntry.NeedsTarget);
        child(dialog, "channelPermissionsTab").clicked();
        verify(child(dialog, "channelPermission_view_channel").enabled, "Normal automatic-first editing remains usable");
        let choices = 0;
        const countChoice = () => ++choices;
        editor.targetChosenExplicitly.connect(countChoice);
        try {
            editor.load();
            directory.rolesChanged();
            compare(choices, 0);
            dialog.searchModel.query = "View channels";
            dialog.searchSession.activate("channel.permissions/view_channel");
            compare(dialog.searchSession.mode, SettingsSearchSession.ChoosingTarget);
            const anchor = dialog.searchSession.anchors["channel.permissions/view_channel"];
            verify(!anchor || !anchor.highlighted);
            pickChannelTarget(dialog, 0);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            compare(choices, 1);
            compare(editor.explicitTargetType, "role");
            compare(editor.explicitTargetId, 2);
        } finally {
            editor.targetChosenExplicitly.disconnect(countChoice);
        }
    }

    function test_readOnlyOverwriteTargetIncluded() {
        failOnWarning(/Binding loop detected/);
        const dialog = channelSettings();
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate("channel.permissions/view_channel");
        compare(dialog.searchSession.mode, SettingsSearchSession.ChoosingTarget);
        pickChannelTarget(dialog, 1);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        const entry = dialog.searchModel.entry("channel.permissions/view_channel");
        verify(entry.included);
        compare(entry.availability, App.SettingsSearchEntry.Disabled);
        verify(entry.disabledReason.length > 0);
        const reason = child(dialog, "searchReason-" + entry.key);
        verify(reason.visible);
        compare(reason.text, entry.disabledReason);
        verify(!child(dialog, "channelPermission_view_channel").enabled);
        compare(directory.roleCallCount, 1);
    }

    function test_overwritePickCancelAndLateLoad() {
        const dialog = channelSettings();
        const editor = child(dialog, "channelPermissionEditor");
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate("channel.permissions/view_channel");
        const generation = dialog.searchSession.generation;
        child(dialog, "settingsSearchBack").clicked();
        editor.load();
        directory.rolesChanged();
        dialog.searchSession.resume(generation);
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        compare(dialog.searchSession.pendingKey, "");
        dialog.searchSession.activate("channel.permissions/view_channel");
        dialog.close();
        compare(dialog.searchSession.pendingKey, "", "Close cancels before the closing animation finishes");
        compare(editor.explicitTargetId, -1);
        editor.load();
        dialog.searchSession.resume(generation);
        compare(dialog.searchSession.pendingKey, "");
        compare(directory.lastRenamedChannelId, -1);
        compare(directory.lastMediaChannelId, -1);
        compare(directory.lastRoleCall.action, "loadOverwrites");
    }

    function test_channelNativePickerSelectionAndEscapeCancellation() {
        failOnWarning(/Binding loop detected|TypeError/);
        const dialog = channelSettings();
        const editor = child(dialog, "channelPermissionEditor");
        const picker = child(dialog, "channelOverwriteTarget");
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate("channel.permissions/view_channel");
        tryCompare(picker.popup, "opened", true);
        keyClick(Qt.Key_Down);
        keyClick(Qt.Key_Return);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(editor.explicitTargetType, "member", "The real popup activates its highlighted member");
        compare(editor.explicitTargetId, 2);
        tryCompare(picker.popup, "visible", false);
        const key = "channel.permissions/view_channel";
        verify(dialog.searchSession.anchors[key].highlighted);
        verify(!child(dialog, "channelPermission_view_channel").activeFocus);
        editor.resetExplicitTarget();
        dialog.searchSession.backToResults();
        dialog.searchSession.activate(key);
        tryCompare(picker.popup, "opened", true);
        keyClick(Qt.Key_Up);
        keyClick(Qt.Key_Return);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        tryCompare(picker.popup, "visible", false);
        compare(editor.explicitTargetType, "role");
        verify(dialog.searchSession.anchors[key].highlighted);
        verify(child(dialog, "channelPermission_view_channel").activeFocus, "Available permission retains destination focus after native popup close");
        editor.resetExplicitTarget();
        dialog.searchSession.backToResults();
        dialog.searchSession.activate("channel.permissions/view_channel");
        tryCompare(picker.popup, "opened", true);
        const generation = dialog.searchSession.generation;
        keyClick(Qt.Key_Escape);
        compare(dialog.searchSession.pendingKey, "", "Escape cancels at popup aboutToHide");
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        verify(dialog.searchSession.generation > generation);
        tryCompare(picker.popup, "visible", false);
        pickChannelTarget(dialog, 0);
        dialog.searchSession.resume(generation);
        compare(dialog.searchSession.mode, SettingsSearchSession.Results, "A late ordinary activation cannot revive the canceled route");
        compare(dialog.searchSession.pendingKey, "");
        compare(directory.roleCallCount, 1);
    }

    function test_targetDeletedDuringReveal() {
        const dialog = channelSettings();
        pickChannelTarget(dialog, 0);
        const editor = child(dialog, "channelPermissionEditor");
        const field = child(dialog, "channelPermission_view_channel");
        child(dialog, "settingsSearchInput").forceActiveFocus();
        let callbackGeneration = -1;
        const removeTarget = () => {
            if (!field.activeFocus || callbackGeneration >= 0)
                return;
            callbackGeneration = dialog.searchSession.generation;
            directory.overwriteTargetRows = directory.overwriteTargetRows.slice(1);
            directory.rolesChanged();
        };
        field.activeFocusChanged.connect(removeTarget);
        try {
            dialog.searchModel.query = "View channels";
            dialog.searchSession.activate("channel.permissions/view_channel");
            verify(callbackGeneration >= 0);
            compare(editor.explicitTargetId, -1);
            compare(editor.targetId, -1, "Deletion does not select a replacement");
            compare(dialog.searchSession.pendingKey, "");
            compare(dialog.searchSession.mode, SettingsSearchSession.Results);
            verify(dialog.searchSession.generation > callbackGeneration);
            const anchor = dialog.searchSession.anchors["channel.permissions/view_channel"];
            verify(!anchor || !anchor.highlighted, "The deleted target has no completed anchor");
        } finally {
            field.activeFocusChanged.disconnect(removeTarget);
        }
    }

    function test_searchDoesNotReloadOrSaveChannelDraft() {
        const dialog = channelSettings();
        const editor = child(dialog, "channelPermissionEditor");
        child(dialog, "channelSettingsNameField").text = "Unsaved channel";
        dialog.voiceBitrate = 96;
        editor.setPermission("view_channel", 2);
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate("channel.permissions/view_channel");
        pickChannelTarget(dialog, 0);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(editor.allow, []);
        compare(editor.deny, ["view_channel"], "The already-loaded auto-first draft survives explicit choice");
        for (const language of ["ru", "en"]) {
            languageSettings.language = language;
            dialog.searchSession.backToResults();
            dialog.searchSession.activate("channel.permissions/view_channel");
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            directory.rolesChanged();
            compare(editor.deny, ["view_channel"]);
        }
        compare(child(dialog, "channelSettingsNameField").text, "Unsaved channel");
        compare(dialog.voiceBitrate, 96);
        compare(directory.roleCallCount, 1);
        compare(directory.lastRenamedChannelId, -1);
        compare(directory.lastMediaChannelId, -1);
    }

    function test_channelTupleSwapDuringFocusInvalidatesReveal_data() {
        return [{tag: "same-id-other-type", targetType: "member", targetId: 2}, {tag: "same-type-other-id", targetType: "role", targetId: 3}];
    }

    function test_channelTupleSwapDuringFocusInvalidatesReveal(data) {
        const dialog = channelSettings();
        directory.overwriteTargetRows = directory.overwriteTargetRows.map((target, index) => Object.assign({}, target,
            index === 1 ? {canEdit: true, targetType: data.targetType, targetId: data.targetId} : {canEdit: true}));
        directory.rolesChanged();
        pickChannelTarget(dialog, 0);
        const field = child(dialog, "channelPermission_view_channel");
        child(dialog, "settingsSearchInput").forceActiveFocus();
        let callbackGeneration = -1;
        const swapTarget = () => {
            if (!field.activeFocus || callbackGeneration >= 0)
                return;
            callbackGeneration = dialog.searchSession.generation;
            pickChannelTarget(dialog, 1);
        };
        field.activeFocusChanged.connect(swapTarget);
        try {
            dialog.searchModel.query = "View channels";
            dialog.searchSession.activate("channel.permissions/view_channel");
            verify(callbackGeneration >= 0, "A real focus callback changed one part of the target tuple");
            compare(child(dialog, "channelPermissionEditor").targetType, data.targetType);
            compare(child(dialog, "channelPermissionEditor").targetId, data.targetId);
            compare(dialog.searchSession.mode, SettingsSearchSession.Results);
            compare(dialog.searchSession.pendingKey, "");
            verify(dialog.searchSession.generation > callbackGeneration);
            verify(!dialog.searchSession.anchors["channel.permissions/view_channel"].highlighted);
        } finally {
            field.activeFocusChanged.disconnect(swapTarget);
        }
    }



    function test_channelNormalLoadHydratesUntouchedDraftAndPreservesEditedDraft() {
        const dialog = channelSettings();
        const editor = child(dialog, "channelPermissionEditor");
        directory.channelOverwrites = [];
        editor.load();
        compare(editor.allow, []);
        directory.channelOverwrites = [{targetType: "role", targetId: 2, allow: ["view_channel"], deny: []}];
        directory.rolesChanged();
        compare(editor.allow, ["view_channel"], "The normal late load hydrates the auto-first editor");
        compare(editor.explicitTargetId, -1);
        editor.setPermission("view_channel", 2);
        directory.rolesChanged();
        compare(editor.allow, []);
        compare(editor.deny, ["view_channel"], "Capability or data refresh preserves the edited draft");
        compare(editor.explicitTargetId, -1);
    }

    function test_channelGrantableOptionsShareFormMetadata() {
        failOnWarning(/TypeError/);
        const dialog = channelSettings();
        pickChannelTarget(dialog, 0);
        directory.permissionOptions = directory.permissionOptions.map(option => Object.assign({}, option, {grantable: false}));
        const entry = dialog.searchModel.entry("channel.permissions/view_channel");
        verify(entry.included);
        compare(entry.availability, App.SettingsSearchEntry.Disabled);
        verify(!child(dialog, "channelPermission_view_channel").enabled);
        compare(child(dialog, "searchReason-" + entry.key).text, entry.disabledReason);
        verify(entry.disabledReason.length > 0);
        verify(!dialog.searchModel.includedKeys().includes("channel.permissions/manage_server"));
        compare(directory.roleCallCount, 1);
    }

    function test_channelOverwriteWriteResponses() {
        const dialog = channelSettings();
        const editor = child(dialog, "channelPermissionEditor");
        pickChannelTarget(dialog, 0);
        editor.setPermission("view_channel", 2);
        child(dialog, "saveChannelOverwriteButton").clicked();
        compare(directory.lastRoleCall.action, "overwrite");
        directory.channelOverwritesChannelId = -1;
        directory.channelOverwrites = [{targetType: "role", targetId: 2, allow: [], deny: ["view_channel"]}];
        directory.channelOverwritesChannelId = 10;
        directory.finishChannelOverwrite(true);
        directory.rolesChanged();
        compare(editor.draftDirty, false, "A successful explicit save becomes clean");
        directory.channelOverwrites = [{targetType: "role", targetId: 2, allow: ["view_channel"], deny: []}];
        directory.rolesChanged();
        compare(editor.allow, ["view_channel"], "Clean saved state can hydrate later updates");
        editor.setPermission("view_channel", 2);
        child(dialog, "resetChannelOverwriteButton").clicked();
        compare(directory.lastRoleCall.action, "deleteOverwrite");
        directory.channelOverwritesChannelId = -1;
        directory.channelOverwrites = [];
        directory.channelOverwritesChannelId = 10;
        directory.finishChannelOverwrite(true);
        directory.rolesChanged();
        compare(editor.allow, []);
        compare(editor.deny, [], "Confirmed reset returns the editor to Inherit");
        compare(editor.draftDirty, false);
        editor.setPermission("view_channel", 1);
        child(dialog, "saveChannelOverwriteButton").clicked();
        directory.finishChannelOverwrite(false);
        directory.rolesChanged();
        compare(editor.allow, ["view_channel"], "A failed save preserves the edited draft");
        verify(editor.draftDirty);
        child(dialog, "resetChannelOverwriteButton").clicked();
        directory.finishChannelOverwrite(false);
        compare(editor.allow, ["view_channel"], "A failed reset preserves the draft too");
        verify(editor.draftDirty);
    }

    function test_channelWriteWaitsForAuthoritativeSameChannelReply() {
        const dialog = channelSettings();
        const editor = child(dialog, "channelPermissionEditor");
        pickChannelTarget(dialog, 0);
        editor.setPermission("view_channel", 2);
        child(dialog, "saveChannelOverwriteButton").clicked();
        directory.rolesChanged();
        compare(editor.deny, ["view_channel"], "An early document notification with old cache does not replace the draft");
        verify(editor.draftDirty);
        directory.channelOverwritesChannelId = -1;
        directory.channelOverwrites = [];
        directory.rolesChanged();
        compare(editor.deny, ["view_channel"], "A successful write's cleared-cache interval preserves the submitted draft");
        verify(editor.draftDirty, "The draft is protected until the authoritative reply");
        directory.channelOverwritesChannelId = 11;
        directory.channelOverwrites = [];
        directory.rolesChanged();
        compare(editor.deny, ["view_channel"], "A different channel cache cannot confirm this draft");
        verify(editor.draftDirty);
        directory.channelOverwrites = [{targetType: "role", targetId: 2, allow: [], deny: ["view_channel"]}];
        directory.channelOverwritesChannelId = 10;
        directory.finishChannelOverwrite(true);
        compare(editor.deny, ["view_channel"]);
        compare(editor.draftDirty, false);
        child(dialog, "resetChannelOverwriteButton").clicked();
        directory.channelOverwritesChannelId = -1;
        directory.channelOverwrites = [];
        compare(editor.deny, ["view_channel"], "Reset also waits through its GET gap");
        verify(editor.draftDirty);
        directory.channelOverwritesChannelId = 10;
        directory.finishChannelOverwrite(true);
        compare(editor.allow, []);
        compare(editor.deny, [], "A loaded empty reply is authoritative Inherit");
        compare(editor.draftDirty, false);
    }

    function test_channelPendingVisibilityAndContextLoss() {
        const dialog = channelSettings();
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate("channel.permissions/view_channel");
        const generation = dialog.searchSession.generation;
        directory.canEditSelectedChannelOverwrites = false;
        compare(dialog.searchSession.pendingKey, "");
        compare(dialog.pendingTargetGeneration, -1);
        verify(!child(dialog, "channelPermissionsTab").visible);
        directory.canEditSelectedChannelOverwrites = true;
        directory.rolesChanged();
        dialog.searchSession.resume(generation);
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        dialog.searchSession.activate("channel.permissions/view_channel");
        dialog.openFor(11, "Other channel");
        compare(dialog.searchSession.pendingKey, "");
        compare(dialog.searchModel.query, "");
        compare(child(dialog, "channelPermissionEditor").explicitTargetId, -1);
    }

    function test_channelEditabilityDuringScroll_data() {
        return [{tag: "gain", gain: true}, {tag: "loss", gain: false}];
    }

    function test_channelEditabilityDuringScroll(data) {
        const dialog = channelSettings();
        pickChannelTarget(dialog, 0);
        const editor = child(dialog, "channelPermissionEditor");
        editor.setPermission("view_channel", 2);
        directory.overwriteTargetRows = directory.overwriteTargetRows.map(target => Object.assign({}, target, {canEdit: !data.gain}));
        directory.rolesChanged();
        const entry = dialog.searchModel.entry("channel.permissions/view_channel");
        const anchor = dialog.searchSession.anchors[entry.key];
        child(dialog, "channelPermissionsTab").clicked();
        waitForPolish(dialog.contentItem);
        anchor.viewport.contentY = 0;
        // A short real viewport makes the existing target/help above the permission scroll.
        dialog.height = 340;
        testCase.Window.window.update();
        verify(waitForRendering(dialog.contentItem));
        console.info("SETTINGS_SEARCH_SCROLL_FIXTURE", data.tag, "dialog", dialog.height, "viewport", anchor.viewport.height,
            "content", anchor.viewport.contentHeight, "target", anchor.targetItem.height,
            "position", anchor.targetItem.mapToItem(anchor.viewport, 0, 0));
        verify(anchor.viewport.contentHeight > anchor.viewport.height, "real compact fixture still requires a native scroll");
        let callbackGeneration = -1;
        const changeEditability = () => {
            if (callbackGeneration >= 0 || !dialog.searchSession.pendingKey)
                return;
            callbackGeneration = dialog.searchSession.generation;
            directory.overwriteTargetRows = directory.overwriteTargetRows.map(target => Object.assign({}, target, {canEdit: data.gain}));
            directory.rolesChanged();
        };
        anchor.viewport.contentYChanged.connect(changeEditability);
        try {
            dialog.searchModel.query = "View channels";
            dialog.searchSession.activate(entry.key);
            verify(callbackGeneration >= 0, "A real native scroll changed only editability");
            compare(dialog.searchSession.generation, callbackGeneration);
            compare(dialog.searchSession.mode, SettingsSearchSession.Page);
            compare(entry.availability, data.gain ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled);
            compare(child(dialog, "channelPermission_view_channel").activeFocus, data.gain);
            const reason = child(dialog, "searchReason-" + entry.key);
            compare(reason.visible, !data.gain);
            verify(anchor.highlighted);
            const point = anchor.targetItem.mapToItem(anchor.viewport, 0, 0);
            verify(point.y >= -1 && point.y + anchor.targetItem.height <= anchor.viewport.height + 1);
            compare(editor.deny, ["view_channel"]);
            compare(directory.roleCallCount, 1);
        } finally {
            anchor.viewport.contentYChanged.disconnect(changeEditability);
        }
    }

    function test_channelSearchLayout_data() {
        return test_serverSearchLayout_data().map(row => row.layout.name === "compact"
            ? Object.assign({}, row, {layout: {name: "compact", width: 460, height: 640, mobile: false}}) : row);
    }

    function test_channelSearchLayout(data) {
        failOnWarning(/Binding loop detected/);
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        let dialog = null;
        try {
            window.width = data.layout.width;
            window.height = data.layout.height;
            Theme.uiScale = data.scale;
            languageSettings.language = data.language;
            dialog = channelSettings({mobile: data.layout.mobile});
            console.info("channel geometry " + data.tag + " window=" + window.width + "x" + window.height
                + " dialog=" + dialog.width + "x" + dialog.height + " mobile=" + dialog.mobile + " compact=" + dialog.compactLayout);
            dialog.searchModel.query = "View channels";
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const captures = uiTestHarness.captureDirectory();
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/channel-results-" + data.tag + ".png");
            dialog.searchSession.activate("channel.permissions/view_channel");
            compare(dialog.searchSession.mode, SettingsSearchSession.ChoosingTarget);
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const picker = child(dialog, "channelOverwriteTarget");
            verify(picker.visible);
            tryCompare(picker.popup, "opened", true);
            const pickerViewport = child(dialog, "channelPermissionsPage").contentItem;
            const pickerPoint = picker.mapToItem(pickerViewport, 0, 0);
            verify(pickerPoint.y >= -1 && pickerPoint.y + picker.height <= pickerViewport.height + 1, "The complete existing picker fits before selection");
            const selectedTab = child(dialog, "channelPermissionsTab");
            const tabsViewport = child(dialog, "channelSettingsTabsViewport");
            const tabPoint = selectedTab.mapToItem(tabsViewport, 0, 0);
            verify(tabPoint.x >= -1 && tabPoint.x + selectedTab.width <= tabsViewport.width + 1, "The selected Permissions tab is fully visible");
            if (captures)
                grabImage(window.contentItem).save(captures + "/channel-picker-" + data.tag + ".png");
            pickChannelTarget(dialog, 1);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            tryCompare(picker.popup, "visible", false);
            const entry = dialog.searchModel.entry("channel.permissions/view_channel");
            const anchor = dialog.searchSession.anchors[entry.key];
            const reason = child(dialog, "searchReason-" + entry.key);
            verify(anchor.highlighted, "The completed destination stays highlighted after native popup close");
            compare(child(dialog, "channelPermission_view_channel").activeFocus, false, "Disabled permission does not regain focus when the popup closes");
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            for (const target of [anchor.targetItem, findServerText(anchor.targetItem, entry.title),
                    child(dialog, "channelPermission_view_channel"), reason]) {
                verify(target !== null);
                const point = target.mapToItem(anchor.viewport, 0, 0);
                verify(point.x >= -1 && point.x + target.width <= anchor.viewport.width + 1, "Full destination width fits " + data.tag + " " + target + " x=" + point.x + " width=" + target.width + " viewport=" + anchor.viewport.width);
                verify(point.y >= -1 && point.y + target.height <= anchor.viewport.height + 1, "Full destination height fits " + data.tag);
            }
            for (const name of ["settingsSearchBack", "closeChannelSettingsButton"]) {
                const button = child(dialog, name);
                const point = button.mapToItem(dialog.contentItem.parent, 0, 0);
                verify(button.visible && point.x >= -1 && point.x + button.width <= dialog.width + 1);
                verify(point.y >= -1 && point.y + button.height <= dialog.height + 1);
                verify(!button.contentItem.truncated, name + " remains legible");
            }
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/channel-destination-" + data.tag + ".png");
            anchor.viewport.contentY = Math.max(0, anchor.viewport.contentHeight - anchor.viewport.height);
            const back = child(dialog, "settingsSearchBack");
            verify(back.visible && back.enabled, "Back stays fixed after distant permission scrolling");
            const lastTab = child(dialog, "channelMediaTab");
            lastTab.forceActiveFocus();
            const lastPoint = lastTab.mapToItem(tabsViewport, 0, 0);
            verify(lastPoint.x >= -1 && lastPoint.x + lastTab.width <= tabsViewport.width + 1, "Keyboard focus reveals the last tab");
            dialog.searchModel.query = dialog.searchModel.entry("channel.media.stream-max-fps").title;
            dialog.searchSession.activate("channel.media.stream-max-fps");
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            const mediaAnchor = dialog.searchSession.anchors["channel.media.stream-max-fps"];
            const mediaPoint = mediaAnchor.targetItem.mapToItem(mediaAnchor.viewport, 0, 0);
            verify(mediaPoint.x >= -1 && mediaPoint.x + mediaAnchor.targetItem.width <= mediaAnchor.viewport.width + 1);
            verify(mediaPoint.y >= -1 && mediaPoint.y + mediaAnchor.targetItem.height <= mediaAnchor.viewport.height + 1);
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const mediaBack = child(dialog, "settingsSearchBack");
            const mediaBackPoint = mediaBack.mapToItem(dialog.contentItem.parent, 0, 0);
            verify(mediaBackPoint.y >= -1 && mediaBackPoint.y + mediaBack.height <= dialog.height + 1,
                "Media Back stays inside dialog y=" + mediaBackPoint.y + " height=" + mediaBack.height);
            for (const name of ["closeChannelSettingsButton", "saveChannelButton"]) {
                const button = child(dialog, name);
                const point = button.mapToItem(dialog.contentItem.parent, 0, 0);
                verify(button.visible && point.x >= -1 && point.x + button.width <= dialog.width + 1, "Media footer action fits " + name);
                verify(point.y >= -1 && point.y + button.height <= dialog.height + 1);
                verify(!button.contentItem.truncated, "Media footer caption fits " + name);
            }
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/channel-media-" + data.tag + ".png");
            compare(directory.roleCallCount, 1);
        } finally {
            if (dialog)
                dialog.close();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function serverSettings(properties, beforeOpen) {
        directory.selectedServerId = 1;
        directory.selectedServerRolesEnabled = true;
        directory.isSelectedServerOwner = true;
        directory.canManageSelectedRoles = true;
        directory.canEditSelectedServer = true;
        directory.canCreateSelectedInvite = true;
        directory.canManageSelectedInvites = true;
        directory.canViewSelectedInvites = true;
        directory.permissionOptions = [{id: "view_channel", label: "View channels",
            description: "See channels and their members.", sourceLabel: "View channels",
            sourceDescription: "See channels and their members.", translationContext: "Directory",
            channel: true, grantable: true}];
        directory.roles = [
            {id: 2, name: "Builders", color: "", hoist: false, isEveryone: false,
                permissions: ["view_channel"], canEdit: true, canDelete: true,
                canMoveUp: false, canMoveDown: true, position: 2},
            {id: 3, name: "Visible read-only", color: "", hoist: false, isEveryone: false,
                permissions: [], canEdit: false, canDelete: false,
                canMoveUp: false, canMoveDown: false, position: 1}
        ];
        const dialog = load("ServerSettingsDialog", Object.assign({directory: directory}, properties ?? {}));
        if (beforeOpen)
            beforeOpen(dialog);
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        verify(dialog.searchModel !== undefined, "Server settings owns its scope-local search model");
        verify(dialog.searchSession !== undefined, "Server settings owns its guarded navigation session");
        return dialog;
    }

    function test_serverScopeIsolation() {
        const dialog = serverSettings();
        verify(dialog.searchModel.includedKeys().every(key => key.indexOf("server.") === 0));
        dialog.searchModel.query = "microphone";
        compare(dialog.searchSession.resultCount, 0);
        dialog.searchModel.query = "Builders";
        compare(dialog.searchSession.resultCount, 0, "Role values are not indexed");
        compare(directory.roleCallCount, 0, "Indexing performs no role writes");
    }

    function test_allServerSectionsCovered() {
        const dialog = serverSettings();
        const keys = dialog.searchModel.includedKeys();
        for (const key of ["server.overview.avatar", "server.overview.name", "server.overview.username",
                "server.overview.description", "server.overview.system-channel", "server.overview.afk-timeout", "server.tag.text",
                "server.tag.pack", "server.tag.icon", "server.tag.colour", "server.notifications.mode",
                "server.roles.name", "server.roles.colour", "server.roles.hoist",
                "server.roles.permission/view_channel", "server.members", "server.invites"])
            verify(keys.indexOf(key) >= 0, key + " exists before visiting the section");
        dialog.searchModel.query = "System messages";
        dialog.searchSession.activate("server.overview.system-channel");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(dialog.page, "overview");
        verify(child(dialog, "systemChannelBox").activeFocus);
        dialog.searchModel.query = "AFK timeout";
        dialog.searchSession.activate("server.overview.afk-timeout");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(dialog.page, "overview");
        verify(child(dialog, "serverAfkTimeoutField").activeFocus);
        compare(directory.roleCallCount, 0);
    }

    function test_permissionTypeNotRepeatedPerRole() {
        const dialog = serverSettings();
        dialog.searchModel.query = "View channels";
        compare(dialog.searchSession.resultCount, 1);
        compare(dialog.searchSession.keyAt(0), "server.roles.permission/view_channel");
        const entry = dialog.searchModel.entry("server.roles.permission/view_channel");
        compare(entry.titleSource, "View channels");
        compare(entry.translationContext, "Directory");
    }

    function test_autoSelectedRoleIsNotExplicit() {
        const dialog = serverSettings();
        compare(dialog.roleId, 2, "The normal editor still has its automatic first role");
        compare(dialog.explicitSearchRoleId, -1);
        const entry = dialog.searchModel.entry("server.roles.permission/view_channel");
        compare(entry.availability, App.SettingsSearchEntry.NeedsTarget);
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate(entry.key);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.ChoosingTarget);
        verify(child(dialog, "serverRoleListPane").visible);
        verify(!child(dialog, "serverRoleEditorPane").visible, "Desktop waits for an explicit role too");
    }

    function test_explicitReadOnlyRoleCanBeOpened() {
        failOnWarning(/Binding loop detected/);
        const dialog = serverSettings();
        dialog.searchModel.query = "View channels";
        dialog.searchSession.activate("server.roles.permission/view_channel");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.ChoosingTarget);
        child(dialog, "serverRole_3").clicked();
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(dialog.explicitSearchRoleId, 3);
        compare(dialog.roleId, 3);
        const entry = dialog.searchModel.entry("server.roles.permission/view_channel");
        compare(entry.availability, App.SettingsSearchEntry.Disabled);
        verify(entry.disabledReason.length > 0);
        verify(!child(child(dialog, "serverRolePermissions"), "rolePermission_view_channel").enabled);
        const reason = child(dialog, "searchReason-server.roles.permission/view_channel");
        verify(reason.visible);
        compare(reason.text, entry.disabledReason);
        const viewport = dialog.searchSession.anchors[entry.key].viewport;
        const position = reason.mapToItem(viewport, 0, 0);
        verify(position.y >= 0 && position.y + reason.height <= viewport.height);
        directory.canManageSelectedRoles = false;
        verify(entry.included);
        compare(entry.availability, App.SettingsSearchEntry.Disabled);
        compare(entry.disabledReason, "");
        compare(reason.visible, false);
        verify(!child(child(dialog, "serverRolePermissions"), "rolePermission_view_channel").enabled);
        compare(directory.roleCallCount, 0);
    }

    function test_rolePickerCancel() {
        const dialog = serverSettings();
        dialog.searchModel.query = "colour";
        dialog.searchSession.activate("server.roles.colour");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.ChoosingTarget);
        const generation = dialog.searchSession.generation;
        verify(dialog.searchSession.handleEscape());
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        child(dialog, "serverRole_3").clicked();
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        compare(dialog.searchSession.pendingKey, "");
        dialog.searchSession.resume(generation);
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
    }

    function test_roleRemovedDuringReveal() {
        const dialog = serverSettings();
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRole_3").clicked();
        compare(dialog.explicitSearchRoleId, 3);
        dialog.searchModel.query = "colour";
        directory.roles = directory.roles.filter(role => role.id !== 3);
        compare(dialog.explicitSearchRoleId, -1);
        dialog.searchSession.activate("server.roles.colour");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.ChoosingTarget);
        const generation = dialog.searchSession.generation;
        directory.roles = [];
        compare(dialog.searchSession.pendingKey, "");
        verify(dialog.searchSession.generation > generation);
        compare(dialog.explicitSearchRoleId, -1);
        verify(!dialog.searchModel.includedKeys().includes("server.roles.colour"));
        directory.selectedServerId = 7;
        directory.selectionChanged();
        tryCompare(dialog, "opened", false);
        compare(dialog.searchSession.pendingKey, "");
    }

    function test_sameRoleDraftIsNotReloaded() {
        const dialog = serverSettings();
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRole_2").clicked();
        child(dialog, "serverRoleNameField").text = "Unsaved builder draft";
        dialog.permissions = [];
        dialog.searchModel.query = "colour";
        dialog.searchSession.activate("server.roles.colour");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(child(dialog, "serverRoleNameField").text, "Unsaved builder draft");
        compare(dialog.permissions.length, 0);
        languageSettings.language = "ru";
        compare(dialog.searchModel.query, "colour");
        compare(child(dialog, "serverRoleNameField").text, "Unsaved builder draft");
        directory.canManageSelectedRoles = false;
        compare(dialog.searchModel.entry("server.roles.colour").availability, App.SettingsSearchEntry.Disabled);
        directory.canManageSelectedRoles = true;
        compare(dialog.searchModel.entry("server.roles.colour").availability, App.SettingsSearchEntry.Available);
        compare(directory.roleCallCount, 0, "Search, language and permission updates never save");
    }

    function test_automaticFirstRoleDraftSurvivesExplicitSearchChoice() {
        failOnWarning(/Binding loop detected/);
        const dialog = serverSettings();
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRoleNameField").text = "Automatic role draft";
        dialog.permissions = [];
        compare(dialog.explicitSearchRoleId, -1);
        dialog.searchModel.query = "colour";
        dialog.searchSession.activate("server.roles.colour");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.ChoosingTarget);
        child(dialog, "serverRole_2").clicked();
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(child(dialog, "serverRoleNameField").text, "Automatic role draft");
        compare(dialog.permissions.length, 0);
        compare(dialog.explicitSearchRoleId, 2);
        compare(directory.roleCallCount, 0);
    }

    function test_serverRoleFieldAnchorsFocusTheirControls() {
        const dialog = serverSettings();
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRole_2").clicked();
        for (const setting of [["server.roles.name", "serverRoleNameField"],
                ["server.roles.colour", "serverRoleColorField"], ["server.roles.hoist", "serverRoleHoistSwitch"]]) {
            dialog.searchModel.query = dialog.searchModel.entry(setting[0]).title;
            dialog.searchSession.activate(setting[0]);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            verify(child(dialog, setting[1]).activeFocus, setting[0] + " focuses its existing control");
        }
    }

    function test_serverRoleAvailabilityUpdatesWithoutReloadingDraft() {
        const dialog = serverSettings();
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRole_2").clicked();
        child(dialog, "serverRoleNameField").text = "Draft survives capability updates";
        dialog.searchModel.query = "colour";
        const entry = dialog.searchModel.entry("server.roles.colour");
        for (const canEdit of [false, true, false, true]) {
            directory.roles = directory.roles.map(role => role.id === 2 ? Object.assign({}, role, {canEdit: canEdit}) : role);
            compare(entry.availability, canEdit ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled);
            verify(entry.included);
            if (!canEdit)
                verify(entry.disabledReason.length > 0);
            compare(child(dialog, "serverRoleNameField").text, "Draft survives capability updates");
        }
        compare(dialog.searchModel.query, "colour");
        compare(directory.roleCallCount, 0);
    }

    function test_everyoneRoleKeepsVisibleDisabledFields() {
        const dialog = serverSettings();
        directory.roles = directory.roles.map(role => role.id === 2
            ? Object.assign({}, role, {isEveryone: true, name: "@everyone"}) : role);
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRole_2").clicked();
        for (const key of ["server.roles.name", "server.roles.hoist"]) {
            const entry = dialog.searchModel.entry(key);
            verify(entry.included);
            compare(entry.availability, App.SettingsSearchEntry.Disabled);
            verify(entry.disabledReason.length > 0);
            dialog.searchModel.query = entry.title;
            dialog.searchSession.activate(key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            verify(child(dialog, "searchReason-" + key).visible);
        }
        compare(directory.roleCallCount, 0);
    }

    function test_roleSwapDuringFocusInvalidatesSameAvailabilityReveal() {
        const dialog = serverSettings();
        directory.roles = directory.roles.map(role => Object.assign({}, role, {canEdit: true}));
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRole_2").clicked();
        const field = child(dialog, "serverRoleNameField");
        child(dialog, "settingsSearchInput").forceActiveFocus();
        let callbackGeneration = -1;
        const swapRole = () => {
            if (!field.activeFocus || callbackGeneration >= 0)
                return;
            callbackGeneration = dialog.searchSession.generation;
            dialog.chooseRole(directory.roles[1]);
        };
        field.activeFocusChanged.connect(swapRole);
        try {
            dialog.searchModel.query = "name";
            dialog.searchSession.activate("server.roles.name");
            verify(callbackGeneration >= 0, "The real focus callback changed the selected role");
            compare(dialog.roleId, 3);
            compare(dialog.explicitSearchRoleId, 3);
            compare(dialog.searchSession.mode, SettingsSearchSession.Results);
            compare(dialog.searchSession.pendingKey, "");
            verify(dialog.searchSession.generation > callbackGeneration);
            verify(!dialog.searchSession.anchors["server.roles.name"].highlighted,
                "The old request cannot highlight another role through a reused editor");
            compare(directory.roleCallCount, 0);
        } finally {
            field.activeFocusChanged.disconnect(swapRole);
        }
    }

    function test_sameVisibleRoleCanEditLossDuringFocusPreservesReveal_data() {
        return [
            {tag: "en-desktop", language: "en", scale: 1, width: 1100, height: 700, mobile: false},
            {tag: "ru-150-mobile", language: "ru", scale: 1.5, width: 360, height: 780, mobile: true}
        ];
    }

    function test_sameVisibleRoleCanEditLossDuringFocusPreservesReveal(data) {
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        let dialog = null;
        let field = null;
        let loseEditability = null;
        try {
            window.width = data.width;
            window.height = data.height;
            Theme.uiScale = data.scale;
            languageSettings.language = data.language;
            dialog = serverSettings({mobile: data.mobile});
            child(dialog, "serverRolesTab").clicked();
            child(dialog, "serverRole_2").clicked();
            field = child(dialog, "serverRoleNameField");
            field.text = "Draft remains on same role";
            dialog.permissions = [];
            const entry = dialog.searchModel.entry("server.roles.name");
            compare(entry.availability, App.SettingsSearchEntry.Available);
            child(dialog, "settingsSearchInput").forceActiveFocus();
            let callbackGeneration = -1;
            loseEditability = () => {
                if (!field.activeFocus || callbackGeneration >= 0)
                    return;
                callbackGeneration = dialog.searchSession.generation;
                directory.roles = directory.roles.map(role => role.id === 2
                    ? Object.assign({}, role, {canEdit: false}) : role);
            };
            field.activeFocusChanged.connect(loseEditability);
            dialog.searchModel.query = "name";
            dialog.searchSession.activate(entry.key);
            verify(callbackGeneration >= 0, "The real control focus callback revoked editability");
            compare(dialog.roleId, 2);
            compare(dialog.explicitSearchRoleId, 2);
            verify(entry.included);
            compare(entry.availability, App.SettingsSearchEntry.Disabled);
            verify(entry.disabledReason.length > 0);
            compare(field.text, "Draft remains on same role");
            compare(dialog.permissions.length, 0);
            compare(directory.roleCallCount, 0);
            compare(dialog.searchSession.mode, SettingsSearchSession.Page,
                "The same visible role finishes at its Disabled destination");
            compare(dialog.searchSession.generation, callbackGeneration);
            compare(dialog.searchSession.pendingKey, "");
            verify(child(dialog, "serverRoleEditorPane").visible);
            verify(!field.enabled && !field.activeFocus, "A now-disabled control does not retain active focus");
            const reason = child(dialog, "searchReason-" + entry.key);
            verify(reason.visible);
            compare(reason.text, entry.disabledReason);
            const anchor = dialog.searchSession.anchors[entry.key];
            verify(anchor.highlighted);
            const errors = [];
            for (const target of [anchor.targetItem, field, reason]) {
                collectServerHorizontalBounds(target, anchor.viewport, "current disabled destination", errors);
                const point = target.mapToItem(anchor.viewport, 0, 0);
                verify(target.width > 0 && target.height > 0);
                verify(point.y >= -1 && point.y + target.height <= anchor.viewport.height + 1,
                    "The current row/control/reason fits before another test polish or render");
            }
            compare(errors.join("\n"), "");
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
        } finally {
            if (field && loseEditability)
                field.activeFocusChanged.disconnect(loseEditability);
            if (dialog)
                dialog.close();
            cleanupLoadedObjects();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function test_sameVisibleRoleCanEditChangeDuringScrollPreservesReveal_data() {
        return [{tag: "gain", gain: true}, {tag: "loss", gain: false}];
    }

    function test_sameVisibleRoleCanEditChangeDuringScrollPreservesReveal(data) {
        const dialog = serverSettings();
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRole_2").clicked();
        const field = child(dialog, "serverRoleNameField");
        field.text = "Draft remains through native reveal scrolling";
        directory.roles = directory.roles.map(role => role.id === 2
            ? Object.assign({}, role, {canEdit: !data.gain}) : role);
        const entry = dialog.searchModel.entry("server.roles.name");
        compare(entry.availability, data.gain ? App.SettingsSearchEntry.Disabled : App.SettingsSearchEntry.Available);
        const anchor = dialog.searchSession.anchors[entry.key];
        const viewport = anchor.viewport;
        waitForPolish(dialog.contentItem);
        viewport.contentY = viewport.contentHeight - viewport.height;
        verify(viewport.contentY > 0, "The existing role editor starts scrolled below the name row");
        dialog.searchModel.query = "name";
        let callbackGeneration = -1;
        const changeEditability = () => {
            if (callbackGeneration >= 0 || !dialog.searchSession.pendingKey)
                return;
            callbackGeneration = dialog.searchSession.generation;
            directory.roles = directory.roles.map(role => role.id === 2
                ? Object.assign({}, role, {canEdit: data.gain}) : role);
        };
        viewport.contentYChanged.connect(changeEditability);
        try {
            dialog.searchSession.activate(entry.key);
            verify(callbackGeneration >= 0, "The real reveal scroll callback changed editability");
            compare(dialog.roleId, 2);
            compare(dialog.explicitSearchRoleId, 2);
            compare(dialog.searchSession.generation, callbackGeneration);
            compare(entry.availability, data.gain ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled);
            compare(dialog.searchSession.mode, SettingsSearchSession.Page);
            compare(field.enabled, data.gain);
            compare(field.activeFocus, data.gain);
            const reason = child(dialog, "searchReason-" + entry.key);
            compare(reason.visible, !data.gain);
            if (!data.gain)
                compare(reason.text, entry.disabledReason);
            verify(anchor.highlighted);
            const errors = [];
            for (const target of data.gain ? [anchor.targetItem, field] : [anchor.targetItem, field, reason]) {
                collectServerHorizontalBounds(target, viewport, "current scroll destination", errors);
                const position = target.mapToItem(viewport, 0, 0);
                verify(target.width > 0 && target.height > 0);
                verify(position.y >= -1 && position.y + target.height <= viewport.height + 1,
                    "The current scroll destination fits before another test polish or render");
            }
            compare(errors.join("\n"), "");
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            compare(field.text, "Draft remains through native reveal scrolling");
            compare(directory.roleCallCount, 0);
        } finally {
            viewport.contentYChanged.disconnect(changeEditability);
        }
    }

    function test_hiddenInvitesAndActivationExcluded() {
        const dialog = serverSettings();
        directory.canCreateSelectedInvite = false;
        directory.canManageSelectedInvites = false;
        directory.canViewSelectedInvites = false;
        verify(!dialog.searchModel.includedKeys().includes("server.invites"));
        verify(!dialog.searchModel.includedKeys().some(key => key.startsWith("server.activation.")));
        directory.selectedServerRolesEnabled = false;
        directory.activationPreview = {summary: "Ready", everyonePermissions: ["view_channel"]};
        tryVerify(() => dialog.searchModel.includedKeys().includes("server.activation.permissions/view_channel"));
        const entry = dialog.searchModel.entry("server.activation.permissions/view_channel");
        compare(entry.targetKind, App.SettingsSearchEntry.Direct);
        compare(entry.availability, App.SettingsSearchEntry.Disabled);
        directory.isSelectedServerOwner = false;
        verify(!dialog.searchModel.includedKeys().some(key => key.startsWith("server.activation.")));
        directory.permissionOptions = [Object.assign({}, directory.permissionOptions[0], {grantable: false})];
        child(dialog, "serverRolesTab").clicked();
        child(dialog, "serverRole_2").clicked();
        const roleEntry = dialog.searchModel.entry("server.roles.permission/view_channel");
        compare(roleEntry.availability, App.SettingsSearchEntry.Disabled);
        verify(roleEntry.disabledReason.length > 0);
        verify(roleEntry.included);
        compare(directory.roleCallCount, 0);
    }

    function test_inviteSearchUsesViewPermission() {
        const dialog = serverSettings();
        directory.canCreateSelectedInvite = false;
        directory.canManageSelectedInvites = false;
        verify(dialog.searchModel.includedKeys().includes("server.invites"));
        const entry = dialog.searchModel.entry("server.invites");
        dialog.searchModel.query = entry.title;
        dialog.searchSession.activate(entry.key);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(dialog.page, "invites");
        verify(dialog.searchSession.anchors[entry.key].highlighted);
        verify(!child(dialog, "newInviteButton").visible);
        verify(child(dialog, "reloadInvitesButton").visible);
        compare(directory.roleCallCount, 0);
        directory.canViewSelectedInvites = false;
        verify(!dialog.searchModel.includedKeys().includes(entry.key));
    }

    function test_serverRoutesRevealExistingRowsWithoutActions() {
        failOnWarning(/Binding loop detected/);
        const dialog = serverSettings();
        const routes = [
            ["server.overview.avatar", "overview"], ["server.overview.name", "overview"],
            ["server.overview.username", "overview"], ["server.overview.description", "overview"],
            ["server.overview.system-channel", "overview"], ["server.overview.afk-timeout", "overview"], ["server.tag.text", "serverTag"],
            ["server.tag.pack", "serverTag"], ["server.tag.icon", "serverTag"],
            ["server.tag.colour", "serverTag"], ["server.notifications.mode", "notifications"],
            ["server.members", "members"], ["server.invites", "invites"]
        ];
        for (const route of routes) {
            dialog.searchModel.query = dialog.searchModel.entry(route[0]).title;
            dialog.searchSession.activate(route[0]);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page, 5000, route[0]);
            compare(dialog.page, route[1]);
            const anchor = dialog.searchSession.anchors[route[0]];
            verify(anchor.highlighted, route[0] + " revealed its real anchor");
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const position = anchor.targetItem.mapToItem(anchor.viewport, 0, 0);
            verify(position.y >= -1 && position.y + anchor.targetItem.height <= anchor.viewport.height + 1,
                route[0] + " complete setting/group fits its real viewport");
        }
        compare(directory.roleCallCount, 0);
        compare(directory.createInviteCalls, 0);
        compare(directory.deleteInviteCalls, 0);
        directory.selectedServerRolesEnabled = false;
        directory.activationPreview = {summary: "Ready", everyonePermissions: ["view_channel"]};
        for (const key of ["server.activation.preview", "server.activation.permissions/view_channel"]) {
            dialog.searchModel.query = dialog.searchModel.entry(key).title;
            dialog.searchSession.activate(key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            compare(dialog.page, "activation");
            verify(dialog.searchSession.anchors[key].highlighted);
        }
        compare(directory.roleCallCount, 0, "Revealing never previews or activates permissions");
    }

    function test_serverPickerQueryChangeAndCloseRejectLateChoice() {
        const dialog = serverSettings();
        dialog.searchModel.query = "colour";
        dialog.searchSession.activate("server.roles.colour");
        compare(dialog.searchSession.mode, SettingsSearchSession.ChoosingTarget);
        const generation = dialog.searchSession.generation;
        dialog.searchModel.query = "name";
        compare(dialog.pendingRoleSearchGeneration, -1);
        dialog.chooseRole(directory.roles[1]);
        dialog.searchSession.resume(generation);
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        compare(dialog.searchSession.pendingKey, "");
        dialog.explicitSearchRoleId = -1;
        dialog.searchSession.activate("server.roles.name");
        compare(dialog.searchSession.mode, SettingsSearchSession.ChoosingTarget);
        dialog.close();
        tryCompare(dialog, "opened", false);
        compare(dialog.pendingRoleSearchGeneration, -1);
        compare(dialog.explicitSearchRoleId, -1);
        compare(dialog.searchSession.pendingKey, "");
    }

    function test_serverSearchLayout_data() {
        const rows = [];
        for (const language of ["en", "ru"]) {
            for (const scale of [0.8, 1, 1.5]) {
                for (const layout of [{name: "desktop", width: 1100, height: 700, mobile: false},
                        {name: "compact", width: 600, height: 640, mobile: false},
                        {name: "mobile", width: 360, height: 780, mobile: true}])
                    rows.push({tag: language + "-" + Math.round(scale * 100) + "-" + layout.name,
                        language: language, scale: scale, layout: layout});
            }
        }
        return rows;
    }

    function collectServerHorizontalBounds(item, viewport, label, errors) {
        if (!item) {
            errors.push(label + " is missing");
            return;
        }
        const point = item.mapToItem(viewport, 0, 0);
        if (point.x < -1 || point.x + item.width > viewport.width + 1)
            errors.push(label + " x=" + point.x + " width=" + item.width + " viewport=" + viewport.width);
    }

    function findServerText(item, text) {
        if (item.text === text)
            return item;
        for (const descendant of item.children) {
            const found = findServerText(descendant, text);
            if (found)
                return found;
        }
        return null;
    }

    function test_serverSearchLayout(data) {
        failOnWarning(/Binding loop detected/);
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        let dialog = null;
        try {
            window.width = data.layout.width;
            window.height = data.layout.height;
            Theme.uiScale = data.scale;
            languageSettings.language = data.language;
            dialog = serverSettings({mobile: data.layout.mobile});
            compare(dialog.compactLayout, data.layout.mobile || dialog.width < Theme.dp(700) || dialog.height < Theme.dp(580));
            console.info("server geometry " + data.tag + " window=" + window.width + "x" + window.height
                + " dialog=" + dialog.width + "x" + dialog.height + " mobile=" + dialog.mobile + " compact=" + dialog.compactLayout);
            const input = child(dialog, "settingsSearchInput");
            assertSearchCaption(dialog, "server layout empty");
            verify(input.Accessible.name.length > 0);
            dialog.searchModel.query = "View channels";
            tryVerify(() => dialog.searchSession.resultCount > 0);
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const captures = uiTestHarness.captureDirectory();
            const horizontalErrors = [];
            const surface = dialog.contentItem.parent;
            for (const name of ["closeServerRolesButton", "leaveServerButton", "deleteServerButton"]) {
                const button = child(dialog, name);
                if (button && button.visible)
                    collectServerHorizontalBounds(button, surface, "results " + name, horizontalErrors);
            }
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/server-results-" + data.tag + ".png");
            dialog.searchSession.activate("server.roles.permission/view_channel");
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.ChoosingTarget);
            compare(dialog.page, "roles");
            compare(child(dialog, "serverRolesTab").variant, "neutral");
            compare(child(dialog, "serverOverviewTab").variant, "secondary");
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const selectedTab = child(dialog, "serverRolesTab");
            const tabsViewport = child(dialog, "serverSettingsTabsViewport");
            const tabPosition = selectedTab.mapToItem(tabsViewport, 0, 0);
            verify(tabPosition.x >= -1 && tabPosition.x + selectedTab.width <= tabsViewport.width + 1,
                "The selected Roles tab is visible after a search route");
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/server-picker-" + data.tag + ".png");
            const rolesList = child(dialog, "serverRolesList");
            rolesList.positionViewAtIndex(1, ListView.Contain);
            waitForPolish(rolesList);
            tryVerify(() => rolesList.itemAtIndex(1) !== null);
            rolesList.itemAtIndex(1).clicked();
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const back = child(dialog, "settingsSearchBack");
            const backPosition = back.mapToItem(dialog.contentItem, 0, 0);
            verify(back.visible && backPosition.y >= 0 && backPosition.y + back.height <= dialog.contentItem.height);
            const key = "server.roles.permission/view_channel";
            const reason = child(dialog, "searchReason-" + key);
            const anchor = dialog.searchSession.anchors[key];
            const position = anchor.targetItem.mapToItem(anchor.viewport, 0, 0);
            const reasonPosition = reason.mapToItem(anchor.viewport, 0, 0);
            const entry = dialog.searchModel.entry(key);
            for (const target of [
                    {item: anchor.targetItem, name: "permission group"},
                    {item: findServerText(anchor.targetItem, entry.title), name: "permission title"},
                    {item: findServerText(anchor.targetItem, entry.hint), name: "permission hint"},
                    {item: child(anchor.targetItem, "rolePermission_view_channel"), name: "permission control"},
                    {item: reason, name: "permission disabled reason"}])
                collectServerHorizontalBounds(target.item, anchor.viewport, target.name, horizontalErrors);
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/server-destination-" + data.tag + ".png");
            verify(reason.visible && reasonPosition.y >= -1
                && reasonPosition.y + reason.height <= anchor.viewport.height + 1,
                "disabled reason fits " + data.tag + ": reason=" + reasonPosition.y + "+" + reason.height + " viewport=" + anchor.viewport.height);
            verify(position.y >= -1 && position.y + anchor.targetItem.height <= anchor.viewport.height + 1,
                "full permission row fits " + data.tag + ": row=" + position.y + "+" + anchor.targetItem.height + " viewport=" + anchor.viewport.height);
            compare(directory.roleCallCount, 0);
            if (dialog.compactLayout) {
                const overflow = tabsViewport.contentWidth > tabsViewport.width;
                const scrollbar = child(dialog, "serverSettingsTabsScrollBar");
                compare(scrollbar.shown, overflow, "The shared scrollbar is shown when tabs overflow");
                tabsViewport.contentX = 0;
                mouseWheel(tabsViewport, tabsViewport.width / 2, tabsViewport.height / 2, -360, 0);
                if (overflow)
                    tryVerify(() => tabsViewport.contentX > 0, 5000, "Overflowing tabs scroll with the pointer wheel");
                else
                    compare(tabsViewport.contentX, 0, "Tabs that fit stay in place");
                tabsViewport.cancelFlick();
            }
            const lastTab = child(dialog, "serverInvitesTab");
            lastTab.forceActiveFocus();
            waitForPolish(dialog.contentItem);
            const lastPosition = lastTab.mapToItem(tabsViewport, 0, 0);
            verify(lastPosition.x >= -1 && lastPosition.x + lastTab.width <= tabsViewport.width + 1,
                "Keyboard focus reveals the last visible tab");
            keyClick(Qt.Key_Space);
            compare(dialog.page, "invites");
            compare(dialog.searchSession.currentSectionId, "invites");
            const close = child(dialog, "closeServerRolesButton");
            const closePosition = close.mapToItem(dialog.contentItem.parent, 0, 0);
            verify(close.visible && closePosition.y >= 0 && closePosition.y + close.height <= dialog.height + 1);
            if (captures)
                grabImage(dialog.contentItem.parent).save(captures + "/server-last-tab-" + data.tag + ".png");
            collectServerHorizontalBounds(close, surface, "final Close", horizontalErrors);
            if (back.contentItem.truncated)
                horizontalErrors.push("Back to results label is elided");
            if (horizontalErrors.length > 0) {
                for (const item of child(dialog, "serverRoleEditorContent").children) {
                    console.info("editor intrinsic width " + item + " actual=" + item.width
                            + " implicit=" + item.implicitWidth + " minimum=" + item.Layout.minimumWidth);
                }
            }
            compare(horizontalErrors.join("\n"), "", "All footer and permission contents fit " + data.tag);
        } finally {
            if (dialog)
                dialog.close();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    function userSettings(properties, beforeOpen) {
        const dialog = load("SettingsDialog", Object.assign({ profile: profile }, properties ?? {}));
        if (beforeOpen)
            beforeOpen(dialog);
        dialog.open();
        tryCompare(dialog, "opened", true);
        verify(dialog.searchModel !== undefined, "The user dialog exposes its local settings search model");
        verify(dialog.searchSession !== undefined, "The user dialog owns its navigation session");
        return dialog;
    }

    function test_proxyVersionsDownloadSelectAndRemove() {
        if (Platform.isWeb || Platform.isAndroid)
            skip("Desktop proxy versions");
        failOnWarning(/Binding loop detected|TypeError|ReferenceError/);
        const dialog = load("CallProxyDialog", { application: application });
        let button;
        let refreshes = 0;
        const countRefresh = () => ++refreshes;
        application.proxyVersions.changed.connect(countRefresh);
        try {
            dialog.open();
            tryCompare(dialog, "opened", true);
            button = child(dialog, "proxyVersionsButton");
            verify(!button.visible);
            child(dialog, "callProxySystem").clicked();
            verify(!button.visible);
            compare(refreshes, 0);
            child(dialog, "callProxyAdd").clicked();
            compare(refreshes, 1);
        } finally {
            application.proxyVersions.changed.disconnect(countRefresh);
        }
        const type = child(dialog, "callProxyType");
        for (const protocol of ["socks5", "http", "link"]) {
            type.currentIndex = type.indexOfValue(protocol);
            type.activated(type.currentIndex);
            compare(button.visible, protocol === "link");
        }
        verify(button.text.includes("1.14.11"));
        button.clicked();
        const versions = child(dialog, "proxyVersionsDialog");
        tryCompare(versions, "opened", true);
        const manager = application.proxyVersions;
        const select = version => child(versions, "proxyVersionSelect-" + version);
        const action = version => child(versions, "proxyVersionAction-" + version);

        verify(select("1.14.11").checked && !action("1.14.11").visible);
        verify(!select("1.14.10").enabled);
        action("1.14.10").clicked();
        compare(manager.downloading, "1.14.10");
        compare(child(versions, "proxyVersionState-1.14.10").text, "42%");
        verify(!action("1.14.9").enabled);
        action("1.14.10").clicked();
        compare(manager.downloading, "");
        verify(!select("1.14.10").enabled);
        action("1.14.10").clicked();
        manager.finish(false);
        verify(child(versions, "proxyVersionsError").visible);
        action("1.14.10").clicked();
        manager.installing();
        verify(!action("1.14.10").visible);
        manager.finish(true);
        verify(!child(versions, "proxyVersionsError").visible);
        verify(select("1.14.10").enabled);
        select("1.14.10").clicked();
        compare(manager.current, "1.14.10");
        verify(!action("1.14.10").visible);
        verify(!action("1.14.11").visible);
        verify(button.text.includes("1.14.10"));

        select("1.14.11").clicked();
        verify(select("1.14.10").enabled && action("1.14.10").visible);
        action("1.14.10").clicked();
        const confirmation = child(versions, "removeProxyVersionDialog");
        tryCompare(confirmation, "opened", true);
        confirmation.reject();
        tryCompare(confirmation, "visible", false);
        verify(select("1.14.10").enabled);
        action("1.14.10").clicked();
        tryCompare(confirmation, "opened", true);
        confirmation.accept();
        tryCompare(confirmation, "visible", false);
        verify(!select("1.14.10").enabled);
        versions.close();
        dialog.close();
    }

    function test_proxyRepairRequiresExplicitConfirmation() {
        if (Platform.isWeb || Platform.isAndroid)
            skip("Desktop proxy versions");
        failOnWarning(/Binding loop detected|TypeError|ReferenceError/);
        const manager = application.proxyVersions;
        manager.download("1.14.10");
        manager.finish(true);
        manager.select("1.14.10");
        manager.markUnavailable();
        application.saveCallProxy({ type: "link", name: "Home", link: "hy2://example@proxy.test",
            id: "", allTraffic: true }, "", "");
        const dialog = load("CallProxyDialog", { application: application });
        dialog.open();
        tryCompare(dialog, "opened", true);
        const warning = child(dialog, "proxyRepairNotice");
        verify(warning.visible && child(dialog, "callProxyLink").visible);
        verify(!child(dialog, "proxyVersionsButton").visible);
        child(dialog, "callProxyBack").clicked();
        verify(!warning.visible && !child(dialog, "proxyVersionsButton").visible);
        child(dialog, "callProxySystem").clicked();
        verify(!warning.visible);
        child(dialog, "proxyEdit-" + application.callProxySettings.id).clicked();
        verify(warning.visible);
        compare(manager.current, "1.14.10");
        child(dialog, "proxyRepairButton").clicked();
        const versions = child(dialog, "proxyVersionsDialog");
        tryCompare(versions, "opened", true);
        const repair = () => child(versions, "proxyVersionAction-1.14.10");
        verify(repair().visible);
        repair().clicked();
        const prompt = child(versions, "repairProxyVersionDialog");
        tryCompare(prompt, "opened", true);
        verify(prompt.contentItem.text.includes("1.14.10") && prompt.contentItem.text.includes("GitHub"));
        compare(manager.downloading, "");
        prompt.reject();
        tryCompare(prompt, "visible", false);
        compare(manager.downloading, "");
        verify(manager.repairNeeded);
        repair().clicked();
        tryCompare(prompt, "opened", true);
        prompt.accept();
        tryCompare(prompt, "visible", false);
        compare(manager.downloading, "1.14.10");
        manager.finish(true);
        compare(manager.current, "1.14.10");
        verify(!manager.repairNeeded && !repair().visible);
        verify(!warning.visible && child(dialog, "proxyVersionsButton").visible);
        manager.markUnavailable();
        child(versions, "proxyVersionSelect-1.14.11").clicked();
        compare(manager.current, "1.14.11");
        verify(!manager.repairNeeded);
        manager.markUnavailable();
        verify(manager.repairNeeded);
        verify(!child(versions, "proxyVersionAction-1.14.11").visible);
        versions.close();
        dialog.close();
    }

    function test_proxyProfiles_data() {
        return [
            { tag: "en", language: "en", title: "Proxy settings", add: "Add", check: "Connected", latency: "37 ms", timeout: "Check timeout",
                warning: "Proxy links and passwords are saved on this device without encryption." },
            { tag: "ru", language: "ru", title: "Настройки прокси", add: "Добавить", check: "Подключено", latency: "37 мс", timeout: "Таймаут проверки",
                warning: "Ссылки на прокси и пароли сохраняются на этом устройстве без шифрования." }
        ];
    }

    function test_proxyProfiles(data) {
        if (Platform.isWeb || Platform.isAndroid)
            skip("Desktop proxy profiles");
        failOnWarning(/Binding loop detected|TypeError|ReferenceError/);
        const oldLanguage = languageSettings.language;
        languageSettings.language = data.language;
        const dialog = load("CallProxyDialog", { application: application });
        try {
            application.saveCallProxy({ type: "socks5", name: "Office", host: "proxy.test", port: "1080",
                id: "", authenticate: false, allTraffic: false }, "", "");
            application.saveCallProxy({ type: "link", name: "Home", link: "hy2://example@proxy.test",
                id: "", allTraffic: true }, "", "");
            compare(application.savedProxies.length, 2);
            const first = application.savedProxies[0].id;
            const second = application.savedProxies[1].id;
            verify(!application.savedProxies[1].link);
            dialog.open();
            tryCompare(dialog, "opened", true);
            compare(dialog.title, data.title);
            compare(child(dialog, "callProxyAdd").text, data.add);
            compare(child(dialog, "callProxyScope").currentIndex, 1);
            child(dialog, "proxyCheck-" + first).clicked();
            child(dialog, "proxyCheck-" + second).clicked();
            for (const id of [first, second]) {
                const status = child(dialog, "proxyResult-" + id);
                const latency = child(dialog, "proxyLatency-" + id);
                compare(status.text, data.check);
                compare(latency.text, data.latency);
                verify(latency.Accessible.description.includes(id === second ? "146" : "37"));
                if (id === second) {
                    verify(latency.Accessible.description.includes("sing-box"));
                    waitForRendering(latency);
                    mouseMove(latency, latency.width / 2, latency.height / 2);
                    const tooltipName = latency.objectName + "Tooltip";
                    tryVerify(() => findChild(latency, tooltipName) !== null);
                    compare(child(latency, tooltipName).text, latency.Accessible.description);
                    mouseMove(dialog.contentItem, 1, 1);
                    tryVerify(() => findChild(latency, tooltipName) === null);
                }
                compare(String(status.color), String(Theme.withContrast(Theme.green, status.parent.surface)));
                compare(String(latency.color), String(Theme.withContrast(Theme.green, latency.parent.surface)));
            }
            const listNotice = child(dialog, "proxyListCheckNotice");
            verify(listNotice.visible && listNotice.text.includes("sing-box"));
            verify(!child(dialog, "proxyVersionsButton").visible);
            verify(listNotice.width <= dialog.availableWidth);
            dialog.rememberResult(second, "previousInUse", -1, -1);
            compare(child(dialog, "proxyResult-" + second).text,
                data.language === "ru" ? "Прежний прокси ещё используется" : "Previous proxy still in use");
            verify(!child(dialog, "proxyLatency-" + second).visible);
            dialog.rememberResult(second, "switchRequired", -1, -1);
            compare(child(dialog, "proxyResult-" + second).text,
                data.language === "ru" ? "Сначала примените профиль" : "Apply this profile first");
            verify(!child(dialog, "proxyLatency-" + second).visible);
            compare(application.savedProxies[1].protocol, "Hysteria 2");
            const timeout = child(dialog, "callProxyTimeout");
            compare(timeout.Accessible.name, data.timeout);
            compare(timeout.currentIndex, 7);
            compare(timeout.count, 60);
            timeout.activated(59);
            compare(application.callProxyCheck.timeoutSeconds, 60);
            compare(application.callProxySettings.id, second);
            const system = child(dialog, "callProxySystem");
            const custom = child(dialog, "callProxyCustom");
            const firstRow = child(dialog, "proxySelect-" + first);
            const secondRow = child(dialog, "proxySelect-" + second);
            verify(custom.checked && secondRow.checked);
            system.clicked();
            verify(system.checked && !custom.checked);
            verify(firstRow.visible && !firstRow.checked);
            verify(secondRow.visible && !secondRow.checked);
            verify(listNotice.visible);
            child(dialog, "proxyCheck-" + second).clicked();
            verify(!child(dialog, "callProxyCheckLatency").visible);
            firstRow.clicked();
            verify(custom.checked && firstRow.checked && !system.checked);
            child(dialog, "callProxyDefault").clicked();
            verify(!firstRow.checked && !custom.checked);
            custom.clicked();
            verify(firstRow.checked && custom.checked);
            compare(child(dialog, "callProxyScope").currentIndex, 0);
            compare(application.callProxySettings.id, second);
            dialog.acceptAction();
            tryCompare(dialog, "visible", false);
            compare(application.callProxySettings.id, first);
            compare(application.savedProxies.length, 2);

            dialog.open();
            tryCompare(dialog, "opened", true);
            child(dialog, "proxyEdit-" + second).clicked();
            compare(child(dialog, "callProxyTimeout").currentIndex, 59);
            child(dialog, "callProxyTimeout").activated(0);
            compare(application.callProxyCheck.timeoutSeconds, 1);
            compare(child(dialog, "callProxyLink").text, "");
            compare(child(dialog, "proxyStorageNotice").text, data.warning);
            const editorNotice = child(dialog, "proxyLinkCheckNotice");
            verify(editorNotice.visible && editorNotice.text.includes("sing-box"));
            verify(child(dialog, "proxyVersionsButton").visible);
            child(dialog, "callProxyCheck").clicked();
            application.callProxyCheck.finish("switchRequired", -1);
            compare(child(dialog, "callProxyCheckResult").text,
                data.language === "ru" ? "Сначала сохраните профиль" : "Save this profile first");
            verify(!child(dialog, "callProxyCheckLatency").visible);
            compare(child(dialog, "callProxyName").text, "Home");
            child(dialog, "callProxyName").text = "Home 2";
            dialog.acceptAction();
            tryCompare(dialog, "visible", false);
            compare(application.savedProxies.length, 2);
            compare(application.callProxySettings.name, "Home 2");
            compare(application.callProxySettings.id, second);

            dialog.open();
            tryCompare(dialog, "opened", true);
            verify(!child(dialog, "proxyVersionsButton").visible);
            application.proxyVersions.markUnavailable();
            tryCompare(child(dialog, "proxyRepairNotice"), "visible", true);
            verify(child(dialog, "callProxyLink").visible);
            child(dialog, "callProxyBack").clicked();
            child(dialog, "proxyDelete-" + second).clicked();
            const confirmation = child(dialog, "removeProxyDialog");
            tryCompare(confirmation, "opened", true);
            compare(application.savedProxies.length, 2);
            confirmation.accept();
            tryCompare(confirmation, "visible", false);
            compare(application.savedProxies.length, 1);
            verify(!application.callProxySettings.id);
            child(dialog, "callProxyAdd").clicked();
            compare(child(dialog, "callProxyName").text, "");
            verify(!dialog.canReuse);
            child(dialog, "callProxyBack").clicked();
            verify(child(dialog, "proxySelect-" + first).visible);
        } finally {
            dialog.close();
            languageSettings.language = oldLanguage;
        }
    }

    function test_callProxyTestsDraftAndClearsCredentialsAndResultsOnClose() {
        if (Platform.isWeb)
            skip("Native call proxy settings");
        failOnWarning(/Binding loop detected|TypeError|ReferenceError/);
        const dialog = load("CallProxyDialog", { application: application });
        dialog.open();
        tryCompare(dialog, "opened", true);
        const type = child(dialog, "callProxyType");
        const check = child(dialog, "callProxyCheck");
        const result = child(dialog, "callProxyCheckResult");
        const host = child(dialog, "callProxyHost");
        const port = child(dialog, "callProxyPort");
        const password = child(dialog, "callProxyPassword");

        verify(child(dialog, "callProxyDefault").checked);
        verify(!check.visible && !type.visible);
        compare(type.indexOfValue("system"), -1);
        compare(type.indexOfValue("default"), -1);
        child(dialog, "callProxySystem").clicked();
        verify(check.visible && !host.visible && !type.visible);
        child(dialog, "callProxyCustom").clicked();
        verify(type.visible && child(dialog, "callProxyCustom").checked);
        type.currentIndex = type.indexOfValue("socks5");
        type.activated(type.currentIndex);
        verify(host.visible && port.visible);
        verify(!child(dialog, "proxyLinkCheckNotice").visible);
        host.text = "127.0.0.1";
        port.text = "1080";
        child(dialog, "callProxyAuth").checked = true;
        child(dialog, "callProxyUsername").text = "alice";
        password.text = "example";
        compare(password.echoMode, TextInput.Password);
        check.clicked();
        const latency = child(dialog, "callProxyCheckLatency");
        verify(latency.text.includes("37"));
        verify(latency.Accessible.description.includes("37"));
        for (const [ms, tint] of [[100, Theme.green], [101, Theme.yellow], [250, Theme.yellow], [251, Theme.dangerText]]) {
            application.callProxyCheck.finish("ok", ms);
            verify(latency.text.includes(String(ms)));
            verify(Qt.colorEqual(latency.color, Theme.withContrast(tint, dialog.surfaceColor)));
            verify(Qt.colorEqual(result.color, Theme.withContrast(Theme.green, dialog.surfaceColor)));
        }
        for (const status of ["failed", "timeout", "unavailable", "engine"]) {
            application.callProxyCheck.finish(status, -1);
            verify(Qt.colorEqual(result.color, Theme.withContrast(Theme.dangerText, dialog.surfaceColor)));
            verify(!latency.visible);
        }
        verify(!application.callProxySettings.type);
        port.text = "1081";
        port.textEdited();
        compare(application.callProxyCheck.status, "idle");
        check.clicked();
        dialog.acceptAction();
        tryCompare(dialog, "visible", false);
        compare(application.callProxySettings.type, "socks5");
        compare(application.callProxySettings.port, "1081");
        compare(application.callProxyCheck.status, "idle");
        compare(password.text, "");
        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(type.currentValue, "socks5");
        compare(host.text, "127.0.0.1");
        compare(port.text, "1081");
        compare(password.text, "");
        dialog.reject();
    }

    function test_autoplayHintFormatsDisplayLimit_data() {
        return [
            { tag: "en", language: "en",
                eight: "Load GIFs up to 8 MB and play one video at a time without sound while they are visible in the active window.",
                sixteen: "Load GIFs up to 16 MB and play one video at a time without sound while they are visible in the active window." },
            { tag: "ru", language: "ru",
                eight: "Загружать GIF размером до 8 МБ и воспроизводить одно видео за раз без звука, пока они видны в активном окне.",
                sixteen: "Загружать GIF размером до 16 МБ и воспроизводить одно видео за раз без звука, пока они видны в активном окне." }
        ];
    }

    function test_autoplayHintFormatsDisplayLimit(data) {
        languageSettings.language = data.language;
        const dialog = userSettings();
        dialog.currentPage = 1;
        waitForPolish(dialog.contentItem);
        const formRow = child(dialog, "autoPlayMediaSwitch").parent;
        compare(formRow.hint, data.eight);
        const entry = dialog.searchModel.entry("user.general.autoplay");
        compare(entry.hint, data.eight);
        compare(entry.hintSource, "Load GIFs up to %1 MB and play one video at a time without sound while they are visible in the active window.");
        dialog.searchModel.query = "autoplay";
        waitForPolish(dialog.contentItem);
        verify(waitForRendering(dialog.contentItem));
        const result = child(dialog, "settingsSearchResult-user.general.autoplay");
        verify(result.contentItem.children.some(item => item.text === data.eight && item.visible),
            "The visible result renders the formatted hint");

        session.messages.autoGifBytes = 16 * 1024 * 1024;
        compare(formRow.hint, data.sixteen);
        compare(entry.hint, data.sixteen);
        tryVerify(() => result.contentItem.children.some(item => item.text === data.sixteen && item.visible));
        languageSettings.language = data.language === "en" ? "ru" : "en";
        const switchedSixteen = data.language === "en"
            ? "Загружать GIF размером до 16 МБ и воспроизводить одно видео за раз без звука, пока они видны в активном окне."
            : "Load GIFs up to 16 MB and play one video at a time without sound while they are visible in the active window.";
        compare(entry.hint, switchedSixteen);
        verify(result.contentItem.children.some(item => item.text === switchedSixteen && item.visible));
        dialog.searchSession.clear();
        waitForPolish(dialog.contentItem);
        verify(waitForRendering(dialog.contentItem));
        compare(formRow.hint, switchedSixteen);
        dialog.searchModel.query = "16";
        compare(dialog.searchSession.resultCount, 0);
        dialog.searchModel.query = data.language === "en" ? "Load GIFs" : "Загружать GIF";
        tryVerify(() => dialog.searchSession.selectionIndex() >= 0);
        verify(dialog.searchSession.resultCount > 0, "Both source languages stay searchable");
    }

    function test_unopenedPageIsSearchableWithoutConstructingIt() {
        const component = Qt.createComponent("driscord", "VideoSettingsSearchDefinition");
        tryCompare(component, "status", Component.Ready, 5000, component.errorString());
        const definition = component.createObject(testCase, { media: media });
        verify(definition !== null, component.errorString());
        loadedObjects.push(definition);
        compare(media.ensureVideoEncodersCalls, 0);
        compare(media.refreshVideoEncodersCalls, 0);
        compare(media.startCameraCalls, 0);
        compare(media.startSharingCalls, 0);
        verify(definition.entries.length > 0);
        load("VideoSettingsPage", { width: 700, height: 500 });
        compare(media.ensureVideoEncodersCalls, 1);
        compare(media.refreshVideoEncodersCalls, 0);
    }

    function test_allUserSectionsCovered() {
        const dialog = userSettings();
        const keys = dialog.searchModel.includedKeys();
        for (const key of ["user.account.display-name", "user.general.scale", "user.audio.input-device",
                "user.video.camera-background-mode", "user.video.bitrate-mode", "user.keybinds/0",
                "user.advanced.channel", "user.spaces.monitor-playback"])
            verify(keys.indexOf(key) >= 0, key + " is indexed before visiting its page");
        dialog.searchModel.query = "microphone";
        tryVerify(() => dialog.searchSession.resultCount > 0);
        dialog.searchSession.activate("user.audio.input-device");
        tryCompare(dialog, "currentPage", 2);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        compare(dialog.searchSession.selectedKey, "user.audio.input-device");
        verify(audio.microphoneTest !== App.MicrophoneTest.On);
    }

    function test_hiddenPlatformAndSpacesExcluded() {
        directory.spacesEnabled = false;
        const dialog = userSettings({ mobile: true });
        const keys = dialog.searchModel.includedKeys();
        verify(!keys.some(key => key.indexOf("user.spaces.") === 0));
        verify(!keys.some(key => key.indexOf("user.keybinds/") === 0));
        if (!Platform.isWindows)
            verify(keys.indexOf("user.video.window-capture") < 0);
        directory.spacesEnabled = true;
        tryVerify(() => dialog.searchModel.includedKeys().indexOf("user.spaces.monitor-playback") >= 0);
    }

    function test_disabledControlReasonUpdates() {
        overlaySettings.enabled = false;
        const dialog = userSettings();
        const entry = dialog.searchModel.entry("user.general.overlay-corner");
        verify(entry !== null);
        compare(entry.availability, App.SettingsSearchEntry.Disabled);
        verify(entry.disabledReason.length > 0);
        dialog.searchModel.query = "overlay";
        dialog.searchSession.activate(entry.key);
        tryCompare(dialog, "currentPage", 1);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        const control = child(dialog, "overlayCornerBox");
        verify(!control.enabled);
        verify(!control.activeFocus);
        const reason = child(dialog, "searchReason-user.general.overlay-corner");
        verify(reason.visible);
        compare(reason.text, entry.disabledReason);
        const destinationViewport = dialog.searchSession.anchors["user.general.overlay-corner"].viewport;
        const reasonPosition = reason.mapToItem(destinationViewport, 0, 0);
        verify(reasonPosition.y >= 0);
        verify(reasonPosition.y + reason.height <= destinationViewport.height);
        overlaySettings.enabled = true;
        tryCompare(entry, "availability", App.SettingsSearchEntry.Available);
        tryCompare(control, "enabled", true);
        tryCompare(reason, "visible", false);
    }

    function test_languageSwitchKeepsQueryAndTarget() {
        const dialog = userSettings();
        dialog.searchModel.query = "microphone";
        dialog.searchSession.activate("user.audio.input-device");
        tryCompare(dialog, "currentPage", 2);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        languageSettings.language = "ru";
        compare(dialog.searchModel.query, "microphone");
        compare(dialog.searchSession.selectedKey, "user.audio.input-device");
        compare(dialog.currentPage, 2);
        compare(dialog.searchModel.entry("user.audio.input-device").title, "Устройство ввода");
        dialog.searchSession.backToResults();
        tryVerify(() => dialog.searchSession.resultCount > 0);
    }

    function test_searchPreservesUnsavedFields() {
        const dialog = userSettings();
        mouseClick(child(dialog, "displayNameChangeButton"));
        const draft = child(dialog, "displayNameField");
        draft.text = "Unsaved search draft";
        dialog.searchModel.query = "frame rate";
        dialog.searchSession.activate("user.video.activity-fps");
        tryCompare(dialog, "currentPage", 3);
        dialog.searchSession.backToResults();
        dialog.searchModel.query = "display name";
        dialog.searchSession.activate("user.account.display-name");
        tryCompare(dialog, "currentPage", 0);
        compare(child(dialog, "displayNameField"), draft);
        compare(draft.text, "Unsaved search draft");
        verify(profile.displayName !== "Unsaved search draft");
    }

    function test_compactAndMobileBack() {
        const dialog = userSettings({ mobile: true });
        dialog.searchModel.query = "language";
        dialog.searchSession.activate("user.general.language");
        tryCompare(dialog, "currentPage", 1);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        verify(dialog.handleBack());
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        verify(dialog.visible);
        verify(dialog.handleBack());
        compare(dialog.searchModel.query, "");
        verify(dialog.visible);
        dialog.width = Theme.dp(600);
        verify(dialog.compactLayout);
        dialog.searchModel.query = "volume";
        tryVerify(() => dialog.searchSession.resultCount > 0);
    }

    function test_userKeyboardFocusAndEscapeKeepTheDialogOpenUntilQueryClears() {
        failOnWarning(/DelegateModel.*cancel/i);
        const dialog = userSettings();
        dialog.currentPage = 1;
        child(dialog, "languageBox").forceActiveFocus();
        keyClick(Qt.Key_F, Qt.ControlModifier);
        const input = child(dialog, "settingsSearchInput");
        tryCompare(input, "activeFocus", true);
        input.text = "microphone";
        input.textEdited();
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Results);
        keyClick(Qt.Key_Return);
        tryCompare(dialog, "currentPage", 2);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        keyClick(Qt.Key_Escape);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Results);
        verify(dialog.opened);
        keyClick(Qt.Key_Escape);
        compare(dialog.searchModel.query, "");
        verify(dialog.opened);
        keyClick(Qt.Key_Escape);
        tryCompare(dialog, "opened", false);
    }

    function test_publicClearAfterShowingResults_data() {
        return [{ tag: "query", back: false }, { tag: "back", back: true }];
    }

    function test_findShortcutStaysInsideModalUserSettings() {
        const chat = load("ChatView", { width: 700, height: 500 }, testCase.Window.contentItem);
        const dialog = load("SettingsDialog", { profile: profile }, testCase.Window.contentItem);
        dialog.open();
        tryCompare(dialog, "opened", true);
        verify(chat.visible);
        keyClick(Qt.Key_F, Qt.ControlModifier);
        tryCompare(child(dialog, "settingsSearchInput"), "activeFocus", true);
        compare(chat.panel, App.ChatView.Panel.Closed);
    }

    function test_publicClearAfterShowingResults(data) {
        failOnWarning(/DelegateModel.*cancel/i);
        const dialog = userSettings();
        dialog.searchModel.query = "microphone";
        if (data.back) {
            child(dialog, "settingsSearchInput").forceActiveFocus();
            keyClick(Qt.Key_Return);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            keyClick(Qt.Key_Escape);
        }
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        dialog.searchSession.clear();
        compare(dialog.searchModel.query, "");
        compare(dialog.searchSession.mode, SettingsSearchSession.Page);
        verify(dialog.opened);
    }

    function test_clearingInputAfterBackReleasesResultDelegates() {
        failOnWarning(/DelegateModel.*cancel/i);
        const dialog = userSettings();
        const input = child(dialog, "settingsSearchInput");
        dialog.searchModel.query = "microphone";
        input.forceActiveFocus();
        keyClick(Qt.Key_Return);
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        keyClick(Qt.Key_Escape);
        compare(dialog.searchSession.mode, SettingsSearchSession.Results);
        input.forceActiveFocus();
        input.selectAll();
        keyClick(Qt.Key_Backspace);
        compare(dialog.searchModel.query, "");
        compare(dialog.searchSession.mode, SettingsSearchSession.Page);
        verify(dialog.opened);
    }

    function test_backToLongResultsKeepsSelectionVisible() {
        const dialog = userSettings();
        dialog.searchModel.query = "a";
        verify(dialog.searchSession.resultCount > 10);
        dialog.searchSession.activate("user.spaces.auto-join-voice");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        dialog.searchSession.backToResults();
        compare(dialog.searchSession.selectedKey, "user.spaces.auto-join-voice");
        const list = child(dialog, "settingsSearchResultsList");
        waitForPolish(list);
        verify(waitForRendering(list));
        compare(list.currentIndex, dialog.searchSession.selectionIndex());
        const row = list.itemAtIndex(list.currentIndex);
        verify(row !== null);
        verify(row.y >= list.contentY && row.y + row.height <= list.contentY + list.height,
            "Back reveals the selected row in a long result list");
    }

    function test_allIncludedUserEntriesRevealExistingControls_data() {
        return [
            { tag: "rnnoise", suppression: "rnnoise", background: "off" },
            { tag: "webrtc-image", suppression: "webrtc", background: "image" },
            { tag: "unprocessed", suppression: "off", background: "off" }
        ];
    }

    function test_allIncludedUserEntriesRevealExistingControls(data) {
        audio.noiseSuppression = data.suppression;
        media.cameraBackgroundMode = data.background;
        const dialog = userSettings();
        dialog.searchModel.query = "settings";
        const keys = dialog.searchModel.includedKeys();
        for (const key of keys) {
            dialog.searchSession.activate(key);
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page, 5000,
                key + " reveals an existing anchor");
            verify(dialog.searchSession.anchors[key].highlighted, key);
        }
        compare(media.refreshVideoEncodersCalls, 0);
        compare(media.startCameraCalls, 0);
        compare(media.startSharingCalls, 0);
        verify(audio.microphoneTest !== App.MicrophoneTest.On);
        verify(!keybinds.recording);
        compare(updateManager.checkCount, 0);
        compare(updateManager.lastInstalled, "");
        compare(logExporter.sendCount, 0);
        compare(logExporter.prepareCount, 0);
        compare(logExporter.savedFile.toString(), "");
    }

    function test_disabledUpdateActionsKeepReasonNearControl() {
        updateManager.busy = true;
        updateManager.releaseNotes = [{ version: "1.2.3", channel: "stable",
            notes: "A long release history paragraph.\n\n".repeat(80) }];
        const dialog = userSettings();
        dialog.searchModel.query = "updates";
        dialog.searchSession.activate("user.advanced.update-actions");
        tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
        const action = child(dialog, "updateActionButton");
        const reason = child(dialog, "searchReason-user.advanced.update-actions");
        verify(!action.enabled && !action.activeFocus);
        verify(reason.visible);
        const viewport = dialog.searchSession.anchors["user.advanced.update-actions"].viewport;
        const position = reason.mapToItem(viewport, 0, 0);
        verify(position.y >= 0 && position.y + reason.height <= viewport.height,
            "The disabled reason remains beside the destination above release history");
        compare(updateManager.checkCount, 0);
        compare(updateManager.lastInstalled, "");
    }

    function test_userSearchLayout_data() {
        const rows = [];
        for (const language of ["en", "ru"]) {
            for (const scale of [0.8, 1, 1.5]) {
                for (const layout of [{ name: "desktop", size: Qt.size(Math.round(920 * scale), Math.round(640 * scale)), mobile: false, compact: false },
                        { name: "compact", size: Qt.size(Math.round(600 * scale), Math.round(640 * scale)), mobile: false, compact: true },
                        { name: "mobile", size: Qt.size(360, 780), mobile: true, compact: true }]) {
                    rows.push({ tag: language + "-" + Math.round(scale * 100) + "-" + layout.name,
                        language: language, scale: scale, size: layout.size, mobile: layout.mobile, compact: layout.compact });
                }
            }
            rows.push({ tag: language + "-150-cramped-compact", language: language,
                scale: 1.5, size: Qt.size(600, 640), mobile: false, compact: true });
        }
        return rows;
    }

    function test_userSearchLayout(data) {
        const window = testCase.Window.window;
        const oldSize = Qt.size(window.width, window.height);
        const oldScale = Theme.uiScale;
        const oldLanguage = languageSettings.language;
        let dialog = null;
        try {
            window.width = data.size.width;
            window.height = data.size.height;
            Theme.uiScale = data.scale;
            languageSettings.language = data.language;
            overlaySettings.enabled = false;
            dialog = userSettings({ mobile: data.mobile, width: data.size.width, height: data.size.height });
            compare(dialog.compactLayout, data.compact);
            compare(dialog.mobile, data.mobile);
            dialog.searchModel.query = "overlay";
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const input = child(dialog, "settingsSearchInput");
            verify(input.width > 0 && input.width <= dialog.width);
            verify(dialog.searchSession.resultCount > 0);
            const directory = uiTestHarness.captureDirectory();
            if (directory)
                grabImage(dialog.contentItem.parent).save(directory + "/user-results-" + data.tag + ".png");
            dialog.searchSession.activate("user.general.overlay-corner");
            tryCompare(dialog.searchSession, "mode", SettingsSearchSession.Page);
            waitForPolish(dialog.contentItem);
            verify(waitForRendering(dialog.contentItem));
            const back = child(dialog, "settingsSearchBack");
            const backPosition = back.mapToItem(dialog.contentItem, 0, 0);
            verify(back.visible && backPosition.y >= 0
                && backPosition.y + back.height <= dialog.contentItem.height);
            const reason = child(dialog, "searchReason-user.general.overlay-corner");
            const destinationViewport = dialog.searchSession.anchors["user.general.overlay-corner"].viewport;
            const reasonPosition = reason.mapToItem(destinationViewport, 0, 0);
            const target = dialog.searchSession.anchors["user.general.overlay-corner"].targetItem;
            const targetPosition = target.mapToItem(destinationViewport, 0, 0);
            if (directory)
                grabImage(dialog.contentItem.parent).save(directory + "/user-destination-" + data.tag + ".png");
            verify(reason.visible && reasonPosition.y >= 0
                && reasonPosition.y + reason.height <= destinationViewport.height,
                "reason y=" + reasonPosition.y + " height=" + reason.height + " viewport=" + destinationViewport.height
                + " targetHeight=" + dialog.searchSession.anchors["user.general.overlay-corner"].targetItem.height
                + " controlY=" + child(dialog, "overlayCornerBox").mapToItem(destinationViewport, 0, 0).y
                + " controlHeight=" + child(dialog, "overlayCornerBox").height);
            verify(targetPosition.y >= -1 && targetPosition.y + target.height <= destinationViewport.height + 1,
                "The complete setting title, control and disabled reason fit the destination viewport");
        } finally {
            if (dialog)
                dialog.close();
            Theme.uiScale = oldScale;
            languageSettings.language = oldLanguage;
            window.width = oldSize.width;
            window.height = oldSize.height;
        }
    }

    Component {
        id: fixtureComponent
        Item {
            id: fixture
            width: 560
            height: 440
            property alias search: search
            property alias model: model
            property alias field: field
            property alias results: results
            property alias viewport: viewport
            property alias group: group
            property alias row: row
            property alias editor: editor
            property alias popup: popup
            property alias disabledEntry: disabledEntry
            property alias targetEntry: targetEntry
            property alias section: section
            property bool automaticResume: true
            property bool cancelRevealOnExpand: false
            property bool editing: false
            property int editorEscapes: 0
            property int closes: 0
            property int routes: 0
            property int writes: 0
            Rectangle { anchors.fill: parent; color: Theme.bgPrimary }
            Keys.priority: Keys.AfterItem
            Keys.onEscapePressed: event => {
                if (!search.handleEscape())
                    ++fixture.closes;
                event.accepted = true;
            }

            App.SettingsSearchSection {
                id: section
                sectionId: "audio"
                titleSource: "Audio <img src='https://invalid.invalid/x'>"
                App.SettingsSearchEntry {
                    key: "input"
                    titleSource: "Microphone input device"
                    hintSource: "Choose a microphone"
                    aliasesSource: "microphone"
                }
                App.SettingsSearchEntry {
                    id: disabledEntry
                    key: "volume"
                    titleSource: "Microphone volume"
                    availability: App.SettingsSearchEntry.Disabled
                    disabledReason: "A long unavailable reason that must wrap and remain visible beside the setting title."
                }
                App.SettingsSearchEntry {
                    id: targetEntry
                    key: "permission"
                    titleSource: "Manage microphone"
                    availability: App.SettingsSearchEntry.NeedsTarget
                    targetLabel: "Role <b>admin</b>"
                }
            }
            Connections {
                target: group
                function onExpandedChanged() {
                    if (fixture.cancelRevealOnExpand && group.expanded)
                        search.backToResults();
                }
            }
            App.SettingsSearchModel {
                id: model
                languageSettings: testCase.languageSettings
                contextKey: "user"
                sections: [section]
            }
            SettingsSearchSession {
                id: search
                model: model
                currentSectionId: "audio"
                onRouteRequested: (entry, generation) => {
                    ++fixture.routes;
                    if (entry.availability === App.SettingsSearchEntry.NeedsTarget) {
                        search.waitForTarget(generation);
                    } else if (fixture.automaticResume)
                        search.resume(generation);
                }
            }
            SettingsSearchField {
                id: field
                width: parent.width
                session: search
            }
            SettingsSearchResults {
                id: results
                anchors.top: field.bottom
                anchors.bottom: parent.bottom
                width: parent.width
                visible: search.mode === SettingsSearchSession.Results
                session: search
            }
            Flickable {
                id: viewport
                anchors.top: field.bottom
                anchors.bottom: parent.bottom
                width: parent.width
                visible: search.mode !== SettingsSearchSession.Results
                clip: true
                contentWidth: width
                contentHeight: column.implicitHeight
                ColumnLayout {
                    id: column
                    width: viewport.width
                    spacing: Theme.space16
                    Item { Layout.preferredHeight: 900; Layout.fillWidth: true }
                    CollapsibleSection {
                        id: group
                        title: "Advanced"
                        Layout.fillWidth: true
                        ColumnLayout {
                            id: row
                            Layout.fillWidth: true
                            spacing: Theme.space4
                            Text {
                                text: disabledEntry.title
                                color: Theme.textStrong
                                font.pixelSize: Theme.fontMd
                                textFormat: Text.PlainText
                                Layout.fillWidth: true
                            }
                            Text {
                                text: disabledEntry.disabledReason
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }
                            DiscordTextField {
                                id: editor
                                enabled: disabledEntry.availability === App.SettingsSearchEntry.Available
                                Layout.fillWidth: true
                                text: "unsaved value"
                                onTextEdited: ++fixture.writes
                                Keys.onEscapePressed: event => {
                                    if (fixture.editing) {
                                        fixture.editing = false;
                                        ++fixture.editorEscapes;
                                        event.accepted = true;
                                    } else {
                                        event.accepted = false;
                                    }
                                }
                            }
                        }
                    }
                    Item { Layout.preferredHeight: 600; Layout.fillWidth: true }
                }
            }
            Popup {
                id: popup
                parent: fixture
                width: 180
                height: 100
                modal: true
                focus: true
                closePolicy: Popup.CloseOnEscape
                contentItem: DiscordTextField {}
            }
        }
    }

    Component {
        id: anchorComponent
        SettingsSearchAnchor {}
    }

    Component {
        id: replacementEntryComponent
        App.SettingsSearchEntry {
            key: "volume"
            titleSource: "Replacement microphone volume"
        }
    }

    Component {
        id: geometryTargetComponent
        Item { width: 0; height: 100; y: 1200 }
    }

    Component {
        id: viewportHelperComponent
        App.SettingsSearchViewport {}
    }

    function fixture() {
        const item = createTemporaryObject(fixtureComponent, testCase.Window.contentItem);
        verify(item !== null);
        waitForPolish(item);
        return item;
    }

    function anchor(item) {
        return createTemporaryObject(anchorComponent, item, {
            session: item.search, entry: item.disabledEntry,
            targetItem: item.row, viewport: item.viewport,
            focusItem: item.editor, groups: [item.group]
        });
    }

    function test_queryAndEmptyState() {
        const item = fixture();
        const input = child(item, "settingsSearchInput");
        input.text = "microphone";
        input.textEdited();
        compare(item.model.query, "microphone");
        compare(item.search.mode, SettingsSearchSession.Results);
        compare(item.search.resultCount, 3);
        compare(item.results.count, 3);
        compare(item.search.selectedKey, "input");
        item.model.query = "zzzzzzzzzz";
        compare(item.search.resultCount, 0);
        verify(child(item, "settingsSearchEmpty").visible);
        item.model.query = "";
        compare(item.search.mode, SettingsSearchSession.Page);
        compare(item.search.currentSectionId, "audio");
    }

    function test_keyboardSelectionAndEscapePriority() {
        const item = fixture();
        anchor(item);
        item.model.query = "microphone";
        item.field.focusQuery();
        keyClick(Qt.Key_Down);
        compare(item.search.selectedKey, "volume");
        keyClick(Qt.Key_Return);
        compare(item.routes, 1);
        compare(item.search.mode, SettingsSearchSession.Page);
        item.disabledEntry.availability = App.SettingsSearchEntry.Available;
        item.editor.forceActiveFocus();
        item.editing = true;
        keyClick(Qt.Key_Escape);
        compare(item.editorEscapes, 1);
        compare(item.search.mode, SettingsSearchSession.Page);
        item.popup.open();
        tryCompare(item.popup, "opened", true);
        keyClick(Qt.Key_Escape);
        tryCompare(item.popup, "visible", false);
        compare(item.search.mode, SettingsSearchSession.Page);
        compare(item.model.query, "microphone");
        item.editor.forceActiveFocus();
        keyClick(Qt.Key_Escape);
        compare(item.search.mode, SettingsSearchSession.Results);
        compare(item.search.selectedKey, "volume");
        keyClick(Qt.Key_Escape);
        compare(item.model.query, "");
        keyClick(Qt.Key_Escape);
        compare(item.closes, 1);
    }

    function test_revealCollapsedDisabledRow() {
        const item = fixture();
        const marker = anchor(item);
        const value = item.editor.text;
        item.model.query = "volume";
        item.field.focusQuery();
        item.search.activate("volume");
        compare(item.group.expanded, true);
        tryCompare(item.search, "mode", SettingsSearchSession.Page);
        verify(marker.highlighted);
        const position = item.row.mapToItem(item.viewport, 0, 0);
        verify(position.y >= -1);
        verify(position.y + item.row.height <= item.viewport.height + 1);
        verify(!item.editor.activeFocus);
        compare(item.editor.text, value);
        compare(item.writes, 0);
        const height = item.row.implicitHeight;
        tryCompare(marker, "highlighted", false, Theme.animAttentionHold + Theme.animAttentionFade + 1000);
        compare(item.row.implicitHeight, height);
    }

    function test_backRemainsVisible() {
        const item = fixture();
        anchor(item);
        item.model.query = "volume";
        item.search.activate("volume");
        tryCompare(item.search, "mode", SettingsSearchSession.Page);
        item.viewport.contentY = item.viewport.contentHeight - item.viewport.height;
        const back = child(item, "settingsSearchBack");
        verify(back.visible);
        const position = back.mapToItem(item, 0, 0);
        verify(position.y >= 0 && position.y + back.height <= item.height);
        mouseClick(back, back.width / 2, back.height / 2);
        compare(item.search.mode, SettingsSearchSession.Results);
        compare(item.model.query, "volume");
        compare(item.search.selectedKey, "volume");
        item.search.activate("permission");
        compare(item.search.mode, SettingsSearchSession.ChoosingTarget);
        verify(back.visible);
        item.search.clear();
        compare(item.model.query, "");
        compare(item.search.selectedKey, "");
    }

    function test_staleGenerationCannotReveal() {
        const item = fixture();
        anchor(item);
        item.automaticResume = false;
        item.model.query = "volume";
        item.search.activate("volume");
        const oldGeneration = item.search.generation;
        item.model.query = "microphone";
        item.search.resume(oldGeneration);
        compare(item.search.mode, SettingsSearchSession.Results);
        verify(!item.group.expanded);
        item.search.activate("volume");
        const hiddenGeneration = item.search.generation;
        item.disabledEntry.included = false;
        item.search.resume(hiddenGeneration);
        compare(item.search.mode, SettingsSearchSession.Results);
        verify(!item.group.expanded);
        item.disabledEntry.included = true;
        item.search.activate("volume");
        const contextGeneration = item.search.generation;
        item.model.contextKey = "another-user";
        item.search.resume(contextGeneration);
        compare(item.search.mode, SettingsSearchSession.Page);
        verify(!item.group.expanded);
    }

    function test_staleRevealCannotFocusAfterCancellation() {
        const item = fixture();
        const marker = anchor(item);
        item.automaticResume = false;
        item.model.query = "microphone";
        item.search.activate("volume");
        const generation = item.search.generation;
        item.cancelRevealOnExpand = true;
        item.search.resume(generation);
        compare(item.search.mode, SettingsSearchSession.Results);
        item.search.resume(generation);
        verify(item.group.expanded, "the cancellation happens during the guarded reveal callback");
        verify(!marker.highlighted);
        verify(!item.editor.activeFocus);
        compare(item.search.pendingKey, "");
    }

    function test_selectionSurvivesResetAndFallsBack() {
        const item = fixture();
        item.model.query = "microphone";
        item.search.selectedKey = "volume";
        item.model.query = "volume";
        compare(item.search.resultCount, 1);
        compare(item.search.selectedKey, "volume");
        item.model.query = "microphone";
        compare(item.search.resultCount, 3);
        compare(item.search.selectedKey, "volume");
        compare(child(item, "settingsSearchResultsList").currentIndex, 1);
        item.disabledEntry.disabledReason = "Updated unavailable reason";
        compare(item.search.resultCount, 3);
        compare(item.search.selectedKey, "volume");
        item.disabledEntry.included = false;
        tryCompare(item.search, "resultCount", 2);
        compare(item.search.selectedKey, "input");
        item.model.query = "permission";
        compare(item.search.resultCount, 0);
        compare(item.search.selectedKey, "");
    }

    function test_enterWithoutSelectionUsesFirstResult() {
        const item = fixture();
        item.model.query = "microphone";
        item.search.selectedKey = "";
        item.field.focusQuery();
        keyClick(Qt.Key_Return);
        compare(item.routes, 1);
        compare(item.search.selectedKey, "input");
    }

    function test_directAvailabilityContinuesPendingReveal_data() {
        return [{tag: "gain", available: false}, {tag: "loss", available: true}];
    }

    function test_directAvailabilityContinuesPendingReveal(data) {
        const item = fixture();
        const marker = anchor(item);
        item.automaticResume = false;
        item.disabledEntry.availability = data.available ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled;
        item.model.query = "volume";
        item.search.activate("volume");
        const generation = item.search.generation;
        item.disabledEntry.availability = data.available ? App.SettingsSearchEntry.Disabled : App.SettingsSearchEntry.Available;
        item.disabledEntry.disabledReason = "Current direct reason after an availability transition. ".repeat(3);
        compare(item.search.generation, generation, "same visible direct entry keeps the request");
        item.search.resume(generation);
        compare(item.search.mode, SettingsSearchSession.Page);
        verify(item.group.expanded && marker.highlighted);
        compare(item.editor.activeFocus, !data.available);
        assertInViewport(item.row, item.viewport, "current direct title, control and reason");
        compare(item.writes, 0);
    }

    function test_directAvailabilitySettlesInsideReveal_data() {
        return [{tag: "scroll-gain", phase: "scroll", gain: true},
            {tag: "scroll-loss", phase: "scroll", gain: false},
            {tag: "focus-loss", phase: "focus", gain: false},
            {tag: "layout-gain", phase: "layout", gain: true},
            {tag: "layout-loss", phase: "layout", gain: false}];
    }

    function test_directAvailabilitySettlesInsideReveal(data) {
        failOnWarning(/.*/);
        const item = fixture();
        const marker = anchor(item);
        item.disabledEntry.availability = data.gain ? App.SettingsSearchEntry.Disabled : App.SettingsSearchEntry.Available;
        item.field.focusQuery();
        let generation = -1;
        const change = () => {
            if (generation >= 0 || !item.search.pendingKey
                || (data.phase === "focus" && !item.editor.activeFocus))
                return;
            generation = item.search.generation;
            item.disabledEntry.disabledReason = "Current reason after direct " + data.phase + ": " + "A wrapped explanation. ".repeat(5);
            item.disabledEntry.availability = data.gain ? App.SettingsSearchEntry.Available : App.SettingsSearchEntry.Disabled;
        };
        const signal = data.phase === "focus" ? item.editor.activeFocusChanged
            : data.phase === "layout" ? item.row.heightChanged : item.viewport.contentYChanged;
        signal.connect(change);
        try {
            if (data.phase === "layout") {
                item.width = 420;
                item.disabledEntry.disabledReason = item.disabledEntry.disabledReason.repeat(3);
            }
            item.model.query = "volume";
            item.search.activate("volume");
            verify(generation >= 0, "real " + data.phase + " callback changed availability while revealing");
            compare(item.search.generation, generation);
            compare(item.search.mode, SettingsSearchSession.Page);
            verify(marker.highlighted);
            compare(item.editor.activeFocus, data.gain, "focus follows current enabled state");
            assertInViewport(item.row, item.viewport, "settled direct title, control and current reason");
            compare(item.writes, 0);
            const captures = uiTestHarness.captureDirectory();
            if (captures)
                grabImage(item).save(captures + "/whole-fix-direct-" + data.tag + ".png");
        } finally {
            signal.disconnect(change);
        }
    }

    function test_replacedEntryCannotUseOldAnchor() {
        const item = fixture();
        const oldAnchor = anchor(item);
        const replacement = createTemporaryObject(replacementEntryComponent, item);
        item.section.removeEntry(item.disabledEntry);
        item.section.addEntry(replacement);
        item.model.query = "volume";
        item.search.activate("volume");
        compare(item.search.mode, SettingsSearchSession.Revealing);
        verify(!item.group.expanded);
        verify(!oldAnchor.highlighted);
        const currentAnchor = createTemporaryObject(anchorComponent, item, {
            session: item.search, entry: replacement,
            targetItem: item.row, viewport: item.viewport, groups: [item.group]
        });
        compare(item.search.mode, SettingsSearchSession.Page);
        verify(currentAnchor.highlighted);
    }

    function test_resumeWaitsForExplicitTargetIncludingDisabled() {
        const item = fixture();
        const marker = createTemporaryObject(anchorComponent, item, {
            session: item.search, entry: item.targetEntry,
            targetItem: item.row, viewport: item.viewport,
            focusItem: item.editor, groups: [item.group]
        });
        item.model.query = "manage";
        item.search.activate("permission");
        compare(item.search.mode, SettingsSearchSession.ChoosingTarget);
        const generation = item.search.generation;
        item.search.resume(generation);
        compare(item.search.mode, SettingsSearchSession.ChoosingTarget);
        verify(!item.group.expanded);
        item.targetEntry.disabledReason = "The selected role is read only";
        item.targetEntry.availability = App.SettingsSearchEntry.Disabled;
        compare(item.search.mode, SettingsSearchSession.ChoosingTarget);
        item.search.resume(generation);
        compare(item.search.mode, SettingsSearchSession.Page);
        verify(marker.highlighted);
        verify(!item.editor.activeFocus);
    }

    function test_geometryReadinessRetriesOnlyCurrentRequest() {
        const item = fixture();
        const target = createTemporaryObject(geometryTargetComponent, item.viewport.contentItem);
        const helper = createTemporaryObject(viewportHelperComponent, item);
        compare(helper.reveal(null, item.viewport, null), false);
        compare(helper.reveal(target, null, null), false);
        compare(helper.reveal(target, item.viewport, null), false);
        const marker = createTemporaryObject(anchorComponent, item, {
            session: item.search, entry: item.disabledEntry,
            targetItem: target, viewport: item.viewport
        });
        item.model.query = "volume";
        item.search.activate("volume");
        compare(item.search.mode, SettingsSearchSession.Revealing);
        compare(item.viewport.contentY, 0);
        target.width = 200;
        compare(item.search.mode, SettingsSearchSession.Page);
        verify(marker.highlighted);
        verify(item.viewport.contentY >= 0);
        verify(item.viewport.contentY <= item.viewport.contentHeight - item.viewport.height);
        const point = target.mapToItem(item.viewport, 0, 0);
        verify(point.y >= 0 && point.y + target.height <= item.viewport.height);

        item.search.backToResults();
        item.viewport.contentY = 0;
        target.width = 0;
        item.search.activate("volume");
        const generation = item.search.generation;
        item.model.query = "manage";
        target.width = 200;
        item.search.resume(generation);
        compare(item.search.mode, SettingsSearchSession.Results);
        compare(item.viewport.contentY, 0);
    }

    function test_disabledResultIsClickable() {
        const item = fixture();
        anchor(item);
        item.model.query = "volume";
        waitForPolish(item.results);
        const result = child(item, "settingsSearchResult-volume");
        verify(result.enabled);
        mouseClick(result, result.width / 2, result.height / 2);
        compare(item.routes, 1);
        compare(item.search.mode, SettingsSearchSession.Page);
        verify(!item.editor.activeFocus);
        compare(item.writes, 0);
    }

    function test_availableTargetReceivesFocusWithoutEditing() {
        const item = fixture();
        anchor(item);
        item.disabledEntry.availability = App.SettingsSearchEntry.Available;
        const value = item.editor.text;
        item.model.query = "volume";
        item.search.activate("volume");
        compare(item.search.mode, SettingsSearchSession.Page);
        verify(item.editor.activeFocus);
        compare(item.editor.text, value);
        compare(item.writes, 0);
    }

    function test_pendingRevealUsesCurrentWidthAndLanguage() {
        const item = fixture();
        const previousLanguage = testCase.languageSettings.language;
        const previousScale = Theme.uiScale;
        try {
            anchor(item);
            item.automaticResume = false;
            item.model.query = "volume";
            item.search.activate("volume");
            const generation = item.search.generation;
            item.width = 360;
            item.height = 640;
            Theme.uiScale = 1.5;
            testCase.languageSettings.language = "ru";
            item.search.resume(generation);
            verify(waitForRendering(item));
            compare(item.search.mode, SettingsSearchSession.Page);
            const position = item.row.mapToItem(item.viewport, 0, 0);
            verify(position.y >= -1 && position.y + item.row.height <= item.viewport.height + 1);
        } finally {
            Theme.uiScale = previousScale;
            testCase.languageSettings.language = previousLanguage;
        }
    }

    function test_queryChangeDuringPolishCancelsReveal() {
        const item = fixture();
        const marker = anchor(item);
        let changed = false;
        item.row.heightChanged.connect(() => {
            if (!changed && item.search.pendingKey) {
                changed = true;
                item.model.query = "manage";
            }
        });
        item.width = 420;
        item.disabledEntry.disabledReason = item.disabledEntry.disabledReason.repeat(10);
        item.model.query = "volume";
        item.search.activate("volume");
        verify(changed, "the real layout callback changed the query during reveal");
        compare(item.model.query, "manage");
        compare(item.search.mode, SettingsSearchSession.Results);
        verify(!marker.highlighted);
    }

    function test_focusCallbackCannotCompleteStaleReveal_data() {
        return [
            { tag: "query", action: "query" },
            { tag: "context", action: "context" },
            { tag: "another-entry", action: "another-entry" },
            { tag: "same-entry-new-generation", action: "same-entry-new-generation" },
            { tag: "same-entry-awaiting-resume", action: "same-entry-awaiting-resume" },
            { tag: "completed-other-entry", action: "completed-other-entry" }
        ];
    }

    function test_focusCallbackCannotCompleteStaleReveal(data) {
        const item = fixture();
        const marker = anchor(item);
        const otherMarker = data.action === "completed-other-entry"
            ? createTemporaryObject(anchorComponent, item, {
                session: item.search, entry: item.model.entry("input"),
                targetItem: item.row, viewport: item.viewport,
                focusItem: item.editor, groups: [item.group]
            }) : null;
        item.disabledEntry.availability = App.SettingsSearchEntry.Available;
        item.model.query = "volume";
        item.field.focusQuery();
        let changed = false;
        item.editor.activeFocusChanged.connect(() => {
            if (!item.editor.activeFocus || changed)
                return;
            changed = true;
            switch (data.action) {
            case "query":
                item.model.query = "manage";
                break;
            case "context":
                item.model.contextKey = "another-user";
                break;
            case "another-entry":
                item.search.activate("permission");
                break;
            case "same-entry-new-generation":
                item.search.activate("volume");
                break;
            case "same-entry-awaiting-resume":
                item.automaticResume = false;
                item.search.activate("volume");
                break;
            case "completed-other-entry":
                item.search.activate("input");
                break;
            }
        });

        item.search.activate("volume");
        verify(changed, "the real forceActiveFocus callback invalidated the original reveal");
        if (data.action !== "same-entry-new-generation")
            verify(!marker.highlighted, "a canceled reveal must not show its highlight after the callback returns");
        switch (data.action) {
        case "query":
            compare(item.model.query, "manage");
            compare(item.search.mode, SettingsSearchSession.Results);
            compare(item.search.pendingKey, "");
            break;
        case "context":
            compare(item.model.contextKey, "another-user");
            compare(item.model.query, "");
            compare(item.search.mode, SettingsSearchSession.Page);
            compare(item.search.pendingKey, "");
            break;
        case "another-entry":
            compare(item.search.mode, SettingsSearchSession.ChoosingTarget);
            compare(item.search.pendingKey, "permission");
            compare(item.search.selectedKey, "permission");
            break;
        case "same-entry-new-generation":
            compare(item.search.mode, SettingsSearchSession.Page);
            compare(item.search.pendingKey, "");
            compare(item.search.selectedKey, "volume");
            compare(item.routes, 2);
            verify(marker.highlighted, "the explicitly resumed newer request finishes after the old callback unwinds");
            break;
        case "same-entry-awaiting-resume":
            compare(item.search.mode, SettingsSearchSession.Revealing);
            compare(item.search.pendingKey, "volume");
            compare(item.search.resumedGeneration, -1);
            compare(item.routes, 2);
            break;
        case "completed-other-entry":
            compare(item.search.mode, SettingsSearchSession.Page);
            compare(item.search.pendingKey, "");
            compare(item.search.selectedKey, "input");
            compare(item.routes, 2);
            verify(otherMarker.highlighted);
            break;
        }
    }

    function test_scaledTranslatedLayout_data() {
        const rows = [];
        for (const language of ["en", "ru"]) {
            for (const scale of [0.8, 1.0, 1.5]) {
                for (const size of [Qt.size(560, 440), Qt.size(360, 640)]) {
                    rows.push({ tag: language + "-" + Math.round(scale * 100) + "-" + size.width,
                        language: language, scale: scale, size: size });
                }
            }
        }
        return rows;
    }

    function test_scaledTranslatedLayout(data) {
        const previousScale = Theme.uiScale;
        const previousLanguage = testCase.languageSettings.language;
        const item = fixture();
        try {
            Theme.uiScale = data.scale;
            testCase.languageSettings.language = data.language;
            item.width = data.size.width;
            item.height = data.size.height;
            item.model.query = "microphone";
            waitForPolish(item);
            verify(waitForRendering(item));
            const input = child(item, "settingsSearchInput");
            verify(input.width > 0 && input.width <= item.width);
            compare(item.results.count, 3);
            const result = child(item, "settingsSearchResult-volume");
            verify(result.width <= item.width);
            verify(result.implicitHeight >= Theme.controlHeight);
            const directory = uiTestHarness.captureDirectory();
            if (directory)
                grabImage(item).save(directory + "/results-" + data.tag + ".png");

            anchor(item);
            item.search.activate("volume");
            waitForPolish(item);
            verify(waitForRendering(item));
            compare(item.search.mode, SettingsSearchSession.Page);
            const back = child(item, "settingsSearchBack");
            const position = back.mapToItem(item, 0, 0);
            verify(back.visible && position.y >= 0 && position.y + back.height <= item.height);
            const rowPosition = item.row.mapToItem(item.viewport, 0, 0);
            verify(rowPosition.y >= -1 && rowPosition.y + item.row.height <= item.viewport.height + 1);
            if (directory)
                grabImage(item).save(directory + "/destination-" + data.tag + ".png");
        } finally {
            Theme.uiScale = previousScale;
            testCase.languageSettings.language = previousLanguage;
        }
    }

    function test_anchorDestruction() {
        const item = fixture();
        const oldAnchor = anchor(item);
        const replacement = anchor(item);
        oldAnchor.destroy();
        wait(0);
        item.model.query = "volume";
        item.search.activate("volume");
        tryCompare(item.search, "mode", SettingsSearchSession.Page);
        verify(replacement.highlighted);
        replacement.destroy();
        wait(0);
        item.search.backToResults();
        item.viewport.contentY = 0;
        item.search.activate("volume");
        compare(item.search.mode, SettingsSearchSession.Revealing);
        const lateAnchor = anchor(item);
        tryCompare(item.search, "mode", SettingsSearchSession.Page);
        verify(lateAnchor.highlighted);
    }
}
