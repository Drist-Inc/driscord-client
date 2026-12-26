import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "LayoutContractsExtended"

    Component {
        id: profileAppearanceHostComponent
        Item {
            id: host
            required property App.LanguageSettings languageSettings
            required property App.AvatarTint avatarTint
            required property App.Profile profile
            required property App.AppearanceSettings appearance
            required property bool mobile

            App.SettingsSearchSection {
                id: profileSection
                sectionId: "profile-appearance"
                translationContext: "ProfileAppearanceDialog"
                titleSource: "Profile appearance"
                App.SettingsSearchEntry {
                    id: bannerEntry
                    key: "user.account.profile-banner"
                    translationContext: "AccountSettingsPage"
                    titleSource: "Profile banner"
                }
                App.SettingsSearchEntry {
                    id: cosmeticsEntry
                    key: "user.profile-appearance.customize"
                    translationContext: "AccountSettingsPage"
                    titleSource: "Customize profile"
                }
            }
            App.SettingsSearchModel {
                id: searchModel
                languageSettings: host.languageSettings
                contextKey: "profile-ext/" + host.profile.id
                sections: [profileSection]
            }
            SettingsSearchSession {
                id: searchSession
                model: searchModel
            }
            ProfileAppearanceSettingsPage {
                anchors.fill: parent
                mobile: host.mobile
                title: host.mobile ? "" : qsTranslate("ProfileAppearanceDialog", "Profile appearance")
                bannerEntry: bannerEntry
                cosmeticsEntry: cosmeticsEntry
                searchSession: searchSession
                avatarTint: host.avatarTint
                profile: host.profile
                appearance: host.appearance
            }
        }
    }

    readonly property var viewports: [
        { tag: "1280x800", width: 1280, height: 800, mobile: false },
        { tag: "900x640",  width: 900,  height: 640, mobile: false },
        { tag: "390x640",  width: 390,  height: 640, mobile: true }
    ]

    readonly property var layoutAllowlist: []

    property bool captureHeaderWritten: false
    property var savedInitialCatalog: null

    Component {
        id: backdropComponent
        Rectangle {
            anchors.fill: parent
            color: Theme.bgPrimary
            z: -1000
        }
    }

    function initTestCase() {
        savedInitialCatalog = Theme.catalog;
        Theme.catalog = application.appearance.catalog;
    }

    function cleanupTestCase() {
        Theme.catalog = savedInitialCatalog;
    }

    function applyEnvironment(viewport, themeName, lang, uiScale, reducedMotion) {
        const window = testCase.Window.window;
        window.width = viewport.width;
        window.height = viewport.height;
        testCase.width = viewport.width;
        testCase.height = viewport.height;

        Theme.uiScale = (typeof uiScale === "number" && uiScale > 0) ? uiScale : 1;
        Theme.appearance = { reducedMotion: reducedMotion !== false };
        Theme.paletteMode = themeName;
        Theme.paletteId = themeName;
        languageSettings.language = lang;
        Theme.catalogLanguage = lang;
    }

    function restoreEnvironment(saved) {
        Theme.uiScale = saved.uiScale;
        Theme.appearance = saved.appearance;
        Theme.paletteMode = saved.paletteMode;
        Theme.paletteId = saved.paletteId;
        Theme.catalogLanguage = saved.catalogLanguage;
        languageSettings.language = "en";
        const window = testCase.Window.window;
        window.width = saved.width;
        window.height = saved.height;
        testCase.width = saved.width;
        testCase.height = saved.height;
    }

    function snapshotEnvironment() {
        const window = testCase.Window.window;
        return {
            width: window.width,
            height: window.height,
            uiScale: Theme.uiScale,
            appearance: Theme.appearance,
            paletteMode: Theme.paletteMode,
            paletteId: Theme.paletteId,
            catalogLanguage: Theme.catalogLanguage
        };
    }

    function longCopy(lang) {
        if (lang === "ru") {
            return {
                displayName: "Александра Константиновна Соколова",
                username: "aleksandra_sokolova_dev",
                email: "aleksandra.sokolova@example.org",
                serverName: "Команда разработки распределённых сервисов",
                channelGeneral: "общий-чат-команды",
                voiceLounge: "Ежедневная синхронизация разработки",
                peer1: "Константин Владимирович Петров",
                peer2: "Екатерина Александровна Морозова",
                peer3: "Дмитрий Сергеевич Волков",
                roleAdmin: "Администратор сообщества",
                roleMod: "Модератор голосовых каналов",
                attachName: "отчёт-проверки-вёрстки-интерфейса-2026.png",
                sound1: "Фанфары релиза",
                sound2: "Аплодисменты команды разработки",
                sound3: "Звуковой сигнал",
                appGames: "Настольные кости",
                appMedia: "Совместный музыкальный плеер",
                appOther: "Интерактивная доска команды"
            };
        }
        return {
            displayName: "Alexandra Sokolova",
            username: "alexandra_sokolova",
            email: "alexandra.sokolova@example.org",
            serverName: "Distributed Systems Engineering",
            channelGeneral: "general-engineering",
            voiceLounge: "Daily Architecture Sync",
            peer1: "Konstantin Petrov",
            peer2: "Ekaterina Morozova",
            peer3: "Dmitry Volkov",
            roleAdmin: "Workspace Administrator",
            roleMod: "Voice Channel Moderator",
            attachName: "ui-layout-contract-verification-2026.png",
            sound1: "Release Fanfare",
            sound2: "Engineering Team Applause",
            sound3: "Chime",
            appGames: "Tabletop Dice",
            appMedia: "Shared Music Player",
            appOther: "Team Whiteboard"
        };
    }

    function populateBaseSession(copy) {
        profile.displayName = copy.displayName;
        profile.username = copy.username;
        profile.email = copy.email;
        profile.emailVerified = true;

        directory.servers = [
            { id: 1, name: copy.serverName },
            { id: 2, name: copy.roleMod }
        ];
        directory.selectedServerId = 1;
        directory.selectedServerName = copy.serverName;
        directory.selectedServerOwnerId = 1;
        directory.canEditSelectedServer = true;
        directory.canManageSelectedServer = true;
        directory.canManageSelectedRoles = true;
        directory.canViewSelectedInvites = true;
        directory.canCreateSelectedInvite = true;
        directory.canInviteSelectedUsers = true;
        directory.canConnectChannels = true;
        directory.voiceChannels = [
            { id: 10, name: copy.voiceLounge }
        ];
        directory.users = [
            { id: 2, displayName: copy.peer1, username: "kpetrov", avatarUrl: "" },
            { id: 3, displayName: copy.peer2, username: "emorozova", avatarUrl: "" },
            { id: 4, displayName: copy.peer3, username: "dvolkov", avatarUrl: "" }
        ];
        directory.serverMembers = [
            { id: 1, displayName: copy.displayName, username: copy.username, avatarUrl: "", roleIds: [100] },
            { id: 2, displayName: copy.peer1, username: "kpetrov", avatarUrl: "", roleIds: [101] },
            { id: 3, displayName: copy.peer2, username: "emorozova", avatarUrl: "", roleIds: [] }
        ];
        directory.permissionOptions = [
            { id: "view_channel", label: "View channels", description: "See channels and their members.",
              sourceLabel: "View channels", sourceDescription: "See channels and their members.",
              translationContext: "Directory", channel: true, grantable: true },
            { id: "send_messages", label: "Send messages", description: "Post messages in text channels.",
              sourceLabel: "Send messages", sourceDescription: "Post messages in text channels.",
              translationContext: "Directory", channel: true, grantable: true },
            { id: "manage_roles", label: "Manage roles", description: "Create and edit lower roles.",
              sourceLabel: "Manage roles", sourceDescription: "Create and edit lower roles.",
              translationContext: "Directory", channel: false, grantable: true }
        ];
        directory.roles = [
            { id: 100, name: copy.roleAdmin, color: "#5865f2", position: 2, isEveryone: false, hoist: true,
              permissions: ["view_channel", "send_messages", "manage_roles"], editable: true, memberCount: 1 },
            { id: 101, name: copy.roleMod, color: "#23a559", position: 1, isEveryone: false, hoist: false,
              permissions: ["view_channel", "send_messages"], editable: true, memberCount: 2 },
            { id: 102, name: "@everyone", color: "", position: 0, isEveryone: true, hoist: false,
              permissions: ["view_channel"], editable: true, memberCount: 3 }
        ];
        directory.selectedServerRolesEnabled = true;
    }

    function recordAuditResult(screenName, viewport, themeName, lang, uiScale, audit, screenshotName, actualWidth, actualHeight) {
        const dir = uiTestHarness.uiCaptureDirectory();
        if (!dir)
            return;
        const entry = {
            screen: screenName,
            viewport: viewport.tag,
            width: actualWidth ?? viewport.width,
            height: actualHeight ?? viewport.height,
            theme: themeName,
            lang: lang,
            uiScale: uiScale,
            ok: audit.ok,
            screenshot: screenshotName,
            violations: audit.violations.map(v => ({
                kind: v.kind,
                id: v.id,
                message: v.message,
                rect: v.rect
            })),
            allowlisted: audit.allowlisted.map(v => ({
                kind: v.kind,
                id: v.id,
                ruleId: v.ruleId,
                todo: v.todo,
                message: v.message,
                rect: v.rect
            }))
        };
        const append = testCase.captureHeaderWritten;
        const wrote = uiTestHarness.writeUiCaptureFile("layout-results-extended.jsonl", JSON.stringify(entry) + "\n", append);
        verify(wrote, "Failed to write extended layout audit manifest entry for " + screenName);
        testCase.captureHeaderWritten = true;
    }

    // Representative matrix covering all 4 palettes, both languages, all 3 viewports,
    // and uiScale 1.0, 1.25, and 1.50.
    function buildExtendedMatrix(allowedViewports) {
        const rows = [];
        const vps = allowedViewports ?? testCase.viewports;
        for (let i = 0; i < vps.length; ++i) {
            const vp = vps[i];
            if (vp.tag === "1280x800") {
                rows.push({ tag: vp.tag + "_dark_ru_s100",     viewport: vp, theme: "dark",     lang: "ru", scale: 1.0 });
                rows.push({ tag: vp.tag + "_light_en_s100",    viewport: vp, theme: "light",    lang: "en", scale: 1.0 });
                rows.push({ tag: vp.tag + "_amoled_ru_s100",   viewport: vp, theme: "amoled",   lang: "ru", scale: 1.0 });
                rows.push({ tag: vp.tag + "_contrast_en_s100", viewport: vp, theme: "contrast", lang: "en", scale: 1.0 });
                rows.push({ tag: vp.tag + "_dark_ru_s125",     viewport: vp, theme: "dark",     lang: "ru", scale: 1.25 });
                rows.push({ tag: vp.tag + "_light_en_s150",    viewport: vp, theme: "light",    lang: "en", scale: 1.5 });
            } else if (vp.tag === "900x640") {
                rows.push({ tag: vp.tag + "_dark_ru_s100",     viewport: vp, theme: "dark",     lang: "ru", scale: 1.0 });
                rows.push({ tag: vp.tag + "_light_en_s125",    viewport: vp, theme: "light",    lang: "en", scale: 1.25 });
                rows.push({ tag: vp.tag + "_contrast_ru_s150", viewport: vp, theme: "contrast", lang: "ru", scale: 1.5 });
            } else {
                rows.push({ tag: vp.tag + "_dark_ru_s100",     viewport: vp, theme: "dark",     lang: "ru", scale: 1.0 });
                rows.push({ tag: vp.tag + "_light_en_s100",    viewport: vp, theme: "light",    lang: "en", scale: 1.0 });
                rows.push({ tag: vp.tag + "_amoled_ru_s125",   viewport: vp, theme: "amoled",   lang: "ru", scale: 1.25 });
                rows.push({ tag: vp.tag + "_contrast_en_s150", viewport: vp, theme: "contrast", lang: "en", scale: 1.5 });
            }
        }
        return rows;
    }

    function buildWindowMatrix() {
        const vp = testCase.viewports[0]; // 1280x800 host window
        return [
            { tag: "window_dark_ru_s100",     viewport: vp, theme: "dark",     lang: "ru", scale: 1.0 },
            { tag: "window_light_en_s100",    viewport: vp, theme: "light",    lang: "en", scale: 1.0 },
            { tag: "window_amoled_ru_s100",   viewport: vp, theme: "amoled",   lang: "ru", scale: 1.0 },
            { tag: "window_contrast_en_s100", viewport: vp, theme: "contrast", lang: "en", scale: 1.0 },
            { tag: "window_dark_ru_s125",     viewport: vp, theme: "dark",     lang: "ru", scale: 1.25 },
            { tag: "window_light_en_s150",    viewport: vp, theme: "light",    lang: "en", scale: 1.5 }
        ];
    }

    function runScreenContract(screenName, data, setupFn, options) {
        const opts = options ?? {};
        const saved = snapshotEnvironment();
        let target = null;
        let backdrop = null;
        const scale = (typeof data.scale === "number" && data.scale > 0) ? data.scale : 1.0;
        try {
            applyEnvironment(data.viewport, data.theme, data.lang, scale, true);
            const copy = longCopy(data.lang);
            populateBaseSession(copy);

            backdrop = backdropComponent.createObject(testCase.Window.contentItem);

            target = setupFn(data.viewport, copy, data.theme, data.lang);
            verify(target !== null, "Failed to instantiate screen " + screenName);

            const isWindow = uiTestHarness.inheritsType(target, "QQuickWindow");
            const auditViewport = isWindow ? target.contentItem : testCase.Window.contentItem;
            const renderTarget = isWindow ? target.contentItem : testCase.Window.contentItem;
            verify(auditViewport !== null, "Missing contentItem for " + screenName);

            waitForRendering(renderTarget);
            waitForPolish(layoutVisualRoot(target));
            waitForRendering(renderTarget);

            if (typeof opts.afterRender === "function") {
                opts.afterRender(target, auditViewport);
                waitForRendering(renderTarget);
            }

            const screenshotName = captureUiScreenshot(
                renderTarget, screenName, data.viewport.tag, data.theme, data.lang, scale
            );

            const audit = auditLayoutContracts(target, auditViewport, Object.assign({
                allowlist: testCase.layoutAllowlist
            }, opts.auditOptions ?? {}));
            recordAuditResult(
                screenName, data.viewport, data.theme, data.lang, scale, audit, screenshotName,
                Math.round(auditViewport.width), Math.round(auditViewport.height)
            );

            if (!audit.ok) {
                const lines = audit.violations.map(v => "  [" + v.kind + "] " + v.message);
                fail("Layout contract violations on " + screenName + " (" + data.tag + "):\n" + lines.join("\n"));
            }
            if (typeof opts.afterAudit === "function")
                opts.afterAudit(target, auditViewport, data, scale);
        } finally {
            session.spaceScene.stopMovement();
            session.spaceScene.editor.endStroke();
            if (target && typeof target.close === "function" && uiTestHarness.inheritsType(target, "QQuickPopup"))
                target.close();
            if (target && loadedObjects.indexOf(target) === -1 && typeof target.destroy === "function")
                target.destroy();
            if (backdrop)
                backdrop.destroy();
            cleanupLoadedObjects();
            restoreEnvironment(saved);
        }
    }

    // 1. SpaceView
    function test_01_spaceView_data() { return buildExtendedMatrix(); }
    function test_01_spaceView(data) {
        runScreenContract("space_view", data, (vp, copy) => {
            session.configureSpace(true);
            session.spaceFloorsFixture(true);
            return load("SpaceView", {
                scene: session.spaceScene,
                session: session,
                videoSinks: videoSinks,
                media: media,
                width: vp.width,
                height: vp.height
            }, testCase.Window.contentItem);
        });
    }

    // 2. SpaceEditor
    function test_02_spaceEditor_data() { return buildExtendedMatrix(); }
    function test_02_spaceEditor(data) {
        runScreenContract("space_editor", data, (vp, copy) => {
            session.configureSpace(true);
            session.spaceFloorsFixture(true);
            session.spaceScene.editor.editing = true;
            return load("SpaceEditor", {
                scene: session.spaceScene,
                session: session,
                videoSinks: videoSinks,
                media: media,
                width: vp.width,
                height: vp.height
            }, testCase.Window.contentItem);
        });
    }

    // 3. ActivityPicker
    function test_03_activityPicker_data() { return buildExtendedMatrix(); }
    function test_03_activityPicker(data) {
        runScreenContract("activity_picker", data, (vp, copy) => {
            connectedCall([]);
            session.activities.apps = [
                { appId: "dice", name: copy.appGames, category: "games", running: true, participantCount: 2, favorite: true },
                { appId: "music", name: copy.appMedia, category: "media", running: false, participantCount: 0, favorite: false },
                { appId: "board", name: copy.appOther, category: "other", running: false, participantCount: 0, favorite: false }
            ];
            const picker = load("ActivityPicker", {}, testCase.Window.contentItem);
            session.activities.open();
            tryCompare(picker, "opened", true);
            return picker;
        });
    }

    // 4. SoundboardPopup
    function test_04_soundboardPopup_data() { return buildExtendedMatrix(); }
    function test_04_soundboardPopup(data) {
        runScreenContract("soundboard_popup", data, (vp, copy) => {
            const board = session.soundboard;
            board.sounds = [
                { id: 1, name: copy.sound1, duration: 1.4 },
                { id: 2, name: copy.sound2, duration: 3.8 },
                { id: 3, name: copy.sound3, duration: 0.9 }
            ];
            board.canPlay = true;
            board.canManage = true;
            board.busy = false;
            board.error = "";
            const popup = load("SoundboardPopup", { soundboard: board }, testCase.Window.contentItem);
            popup.open();
            tryCompare(popup, "opened", true);
            return popup;
        });
    }

    // 5. ShareDialog
    function test_05_shareDialog_data() {
        const rows = buildExtendedMatrix();
        // Minimum desktop height regression (M8): grid, stream-limit hint, and footer must all fit cleanly.
        rows.push({
            tag: "1061x500_dark_ru_s150",
            viewport: { tag: "1061x500", width: 1061, height: 500, mobile: false },
            theme: "dark",
            lang: "ru",
            scale: 1.5
        });
        return rows;
    }
    function test_05_shareDialog(data) {
        runScreenContract("share_dialog", data, (vp, copy) => {
            media.videoTargets = [
                { type: 0, id: "screen-1", name: copy.serverName },
                { type: 1, id: "window-1", name: copy.voiceLounge },
                { type: 1, id: "window-2", name: copy.channelGeneral }
            ];
            const dialog = load("ShareDialog", {
                maxHeight: 1080,
                maxFps: 60
            }, testCase.Window.contentItem);
            dialog.open();
            tryCompare(dialog, "opened", true);
            return dialog;
        }, {
            afterAudit: dialog => {
                const qualityBox = child(dialog, "shareQuality");
                const fpsBox = child(dialog, "shareFps");
                for (const combo of [qualityBox, fpsBox]) {
                    let comboCtrl = null;
                    for (let i = 0; i < combo.children.length; ++i) {
                        if (uiTestHarness.inheritsType(combo.children[i], "QQuickComboBox")) {
                            comboCtrl = combo.children[i];
                            break;
                        }
                    }
                    verify(comboCtrl !== null, "Missing combo control in " + combo.objectName);
                    verify(comboCtrl.contentItem && comboCtrl.contentItem.truncated !== true,
                        combo.objectName + " truncated selected value: " + comboCtrl.displayText);
                }
                const grid = child(dialog, "shareTargetGrid");
                verify(grid.height >= grid.cellHeight - 2,
                    "ShareDialog target grid height " + grid.height + " too small for cellHeight " + grid.cellHeight);
                const firstTile = grid.itemAtIndex(0);
                verify(firstTile !== null, "Missing first share target delegate");
                const tileNodes = layoutCollectVisibleTree(firstTile, testCase.Window.contentItem);
                const gridRect = layoutItemRect(grid, testCase.Window.contentItem);
                let foundVisibleLabel = false;
                for (let i = 0; i < tileNodes.length; ++i) {
                    if (tileNodes[i].isText && tileNodes[i].item.text.trim().length > 0) {
                        const inter = layoutIntersectRects(tileNodes[i].rect, gridRect);
                        if (inter.width >= 12 && inter.height >= 10) {
                            foundVisibleLabel = true;
                            break;
                        }
                    }
                }
                verify(foundVisibleLabel, "ShareDialog first target label is clipped or hidden inside shareTargetGrid");
                const limitHint = child(dialog, "shareLimitHint");
                const hintRect = layoutItemRect(limitHint, testCase.Window.contentItem);
                const footerRect = layoutItemRect(dialog.footer, testCase.Window.contentItem);
                verify(limitHint.visible && hintRect && hintRect.height >= 10,
                    "ShareDialog limit hint must remain visible");
                verify(footerRect && hintRect.y + hintRect.height <= footerRect.y + 1,
                    "ShareDialog limit hint overlaps footer (hint bottom=" + (hintRect.y + hintRect.height)
                    + ", footer top=" + (footerRect ? footerRect.y : -1) + ")");
            }
        });
    }

    // 6. CameraDialog
    function test_06_cameraDialog_data() { return buildExtendedMatrix(); }
    function test_06_cameraDialog(data) {
        runScreenContract("camera_dialog", data, () => {
            const dialog = load("CameraDialog", {}, testCase.Window.contentItem);
            dialog.open();
            tryCompare(dialog, "opened", true);
            return dialog;
        });
    }

    // 7. StreamStatsOverlay (both normal and height-constrained incoming/outgoing)
    function test_07_streamStatsOverlay_data() { return buildExtendedMatrix(); }
    function test_07_streamStatsOverlay(data) {
        runScreenContract("stream_stats_overlay", data, (vp, copy) => {
            const activeCall = connectedCall([{ key: "p1", label: copy.peer1 }], ["p1"]);
            const constrained = vp.tag === "900x640" && data.scale >= 1.25;
            const overlay = load("StreamStatsOverlay", {
                call: activeCall,
                key: "p1",
                compact: vp.mobile,
                outgoing: vp.tag === "900x640" && data.scale >= 1.5,
                maximumWidth: vp.width,
                maximumHeight: constrained ? 260 : vp.height
            }, testCase.Window.contentItem);
            if (!overlay.outgoing) {
                child(overlay, "videoDecoder").value = "NVDEC H264 (hardware)";
                child(overlay, "videoCodec").value = "video/H264";
                child(overlay, "receivedVideoFrames").value = "60 / 60";
                child(overlay, "videoDelays").value = "32 ms / 54 ms";
                child(overlay, "receivedVideoResolution").value = "1920 x 1080";
                child(overlay, "decodedVideoResolution").value = "1920 x 1080";
            }
            return overlay;
        }, {
            afterAudit: (overlay, viewport, data) => {
                const scroll = child(overlay, "streamStatsScroll");
                compare(scroll.clip, true, "StreamStatsOverlay must clip vertically on all platforms");
                if (scroll.contentHeight > scroll.height + 1)
                    compare(scroll.interactive, true, "Constrained StreamStatsOverlay must enable vertical scrolling");
            }
        });
    }

    // 8. VoiceOverlay (standalone OverlayWindow)
    function test_08_voiceOverlay_data() { return buildWindowMatrix(); }
    function test_08_voiceOverlay(data) {
        runScreenContract("voice_overlay", data, (vp, copy) => {
            overlaySettings.enabled = true;
            overlaySettings.onlySpeaking = false;
            const activeCall = connectedCall([
                { key: "p1", label: copy.peer1, speaking: true },
                { key: "p2", label: copy.peer2, voice: App.VoiceMode.Muted }
            ]);
            const overlay = load("VoiceOverlay", {
                call: activeCall,
                shown: true
            });
            tryCompare(overlay, "visible", true);
            tryCompare(overlay, "participantCount", 3);
            return overlay;
        });
    }

    // 9. UpdateSettingsPage (audits both top logs section and scrolled update controls + notes)
    function test_09_updateSettingsPage_data() { return buildExtendedMatrix(); }
    function test_09_updateSettingsPage(data) {
        runScreenContract("update_settings_page", data, (vp, copy) => {
            updateManager.state = App.UpdateState.UpdateAvailable;
            updateManager.latestVersion = "0.2.0";
            updateManager.track = "stable";
            updateManager.releaseNotes = [
                { version: "0.2.0", channel: "stable", notes: "## Release 0.2.0\n\n- Improved layout stability across palettes and UI scales." },
                { version: "0.1.9", channel: "stable", notes: "- Bug fixes and contrast improvements." }
            ];
            logExporter.telemetryAvailable = true;
            return load("UpdateSettingsPage", {
                width: vp.width,
                height: vp.height,
                mobile: vp.mobile
            }, testCase.Window.contentItem);
        }, {
            afterAudit: (page, viewport, data) => {
                const flick = page.contentItem;
                if (flick && typeof flick.contentHeight === "number" && flick.contentHeight > flick.height) {
                    const trackBox = child(page, "updateTrackBox");
                    const trackY = trackBox.mapToItem(flick.contentItem, 0, 0).y;
                    flick.contentY = Math.max(0, Math.min(trackY - Theme.space16, flick.contentHeight - flick.height));
                    waitForRendering(testCase.Window.contentItem);
                    waitForPolish(page);
                    const scrolledAudit = auditLayoutContracts(page, viewport, {
                        allowlist: testCase.layoutAllowlist
                    });
                    if (!scrolledAudit.ok) {
                        const lines = scrolledAudit.violations.map(v => "  [" + v.kind + "] " + v.message);
                        fail("Scrolled UpdateSettingsPage layout violations (" + data.tag + "):\n" + lines.join("\n"));
                    }
                }
            }
        });
    }

    // 10. KeybindsSettingsPage (includes long multi-modifier custom shortcut wrapping at 390x640 150%)
    function test_10_keybindsSettingsPage_data() { return buildExtendedMatrix(); }
    function test_10_keybindsSettingsPage(data) {
        runScreenContract("keybinds_settings_page", data, vp => {
            if (vp.mobile && data.scale >= 1.5) {
                keybinds.record(0, Qt.Key_Backspace,
                    Qt.MetaModifier | Qt.ControlModifier | Qt.AltModifier | Qt.ShiftModifier, 0);
            }
            return load("KeybindsSettingsPage", {
                width: vp.width,
                height: vp.height,
                mobile: vp.mobile
            }, testCase.Window.contentItem);
        }, {
            afterAudit: page => {
                const recorders = [];
                function collectRecorders(node) {
                    if (!node)
                        return;
                    if (node.objectName === "keybindRecorder")
                        recorders.push(node);
                    const ch = node.children || [];
                    for (let i = 0; i < ch.length; ++i)
                        collectRecorders(ch[i]);
                    if (node.contentItem && ch.indexOf(node.contentItem) === -1)
                        collectRecorders(node.contentItem);
                }
                collectRecorders(page);
                verify(recorders.length > 0, "Expected at least one keybindRecorder");
                for (let i = 0; i < recorders.length; ++i) {
                    const rec = recorders[i];
                    const recRect = layoutItemRect(rec, testCase.Window.contentItem);
                    const flow = visualChild(rec, "keybindCapsFlow");
                    if (!flow || !flow.visible)
                        continue;
                    const flowRect = layoutItemRect(flow, testCase.Window.contentItem);
                    verify(flowRect.x >= recRect.x - 1 && flowRect.x + flowRect.width <= recRect.x + recRect.width + 1,
                        "Keybind caps flow overflows recorder horizontally (flow=" + flowRect.width
                        + ", recorder=" + recRect.width + ")");
                    verify(flowRect.y >= recRect.y - 1 && flowRect.y + flowRect.height <= recRect.y + recRect.height + 1,
                        "Keybind caps flow overflows recorder vertically (flow=" + flowRect.height
                        + ", recorder=" + recRect.height + ")");
                }
            }
        });
    }

    // 11. ProfileAppearanceSettingsPage
    function test_11_profileAppearanceSettingsPage_data() { return buildExtendedMatrix(); }
    function test_11_profileAppearanceSettingsPage(data) {
        runScreenContract("profile_appearance_settings_page", data, vp => {
            const host = profileAppearanceHostComponent.createObject(testCase.Window.contentItem, {
                width: vp.width,
                height: vp.height,
                mobile: vp.mobile,
                languageSettings: languageSettings,
                avatarTint: avatarTint,
                profile: profile,
                appearance: application.appearance
            });
            verify(host !== null, "Failed to instantiate ProfileAppearanceSettingsPage host");
            loadedObjects.push(host);
            return host;
        });
    }

    // 12. ServerMemberDialog
    function test_12_serverMemberDialog_data() { return buildExtendedMatrix(); }
    function test_12_serverMemberDialog(data) {
        runScreenContract("server_member_dialog", data, (vp, copy) => {
            directory.memberProfiles = {
                "2": {
                    id: 2,
                    displayName: copy.peer1,
                    username: "kpetrov",
                    status: "online",
                    inVoice: true,
                    channelId: 10,
                    channelName: copy.voiceLounge,
                    roles: [
                        { id: 101, name: copy.roleMod, color: "#23a559" }
                    ],
                    assignableRoles: [
                        { id: 100, name: copy.roleAdmin, color: "#5865f2", assigned: false, canAssign: true },
                        { id: 101, name: copy.roleMod, color: "#23a559", assigned: true, canAssign: true }
                    ],
                    canKick: true,
                    rolesSupported: true
                }
            };
            const dialog = load("ServerMemberDialog", {}, testCase.Window.contentItem);
            dialog.openFor(2);
            tryCompare(dialog, "opened", true);
            return dialog;
        });
    }

    // 13. ChannelSettingsDialog
    function test_13_channelSettingsDialog_data() { return buildExtendedMatrix(); }
    function test_13_channelSettingsDialog(data) {
        runScreenContract("channel_settings_dialog", data, (vp, copy) => {
            const dialog = load("ChannelSettingsDialog", {
                directory: directory,
                mobile: vp.mobile
            }, testCase.Window.contentItem);
            dialog.openFor(10, copy.voiceLounge);
            tryCompare(dialog, "opened", true);
            return dialog;
        });
    }

    // 14. EmojiPicker
    function test_14_emojiPicker_data() { return buildExtendedMatrix(); }
    function test_14_emojiPicker(data) {
        runScreenContract("emoji_picker", data, vp => {
            const picker = load("EmojiPicker", {
                messages: session.messages,
                emoji: session.messages.emoji,
                mobile: vp.mobile,
                gifs: true,
                clickPoint: Qt.point(Math.round(vp.width / 2), Math.round(vp.height / 2))
            }, testCase.Window.contentItem);
            // A delegate incubating outside the viewport still sits at (0, 0) during the tree audit.
            child(picker, "emojiGrid").cacheBuffer = 0;
            picker.open();
            tryCompare(picker, "opened", true);
            return picker;
        }, {
            afterRender: picker => {
                const grid = child(picker, "emojiGrid");
                tryVerify(() => grid.count > 0);
                grid.forceLayout();
                waitForPolish(grid);
                verify(grid.itemAtIndex(0) !== null, "Missing first emoji delegate");
            }
        });
    }

    // 15. Lightbox
    function test_15_lightbox_data() { return buildExtendedMatrix(); }
    function test_15_lightbox(data) {
        runScreenContract("lightbox", data, (vp, copy) => {
            const preview = avatar("#5865f2");
            const lightbox = load("Lightbox", {
                attachment: {
                    id: 41,
                    kind: "image",
                    name: copy.attachName,
                    sizeText: "420 KB",
                    width: 1280,
                    height: 720,
                    preview: preview,
                    source: preview
                },
                canPrev: true,
                canNext: true
            }, testCase.Window.contentItem);
            lightbox.open();
            tryCompare(lightbox, "opened", true);
            return lightbox;
        });
    }

    // 16. BroadcastPictureInPicture (standalone StreamWindow)
    function test_16_broadcastPictureInPicture_data() { return buildWindowMatrix(); }
    function test_16_broadcastPictureInPicture(data) {
        runScreenContract("broadcast_picture_in_picture", data, (vp, copy) => {
            const activeCall = connectedCall([{ key: "p1", label: copy.peer1 }], ["p1"]);
            activeCall.pictureInPictureKey = "p1";
            const pip = load("BroadcastPictureInPicture", { call: activeCall });
            tryCompare(pip, "visible", true);
            return pip;
        }, {
            afterRender: (pip, content) => {
                mouseMove(content, Math.round(pip.width / 2), Math.round(pip.height / 2));
                tryCompare(pip, "controlsShown", true);
            }
        });
    }

    // 17. Non-reducedMotion frame-1 opening-animation visibility and non-blank content contract.
    // Verifies that dialogs and popups with reducedMotion: false present populated,
    // non-collapsed content BEFORE onOpened fires, render content pixels inside the
    // dialog's own content hooks on the first visible transition frame, and settle cleanly.
    function layoutEffectivelyVisibleUpTo(item, stopAncestor) {
        let cur = item;
        while (cur) {
            if (cur.visible === false)
                return false;
            if (cur === stopAncestor)
                return true;
            cur = cur.parent;
        }
        return true;
    }

    function layoutRelativeOpacityUpTo(item, stopAncestor) {
        let cur = item;
        let op = 1;
        while (cur && cur !== stopAncestor) {
            if (typeof cur.opacity === "number")
                op *= cur.opacity;
            cur = cur.parent;
        }
        return op;
    }

    function inspectPopupFrame1(name, popup, expectedChildNames, populatedViewNames) {
        if (!popup)
            return { ok: false, reason: name + ": failed to create popup" };
        if (!popup.visible)
            return { ok: false, reason: name + ": popup not visible immediately on frame 1" };

        const visualRoot = layoutVisualRoot(popup);
        if (!visualRoot)
            return { ok: false, reason: name + ": missing visual root on frame 1" };
        waitForPolish(visualRoot);

        // Must inspect content BEFORE the opening transition finishes (onOpened).
        if (Theme.animNormal > 0 && popup.opened)
            return { ok: false, reason: name + ": popup already reached opened=true before frame-1 check" };
        if (visualRoot.width < 100 || visualRoot.height < 80) {
            return {
                ok: false,
                reason: name + ": collapsed frame-1 geometry (" + visualRoot.width + "x" + visualRoot.height + ")"
            };
        }
        if (!popup.contentItem || !layoutEffectivelyVisibleUpTo(popup.contentItem, visualRoot))
            return { ok: false, reason: name + ": contentItem hidden on frame 1" };
        if (layoutRelativeOpacityUpTo(popup.contentItem, visualRoot) < 0.99) {
            return {
                ok: false,
                reason: name + ": contentItem opacity deferred on frame 1 ("
                    + layoutRelativeOpacityUpTo(popup.contentItem, visualRoot) + ")"
            };
        }

        const rootRect = layoutItemRect(visualRoot, testCase.Window.contentItem);
        const hooks = [];
        for (let i = 0; i < expectedChildNames.length; ++i) {
            const hook = findChild(popup, expectedChildNames[i]) || visualChild(popup, expectedChildNames[i]);
            if (!hook)
                return { ok: false, reason: name + ": missing hook " + expectedChildNames[i] + " on frame 1" };
            if (!layoutEffectivelyVisibleUpTo(hook, visualRoot))
                return { ok: false, reason: name + ": " + expectedChildNames[i] + " hidden on frame 1" };
            const relOp = layoutRelativeOpacityUpTo(hook, visualRoot);
            if (relOp < 0.99)
                return { ok: false, reason: name + ": " + expectedChildNames[i] + " faded out on frame 1 (opacity=" + relOp + ")" };
            const hRect = layoutItemRect(hook, testCase.Window.contentItem);
            const clipped = (hRect && rootRect) ? layoutIntersectRects(hRect, rootRect) : null;
            if (!clipped || clipped.width < 2 || clipped.height < 2) {
                return {
                    ok: false,
                    reason: name + ": " + expectedChildNames[i] + " collapsed/clipped on frame 1 ("
                        + (hRect ? (hRect.width + "x" + hRect.height) : "null") + ")"
                };
            }
            // For QQuickControl/QQuickAbstractButton hooks (e.g. buttons/combos), inspect the foreground
            // contentItem directly so a visible rounded button background cannot mask a hidden label/icon.
            let sampleItem = hook;
            let sampleLabel = expectedChildNames[i];
            const isButtonOrControl = uiTestHarness.inheritsType(hook, "QQuickAbstractButton")
                || uiTestHarness.inheritsType(hook, "QQuickComboBox");
            if (isButtonOrControl) {
                const content = hook.contentItem;
                if (!content)
                    return { ok: false, reason: name + ": " + expectedChildNames[i] + " missing contentItem on frame 1" };
                if (!layoutEffectivelyVisibleUpTo(content, visualRoot))
                    return { ok: false, reason: name + ": " + expectedChildNames[i] + ".contentItem hidden on frame 1" };
                const contentOp = layoutRelativeOpacityUpTo(content, visualRoot);
                if (contentOp < 0.99) {
                    return {
                        ok: false,
                        reason: name + ": " + expectedChildNames[i] + ".contentItem faded out on frame 1 (opacity="
                            + contentOp + ")"
                    };
                }
                const cRect = layoutItemRect(content, testCase.Window.contentItem);
                const cClipped = (cRect && rootRect) ? layoutIntersectRects(cRect, rootRect) : null;
                if (!cClipped || cClipped.width < 2 || cClipped.height < 2) {
                    return {
                        ok: false,
                        reason: name + ": " + expectedChildNames[i] + ".contentItem collapsed/clipped on frame 1"
                    };
                }
                sampleItem = content;
                sampleLabel = expectedChildNames[i] + ".contentItem";
            }
            hooks.push({ name: sampleLabel, item: sampleItem, inset: !isButtonOrControl });
        }

        for (let i = 0; i < (populatedViewNames ?? []).length; ++i) {
            const viewName = populatedViewNames[i];
            const view = findChild(popup, viewName) || visualChild(popup, viewName);
            if (!view || !(view.count > 0))
                return { ok: false, reason: name + ": view " + viewName + " has 0 items on frame 1" };
            const firstDelegate = typeof view.itemAtIndex === "function" ? view.itemAtIndex(0) : null;
            if (!firstDelegate || !layoutEffectivelyVisibleUpTo(firstDelegate, visualRoot)
                    || layoutRelativeOpacityUpTo(firstDelegate, visualRoot) < 0.99
                    || firstDelegate.width < 2 || firstDelegate.height < 2) {
                return { ok: false, reason: name + ": view " + viewName + " delegate 0 missing/hidden on frame 1" };
            }
            hooks.push({ name: viewName + "[0]", item: firstDelegate, inset: true });
        }

        // Observe the first rendered frame with nonzero transition opacity (before opening completes
        // whenever animation is active) and verify EACH essential hook independently paints meaningful
        // pixels differing from both the backdrop and the dialog surface.
        let sawVisibleFrame = false;
        let sampledMidTransition = false;
        for (let step = 0; step < 20; ++step) {
            waitForRendering(testCase.Window.contentItem);
            if (visualRoot.opacity >= 0.25) {
                sawVisibleFrame = true;
                sampledMidTransition = !popup.opened;
                break;
            }
            wait(8);
        }
        if (!sawVisibleFrame)
            return { ok: false, reason: name + ": visual root stayed below 0.25 opacity on opening frames" };
        if (Theme.animNormal > 0 && !sampledMidTransition)
            return { ok: false, reason: name + ": opening animation already completed before mid-transition frame sample" };

        const frameImg = grabImage(testCase.Window.contentItem);
        // Sample internal pixel contrast within each hook's foreground region on this exact rendered frame
        // so modal scrim, transition alpha blending, or rounded button corners cannot disguise a blank region.
        const currentRootRect = layoutItemRect(visualRoot, testCase.Window.contentItem);
        for (let h = 0; h < hooks.length; ++h) {
            const rawRect = layoutItemRect(hooks[h].item, testCase.Window.contentItem);
            const r = (rawRect && currentRootRect) ? layoutIntersectRects(rawRect, currentRootRect) : rawRect;
            if (!r)
                return { ok: false, reason: name + ": could not map rect for hook " + hooks[h].name };
            const isTextItem = uiTestHarness.inheritsType(hooks[h].item, "QQuickText");
            const insetX = (hooks[h].inset && !isTextItem) ? Math.min(4, Math.floor(r.width / 8)) : 0;
            const insetY = (hooks[h].inset && !isTextItem) ? Math.min(4, Math.floor(r.height / 8)) : 0;
            const left = Math.max(0, Math.floor(r.x + insetX));
            const top = Math.max(0, Math.floor(r.y + insetY));
            const right = Math.min(frameImg.width - 1, Math.ceil(r.x + r.width - insetX) - 1);
            const bottom = Math.min(frameImg.height - 1, Math.ceil(r.y + r.height - insetY) - 1);
            if (right <= left || bottom <= top)
                return { ok: false, reason: name + ": hook " + hooks[h].name + " has empty screen bounds" };
            const refPixel = frameImg.pixel(left, top);
            let distinctInternalPixels = 0;
            const stepX = Math.max(1, Math.floor((right - left) / 48));
            const stepY = Math.max(1, Math.floor((bottom - top) / 48));
            for (let py = top; py <= bottom; py += stepY) {
                for (let px = left; px <= right; px += stepX) {
                    const c = frameImg.pixel(px, py);
                    const delta = Math.abs(c.r - refPixel.r) + Math.abs(c.g - refPixel.g) + Math.abs(c.b - refPixel.b);
                    if (delta > 0.02)
                        ++distinctInternalPixels;
                }
            }
            if (distinctInternalPixels < 3) {
                return {
                    ok: false,
                    reason: name + ": hook " + hooks[h].name + " painted uniform/blank pixels on frame 1 (distinct="
                        + distinctInternalPixels + ", midTransition=" + sampledMidTransition + ")"
                };
            }
        }

        return { ok: true, reason: "", sampledMidTransition: sampledMidTransition };
    }

    function verifyPopupFrame1NonReducedMotion(name, createAndOpenFn, expectedChildNames, populatedViewNames) {
        const saved = snapshotEnvironment();
        let popup = null;
        let backdrop = null;
        const vp = testCase.viewports[0]; // 1280x800
        try {
            applyEnvironment(vp, "dark", "en", 1.0, false);
            compare(Theme.reducedMotion, false, name + ": reducedMotion must be false");
            verify(Theme.animNormal > 0, name + ": Theme.animNormal must be positive");
            const copy = longCopy("en");
            populateBaseSession(copy);

            backdrop = backdropComponent.createObject(testCase.Window.contentItem);
            waitForRendering(testCase.Window.contentItem);

            popup = createAndOpenFn(vp, copy);
            const frame1 = inspectPopupFrame1(name, popup, expectedChildNames, populatedViewNames);
            verify(frame1.ok, frame1.reason);
            verify(frame1.sampledMidTransition, name + ": expected mid-transition frame sample before opened=true");

            // Transition must complete cleanly without stalling at zero opacity or shrunken scale.
            const visualRoot = layoutVisualRoot(popup);
            tryCompare(popup, "opened", true, 2000, name + ": opening animation did not reach opened=true");
            tryVerify(() => visualRoot.opacity >= 0.99, 2000,
                name + ": visual root stuck at low opacity (" + visualRoot.opacity + ")");
            tryVerify(() => Math.abs(visualRoot.scale - 1.0) <= 0.01, 2000,
                name + ": visual root scale did not settle to 1 (" + visualRoot.scale + ")");

            waitForRendering(testCase.Window.contentItem);

            const audit = auditLayoutContracts(popup, testCase.Window.contentItem, {
                allowlist: testCase.layoutAllowlist
            });
            if (!audit.ok) {
                const lines = audit.violations.map(v => "  [" + v.kind + "] " + v.message);
                fail("Non-reducedMotion layout violations on " + name + ":\n" + lines.join("\n"));
            }
        } finally {
            if (popup && typeof popup.close === "function")
                popup.close();
            if (popup && loadedObjects.indexOf(popup) === -1 && typeof popup.destroy === "function")
                popup.destroy();
            if (backdrop)
                backdrop.destroy();
            cleanupLoadedObjects();
            restoreEnvironment(saved);
        }
    }

    function test_17_openingAnimationFrame1Visibility_data() {
        return [
            { tag: "CreateServerDialog" },
            { tag: "ShareDialog" },
            { tag: "CameraDialog" },
            { tag: "ActivityPicker" },
            { tag: "SoundboardPopup" },
            { tag: "ServerMemberDialog" },
            { tag: "ChannelSettingsDialog" },
            { tag: "EmojiPicker" },
            { tag: "Lightbox" },
            { tag: "SettingsDialog" }
        ];
    }

    function test_17_openingAnimationFrame1Visibility(data) {
        if (data.tag === "CreateServerDialog") {
            verifyPopupFrame1NonReducedMotion(data.tag, () => {
                const d = load("CreateServerDialog", { directory: directory }, testCase.Window.contentItem);
                d.open();
                return d;
            }, ["serverNameField", "createServerButton"]);
        } else if (data.tag === "ShareDialog") {
            verifyPopupFrame1NonReducedMotion(data.tag, (vp, copy) => {
                media.videoTargets = [
                    { type: 0, id: "s1", name: copy.serverName },
                    { type: 1, id: "w1", name: copy.voiceLounge },
                    { type: 1, id: "w2", name: copy.channelGeneral }
                ];
                const d = load("ShareDialog", {}, testCase.Window.contentItem);
                d.open();
                return d;
            }, ["shareTargetGrid", "shareGoLiveButton"], ["shareTargetGrid"]);
        } else if (data.tag === "CameraDialog") {
            verifyPopupFrame1NonReducedMotion(data.tag, () => {
                const d = load("CameraDialog", {}, testCase.Window.contentItem);
                d.open();
                return d;
            }, ["cameraDeviceBox", "cameraOnButton"]);
        } else if (data.tag === "ActivityPicker") {
            verifyPopupFrame1NonReducedMotion(data.tag, (vp, copy) => {
                connectedCall([]);
                session.activities.apps = [
                    { appId: "dice", name: copy.appGames, category: "games", running: false, participantCount: 0 }
                ];
                const d = load("ActivityPicker", {}, testCase.Window.contentItem);
                session.activities.open();
                return d;
            }, ["activityTab-all", "activityAppName", "joinActivityButton"]);
        } else if (data.tag === "SoundboardPopup") {
            verifyPopupFrame1NonReducedMotion(data.tag, (vp, copy) => {
                session.soundboard.sounds = [{ id: 1, name: copy.sound1, duration: 1.0 }];
                session.soundboard.canPlay = true;
                session.soundboard.busy = false;
                const p = load("SoundboardPopup", { soundboard: session.soundboard }, testCase.Window.contentItem);
                p.open();
                return p;
            }, ["soundboardSearch", "soundboardPlay_1"]);
        } else if (data.tag === "ServerMemberDialog") {
            verifyPopupFrame1NonReducedMotion(data.tag, (vp, copy) => {
                directory.memberProfiles = {
                    "2": { id: 2, displayName: copy.peer1, username: "kpetrov", status: "online", roles: [], rolesSupported: true }
                };
                const p = load("ServerMemberDialog", {}, testCase.Window.contentItem);
                p.openFor(2);
                return p;
            }, ["memberProfileScroll"]);
        } else if (data.tag === "ChannelSettingsDialog") {
            verifyPopupFrame1NonReducedMotion(data.tag, (vp, copy) => {
                const d = load("ChannelSettingsDialog", { directory: directory }, testCase.Window.contentItem);
                d.openFor(10, copy.voiceLounge);
                return d;
            }, ["channelSettingsNameField", "saveChannelButton"]);
        } else if (data.tag === "EmojiPicker") {
            verifyPopupFrame1NonReducedMotion(data.tag, vp => {
                const p = load("EmojiPicker", {
                    messages: session.messages,
                    emoji: session.messages.emoji,
                    gifs: true,
                    clickPoint: Qt.point(Math.round(vp.width / 2), Math.round(vp.height / 2))
                }, testCase.Window.contentItem);
                p.open();
                return p;
            }, ["emojiSearch", "emojiGrid"], ["emojiGrid"]);
        } else if (data.tag === "Lightbox") {
            const preview = avatar("#5865f2");
            verifyPopupFrame1NonReducedMotion(data.tag, (vp, copy) => {
                const p = load("Lightbox", {
                    attachment: {
                        id: 41, kind: "image", name: copy.attachName, sizeText: "420 KB",
                        width: 1280, height: 720, preview: preview, source: preview
                    }
                }, testCase.Window.contentItem);
                p.open();
                return p;
            }, ["lightboxCloseButton", "lightboxName"]);
        } else if (data.tag === "SettingsDialog") {
            verifyPopupFrame1NonReducedMotion(data.tag, () => {
                const d = load("SettingsDialog", { profile: profile, currentPage: 1 }, testCase.Window.contentItem);
                d.open();
                return d;
            }, ["settingsNavigationScroll", "settingsCloseButton"]);
        }
    }

    // 18. Negative control: frame-1 inspector MUST reject dialogs that defer content until onOpened
    // (hidden hook, zero-opacity hook, visible blank container, OR deferred button contentItem).
    Component {
        id: deferredContentDialogComponent
        DiscordDialog {
            id: deferredDialog
            property string deferMode: "visible" // "visible" | "opacity" | "blankContainer" | "buttonContent" | "buttonBlankText"
            title: "Deferred negative control"
            preferredWidth: 360
            acceptText: "Start"
            acceptObjectName: "deferredStartButton"
            contentItem: Item {
                implicitWidth: 300
                implicitHeight: 120
                Item {
                    objectName: "deferredBody"
                    anchors.fill: parent
                    visible: deferredDialog.deferMode === "visible" ? deferredDialog.opened : true
                    opacity: deferredDialog.deferMode === "opacity" ? (deferredDialog.opened ? 1 : 0) : 1
                    Rectangle {
                        anchors.fill: parent
                        color: Theme.brand
                        visible: deferredDialog.deferMode === "blankContainer" ? false : true
                        Text {
                            anchors.centerIn: parent
                            text: "Ready"
                            textFormat: Text.PlainText
                            color: Theme.textOnAccent
                            font.pixelSize: Theme.fontMd
                        }
                    }
                }
            }
        }
    }

    function test_18_frame1AuditRejectsDeferredContent() {
        const saved = snapshotEnvironment();
        const vp = testCase.viewports[0];
        let dialog = null;
        try {
            applyEnvironment(vp, "dark", "en", 1.0, false);
            for (const mode of ["visible", "opacity", "blankContainer", "buttonContent", "buttonBlankText"]) {
                dialog = deferredContentDialogComponent.createObject(testCase.Window.contentItem, {
                    deferMode: mode
                });
                verify(dialog !== null);
                const btn = findChild(dialog, "deferredStartButton") || visualChild(dialog, "deferredStartButton");
                verify(btn !== null && btn.contentItem !== null);
                if (mode === "buttonContent")
                    btn.contentItem.visible = Qt.binding(() => dialog.opened);
                else if (mode === "buttonBlankText")
                    btn.text = Qt.binding(() => dialog.opened ? "Start" : "     ");
                dialog.open();
                const res = inspectPopupFrame1("DeferredNegativeControl", dialog, ["deferredBody", "deferredStartButton"]);
                verify(!res.ok, "Frame-1 audit must reject deferred content (mode=" + mode + ")");
                dialog.close();
                dialog.destroy();
                dialog = null;
            }
        } finally {
            if (dialog) {
                dialog.close();
                dialog.destroy();
            }
            restoreEnvironment(saved);
        }
    }

    // 19. Negative control: contrast audit must sort overlapping siblings in true z-order.
    Component {
        id: zOrderContrastFixtureComponent
        Item {
            width: 300
            height: 120
            // Higher-z white surface declared FIRST, lower-z dark surface declared SECOND.
            // Text at z=2 actually renders #fbfbfb on #fbfbfb (1:1 contrast).
            Rectangle {
                anchors.fill: parent
                z: 1
                color: Theme.textStrong
            }
            Rectangle {
                anchors.fill: parent
                z: 0
                color: Theme.bgPrimary
            }
            Text {
                objectName: "invisibleOnHigherZ"
                anchors.centerIn: parent
                z: 2
                text: "Hidden label"
                textFormat: Text.PlainText
                color: Theme.textStrong
                font.pixelSize: Theme.fontMd
            }
        }
    }

    function test_19_contrastAuditRespectsSiblingStackingOrder() {
        const saved = snapshotEnvironment();
        const vp = testCase.viewports[0];
        let fixture = null;
        try {
            applyEnvironment(vp, "dark", "en", 1.0, true);
            fixture = zOrderContrastFixtureComponent.createObject(testCase.Window.contentItem);
            verify(fixture !== null);
            waitForRendering(testCase.Window.contentItem);
            const violations = checkTextContrast(fixture, testCase.Window.contentItem);
            verify(violations.length > 0,
                "checkTextContrast must catch 1:1 contrast when a higher-z sibling precedes a lower-z sibling");
        } finally {
            if (fixture)
                fixture.destroy();
            restoreEnvironment(saved);
        }
    }

    // 20. Negative control: collapsed zero-width Text inside a clipped Flickable/ScrollView
    // MUST still be detected by checkTextClipping.
    Component {
        id: collapsedScrollTextFixtureComponent
        Flickable {
            width: 300
            height: 120
            contentWidth: width
            contentHeight: height
            clip: true
            Text {
                objectName: "zeroWidthLabelInScroll"
                x: 16
                y: 16
                width: 0
                height: 20
                text: "Toggle mute"
                textFormat: Text.PlainText
                color: Theme.textNormal
                elide: Text.ElideRight
            }
        }
    }

    function test_20_collapsedTextInsideScrollViewIsDetected() {
        const saved = snapshotEnvironment();
        const vp = testCase.viewports[0];
        let fixture = null;
        try {
            applyEnvironment(vp, "dark", "en", 1.0, true);
            fixture = collapsedScrollTextFixtureComponent.createObject(testCase.Window.contentItem);
            verify(fixture !== null);
            waitForRendering(testCase.Window.contentItem);
            const violations = checkTextClipping(fixture, testCase.Window.contentItem);
            verify(violations.some(v => v.kind === "text_collapsed"),
                "checkTextClipping must detect 0-width collapsed text inside clipped/scrollable containers");
        } finally {
            if (fixture)
                fixture.destroy();
            restoreEnvironment(saved);
        }
    }
}
