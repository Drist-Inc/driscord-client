import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "Servers"
    readonly property QtObject messages: session.messages

    function test_serverSearchMetadataDoesNotLoadOrMutateForms() {
        directory.selectedServerId = 1;
        directory.permissionOptions = [{id: "view_channel", label: "View channels",
            description: "See channels and their members.", sourceLabel: "View channels",
            sourceDescription: "See channels and their members.", translationContext: "Directory",
            channel: true, grantable: true}];
        const overview = load("ServerOverviewSearchDefinition", {directory: directory});
        const tag = load("ServerTagSearchDefinition", {directory: directory});
        const invites = load("ServerInvitesSearchDefinition", {directory: directory});
        const members = load("ServerMembersSearchDefinition", {directory: directory});
        const roles = load("RolePermissionSearchDefinition", {directory: directory});
        compare(overview.entries.length, 6);
        compare(tag.entries.length, 4);
        compare(invites.entries.length, 1);
        compare(members.entries.length, 1);
        compare(roles.entries.length, 1);
        compare(roles.entries[0].titleSource, "View channels");
        compare(roles.entries[0].hintSource, "See channels and their members.");
        compare(roles.entries[0].translationContext, "Directory");
        compare(directory.loadInvitesCalls, 0);
        compare(directory.loadOwnInviteCalls, 0);
        compare(directory.roleCallCount, 0);
        compare(directory.uploadServerAvatarCalls, 0);
        compare(directory.createInviteCalls, 0);
        compare(directory.deleteInviteCalls, 0);
    }

    function test_voiceNicknameSelectionPreservesProfileAndMenuActions_data() {
        return [{tag: "outsideRoom", inCall: false}, {tag: "joinedRoom", inCall: true}];
    }

    function test_voiceNicknameSelectionPreservesProfileAndMenuActions(data) {
        const fullName = "<b>Bob</b> " + "Long display name ".repeat(8);
        const row = load("MemberRow", {
            key: "u:9", label: fullName, avatarUrl: "", voice: App.VoiceMode.Active,
            streaming: false, camera: false, speaking: false, isYou: false, inCall: data.inCall, width: 240
        }, testCase.Window.contentItem);
        const nickname = child(row, "memberNickname");
        const clipboard = Qt.createQmlObject("import QtQuick; TextEdit { visible: false }", testCase.Window.contentItem);
        clipboard.paste();
        const previous = clipboard.text;
        let profiles = 0;
        let menus = 0;
        row.profileRequested.connect(() => ++profiles);
        row.menuRequested.connect(() => ++menus);
        try {
            waitForRendering(row);
            verify(nickname.implicitWidth > nickname.width);
            compare(nickname.textFormat, Text.PlainText);
            compare(nickname.elide, Text.ElideRight);
            compare(nickname.selectionStart, 0);
            const height = row.height;
            mousePress(nickname, 2, nickname.height / 2);
            mouseMove(nickname, Math.min(nickname.width - 2, 70), nickname.height / 2, 30);
            mouseRelease(nickname, Math.min(nickname.width - 2, 70), nickname.height / 2);
            verify(nickname.selectedText.length > 0);
            verify(fullName.startsWith(nickname.selectedText), "dragging starts at the visible beginning of an elided name");
            wait(Qt.styleHints.mouseDoubleClickInterval + 30);
            compare(profiles, 0);
            compare(row.height, height);
            keyClick(Qt.Key_A, Qt.ControlModifier);
            compare(nickname.selectedText, fullName);
            keyClick(Qt.Key_C, Qt.ControlModifier);
            clipboard.text = "";
            clipboard.paste();
            compare(clipboard.text, fullName, "copy includes the full, unelided plain-text nickname");

            mouseClick(nickname, 12, nickname.height / 2);
            compare(profiles, 1, "the profile opens on click release");
            mouseClick(nickname, 12, nickname.height / 2, Qt.RightButton);
            compare(menus, 1, "right-click on the nickname keeps the voice-member menu");
            compare(profiles, 1);
            mousePress(nickname, 12, nickname.height / 2);
            wait(Qt.styleHints.mousePressAndHoldInterval + 200);
            mouseRelease(nickname, 12, nickname.height / 2);
            compare(menus, 2, "holding the nickname keeps the voice-member menu");
            wait(Qt.styleHints.mouseDoubleClickInterval + 30);
            compare(profiles, 1);

            nickname.selectAll();
            row.label = "Updated member";
            compare(nickname.selectedText, "");
            compare(nickname.selectionStart, 0);
            nickname.selectAll();
            row.key = "u:10";
            compare(nickname.selectedText, "", "reusing a row clears selection even for identical names");
            mouseClick(row, 8, row.height / 2);
            compare(profiles, 2, "clicking outside the nickname still opens the profile");

            let selections = 0;
            nickname.selectionStarted.connect(() => ++selections);
            mouseDoubleClickSequence(nickname, 12, nickname.height / 2);
            compare(selections, 0, "double-click does not select the nickname");
            compare(nickname.selectedText, "");
        } finally {
            clipboard.text = previous;
            clipboard.selectAll();
            clipboard.copy();
            clipboard.destroy();
            row.destroy();
        }
    }

    function test_serverNicknameSelectionKeepsProfileTapsSeparate() {
        directory.members = [{
            id: 9, displayName: "Bob " + "Long name ".repeat(8), username: "bob", avatarUrl: "",
            isYou: false, status: "online", inVoice: false, channelName: "", section: "Online",
            serverTag: "", serverTagIcon: "shield", serverTagColor: "", serverTagServerName: ""
        }];
        const panel = load("ServerMembersPanel", {
            directory: directory, width: 240, height: 300
        }, testCase.Window.contentItem);
        const profiles = [];
        panel.memberProfileRequested.connect(userId => profiles.push(userId));
        try {
            const list = child(panel, "serverMembersList");
            tryVerify(() => list.itemAtIndex(0) !== null);
            const member = list.itemAtIndex(0);
            const nickname = child(member, "serverMemberName");
            mousePress(nickname, 2, nickname.height / 2);
            mouseMove(nickname, Math.min(70, nickname.width - 2), nickname.height / 2, 30);
            mouseRelease(nickname, Math.min(70, nickname.width - 2), nickname.height / 2);
            verify(nickname.selectedText.length > 0);
            compare(profiles.length, 0);
            nickname.deselect();
            mouseClick(nickname, 12, nickname.height / 2);
            compare(profiles.length, 1, "the first click release opens the profile");
            compare(profiles[0], 9);
            nickname.deselect();
            mouseDoubleClickSequence(nickname, 24, nickname.height / 2);
            verify(profiles.length >= 2, "a double click activates without waiting for the interval");
            compare(nickname.selectedText, "", "a double click does not select a word");
            const previousProfiles = profiles.length;
            mouseClick(child(member, "serverMemberAvatar"));
            compare(profiles.length, previousProfiles + 1, "the avatar keeps the original profile action");
            compare(profiles[profiles.length - 1], 9);
        } finally {
            panel.destroy();
        }
    }

    function test_disabledSpacesAreAbsentFromCreationAndSidebar() {
        directory.spacesEnabled = false;
        directory.spaceChannels = [{id: 12, name: "Hidden", selected: false}];
        directory.selectedServerId = 1;
        const dialog = load("CreateChannelDialog", {directory: directory});
        const kinds = child(dialog, "channelKindBox");
        compare(kinds.count, 2);
        compare(kinds.model[0].kind, "text");
        compare(kinds.model[1].kind, "voice");
        const list = load("ChannelList", {session: session, avatarTint: avatarTint});
        compare(findChild(list, "spaceChannelRow"), null);
        list.destroy();
        directory.spacesEnabled = true;
        compare(kinds.count, 3);
        compare(kinds.model[2].kind, "space");
        dialog.destroy();
        directory.spaceChannels = [];
    }

    function test_serverTagBadgeUsesPlainTextAndShowsServerName() {
        const badge = load("ServerTagBadge", {
            tagText: "<b>FOX</b>",
            icon: "crown",
            tagColor: "#ed4245",
            serverName: "<i>Fox Den</i>"
        }, testCase.Window.contentItem);
        const text = child(badge, "serverTagText");
        compare(text.text, "<b>FOX</b>");
        compare(text.textFormat, Text.PlainText);
        compare(badge.Accessible.name, "<b>FOX</b>, <i>Fox Den</i>");
        compare(child(badge, "serverTagIcon").source, "qrc:/icons/server-tag-crown.svg");
        compare(findChild(badge, "serverTagTooltip"), null);
        mouseMove(badge, badge.width / 2, badge.height / 2);
        tryVerify(() => findChild(badge, "serverTagTooltip") !== null);
        const tooltip = child(badge, "serverTagTooltip");
        compare(tooltip.text, "<i>Fox Den</i>");
        compare(child(tooltip, "serverTagTooltipText").textFormat, Text.PlainText);
        badge.destroy();
    }

    function test_serverTagSettingsSaveTextIconAndColour() {
        directory.canEditSelectedServer = true;
        directory.selectedServerName = "Fox Den";
        directory.selectedServerTag = "FOX";
        directory.selectedServerTagIcon = "shield";
        directory.selectedServerTagColor = "#5865f2";
        const dialog = load("ServerSettingsDialog", { directory: directory });
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "serverOverviewScroll").visible, true);
        child(dialog, "serverTagTab").clicked();
        compare(dialog.serverTagPage, true);
        compare(child(dialog, "serverOverviewScroll").visible, false);
        compare(child(dialog, "serverTagScroll").visible, true);
        const panel = child(dialog, "serverSettingsTagPanel");
        const field = child(panel, "serverTagTextField");
        compare(field.maximumLength, 10);
        field.text = "БЕЛКА";
        verify(!field.acceptableInput);
        field.text = "FOXES12345";
        verify(field.acceptableInput);
        const icon = child(panel, "serverTagIconChoice_heart");
        icon.clicked();
        const color = child(panel, "serverTagColorChoice_ed4245");
        color.clicked();
        const preview = child(panel, "serverTagPreview");
        compare(preview.tagText, "FOXES12345");
        compare(preview.icon, "heart");
        verify(Qt.colorEqual(preview.tagColor, "#ed4245"));
        child(panel, "serverTagSaveButton").clicked();
        compare(directory.lastServerCall.action, "tag");
        compare(directory.lastServerCall.text, "FOXES12345");
        compare(directory.lastServerCall.icon, "heart");
        compare(directory.lastServerCall.color, "#ED4245");
        directory.selectedServerTag = "FOXES12345";
        directory.selectedServerTagIcon = "heart";
        directory.selectedServerTagColor = "#ED4245";
        verify(child(panel, "serverTagClearButton").visible);
        child(panel, "serverTagClearButton").clicked();
        compare(directory.lastServerCall.action, "clearTag");
        directory.canEditSelectedServer = false;
        compare(field.readOnly, true);
        compare(child(panel, "serverTagSaveButton").visible, false);
        compare(child(panel, "serverTagClearButton").visible, false);
        dialog.destroy();
    }

    function test_serverSettingsTabsFollowTheSelectedLanguage() {
        directory.selectedServerId = 1;
        directory.selectedServerName = "Team";
        directory.canEditSelectedServer = true;
        const dialog = load("ServerSettingsDialog", { directory: directory });
        dialog.openSettings();
        tryCompare(dialog, "opened", true);

        languageSettings.language = "ru";
        tryCompare(child(dialog, "serverOverviewTab"), "text", "Обзор");
        compare(child(dialog, "serverTagTab").text, "Тег сервера");
        compare(child(dialog, "serverNotificationsTab").text, "Уведомления");
        dialog.destroy();
    }

    function test_serverMediaTemplateSavesForFutureAndAppliesToExistingWithConfirmation() {
        directory.selectedServerId = 1;
        directory.selectedServerName = "Team";
        directory.selectedServerMediaTemplate = {
            voiceBitrate: 64,
            streamAudioBitrate: 128,
            streamMaxBitrate: 8000,
            streamMaxHeight: 1080,
            streamMaxFps: 60
        };
        directory.canEditSelectedServerMediaTemplate = false;
        directory.canApplyServerMediaTemplate = false;
        const dialog = load("ServerSettingsDialog", {directory: directory});
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        const tab = child(dialog, "serverMediaTemplateTab");
        verify(tab.visible);
        tab.clicked();
        verify(child(dialog, "serverMediaTemplatePage").visible);

        const voice = child(dialog, "serverTemplateVoiceBitrateBox");
        compare(voice.currentText, "64 kbit/s");
        for (const field of ["VoiceBitrate", "StreamAudioBitrate", "StreamMaxBitrate", "StreamMaxHeight", "StreamMaxFps"]) {
            const box = child(dialog, "serverTemplate" + field + "Box");
            verify(!box.enabled);
            compare(box.opacity, 0.5);
        }
        verify(!child(dialog, "saveServerMediaTemplateButton").enabled);
        verify(!child(dialog, "applyServerMediaTemplateButton").enabled);
        verify(!child(dialog, "searchReason-server.media-template.voice-bitrate").visible);

        directory.canEditSelectedServerMediaTemplate = true;
        directory.canApplyServerMediaTemplate = true;
        tryCompare(voice, "enabled", true);
        voice.currentIndex = voice.model.indexOf("128 kbit/s");
        voice.activated(voice.currentIndex);
        const save = child(dialog, "saveServerMediaTemplateButton");
        tryCompare(save, "enabled", true);
        save.clicked();
        compare(directory.serverMediaTemplateCalls, 1);
        compare(directory.lastServerMediaTemplateApplyToExisting, false);
        compare(directory.lastServerMediaTemplate.voiceBitrate, 128);
        tryCompare(directory, "serverMediaTemplateSaving", true);
        compare(save.enabled, false);

        directory.finishServerMediaTemplateSave();
        tryCompare(child(dialog, "serverMediaTemplateSavedStatus"), "visible", true);
        compare(directory.serverMediaTemplateSaving, false);

        child(dialog, "applyServerMediaTemplateButton").clicked();
        const confirmation = child(dialog, "applyServerMediaTemplateConfirmation");
        tryCompare(confirmation, "visible", true);
        verify(child(confirmation, "confirmApplyServerMediaTemplateButton").enabled);
        child(confirmation, "confirmApplyServerMediaTemplateButton").clicked();
        compare(directory.serverMediaTemplateCalls, 2);
        compare(directory.lastServerMediaTemplateApplyToExisting, true);
        compare(directory.lastServerMediaTemplate.voiceBitrate, 128);
        tryCompare(directory, "serverMediaTemplateSaving", true);
        verify(child(dialog, "applyServerMediaTemplateButton").text.indexOf("Applying") >= 0);
        directory.finishServerMediaTemplateSave();
        tryCompare(directory, "serverMediaTemplateSaving", false);
        dialog.destroy();
    }

    function test_personalServerNotificationsAreAvailableToEveryMemberAndPersistPerServer() {
        directory.selectedServerId = 1;
        directory.selectedServerName = "Team";
        directory.canEditSelectedServer = false;
        messages.setServerNotificationMode(1, App.Messages.NotificationMode.Inherit);
        const dialog = load("ServerSettingsDialog", { directory: directory });
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        const tab = child(dialog, "serverNotificationsTab");
        verify(tab.visible);
        mouseClick(tab);
        const selector = child(dialog, "messageNotificationModeBox");
        compare(selector.currentValue, App.Messages.NotificationMode.Inherit);
        compare(selector.model[0].text, "Use global setting");
        selector.activated(selector.indexOfValue(App.Messages.NotificationMode.Mentions));
        compare(messages.serverNotificationMode(1), App.Messages.NotificationMode.Mentions);

        dialog.close();
        tryCompare(dialog, "opened", false);
        directory.selectedServerId = 2;
        directory.selectedServerName = "Other";
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        mouseClick(child(dialog, "serverNotificationsTab"));
        compare(selector.currentValue, App.Messages.NotificationMode.Inherit);
        selector.activated(selector.indexOfValue(App.Messages.NotificationMode.None));
        compare(messages.serverNotificationMode(2), App.Messages.NotificationMode.None);
        compare(messages.serverNotificationMode(1), App.Messages.NotificationMode.Mentions);
        dialog.destroy();
    }

    function test_serverTagDraftSurvivesUnrelatedServerUpdate() {
        directory.canEditSelectedServer = true;
        directory.selectedServerId = 1;
        directory.selectedServerName = "Fox Den";
        directory.selectedServerTag = "FOX";
        directory.selectedServerTagIcon = "shield";
        directory.selectedServerTagColor = "#5865f2";
        const panel = load("ServerTagPanel", {
            directory: directory,
            width: 640,
            height: 900
        }, testCase.Window.contentItem);
        const field = child(panel, "serverTagTextField");
        field.text = "DEN42";
        child(panel, "serverTagIconChoice_heart").clicked();
        child(panel, "serverTagColorChoice_ed4245").clicked();

        verify(!child(panel, "serverTagClearButton").visible);
        directory.selectedServerName = "Fox Den Updated";
        compare(field.text, "DEN42");
        compare(panel.tagIcon, "heart");
        compare(panel.tagColor.toLowerCase(), "#ed4245");
        compare(child(panel, "serverTagPreview").serverName, "Fox Den Updated");

        const previousCall = directory.lastServerCall;
        child(panel, "serverTagCancelButton").clicked();
        compare(directory.lastServerCall, previousCall);
        compare(field.text, "FOX");
        compare(panel.tagIcon, "shield");
        compare(panel.tagColor.toLowerCase(), "#5865f2");
        compare(directory.selectedServerTag, "FOX");
        verify(child(panel, "serverTagClearButton").visible);
        panel.destroy();
    }

    function test_serverTagIconPacksExposeAllIconsAndSwitchThePreview() {
        compare(Theme.serverTagPacks.length, 7);
        compare(Theme.serverTagIcons.length, 42);
        for (const pack of Theme.serverTagPacks)
            compare(pack.icons.length, 6, pack.id);

        directory.canEditSelectedServer = true;
        directory.selectedServerName = "Fox Den";
        directory.selectedServerTag = "FOX";
        directory.selectedServerTagIcon = "shield";
        const panel = load("ServerTagPanel", {
            directory: directory,
            width: 640,
            height: 900
        }, testCase.Window.contentItem);
        compare(child(panel, "serverTagPackChoice_basic").selected, true);
        child(panel, "serverTagPackChoice_judaica").clicked();
        compare(child(panel, "serverTagPackChoice_judaica").selected, true);
        compare(panel.tagIcon, "star-six");
        compare(child(panel, "serverTagIconChoice_star-six").visible, true);
        compare(child(panel, "serverTagPreview").icon, "star-six");
        panel.destroy();
    }

    function test_serverOverviewScrollKeepsSystemChannelAndBottomControlsReachable() {
        const window = testCase.Window.window;
        const originalHeight = window.height;
        window.height = 500;
        directory.selectedServerId = 1;
        directory.selectedServerName = "Fox Den";
        directory.canEditSelectedServer = true;
        directory.systemChannelOptions = [
            { id: -1, name: "No channel" },
            { id: 12, name: "general" }
        ];
        const dialog = load("ServerSettingsDialog", { directory: directory });
        dialog.openSettings();
        tryCompare(dialog, "opened", true);
        tryVerify(() => dialog.height < 660);
        const scroll = child(dialog, "serverOverviewScroll");
        const panel = child(dialog, "serverSettingsOverviewPanel");
        const help = child(panel, "serverSystemChannelHelp");
        const bar = child(dialog, "serverOverviewScrollBar");
        waitForPolish(window);
        const overviewBarPosition = bar.mapToItem(scroll, 0, 0);
        verify(Math.abs(overviewBarPosition.x + bar.width - scroll.width) <= 1,
               "overview scrollbar must be attached to the viewport's right edge");
        verify(Math.abs(bar.height - scroll.availableHeight) <= 1 && bar.height > 14,
               "overview scrollbar must span the viewport, not keep its implicit 14 px height");
        compare(child(panel, "systemChannelBox").visible, true);
        compare(help.visible, true);
        verify(scroll.contentItem.contentHeight > scroll.availableHeight);
        const closeButton = child(dialog, "closeServerRolesButton");
        compare(closeButton, visualChild(dialog.footer, "closeServerRolesButton"));
        verify(closeButton.visible);
        const leaveButton = child(dialog, "leaveServerButton");
        verify(leaveButton.visible);
        const closePosition = closeButton.mapToItem(dialog.footer, 0, 0);
        verify(closePosition.x >= 0 && closePosition.x + closeButton.width <= dialog.footer.width);
        verify(closePosition.y >= 0 && closePosition.y + closeButton.height <= dialog.footer.height);
        verify(dialog.compactLayout);
        compare(leaveButton, visualChild(scroll, "leaveServerButton"),
                "Compact overview actions remain in the native overview scroll content");

        bar.position = 1 - bar.size;
        tryVerify(() => scroll.contentItem.contentY > 0);
        tryVerify(() => scroll.contentItem.contentY + scroll.contentItem.height >= scroll.contentItem.contentHeight - 1);
        verify(leaveButton.visible);
        waitForPolish(scroll);
        verify(waitForRendering(scroll));
        const leavePosition = leaveButton.mapToItem(scroll.contentItem, 0, 0);
        verify(leavePosition.x >= 0 && leavePosition.x + leaveButton.width <= scroll.contentItem.width);
        verify(leavePosition.y >= 0 && leavePosition.y + leaveButton.height <= scroll.contentItem.height);

        const flickable = scroll.contentItem;
        const bottom = flickable.originY + flickable.contentHeight - flickable.height;
        flickable.contentY = Math.max(flickable.originY,
                                     Math.min(help.mapToItem(flickable.contentItem, 0, 0).y, bottom));
        const helpPosition = help.mapToItem(scroll, 0, 0).y;
        verify(helpPosition >= 0 && helpPosition + help.height <= scroll.height);
        verify(closeButton.visible);

        child(dialog, "serverTagTab").clicked();
        tryVerify(() => dialog.serverTagPage);
        const tagScroll = child(dialog, "serverTagScroll");
        const tagBar = child(dialog, "serverTagScrollBar");
        waitForPolish(window);
        const tagBarPosition = tagBar.mapToItem(tagScroll, 0, 0);
        verify(tagScroll.contentItem.contentHeight > tagScroll.availableHeight,
               "server tag settings must scroll in the small window");
        verify(Math.abs(tagBarPosition.x + tagBar.width - tagScroll.width) <= 1,
               "server tag scrollbar must be attached to the viewport's right edge");
        verify(Math.abs(tagBar.height - tagScroll.availableHeight) <= 1 && tagBar.height > 14,
               "server tag scrollbar must span the viewport, not keep its implicit 14 px height");

        mouseClick(closeButton);
        tryCompare(dialog, "visible", false);
        dialog.destroy();
        window.height = originalHeight;
    }

    function test_contextKickWaitsForProfileCloseAndCancelsOnSelectionChange() {
        directory.selectedServerId = 1;
        directory.memberProfiles = {
            "7": {
                id: 7,
                displayName: "Bob",
                username: "bob",
                status: "online",
                canKick: true
            }
        };
        const profile = load("ServerMemberDialog", {
            directory: directory,
            messages: messages,
            avatarTint: avatarTint
        }, testCase.Window.contentItem);
        const confirmation = child(profile, "kickMemberConfirmation");

        profile.openFor(7);
        tryCompare(profile, "opened", true);
        profile.confirmKick(7);
        tryCompare(profile, "visible", false);
        tryCompare(confirmation, "opened", true);
        verify(confirmation.visible, "kick confirmation must stay open after the profile exit");
        compare(profile.pendingKickUserId, -1);

        confirmation.close();
        tryCompare(confirmation, "visible", false);
        profile.openFor(7);
        tryCompare(profile, "opened", true);
        profile.confirmKick(7);
        compare(profile.pendingKickUserId, 7);
        directory.selectedServerId = 2;
        compare(profile.pendingKickUserId, -1);
        tryCompare(profile, "visible", false);
        verify(!confirmation.visible, "changing servers while the profile closes must cancel the pending kick");

        directory.selectedServerId = 1;
        directory.memberProfiles = {};
        profile.destroy();
    }

    function test_serverMembersShowPlainNamesAndVoiceChannelsAndUpdate() {
        directory.members = [
            {
                id: 1,
                displayName: "<b>Alice</b>",
                username: "alice",
                avatarUrl: "",
                isYou: true,
                status: "online",
                inVoice: true,
                channelId: 10,
                channelName: "<i>General</i>",
                section: "In voice"
            },
            {
                id: 2,
                displayName: "Bob",
                username: "<b>bob</b>",
                avatarUrl: "",
                isYou: false,
                status: "offline",
                inVoice: false,
                channelId: -1,
                channelName: "",
                section: "Offline"
            }
        ];
        const panel = load("ServerMembersPanel", {
            directory: directory,
            width: 240,
            height: 500
        }, testCase.Window.contentItem);
        const list = child(panel, "serverMembersList");
        compare(list.count, 2);
        compare(list.boundsBehavior, Flickable.DragAndOvershootBounds);
        tryVerify(() => list.itemAtIndex(0) !== null && list.itemAtIndex(1) !== null);
        const alice = list.itemAtIndex(0);
        const bob = list.itemAtIndex(1);
        compare(child(alice, "serverMemberBackground").height, child(bob, "serverMemberBackground").height);
        compare(child(alice, "serverMemberName").text, "<b>Alice</b>");
        compare(child(alice, "serverMemberName").textFormat, Text.PlainText);
        compare(child(alice, "serverMemberDetail").text, "<i>General</i>");
        compare(child(alice, "serverMemberDetail").textFormat, Text.PlainText);
        compare(findChild(bob, "serverMemberDetail"), null);
        compare(findChild(alice, "serverMemberStatus"), null);
        verify(alice.Accessible.name.indexOf("Online") !== -1);
        verify(bob.Accessible.name.indexOf("Offline") !== -1);
        verify(Qt.colorEqual(child(alice, "avatarStatusIndicator").color, Theme.green));
        verify(Qt.colorEqual(child(bob, "avatarStatusIndicator").color, Theme.textMuted));
        compare(child(alice, "serverMembersSection").text, "In voice (1)");
        compare(child(bob, "serverMembersSection").text, "Offline (1)");
        compare(child(bob, "serverMemberAvatar").opacity, 0.45);
        verify(Qt.colorEqual(child(bob, "serverMemberName").color, Theme.textFaint));
        compare(child(panel, "serverMembersHeading").text, "Members (2)");

        directory.members = [
            {
                id: 2,
                displayName: "Robert",
                username: "bob",
                avatarUrl: "",
                isYou: false,
                status: "online",
                inVoice: true,
                channelId: 11,
                channelName: "Games",
                section: "In voice"
            }
        ];
        tryCompare(list, "count", 1);
        tryVerify(() => list.itemAtIndex(0) !== null);
        tryVerify(() => list.itemAtIndex(0) !== null && findChild(list.itemAtIndex(0), "serverMemberName")?.text === "Robert");
        compare(child(list.itemAtIndex(0), "serverMemberDetail").text, "Games");
        compare(child(panel, "serverMembersHeading").text, "Members (1)");
        panel.destroy();
    }

    function test_serverMembersLoadingAndEmptyStates() {
        directory.membersLoading = true;
        const panel = load("ServerMembersPanel", {
            directory: directory,
            width: 240,
            height: 500
        }, testCase.Window.contentItem);
        const list = child(panel, "serverMembersList");
        const loading = child(panel, "serverMembersLoading");
        const state = child(panel, "serverMembersEmptyState");
        compare(list.visible, false);
        compare(loading.running, true);
        compare(state.text, "Loading members...");
        directory.membersLoading = false;
        compare(loading.visible, false);
        compare(state.text, "No members to show.");
        verify(state.visible);
        panel.destroy();
    }

    function test_serverMemberActivitiesShowUnderTheNameAndHideOffline() {
        directory.members = [
            {
                id: 1,
                displayName: "Alice",
                username: "alice",
                avatarUrl: "",
                isYou: true,
                status: "online",
                activity: {
                    voiceChannelId: 10,
                    streaming: false,
                    watching: false
                },
                inVoice: true,
                channelId: 10,
                channelName: "General",
                section: "In voice"
            },
            {
                id: 2,
                displayName: "Bob",
                username: "bob",
                avatarUrl: "",
                isYou: false,
                status: "online",
                activity: {
                    voiceChannelId: 20,
                    streaming: true,
                    watching: true
                },
                inVoice: false,
                channelId: -1,
                channelName: "",
                section: "Online"
            },
            {
                id: 3,
                displayName: "Carol",
                username: "carol",
                avatarUrl: "",
                isYou: false,
                status: "online",
                activity: {
                    voiceChannelId: 20,
                    streaming: false,
                    watching: true
                },
                inVoice: false,
                channelId: -1,
                channelName: "",
                section: "Online"
            },
            {
                id: 4,
                displayName: "Offline",
                username: "offline",
                avatarUrl: "",
                isYou: false,
                status: "offline",
                activity: {
                    voiceChannelId: 20,
                    streaming: true,
                    watching: true
                },
                inVoice: false,
                channelId: -1,
                channelName: "",
                section: "Offline"
            },
            {
                id: 5,
                displayName: "Invisible",
                username: "invisible",
                avatarUrl: "",
                isYou: true,
                status: "invisible",
                activity: {
                    voiceChannelId: 20,
                    streaming: true,
                    watching: true
                },
                inVoice: false,
                channelId: -1,
                channelName: "",
                section: "Offline"
            }
        ];
        const panel = load("ServerMembersPanel", {
            directory: directory,
            width: 240,
            height: 500
        }, testCase.Window.contentItem);
        const list = child(panel, "serverMembersList");
        tryVerify(() => list.itemAtIndex(4) !== null);
        compare(child(list.itemAtIndex(0), "serverMemberDetail").text, "General");
        compare(child(list.itemAtIndex(1), "serverMemberDetail").text, "Streaming, Watching");
        compare(child(list.itemAtIndex(2), "serverMemberDetail").text, "Watching");
        compare(findChild(list.itemAtIndex(3), "serverMemberDetail"), null);
        compare(findChild(list.itemAtIndex(4), "serverMemberDetail"), null);
        compare(findChild(list.itemAtIndex(3), "serverMemberActivityIcon"), null);
        compare(findChild(list.itemAtIndex(4), "serverMemberActivityIcon"), null);
        compare(child(list.itemAtIndex(1), "serverMembersSection").text, "Online (2)");
        compare(child(list.itemAtIndex(3), "serverMembersSection").text, "Offline (2)");
        panel.destroy();
    }

    function test_legacyMemberStatusPreservesVoiceWithoutClaimingOffline() {
        directory.members = [
            {
                id: 1,
                displayName: "Alice",
                username: "alice",
                avatarUrl: "",
                isYou: false,
                status: "unknown",
                activity: {
                    voiceChannelId: 10,
                    streaming: false,
                    watching: false
                },
                inVoice: true,
                channelId: 10,
                channelName: "General",
                section: "In voice"
            }
        ];
        const panel = load("ServerMembersPanel", {
            directory: directory,
            width: 240,
            height: 500
        }, testCase.Window.contentItem);
        const list = child(panel, "serverMembersList");
        tryVerify(() => list.itemAtIndex(0) !== null);
        const member = list.itemAtIndex(0);
        mouseMove(member, -1, -1);
        verify(member.Accessible.name.indexOf("Status unavailable") !== -1);
        compare(child(member, "serverMemberDetail").text, "General");
        compare(child(member, "serverMemberActivityIcon").visible, true);
        compare(child(member, "avatarStatusIndicator").visible, false);
        compare(child(member, "serverMemberAvatar").opacity, 1);
        verify(Qt.colorEqual(child(member, "serverMemberName").color, Theme.textNormal));
        panel.destroy();
    }

    function test_serverMemberCustomRoleColourAndUniformOwnRow() {
        const own = {
            id: 1,
            displayName: "kwk",
            username: "kwk",
            avatarUrl: "",
            isYou: true,
            status: "online",
            inVoice: false,
            channelName: "",
            section: "Builders",
            roleId: 10,
            roleLabel: "Builders",
            roleColor: "#7db7ff"
        };
        directory.members = [own,
            {
                id: 2,
                displayName: "Bob",
                username: "bob",
                avatarUrl: "",
                isYou: false,
                status: "online",
                inVoice: false,
                channelName: "",
                section: "Online",
                roleId: 11,
                roleLabel: "Players",
                roleColor: "#f5c56c"
            },
            {
                id: 3,
                displayName: "Carol",
                username: "carol",
                avatarUrl: "",
                isYou: false,
                status: "offline",
                inVoice: false,
                channelName: "",
                section: "Offline",
                roleId: 11,
                roleLabel: "Players",
                roleColor: "#f5c56c"
            }
        ];
        const panel = load("ServerMembersPanel", {
            directory: directory,
            width: 240,
            height: 420
        }, testCase.Window.contentItem);
        const list = child(panel, "serverMembersList");
        tryVerify(() => list.itemAtIndex(2) !== null);
        mouseMove(panel, panel.width + 20, panel.height + 20);
        const self = list.itemAtIndex(0);
        const other = list.itemAtIndex(1);
        const offline = list.itemAtIndex(2);
        compare(child(self, "serverMembersSection").text, "Builders (1)");
        compare(child(other, "serverMembersSection").text, "Online (1)");
        compare(child(offline, "serverMembersSection").text, "Offline (1)");
        verify(Qt.colorEqual(child(self, "serverMemberName").color, "#7db7ff"));
        verify(Qt.colorEqual(child(other, "serverMemberName").color, "#f5c56c"));
        verify(Qt.colorEqual(child(self, "serverMemberBackground").color, Theme.bgCard));
        compare(child(self, "serverMemberName").font.weight, Font.DemiBold);
        compare(child(other, "serverMemberName").font.weight, Font.Normal);
        for (const member of [self, other, offline]) {
            compare(visualChild(member, "serverMemberRole"), null);
            verify(member.Accessible.name.indexOf(member.roleLabel) !== -1);
        }
        compare(findChild(self, "serverMemberDetail"), null);
        compare(child(self, "serverMemberBackground").height, Theme.headerHeight);
        compare(child(self, "serverMemberAvatar").width, Theme.space32);
        compare(child(self, "serverMemberName").mapToItem(panel, 0, 0).x, child(self, "serverMemberAvatar").mapToItem(panel, 0, 0).x + Theme.space32 + Theme.space8);
        verify(Qt.colorEqual(child(offline, "serverMemberName").color, "#f5c56c"));
        compare(child(offline, "serverMemberName").opacity, 0.55);
        compare(findChild(self, "serverMemberStatus"), null);

        directory.members = [Object.assign({}, own, {
                inVoice: true,
                channelName: "General",
                activity: {
                    voiceChannelId: 10,
                    streaming: false,
                    watching: false
                }
            })];
        tryCompare(list, "count", 1);
        tryVerify(() => list.itemAtIndex(0) !== null && findChild(list.itemAtIndex(0), "serverMemberDetail")?.text === "General");
        const voice = list.itemAtIndex(0);
        const icon = child(voice, "serverMemberActivityIcon");
        tryCompare(icon, "status", Image.Ready);
        compare(icon.visible, true);
        compare(icon.width, Theme.fontMd);
        compare(icon.height, Theme.fontMd);
        verify(String(icon.source).indexOf("volume.svg") !== -1);
        compare(child(voice, "serverMemberBackground").height, Theme.headerHeight);
        panel.destroy();
    }

    function test_serverMembersVirtualizeLongRostersAndAcceptASmallerUpdate() {
        const roster = [];
        for (let i = 0; i < 500; ++i)
            roster.push({
                id: i,
                displayName: "Member " + i,
                username: "user" + i,
                avatarUrl: "",
                isYou: false,
                inVoice: false,
                channelId: -1,
                channelName: "",
                section: "Members"
            });
        directory.members = roster;
        const panel = load("ServerMembersPanel", {
            directory: directory,
            width: 240,
            height: 500
        }, testCase.Window.contentItem);
        const list = child(panel, "serverMembersList");
        waitForRendering(panel);
        compare(list.count, 500);
        compare(list.boundsBehavior, Flickable.DragAndOvershootBounds);
        const scrollBar = child(list, "serverMembersScrollBar");
        verify(scrollBar.overflowing, "the long roster shows its scrollbar");
        const firstRow = list.itemAtIndex(0);
        const firstName = child(firstRow, "serverMemberName");
        const textRight = firstName.mapToItem(panel, firstName.width, 0).x;
        const barLeft = scrollBar.mapToItem(panel, 0, 0).x;
        verify(textRight + Theme.space8 <= barLeft,
               "member text keeps an eight-pixel gutter before the scrollbar");
        compare(list.itemAtIndex(499), null);
        list.positionViewAtIndex(499, ListView.End);
        tryVerify(() => list.itemAtIndex(499) !== null);
        compare(child(list.itemAtIndex(499), "serverMemberName").text, "Member 499");
        const scrolledY = list.contentY;
        const updated = roster.slice();
        updated[499] = Object.assign({}, roster[499], {
            displayName: "Updated member"
        });
        directory.members = updated;
        tryCompare(child(list.itemAtIndex(499), "serverMemberName"), "text", "Updated member");
        compare(list.contentY, scrolledY);
        panel.visible = false;
        tryCompare(list, "count", 0);
        tryVerify(() => findChild(list, "serverMemberRow") === null);
        directory.members = [roster[0]];
        compare(list.count, 0);
        panel.visible = true;
        tryCompare(list, "count", 1);
        list.positionViewAtBeginning();
        tryVerify(() => list.itemAtIndex(0) !== null);
        tryVerify(() => list.itemAtIndex(0) !== null && findChild(list.itemAtIndex(0), "serverMemberName")?.text === "Member 0");
        directory.members = [];
        tryCompare(list, "count", 0);
        directory.members = [Object.assign({}, roster[0], {
                displayName: "Returned member"
            })];
        tryCompare(list, "count", 1);
        tryVerify(() => list.itemAtIndex(0) !== null);
        tryVerify(() => list.itemAtIndex(0) !== null && findChild(list.itemAtIndex(0), "serverMemberName")?.text === "Returned member");
        panel.destroy();
    }

    function test_createServerSendsAndClearsFields() {
        const dialog = load("CreateServerDialog", {
            directory: directory
        });
        const name = child(dialog, "serverNameField");
        const description = child(dialog, "serverDescriptionField");
        const create = child(dialog, "createServerButton");

        compare(name.maximumLength, 64);
        compare(description.maximumLength, 256);
        name.text = "   ";
        compare(create.enabled, false);

        name.text = "  Team  ";
        description.text = "  Nightly build users  ";
        tryCompare(create, "enabled", true);
        dialog.accept();

        compare(directory.createServerCalls, 1);
        compare(directory.lastName, "  Team  ");
        compare(directory.lastDescription, "  Nightly build users  ");
        compare(name.text, "");
        compare(description.text, "");

        name.text = "stale draft";
        dialog.reject();
        compare(name.text, "");
        compare(directory.createServerCalls, 1);
        dialog.destroy();
    }

    function test_publicServerUsernameAndDiscovery() {
        const create = load("CreateServerDialog", {directory: directory});
        child(create, "serverNameField").text = "Public team";
        const username = child(create, "serverUsernameField");
        username.text = "ab";
        compare(child(create, "createServerButton").enabled, false);
        username.text = "@Team_42";
        compare(child(create, "createServerButton").enabled, true);
        create.accept();
        compare(directory.lastServerCall.username, "@Team_42");
        compare(username.text, "");
        create.destroy();

        const dialog = load("PublicServersDialog", {directory: directory});
        dialog.open();
        tryCompare(dialog, "opened", true);
        child(dialog, "publicServerQuery").text = "@team";
        child(dialog, "publicServerSearchButton").clicked();
        compare(directory.lastServerCall, {action: "search", query: "@team"});
        directory.publicServers = [{id: 42, name: "<b>Team</b>", username: "team", description: "", avatarUrl: "", memberCount: 3}];
        const list = child(dialog, "publicServerResults");
        tryCompare(list, "count", 1);
        waitForPolish(list);
        const join = child(list, "publicServerJoinButton");
        join.clicked();
        compare(directory.lastServerCall, {action: "join", serverId: 42});
        directory.discoveryBusy = true;
        compare(join.enabled, false);
        directory.discoveryBusy = false;
        directory.discoveryError = "This server is now private";
        compare(child(dialog, "publicServerError").text, directory.discoveryError);
        directory.publicServerJoined();
        tryCompare(dialog, "visible", false);
        dialog.destroy();
    }

    function test_publicSearchOpensFromJoinDialog() {
        const invite = load("JoinByInviteDialog", {directory: directory});
        invite.open();
        tryCompare(invite, "opened", true);
        mouseClick(child(invite, "findPublicServerButton"));
        const search = child(invite, "publicServersDialog");
        tryCompare(search, "opened", true);
        tryCompare(invite, "visible", false);
        verify(search.visible);
        search.close();
        tryCompare(search, "visible", false);
        invite.destroy();
    }

    function test_joinByInviteDiscoveryLabelFitsRussianText() {
        languageSettings.language = "ru";
        tryCompare(languageSettings, "language", "ru");
        const invite = load("JoinByInviteDialog", {directory: directory});
        invite.open();
        tryCompare(invite, "opened", true);
        const scroll = invite.contentItem;
        const findServer = child(invite, "findPublicServerButton");
        compare(findServer.text, "Найти общедоступный сервер по @имени");
        tryCompare(findServer.contentItem, "truncated", false);
        verify(findServer.width <= invite.contentItem.width);
        const heading = child(invite, "joinServerHeading");
        const entry = child(invite, "inviteEntry");
        const verifyInsets = () => {
            waitForPolish(testCase.Window.window);
            const contentBottom = scroll.y + scroll.height;
            const contentEnd = entry.mapToItem(scroll, 0, entry.height).y;
            const footerGap = invite.footer.y - contentBottom;
            verify(scroll.y <= Theme.space24, "dialog top content inset is compact");
            verify(heading.mapToItem(scroll, 0, 0).y <= Theme.space8,
                   "heading starts close to the scroll viewport top");
            verify(scroll.availableHeight >= entry.implicitHeight,
                   "the manual invite form fits without scrolling");
            verify(scroll.availableHeight - contentEnd <= Theme.space8,
                   "the form has no large blank area below its discovery button");
            verify(footerGap >= 0 && footerGap <= Theme.space24,
                   "the footer follows the content with a standard gap");
            verify(invite.height < 300, "the initial dialog uses compact content height");
        };
        verifyInsets();

        languageSettings.language = "en";
        tryCompare(findServer, "text", "Find a public server by @username");
        tryCompare(findServer.contentItem, "truncated", false);
        verifyInsets();
        languageSettings.language = "ru";
        tryCompare(findServer, "text", "Найти общедоступный сервер по @имени");
        tryCompare(findServer.contentItem, "truncated", false);
        verifyInsets();
        invite.destroy();
    }

    function test_createChannelPreservesSelectedKind() {
        const dialog = load("CreateChannelDialog", {
            directory: directory
        });
        const name = child(dialog, "channelNameField");
        const kind = child(dialog, "channelKindBox");
        const create = child(dialog, "createChannelButton");

        // Text comes first, by its name rather than the API's.
        compare(kind.currentIndex, 0);
        compare(kind.displayText, "Text");
        name.text = "general";
        tryCompare(create, "enabled", true);
        dialog.accept();
        compare(directory.lastKind, "text");

        name.text = "  planning  ";
        kind.currentIndex = 1;
        compare(kind.displayText, "Voice");
        tryCompare(create, "enabled", true);
        dialog.accept();

        compare(directory.createChannelCalls, 2);
        compare(directory.lastName, "  planning  ");
        compare(directory.lastKind, "voice");
        compare(name.text, "");
        dialog.destroy();
    }

    function test_inviteCodeOrSameOriginLinkIsAcceptedAndCleared() {
        const dialog = load("JoinByInviteDialog", {
            directory: directory
        });
        const code = child(dialog, "inviteCodeField");
        const join = child(dialog, "joinByInviteButton");
        dialog.open();
        tryCompare(dialog, "opened", true);

        code.text = "   ";
        compare(join.enabled, false);
        code.text = "abc-123";
        compare(join.enabled, false);
        code.text = "  aB3dE6gH  ";
        compare(directory.invitePreviewLoading, true);
        compare(join.enabled, false);
        compare(directory.acceptInviteCalls, 0);
        code.forceActiveFocus();
        keyClick(Qt.Key_Return);
        compare(directory.acceptInviteCalls, 0);
        directory.finishInvitePreview({
            serverName: "Team",
            memberCount: 42,
            onlineCount: 8
        });
        tryCompare(join, "enabled", true);
        compare(child(dialog, "inviteEntry").visible, false);
        compare(child(dialog, "invitePreviewCard").visible, true);
        dialog.accept();

        tryCompare(dialog, "visible", false);
        compare(directory.acceptInviteCalls, 1);
        compare(directory.lastInviteCode, "aB3dE6gH");
        compare(code.text, "");

        dialog.open();
        tryCompare(dialog, "opened", true);
        code.text = "https://foreign.example/invites/aB3dE6gH";
        compare(join.enabled, false);
        code.text = "https://api.driscord.test/invites/aB3dE6gH?token=ignored";
        compare(join.enabled, false);
        code.text = "  https://api.driscord.test/invites/aB3dE6gH  ";
        compare(join.enabled, false);
        directory.finishInvitePreview({
            serverName: "Team",
            memberCount: 42,
            onlineCount: 8
        });
        tryCompare(join, "enabled", true);
        dialog.accept();
        tryCompare(dialog, "visible", false);
        compare(directory.acceptInviteCalls, 2);
        compare(directory.lastInviteCode, "aB3dE6gH");
        compare(code.text, "");

        dialog.open();
        tryCompare(dialog, "opened", true);
        code.text = "Fresh123";
        dialog.close();
        tryCompare(dialog, "visible", false);
        compare(code.text, "");
        dialog.destroy();
    }

    function test_invitePreviewStartsBeforeTheOpeningAnimationAndKeepsItsSize() {
        const dialog = load("JoinByInviteDialog", { directory: directory });
        dialog.openFor("Ab12Cd34");
        compare(directory.invitePreviewLoading, true);
        compare(child(dialog, "invitePreviewLoading").visible, true);
        compare(child(dialog, "joinByInviteButton").enabled, false);
        tryCompare(dialog, "opened", true);
        waitForRendering(dialog.contentItem);
        const loadingHeight = dialog.height;
        verify(loadingHeight < 340);
        verify(dialog.contentItem.contentHeight <= dialog.contentItem.availableHeight,
               "the loading state fits in the preview viewport");
        directory.finishInvitePreview({
            serverName: "Team",
            serverDescription: "A long invitation description. ".repeat(60),
            memberCount: 42,
            onlineCount: 8
        });
        tryCompare(child(dialog, "invitePreviewCard"), "visible", true);
        waitForRendering(dialog.contentItem);
        compare(dialog.height, loadingHeight);
        compare(child(dialog, "inviteOnlineCount").text, "8 online");
        compare(child(dialog, "inviteMemberCount").text, "42 members");
        verify(dialog.contentItem.contentHeight > dialog.contentItem.availableHeight);
        compare(directory.acceptInviteCalls, 0);
        dialog.close();
        tryCompare(dialog, "visible", false);
        dialog.destroy();
    }

    function test_invitePreviewCardShowsSafeMetadataAndRequiresAcceptance() {
        const dialog = load("JoinByInviteDialog", {
            directory: directory
        });
        dialog.openFor("Ab12Cd34");
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "inviteEntry").visible, false);
        compare(child(dialog, "invitePreviewLoading").visible, true);
        compare(child(dialog, "joinByInviteButton").enabled, false);
        compare(directory.acceptInviteCalls, 0);
        directory.finishInvitePreview({
            serverName: "<b>Team & friends</b>",
            serverDescription: "<img src='https://untrusted.test/image'> Meet here after work.",
            greeting: "Welcome, <i>friends</i>",
            avatarUrl: "",
            memberCount: 42,
            onlineCount: 8
        });
        tryCompare(child(dialog, "invitePreviewCard"), "visible", true);
        waitForRendering(dialog.contentItem);
        verify(dialog.contentItem.contentHeight <= dialog.contentItem.availableHeight,
               "a normal preview fits without scrolling");
        const name = child(dialog, "inviteServerName");
        const description = child(dialog, "inviteServerDescription");
        compare(name.text, "<b>Team & friends</b>");
        compare(name.textFormat, Text.PlainText);
        compare(description.textFormat, Text.PlainText);
        compare(description.visible, true);
        compare(child(dialog, "inviteGreeting").visible, true);
        compare(child(dialog, "inviteGreeting").text, "Welcome, <i>friends</i>");
        compare(child(dialog, "inviteGreeting").textFormat, Text.PlainText);
        compare(child(dialog, "inviteServerIcon").avatarUrl, "");
        compare(child(dialog, "inviteServerIcon").displayName, name.text);
        compare(child(dialog, "inviteOnlineCount").text, "8 online");
        compare(child(dialog, "inviteMemberCount").text, "42 members");
        verify(name.width > 0 && name.width <= dialog.width);
        compare(child(dialog, "inviteCodeField").visible, false);
        compare(directory.acceptInviteCalls, 0);
        dialog.reject();
        tryCompare(dialog, "visible", false);
        compare(directory.acceptInviteCalls, 0);
        compare(directory.invitePreviewCode, "");
        compare(Object.keys(directory.invitePreview).length, 0);
        dialog.destroy();
    }

    function test_invitePreviewShowsCoverForTheCurrentLink() {
        const dialog = load("JoinByInviteDialog", {directory: directory});
        const coverUrl = uiTestHarness.makeImage(120, 40, "#386284").toString();
        try {
            dialog.openFor("Ab12Cd34");
            tryCompare(dialog, "opened", true);
            directory.finishInvitePreview({serverName: "Team", coverUrl: coverUrl, memberCount: 4, onlineCount: 2});
            const cover = child(dialog, "invitePreviewCover");
            tryCompare(cover, "status", Image.Ready);
            verify(cover.visible);
            compare(cover.source.toString(), coverUrl);
            compare(cover.fillMode, Image.PreserveAspectCrop);
        } finally {
            dialog.destroy();
        }
    }

    function test_inviteFailureContentFits_data() {
        const rows = [];
        for (const language of ["en", "ru"]) {
            for (const scale of [0.8, 1, 1.5]) {
                for (const size of [{tag: "desktop", width: 1100, height: 700},
                                    {tag: "minimum", width: 1061, height: 500},
                                    {tag: "compact", width: 390, height: 780}]) {
                    for (const fromLink of [false, true])
                        rows.push({tag: language + "-" + scale + "-" + size.tag + "-" + fromLink,
                                      language: language, scale: scale, width: size.width, height: size.height, fromLink: fromLink});
                }
            }
        }
        return rows;
    }

    function test_inviteFailureContentFits(data) {
        const window = testCase.Window.window;
        const oldWidth = window.width;
        const oldHeight = window.height;
        languageSettings.language = data.language;
        window.width = data.width;
        window.height = data.height;
        Theme.uiScale = data.scale;
        const dialog = load("JoinByInviteDialog", {directory: directory});
        const reason = data.language === "ru" ? "Лимит использований приглашения исчерпан"
                                               : "This invitation has no uses remaining";
        try {
            if (data.fromLink)
                dialog.openFor("Failure1");
            else
                dialog.open();
            tryCompare(dialog, "opened", true);
            if (!data.fromLink)
                child(dialog, "inviteCodeField").text = "Failure1";
            directory.finishInvitePreview({}, reason);
            const failure = child(dialog, "invitePreviewFailure");
            const error = child(dialog, "invitePreviewError");
            const retry = child(dialog, "retryInvitePreviewButton");
            const change = child(dialog, "changeInviteButton");
            tryCompare(failure, "visible", true);
            verify(waitForRendering(failure));
            const viewport = dialog.contentItem;
            verify(dialog.width <= window.width, "the complete dialog fits the current viewport");
            const verifyBounds = item => {
                let origin = item.mapToItem(viewport, 0, 0);
                const flick = viewport.contentItem;
                if (origin.y < 0 || origin.y + item.height > viewport.height) {
                    flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height,
                        flick.contentY + origin.y + item.height - viewport.height));
                    verify(waitForRendering(item));
                    origin = item.mapToItem(viewport, 0, 0);
                }
                verify(origin.x >= -1 && origin.x + item.width <= viewport.availableWidth + 1,
                       "complete failure content stays within the scroll viewport horizontally");
                verify(origin.y >= -1 && origin.y + item.height <= viewport.height + 1,
                       "normal scrolling reaches the full reason and recovery action above the footer");
            };
            verifyBounds(error);
            compare(error.text, reason);
            verify(error.contentWidth <= error.width + 1, "terminal reason wraps without clipping");
            const actions = data.fromLink ? [retry, change] : [retry];
            for (const action of actions) {
                verifyBounds(action);
                compare(action.contentItem.truncated, false, "complete recovery label is readable");
            }
            compare(child(dialog, "joinByInviteButton").enabled, false);
            retry.clicked();
            compare(directory.invitePreviewLoading, true);
            directory.finishInvitePreview({}, reason);
            if (data.fromLink) {
                change.clicked();
                compare(child(dialog, "inviteEntry").visible, true);
                compare(child(dialog, "inviteCodeField").text, "");
                compare(failure.visible, false);
            }
            compare(directory.acceptInviteCalls, 0);
        } finally {
            dialog.close();
            dialog.destroy();
            Theme.uiScale = 1;
            window.width = oldWidth;
            window.height = oldHeight;
        }
    }

    function test_invitePreviewFailureCanRetryOrReturnToManualInput() {
        const dialog = load("JoinByInviteDialog", {
            directory: directory
        });
        dialog.openFor("Ab12Cd34");
        tryCompare(dialog, "opened", true);
        directory.finishInvitePreview({}, "This invite is invalid or has expired.");
        tryCompare(child(dialog, "invitePreviewFailure"), "visible", true);
        compare(child(dialog, "joinByInviteButton").enabled, false);
        compare(directory.acceptInviteCalls, 0);
        child(dialog, "retryInvitePreviewButton").clicked();
        compare(directory.invitePreviewLoading, true);
        directory.finishInvitePreview({
            serverName: "Team",
            memberCount: 0,
            onlineCount: 0
        });
        tryCompare(child(dialog, "invitePreviewCard"), "visible", true);
        compare(child(dialog, "inviteServerDescription").visible, false);
        compare(child(dialog, "inviteOnlineCount").text, "0 online");
        compare(child(dialog, "inviteMemberCount").text, "0 members");
        dialog.reject();
        tryCompare(dialog, "visible", false);

        dialog.openFor("Ef56Gh78");
        tryCompare(dialog, "opened", true);
        directory.finishInvitePreview({}, "Couldn't load this invite. Please try again.");
        child(dialog, "changeInviteButton").clicked();
        compare(child(dialog, "inviteEntry").visible, true);
        compare(child(dialog, "invitePreviewFailure").visible, false);
        compare(child(dialog, "inviteCodeField").text, "");
        compare(directory.acceptInviteCalls, 0);
        dialog.close();
        tryCompare(dialog, "visible", false);
        dialog.destroy();
    }

    function test_closingALoadingInviteCannotRevealOrAcceptItsLatePreview() {
        const dialog = load("JoinByInviteDialog", {
            directory: directory
        });
        dialog.openFor("Ab12Cd34");
        tryCompare(dialog, "opened", true);
        verify(directory.invitePreviewLoading);
        dialog.reject();
        tryCompare(dialog, "visible", false);
        directory.finishInvitePreview({
            serverName: "Late server",
            memberCount: 42,
            onlineCount: 8
        });
        compare(dialog.visible, false);
        compare(directory.invitePreviewLoading, false);
        compare(Object.keys(directory.invitePreview).length, 0);
        compare(directory.acceptInviteCalls, 0);
        dialog.destroy();
    }

    function test_invitesConstrainedNavigationAndErrorAreReachable_data() {
        return [{tag: "minimum", w: 1061, h: 500}, {tag: "short-narrow-desktop", w: 950, h: 500},
            {tag: "compact", w: 390, h: 780}];
    }

    function test_invitesConstrainedNavigationAndErrorAreReachable(data) {
        const window = testCase.Window.window;
        const oldWidth = window.width, oldHeight = window.height;
        let dialog;
        try {
            window.width = data.w;
            window.height = data.h;
            languageSettings.language = "ru";
            Theme.uiScale = 1.5;
            directory.selectedServerId = 1;
            dialog = load("ServerSettingsDialog", {directory: directory, mobile: data.w < 500});
            dialog.openInvites();
            tryCompare(dialog, "opened", true);
            const tabs = child(dialog, "serverSettingsTabsViewport");
            const tab = child(dialog, "serverInvitesTab");
            tryVerify(() => {
                const point = tab.mapToItem(tabs, 0, 0);
                return point.x >= -1 && point.x + tab.width <= tabs.width + 1;
            });
            directory.inviteError = "Не удалось загрузить приглашения. Попробуйте ещё раз.";
            const error = child(dialog, "inviteErrorLabel");
            tryCompare(error, "truncated", false);
            tryVerify(() => error.height >= error.contentHeight);
            const panel = child(dialog, "serverSettingsInvitesPanel");
            panel.contentItem.contentY = 0;
            const refresh = child(panel, "reloadInvitesButton");
            const point = refresh.mapToItem(panel, 0, 0);
            verify(point.y >= -1 && point.y + refresh.height <= panel.height + 1,
                `Refresh at y=${point.y}, height=${refresh.height}, viewport=${panel.height}`);
        } finally {
            if (dialog) dialog.destroy();
            Theme.uiScale = 1;
            languageSettings.language = "en";
            window.width = oldWidth;
            window.height = oldHeight;
        }
    }

    function test_inviteCardRetryAndInactiveActions_data() {
        return [
            {tag: "loading", phase: "loading", reason: "", opens: true},
            {tag: "unavailable", phase: "unavailable", reason: "", opens: true},
            {tag: "invalid", phase: "invalid", reason: "invite_invalid", opens: false},
            {tag: "expired", phase: "invalid", reason: "invite_expired", opens: false},
            {tag: "exhausted", phase: "invalid", reason: "invite_exhausted", opens: false}
        ];
    }

    function test_inviteCardRetryAndInactiveActions(data) {
        directory.inviteCards = {Retry123: {state: data.phase, reason: data.reason, error: "Inactive invitation"}};
        const dialog = load("JoinByInviteDialog", {directory: directory});
        const card = load("InviteCard", {directory: directory, code: "Retry123"}, testCase.Window.contentItem);
        card.openRequested.connect(() => dialog.openFor("Retry123"));
        verify(waitForRendering(card));
        const button = child(card, "inviteCardButton");
        mouseClick(button);
        compare(directory.previewInviteCalls, data.opens ? 1 : 0);
        compare(directory.createInviteCalls, 0);
        compare(directory.acceptInviteCalls, 0);
        if (data.opens) {
            tryCompare(dialog, "opened", true);
            compare(directory.invitePreviewLoading, true);
            compare(child(dialog, "joinByInviteButton").enabled, false);
            directory.finishInvitePreview({serverName: "Retry target"});
            compare(child(dialog, "joinByInviteButton").enabled, true);
            compare(directory.acceptInviteCalls, 0);
        } else {
            compare(button.visible, false);
            compare(button.enabled, false);
            compare(dialog.visible, false);
        }
        card.destroy();
        dialog.destroy();
    }

    function test_inviteExpiredHistoryAndModalStyle_data() {
        return [
            {tag: "invalid", reason: "invite_invalid", error: "This invitation is invalid"},
            {tag: "expired", reason: "invite_expired", error: "This invitation has expired"},
            {tag: "exhausted", reason: "invite_exhausted", error: "This invitation has no uses remaining"}
        ];
    }

    function test_inviteExpiredHistoryAndModalStyle(data) {
        directory.inviteCards = {Expired1: {state: "invalid", reason: data.reason, error: data.error}};
        const card = load("InviteCard", {directory: directory, code: "Expired1"}, testCase.Window.contentItem);
        compare(child(card, "inviteCardServerName").text, "Server invitation");
        compare(child(card, "inviteCardDescription").text, data.error);
        compare(child(card, "inviteCardButton").visible, false);
        const dialog = load("JoinByInviteDialog", {directory: directory});
        dialog.openFor("Expired1");
        tryCompare(dialog, "opened", true);
        directory.finishInvitePreview({}, data.error);
        compare(child(dialog, "invitePreviewError").text, data.error);
        compare(child(dialog, "joinByInviteButton").enabled, false);
        compare(directory.acceptInviteCalls, 0);
        dialog.destroy();
        card.destroy();
    }

    function test_inviteOptionsAndUnlimitedHint() {
        directory.selectedServerId = 1;
        const panel = load("ServerInvitesPanel", {directory: directory, management: true, creationExpanded: true, width: 680, height: 650}, testCase.Window.contentItem);
        const lifetime = child(panel, "inviteLifetimeSelector");
        compare(lifetime.count, 9);
        compare(lifetime.currentIndex, 7);
        const limit = child(panel, "inviteMaxUsesField");
        const hint = child(panel, "inviteUnlimitedHint");
        verify(hint.visible);
        compare(directory.createInviteCalls, 0);
        limit.text = "0";
        compare(child(panel, "createInviteButton").enabled, false);
        child(panel, "createInviteButton").clicked();
        compare(directory.createInviteCalls, 0);
        verify(hint.visible);
        limit.text = "9".repeat(40000);
        compare(limit.text.length, 40000);
        verify(child(panel, "createInviteButton").enabled);
        limit.text = "9007199254740993";
        verify(child(panel, "createInviteButton").enabled);
        panel.destroy();
    }

    function test_inviteCreationIsExplicitAndCopiesCodeAndLink() {
        directory.selectedServerId = 1;
        const dialog = load("InviteUsersDialog", {
            directory: directory
        });
        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(directory.loadInvitesCalls, 0);
        compare(directory.createInviteCalls, 0);
        compare(child(dialog, "createdInviteDetails").visible, false);
        if (!child(dialog, "createInviteButton").visible) child(dialog, "newInviteButton").clicked();
        child(dialog, "createInviteButton").clicked();
        compare(directory.createInviteCalls, 1);
        tryCompare(child(dialog, "createdInviteDetails"), "visible", true);
        const code = child(dialog, "createdInviteCodeField");
        const link = child(dialog, "createdInviteLinkField");
        compare(code.text, "Fresh123");
        compare(code.readOnly, true);
        compare(link.text, "https://api.driscord.test/invites/Fresh123");
        compare(link.readOnly, true);
        child(dialog, "copyCreatedInviteCodeButton").clicked();
        compare(directory.copiedInviteText, "Fresh123");
        child(dialog, "copyCreatedInviteLinkButton").clicked();
        compare(directory.copiedInviteText, link.text);

        compare(child(dialog, "serverInvitesList").visible, false);
        compare(child(dialog, "inviteSearchField").visible, true);
        dialog.destroy();
    }

    function test_existingHistoryDoesNotImplyCreationOrSelection() {
        directory.selectedServerId = 1;
        directory.serverOwnInvites = {"1": "Saved123"};
        directory.ownInvites = {items: [{code: "Saved123"}]};
        const dialog = load("InviteUsersDialog", {directory: directory});
        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(directory.createInviteCalls, 0);
        compare(child(dialog, "createdInviteDetails").visible, false);
        child(dialog, "newInviteButton").clicked();
        verify(child(dialog, "createInviteButton").enabled);
        if (!child(dialog, "createInviteButton").visible) child(dialog, "newInviteButton").clicked();
        child(dialog, "createInviteButton").clicked();
        compare(directory.createInviteCalls, 1);
        compare(child(dialog, "createdInviteCodeField").text, "Fresh123");
        dialog.destroy();
    }

    function test_historyFailureRefreshNeverCreates() {
        directory.selectedServerId = 1;
        directory.autoOwnInviteReply = false;
        const dialog = load("InviteUsersDialog", {directory: directory});
        dialog.open();
        tryCompare(dialog, "opened", true);
        directory.finishOwnInvite("", "Failed to load your invite.");
        compare(child(dialog, "inviteErrorLabel").text, "Failed to load your invite.");
        child(dialog, "reloadInvitesButton").clicked();
        compare(directory.loadOwnInviteCalls, 2);
        compare(directory.createInviteCalls, 0);
        dialog.destroy();
    }

    function test_inviteOwnListWithoutManage() {
        directory.selectedServerId = 1;
        directory.canCreateSelectedInvite = false;
        directory.canManageSelectedInvites = false;
        directory.ownInvites = {items: [{code: "Saved123", creatorName: "Former <member>", creatorUsername: "former", status: "expired", canRevoke: true}]};
        const dialog = load("ServerSettingsDialog", {directory: directory});
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "serverInvitesList");
        tryCompare(list, "count", 1);
        tryVerify(() => list.itemAtIndex(0) !== null);
        const row = list.itemAtIndex(0);
        compare(child(row, "inviteCreatorLabel").textFormat, Text.PlainText);
        compare(child(dialog, "newInviteButton").visible, false);
        compare(child(dialog, "inviteTemplateButton").visible, false);
        compare(directory.loadInvitesCalls, 0);
        child(row, "selectInviteButton").clicked();
        verify(child(dialog, "revokeInviteButton").visible);
        child(dialog, "copyCreatedInviteCodeButton").clicked();
        compare(directory.copiedInviteText, "Saved123");
        child(dialog, "revokeInviteButton").clicked();
        tryCompare(list, "count", 0);
        compare(directory.deleteInviteCalls, 1);
        compare(dialog.canViewInvites, true);
        directory.canViewSelectedInvites = false;
        compare(child(dialog, "serverSettingsInvitesPanel").detailsCode, "");
        dialog.destroy();
    }

    function test_inviteTargetLossRequiresExplicitChoice() {
        directory.selectedServerId = 1;
        directory.inviteTargetOptions = [{id: 0, label: "On server"}, {id: 10, label: "<b>Voice</b>"}];
        const panel = load("ServerInvitesPanel", {directory: directory, creationExpanded: true, width: 360, height: 650}, testCase.Window.contentItem);
        const target = child(panel, "inviteTargetSelector");
        target.activated(1);
        compare(panel.draftTargetId, 10);
        directory.inviteTargetOptions = [{id: 0, label: "On server"}];
        compare(panel.draftTargetId, 10);
        compare(target.currentIndex, -1);
        verify(!child(panel, "createInviteButton").enabled);
        compare(directory.createInviteCalls, 0);
        target.activated(0);
        verify(child(panel, "createInviteButton").enabled);
        panel.destroy();
    }

    function test_inviteHistoryTruncatedNameTooltips_data() {
        const rows = [];
        for (const scale of [0.8, 1, 1.5]) {
            for (const size of [{tag: "desktop", width: 1100, height: 700}, {tag: "compact", width: 390, height: 780}]) {
                rows.push({tag: "creator-" + scale + "-" + size.tag, label: "inviteCreatorLabel", scale: scale, size: size,
                    expected: "Created by <b>Ada</b> <img src='https://example.invalid/name'> " + "Long name ".repeat(12) + " (@ada)"});
                rows.push({tag: "destination-" + scale + "-" + size.tag, label: "inviteTargetLabel", scale: scale, size: size,
                    expected: "<b>Voice</b> <img src='https://example.invalid/channel'>\n" + "Long channel ".repeat(12)});
            }
        }
        return rows;
    }

    function test_inviteHistoryTruncatedNameTooltips(data) {
        const window = testCase.Window.window;
        const oldWidth = window.width;
        const oldHeight = window.height;
        window.width = data.size.width;
        window.height = data.size.height;
        Theme.uiScale = data.scale;
        directory.selectedServerId = 1;
        directory.invites = [{code: "Tooltip1", creatorName: "<b>Ada</b> <img src='https://example.invalid/name'> " + "Long name ".repeat(12),
            creatorUsername: "ada", targetName: "<b>Voice</b> <img src='https://example.invalid/channel'>\n" + "Long channel ".repeat(12)}];
        const panel = load("ServerInvitesPanel", {directory: directory, management: true,
            x: 20, y: 20, width: Math.min(500, window.width - 40), height: window.height - 40}, testCase.Window.contentItem);
        try {
            const list = child(panel, "serverInvitesList");
            tryVerify(() => list.itemAtIndex(0) !== null);
            const row = list.itemAtIndex(0);
            const label = child(row, data.label);
            verify(waitForRendering(label));
            verify(label.truncated, "the fixture is actually elided at this scale");
            mouseMove(label, label.width / 2, label.height / 2);
            tryVerify(() => findChild(label, "inviteNameTooltip") !== null && findChild(label, "inviteNameTooltip").opened,
                5000, "hovering a truly elided history name reveals its complete text");
            const tip = child(label, "inviteNameTooltip");
            tryCompare(tip, "opened", true);
            const text = child(tip, "inviteNameTooltipText");
            compare(text.text, data.expected, "the full original label remains literal, including markup");
            compare(text.textFormat, Text.PlainText);
            verify(text.contentWidth <= text.width + 1, "long names wrap without horizontal clipping");
            const origin = tip.contentItem.mapToItem(testCase.Window.contentItem, 0, 0);
            verify(origin.x >= 0 && origin.x + tip.contentItem.width <= testCase.Window.window.width + 1);
            verify(origin.y >= 0 && origin.y + tip.contentItem.height <= testCase.Window.window.height + 1);
            mouseMove(panel, panel.width - 2, 2);
            tryCompare(tip, "visible", false);
            mouseClick(label, label.width / 2, label.height / 2);
            compare(panel.selectedInviteCode, "Tooltip1", "hover support preserves the underlying row click");
            compare(panel.detailsCode, "Tooltip1");
            verify(!list.visible);
            const revoke = child(panel, "revokeInviteButton");
            verify(waitForRendering(revoke));
            mouseClick(revoke);
            tryCompare(list, "count", 0);
            compare(directory.lastDeletedInviteCode, "Tooltip1");
        } finally {
            panel.destroy();
            Theme.uiScale = 1;
            window.width = oldWidth;
            window.height = oldHeight;
        }
    }

    function test_inviteHistoryMultilineTooltipReachability_data() {
        const rows = [];
        for (const size of [{tag: "minimum", width: 1061, height: 500}, {tag: "compact", width: 390, height: 780}]) {
            for (const label of ["inviteCreatorLabel", "inviteTargetLabel"])
                rows.push({tag: size.tag + "-" + label, size: size, label: label});
            rows.push({tag: size.tag + "-unbroken", size: size, label: "inviteCreatorLabel", unbroken: true});
        }
        return rows;
    }

    function test_inviteHistoryMultilineTooltipReachability(data) {
        const window = testCase.Window.window;
        const oldWidth = window.width;
        const oldHeight = window.height;
        window.width = data.size.width;
        window.height = data.size.height;
        Theme.uiScale = 1.5;
        const multiline = data.unbroken ? "a".repeat(64) : Array(32).fill("a").join("\n");
        const username = "b".repeat(32);
        const expected = data.label === "inviteCreatorLabel" ? "Created by " + multiline + " (@" + username + ")" : multiline;
        directory.selectedServerId = 1;
        directory.invites = [{code: "Multiline1", creatorName: multiline, creatorUsername: username, targetName: multiline}];
        const panel = load("ServerInvitesPanel", {directory: directory, management: true,
            x: Theme.space16, y: Theme.space16, width: window.width - 2 * Theme.space16,
            height: window.height - 2 * Theme.space16}, window.contentItem);
        try {
            const list = child(panel, "serverInvitesList");
            tryVerify(() => list.itemAtIndex(0) !== null);
            const row = list.itemAtIndex(0);
            const label = child(row, data.label);
            verify(waitForRendering(label));
            verify(label.truncated);
            mouseMove(label, label.width / 2, label.height / 2);
            const tip = child(label, "inviteNameTooltip");
            tryCompare(tip, "opened", true);
            const text = findChild(tip, "inviteNameTooltipText") || tip.contentItem;
            const scroll = findChild(tip, "inviteNameTooltipScroll");
            compare(text.text, expected);
            compare(text.textFormat, Text.PlainText);
            verify(text.contentHeight <= tip.contentItem.height + 1 || scroll !== null,
                "the complete valid multiline name needs a reachable scroll path when it exceeds the viewport");
            const start = label.mapToItem(window.contentItem, label.width / 2, label.height / 2);
            const end = tip.contentItem.mapToItem(window.contentItem, tip.contentItem.width / 2, tip.contentItem.height / 2);
            for (let step = 1; step <= 12; ++step) {
                mouseMove(window.contentItem, start.x + (end.x - start.x) * step / 12, start.y + (end.y - start.y) * step / 12);
                verify(tip.visible, "the popup stays reachable while moving from its label into the text");
            }
            const viewport = scroll || tip.contentItem;
            if (scroll && scroll.contentHeight > scroll.height) {
                const sourceY = list.contentY;
                mouseWheel(scroll, scroll.width / 2, scroll.height / 2, 0, -1200);
                tryVerify(() => scroll.atYEnd, 5000, "real wheel input reaches the final name line and creator username");
                compare(list.contentY, sourceY, "tooltip scrolling does not scroll its source history");
            }
            const lastLine = text.mapToItem(viewport, 0, text.contentHeight - text.font.pixelSize);
            verify(lastLine.y >= 0 && lastLine.y + text.font.pixelSize <= viewport.height + 1,
                "the final literal line, including the creator username, is rendered inside the scroll viewport");
            mouseMove(window.contentItem, window.width - 1, window.height - 1);
            tryCompare(tip, "visible", false);
            mouseClick(label, label.width / 2, label.height / 2);
            compare(panel.selectedInviteCode, "Multiline1");
            compare(panel.detailsCode, "Multiline1");
            verify(!list.visible);
            const revoke = child(panel, "revokeInviteButton");
            verify(waitForRendering(revoke));
            mouseClick(revoke);
            tryCompare(list, "count", 0);
        } finally {
            panel.destroy();
            Theme.uiScale = 1;
            window.width = oldWidth;
            window.height = oldHeight;
        }
    }

    function test_inviteHistoryNameTooltipDismissal() {
        directory.selectedServerId = 1;
        const record = {code: "Tooltip1", creatorName: "Ada", creatorUsername: "ada", targetName: "Voice destination with a fitting name"};
        directory.invites = [record];
        const panel = load("ServerInvitesPanel", {directory: directory, management: true,
            x: 20, y: 20, width: 600, height: 640}, testCase.Window.contentItem);
        try {
            const list = child(panel, "serverInvitesList");
            tryVerify(() => list.itemAtIndex(0) !== null);
            const row = list.itemAtIndex(0);
            for (const name of ["inviteCreatorLabel", "inviteTargetLabel"]) {
                const label = child(row, name);
                verify(waitForPolish(testCase.Window.window));
                compare(label.truncated, false);
                mouseMove(label, label.width / 2, label.height / 2);
                const tip = child(label, "inviteNameTooltip");
                compare(tip.visible, false, "fitting labels do not open a tooltip");
                mouseMove(panel, panel.width - 2, 2);
                panel.width = 200;
                tryCompare(label, "truncated", true);
                verify(waitForPolish(testCase.Window.window));
                mouseMove(label, label.width / 2, label.height / 2);
                tryCompare(tip, "opened", true, 5000, name);
                panel.width = 600;
                tryCompare(label, "truncated", false);
                tryCompare(tip, "visible", false, 5000, "resizing to fit dismisses the tooltip");
            }
            directory.invites = [Object.assign({}, record, {targetName: "Long voice channel ".repeat(20)})];
            const target = child(row, "inviteTargetLabel");
            tryCompare(target, "truncated", true);
            mouseMove(target, target.width / 2, target.height / 2);
            const tip = child(target, "inviteNameTooltip");
            tryCompare(tip, "opened", true);
            directory.invites = [Object.assign({}, record, {targetName: "Different long channel ".repeat(20)})];
            tryCompare(tip, "visible", false, 5000, "changed names dismiss stale hover text");
            mouseMove(panel, panel.width - 2, 2);
            mouseMove(target, target.width / 2, target.height / 2);
            tryCompare(tip, "opened", true);
            panel.visible = false;
            tryCompare(tip, "visible", false, 5000, "hidden history dismisses its tooltip");
            panel.visible = true;
            directory.invites = [Object.assign({}, record, {targetName: "Different long channel ".repeat(20)})]
                .concat(Array.from({length: 12}, (_, index) => ({code: "Scroll" + index})));
            verify(waitForRendering(list));
            mouseMove(panel, panel.width - 2, 2);
            mouseMove(target, target.width / 2, target.height / 2);
            tryCompare(tip, "opened", true);
            list.contentY = row.height + list.spacing;
            tryCompare(tip, "visible", false, 5000, "scrolling the hovered row away dismisses its popup");
            list.positionViewAtIndex(12, ListView.Beginning);
            tryVerify(() => list.itemAtIndex(12) !== null);
            directory.invites = [];
            tryCompare(list, "count", 0);
            tryVerify(() => findChild(testCase.Window.contentItem, "inviteNameTooltip") === null
                || !findChild(testCase.Window.contentItem, "inviteNameTooltip").visible,
                5000, "removing/recycling a history row leaves no visible tooltip");
        } finally {
            panel.destroy();
        }
    }

    function test_largeInviteValuesAndHistory() {
        directory.selectedServerId = 1;
        const rows = Array.from({length: 153}, (_, index) => ({code: "Inv" + String(index).padStart(5, "0"),
            creatorName: "<b>Long name</b> ".repeat(12), usesCount: "9007199254740993", maxUses: "9223372036854775808",
            status: index % 2 ? "expired" : "exhausted", targetName: "Unavailable voice channel", usageCountSince: "2026-10-12T00:00:00Z"}));
        directory.invites = rows;
        const panel = load("ServerInvitesPanel", {directory: directory, management: true, width: 600, height: 640}, testCase.Window.contentItem);
        const list = child(panel, "serverInvitesList");
        tryCompare(list, "count", 153);
        list.positionViewAtIndex(152, ListView.Contain);
        tryVerify(() => list.itemAtIndex(152) !== null);
        const last = list.itemAtIndex(152);
        compare(child(last, "inviteTargetLabel").text, "Unavailable voice channel");
        child(last, "selectInviteButton").clicked();
        compare(panel.selectedInviteCode, "Inv00152");
        compare(panel.detailsCode, "Inv00152");
        compare(child(panel, "inviteUsesLabel").text, "9007199254740993 / 9223372036854775808 uses");
        verify(child(panel, "inviteUsageSinceLabel").text.indexOf("earlier joins are not included") >= 0);
        child(panel, "copyCreatedInviteCodeButton").clicked();
        compare(directory.copiedInviteText, "Inv00152");
        directory.inviteBusy = true;
        directory.inviteBusy = false;
        directory.invites = rows.concat([{code: "New12345"}]);
        compare(panel.selectedInviteCode, "Inv00152");
        compare(directory.createInviteCalls, 0);
        panel.destroy();
    }

    function test_inviteListCopiesAndRevokesExistingCodes() {
        directory.selectedServerId = 1;
        directory.invites = [
            {
                code: "Older123",
                creatorId: 2,
                createdAt: "2026-10-11T12:00:00Z",
                link: "https://api.driscord.test/invites/Older123"
            },
            {
                code: "Other456",
                creatorId: 3,
                createdAt: "",
                link: "https://api.driscord.test/invites/Other456"
            }
        ];
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "serverInvitesList");
        tryVerify(() => list.itemAtIndex(0) !== null);
        tryVerify(() => list.itemAtIndex(1) !== null);
        const row = list.itemAtIndex(0);
        compare(child(row, "inviteCreatorLabel").text, "Created by Unknown user");
        compare(child(dialog, "createdInviteCodeField").text, "");
        compare(child(dialog, "copyCreatedInviteCodeButton").enabled, false);
        compare(findChild(row, "copyInviteCodeButton"), null);
        compare(findChild(row, "copyInviteLinkButton"), null);
        mouseClick(row, row.width / 2, 10);
        compare(child(dialog, "createdInviteDetails").visible, true);
        compare(child(dialog, "createdInviteCodeField").text, "Older123");
        verify(!list.visible);
        child(dialog, "copyCreatedInviteCodeButton").clicked();
        compare(directory.copiedInviteText, "Older123");
        child(dialog, "copyCreatedInviteLinkButton").clicked();
        compare(directory.copiedInviteText, "https://api.driscord.test/invites/Older123");
        const back = child(dialog, "inviteBackButton");
        verify(waitForRendering(back));
        mouseClick(back);
        tryVerify(() => list.visible && list.itemAtIndex(1) !== null);
        const other = child(list.itemAtIndex(1), "selectInviteButton");
        verify(waitForRendering(other));
        mouseClick(other);
        compare(child(dialog, "inviteCreatedAtLabel").visible, false);
        const revoke = child(dialog, "revokeInviteButton");
        verify(waitForRendering(revoke));
        mouseClick(revoke);
        compare(list.count, 1);
        tryVerify(() => list.visible && list.itemAtIndex(0) !== null);
        const remaining = child(list.itemAtIndex(0), "selectInviteButton");
        verify(waitForRendering(remaining));
        mouseClick(remaining);
        compare(child(dialog, "createdInviteCodeField").text, "Older123");
        verify(waitForRendering(revoke));
        mouseClick(revoke);
        compare(directory.deleteInviteCalls, 2);
        compare(directory.lastDeletedInviteCode, "Older123");
        tryCompare(list, "count", 0);
        compare(child(dialog, "createdInviteCodeField").text, "");
        compare(child(dialog, "copyCreatedInviteCodeButton").enabled, false);
        compare(directory.inviteBusy, false);
        compare(directory.inviteError, "");
        tryCompare(child(dialog, "serverInvitesEmpty"), "visible", true);
        dialog.destroy();
    }

    function test_inviteDetailsHaveTheirOwnViewportWhenWindowShrinks() {
        directory.selectedServerId = 1;
        directory.invites = Array.from({
            length: 12
        }, (_, index) => ({
                    code: "Invite" + index,
                    creatorId: 2,
                    createdAt: "2026-10-11T12:00:00Z",
                    link: "https://api.driscord.test/invites/Invite" + index
                }));
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "serverInvitesList");
        tryVerify(() => list.itemAtIndex(0) !== null);
        const row = list.itemAtIndex(0);
        compare(child(dialog, "createdInviteCodeField").text, "");
        list.contentY = Theme.space8;
        verify(row.y - list.contentY < 0);
        mouseClick(row, row.width / 2, Theme.space12);
        tryCompare(child(dialog, "createdInviteDetails"), "visible", true);
        dialog.height = Theme.dp(500);
        waitForPolish(dialog.contentItem);
        verify(waitForRendering(dialog.contentItem));
        verify(!list.visible);
        const link = child(dialog, "createdInviteLinkField");
        const content = dialog.contentItem;
        const top = link.mapToItem(content, 0, 0).y;
        verify(top >= 0 && top + link.height <= content.height, "the selected link stays inside the smaller viewport");
        mouseClick(child(dialog, "inviteBackButton"));
        tryCompare(list, "visible", true);
        dialog.destroy();
    }

    function test_inviteRowsAndViewportStayStableDuringUpdates() {
        directory.selectedServerId = 1;
        const invites = Array.from({
            length: 20
        }, (_, index) => ({
                    code: "Invite" + index,
                    creatorId: 2,
                    createdAt: "2026-10-11T12:00:00Z",
                    link: "https://api.driscord.test/invites/Invite" + index
                }));
        directory.invites = invites;
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "serverInvitesList");
        list.positionViewAtIndex(6, ListView.Beginning);
        tryVerify(() => list.itemAtIndex(6) !== null);
        waitForRendering(list);
        const retainedRow = list.itemAtIndex(6);
        const retainedRowHeight = retainedRow.height;
        const top = list.mapToItem(dialog.contentItem, 0, 0).y;
        const height = list.height;
        const scroll = list.contentY;
        const heading = child(dialog, "activeInvitesHeading");
        const refresh = child(dialog, "reloadInvitesButton");
        const headingY = heading.mapToItem(dialog.contentItem, 0, 0).y;
        const refreshY = refresh.mapToItem(dialog.contentItem, 0, 0).y;

        directory.inviteBusy = true;
        waitForRendering(list);
        compare(list.itemAtIndex(6), retainedRow);
        compare(retainedRow.height, retainedRowHeight);
        compare(list.mapToItem(dialog.contentItem, 0, 0).y, top);
        compare(list.height, height);
        compare(list.contentY, scroll);
        compare(heading.visible, true);
        compare(refresh.visible, true);
        compare(heading.mapToItem(dialog.contentItem, 0, 0).y, headingY);
        compare(refresh.mapToItem(dialog.contentItem, 0, 0).y, refreshY);
        directory.inviteBusy = false;
        directory.inviteError = "Failed to revoke the invite. Try again.";
        tryCompare(child(dialog, "inviteErrorLabel"), "visible", true);
        waitForRendering(list);
        compare(list.itemAtIndex(6), retainedRow);
        compare(retainedRow.height, retainedRowHeight);
        compare(list.contentY, scroll);
        compare(heading.visible, true);
        compare(refresh.visible, true);
        compare(refresh.mapToItem(dialog.contentItem, 0, 0).y, refreshY);

        directory.inviteError = "";
        directory.invites = invites.concat([
            {
                code: "Fresh123",
                creatorId: 2,
                createdAt: "2026-10-12T12:00:00Z",
                link: "https://api.driscord.test/invites/Fresh123"
            }
        ]);
        tryCompare(list, "count", 21);
        waitForRendering(list);
        compare(list.itemAtIndex(6), retainedRow);
        compare(list.contentY, scroll);
        directory.invites = invites;
        tryCompare(list, "count", 20);
        waitForRendering(list);
        compare(list.itemAtIndex(6), retainedRow);
        compare(list.contentY, scroll);
        compare(directory.createInviteCalls, 0);
        compare(directory.deleteInviteCalls, 0);
        dialog.destroy();
    }

    function test_inviteErrorsAndBusyStatePermitRetry() {
        directory.selectedServerId = 1;
        directory.nextInviteError = "Failed to load invites.";
        const dialog = load("ServerSettingsDialog", {
            directory: directory
        });
        dialog.openInvites();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "inviteErrorLabel").visible, true);
        compare(child(dialog, "inviteErrorLabel").text, "Failed to load invites.");
        compare(child(dialog, "serverInvitesEmpty").visible, false);
        child(dialog, "reloadInvitesButton").clicked();
        compare(directory.loadInvitesCalls, 2);
        compare(child(dialog, "inviteErrorLabel").visible, false);
        compare(child(dialog, "serverInvitesEmpty").visible, true);

        directory.inviteBusy = true;
        compare(child(dialog, "createInviteButton").enabled, false);
        compare(child(dialog, "reloadInvitesButton").enabled, true);
        const pendingOwnLoads = directory.loadOwnInviteCalls;
        const pendingListLoads = directory.loadInvitesCalls;
        child(dialog, "reloadInvitesButton").clicked();
        compare(directory.loadOwnInviteCalls, pendingOwnLoads);
        compare(directory.loadInvitesCalls, pendingListLoads);
        compare(child(dialog, "serverInvitesEmpty").text, "Loading invites...");
        directory.inviteBusy = false;
        directory.nextInviteError = "Failed to create invite.";
        if (!child(dialog, "createInviteButton").visible) child(dialog, "newInviteButton").clicked();
        child(dialog, "createInviteButton").clicked();
        compare(child(dialog, "inviteErrorLabel").text, "Failed to create invite.");
        compare(child(dialog, "createdInviteCodeField").text, "");
        if (!child(dialog, "createInviteButton").visible) child(dialog, "newInviteButton").clicked();
        child(dialog, "createInviteButton").clicked();
        compare(child(dialog, "inviteErrorLabel").visible, false);
        compare(child(dialog, "createdInviteCodeField").text, "Fresh123");
        compare(child(dialog, "newInviteButton").enabled, true);
        dialog.destroy();
    }

    function test_inviteDialogResetsAndClosesOnServerChange() {
        failOnWarning(/ServerInvitesPanel\.qml.*(Cannot assign|TypeError|ReferenceError)/);
        directory.selectedServerId = 1;
        const dialog = load("InviteUsersDialog", {
            directory: directory
        });
        dialog.open();
        tryCompare(dialog, "opened", true);
        if (!child(dialog, "createInviteButton").visible) child(dialog, "newInviteButton").clicked();
        child(dialog, "createInviteButton").clicked();
        dialog.close();
        tryCompare(dialog, "visible", false);
        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "createdInviteDetails").visible, true);
        compare(child(dialog, "createdInviteCodeField").text, "Fresh123");
        compare(directory.createInviteCalls, 1);
        directory.selectedServerId = 2;
        tryCompare(dialog, "visible", false);
        dialog.destroy();
    }

    function test_invitePeopleShowsCreationThatCompletesAfterReopening_data() {
        return [{tag: "reply after reopening", replyBeforeReopen: false},
                {tag: "reply while closed", replyBeforeReopen: true}];
    }

    function test_invitePeopleShowsCreationThatCompletesAfterReopening(data) {
        directory.selectedServerId = 1;
        const dialog = load("InviteUsersDialog", {directory: directory});
        dialog.open();
        tryCompare(dialog, "opened", true);
        // A sharing create is pending in the service; closing cancels DM work only.
        directory.inviteBusy = true;
        dialog.close();
        tryCompare(dialog, "visible", false);
        compare(directory.cancelUserInvitesCalls, 1);
        compare(directory.inviteBusy, true);
        if (data.replyBeforeReopen) {
            directory.createdInviteCode = "Fresh123";
            directory.inviteBusy = false;
        }
        dialog.open();
        tryCompare(dialog, "opened", true);
        if (!data.replyBeforeReopen) {
            compare(child(dialog, "createdInviteDetails").visible, false);
            // Only the direct-success projection proves this creation, not GET history.
            directory.createdInviteCode = "Fresh123";
            directory.inviteBusy = false;
        }
        tryCompare(child(dialog, "createdInviteCodeField"), "text", "Fresh123");
        compare(child(dialog, "createdInviteDetails").visible, true);
        child(dialog, "copyCreatedInviteCodeButton").clicked();
        compare(directory.copiedInviteText, "Fresh123");
        compare(directory.createInviteCalls, 0, "Opening, closing, and receiving the result never create again");
        dialog.destroy();
    }

    function test_inviteFollowDoesNotReplaceExplicitSelectionOnRefresh() {
        directory.selectedServerId = 1;
        directory.invites = [{code: "Older123"}, {code: "Fresh123"}];
        directory.createdInviteCode = "Fresh123";
        const panel = load("ServerInvitesPanel", {directory: directory, management: true,
            followCreatedInvite: true, width: 600, height: 640}, testCase.Window.contentItem);
        panel.restoreCreated();
        compare(panel.detailsCode, "Fresh123");
        child(panel, "inviteBackButton").clicked();
        const list = child(panel, "serverInvitesList");
        tryVerify(() => list.itemAtIndex(0) !== null);
        child(list.itemAtIndex(0), "selectInviteButton").clicked();
        compare(panel.detailsCode, "Older123");
        directory.inviteBusy = true;
        directory.inviteBusy = false;
        directory.invites = [{code: "Older123"}, {code: "Fresh123"}, {code: "Newest12"}];
        compare(panel.detailsCode, "Older123");
        child(panel, "copyCreatedInviteCodeButton").clicked();
        compare(directory.copiedInviteText, "Older123");
        // The service clears its proof on context reset before notifying selection.
        directory.createdInviteCode = "";
        directory.selectedServerId = 2;
        compare(panel.detailsCode, "");
        directory.canViewSelectedInvites = false;
        directory.createdInviteCode = "Other456";
        compare(panel.shownCreatedCode, "");
        compare(panel.detailsCode, "");
        compare(directory.createInviteCalls, 0);
        panel.destroy();
    }

    function test_inviteTemplateHasItsOwnEditorAndSaves() {
        const coverUrl = uiTestHarness.makeImage(120, 40, "#386284").toString();
        directory.selectedServerId = 1;
        directory.invites = [{code: "Saved123", status: "active"}];
        directory.inviteTemplate = {greeting: "Welcome", appearanceAccent: "#8C6BE5", coverUrl: coverUrl, hasCover: true};
        const panel = load("ServerInvitesPanel", {directory: directory, management: true, width: 360, height: 550}, testCase.Window.contentItem);
        try {
            const list = child(panel, "serverInvitesList");
            const editor = child(panel, "inviteAppearanceEditor");
            const action = child(panel, "inviteTemplateButton");
            verify(list.visible);
            verify(action.visible);
            verify(!editor.visible);
            mouseClick(action);
            tryCompare(editor, "visible", true);
            verify(!list.visible);
            verify(!child(panel, "createdInviteDetails").visible);
            verify(!child(panel, "inviteCreationForm").visible);
            const greeting = child(editor, "editInviteGreetingField");
            const cover = child(editor, "managedInviteCover");
            const save = child(editor, "saveInviteAppearanceButton");
            tryCompare(cover, "status", Image.Ready);
            compare(greeting.text, "Welcome");
            verify(!save.enabled);
            greeting.text = "Welcome everyone";
            mouseClick(save);
            compare(directory.inviteTemplate.greeting, "Welcome everyone");
            mouseClick(child(panel, "inviteBackButton"));
            tryCompare(list, "visible", true);
            verify(!editor.visible);
            tryVerify(() => list.itemAtIndex(0) !== null);
            mouseClick(child(list.itemAtIndex(0), "selectInviteButton"));
            verify(child(panel, "createdInviteDetails").visible);
            verify(!list.visible);
            verify(!editor.visible);
        } finally {
            panel.destroy();
        }
    }

    function test_inviteAppearancePreviewsAndSavesCatalogDecorations() {
        const previousCatalog = Theme.catalog;
        const catalog = application.appearance.catalog;
        const effect = catalog.profileEffects[0];
        const frame = catalog.profileFrames[0];
        const templateFont = catalog.displayNameStyles[0].font;
        Theme.catalog = Object.assign({}, catalog, {displayNameStyles: catalog.displayNameStyles.concat([
            {id: "plain-name", name: "Plain name", style: "solid", font: "default"}])});
        directory.selectedServerId = 1;
        directory.inviteTemplate = {greeting: "Welcome", appearanceAccent: "#8C6BE5"};
        directory.invites = [{code: "Saved123", status: "active"}];
        const panel = load("ServerInvitesPanel", {directory: directory, management: true, width: 860, height: 610},
                           testCase.Window.contentItem);
        function select(category, id) {
            child(panel, "inviteAppearanceTab-" + category).clicked();
            const grid = child(panel, "inviteAppearanceOptions");
            const optionName = "inviteAppearanceOption-" + id;
            tryVerify(() => visualChild(grid, optionName) !== null);
            const option = child(grid, optionName);
            compare(child(option, "appearanceOptionName").visible, id === "default");
            option.clicked();
        }
        try {
            child(panel, "inviteTemplateButton").clicked();
            const preview = child(panel, "inviteAppearancePreview");
            tryVerify(() => preview.item !== null);
            const save = child(panel, "saveInviteAppearanceButton");
            verify(!save.enabled);
            const font = child(panel, "editInviteFontCombo");
            const templateFontIndex = Theme.displayNameFontIds.indexOf(templateFont);
            const defaultIndex = Theme.displayNameFontIds.indexOf("default");
            verify(templateFontIndex > 0);
            verify(defaultIndex > 0);
            font.activated(templateFontIndex);
            compare(preview.item.fontDecoration.font, templateFont);
            compare(font.contentItem.text, Theme.displayNameFontPreview(templateFont).text);
            compare(directory.inviteTemplate.appearanceFont, undefined);
            select("effect", effect.id);
            select("frame", frame.id);
            compare(preview.item.effect.id, effect.id);
            compare(preview.item.frame.id, frame.id);
            compare(directory.inviteTemplate.appearanceEffect, undefined);
            compare(directory.inviteTemplate.appearanceFrame, undefined);
            verify(save.enabled);
            save.clicked();
            tryCompare(save, "enabled", false);
            compare(directory.inviteTemplate.appearanceEffect, effect.id);
            compare(directory.inviteTemplate.appearanceFrame, frame.id);
            compare(directory.inviteTemplate.appearanceFont, templateFont);

            select("frame", "default");
            compare(preview.item.frame, null);
            compare(preview.item.effect.id, effect.id);
            save.clicked();
            tryCompare(save, "enabled", false);
            compare(directory.inviteTemplate.appearanceEffect, effect.id);
            compare(directory.inviteTemplate.appearanceFrame, "");

            child(panel, "inviteBackButton").clicked();
            const list = child(panel, "serverInvitesList");
            tryVerify(() => list.itemAtIndex(0) !== null);
            child(list.itemAtIndex(0), "selectInviteButton").clicked();
            child(panel, "editInviteAppearanceButton").clicked();
            tryVerify(() => preview.item !== null);
            compare(font.currentIndex, 0);
            compare(preview.item.fontDecoration.font, templateFont);
            font.activated(defaultIndex);
            compare(preview.item.fontDecoration.font, "default");
            save.clicked();
            tryCompare(save, "enabled", false);
            compare(directory.invites[0].appearanceFont, "default");
            font.activated(0);
            compare(preview.item.fontDecoration.font, templateFont);
            save.clicked();
            tryCompare(save, "enabled", false);
            compare(directory.invites[0].appearanceFont, "");
            compare(directory.inviteTemplate.appearanceFont, templateFont);
        } finally {
            panel.destroy();
            Theme.catalog = previousCatalog;
        }
    }

    function test_inviteAppearanceKeepsItsLayoutWhileUpdating() {
        const oldCoverUrl = uiTestHarness.makeImage(120, 40, "#386284").toString();
        const newCoverUrl = uiTestHarness.makeImage(240, 80, "#B96955").toString();
        directory.selectedServerId = 1;
        directory.inviteTemplate = {greeting: "Welcome", appearanceAccent: "#8C6BE5",
            coverUrl: oldCoverUrl, hasCover: true};
        const panel = load("ServerInvitesPanel", {directory: directory, management: true, width: 417, height: 330},
                           testCase.Window.contentItem);
        try {
            child(panel, "inviteTemplateButton").clicked();
            const editor = child(panel, "inviteAppearanceEditor");
            const greeting = child(editor, "editInviteGreetingField");
            const preview = child(editor, "inviteAppearancePreview");
            const cover = child(editor, "managedInviteCover");
            const busy = child(editor, "inviteAppearanceBusyIndicator");
            tryCompare(cover, "status", Image.Ready);
            tryCompare(greeting, "text", "Welcome");
            const viewport = panel.contentItem;
            waitForRendering(panel);
            viewport.contentY = Math.min(40, viewport.contentHeight - viewport.height);
            const scrollPosition = viewport.contentY;
            verify(scrollPosition > 0);
            const fieldTop = greeting.mapToItem(panel, 0, 0).y;
            const previewTop = preview.mapToItem(panel, 0, 0).y;
            const previewHeight = preview.height;

            directory.inviteTemplateLoading = true;
            tryCompare(busy, "visible", true);
            compare(greeting.mapToItem(panel, 0, 0).y, fieldTop);
            compare(preview.mapToItem(panel, 0, 0).y, previewTop);
            compare(preview.height, previewHeight);
            compare(viewport.contentY, scrollPosition);
            compare(cover.source.toString(), oldCoverUrl);
            compare(cover.status, Image.Ready);

            directory.inviteTemplate = Object.assign({}, directory.inviteTemplate, {coverUrl: newCoverUrl});
            directory.inviteTemplateLoading = false;
            tryCompare(busy, "visible", false);
            tryCompare(cover, "status", Image.Ready);
            compare(cover.source.toString(), newCoverUrl);
            compare(greeting.text, "Welcome");
            compare(greeting.mapToItem(panel, 0, 0).y, fieldTop);
            compare(preview.mapToItem(panel, 0, 0).y, previewTop);
            compare(preview.height, previewHeight);
            compare(viewport.contentY, scrollPosition);
        } finally {
            panel.destroy();
        }
    }

    function test_invitePeopleIgnoresAmbiguousNewestHistory() {
        directory.selectedServerId = 1;
        const dialog = load("InviteUsersDialog", {directory: directory});
        dialog.open();
        tryCompare(dialog, "opened", true);
        directory.invites = [{code: "Newest12"}];
        directory.ownInviteCode = "Newest12";
        directory.inviteError = "Creation outcome is unknown";
        compare(child(dialog, "createdInviteDetails").visible, false);
        compare(directory.createInviteCalls, 0);
        dialog.close();
        tryCompare(dialog, "visible", false);
        compare(directory.cancelUserInvitesCalls, 1);
        dialog.destroy();
    }

    function test_invitePeopleOnlyCreatesSharesAndClosesWhenPermissionIsLost() {
        directory.selectedServerId = 1;
        directory.canInviteSelectedUsers = false;
        directory.canManageSelectedInvites = true;
        const dialog = load("InviteUsersDialog", {
            directory: directory
        });
        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(directory.loadInvitesCalls, 0);
        compare(child(dialog, "serverInvitesList").visible, false);
        compare(child(dialog, "reloadInvitesButton").visible, true);
        compare(child(dialog, "inviteSearchField").visible, false);
        if (!child(dialog, "createInviteButton").visible) child(dialog, "newInviteButton").clicked();
        child(dialog, "createInviteButton").clicked();
        compare(child(dialog, "createdInviteDetails").visible, true);
        directory.canCreateSelectedInvite = false;
        tryCompare(dialog, "visible", false);
        compare(child(dialog, "serverInvitesPanel").shownCreatedCode, "");
        dialog.destroy();
    }

    function test_inviteDialogSendsInvitationsByUsername() {
        directory.selectedServerId = 1;
        directory.canInviteSelectedUsers = true;
        directory.canCreateSelectedInvite = true;
        directory.users = [
            {
                id: 42,
                displayName: "Ada Lovelace",
                username: "ada",
                avatarUrl: ""
            },
            {
                id: 43,
                displayName: "Grace Hopper",
                username: "grace",
                avatarUrl: ""
            }
        ];
        const dialog = load("InviteUsersDialog", {
            directory: directory
        });
        dialog.open();
        tryCompare(dialog, "opened", true);
        const search = child(dialog, "inviteSearchField");
        const list = child(dialog, "inviteUsersList");
        compare(search.visible, true);
        compare(child(dialog, "newInviteButton").visible, true);
        tryCompare(list, "count", 2);
        search.text = "ada";
        tryCompare(list, "count", 1);
        const row = list.itemAtIndex(0);
        verify(row !== null);
        compare(row.color, Qt.color("transparent"), "a found user sits on the dialog's background, not on white");
        compare(child(row, "inviteUserButton").visible, true);
        compare(child(row, "inviteUserButton").text, "Invite");
        child(row, "inviteUserButton").clicked();
        compare(directory.lastInvitedUserId, 42);
        directory.users = [{ id: 42, displayName: "Ada Lovelace", username: "ada", avatarUrl: "", invitePending: true }];
        tryCompare(list, "count", 1);
        tryVerify(() => list.itemAtIndex(0) !== null
                  && child(list.itemAtIndex(0), "inviteUserButton").text === "Sending...");
        compare(child(list.itemAtIndex(0), "inviteUserButton").enabled, false);
        directory.users = [{ id: 42, displayName: "Ada Lovelace", username: "ada", avatarUrl: "", inviteSent: true }];
        tryVerify(() => list.itemAtIndex(0) !== null
                  && child(list.itemAtIndex(0), "inviteUserButton").text === "Sent");
        compare(child(list.itemAtIndex(0), "inviteUserButton").enabled, false);
        directory.canCreateSelectedInvite = false;
        directory.canInviteSelectedUsers = false;
        tryCompare(dialog, "visible", false);
        dialog.destroy();
    }

    function test_channelSettingsRenameTheChannel() {
        directory.canManageSelectedServer = true;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        const field = child(dialog, "channelSettingsNameField");
        const save = child(dialog, "saveChannelButton");
        compare(field.text, "Lounge");
        compare(save.enabled, false);
        field.text = " Lounge ";
        compare(save.enabled, false);
        field.text = "  Hangout ";
        tryCompare(save, "enabled", true);
        directory.canManageSelectedServer = false;
        compare(save.enabled, false);
        compare(field.enabled, false);
        dialog.accepted();
        compare(directory.lastRenamedChannelId, -1);
        directory.canManageSelectedServer = true;
        compare(save.enabled, true);
        save.clicked();
        compare(directory.lastRenamedChannelId, 10);
        compare(directory.lastName, "  Hangout ");
        dialog.destroy();
    }

    function test_channelAppearanceKeepsItsDraftWhenAnotherRoomChanges() {
        directory.canManageSelectedServer = true;
        const room = {id: 10, name: "Lounge", appearanceAccent: "#123456"};
        directory.voiceChannels = [room, {id: 20, name: "Other room"}];
        const dialog = load("ChannelSettingsDialog", {directory: directory});
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        const field = child(dialog, "appearanceAccentValue");
        compare(field.text, "#123456");
        field.text = "#ABCDEF";
        directory.voiceChannels = [room, {id: 20, name: "Renamed room"}];
        compare(field.text, "#ABCDEF");
        field.accepted();
        compare(directory.lastServerCall.action, "channelAppearanceAccent");
        compare(directory.lastServerCall.channelId, 10);
        compare(directory.lastServerCall.accent, "#ABCDEF");
        dialog.destroy();
    }

    function test_channelSettingsMediaTabEditsAVoiceChannelsLimits() {
        directory.canManageSelectedServer = true;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge",
                media: {
                    voiceBitrate: 64,
                    streamAudioBitrate: 64,
                    streamMaxBitrate: 8000,
                    streamMaxHeight: 1080,
                    streamMaxFps: 60
                }
            }
        ];
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        const tab = child(dialog, "channelMediaTab");
        const save = child(dialog, "saveChannelButton");
        verify(tab.visible);
        compare(save.enabled, false);
        tab.clicked();
        compare(dialog.currentPage, 2);
        verify(child(dialog, "channelMediaPage").visible);
        const voice = child(dialog, "channelVoiceBitrateBox");
        const sound = child(dialog, "channelStreamAudioBitrateBox");
        const audioOptions = [32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384].map(value => value + " kbit/s");
        compare(voice.currentText, "64 kbit/s");
        compare(voice.count, 12);
        compare(voice.model, audioOptions);
        compare(sound.model, audioOptions);
        compare(sound.currentText, "64 kbit/s");
        compare(child(dialog, "channelStreamMaxBitrateBox").currentText, "8 Mbit/s");
        compare(child(dialog, "channelStreamMaxHeightBox").currentText, "1080p");
        compare(child(dialog, "channelStreamMaxFpsBox").currentText, "60 FPS");
        compare(save.visible, true);
        compare(save.enabled, false);

        compare(voice.model[voice.model.length - 1], "384 kbit/s");
        voice.currentIndex = voice.model.length - 1;
        voice.activated(voice.currentIndex);
        compare(dialog.voiceBitrate, 384);
        tryCompare(save, "enabled", true);
        const fps = child(dialog, "channelStreamMaxFpsBox");
        fps.currentIndex = 0;
        fps.activated(0);
        const height = child(dialog, "channelStreamMaxHeightBox");
        height.currentIndex = 4;
        height.activated(4);
        const ceiling = child(dialog, "channelStreamMaxBitrateBox");
        ceiling.currentIndex = 0;
        ceiling.activated(0);
        compare(sound.model[sound.model.length - 1], "384 kbit/s");
        sound.currentIndex = sound.model.length - 1;
        sound.activated(sound.currentIndex);
        save.clicked();
        compare(directory.lastMediaChannelId, 10);
        compare(directory.lastChannelMedia, {
            voiceBitrate: 384,
            streamAudioBitrate: 384,
            streamMaxBitrate: 0,
            streamMaxHeight: 720,
            streamMaxFps: 0
        });
        dialog.destroy();
    }

    function test_channelSettingsMediaTabPreservesLegacyVoiceBitrateWhenSavingOtherMedia() {
        directory.canManageSelectedServer = true;
        directory.voiceChannels = [{
            id: 10,
            name: "Lounge",
            media: {
                voiceBitrate: 24,
                streamAudioBitrate: 64,
                streamMaxBitrate: 8000,
                streamMaxHeight: 1080,
                streamMaxFps: 60
            }
        }];
        const dialog = load("ChannelSettingsDialog", {directory: directory});
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        child(dialog, "channelMediaTab").clicked();
        const voice = child(dialog, "channelVoiceBitrateBox");
        compare(voice.currentText, "24 kbit/s");
        compare(voice.count, 13);
        verify(voice.model.indexOf("24 kbit/s") >= 0);
        compare(dialog.voiceBitrate, 24);

        const save = child(dialog, "saveChannelButton");
        voice.currentIndex = voice.model.indexOf("64 kbit/s");
        voice.activated(voice.currentIndex);
        compare(dialog.voiceBitrate, 64);
        voice.currentIndex = voice.model.indexOf("24 kbit/s");
        voice.activated(voice.currentIndex);
        compare(dialog.voiceBitrate, 24);
        compare(save.enabled, false);
        const sound = child(dialog, "channelStreamAudioBitrateBox");
        sound.currentIndex = sound.model.indexOf("96 kbit/s");
        sound.activated(sound.currentIndex);
        tryCompare(save, "enabled", true);
        save.clicked();
        compare(directory.lastMediaChannelId, 10);
        compare(directory.lastChannelMedia, {
            voiceBitrate: 24,
            streamAudioBitrate: 96,
            streamMaxBitrate: 8000,
            streamMaxHeight: 1080,
            streamMaxFps: 60
        });
        dialog.destroy();
    }

    function test_channelSettingsChangesRoomRegionAndResetsItToAuto() {
        directory.canManageSelectedServer = true;
        directory.voiceChannels = [{id: 10, name: "Lounge"}];
        directory.channelVoiceRegions = {"10": "jp"};
        directory.voiceRegionsLoading = true;
        const dialog = load("ChannelSettingsDialog", {directory: directory});
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        child(dialog, "channelMediaTab").clicked();
        const region = child(dialog, "channelVoiceRegionBox");
        const status = child(dialog, "channelVoiceRegionStatus");
        const save = child(dialog, "saveChannelButton");
        verify(region.visible);
        compare(region.currentText, "JP");
        compare(region.enabled, false);
        compare(status.text, "Loading voice regions...");
        compare(save.enabled, false);

        directory.voiceRegionOptions = [{value: "cz", label: "Czechia"}, {value: "ru", label: "Russia"}];
        directory.voiceRegionsAvailable = true;
        directory.voiceRegionsLoading = false;
        tryCompare(region, "enabled", true);
        compare(region.currentText, "JP (unavailable)");
        compare(save.enabled, false);
        region.activated(region.indexOfValue("ru"));
        compare(region.currentText, "Russia");
        const bitrate = child(dialog, "channelVoiceBitrateBox");
        bitrate.activated(bitrate.model.indexOf("96 kbit/s"));
        tryCompare(save, "enabled", true);
        save.clicked();
        compare(directory.channelSettingsWriteCount, 1);
        compare(directory.lastChannelVoiceRegion, "ru");
        compare(directory.lastChannelMedia.voiceBitrate, 96);
        tryCompare(dialog, "visible", false);

        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        child(dialog, "channelMediaTab").clicked();
        compare(region.currentText, "Russia");
        region.activated(region.indexOfValue(""));
        compare(region.currentText, "Auto");
        tryCompare(save, "enabled", true);
        save.clicked();
        compare(directory.channelSettingsWriteCount, 2);
        compare(directory.lastChannelVoiceRegion, "");
        compare(directory.lastChannelMedia, {});
        dialog.destroy();
    }

    function test_channelSettingsDialogFitsPortraitAndLandscapeWindow() {
        directory.canManageSelectedServer = true;
        directory.canEditSelectedChannelOverwrites = false;
        directory.voiceChannels = [{
            id: 10,
            name: "Lounge",
            media: {
                voiceBitrate: 64,
                streamAudioBitrate: 128,
                streamMaxBitrate: 8000,
                streamMaxHeight: 1080,
                streamMaxFps: 60
            }
        }];
        const window = testCase.Window.window;
        const originalWidth = window.width;
        const originalHeight = window.height;
        const fitsInWindow = item => {
            const position = item.mapToItem(window.contentItem, 0, 0);
            return position.x >= 0 && position.y >= 0
                && position.x + item.width <= window.width
                && position.y + item.height <= window.height;
        };

        try {
            for (const size of [{width: 320, height: 640}, {width: 360, height: 640},
                                {width: 640, height: 320}, {width: 640, height: 360}]) {
                window.width = size.width;
                window.height = size.height;
                const dialog = load("ChannelSettingsDialog", {directory: directory});
                dialog.openFor(10, "Lounge");
                try {
                    tryCompare(dialog, "opened", true);
                    child(dialog, "channelMediaTab").clicked();
                    waitForPolish(window);
                    compare(dialog.width, Math.min(460, size.width - Theme.space16));
                    compare(dialog.height, Math.min(Theme.dp(660), size.height - Theme.space16));
                    verify(fitsInWindow(dialog.background), "dialog background must stay within the viewport");

                    const voice = child(dialog, "channelVoiceBitrateBox");
                    const fps = child(dialog, "channelStreamMaxFpsBox");
                    const cancel = child(dialog, "closeChannelSettingsButton");
                    const save = child(dialog, "saveChannelButton");
                    verify(voice.visible && fitsInWindow(voice), "voice bitrate control must remain visible");
                    verify(cancel.visible && fitsInWindow(cancel), "Cancel must remain fully inside the viewport");
                    verify(save.visible && fitsInWindow(save), "Save must remain fully inside the viewport");

                    const page = child(dialog, "channelMediaPage");
                    const scroll = page.contentItem;
                    const footerTop = dialog.footer.mapToItem(window.contentItem, 0, 0).y;
                    const pagePosition = page.mapToItem(window.contentItem, 0, 0);
                    verify(pagePosition.y + page.height <= footerTop,
                           "the media viewport must end before the fixed footer");
                    const bar = child(page, "channelMediaScrollBar");
                    if (bar.overflowing) {
                        const barPosition = bar.mapToItem(window.contentItem, 0, 0);
                        const voicePosition = voice.mapToItem(window.contentItem, 0, 0);
                        verify(barPosition.x >= voicePosition.x + voice.width,
                               "the scrollbar must sit beside the media controls");
                        compare(bar.height, page.availableHeight);
                    }
                    if (size.width > size.height) {
                        verify(scroll.contentHeight > scroll.height,
                               "landscape media settings must scroll instead of clipping lower controls");
                        scroll.contentY = Math.min(fps.mapToItem(scroll.contentItem, 0, 0).y, scroll.contentHeight - scroll.height);
                        tryVerify(() => {
                            const position = fps.mapToItem(window.contentItem, 0, 0);
                            return position.y >= pagePosition.y
                                && position.y + fps.height <= pagePosition.y + page.height
                                && position.y + fps.height <= footerTop;
                        });
                        verify(fitsInWindow(fps), "scrolling must bring the FPS control fully into view");
                    }
                    scroll.contentY = scroll.contentHeight - scroll.height;
                    const region = child(dialog, "channelVoiceRegionBox");
                    tryVerify(() => {
                        const position = region.mapToItem(window.contentItem, 0, 0);
                        return position.y >= pagePosition.y && position.y + region.height <= footerTop;
                    });
                    verify(fitsInWindow(region), "scrolling must bring the room region control fully into view");
                } finally {
                    dialog.destroy();
                }
            }
        } finally {
            window.width = originalWidth;
            window.height = originalHeight;
        }
    }

    function test_channelVoiceBitratePopupFitsMinimumWindowHeightAndSelects384() {
        directory.canManageSelectedServer = true;
        directory.voiceChannels = [{
            id: 10,
            name: "Lounge",
            media: {
                voiceBitrate: 64,
                streamAudioBitrate: 128,
                streamMaxBitrate: 8000,
                streamMaxHeight: 1080,
                streamMaxFps: 60
            }
        }];
        const dialog = load("ChannelSettingsDialog", {directory: directory});
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        child(dialog, "channelMediaTab").clicked();
        const voice = child(dialog, "channelVoiceBitrateBox");
        compare(voice.currentText, "64 kbit/s");

        const window = testCase.Window.window;
        const originalWidth = window.width;
        const originalHeight = window.height;
        try {
            window.width = 800;
            window.height = 500;
            const beforePolish = voice.mapToItem(window.contentItem, 0, 0);
            waitForPolish(window);
            const afterPolish = voice.mapToItem(window.contentItem, 0, 0);
            console.info("Channel popup resize 800x500 before=" + beforePolish + " settled=" + afterPolish);
            mouseClick(voice, voice.width / 2, voice.height / 2);
            tryCompare(voice.popup, "opened", true);
            compare(voice.count, 12);
            const list = voice.popup.contentItem;
            const popupTop = list.mapToItem(testCase.Window.contentItem, 0, 0).y - voice.popup.padding;
            verify(popupTop >= 0);
            verify(popupTop + voice.popup.height <= window.height);
            list.positionViewAtIndex(0, ListView.Beginning);
            const first = list.itemAtIndex(0);
            verify(first !== null);
            list.positionViewAtIndex(voice.count - 1, ListView.End);
            const last = list.itemAtIndex(voice.count - 1);
            verify(last !== null);
            const lastInList = last.mapToItem(list, 0, 0);
            verify(lastInList.y >= 0);
            verify(lastInList.y + last.height <= list.height);
            const lastPosition = last.mapToItem(testCase.Window.contentItem, 0, 0);
            verify(lastPosition.y >= popupTop);
            verify(lastPosition.y + last.height <= window.height);
            mouseClick(last);
            tryCompare(voice, "currentText", "384 kbit/s");
            compare(dialog.voiceBitrate, 384);
        } finally {
            window.width = originalWidth;
            window.height = originalHeight;
            dialog.destroy();
        }
    }

    function test_channelVoiceBitratePopupCanTouchScrollAtShortLandscapeHeight() {
        directory.canManageSelectedServer = true;
        directory.voiceChannels = [{
            id: 10,
            name: "Lounge",
            media: {
                voiceBitrate: 64,
                streamAudioBitrate: 128,
                streamMaxBitrate: 8000,
                streamMaxHeight: 1080,
                streamMaxFps: 60
            }
        }];
        const dialog = load("ChannelSettingsDialog", {directory: directory});
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        child(dialog, "channelMediaTab").clicked();
        const voice = child(dialog, "channelVoiceBitrateBox");
        const window = testCase.Window.window;
        const originalWidth = window.width;
        const originalHeight = window.height;
        try {
            window.width = 640;
            window.height = 360;
            const beforePolish = voice.mapToItem(window.contentItem, 0, 0);
            waitForPolish(window);
            const afterPolish = voice.mapToItem(window.contentItem, 0, 0);
            console.info("Channel popup resize 640x360 before=" + beforePolish + " settled=" + afterPolish);
            mouseClick(voice, voice.width / 2, voice.height / 2);
            tryCompare(voice.popup, "opened", true);
            const list = voice.popup.contentItem;
            verify(list.contentHeight > list.height,
                   "The 12 voice presets must scroll in the 360 px landscape viewport");
            const lastIndex = voice.count - 1;
            for (let attempt = 0; attempt < 4; ++attempt) {
                const last = list.itemAtIndex(lastIndex);
                if (last && last.mapToItem(list, 0, 0).y + last.height <= list.height)
                    break;
                const touch = touchEvent(list);
                touch.press(0, list, list.width / 2, list.height - 12).commit();
                // Cross the drag threshold before moving the grabbed list.
                touch.move(0, list, list.width / 2, list.height / 2).commit();
                touch.move(0, list, list.width / 2, 12).commit();
                touch.release(0, list, list.width / 2, 12).commit();
            }
            tryVerify(() => {
                const last = list.itemAtIndex(lastIndex);
                if (!last)
                    return false;
                const position = last.mapToItem(list, 0, 0);
                return position.y >= 0 && position.y + last.height <= list.height;
            });
            tryCompare(list, "moving", false);
            const last = list.itemAtIndex(lastIndex);
            const lastPosition = last.mapToItem(list, 0, 0);
            const touch = touchEvent(list);
            touch.press(0, list, lastPosition.x + last.width / 2, lastPosition.y + last.height / 2).commit();
            touch.release(0, list, lastPosition.x + last.width / 2, lastPosition.y + last.height / 2).commit();
            tryCompare(voice, "currentText", "384 kbit/s");
            compare(dialog.voiceBitrate, 384);
        } finally {
            window.width = originalWidth;
            window.height = originalHeight;
            dialog.destroy();
        }
    }

    function test_channelSettingsMediaTabIsOnlyForVoiceChannelsAndManagers() {
        directory.canManageSelectedServer = true;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        dialog.openFor(11, "text");
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "channelMediaTab").visible, false);
        dialog.close();
        tryCompare(dialog, "visible", false);
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        const tab = child(dialog, "channelMediaTab");
        verify(tab.visible);
        compare(dialog.voiceBitrate, 64);
        compare(dialog.streamAudioBitrate, 128);
        tab.clicked();
        directory.canManageSelectedServer = false;
        compare(tab.visible, false);
        compare(dialog.currentPage, 0);
        dialog.destroy();
    }

    function test_channelSettingsTabsKeepTheDraftAndResetOnReopen() {
        directory.canManageSelectedServer = true;
        directory.canEditSelectedChannelOverwrites = true;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            },
            {
                id: 11,
                name: "Games"
            }
        ];
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        const field = child(dialog, "channelSettingsNameField");
        const generalTab = child(dialog, "channelGeneralTab");
        const permissionsTab = child(dialog, "channelPermissionsTab");
        const save = child(dialog, "saveChannelButton");
        compare(dialog.currentPage, 0);
        verify(child(dialog, "channelGeneralPage").visible);
        compare(child(dialog, "channelPermissionsPage").visible, false);
        compare(generalTab.variant, "neutral");
        compare(permissionsTab.variant, "secondary");
        field.text = "Hangout";
        verify(save.enabled);

        permissionsTab.clicked();
        compare(dialog.currentPage, 1);
        compare(child(dialog, "channelGeneralPage").visible, false);
        verify(child(dialog, "channelPermissionsPage").visible);
        compare(generalTab.variant, "secondary");
        compare(permissionsTab.variant, "neutral");
        compare(save.visible, false);
        dialog.accepted();
        compare(directory.lastRenamedChannelId, -1);
        generalTab.clicked();
        compare(field.text, "Hangout");
        verify(save.enabled);

        permissionsTab.clicked();
        child(dialog, "closeChannelSettingsButton").clicked();
        tryCompare(dialog, "visible", false);
        dialog.openFor(11, "Games");
        tryCompare(dialog, "opened", true);
        compare(dialog.currentPage, 0);
        compare(field.text, "Games");
        verify(child(dialog, "channelGeneralPage").visible);
        verify(save.visible);
        compare(save.enabled, false);
        compare(directory.lastRenamedChannelId, -1);
        dialog.destroy();
    }

    function test_channelSettingsAllowPermissionsOnlyManagers() {
        directory.selectedServerId = 1;
        directory.canManageSelectedServer = false;
        directory.canEditSelectedChannelOverwrites = true;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        const list = load("ChannelList", {
            session: session,
            width: 240,
            height: 200
        }, testCase.Window.contentItem);
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        list.channelSettingsRequested.connect((id, name) => dialog.openFor(id, name));
        const row = child(list, "voiceChannelRow");
        const settings = child(list, "channelSettingsButton");
        mouseMove(row, row.width / 2, row.height / 2);
        tryCompare(settings, "visible", true);
        settings.clicked();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "channelSettingsNameField").enabled, false);
        compare(child(dialog, "deleteChannelButton").visible, false);
        const permissionsTab = child(dialog, "channelPermissionsTab");
        verify(permissionsTab.visible);
        permissionsTab.clicked();
        verify(child(dialog, "channelPermissionsPage").visible);
        dialog.close();
        tryCompare(dialog, "visible", false);
        directory.canEditSelectedChannelOverwrites = false;
        compare(settings.visible, false);
        dialog.destroy();
        list.destroy();
    }

    function test_channelSettingsRespondToPermissionRevocation() {
        directory.canManageSelectedServer = true;
        directory.canEditSelectedChannelOverwrites = true;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        const permissionsTab = child(dialog, "channelPermissionsTab");
        permissionsTab.clicked();
        directory.canEditSelectedChannelOverwrites = false;
        compare(dialog.currentPage, 0);
        compare(permissionsTab.visible, false);
        verify(child(dialog, "channelGeneralPage").visible);

        const remove = child(dialog, "deleteChannelButton");
        const confirmation = child(dialog, "deleteChannelConfirmation");
        const confirm = child(confirmation, "confirmDeleteChannelButton");
        remove.clicked();
        tryCompare(confirmation, "opened", true);
        directory.canManageSelectedServer = false;
        tryCompare(confirmation, "visible", false);
        compare(remove.visible, false);
        compare(confirm.enabled, false);
        compare(child(dialog, "channelSettingsNameField").enabled, false);
        confirmation.accepted();
        compare(directory.deleteChannelCalls, 0);
        dialog.destroy();
    }

    function test_channelDeletionRequiresConfirmationAndKeepsTheOriginalName() {
        directory.canManageSelectedServer = true;
        const originalName = "<b>Lounge</b>";
        directory.voiceChannels = [
            {
                id: 10,
                name: originalName
            }
        ];
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        dialog.openFor(10, originalName);
        tryCompare(dialog, "opened", true);
        child(dialog, "channelSettingsNameField").text = "Unsaved rename";
        const remove = child(dialog, "deleteChannelButton");
        const confirmation = child(dialog, "deleteChannelConfirmation");
        remove.clicked();
        tryCompare(confirmation, "opened", true);
        const message = child(confirmation, "deleteChannelConfirmationText");
        compare(message.textFormat, Text.PlainText);
        verify(message.text.indexOf(originalName) !== -1);
        compare(message.text.indexOf("Unsaved rename"), -1);
        compare(directory.deleteChannelCalls, 0);
        confirmation.reject();
        tryCompare(confirmation, "visible", false);
        compare(directory.deleteChannelCalls, 0);
        verify(dialog.opened);

        remove.clicked();
        tryCompare(confirmation, "opened", true);
        child(confirmation, "confirmDeleteChannelButton").clicked();
        compare(directory.deleteChannelCalls, 1);
        compare(directory.lastDeletedChannelId, 10);
        compare(directory.lastRenamedChannelId, -1);
        verify(directory.channelDeleting);
        directory.finishChannelDeletion();
        tryCompare(dialog, "visible", false);
        dialog.destroy();
    }

    function test_channelDeletionDisablesChangesAndCanRetryAfterFailure() {
        directory.canManageSelectedServer = true;
        directory.canEditSelectedChannelOverwrites = true;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        const field = child(dialog, "channelSettingsNameField");
        field.text = "Hangout";
        const save = child(dialog, "saveChannelButton");
        const remove = child(dialog, "deleteChannelButton");
        const confirmation = child(dialog, "deleteChannelConfirmation");
        const confirm = child(confirmation, "confirmDeleteChannelButton");
        remove.clicked();
        tryCompare(confirmation, "opened", true);
        confirm.clicked();
        tryCompare(confirmation, "visible", false);
        verify(dialog.opened);
        verify(directory.channelDeleting);
        compare(field.enabled, false);
        compare(save.enabled, false);
        compare(remove.enabled, false);
        compare(confirm.enabled, false);
        compare(child(dialog, "channelPermissionEditor").enabled, false);
        confirmation.accepted();
        compare(directory.deleteChannelCalls, 1);

        directory.finishChannelDeletion("Could not delete this channel.");
        compare(directory.channelDeleting, false);
        verify(dialog.opened);
        const error = child(dialog, "channelSettingsError");
        compare(error.text, "Could not delete this channel.");
        verify(error.visible);
        verify(field.enabled);
        verify(save.enabled);
        verify(remove.enabled);
        compare(field.text, "Hangout");
        remove.clicked();
        tryCompare(confirmation, "opened", true);
        confirm.clicked();
        compare(directory.deleteChannelCalls, 2);
        compare(directory.lastDeletedChannelId, 10);
        compare(error.visible, false);
        directory.finishChannelDeletion();
        tryCompare(dialog, "visible", false);
        compare(directory.lastRenamedChannelId, -1);
        dialog.destroy();
    }

    function test_channelSettingsSelectionChangeClosesTheConfirmation() {
        directory.selectedServerId = 1;
        directory.canManageSelectedServer = true;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        const dialog = load("ChannelSettingsDialog", {
            directory: directory
        });
        dialog.openFor(10, "Lounge");
        tryCompare(dialog, "opened", true);
        const confirmation = child(dialog, "deleteChannelConfirmation");
        child(dialog, "deleteChannelButton").clicked();
        tryCompare(confirmation, "opened", true);
        directory.selectedServerId = 2;
        tryCompare(dialog, "visible", false);
        tryCompare(confirmation, "visible", false);
        compare(directory.deleteChannelCalls, 0);
        dialog.destroy();
    }

    function test_serverColumnKeepsDelegateIdentityOnRename() {
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        const column = load("ServerColumn", {
            directory: directory
        });
        const repeater = child(column, "serverRepeater");
        tryCompare(repeater, "count", 1);
        const tile = repeater.itemAt(0);

        directory.servers = [
            {
                id: 1,
                name: "Renamed"
            }
        ];
        tryCompare(repeater, "count", 1);
        compare(repeater.itemAt(0), tile);
        compare(tile.name, "Renamed");
        column.destroy();
    }

    function test_serverColumnMarksUnreadWithoutClearingItOnSelection() {
        directory.servers = [
            { id: 1, name: "Team" },
            { id: 2, name: "Other" }
        ];
        session.messages.unreadServers = { "1": true };
        const column = load("ServerColumn", {
            directory: directory,
            width: Theme.railWidth,
            height: 600
        }, testCase.Window.contentItem);
        const repeater = child(column, "serverRepeater");
        tryCompare(repeater, "count", 2);
        const tile = repeater.itemAt(0);
        const other = repeater.itemAt(1);
        const pill = child(tile, "railPill");
        mouseMove(column, column.width - 1, column.height - 1);
        tryCompare(pill, "height", 8);
        compare(child(other, "railPill").visible, false);
        verify(tile.Accessible.name.indexOf("unread messages") !== -1);

        mouseMove(tile, tile.width / 2, tile.height / 2);
        tryCompare(pill, "height", 20);
        mouseClick(tile);
        tryCompare(pill, "height", 40);
        compare(tile.hasUnread, true);
        directory.selectedServerId = 2;
        mouseMove(column, column.width - 1, column.height - 1);
        tryCompare(pill, "height", 8);

        session.messages.unreadServers = {};
        tryCompare(pill, "visible", false);
        verify(tile.Accessible.name.indexOf("unread messages") === -1);
        session.messages.unreadServers = { "2": true };
        compare(other.hasUnread, true);
        compare(tile.hasUnread, false);
        column.destroy();
    }

    function test_serverPreviewShowsSpaceOccupantsOnlyWhenEnabled() {
        directory.servers=[{id:1,name:"Team"}]
        directory.serverVoiceChannels={"1":[]}
        session.setRooms({"1201":{serverId:1,members:[{id:"u:7",label:"Bob"}]}})
        const rosters={"12":{serverId:1,channelId:12,name:"Workshop",count:6,
            previews:[{displayName:"Alice"},{displayName:"Bob"},{displayName:"Carol"},{displayName:"Dave"}]}}
        const column=load("ServerColumn",{directory:directory,spaceRosters:rosters,
            width:Theme.railWidth,height:600},testCase.Window.contentItem)
        const tile=child(column,"serverRepeater").itemAt(0)
        const badge=child(tile,"serverActivityBadge")
        compare(findChild(column,"serverPreview"),null)
        mouseMove(tile,tile.width/2,tile.height/2)
        tryVerify(()=>findChild(column,"serverPreview")!==null)
        const preview=child(column,"serverPreview")
        tryCompare(preview,"opened",true)
        compare(preview.occupiedChannels.length,1)
        compare(child(preview.contentItem,"serverPreviewChannel").text,"Workshop")
        compare(child(preview.contentItem,"serverPreviewSpaceCount").text,"6")
        compare(namedItems(preview.contentItem,"serverPreviewSpaceAvatar").length,3)
        verify(badge.visible)
        directory.spacesEnabled=false
        tryCompare(badge,"visible",false)
        compare(preview.occupiedChannels.length,0)
        directory.normalServerActivity={"1":"voice"}
        tryCompare(badge,"visible",true)
        compare(child(tile,"serverActivityIcon").source,"qrc:/icons/volume.svg")
        directory.normalServerActivity={}
        directory.spacesEnabled=true
        session.setRooms({})
        tryCompare(child(tile,"serverActivityIcon"),"source","qrc:/icons/space.svg")
        column.destroy()
    }
    function test_serverColumnShowsVoiceAndStreamActivityOnUnopenedServers() {
        directory.servers = [
            { id: 1, name: "Voice" },
            { id: 2, name: "Streaming" },
            { id: 3, name: "Quiet" }
        ];
        directory.selectedServerId = 3;
        session.messages.unreadServers = { "2": true };
        session.setRooms({
            "10": { serverId: 1, members: [{ id: "u:7", label: "Bob", voice: App.VoiceMode.Muted }] },
            "20": { serverId: 2, members: [{ id: "u:8", label: "Carol" }] },
            "21": { serverId: 2, members: [{ id: "u:9", label: "Dave", streaming: true }] }
        });
        const column = load("ServerColumn", {
            directory: directory,
            width: Theme.railWidth,
            height: 600
        }, testCase.Window.contentItem);
        const repeater = child(column, "serverRepeater");
        tryCompare(repeater, "count", 3);
        const voice = repeater.itemAt(0);
        const stream = repeater.itemAt(1);
        const quiet = repeater.itemAt(2);
        mouseMove(column, column.width - 1, column.height - 1);
        compare(child(voice, "serverActivityBadge").visible, true);
        compare(child(voice, "serverActivityIcon").source, "qrc:/icons/volume.svg");
        compare(child(stream, "serverActivityBadge").visible, true);
        compare(child(stream, "serverActivityIcon").source, "qrc:/icons/monitor.svg");
        compare(child(quiet, "serverActivityBadge").visible, false);
        tryCompare(child(stream, "railPill"), "height", 8);
        verify(stream.Accessible.name.indexOf("screen sharing") !== -1);
        compare(directory.selectServerCalls, 0);
        compare(directory.previewServerId, -1);

        session.setRooms({
            "20": { serverId: 2, members: [{ id: "u:8", label: "Carol" }] }
        });
        tryCompare(child(voice, "serverActivityBadge"), "visible", false);
        tryCompare(child(stream, "serverActivityIcon"), "source", "qrc:/icons/volume.svg");
        verify(stream.Accessible.name.indexOf("voice channel active") !== -1);
        session.setRooms({});
        tryCompare(child(stream, "serverActivityBadge"), "visible", false);
        compare(stream.hasUnread, true);
        column.destroy();
    }

    function test_serverColumnListsUnreadDirectsAboveServers() {
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        session.messages.fillConversations([
            { id: 7, groupId: -1, displayName: "<b>Bob</b>", unread: true },
            { id: 8, groupId: -1, displayName: "Carol", unread: false },
            { id: 9, groupId: -1, displayName: "Dave", unread: true, muted: true }
        ]);
        session.messages.directUnread = true;
        const column = load("ServerColumn", {
            directory: directory,
            width: Theme.railWidth,
            height: 600
        }, testCase.Window.contentItem);
        const directs = child(column, "unreadDirectRepeater");
        tryCompare(directs, "count", 1);
        const bob = directs.itemAt(0);
        compare(bob.visible, true);
        compare(bob.tip, "<b>Bob</b>");
        const server = child(column, "serverRepeater").itemAt(0);
        verify(server.mapToItem(column, 0, 0).y > bob.mapToItem(column, 0, 0).y + bob.height,
               "servers move down below the unread direct");

        let opened = -1;
        column.directRequested.connect(userId => opened = userId);
        mouseClick(bob);
        compare(opened, 7);
        column.destroy();
    }

    function test_serverColumnShowsAnAvatarInPlaceOfInitials() {
        directory.servers = [
            {
                id: 1,
                name: "Driscord Team"
            },
            {
                id: 2,
                name: "Pictured",
                avatarUrl: uiTestHarness.makeImage(64, 64, "red").toString()
            }
        ];
        const column = load("ServerColumn", {
            directory: directory
        });
        const repeater = child(column, "serverRepeater");
        tryCompare(repeater, "count", 2);
        const plain = child(repeater.itemAt(0), "railIcon");
        const pictured = child(repeater.itemAt(1), "railIcon");
        compare(plain.glyph, "DT");
        compare(plain.pictured, false);
        tryCompare(pictured, "pictured", true);
        column.destroy();
    }

    function test_serverHoverShowsItsActivityWithoutSelectingIt() {
        directory.servers = [
            {
                id: 1,
                name: "<b>Team</b>"
            },
            {
                id: 2,
                name: "Other"
            }
        ];
        directory.selectedServerId = 2;
        directory.selectedChannelId = 20;
        directory.serverVoiceChannels = {
            "1": [
                {
                    id: 10,
                    name: "Lounge"
                }
            ]
        };
        session.setRooms({
            "10": {
                members: [
                    {
                        id: "p1",
                        label: "Bob",
                        avatarUrl: "",
                        streaming: false
                    },
                    {
                        id: "p2",
                        label: "Carol",
                        avatarUrl: "",
                        streaming: true
                    }
                ]
            },
            "20": {
                members: [
                    {
                        id: "p9",
                        label: "Elsewhere",
                        avatarUrl: "",
                        streaming: true
                    }
                ]
            }
        });
        const column = load("ServerColumn", {
            directory: directory,
            width: Theme.railWidth,
            height: 600
        }, testCase.Window.contentItem);
        const tile = child(column, "serverRepeater").itemAt(0);
        compare(findChild(column, "serverPreview"), null);
        mouseMove(tile, tile.width / 2, tile.height / 2);
        tryVerify(() => findChild(column, "serverPreview") !== null);
        const preview = child(column, "serverPreview");
        tryCompare(preview, "opened", true);
        compare(directory.selectedServerId, 2);
        compare(directory.selectedChannelId, 20);
        compare(directory.selectServerCalls, 0);
        compare(child(preview.contentItem, "serverPreviewTitle").text, "<b>Team</b>");
        compare(child(preview.contentItem, "serverPreviewTitle").textFormat, Text.PlainText);
        tryVerify(() => preview.occupiedChannels.length === 1);
        compare(namedItems(preview.contentItem, "serverPreviewChannel").map(item => item.text), ["Lounge"]);
        compare(namedItems(preview.contentItem, "serverPreviewMember").map(item => item.text), ["Bob", "Carol"]);
        compare(namedItems(preview.contentItem, "serverPreviewStreaming").map(item => item.visible), [false, true]);

        session.setRooms({
            "10": {
                members: []
            }
        });
        tryVerify(() => preview.occupiedChannels.length === 0);
        tryVerify(() => namedItems(preview.contentItem, "serverPreviewChannel").length === 0);
        compare(namedItems(preview.contentItem, "serverPreviewMember").length, 0);
        compare(child(preview.contentItem, "serverPreviewMoreChannels").visible, false);
        compare(child(preview.contentItem, "serverPreviewTitle").visible, true);
        mouseMove(column, column.width - 1, column.height - 1);
        tryVerify(() => findChild(column, "serverPreview") === null);
        tryCompare(directory, "previewServerId", -1);
        column.destroy();
    }

    function namedItems(item, name) {
        const found = [];
        const collect = each => {
            if (each.objectName === name)
                found.push(each);
            for (let i = 0; i < each.children.length; ++i)
                collect(each.children[i]);
        };
        collect(item);
        return found;
    }

    function test_serverPreviewCapsChannelsAndMembers() {
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        directory.serverVoiceChannels = {
            "1": [
                {
                    id: 10,
                    name: "One"
                },
                {
                    id: 11,
                    name: "Four A"
                },
                {
                    id: 12,
                    name: "Four B"
                },
                {
                    id: 13,
                    name: "Two"
                },
                {
                    id: 14,
                    name: "Nine"
                }
            ]
        };
        const members = [];
        for (let i = 0; i < 9; ++i)
            members.push({
                id: "p" + i,
                label: "Member " + i,
                avatarUrl: "",
                streaming: false
            });
        session.setRooms({
            "10": {
                members: members.slice(8, 9)
            },
            "11": {
                members: [members[0]].concat(members.slice(5, 8))
            },
            "12": {
                members: members.slice(1, 5)
            },
            "13": {
                members: members.slice(6, 8)
            },
            "14": {
                members: members
            }
        });
        const preview = load("ServerPreview", {
            directory: directory,
            serverId: 1,
            serverName: "Team",
            hovered: true
        });
        tryCompare(preview, "opened", true);
        tryVerify(() => preview.occupiedChannels.length === 5);
        compare(preview.occupiedChannels.map(channel => channel.id), [14, 11, 12, 13, 10],
                "busier channels first, equal ones in channel order");
        compare(namedItems(preview.contentItem, "serverPreviewChannel").map(item => item.text), ["Nine", "Four A", "Four B"]);
        compare(namedItems(preview.contentItem, "serverPreviewMember").map(item => item.text),
                ["Member 0", "Member 1", "Member 2", "Member 0", "Member 5", "Member 6", "Member 1", "Member 2", "Member 3"],
                "an account in two channels is listed in both");
        compare(namedItems(preview.contentItem, "serverPreviewMore").filter(item => item.visible).map(item => item.text),
                ["+6", "+1", "+1"]);
        const moreChannels = child(preview.contentItem, "serverPreviewMoreChannels");
        compare(moreChannels.visible, true);
        compare(moreChannels.text, "2 more channels");

        session.setRooms({
            "11": {
                members: [members[0]].concat(members.slice(5, 8))
            },
            "12": {
                members: members.slice(1, 5)
            },
            "13": {
                members: members.slice(6, 8)
            },
            "14": {
                members: members
            }
        });
        tryCompare(moreChannels, "text", "1 more channel");

        directory.serverVoiceChannels = {
            "1": [
                {
                    id: 13,
                    name: "Two"
                }
            ]
        };
        tryVerify(() => preview.occupiedChannels.length === 1 && preview.occupiedChannels[0].id === 13);
        compare(moreChannels.visible, false);
        preview.hovered = false;
        tryCompare(directory, "previewServerId", -1);
        preview.destroy();
    }

    function test_serverPreviewIgnoresRoomsOutsideItsChannels() {
        directory.serverVoiceChannels = {
            "1": [
                {
                    id: 10,
                    name: "Lounge"
                }
            ]
        };
        session.setRooms({
            "10": {
                members: [
                    {
                        id: "p1",
                        label: "Bob",
                        avatarUrl: "",
                        streaming: false
                    }
                ]
            },
            "99": {
                serverId: 1,
                members: [
                    {
                        id: "p2",
                        label: "Eve",
                        avatarUrl: "",
                        streaming: false
                    }
                ]
            }
        });
        const preview = load("ServerPreview", {
            directory: directory,
            serverId: 1,
            serverName: "Team",
            hovered: true
        });
        tryCompare(preview, "opened", true);
        tryVerify(() => preview.occupiedChannels.length === 1);
        compare(preview.occupiedChannels[0].id, 10, "a room without its server is still listed by channel");
        compare(namedItems(preview.contentItem, "serverPreviewMember").map(item => item.text), ["Bob"]);
        preview.destroy();
    }

    function test_serverPreviewOfAnotherServerBuildsNoChannels() {
        directory.serverVoiceChannels = {
            "1": [
                {
                    id: 10,
                    name: "A"
                }
            ],
            "2": [
                {
                    id: 20,
                    name: "B"
                }
            ]
        };
        session.setRooms({
            "10": {
                members: [
                    {
                        id: "p1",
                        label: "Bob",
                        avatarUrl: "",
                        streaming: false
                    }
                ]
            },
            "20": {
                members: [
                    {
                        id: "p2",
                        label: "Eve",
                        avatarUrl: "",
                        streaming: false
                    }
                ]
            }
        });
        const preview = load("ServerPreview", {
            directory: directory,
            serverId: 1,
            serverName: "Team",
            hovered: true
        });
        tryVerify(() => preview.occupiedChannels.length > 0);
        directory.previewServer(2);
        tryVerify(() => preview.occupiedChannels.length === 0);
        preview.destroy();
    }

    function test_serverPreviewElidesLongChannelAndMemberNames() {
        const longName = "C".repeat(200);
        const longLabel = "L".repeat(200);
        directory.serverVoiceChannels = {
            "1": [
                {
                    id: 10,
                    name: longName
                }
            ]
        };
        session.setRooms({
            "10": {
                members: [
                    {
                        id: "p1",
                        label: longLabel,
                        username: "bob",
                        avatarUrl: "",
                        streaming: false
                    }
                ]
            }
        });
        const preview = load("ServerPreview", {
            directory: directory,
            serverId: 1,
            serverName: "Team",
            hovered: true
        });
        tryCompare(preview, "opened", true);
        tryVerify(() => preview.occupiedChannels.length === 1);
        waitForRendering(preview.contentItem);
        verify(preview.width <= Theme.space32 * 10, "width " + preview.width);
        const channel = child(preview.contentItem, "serverPreviewChannel");
        const member = child(preview.contentItem, "serverPreviewMember");
        compare(member.text, longLabel, "the preview shows the display name, not the username");
        for (const text of [channel, member]) {
            compare(text.textFormat, Text.PlainText);
            tryCompare(text, "truncated", true);
        }
        preview.destroy();
    }

    function test_serverPreviewWaitsForMetadataAndReopensWithItsActivity() {
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        directory.previewLoading = true;
        session.setRooms({
            "10": {
                members: [
                    {
                        id: "p1",
                        label: "Bob",
                        avatarUrl: "",
                        streaming: false
                    }
                ]
            }
        });
        const column = load("ServerColumn", {
            directory: directory,
            width: Theme.railWidth,
            height: 600
        }, testCase.Window.contentItem);
        const tile = child(column, "serverRepeater").itemAt(0);
        compare(findChild(column, "serverPreview"), null);
        mouseMove(tile, tile.width / 2, tile.height / 2);
        tryCompare(directory, "previewServerId", 1);
        tryVerify(() => findChild(column, "serverPreview") !== null);
        const preview = child(column, "serverPreview");
        wait(Theme.animSlow * 2);
        compare(preview.visible, false, "the title must wait for the same metadata as its participants");

        directory.serverVoiceChannels = {
            "1": [
                {
                    id: 10,
                    name: "Lounge"
                }
            ]
        };
        directory.previewLoading = false;
        tryCompare(preview, "opened", true);
        compare(preview.occupiedChannels.length, 1);
        compare(child(preview.contentItem, "serverPreviewTitle").text, "Team");
        compare(child(preview.contentItem, "serverPreviewTitle").font.pixelSize, Theme.fontLg);
        verify(child(preview.contentItem, "serverPreviewTitle").font.bold);

        mouseMove(column, column.width - 1, column.height - 1);
        tryVerify(() => findChild(column, "serverPreview") === null);
        mouseMove(tile, tile.width / 2, tile.height / 2);
        tryCompare(directory, "previewServerId", 1);
        tryVerify(() => findChild(column, "serverPreview") !== null);
        const reopened = child(column, "serverPreview");
        compare(reopened.visible, true, "cached activity appears on the same hover event");
        compare(reopened.occupiedChannels.length, 1);
        column.destroy();
    }

    function test_serverPreviewFallsBackToTitleAfterMetadataFailure() {
        directory.previewLoading = true;
        const preview = load("ServerPreview", {
            directory: directory,
            serverId: 1,
            serverName: "Team",
            hovered: true
        });
        compare(preview.visible, false);
        directory.previewLoading = false;
        tryCompare(preview, "opened", true);
        compare(child(preview.contentItem, "serverPreviewTitle").text, "Team");
        compare(preview.occupiedChannels.length, 0);
        preview.destroy();
    }

    function test_serverPreviewKeepsShortNamesReadableAndElidesLongNames() {
        const preview = load("ServerPreview", {
            directory: directory,
            serverId: 1,
            serverName: "Indonesia",
            hovered: true
        });
        tryCompare(preview, "opened", true);
        waitForRendering(preview.contentItem);
        const title = child(preview.contentItem, "serverPreviewTitle");
        compare(title.truncated, false, "a short name should fit without fractional-pixel elision");
        preview.serverName = "A very long server name repeated several times to exceed the preview width limit";
        tryCompare(title, "truncated", true);
        preview.destroy();
    }

    function test_destroyingAHoveredServerClearsItsPreviewRequest() {
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        const column = load("ServerColumn", {
            directory: directory,
            width: Theme.railWidth,
            height: 600
        }, testCase.Window.contentItem);
        const tile = child(column, "serverRepeater").itemAt(0);
        compare(findChild(column, "serverPreview"), null);
        mouseMove(tile, tile.width / 2, tile.height / 2);
        tryVerify(() => findChild(column, "serverPreview") !== null);
        const preview = child(column, "serverPreview");
        tryCompare(preview, "opened", true);
        compare(directory.previewServerId, 1);
        column.destroy();
        tryCompare(directory, "previewServerId", -1);
    }

    function test_voiceChannelShowsItsRoom() {
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        session.setRooms({
            "10": {
                startedAtMs: Date.now() - (3600 + 2 * 60 + 3) * 1000,
                members: [
                    {
                        id: "p1",
                        label: "Bob",
                        avatarUrl: "",
                        voice: App.VoiceMode.Muted,
                        streaming: true,
                        camera: true
                    },
                    {
                        id: "p2",
                        label: "Carol",
                        avatarUrl: "",
                        voice: App.VoiceMode.Deafened,
                        streaming: false
                    }
                ]
            }
        });
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const timer = child(sidebar, "roomTimer");
        tryVerify(() => timer.visible);
        verify(/^01:02:0[3-5]$/.test(timer.text), timer.text);

        const lives = [];
        const mutes = [];
        const deafs = [];
        const cameras = [];
        const collect = item => {
            if (item.objectName === "memberCameraIcon")
                cameras.push(item);
            if (item.objectName === "memberLivePill")
                lives.push(item);
            if (item.objectName === "memberMutedIcon")
                mutes.push(item);
            if (item.objectName === "memberDeafenedIcon")
                deafs.push(item);
            for (let i = 0; i < item.children.length; ++i)
                collect(item.children[i]);
        };
        collect(sidebar);
        compare(lives.length, 2);
        compare(lives.filter(i => i.visible).length, 1);
        compare(cameras.length, 2);
        compare(cameras.filter(i => i.visible).length, 1);
        compare(mutes.filter(i => i.visible).length, 2, "a deafened member is muted too");
        compare(deafs.filter(i => i.visible).length, 1);
        verify(mutes.concat(deafs).every(i => Qt.colorEqual(i.color, Theme.red)));
        sidebar.destroy();
    }

    function test_voiceBannerHoldsTheCameraAndTheScreen() {
        const started = connectedCall([]);
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        const sidebar = load("Sidebar", {
            session: session,
            x: Theme.railWidth,
            y: Theme.headerHeight,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const banner = child(sidebar, "voiceStatusBanner");
        const camera = child(sidebar, "cameraButton");
        const share = child(sidebar, "shareButton");
        const inBanner = item => {
            for (let up = item; up; up = up.parent) {
                if (up === banner)
                    return true;
            }
            return false;
        };
        verify(inBanner(camera));
        verify(inBanner(share));
        tryVerify(() => camera.visible && share.visible);

        const icons = [];
        const collect = item => {
            if (item.icon !== undefined && item.icon.source !== undefined && String(item.icon.source) !== "" && icons.indexOf(String(item.icon.source)) === -1)
                icons.push(String(item.icon.source));
            for (let i = 0; i < item.children.length; ++i)
                collect(item.children[i]);
        };
        collect(child(sidebar, "selfPanel"));
        compare(icons.length, 3, icons.join(", "));
        verify(!icons.some(source => source.indexOf("monitor") !== -1), icons.join(", "));

        let requested = 0;
        sidebar.cameraRequested.connect(() => ++requested);
        camera.clicked();
        compare(requested, 1);
        compare(media.stopCameraCalls, 0);
        media.cameraOn = true;
        verify(camera.active);
        camera.clicked();
        compare(media.stopCameraCalls, 1);
        compare(requested, 1);

        started.state = App.Call.Reconnecting;
        tryCompare(camera, "visible", false);
        compare(share.visible, false);
        started.state = App.Call.Connected;
        tryCompare(camera, "visible", true);

        const mute = child(sidebar, "selfMuteButton");
        started.canSpeak = false;
        compare(mute.enabled, false);
        mouseClick(mute, mute.width / 2, mute.height / 2);
        compare(audio.toggleMuteCalls, 0);

        child(sidebar, "leaveCallButton").clicked();
        compare(session.leaveCallCalls, 1);
        compare(session.call, null);
        tryVerify(() => findChild(sidebar, "voiceStatusBanner") === null);
        compare(mute.visible, true);
        compare(mute.enabled, true);
        waitForRendering(mute);
        mouseClick(mute, mute.width / 2, mute.height / 2);
        compare(audio.toggleMuteCalls, 1);
        compare(audio.voice, App.VoiceMode.Muted);
        mouseClick(mute, mute.width / 2, mute.height / 2);
        compare(audio.toggleMuteCalls, 2);
        compare(audio.voice, App.VoiceMode.Active);
        sidebar.destroy();
    }

    function test_voiceDockReturnsToItsIdleHeightAfterLeaving() {
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const dock = child(sidebar, "sidebarDock");
        waitForRendering(sidebar);
        const idleHeight = dock.height;

        for (let cycle = 0; cycle < 2; ++cycle) {
            connectedCall([]);
            tryVerify(() => dock.height > idleHeight);
            child(sidebar, "leaveCallButton").clicked();
            compare(session.call, null);
            tryCompare(dock, "height", idleHeight);
        }
        sidebar.destroy();
    }

    function test_joinedRoomShowsOnlyOnItsServer() {
        failOnWarning(/^(?!.*Cannot open: qrc:\/icons\/)(?!Couldn't (load|resolve) (va|pipewire))/);
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        session.setRooms({
            "10": {
                startedAtMs: Date.now(),
                members: [
                    {
                        id: "p9",
                        label: "Carol",
                        avatarUrl: "",
                        voice: App.VoiceMode.Muted
                    }
                ]
            }
        });
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const rows = () => {
            const found = [];
            const collect = item => {
                if (item.objectName === "memberRow" && item.visible)
                    found.push(item);
                for (let i = 0; i < item.children.length; ++i)
                    collect(item.children[i]);
            };
            collect(sidebar);
            return found;
        };
        const labels = () => rows().map(row => row.label).join(",");
        tryVerify(() => labels() === "Alice,Bob", 1000, labels());

        directory.selectedServerId = 2;
        tryVerify(() => labels() === "Carol", 1000, labels());

        directory.selectedServerId = 1;
        tryVerify(() => labels() === "Alice,Bob", 1000, labels());

        session.endCall();
        tryVerify(() => labels() === "Carol", 1000, labels());
        sidebar.destroy();
    }

    function test_joiningReplacesListedMembersWithTheCallsMembers() {
        failOnWarning(/^(?!.*Cannot open: qrc:\/icons\/)(?!Couldn't (load|resolve) (va|pipewire))/);
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        session.setRooms({
            "10": {
                startedAtMs: Date.now() - 90000,
                members: [
                    {
                        id: "u:7",
                        label: "Listed Bob",
                        avatarUrl: "",
                        voice: App.VoiceMode.Active
                    }
                ]
            }
        });
        const list = load("ChannelList", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const labels = () => {
            const found = [];
            const collect = item => {
                if (item.objectName === "memberRow" && item.visible)
                    found.push(item.label);
                for (let i = 0; i < item.children.length; ++i)
                    collect(item.children[i]);
            };
            collect(list);
            return found.join(",");
        };
        tryCompare(child(list, "roomTimer"), "visible", true);
        tryVerify(() => labels() === "Listed Bob", 1000, labels());

        const started = connectedCall([
            {
                key: "u:7",
                label: "Call Bob"
            }
        ]);
        tryVerify(() => labels() === "Alice,Call Bob", 1000, labels());
        started.setRow({
            key: "u:8",
            label: "Carol"
        });
        tryVerify(() => labels() === "Alice,Call Bob,Carol", 1000, labels());
        session.endCall();
        tryVerify(() => labels() === "Listed Bob", 1000, labels());
        list.destroy();
    }

    function test_joiningKeepsListedMembersUntilTheCallRosterArrives() {
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        session.setRooms({
            "10": {
                startedAtMs: Date.now() - 90000,
                members: [
                    {
                        id: "listed:7",
                        label: "Bob",
                        avatarUrl: "",
                        voice: App.VoiceMode.Active,
                        streaming: true
                    }
                ]
            }
        });
        const list = load("ChannelList", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const timer = child(list, "roomTimer");
        tryCompare(timer, "visible", true);
        const member = child(list, "memberRow");
        compare(member.label, "Bob");

        const started = session.startCall(1, 10);
        wait(50);
        compare(findChild(list, "memberRow"), member);
        verify(timer.visible);
        verify(/^00:01:3[0-2]$/.test(timer.text), timer.text);
        compare(member.inCall, false);
        mouseMove(member, member.width / 2, member.height / 2);
        const loader = child(list, "streamPreviewLoader");
        tryCompare(loader, "active", true);
        tryCompare(loader.item, "opened", true);
        compare(session.roomStreamPreview(loader.item), "listed:7");
        compare(started.streamPreviewCount(), 0);
        started.state = App.Call.Connected;
        wait(50);
        compare(findChild(list, "memberRow"), member);
        verify(timer.visible);

        started.setRow({
            key: "u:7",
            label: "Live Bob"
        });
        tryCompare(child(list, "memberRow"), "label", "Live Bob");
        compare(child(list, "memberRow").inCall, true);
        tryCompare(loader, "active", false);
        compare(session.roomStreamPreviewCount(), 0);
        verify(timer.visible);
        session.endCall();
        tryCompare(child(list, "memberRow"), "label", "Bob");
        list.destroy();
    }

    function test_voiceMemberAvatarKeepsItsSizeAfterLiveUpdate() {
        directory.voiceChannels = [{id: 10, name: "General"}];
        directory.selectedServerId = 1;
        const started = session.startCall(1, 10);
        started.state = App.Call.Connected;
        const first = uiTestHarness.makeImage(64, 64, "red").toString();
        const second = uiTestHarness.makeImage(64, 96, "blue").toString();
        started.setRow({key: "u:7", label: "Bob", avatarUrl: first});
        const list = load("ChannelList", {session: session, width: 240, height: 600},
                          testCase.Window.contentItem);
        const avatar = child(list, "voiceMemberAvatar");
        tryCompare(avatar, "imageReady", true);
        compare(avatar.width, Theme.space24);
        compare(avatar.height, Theme.space24);

        started.setRow({key: "u:7", avatarUrl: second});
        tryCompare(avatar, "avatarUrl", second);
        tryCompare(avatar, "imageReady", true);
        compare(child(list, "voiceMemberAvatar"), avatar);
        compare(avatar.width, Theme.space24);
        compare(avatar.height, Theme.space24);
        compare(avatar.implicitWidth, Theme.space24);
        compare(avatar.implicitHeight, Theme.space24);
        list.destroy();
    }

    function test_voiceNameStyleSurvivesJoiningTheRoom() {
        const previousCatalog = Theme.catalog;
        const catalog = application.appearance.catalog;
        const style = catalog.displayNameStyles[0];
        Theme.catalog = catalog;
        directory.voiceChannels = [{id: 10, name: "General"}];
        directory.selectedServerId = 1;
        session.setRooms({"10": {startedAtMs: Date.now() - 6000, members: [{
            id: "u:7", label: "Kwk", displayNameStyle: style.id, avatarUrl: "",
            displayNameFont: "serif", voice: App.VoiceMode.Active
        }]}});
        const list = load("ChannelList", {session: session, width: 240, height: 600},
                          testCase.Window.contentItem);
        try {
            const listedName = child(list, "memberNickname");
            tryCompare(listedName, "text", "Kwk");
            compare(listedName.decoration.style, style.style);
            compare(listedName.decoration.font, "serif");
            verify(listedName.compactDecoration);
            compare(listedName.font.weight, Font.DemiBold);

            const started = session.startCall(1, 10);
            started.state = App.Call.Connected;
            started.setRow({key: "u:7", label: "Kwk in call", displayNameStyle: style.id,
                displayNameColor: "#53CEAA"});
            tryVerify(() => child(list, "memberNickname").text === "Kwk in call");
            const voiceName = child(list, "memberNickname");
            compare(voiceName.decoration.style, style.style);
            verify(Qt.colorEqual(voiceName.decoration.color, "#53CEAA"));
            verify(voiceName.compactDecoration);
        } finally {
            list.destroy();
            Theme.catalog = previousCatalog;
        }
    }

    function test_simplifiedAppearanceKeepsTheLocalRoomMemberVisible_data() {
        return [{tag: "simplified", reducedMotion: false}, {tag: "simplifiedReducedMotion", reducedMotion: true}];
    }

    function test_simplifiedAppearanceKeepsTheLocalRoomMemberVisible(data) {
        const previousAppearance = Theme.appearance;
        const previousPalette = Theme.paletteMode;
        Theme.appearance = {simpleAppearance: true, reducedMotion: data.reducedMotion};
        Theme.paletteMode = "contrast";
        directory.voiceChannels = [{id: 10, name: "General"}];
        directory.selectedServerId = 1;
        connectedCall([]);
        session.setRooms({"10": {startedAtMs: Date.now() - 6000, members: []}});
        const sidebar = load("Sidebar", {session: session, width: 240, height: 600}, testCase.Window.contentItem);
        try {
            verify(Theme.simpleAppearance);
            const row = child(sidebar, "memberRow");
            compare(row.label, "Alice");
            verify(row.isYou);
            verify(child(sidebar, "roomTimer").visible);
            verify(waitForRendering(sidebar));
            wait(150);
            compare(row.opacity, 1);
        } finally {
            sidebar.destroy();
            Theme.paletteMode = previousPalette;
            Theme.appearance = previousAppearance;
        }
    }

    function test_joinedRoomFollowsTheCall() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        session.setRooms({
            "10": {
                startedAtMs: Date.now(),
                members: []
            }
        });
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const timer = child(sidebar, "roomTimer");
        tryVerify(() => timer.visible && /^00:00:0[0-2]$/.test(timer.text), 3000, timer.text);
        started.roomStartedAtMs = Date.now() - (2 * 60 + 5) * 1000;
        tryVerify(() => /^00:00:0[0-2]$/.test(timer.text), 3000, timer.text);
        session.setRooms({
            "10": {
                startedAtMs: Date.now() - (2 * 60 + 5) * 1000,
                members: []
            }
        });
        tryVerify(() => /^00:02:0[5-7]$/.test(timer.text), 3000, timer.text);

        const named = name => {
            const found = [];
            const collect = item => {
                if (item.objectName === name && item.visible)
                    found.push(item);
                for (let i = 0; i < item.children.length; ++i)
                    collect(item.children[i]);
            };
            collect(sidebar);
            return found;
        };
        tryVerify(() => named("memberRow").length === 2);
        compare(named("memberMutedIcon").length, 0);
        started.setRow({
            key: "p1",
            voice: App.VoiceMode.Muted,
            streaming: true
        });
        tryVerify(() => named("memberMutedIcon").length === 1);
        compare(named("memberLivePill").length, 1);

        const bob = named("memberRow").find(row => row.key === "p1");
        mouseClick(bob, 60, 10, Qt.RightButton);
        const menu = child(sidebar, "participantMenu");
        tryCompare(menu, "opened", true);
        compare(menu.key, "p1");
        menu.setVolume(0.4);
        fuzzyCompare(started.peerVolume("p1"), 0.4, 0.001);
        started.removeRow("p1");
        tryCompare(menu, "opened", false);
        sidebar.destroy();
    }

    function test_sidebarVoiceMemberCanBePokedOutsideACall() {
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        directory.memberProfiles = {
            "7": {
                id: 7,
                displayName: "Bob",
                username: "bob",
                inVoice: true,
                isYou: false
            }
        };
        session.setRooms({
            "10": {
                serverId: 1,
                startedAtMs: Date.now(),
                members: [
                    {
                        id: "u:7",
                        userId: 7,
                        label: "Bob",
                        avatarUrl: "",
                        isYou: false
                    }
                ]
            }
        });
        const sidebar = load("Sidebar", {
            session: session,
            x: Theme.railWidth,
            y: Theme.headerHeight,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const rows = [];
        const collect = item => {
            if (item.objectName === "memberRow" && item.visible)
                rows.push(item);
            for (let i = 0; i < item.children.length; ++i)
                collect(item.children[i]);
        };
        tryVerify(() => {
            rows.length = 0;
            collect(sidebar);
            return rows.some(row => row.key === "u:7");
        });
        const bob = rows.find(row => row.key === "u:7");
        mouseClick(bob, 60, 10, Qt.RightButton);

        const menu = child(sidebar, "participantMenu");
        tryCompare(menu, "opened", true);
        const poke = child(menu, "menuPokeUser");
        compare(poke.visible, true);
        mouseClick(poke, poke.width / 2, poke.height / 2);
        const dialog = child(menu, "pokeDialog");
        tryCompare(menu, "visible", false);
        const dialogBackground = dialog.background;
        const content = dialog.contentItem;
        tryCompare(dialog, "opened", true);
        tryVerify(() => {
            if (!dialogBackground || !content)
                return false;
            const topLeft = dialogBackground.mapToItem(testCase.Window.contentItem, 0, 0);
            return dialogBackground.visible && dialogBackground.width > 0 && dialogBackground.height > 0 &&
                topLeft.x >= 0 && topLeft.y >= 0 &&
                topLeft.x + dialogBackground.width <= testCase.Window.width &&
                topLeft.y + dialogBackground.height <= testCase.Window.height &&
                content.visible && content.width > 0 && content.height > 0;
        }, 5000, "PokeDialog body must have positive geometry inside the test window");
        const message = child(dialog, "pokeMessage");
        const send = child(dialog, "pokeSendButton");
        verify(message.visible && message.width > 0 && message.height > 0,
            "PokeDialog message field must be visible and laid out");
        verify(send.visible && send.width > 0 && send.height > 0,
            "PokeDialog send button must be visible and laid out");
        message.text = "Hello from the voice member menu";
        mouseClick(send, send.width / 2, send.height / 2);
        compare(session.lastPokedServerId, 1);
        compare(session.lastPokedUserId, 7);
        compare(session.lastPokeMessage, "Hello from the voice member menu");
        compare(session.openDirectCalls, 0);
        session.finishPoke(true);
        tryCompare(dialog, "opened", false);
        sidebar.destroy();
    }

    function test_channelRowsShowTheirSelectionAndAge() {
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            },
            {
                id: 11,
                name: "Den"
            }
        ];
        directory.selectedServerId = 1;
        session.setRooms({
            "10": {
                startedAtMs: Date.now(),
                members: []
            }
        });
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const named = name => {
            const found = [];
            const collect = item => {
                if (item.objectName === name)
                    found.push(item);
                for (let i = 0; i < item.children.length; ++i)
                    collect(item.children[i]);
            };
            collect(sidebar);
            return found;
        };
        const selected = () => named("voiceChannelRow").filter(row => Qt.colorEqual(row.color, Theme.bgSelected));
        tryVerify(() => named("voiceChannelRow").length === 2);
        compare(selected().length, 0);
        directory.selectedChannelId = 11;
        tryVerify(() => selected().length === 1);
        compare(named("roomTimer").filter(timer => timer.visible).length, 0);

        session.setRooms({
            "10": {
                startedAtMs: Date.now(),
                members: [
                    {
                        id: "p9",
                        label: "Carol",
                        avatarUrl: "",
                        voice: App.VoiceMode.Active
                    }
                ]
            }
        });
        tryVerify(() => named("roomTimer").filter(timer => timer.visible).length === 1);
        sidebar.destroy();
    }

    function test_roomTimerStaysWhileTheChannelIsHovered() {
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        session.setRooms({
            "10": {
                startedAtMs: Date.now(),
                members: [
                    {
                        id: "p9",
                        label: "Carol",
                        avatarUrl: "",
                        voice: App.VoiceMode.Active
                    }
                ]
            }
        });
        const list = load("ChannelList", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const timer = child(list, "roomTimer");
        tryVerify(() => timer.visible);
        mouseMove(child(list, "voiceChannelRow"), 40, 10);
        wait(50);
        verify(timer.visible);
        list.destroy();
    }

    function test_channelMembersShowActivityRocketOnlyForListedParticipants() {
        directory.voiceChannels = [{id: 10, name: "Lounge"}];
        directory.selectedServerId = 1;
        session.setRooms({"10": {serverId: 1, members: [
            {id: "u:7", userId: 7, label: "Bob", voice: App.VoiceMode.Active},
            {id: "u:8", userId: 8, label: "Carol", voice: App.VoiceMode.Muted},
            {id: "u:9", userId: 9, label: "Dave", voice: App.VoiceMode.Deafened}
        ]}});
        session.setActivities({"1:10": {appId: "sample-app", appName: "Shared activity", participantCount: 2,
                                         participantUserIds: [7, 9]}});
        const list = load("ChannelList", {session: session, width: 240, height: 400}, testCase.Window.contentItem);
        try {
            const rows = [];
            const collect = item => {
                if (item.objectName === "memberRow" && item.visible)
                    rows.push(item);
                for (const nested of item.children)
                    collect(nested);
            };
            tryVerify(() => {
                rows.length = 0;
                collect(list);
                return rows.length === 3;
            });
            const bob = rows.find(row => row.key === "u:7");
            const carol = rows.find(row => row.key === "u:8");
            const dave = rows.find(row => row.key === "u:9");
            verify(bob !== undefined);
            verify(carol !== undefined);
            verify(dave !== undefined);
            const bobActivity = child(bob, "memberActivityIcon");
            const carolActivity = child(carol, "memberActivityIcon");
            const daveActivity = child(dave, "memberActivityIcon");
            verify(bobActivity.visible);
            compare(bobActivity.source, "qrc:/icons/server-tag-rocket.svg");
            verify(!carolActivity.visible);
            verify(daveActivity.visible);
            const bobMic = child(bob, "memberMutedIcon");
            verify(!bobMic.visible);
            const carolMic = child(carol, "memberMutedIcon");
            const daveMic = child(dave, "memberMutedIcon");
            verify(carolMic.visible);
            verify(child(dave, "memberDeafenedIcon").visible);
            verify(daveMic.visible);
            compare(bobActivity.mapToItem(bob, 0, 0).x + bobActivity.width,
                    carolMic.mapToItem(carol, 0, 0).x + carolMic.width);
            compare(daveMic.mapToItem(dave, 0, 0).x + daveMic.width + Theme.space8,
                    daveActivity.mapToItem(dave, 0, 0).x);

            const chipFlow = child(list, "channelActivityChips");
            const activityButton = child(chipFlow, "channelActivityIndicator");
            const activityRocket = child(activityButton, "activityFallbackIcon");
            const voiceRow = child(list, "voiceChannelRow");
            verify(chipFlow.visible);
            verify(activityButton.visible);
            verify(activityButton.implicitWidth < 64);
            verify(activityButton.height <= Theme.controlHeightCompact);
            waitForPolish(list);
            compare(activityRocket.width, 14);
        } finally {
            list.destroy();
        }
    }

    function test_channelActivityShowsPublicPreviewAndJoinsTheClickedChannel_data() {
        return [{tag: "current-voice-room", channelId: 10, joinsChannel: false},
                {tag: "another-voice-room", channelId: 11, joinsChannel: true}];
    }

    function test_channelActivityShowsPublicPreviewAndJoinsTheClickedChannel(data) {
        const started = connectedCall([]);
        directory.voiceChannels = [{id: 10, name: "Lounge"}, {id: 11, name: "Studio"}];
        directory.selectedServerId = 1;
        directory.canConnectChannels = true;
        session.activities.apps = [{appId: "sample-app", activityId: "activity-studio", name: "Shared activity", running: true, participantCount: 2}];
        session.setActivities({["1:" + data.channelId]: {activityId: "activity-studio", appId: "sample-app", appName: "Shared activity",
                                      participantCount: 2, previewTitle: "<b>Current video</b>",
                                      previewSubtitle: "Playing - 3:23", previewVideo: true,
                                      iconUrl: "https://api.example/gateway/activities/apps/sample-app/icon.svg"}});
        const list = load("ChannelList", {session: session, width: 240, height: 400}, testCase.Window.contentItem);
        try {
            const collect = (item, found) => {
                if (item.objectName === "channelActivityIndicator")
                    found.push(item);
                for (const nested of item.children)
                    collect(nested, found);
                return found;
            };
            const buttons = collect(list, []);
            const button = buttons.find(item => item.visible && item.channelId === data.channelId);
            verify(button !== undefined);
            compare(button.channelId, data.channelId,
                    "the activity preview belongs to the requested voice channel");
            const serverIcon = child(button, "activityServerIcon");
            const fallbackIcon = child(button, "activityFallbackIcon");
            compare(serverIcon.source, "https://api.example/gateway/activities/apps/sample-app/icon.svg");
            verify(fallbackIcon.visible);
            verify(button.implicitWidth < 64);
            const hoverChip = () => {
                const point = button.mapToItem(list, 20, button.height / 2);
                mouseMove(list, point.x, point.y);
            };
            hoverChip();
            tryCompare(button, "hovered", true);
            const preview = child(button, "channelActivityPreview");
            tryCompare(preview, "visible", true);
            const previewLoader = child(preview, "activityPreviewLoader");
            tryCompare(previewLoader, "active", true);
            tryVerify(() => previewLoader.item !== null);
            const surface = previewLoader.item;
            compare(session.roomStreamPreview(surface), "activity:activity-studio");
            compare(session.call, started);
            compare(session.activities.joined, false);
            compare(videoSinks.sinkCount("preview:activity:activity-studio"), 1);
            verify(videoSinks.pushFrame("preview:activity:activity-studio", 320, 180));
            tryCompare(surface, "hasFrame", true);
            const video = child(surface, "activityPreviewVideo");
            tryCompare(video, "videoSize", Qt.size(320, 180));
            verify(videoSinks.pushFrame("preview:activity:activity-studio", 640, 360));
            tryCompare(video, "videoSize", Qt.size(640, 360));
            const title = child(preview, "activityPreviewTitle");
            compare(title.text, "<b>Current video</b>");
            compare(title.textFormat, Text.PlainText);
            compare(child(preview, "activityPreviewSubtitle").text, "Playing - 3:23");
            for (let attempt = 0; attempt < 3; ++attempt) {
                mouseMove(list, list.width - 4, list.height - 4);
                tryCompare(preview, "visible", false);
                tryVerify(() => session.roomStreamPreviewCount() === 0);
                hoverChip();
                tryCompare(preview, "visible", true);
                tryVerify(() => previewLoader.item !== null);
                compare(session.activities.joined, false);
                compare(session.activities.audioListening, false);
                compare(session.activities.audioEnabled, false);
                compare(session.call, started);
            }
            mouseClick(button);
            tryCompare(session.activities, "joined", true);
            compare(session.activities.currentSession.view, App.ActivitySession.Activity);
            session.activities.currentSession.minimize();
            compare(session.activities.currentSession.view, App.ActivitySession.Call);
            list.voiceChannelRequested.connect(() => session.activities.currentSession.minimize());
            const rejoinButton = collect(list, []).find(item => item.visible
                && item.channelId === data.channelId);
            verify(rejoinButton !== undefined);
            verify(rejoinButton.enabled);
            const joinCallsBeforeReopen = session.joinVoiceChannelCalls;
            waitForPolish(list);
            mouseClick(rejoinButton, rejoinButton.width / 2, rejoinButton.height / 2);
            compare(session.joinVoiceChannelCalls - joinCallsBeforeReopen, data.joinsChannel ? 1 : 0,
                    "reopening an activity joins only when its channel differs from the current room");
            compare(session.lastJoinedServerId, data.joinsChannel ? 1 : -1);
            compare(session.lastJoinedChannelId, data.joinsChannel ? data.channelId : -1);
            compare(session.activities.joined, true);
            compare(session.activities.currentSession.appId, "sample-app");
            tryCompare(session.activities.currentSession, "view", App.ActivitySession.Activity);
        } finally {
            list.destroy();
        }
        tryVerify(() => session.roomStreamPreviewCount() === 0);
        tryVerify(() => videoSinks.sinkCount("preview:activity:activity-studio") === 0);
    }

    function test_multipleActivityChipsWrapAndMarkTheJoinedInstance() {
        connectedCall([]);
        directory.selectedServerId = 1;
        directory.voiceChannels = [{id: 10, name: "Lounge"}];
        directory.canConnectChannels = true;
        session.activities.apps = [
            {appId: "sample-app", name: "Shared activity", running: true, participantCount: 2},
            {appId: "board", name: "Board game", running: true, participantCount: 3},
            {appId: "room-tool", name: "Room tool", running: true, participantCount: 4},
            {appId: "watch", name: "Watch together", running: true, participantCount: 5}
        ];
        session.activities.open();
        session.activities.choose("sample-app");
        session.setActivities({"1:10": [
            {id: "activity-one", appId: "sample-app", appName: "Shared activity", participantCount: 2,
                iconUrl: "https://api.example/gateway/activities/apps/sample-app/icon.svg"},
            {id: "activity-board", appId: "board", appName: "Board game", participantCount: 3},
            {id: "activity-room-tool", appId: "room-tool", appName: "Room tool", participantCount: 4},
            {id: "activity-watch", appId: "watch", appName: "Watch together", participantCount: 5}
        ]});
        const list = load("ChannelList", {width: 220, height: 320}, testCase.Window.contentItem);
        try {
            const flow = child(list, "channelActivityChips");
            const chips = [];
            const collect = item => {
                if (item.objectName === "channelActivityIndicator")
                    chips.push(item);
                for (const nested of item.children)
                    collect(nested);
            };
            tryVerify(() => {
                chips.length = 0;
                collect(flow);
                return chips.length === 4;
            });
            verify(waitForRendering(list));
            flow.forceLayout();
            compare(chips.filter(chip => chip.current).length, 1);
            const joined = chips.find(chip => chip.current);
            verify(joined.joined);
            compare(joined.Accessible.name, "Shared activity, 2 joined");
            compare(child(joined, "activityServerIcon").source,
                "https://api.example/gateway/activities/apps/sample-app/icon.svg");
            tryVerify(() => flow.height > Theme.controlHeightCompact);
            tryVerify(() => child(list, "addChannelActivityButton").visible);
            for (const chip of chips)
                verify(chip.implicitWidth < 64);
        } finally {
            list.destroy();
        }
    }

    function test_activityChipsAndAddButtonAreHiddenWhenChannelHasNoActivities() {
        connectedCall([]);
        directory.selectedServerId = 1;
        directory.voiceChannels = [{id: 10, name: "Lounge"}];
        directory.canConnectChannels = true;
        session.activities.setAvailable(true);
        const list = load("ChannelList", {width: 240, height: 320}, testCase.Window.contentItem);
        try {
            const flow = child(list, "channelActivityChips");
            verify(flow !== null);
            compare(flow.visible, false);
            compare(child(list, "addChannelActivityButton").visible, false);
        } finally {
            list.destroy();
        }
    }

    function test_textChannelSectionSelectsAndMarksUnread() {
        directory.selectedServerId = 1;
        session.messages.fillTextChannels([
            { id: 20, name: "general", unread: false, selected: true },
            { id: 21, name: "news", unread: true }
        ]);
        const list = load("ChannelList", { session: session, width: 240, height: 400 },
                          testCase.Window.contentItem);
        compare(list.contentItem.boundsBehavior, Flickable.DragAndOvershootBounds);
        compare(child(list, "textChannelsHeader").visible, true);
        const collect = (item, found) => {
            if (item.objectName === "textChannelRow")
                found.push(item);
            for (const nested of item.children)
                collect(nested, found);
            return found;
        };
        let rows = [];
        tryVerify(() => {
            rows = collect(list, []);
            return rows.length === 2;
        });
        compare(findChild(rows[0], "textChannelUnreadPill").visible, false);
        compare(findChild(rows[1], "textChannelUnreadPill").visible, true);
        mouseClick(rows[1]);
        compare(directory.selectedChannelId, 21);

        list.textCollapsed = true;
        compare(rows[0].visible, true, "the open channel stays");
        compare(rows[1].visible, false);

        // A server without text channels shows no empty section.
        session.messages.fillTextChannels([]);
        tryCompare(child(list, "textChannelsHeader"), "visible", false);
        compare(child(list, "voiceChannelsHeader").visible, true);
        list.destroy();
    }

    function test_homeListsDirectConversationsAndOpensOne() {
        session.messages.fillConversations([
            { id: 7, groupId: -1, displayName: "Bob", username: "bob", unread: true }
        ]);
        const list = load("ChannelList", { session: session, width: 240, height: 400 },
                          testCase.Window.contentItem);
        const direct = child(list, "homeDirectList");
        compare(direct.visible, true);
        compare(child(list, "textChannelsHeader").visible, false);
        compare(child(list, "voiceChannelsHeader").visible, false);
        const conversations = child(direct, "directRows");
        tryVerify(() => conversations.itemAtIndex(0) !== null);
        mouseClick(conversations.itemAtIndex(0));
        tryCompare(session, "openDirectCalls", 1);
        compare(session.lastDirectUserId, 7);
        compare(session.content, App.Session.Content.Direct);

        let asked = 0;
        list.newMessageRequested.connect(() => ++asked);
        mouseClick(child(direct, "directSearchButton"));
        compare(asked, 1);
        list.destroy();
    }

    function test_homeButtonShowsUnreadDirectMessages() {
        const column = load("ServerColumn", { directory: directory, width: 72, height: 400 },
                            testCase.Window.contentItem);
        const badge = child(column, "homeUnreadBadge");
        compare(badge.visible, false);
        session.messages.directUnread = true;
        compare(badge.visible, true);
        session.messages.directUnread = false;
        compare(badge.visible, false);
        column.destroy();
    }

    function test_aLongPressOnAVoiceMemberOpensItsMenuOutsideACall() {
        const row = load("MemberRow", {
            key: "u:9",
            label: "Bob",
            avatarUrl: "",
            voice: App.VoiceMode.Active,
            streaming: false,
            camera: false,
            speaking: false,
            isYou: false,
            inCall: true,
            width: 240
        }, testCase.Window.contentItem);
        let menus = 0;
        let profiles = 0;
        row.menuRequested.connect(() => ++menus);
        row.profileRequested.connect(() => ++profiles);
        const hold = () => {
            mousePress(row, 100, 10);
            wait(Qt.styleHints.mousePressAndHoldInterval + 200);
            mouseRelease(row, 100, 10);
        };
        hold();
        compare(menus, 1);
        compare(profiles, 0);
        row.inCall = false;
        hold();
        compare(menus, 2);
        compare(profiles, 0);
        row.destroy();
    }

    function test_channelRowsExposeAccessibleNamesAndPressAction() {
        directory.selectedServerId = 1;
        session.messages.fillTextChannels([
            { id: 20, name: "general-chat", unread: false, selected: true },
            { id: 21, name: "announcements", unread: false, selected: false }
        ]);
        directory.voiceChannels = [
            { id: 91, name: "soak-main" },
            { id: 92, name: "soak-alt" }
        ];
        directory.selectedChannelId = 92;
        const list = load("ChannelList", { session: session, width: 240, height: 400 },
                          testCase.Window.contentItem);
        try {
            const collect = (item, name, found) => {
                if (item.objectName === name)
                    found.push(item);
                for (const nested of item.children)
                    collect(nested, name, found);
                return found;
            };
            let textRows = [];
            let voiceRows = [];
            tryVerify(() => {
                textRows = collect(list, "textChannelRow", []);
                voiceRows = collect(list, "voiceChannelRow", []);
                return textRows.length === 2 && voiceRows.length === 2;
            });

            compare(textRows[0].Accessible.role, Accessible.ListItem);
            compare(textRows[0].Accessible.name, "general-chat");
            compare(textRows[0].Accessible.selected, true);
            compare(textRows[1].Accessible.role, Accessible.ListItem);
            compare(textRows[1].Accessible.name, "announcements");
            compare(textRows[1].Accessible.selected, false);

            compare(voiceRows[0].Accessible.role, Accessible.ListItem);
            compare(voiceRows[0].Accessible.name, "soak-main");
            compare(voiceRows[0].Accessible.selected, false);
            compare(voiceRows[1].Accessible.role, Accessible.ListItem);
            compare(voiceRows[1].Accessible.name, "soak-alt");
            compare(voiceRows[1].Accessible.selected, true);

            textRows[1].Accessible.pressAction();
            compare(directory.selectedChannelId, 21);

            const joinsBefore = session.joinVoiceChannelCalls;
            voiceRows[0].Accessible.pressAction();
            compare(directory.selectedChannelId, 91);
            compare(session.joinVoiceChannelCalls, joinsBefore + 1);
        } finally {
            list.destroy();
        }
    }
}
