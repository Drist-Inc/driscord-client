import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "Mobile"

    function test_textClipboardPreservesSelectionAndFieldLimits() {
        const source = load("DiscordTextField", {text: "Текст из буфера", width: 300});
        source.selectAll();
        source.copy();
        const field = load("DiscordTextField", {text: "before after", width: 300});
        field.select(0, 6);
        field.forceActiveFocus();
        uiTestHarness.pasteFromNativeMenu();
        compare(field.text, "Текст из буфера after");
        field.echoMode = TextInput.Password;
        field.maximumLength = 5;
        field.selectAll();
        field.paste();
        compare(field.text, "Текст");
        compare(field.displayText.length, 5);
        verify(field.displayText !== field.text);
        const chat = load("ChatInput", {width: 300});
        chat.focusInput();
        uiTestHarness.pasteFromNativeMenu();
        compare(chat.text, "Текст из буфера");
        chat.destroy();
        field.destroy();
        source.destroy();
    }

    function test_profileSettingsNavigation_data() {
        return [{tag: "80", scale: 0.8}, {tag: "100", scale: 1}, {tag: "150", scale: 1.5}];
    }

    function test_profileSettingsNavigation(data) {
        const window = testCase.Window.window;
        const size = Qt.size(window.width, window.height);
        window.width = 360;
        window.height = 640;
        Theme.uiScale = data.scale;
        const settings = load("SettingsDialog", {profile: profile, mobile: true});
        try {
            settings.open();
            tryCompare(settings, "opened", true);
            compare(settings.width, 360);
            compare(settings.height, 640);
            compare(settings.currentPage, -1);
            const home = child(settings, "mobileSettingsHome");
            verify(home.visible);
            const avatar = child(home, "mobileProfileAvatar");
            compare(avatar.width, Theme.dp(88));
            const card = child(home, "mobileProfileSettings");
            const bar = child(home, "settingsScrollBar");
            tryVerify(() => bar.overflowing && bar.thin && !bar.reservesSpace);
            function centered(item) {
                return Math.abs(item.mapToItem(home, item.width / 2, 0).x - home.width / 2) <= 1;
            }
            tryVerify(() => centered(card) && centered(avatar));
            Theme.uiScale = data.scale === 1 ? 1.5 : 1;
            tryCompare(avatar, "width", Theme.dp(88));
            tryVerify(() => centered(card) && centered(avatar));
            Theme.uiScale = data.scale;
            verify(!settings.footer.visible);
            const back = child(settings, "mobileSettingsBack");
            verify(back.visible && back.width >= 48);
            child(settings, "mobileEditProfile").clicked();
            compare(settings.currentPage, settings.profileAppearancePage);
            verify(child(settings, "profileChooseBannerButton").visible);
            verify(!home.visible);
            back.clicked();
            compare(settings.currentPage, -1);
            const profileGroup = child(home, "mobileProfileSettings");
            child(profileGroup, "mobileAccountSettings").clicked();
            compare(settings.sectionIds[settings.currentPage], "account");
            verify(!child(settings, "profileChooseBannerButton").visible);
            back.clicked();
            child(profileGroup, "mobileProfileAppearance").clicked();
            compare(settings.currentPage, settings.profileAppearancePage);
            back.clicked();
            compare(settings.currentPage, -1);
            child(settings, "mobileSettingsPage1").clicked();
            compare(settings.currentPage, 1);
            verify(child(settings, "interfaceScaleBox").visible);
            verify(settings.handleBack());
            compare(settings.currentPage, -1);
            back.clicked();
            tryCompare(settings, "visible", false);
            verify(!settings.handleBack());
            settings.openAdvanced();
            tryCompare(settings, "opened", true);
            compare(settings.currentPage, settings.advancedPage);
            settings.close();
            tryCompare(settings, "visible", false);
            compare(settings.currentPage, -1);
        } finally {
            settings.destroy();
            Theme.uiScale = 1;
            window.width = size.width;
            window.height = size.height;
        }
    }

    function test_systemBackLeavesSettingsWithoutLeavingCall() {
        const activeCall = connectedCall();
        const screen = load("MainScreen", {session: session, mobile: true, width: 390, height: 780});
        child(screen, "mobileProfileTab").clicked();
        const home = child(screen, "mobileSettingsHome");
        tryCompare(home, "visible", true);
        child(screen, "mobileEditProfile").clicked();
        verify(screen.handleBack());
        tryCompare(home, "visible", true);
        verify(screen.handleBack());
        tryCompare(home, "visible", false);
        compare(session.call, activeCall);
        compare(session.leaveCallCalls, 0);
        screen.destroy();
    }

    function test_feedNavigationAndSearch_data() {
        return [{tag: "80", scale: 0.8}, {tag: "100", scale: 1}, {tag: "150", scale: 1.5}];
    }

    function test_feedNavigationAndSearch(data) {
        Theme.uiScale = data.scale;
        try {
            directory.servers = [{id: 7, name: "Driscord Team"}];
            session.messages.fillConversations([
                {id: 42, displayName: "Saved Messages", savedMessages: true},
                {id: 7, displayName: "Alice", lastMessageId: 20, preview: "See you soon"}
            ]);
            session.messages.serverPreviews = {"7": {lastMessageId: 30, preview: "Ready for testing", author: "Alex"}};
            const screen = load("MainScreen", {session: session, mobile: true, width: 390, height: 780});
            const feed = child(screen, "mobileChatFeed");
            tryCompare(feed, "count", 3);
            tryVerify(() => feed.height > 200);
            tryVerify(() => feed.itemAtIndex(1) !== null);
            tryVerify(() => feed.itemAtIndex(1)?.server === true);
            compare(feed.itemAtIndex(1).preview, "Ready for testing");
            verify(feed.itemAtIndex(1).height >= 48);
            const search = child(screen, "mobileChatSearch");
            search.text = "alice";
            tryCompare(feed, "count", 1);
            search.clear();
            tryCompare(feed, "count", 3);
            feed.itemAtIndex(1).clicked();
            tryCompare(session, "content", App.Session.Content.ServerHome);
            compare(directory.selectedChannelId, -1);
            child(screen, "mobileServerBack").clicked();
            tryCompare(session, "content", App.Session.Content.Home);
            screen.destroy();
        } finally {
            Theme.uiScale = 1;
        }
    }

    function test_serverTopicsAndVoicePreserveCall() {
        directory.servers = [{id: 1, name: "Driscord Team"}];
        const activeCall = connectedCall();
        const screen = load("MainScreen", {session: session, mobile: true, width: 390, height: 780});
        session.openServer(1);
        directory.selectedServerName = "Driscord Team";
        session.messages.fillTextChannels([
            {id: 11, name: "General", author: "Alex", preview: "Hello", unread: true},
            {id: 12, name: "Design", author: "Masha", preview: "Version B"}
        ]);
        const topics = child(screen, "mobileServerTopics");
        tryCompare(topics, "count", 2);
        tryVerify(() => topics.itemAtIndex(0) !== null);
        compare(topics.itemAtIndex(0).author, "Alex");
        const search = child(screen, "mobileServerSearch");
        search.text = "design";
        tryCompare(topics, "count", 1);
        tryVerify(() => topics.itemAtIndex(0)?.text === "Design");
        search.text = "   ";
        tryCompare(topics, "count", 2);
        session.messages.fillTextChannels([]);
        tryCompare(topics, "count", 0);
        compare(child(topics, "mobileServerTopicsEmpty").text, "No text channels yet");
        search.text = "  DESIGN ";
        compare(child(topics, "mobileServerTopicsEmpty").text, "No chats found");
        session.messages.fillTextChannels([{id: 12, name: "Design"}]);
        tryCompare(topics, "count", 1);
        session.messages.fillTextChannels([{id: 13, name: "Testing"}]);
        tryCompare(topics, "count", 0);
        search.clear();
        session.messages.fillTextChannels([
            {id: 11, name: "General", author: "Alex", preview: "Hello", unread: true},
            {id: 12, name: "Design", author: "Masha", preview: "Version B"},
            {id: 13, name: "Testing", author: "Alex", preview: "New"}
        ]);
        tryCompare(topics, "count", 3);
        child(screen, "mobileVoiceRoomsButton").clicked();
        const rooms = child(screen, "mobileVoiceRooms");
        tryCompare(rooms, "opened", true);
        rooms.close();
        child(screen, "mobileServerBack").clicked();
        compare(session.call, activeCall);
        compare(session.leaveCallCalls, 0);
        screen.destroy();
    }

    function test_compactCallControlsKeepCameraAndStatisticsAccessible() {
        const activeCall = connectedCall();
        const bar = load("CallActionBar", {audio: audio, media: media, call: activeCall, compact: true, statisticsAvailable: true, width: 360});
        compare(child(bar, "callCameraButton").visible, false);
        compare(child(bar, "streamStatsButton").visible, false);
        verify(child(bar, "callMicrophoneButton").width >= 48);
        child(bar, "callMoreButton").clicked();
        const camera = child(bar, "callCameraMenuButton");
        tryCompare(camera, "visible", true);
        verify(child(bar, "callStatsMenuButton").visible);
        child(bar, "callStatsMenuButton").clicked();
        bar.destroy();
    }

    function test_voiceRoomChat_data() {
        return [{tag: "small", width: 360, scale: 0.8},
                {tag: "regular", width: 390, scale: 1},
                {tag: "large", width: 320, scale: 1.5}];
    }

    function test_voiceRoomChat(data) {
        const window = testCase.Window.window;
        const size = Qt.size(window.width, window.height);
        window.width = data.width;
        window.height = 640;
        Theme.uiScale = data.scale;
        const screen = load("MainScreen", {session: session, mobile: true, width: data.width, height: 640}, testCase.Window.contentItem);
        try {
            directory.servers = [{id: 1, name: "Team"}];
            session.openServer(1);
            directory.voiceChannels = [{id: 10, name: "general"}];
            session.messages.fillTextChannels([{id: 3, name: "Design"}]);
            child(screen, "mobileServerSearch").text = "design";
            child(screen, "mobileVoiceRoomsButton").clicked();
            const rooms = child(screen, "mobileVoiceRooms");
            tryCompare(rooms, "opened", true);
            const title = child(rooms, "mobileVoiceRoomsTitle");
            const close = child(rooms, "mobileVoiceRoomsClose");
            verify(title.x + title.width <= close.x - Theme.space4 + 1);
            const action = child(rooms, "mobileVoiceChannelChatButton");
            verify(action.width >= 48 && action.height >= 48);
            verify(Math.abs(action.y + action.height / 2 - action.parent.height / 2) <= 1);
            mouseClick(action);
            tryCompare(session, "voiceChannelChatOpen", true);
            compare(session.joinVoiceChannelCalls, 0);
            compare(directory.selectedChannelId, 10);
            compare(session.messages.callsTo("openChannel"), [[1, 10]]);
            session.messages.place = App.Messages.Place.Channel;
            session.messages.channelId = 10;
            session.messages.title = "general";
            tryVerify(() => child(screen, "voiceChannelChatLoader").item !== null);
            const chat = child(screen, "voiceChannelChatLoader").item;
            verify(chat.voiceChannelChat && chat.visible);
            tryCompare(chat, "width", data.width);
            const back = child(chat, "mobileChatBack");
            const more = child(chat, "chatActionsButton");
            const header = child(chat, "chatHeader");
            waitForPolish(chat);
            tryVerify(() => back.height >= 48 && more.height >= 48);
            verify(back.height <= header.height && more.height <= header.height);
            tryVerify(() => back.x + back.width < more.x);
            const input = child(chat, "composerInput");
            input.text = "Draft";
            const attach = child(chat, "composerAttachButton");
            const emoji = child(chat, "composerEmojiButton");
            const send = child(chat, "composerSendButton");
            tryVerify(() => send.visible && send.width >= 48 && send.x > 0);
            tryVerify(() => emoji.mapToItem(chat, emoji.width, 0).x < send.mapToItem(chat, 0, 0).x);
            verify(attach.mapToItem(chat, attach.width, 0).x < emoji.mapToItem(chat, 0, 0).x);
            verify(send.mapToItem(chat, send.width, 0).x <= chat.width);
            verify(input.width >= 100);
            emoji.clicked();
            const picker = child(chat, "emojiPicker");
            tryCompare(picker, "opened", true);
            verify(picker.x >= 0 && picker.x + picker.width <= window.width);
            verify(picker.y >= 0 && picker.y + picker.height <= window.height);
            const strip = child(picker, "emojiGroupStrip");
            verify(strip.mapToItem(window.contentItem, 0, strip.height).y <= picker.y + picker.height);
            picker.close();
            tryCompare(picker, "visible", false);
            compare(input.text, "Draft");
            back.clicked();
            tryCompare(session, "voiceChannelChatOpen", false);
            compare(session.joinVoiceChannelCalls, 0);
            child(screen, "mobileVoicePreviewBack").clicked();
            tryCompare(session, "content", App.Session.Content.ServerHome);
            compare(child(screen, "mobileServerSearch").text, "design");
        } finally {
            screen.destroy();
            Theme.uiScale = 1;
            window.width = size.width;
            window.height = size.height;
        }
    }

    function test_voiceChatBackPreservesActiveCall() {
        const screen = load("MainScreen", {session: session, mobile: true, width: 360, height: 640}, testCase.Window.contentItem);
        directory.servers = [{id: 1, name: "Team"}];
        session.openServer(1);
        directory.voiceChannels = [{id: 10, name: "general"}];
        const active = connectedCall();
        directory.selectChannel(10);
        session.showCallChannel();
        const chatButton = child(screen, "voiceCallChatButton");
        const members = child(screen, "mobileCallMembersButton");
        tryVerify(() => members.visible && members.x + members.width < chatButton.x);
        verify(members.width >= 48 && chatButton.width >= 48);
        chatButton.clicked();
        tryCompare(session, "voiceChannelChatOpen", true);
        verify(child(screen, "mobileCallControls").visible);
        verify(!child(screen, "mobileMembersDrawer").interactive);
        tryVerify(() => child(screen, "voiceChannelChatLoader").item !== null);
        const chat = child(screen, "voiceChannelChatLoader").item;
        chat.panel = ChatView.Panel.Search;
        verify(screen.handleBack());
        compare(chat.panel, ChatView.Panel.Closed);
        verify(session.voiceChannelChatOpen);
        verify(screen.handleBack());
        compare(session.voiceChannelChatOpen, false);
        compare(session.call, active);
        compare(session.leaveCallCalls, 0);
        verify(chatButton.visible);
        screen.destroy();
    }

    function test_rapidMobileNavigationPreservesSearchAndHonorsReducedMotion() {
        const appearance = Theme.appearance;
        const screen = load("MainScreen", {session: session, mobile: true, width: 360, height: 640});
        try {
            Theme.appearance = {reducedMotion: false};
            directory.servers = [{id: 1, name: "Team"}, {id: 2, name: "Friends"}];
            const slide = child(screen, "mobileNavigationSlide");
            child(screen, "mobileChatSearch").text = "Team";
            session.openServer(1);
            verify(slide.motion.running);
            child(screen, "mobileServerSearch").text = "one";
            verify(screen.handleBack());
            session.openServer(2);
            compare(child(screen, "mobileServerSearch").text, "");
            verify(screen.handleBack());
            tryCompare(slide, "x", 0);
            compare(child(screen, "mobileChatSearch").text, "Team");
            child(screen, "mobileCallsTab").clicked();
            session.openServer(1);
            Theme.appearance = {reducedMotion: true};
            compare(slide.x, 0);
            verify(screen.handleBack());
            verify(!slide.motion.running);
            compare(slide.x, 0);
            verify(child(screen, "mobileHome").callsPage);
        } finally {
            screen.destroy();
            Theme.appearance = appearance;
        }
    }

    function test_scalePickerRelayoutsNarrowSettings_data() {
        return [{tag: "80", index: 0, scale: 0.8}, {tag: "100", index: 2, scale: 1}, {tag: "150", index: 5, scale: 1.5}];
    }

    function test_scalePickerRelayoutsNarrowSettings(data) {
        const page = load("GeneralSettingsPage", {width: 360, height: 720});
        try {
            const picker = child(page, "interfaceScaleBox");
            picker.activated(data.index);
            compare(application.uiScale, data.scale);
            Theme.uiScale = application.uiScale;
            waitForPolish(page);
            const position = picker.mapToItem(page, 0, 0);
            verify(position.x >= 0 && position.x + picker.width <= page.width);
            tryVerify(() => picker.height >= Theme.controlHeight, 1000, "Picker height " + picker.height + ", expected " + Theme.controlHeight);
        } finally {
            page.destroy();
            Theme.uiScale = 1;
        }
    }
}
