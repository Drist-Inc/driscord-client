import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "LayoutContracts"

    readonly property var viewports: [
        { tag: "1280x800", width: 1280, height: 800, mobile: false },
        { tag: "900x640",  width: 900,  height: 640, mobile: false },
        { tag: "390x640",  width: 390,  height: 640, mobile: true }
    ]

    // Audited allowlist for known defects that require larger redesign.
    // Keep empty unless a defect is explicitly documented with file:line and TODO.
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

    function applyEnvironment(viewport, themeName, lang, uiScale) {
        const window = testCase.Window.window;
        window.width = viewport.width;
        window.height = viewport.height;
        testCase.width = viewport.width;
        testCase.height = viewport.height;

        Theme.uiScale = (typeof uiScale === "number" && uiScale > 0) ? uiScale : 1;
        Theme.appearance = { reducedMotion: true };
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
                serverDesc: "Основной рабочий сервер для обсуждения архитектуры, релизов и тестирования.",
                channelGeneral: "общий-чат-команды",
                channelDesign: "дизайн-система-и-макеты",
                voiceLounge: "Ежедневная синхронизация разработки",
                voiceStandup: "Комната парного программирования",
                peer1: "Константин Владимирович Петров",
                peer2: "Екатерина Александровна Морозова",
                peer3: "Дмитрий Сергеевич Волков",
                savedTitle: "Избранное",
                dmPreview: "Подготовил подробный отчёт по итогам нагрузочного тестирования интерфейса.",
                msg1: "Всем привет! Проверьте, пожалуйста, обновлённую вёрстку диалогов настроек на компактных экранах и с длинными русскими подписями.",
                msg2: "Отлично, уже смотрю макеты и сверяю отступы в тёмной и светлой темах.",
                msgPending: "Отправляю финальный архив со скриншотами и журналом проверок...",
                replyText: "Проверьте, пожалуйста, обновлённую вёрстку диалогов настроек.",
                attachName: "отчёт-проверки-вёрстки-интерфейса-2026.pdf",
                bannerText: "Не удалось установить защищённое соединение с сервером. Проверьте подключение к сети и повторите попытку.",
                loginError: "Неверное имя пользователя или пароль. Проверьте раскладку клавиатуры и попробуйте снова.",
                roleAdmin: "Администратор сообщества",
                roleMod: "Модератор голосовых каналов",
                inviteAuthor: "Александра Соколова",
                inviteTarget: "общий-чат-команды"
            };
        }
        return {
            displayName: "Alexandra Sokolova",
            username: "alexandra_sokolova",
            email: "alexandra.sokolova@example.org",
            serverName: "Distributed Systems Engineering",
            serverDesc: "Primary workspace for architecture reviews, releases, and UI contract testing.",
            channelGeneral: "general-engineering",
            channelDesign: "design-system-review",
            voiceLounge: "Daily Architecture Sync",
            voiceStandup: "Pair Programming Room",
            peer1: "Konstantin Petrov",
            peer2: "Ekaterina Morozova",
            peer3: "Dmitry Volkov",
            savedTitle: "Saved Messages",
            dmPreview: "Prepared the deterministic layout report for desktop and mobile viewports.",
            msg1: "Hello team! Please review the updated settings dialog layout across wide, compact, and mobile viewports.",
            msg2: "Looks great, verifying spacing and contrast in both dark and light themes now.",
            msgPending: "Uploading the verification bundle with layout diagnostics...",
            replyText: "Please review the updated settings dialog layout across viewports.",
            attachName: "ui-layout-contract-verification-2026.pdf",
            bannerText: "Unable to connect to the server. Check your network connection and try again.",
            loginError: "Incorrect username or password. Verify your credentials and try again.",
            roleAdmin: "Workspace Administrator",
            roleMod: "Voice Channel Moderator",
            inviteAuthor: "Alexandra Sokolova",
            inviteTarget: "general-engineering"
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
        directory.selectedServerDescription = copy.serverDesc;
        directory.selectedServerUsername = "driscord_eng";
        directory.selectedServerTag = "ENG";
        directory.selectedServerTagIcon = "shield";
        directory.selectedServerTagColor = "#5865f2";
        directory.canEditSelectedServer = true;
        directory.canManageSelectedServer = true;
        directory.canViewSelectedInvites = true;
        directory.canCreateSelectedInvite = true;
        directory.canInviteSelectedUsers = true;
        directory.canConnectChannels = true;
        directory.voiceChannels = [
            { id: 10, name: copy.voiceLounge },
            { id: 11, name: copy.voiceStandup }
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

        session.messages.fillConversations([
            { id: 42, displayName: copy.savedTitle, savedMessages: true, lastMessageId: 50, preview: copy.dmPreview },
            { id: 2, displayName: copy.peer1, status: "online", lastMessageId: 40, preview: copy.dmPreview },
            { id: -9, groupId: 9, displayName: copy.serverName, lastMessageId: 35, preview: copy.msg2 }
        ]);
        session.messages.fillTextChannels([
            { id: 7, name: copy.channelGeneral, author: copy.peer1, preview: copy.msg1, unread: true },
            { id: 8, name: copy.channelDesign, author: copy.peer2, preview: copy.msg2 }
        ]);
        session.messages.serverPreviews = {
            "1": { lastMessageId: 60, preview: copy.msg1, author: copy.peer1 }
        };
    }

    function recordAuditResult(screenName, viewport, themeName, lang, uiScale, audit, screenshotName) {
        const dir = uiTestHarness.uiCaptureDirectory();
        if (!dir)
            return;
        const entry = {
            screen: screenName,
            viewport: viewport.tag,
            width: viewport.width,
            height: viewport.height,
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
        const wrote = uiTestHarness.writeUiCaptureFile("layout-results.jsonl", JSON.stringify(entry) + "\n", append);
        verify(wrote, "Failed to write layout audit manifest entry for " + screenName);
        testCase.captureHeaderWritten = true;
    }

    function buildCaseMatrix(screenName, allowedViewports) {
        const rows = [];
        const vps = allowedViewports ?? testCase.viewports;
        for (let i = 0; i < vps.length; ++i) {
            const vp = vps[i];
            rows.push({ tag: vp.tag + "_dark_ru_s100", viewport: vp, theme: "dark", lang: "ru", scale: 1.0 });
            rows.push({ tag: vp.tag + "_light_en_s100", viewport: vp, theme: "light", lang: "en", scale: 1.0 });
            if (vp.tag === "1280x800") {
                rows.push({ tag: vp.tag + "_dark_en_s100", viewport: vp, theme: "dark", lang: "en", scale: 1.0 });
                rows.push({ tag: vp.tag + "_amoled_ru_s100", viewport: vp, theme: "amoled", lang: "ru", scale: 1.0 });
                rows.push({ tag: vp.tag + "_contrast_en_s100", viewport: vp, theme: "contrast", lang: "en", scale: 1.0 });
                rows.push({ tag: vp.tag + "_dark_ru_s125", viewport: vp, theme: "dark", lang: "ru", scale: 1.25 });
                rows.push({ tag: vp.tag + "_light_en_s150", viewport: vp, theme: "light", lang: "en", scale: 1.5 });
            }
            if (vp.tag === "900x640") {
                rows.push({ tag: vp.tag + "_amoled_en_s125", viewport: vp, theme: "amoled", lang: "en", scale: 1.25 });
                rows.push({ tag: vp.tag + "_contrast_ru_s150", viewport: vp, theme: "contrast", lang: "ru", scale: 1.5 });
            }
            if (vp.tag === "390x640") {
                rows.push({ tag: vp.tag + "_light_ru_s100", viewport: vp, theme: "light", lang: "ru", scale: 1.0 });
                rows.push({ tag: vp.tag + "_amoled_ru_s125", viewport: vp, theme: "amoled", lang: "ru", scale: 1.25 });
                rows.push({ tag: vp.tag + "_contrast_en_s150", viewport: vp, theme: "contrast", lang: "en", scale: 1.5 });
            }
        }
        return rows;
    }

    function runScreenContract(screenName, data, setupFn) {
        const saved = snapshotEnvironment();
        let target = null;
        let captureRoot = testCase.Window.contentItem;
        let backdrop = null;
        const scale = (typeof data.scale === "number" && data.scale > 0) ? data.scale : 1.0;
        try {
            applyEnvironment(data.viewport, data.theme, data.lang, scale);
            const copy = longCopy(data.lang);
            populateBaseSession(copy);

            // Solid Theme.bgPrimary backdrop behind dialogs and standalone items
            // so captured PNGs accurately show the active palette.
            backdrop = backdropComponent.createObject(testCase.Window.contentItem);

            target = setupFn(data.viewport, copy, data.theme, data.lang);
            verify(target !== null, "Failed to instantiate screen " + screenName);

            waitForRendering(testCase.Window.contentItem);
            waitForPolish(layoutVisualRoot(target));
            waitForRendering(testCase.Window.contentItem);

            const screenshotName = captureUiScreenshot(
                captureRoot, screenName, data.viewport.tag, data.theme, data.lang, scale
            );

            const audit = auditLayoutContracts(target, testCase.Window.contentItem, {
                allowlist: testCase.layoutAllowlist
            });
            recordAuditResult(screenName, data.viewport, data.theme, data.lang, scale, audit, screenshotName);

            if (!audit.ok) {
                const lines = audit.violations.map(v => "  [" + v.kind + "] " + v.message);
                fail("Layout contract violations on " + screenName + " (" + data.tag + "):\n" + lines.join("\n"));
            }
        } finally {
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

    // 1. LoginScreen
    function test_01_loginScreen_data() { return buildCaseMatrix("login_screen"); }
    function test_01_loginScreen(data) {
        runScreenContract("login_screen", data, (vp, copy) => {
            authManager.errorMessage = copy.loginError;
            updateManager.state = App.UpdateState.UpdateAvailable;
            updateManager.latestVersion = "0.2.0";
            const screen = load("LoginScreen", {
                width: vp.width,
                height: vp.height
            }, testCase.Window.contentItem);
            child(screen, "usernameField").text = copy.username;
            child(screen, "passwordField").text = "correct-horse-battery";
            return screen;
        });
    }

    // 2. Banner (error/network)
    function test_02_bannerError_data() { return buildCaseMatrix("banner_error"); }
    function test_02_bannerError(data) {
        runScreenContract("banner_error", data, (vp, copy) => {
            const banner = load("Banner", {
                objectName: "networkErrorBanner",
                width: vp.width,
                color: Theme.red,
                text: copy.bannerText,
                closable: true
            }, testCase.Window.contentItem);
            banner.height = banner.implicitHeight;
            return banner;
        });
    }

    // 3. MainScreen (Home/DM)
    function test_03_mainHomeDm_data() { return buildCaseMatrix("main_home_dm"); }
    function test_03_mainHomeDm(data) {
        runScreenContract("main_home_dm", data, (vp, copy) => {
            session.content = App.Session.Content.Home;
            const screen = load("MainScreen", {
                session: session,
                width: vp.width,
                height: vp.height,
                mobile: vp.mobile
            }, testCase.Window.contentItem);
            session.content = App.Session.Content.TextChannel;
            return screen;
        });
    }

    // 4. MainScreen (Server + ChatView with messages/reply/pending/attachments)
    function test_04_mainServerChat_data() { return buildCaseMatrix("main_server_chat"); }
    function test_04_mainServerChat(data) {
        runScreenContract("main_server_chat", data, (vp, copy) => {
            const thumb = avatar("#5865f2");
            session.openServer(1);
            session.content = App.Session.Content.TextChannel;
            session.messages.place = App.Messages.Place.Channel;
            session.messages.channelId = 7;
            session.messages.title = copy.channelGeneral;
            session.messages.canAttach = true;
            session.messages.composing = App.Messages.Composing.Reply;
            session.messages.aimed = {
                id: 1,
                displayName: copy.peer1,
                excerpt: copy.replyText,
                text: copy.replyText
            };
            session.messages.fillMessages([
                {
                    id: 3,
                    authorId: 1,
                    displayName: copy.displayName,
                    html: copy.msgPending,
                    text: copy.msgPending,
                    time: "14:05",
                    clockTime: "14:05",
                    mine: true,
                    pending: true,
                    missedCall: false
                },
                {
                    id: 2,
                    authorId: 3,
                    displayName: copy.peer2,
                    html: copy.msg2,
                    text: copy.msg2,
                    time: "14:03",
                    clockTime: "14:03",
                    replyToId: 1,
                    replyAuthor: copy.peer1,
                    replyExcerpt: copy.replyText,
                    missedCall: false,
                    attachments: [
                        {
                            id: 101,
                            kind: "file",
                            name: copy.attachName,
                            sizeText: "2.4 MB",
                            bytes: 2516582,
                            width: 0,
                            height: 0,
                            preview: "",
                            source: "",
                            progress: -1,
                            title: "",
                            artist: ""
                        },
                        {
                            id: 102,
                            kind: "image",
                            name: "layout-preview.png",
                            sizeText: "420 KB",
                            bytes: 430080,
                            width: 640,
                            height: 360,
                            preview: thumb,
                            source: thumb,
                            progress: -1,
                            title: "",
                            artist: ""
                        }
                    ]
                },
                {
                    id: 1,
                    authorId: 2,
                    displayName: copy.peer1,
                    html: copy.msg1,
                    text: copy.msg1,
                    time: "14:02",
                    clockTime: "14:02",
                    missedCall: false
                }
            ]);
            const screen = load("MainScreen", {
                session: session,
                width: vp.width,
                height: vp.height,
                mobile: vp.mobile
            }, testCase.Window.contentItem);
            session.content = App.Session.Content.TextChannel;
            return screen;
        });
    }

    // 5. MainScreen (active VoiceCall with 1 tile)
    function test_05_mainVoiceCall1Tile_data() { return buildCaseMatrix("main_voice_call_1tile"); }
    function test_05_mainVoiceCall1Tile(data) {
        runScreenContract("main_voice_call_1tile", data, (vp, copy) => {
            directory.selectedChannelId = 10;
            const activeCall = connectedCall([]);
            activeCall.channelName = copy.voiceLounge;
            session.showCallChannel();
            session.content = App.Session.Content.VoiceChannel;
            const screen = load("MainScreen", {
                session: session,
                width: vp.width,
                height: vp.height,
                mobile: vp.mobile,
                membersOpen: false
            }, testCase.Window.contentItem);
            session.showCallChannel();
            session.content = App.Session.Content.VoiceChannel;
            return screen;
        });
    }

    // 6. MainScreen (active VoiceCall with 4 tiles + screen share)
    function test_06_mainVoiceCall4TilesScreen_data() { return buildCaseMatrix("main_voice_call_4tiles_screen"); }
    function test_06_mainVoiceCall4TilesScreen(data) {
        runScreenContract("main_voice_call_4tiles_screen", data, (vp, copy) => {
            directory.selectedChannelId = 10;
            const activeCall = connectedCall([
                { key: "p1", label: copy.peer1, speaking: true },
                { key: "p2", label: copy.peer2, voice: App.VoiceMode.Muted },
                { key: "p3", label: copy.peer3 }
            ], ["p1"]);
            activeCall.channelName = copy.voiceLounge;
            session.showCallChannel();
            session.content = App.Session.Content.VoiceChannel;
            const screen = load("MainScreen", {
                session: session,
                width: vp.width,
                height: vp.height,
                mobile: vp.mobile,
                membersOpen: false
            }, testCase.Window.contentItem);
            session.showCallChannel();
            session.content = App.Session.Content.VoiceChannel;
            return screen;
        });
    }

    function openSettingsOnPage(vp, pageIndex) {
        const dialog = load("SettingsDialog", {
            profile: profile,
            mobile: vp.mobile,
            currentPage: pageIndex
        }, testCase.Window.contentItem);
        dialog.open();
        tryCompare(dialog, "opened", true);
        dialog.currentPage = pageIndex;
        return dialog;
    }

    // 7. SettingsDialog (General)
    function test_07_settingsGeneral_data() { return buildCaseMatrix("settings_general"); }
    function test_07_settingsGeneral(data) {
        runScreenContract("settings_general", data, vp => openSettingsOnPage(vp, 1));
    }

    // 8. SettingsDialog (Audio)
    function test_08_settingsAudio_data() { return buildCaseMatrix("settings_audio"); }
    function test_08_settingsAudio(data) {
        runScreenContract("settings_audio", data, vp => openSettingsOnPage(vp, 2));
    }

    // 9. SettingsDialog (Video)
    function test_09_settingsVideo_data() { return buildCaseMatrix("settings_video"); }
    function test_09_settingsVideo(data) {
        runScreenContract("settings_video", data, vp => openSettingsOnPage(vp, 3));
    }

    // 10. SettingsDialog (Appearance)
    function test_10_settingsAppearance_data() { return buildCaseMatrix("settings_appearance"); }
    function test_10_settingsAppearance(data) {
        runScreenContract("settings_appearance", data, vp => openSettingsOnPage(vp, 7));
    }

    // 11. SettingsDialog (Account)
    function test_11_settingsAccount_data() { return buildCaseMatrix("settings_account"); }
    function test_11_settingsAccount(data) {
        runScreenContract("settings_account", data, vp => openSettingsOnPage(vp, 0));
    }

    // 12. ServerSettingsDialog (Overview)
    function test_12_serverSettingsOverview_data() { return buildCaseMatrix("server_settings_overview"); }
    function test_12_serverSettingsOverview(data) {
        runScreenContract("server_settings_overview", data, vp => {
            const dialog = load("ServerSettingsDialog", {
                directory: directory,
                mobile: vp.mobile
            }, testCase.Window.contentItem);
            dialog.openSettings();
            tryCompare(dialog, "opened", true);
            return dialog;
        });
    }

    // 13. ServerSettingsDialog (Roles)
    function test_13_serverSettingsRoles_data() { return buildCaseMatrix("server_settings_roles"); }
    function test_13_serverSettingsRoles(data) {
        runScreenContract("server_settings_roles", data, vp => {
            const dialog = load("ServerSettingsDialog", {
                directory: directory,
                mobile: vp.mobile
            }, testCase.Window.contentItem);
            dialog.open();
            tryCompare(dialog, "opened", true);
            dialog.page = "roles";
            if (directory.roles.length > 0 && typeof dialog.chooseRole === "function")
                dialog.chooseRole(directory.roles[0]);
            return dialog;
        });
    }

    // 14. ServerSettingsDialog (Invites)
    function test_14_serverSettingsInvites_data() { return buildCaseMatrix("server_settings_invites"); }
    function test_14_serverSettingsInvites(data) {
        runScreenContract("server_settings_invites", data, (vp, copy) => {
            directory.ownInvites = {
                items: [
                    {
                        code: "DRISC-2026-ALPHA",
                        url: "https://driscord.org/invites/DRISC-2026-ALPHA",
                        authorName: copy.inviteAuthor,
                        targetLabel: copy.inviteTarget,
                        uses: 14,
                        maxUses: 50,
                        active: true,
                        expiresText: "7d"
                    }
                ]
            };
            const dialog = load("ServerSettingsDialog", {
                directory: directory,
                mobile: vp.mobile
            }, testCase.Window.contentItem);
            dialog.openInvites();
            tryCompare(dialog, "opened", true);
            return dialog;
        });
    }

    // 15. CreateServerDialog
    function test_15_createServerDialog_data() { return buildCaseMatrix("create_server_dialog"); }
    function test_15_createServerDialog(data) {
        runScreenContract("create_server_dialog", data, (vp, copy) => {
            const dialog = load("CreateServerDialog", {
                directory: directory
            }, testCase.Window.contentItem);
            dialog.open();
            tryCompare(dialog, "opened", true);
            child(dialog, "serverNameField").text = copy.serverName;
            child(dialog, "serverUsernameField").text = "driscord_team";
            child(dialog, "serverDescriptionField").text = copy.serverDesc;
            return dialog;
        });
    }

    // 16. NewDirectDialog
    function test_16_newDirectDialog_data() { return buildCaseMatrix("new_direct_dialog"); }
    function test_16_newDirectDialog(data) {
        runScreenContract("new_direct_dialog", data, (vp, copy) => {
            const dialog = load("NewDirectDialog", {}, testCase.Window.contentItem);
            dialog.open();
            tryCompare(dialog, "opened", true);
            dialog.selectedUsers = [2, 3];
            child(dialog, "newGroupNameField").text = copy.serverName;
            return dialog;
        });
    }

    // 17. MobileHome / narrow layout (all 4 palettes x languages + scales)
    function test_17_mobileHome_data() {
        const vp = testCase.viewports[2]; // 390x640
        return [
            { tag: "390x640_dark_ru_s100",     viewport: vp, theme: "dark",     lang: "ru", scale: 1.0 },
            { tag: "390x640_dark_en_s100",     viewport: vp, theme: "dark",     lang: "en", scale: 1.0 },
            { tag: "390x640_light_ru_s100",    viewport: vp, theme: "light",    lang: "ru", scale: 1.0 },
            { tag: "390x640_light_en_s100",    viewport: vp, theme: "light",    lang: "en", scale: 1.0 },
            { tag: "390x640_amoled_ru_s100",   viewport: vp, theme: "amoled",   lang: "ru", scale: 1.0 },
            { tag: "390x640_contrast_en_s100", viewport: vp, theme: "contrast", lang: "en", scale: 1.0 },
            { tag: "390x640_dark_ru_s125",     viewport: vp, theme: "dark",     lang: "ru", scale: 1.25 },
            { tag: "390x640_light_en_s150",    viewport: vp, theme: "light",    lang: "en", scale: 1.5 }
        ];
    }
    function test_17_mobileHome(data) {
        runScreenContract("mobile_home", data, (vp, copy) => {
            const activeCall = connectedCall([{ key: "p1", label: copy.peer1 }]);
            activeCall.channelName = copy.voiceLounge;
            session.showHome();
            const screen = load("MainScreen", {
                session: session,
                width: vp.width,
                height: vp.height,
                mobile: true
            }, testCase.Window.contentItem);
            return screen;
        });
    }
}
