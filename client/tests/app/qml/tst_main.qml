import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "Main"

    function test_homeStartsWithConversations() {
        session.messages.fillConversations([{id: 42, displayName: "Saved Messages", savedMessages: true}]);
        const screen = load("MainScreen", {session: session, width: 390, height: 780});
        const content = child(screen, "contentPanel");
        const loader = child(content, "homeChatsLoader");
        tryCompare(loader, "active", true);
        tryCompare(loader, "status", Loader.Ready);
        compare(child(content, "serverWelcomeLoader").active, false);
        const rows = child(loader.item, "directRows");
        tryCompare(rows, "count", 1);
        tryVerify(() => rows.itemAtIndex(0) !== null);
        const row = rows.itemAtIndex(0);
        compare(row.displayName, "Saved Messages");
        compare(row.statusLabel, "");
        row.clicked();
        compare(session.lastDirectUserId, 42);
        screen.destroy();
    }

    function test_mainWindowPaletteComesFromTheme() {
        const window = load("Main", {}, null);
        const expected = {
            window: Theme.popup,
            windowText: Theme.textNormal,
            toolTipBase: Theme.popup,
            toolTipText: Theme.textStrong,
            dark: Theme.popupBorder,
            mid: Theme.divider,
            shadow: Theme.bgDeepest,
            highlight: Theme.brand,
            base: Theme.bgTertiary
        };
        for (const role in expected)
            verify(Qt.colorEqual(window.palette[role], expected[role]), role + " " + window.palette[role]);

        const popup = Qt.createQmlObject("import QtQuick.Controls.Basic; Popup {}", window.contentItem);
        verify(Qt.colorEqual(popup.palette.window, Theme.popup), "popup " + popup.palette.window);
        popup.destroy();
        window.close();
        window.destroy();
    }

    function test_mainWindowDoesNotCaptureAPreviewWithoutALocalTile() {
        const window = load("Main", {}, null);
        compare(media.previewEnabled, false);
        window.visible = false;
        window.visible = true;
        window.visibility = Window.Minimized;
        window.visibility = Window.Windowed;
        window.visibility = Window.FullScreen;
        compare(media.previewEnabled, false);
        compare(media.previewCalls, 0);
        window.destroy();
    }

    function test_mainWindowStartsAtItsRememberedSize_data() {
        return [
            {tag: "first-launch", initial: Qt.size(-1, -1), width: 1100, height: 700},
            {tag: "remembered", initial: Qt.size(1240, 760), width: 1240, height: 760},
            {tag: "minimum", initial: Qt.size(960, 480), width: 1061, height: 500}
        ];
    }

    function test_mainWindowStartsAtItsRememberedSize(data) {
        if (Platform.isMobile)
            skip("Desktop window geometry only");
        const window = load("Main", {initialDesktopSize: data.initial}, null);
        try {
            compare(window.width, data.width);
            compare(window.height, data.height);
        } finally {
            window.destroy();
        }
    }

    function test_serverIconAcceptsClicksInTheRealWindow() {
        profile.displayName = "Alice";
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        const window = load("Main", {}, null);
        const loader = child(window, "screenLoader");
        application.startSession();
        tryCompare(loader, "status", Loader.Ready);
        waitForRendering(window.contentItem);
        const server = child(loader.item, "serverRepeater").itemAt(0);
        const point = server.mapToItem(window.contentItem, server.width / 2, server.height / 2);
        mouseClick(window.contentItem, point.x, point.y);
        compare(directory.selectServerCalls, 1);
        compare(directory.selectedServerId, 1);
        window.close();
        window.destroy();
    }

    function test_serverSettingsOpensProfileBesideMemberName() {
        directory.selectedServerId = 1;
        const member = {id: 9, displayName: "Charlie", username: "charlie", status: "offline"};
        directory.serverMembers = [member];
        directory.memberProfiles = {"9": member};
        const screen = load("MainScreen", {session: session, width: 1100, height: 700}, testCase.Window.contentItem);
        screen.requestSettings(MainScreen.SettingsTarget.Server);
        tryVerify(() => findChild(screen, "serverSettingsDialog") !== null);
        const settings = child(screen, "serverSettingsDialog");
        tryCompare(settings, "opened", true);
        mouseClick(child(settings, "serverMembersTab"));
        const list = child(settings, "serverSettingsMembersList");
        tryVerify(() => list.itemAtIndex(0) !== null);
        const name = child(list.itemAtIndex(0), "serverSettingsMemberName");
        mouseClick(name, 4, name.height / 2);

        const card = child(screen, "serverMemberDialog");
        tryCompare(card, "opened", true);
        compare(card.userId, member.id);
        const right = name.mapToItem(card.parent, name.implicitWidth, 0).x;
        fuzzyCompare(card.x, right + Theme.space8, 1);
        mouseClick(name, 4, name.height / 2);
        tryCompare(card, "visible", false);
        verify(settings.opened);
        screen.destroy();
    }

    function test_serverNameOpensWelcomeWithoutLeavingTheActiveCall() {
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        directory.selectedServerId = 1;
        directory.selectedServerName = "Team";
        directory.selectedChannelId = 10;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.canInviteSelectedUsers = true;
        directory.canCreateSelectedInvite = false;
        directory.canConnectChannels = true;
        const activeCall = connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        const screen = load("MainScreen", {
            session: session,
            width: 1200,
            height: 720
        }, testCase.Window.contentItem);
        const content = child(screen, "contentPanel");
        waitForRendering(content);
        const callLoader = child(content, "activeCallViewLoader");
        tryCompare(callLoader, "active", true);
        tryVerify(() => findChild(content, "callView") !== null);
        const callView = child(content, "callView");
        const fullscreenWindow = child(callView, "callFullscreenWindow");
        callView.fullscreen = true;
        tryCompare(fullscreenWindow, "fullscreenVisible", true);

        child(screen, "serverHomeButton").clicked();

        tryCompare(session, "content", App.Session.Content.ServerHome);
        tryCompare(child(content, "serverWelcomeLoader"), "active", true);
        compare(callLoader.visible, false);
        tryCompare(callView, "fullscreen", false);
        tryCompare(fullscreenWindow, "fullscreenVisible", false);
        compare(findChild(content, "callView"), callView, "The hidden call view stays loaded");
        compare(session.call, activeCall);
        compare(directory.selectedServerId, 1);
        compare(directory.selectedChannelId, -1);
        compare(session.joinVoiceChannelCalls, 0);
        compare(session.leaveCallCalls, 0);
        const welcome = child(content, "welcomePage");
        compare(child(welcome, "welcomeTitle").text, "Welcome to Team");
        compare(child(welcome, "welcomeInvite").visible, true);
        child(welcome, "welcomeInvite").clicked();
        tryVerify(() => findChild(screen, "inviteUsersDialog") !== null);
        const inviteDialog = child(screen, "inviteUsersDialog");
        tryCompare(inviteDialog, "opened", true);
        compare(child(inviteDialog, "inviteSearchField").visible, true);
        inviteDialog.close();
        tryCompare(inviteDialog, "visible", false);
        const channel = child(welcome, "welcomeChannelCard");
        compare(channel.id, 10);

        mouseClick(child(screen, "voiceChannelRow"));
        tryCompare(session, "content", App.Session.Content.VoiceChannel);
        compare(callLoader.visible, true);
        compare(session.call, activeCall);
        compare(session.joinVoiceChannelCalls, 1);
        compare(session.leaveCallCalls, 0);

        mouseClick(child(screen, "serverHomeButton"));
        tryCompare(session, "content", App.Session.Content.ServerHome);
        compare(callLoader.visible, false);
        const reopenedWelcome = child(content, "welcomePage");
        const reopenedChannel = child(reopenedWelcome, "welcomeChannelCard");
        compare(reopenedChannel.id, 10);
        mouseClick(reopenedChannel);
        tryCompare(session, "content", App.Session.Content.VoiceChannel);
        compare(callLoader.visible, true);
        compare(session.call, activeCall);
        compare(directory.selectedServerId, 1);
        compare(directory.selectedChannelId, 10);
        compare(session.joinVoiceChannelCalls, 2);
        compare(session.lastJoinedServerId, 1);
        compare(session.lastJoinedChannelId, 10);
        compare(session.leaveCallCalls, 0);

        mouseClick(child(screen, "serverHomeButton"));
        tryCompare(session, "content", App.Session.Content.ServerHome);
        directory.selectedServerId = 2;
        compare(callLoader.active, true);
        compare(callLoader.visible, false);
        compare(session.call, activeCall);
        mouseClick(child(screen, "voiceLocation"));
        compare(session.showCallChannelCalls, 1);
        tryCompare(session, "content", App.Session.Content.VoiceChannel);
        compare(callLoader.visible, true);
        screen.destroy();
    }

    function test_clickOutsideTileMenuOnlyClosesItBeforeSelectingAServer() {
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        const window = load("Main", {}, null);
        const loader = child(window, "screenLoader");
        application.startSession();
        tryCompare(loader, "status", Loader.Ready);
        const grid = child(loader.item, "tileGrid");
        tryVerify(() => grid.itemAt(1) !== null);
        waitForRendering(window.contentItem);

        mouseClick(grid.itemAt(1), 20, 20, Qt.RightButton);
        const menu = child(child(loader.item, "contentPanel"), "participantMenu");
        tryCompare(menu, "opened", true);
        const server = child(loader.item, "serverRepeater").itemAt(0);
        const point = server.mapToItem(window.contentItem, server.width / 2, server.height / 2);
        mouseClick(window.contentItem, point.x, point.y);
        tryCompare(menu, "visible", false);
        compare(directory.selectServerCalls, 0);
        mouseClick(window.contentItem, point.x, point.y);
        compare(directory.selectServerCalls, 1);
        compare(directory.selectedServerId, 1);
        window.close();
        window.destroy();
    }

    function test_startupUpdateScreenTakesPrecedenceOverSessionRestore() {
        updateManager.state = App.UpdateState.Checking;
        updateManager.startupPending = true;
        const window = load("Main", {}, null);
        try {
            const loader = child(window, "screenLoader");
            const restoring = child(window, "sessionRestoreIndicator");
            compare(application.screen, App.Application.Restoring);
            tryCompare(loader, "status", Loader.Ready);
            verify(child(loader.item, "startupUpdateScreen").visible);
            verify(!child(loader.item, "authScroll").visible);
            verify(!restoring.visible);

            mouseClick(child(loader.item, "startupUpdateContinueButton"));
            tryCompare(loader, "status", Loader.Null);
            compare(updateManager.continueStartupCount, 1);
            verify(restoring.visible);
        } finally {
            window.close();
            window.destroy();
        }
    }

    function test_loginProxyIconSitsRightOfServer() {
        if (Platform.isWeb)
            skip("Native proxy settings");
        const window = load("Main", {}, null);
        try {
            application.failRestore();
            const proxy = child(window, "loginProxyButton");
            const server = child(window, "loginConnectionServerBox");
            const update = child(window, "loginUpdateButton");
            updateManager.state = App.UpdateState.Idle;
            server.visible = true;
            compare(proxy.text, "");
            compare(proxy.icon.source.toString(), "qrc:/icons/proxy.svg");
            verify(proxy.Accessible.name.length > 0);
            compare(proxy.width, server.width);
            compare(proxy.height, server.height);
            compare(proxy.background.border.width, server.background.border.width);
            compare(proxy.background.radius, server.background.radius);
            const left = proxy.mapToItem(server, 0, 0);
            compare(left.x, server.width + Theme.space8);
            compare(left.y, 0);
            compare(server.mapToItem(update, 0, 0).x, update.width + Theme.space8);
            window.SafeArea.additionalMargins.top = 37;
            window.SafeArea.additionalMargins.right = 11;
            tryVerify(() => {
                const offset = proxy.mapToItem(server, 0, 0);
                return offset.x === left.x && offset.y === 0 && server.mapToItem(update, 0, 0).y === 0;
            });
            server.visible = false;
            compare(proxy.mapToItem(update, 0, 0).x, update.width + Theme.space8);
            mouseClick(proxy);
            tryCompare(child(window, "callProxyDialog"), "opened", true);
        } finally {
            window.close();
            window.destroy();
        }
    }

    function test_proxyAvailableWhileRestoringAndBeforeSignIn() {
        if (Platform.isWeb || Platform.isAndroid)
            skip("Desktop proxy links");
        const window = load("Main", {}, null);
        try {
            const button = child(window, "loginProxyButton");
            compare(findChild(window, "callProxyDialog"), null);
            compare(application.screen, App.Application.Restoring);
            verify(button.visible);
            button.clicked();
            const dialog = child(window, "callProxyDialog");
            tryCompare(dialog, "opened", true);
            child(dialog, "callProxyCustom").clicked();
            const mode = child(dialog, "callProxyType");
            mode.currentIndex = mode.indexOfValue("link");
            mode.activated(mode.currentIndex);
            const scope = child(dialog, "callProxyScope");
            const link = child(dialog, "callProxyLink");
            verify(link.visible && scope.visible);
            compare(link.echoMode, TextInput.Password);
            compare(scope.currentIndex, 0);
            scope.currentIndex = 1;
            scope.activated(scope.currentIndex);
            link.text = "hy2://example@proxy.test";
            child(dialog, "callProxyCheck").clicked();
            compare(application.callProxyCheck.status, "ok");
            application.failRestore();
            tryCompare(application, "screen", App.Application.Login);
            verify(button.visible && dialog.opened);
            let cleared = false;
            dialog.closed.connect(() => cleared = link.text === "");
            dialog.acceptAction();
            tryVerify(() => findChild(window, "callProxyDialog") === null);
            verify(cleared);
            compare(application.callProxySettings.type, "link");
            verify(application.callProxySettings.allTraffic);
            verify(!application.callProxySettings.link);
            application.startSession();
            tryCompare(button, "visible", false);
        } finally {
            window.close();
            window.destroy();
        }
    }

    function test_mainWindowRestoreFailureAndNotices() {
        const window = load("Main", {}, null);
        const loader = child(window, "screenLoader");
        const banner = child(window, "errorBanner");
        const bannerText = child(window, "errorBannerText");
        const dismiss = child(window, "errorBannerArea");

        compare(application.screen, App.Application.Restoring);
        compare(loader.item, null);
        verify(child(window, "sessionRestoreIndicator").visible);
        compare(banner.visible, false);

        application.failRestore();
        tryCompare(child(window, "sessionRestoreIndicator"), "visible", false);
        tryVerify(function () {
            return findChild(loader, "usernameField") !== null;
        });

        notices.show("Wrong password");
        tryCompare(banner, "visible", true);
        compare(bannerText.text, "Wrong password");

        notices.show("API unavailable");
        tryCompare(bannerText, "text", "API unavailable");
        verify(Qt.colorEqual(banner.color, Theme.red));
        tryCompare(loader, "y", banner.height);
        mouseClick(dismiss, dismiss.width / 2, dismiss.height / 2);
        tryCompare(banner, "visible", false);
        compare(notices.text, "");

        // News that is no one's fault is not red; a server's name stays text.
        notices.inform("You were removed from <b>Team</b>");
        tryCompare(banner, "visible", true);
        verify(Qt.colorEqual(banner.color, Theme.brand));
        compare(bannerText.text, "You were removed from <b>Team</b>");
        compare(bannerText.textFormat, Text.PlainText);
        notices.show("Failed");
        tryVerify(() => Qt.colorEqual(banner.color, Theme.red));
        notices.dismiss();

        window.close();
        window.destroy();
    }

    function test_cachedSessionBannerReturnsToSignIn() {
        const window = load("Main", {}, null);
        authManager.authPending = true;
        application.startSession();
        session.restoring = true;

        const banner = child(window, "cachedSessionBanner");
        compare(banner.visible, false);
        authManager.authPending = false;
        tryCompare(banner, "visible", true);
        verify(waitForRendering(window.contentItem));
        waitForPolish(banner);
        verify(banner.width > 0 && banner.height > 0);
        waitForRendering(banner);
        mouseClick(banner, banner.width / 2, banner.height / 2);

        tryCompare(application, "screen", App.Application.Login);
        compare(application.session, null);
        compare(session.restoring, false);
        window.close();
        window.destroy();
    }

    function test_mainScreenFollowsTheSession() {
        failOnWarning(/^(?!.*Cannot open: qrc:\/icons\/)(?!Couldn't (load|resolve) (va|pipewire))/);
        profile.displayName = "Alice";
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        const window = load("Main", {}, null);
        const loader = child(window, "screenLoader");

        application.startSession();
        compare(application.screen, App.Application.Main);
        tryCompare(loader, "status", Loader.Ready);
        verify(findChild(loader.item, "selfPanel") !== null);
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        tryVerify(() => findChild(loader.item, "voiceStatusBanner") !== null);

        application.endSession();
        session.endCall();
        compare(application.screen, App.Application.Login);
        tryVerify(() => findChild(loader, "usernameField") !== null);
        tryVerify(() => findChild(loader, "selfPanel") === null);

        application.startSession();
        tryVerify(() => findChild(loader, "selfPanel") !== null);
        window.close();
        window.destroy();
    }

    function test_mainWindowOpensOnASessionAlreadyThere() {
        application.startSession();
        const window = load("Main", {}, null);
        const loader = child(window, "screenLoader");
        tryVerify(() => findChild(loader, "selfPanel") !== null);
        compare(child(window, "sessionRestoreIndicator").visible, false);
        window.close();
        window.destroy();
    }

    function test_inviteWaitsForLoginAndRequiresAnExplicitJoin() {
        application.receiveInvite("Ab12Cd34");
        const window = load("Main", {}, null);
        const loader = child(window, "screenLoader");
        compare(loader.item, null);
        compare(application.pendingInvite, "Ab12Cd34");
        compare(directory.acceptInviteCalls, 0);
        application.failRestore();
        tryVerify(() => findChild(loader, "usernameField") !== null);
        compare(application.pendingInvite, "Ab12Cd34");

        application.startSession();
        tryCompare(loader, "status", Loader.Ready);
        tryVerify(() => findChild(loader.item, "joinByInviteDialog") !== null);
        const dialog = child(loader.item, "joinByInviteDialog");
        const field = child(dialog, "inviteCodeField");
        tryCompare(dialog, "opened", true);
        compare(field.text, "Ab12Cd34");
        compare(field.visible, false);
        compare(child(dialog, "invitePreviewLoading").visible, true);
        compare(child(dialog, "joinByInviteButton").enabled, false);
        directory.finishInvitePreview({ serverName: "Team", memberCount: 42, onlineCount: 8 });
        tryCompare(child(dialog, "invitePreviewCard"), "visible", true);
        compare(application.pendingInvite, "");
        compare(directory.acceptInviteCalls, 0);
        dialog.reject();
        tryCompare(dialog, "visible", false);
        compare(field.text, "");
        compare(directory.acceptInviteCalls, 0);

        window.hide();
        application.receiveInvite("Ef56Gh78");
        tryCompare(window, "visible", true);
        tryCompare(dialog, "opened", true);
        compare(field.text, "Ef56Gh78");
        compare(field.visible, false);
        directory.finishInvitePreview({ serverName: "Another team", memberCount: 12, onlineCount: 3 });
        tryCompare(child(dialog, "invitePreviewCard"), "visible", true);
        compare(directory.acceptInviteCalls, 0);
        mouseClick(child(dialog, "joinByInviteButton"));
        tryCompare(dialog, "visible", false);
        compare(directory.acceptInviteCalls, 1);
        compare(directory.lastInviteCode, "Ef56Gh78");
        compare(field.text, "");
        window.destroy();
    }

    function test_activationRestoresTheMinimizedWindowWithoutJoiningAnInvite() {
        application.startSession();
        const window = load("Main", {}, null);
        const loader = child(window, "screenLoader");
        tryCompare(loader, "status", Loader.Ready);
        window.showMinimized();
        tryCompare(window, "visibility", Window.Minimized);
        application.showRequested();
        tryCompare(window, "visible", true);
        tryCompare(window, "visibility", Window.Windowed);
        compare(application.pendingInvite, "");
        compare(directory.acceptInviteCalls, 0);
        window.destroy();
    }

    function test_softwareRenderingDisablesAmbientGlowAnimation() {
        application.failRestore();
        const window = load("Main", {}, null);
        try {
            const loader = child(window, "screenLoader");
            tryCompare(loader, "status", Loader.Ready);
            const backdrop = child(loader.item, "loginBackdrop");
            const collectAnimations = (item, found) => {
                if (!item)
                    return found;
                if (item.objectName === "glowDriftAnimation")
                    found.push(item);
                if (item.data) {
                    for (let i = 0; i < item.data.length; ++i)
                        collectAnimations(item.data[i], found);
                }
                return found;
            };
            const animations = collectAnimations(backdrop, []);
            verify(animations.length === 2);

            application.softwareRendering = true;
            tryCompare(Theme, "softwareRendering", true);
            for (const anim of animations)
                compare(anim.running, false);
        } finally {
            application.softwareRendering = false;
            window.close();
            window.destroy();
        }
    }
}
