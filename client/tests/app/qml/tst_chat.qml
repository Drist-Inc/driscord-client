import QtQuick
import QtQuick.Controls.Basic
import QtMultimedia
import QtQuick.Dialogs
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "Chat"

    readonly property QtObject messages: session.messages
    // A 1x1 GIF of two frames.
    readonly property string gifHex: "47494638396101000100800000000000ffffff" + "21ff0b4e45545343415045322e300301000000" + "21f904000a0000002c0000000001000100000202440100" + "21f904000a0000002c00000000010001000002024c0100" + "3b"

    property var created: []

    function test_switchingVideosClearsThePreviousTimelineWhileLoading() {
        const player = load("AttachmentPlayer");
        const controls = load("PlaybackControls", {player: player, width: 500, combinedTime: true},
            testCase.Window.contentItem);
        try {
            const clip = Qt.resolvedUrl("../fixtures/stream.mp4").toString();
            player.open(81, clip);
            tryCompare(player, "duration", 60000);
            const time = child(controls, "playbackTime");
            const seek = child(controls, "playbackSeek");
            tryVerify(() => time.text.endsWith("/ 1:00"));

            player.open(82, Qt.resolvedUrl("../fixtures/activity.webm").toString());
            compare(player.mediaStatus, MediaPlayer.LoadingMedia);
            compare(time.text, "0:00 / 0:00");
            verify(!seek.enabled);
            tryVerify(() => time.text.endsWith("/ 0:01"));
        } finally {
            controls.destroy();
            player.destroy();
        }
    }

    function test_videoSeekTargetIsSharedUntilPresentationConfirmsIt() {
        const player = load("AttachmentPlayer");
        const inline = load("PlaybackControls", {player: player, width: 500, combinedTime: true}, testCase.Window.contentItem);
        const wide = load("PlaybackControls", {player: player, width: 700, y: 60, combinedTime: true}, testCase.Window.contentItem);
        try {
            player.open(81, Qt.resolvedUrl("../fixtures/stream.mp4").toString());
            tryCompare(player, "hasVideo", true);
            tryCompare(player, "seekable", true);
            player.pause();
            tryCompare(player, "playing", false);
            const inlineSeek = child(inline, "playbackSeek");
            const wideSeek = child(wide, "playbackSeek");
            const time = child(inline, "playbackTime");
            const before = time.text;

            const center = inlineSeek.height / 2;
            mousePress(inlineSeek, inlineSeek.width * 0.25, center);
            mouseMove(inlineSeek, inlineSeek.width * 0.75, center);
            verify(inlineSeek.position > 0.6);
            compare(time.text, before, "the video clock stays on the displayed frame while dragging");
            mouseRelease(inlineSeek, inlineSeek.width * 0.75, center);
            compare(time.text, before, "the video clock does not preview a pending target");

            inline.seekTo(45000);
            compare(player.pendingSeekPosition, 45000);
            compare(inlineSeek.value, 45000);
            compare(wideSeek.value, 45000);
            compare(time.text, before, "the caption follows the frame while both thumbs retain the target");
            player.presentationPositionChanged();
            compare(inlineSeek.value, 45000, "an old frame notification does not move the target thumb");
            compare(wideSeek.value, 45000);

            // Confirm a target near the current presentation without a render surface.
            player.pendingSeekPosition = player.presentationPosition + 400;
            player.presentationPositionChanged();
            compare(player.pendingSeekPosition, -1);
            compare(inlineSeek.value, player.presentationPosition);
            compare(wideSeek.value, player.presentationPosition);

            wide.seekTo(20000);
            compare(inlineSeek.value, 20000);
            compare(wideSeek.value, 20000);
            player.errorOccurred(MediaPlayer.ResourceError, "test error");
            compare(player.pendingSeekPosition, -1);
            inline.seekTo(30000);
            player.close();
            compare(player.pendingSeekPosition, -1);

            player.open(82, sound("pending-audio.wav"));
            tryCompare(player, "hasVideo", false);
            tryCompare(player, "seekable", true);
            player.pause();
            wide.seekTo(12000);
            compare(player.pendingSeekPosition, -1, "audio seeks keep their existing immediate timeline");
            tryCompare(player, "position", 12000);
            compare(inlineSeek.value, player.presentationPosition);
        } finally {
            inline.destroy();
            wide.destroy();
            player.destroy();
        }
    }

    function test_savedMessagesHidePeerActions() {
        messages.place = App.Messages.Place.Direct;
        messages.savedMessages = true;
        messages.title = "Saved Messages";
        const view = chat();
        compare(child(view, "chatPeerAvatar").visible, false);
        compare(child(view, "chatTitle").text, "Saved Messages");
        compare(child(view, "chatCallButton").visible, false);
        view.destroy();
    }

    function test_enteringChatFocusesComposer() {
        const view = chat();
        const input = child(view, "chatInputArea");
        tryCompare(input, "activeFocus", true);
        keyClick(Qt.Key_H);
        compare(input.text, "h");
        view.openSearch();
        tryCompare(child(view, "messageSearchInput"), "activeFocus", true);
        messages.title = "Renamed channel";
        settle();
        compare(child(view, "messageSearchInput").activeFocus, true);
        messages.channelId = 8;
        tryCompare(input, "activeFocus", true);
        view.visible = false;
        view.forceActiveFocus();
        view.visible = true;
        tryCompare(input, "activeFocus", true);
    }

    function test_latestMessagesAndComposerUseScaledSpacing_data() {
        return [{tag: "desktop", mobile: false, scale: 1}, {tag: "desktop-scaled", mobile: false, scale: 1.5},
                {tag: "mobile", mobile: true, scale: 1}, {tag: "mobile-scaled", mobile: true, scale: 1.5}];
    }

    function test_latestMessagesAndComposerUseScaledSpacing(data) {
        const previousScale = Theme.uiScale;
        Theme.uiScale = data.scale;
        try {
            messages.fillMessages([message(1)]);
            const view = chat({mobile: data.mobile});
            const list = child(view, "messageList");
            const typing = child(view, "typingIndicator");
            const composer = child(view, "composer");
            settle();
            const listBottom = list.mapToItem(view, 0, list.height).y;
            const composerTop = composer.mapToItem(view, 0, 0).y;
            fuzzyCompare(composerTop - listBottom, typing.height, 1, "only one line separates the transcript from the composer");
            fuzzyCompare(view.height - composer.mapToItem(view, 0, composer.height).y, Theme.space16, 1);
            messages.typingText = "Anna is typing…";
            settle();
            fuzzyCompare(list.mapToItem(view, 0, list.height).y, listBottom, 1, "typing does not move the newest message");
            view.destroy();
        } finally {
            Theme.uiScale = previousScale;
        }
    }

    function test_searchFieldHasGapBelowHeaderDivider() {
        channel();
        messages.searching = false;
        messages.searchResults = [];
        const view = chat();
        view.openSearch();
        const panel = child(view, "messageSearchPanel");
        const divider = child(view, "chatHeaderDivider");
        const searchRow = child(view, "messageSearchRow");
        const search = child(view, "messageSearchInput");
        const results = child(view, "messageSearchResults");
        tryCompare(search, "visible", true);
        tryVerify(() => searchRow.height > 0 && search.height > 0);
        waitForPolish(testCase.Window.window);
        const headerBottom = divider.mapToItem(view, 0, divider.height).y;
        const searchTop = search.mapToItem(view, 0, 0).y;
        verify(searchTop - headerBottom >= Theme.space8,
               "search begins %1px below the header divider; expected at least %2px"
                   .arg(searchTop - headerBottom).arg(Theme.space8));
        compare(search.placeholderText, "Search in this conversation");
        compare(results.visible, false, "an empty desktop search does not reserve a results viewport");
        const status = child(view, "messageBrowseStatus");
        compare(status.visible, false, "an empty query has no extra prompt below the field");
        verify(panel.height <= searchRow.height + Theme.space4,
               "an empty search panel contains only its field row and normal spacing");

        const conversationPane = child(view, "chatConversationPane");
        const panelBottom = panel.mapToItem(view, 0, panel.height).y;
        const conversationTop = conversationPane.mapToItem(view, 0, 0).y;
        verify(conversationTop - panelBottom >= Theme.space8,
               "the conversation pane starts below the search panel bottom padding");

        messages.searching = true;
        tryCompare(results, "visible", true, 1000,
                   "the results area opens while a query is loading");
        tryCompare(status, "visible", true);
        compare(status.text, "Loading…");
        tryVerify(() => results.height >= 200, 5000,
                  "the loading results viewport receives its preferred height");
        messages.searching = false;
        messages.searchResults = [{id: 99, author: "Anna", text: "hello", time: "Today"}];
        tryCompare(results, "count", 1);
        compare(results.visible, true);
        compare(status.visible, false, "results do not leave an empty status row");
        tryVerify(() => results.height >= 200, 5000, "results retain their viewport when a hit arrives");
        messages.searchResults = [];
        search.text = "missing phrase";
        tryCompare(status, "visible", true);
        compare(status.text, "No messages found");
        view.destroy();
    }

    function test_chatTextScaleDoesNotResizeTheHeader() {
        const previousAppearance = Theme.appearance;
        messages.fillMessages([message(1)]);
        const view = chat();
        try {
            const body = child(rowAt(view, 0), "messageBody");
            const input = child(view, "chatInputArea");
            const title = child(view, "chatTitle");
            const originalTitleSize = title.font.pixelSize;
            Theme.appearance = Object.assign({}, previousAppearance, {chatTextScale: 1.4});
            compare(body.font.pixelSize, Math.round(Theme.fontLg * 1.4));
            compare(input.font.pixelSize, body.font.pixelSize);
            compare(title.font.pixelSize, originalTitleSize);
        } finally {
            Theme.appearance = previousAppearance;
            view.destroy();
        }
    }

    function test_homeSearchLauncherMatchesMessageSearchField() {
        const previousLanguage = languageSettings.language;
        languageSettings.language = "ru";
        messages.place = App.Messages.Place.Direct;
        messages.peerId = 5;
        messages.title = "kira";
        messages.searching = false;
        messages.searchResults = [];
        messages.fillMessages(history(10, 10));
        messages.fillConversations(Array.from({length: 20}, (_, index) => ({
            id: index === 0 ? -1 : index,
            displayName: index === 0 ? "Saved Messages" : "Conversation " + index,
            savedMessages: index === 0,
            groupId: -1,
            status: "offline"
        })));
        const window = testCase.Window.window;
        session.directory.selectedServerId = -1;
        const sidebar = make("Sidebar", {
            x: 0,
            y: 0,
            width: 280,
            height: 560,
            session: session
        }, window.contentItem);
        const view = chat({ x: 280, y: 0, width: 820, height: 560 });
        view.openSearch();

        const directList = child(sidebar, "homeDirectList");
        const launcher = child(directList, "directSearchButton");
        const label = child(directList, "directSearchLabel");
        const content = child(directList, "directSearchContent");
        const field = child(view, "messageSearchInput");
        tryCompare(field, "visible", true);
        waitForPolish(window);

        compare(launcher.text, field.placeholderText);
        compare(label.text, field.placeholderText);
        compare(label.text, "Поиск в переписке");
        compare(label.font.pixelSize, field.font.pixelSize);
        compare(launcher.height, field.height);
        verify(Qt.colorEqual(launcher.background.color, field.background.color));
        compare(launcher.background.border.width, 1,
                "the conversation search launcher keeps a visible field outline");
        verify(Qt.colorEqual(launcher.background.border.color, Theme.popupBorder),
               "the idle search outline uses the field border color");
        const contentPosition = content.mapToItem(launcher, 0, 0);
        verify(Math.abs(contentPosition.x + content.width / 2 - launcher.width / 2) <= 1,
               "the launcher icon and label are centered as a group");
        verify(Math.abs(contentPosition.y + content.height / 2 - launcher.height / 2) <= 1,
               "the launcher content is vertically centered");
        const launcherCenter = launcher.mapToItem(window.contentItem, 0, 0).y + launcher.height / 2;
        const fieldCenter = field.mapToItem(window.contentItem, 0, 0).y + field.height / 2;
        verify(Math.abs(launcherCenter - fieldCenter) <= 1,
               "the hosted sidebar launcher aligns with the conversation search field");

        const heading = child(directList, "directHeading");
        const list = child(directList, "directRows");
        const savedMessagesRow = list.itemAtIndex(0);
        tryVerify(() => savedMessagesRow !== null && list.contentHeight > list.height);
        const headingBottom = heading.mapToItem(directList, 0, heading.height).y;
        const rowTop = savedMessagesRow.mapToItem(directList, 0, 0).y;
        verify(rowTop - headingBottom >= Theme.space8,
               "Saved Messages starts below the conversations heading with a clear gap");
        compare(list.clip, true, "scrolling rows are clipped below the fixed heading");
        compare(savedMessagesRow.objectName, "directRow");
        compare(child(savedMessagesRow, "directRowName").text, "Saved Messages");
        const browsePanel = child(view, "messageSearchPanel");
        const messageList = child(view, "messageList");
        const latestMessage = rowAt(view, 0);
        const latestAvatar = child(latestMessage, "messageAvatar");
        const panelBottom = browsePanel.mapToItem(view, 0, browsePanel.height).y;
        const messageListTop = messageList.mapToItem(view, 0, 0).y;
        verify(messageListTop - panelBottom >= Theme.space8,
               "the message list starts below the search panel bottom gap");
        verify(latestAvatar.mapToItem(view, 0, 0).y >= panelBottom + Theme.space8,
               "a visible message avatar cannot draw into the search panel bottom gap");

        const previousContent = session.content;
        session.content = App.Session.Content.Home;
        const contentPanel = make("ContentPanel", {
            x: -300,
            y: 0,
            width: 280,
            height: 560,
            audio: audio,
            media: media,
            videoSinks: videoSinks,
            avatarTint: avatarTint,
            session: session
        }, window.contentItem);
        const fallbackLauncher = child(contentPanel, "directSearchButton");
        const fallbackCenter = fallbackLauncher.mapToItem(window.contentItem, 0, 0).y
            + fallbackLauncher.height / 2;
        compare(fallbackCenter, Theme.navigationHeaderHeight / 2,
                "the ContentPanel fallback keeps the launcher centered in its own header");
        contentPanel.destroy();
        session.content = previousContent;

        spy.target = directList;
        spy.signalName = "searchRequested";
        spy.clear();
        mouseClick(launcher);
        compare(spy.count, 1, "the launcher still opens conversation search");
        languageSettings.language = previousLanguage;
        view.destroy();
        sidebar.destroy();
    }

    function test_mobileGroupedBubblesStaySeparatedAfterScrolling() {
        const rows = history(120, 120);
        rows[0] = message(120, {grouped: true, mine: true});
        rows[1] = message(119, {mine: true, html: "a &amp; b<br>c"});
        messages.fillMessages(rows);
        const view = chat({mobile: true, width: 360, height: 640});
        const list = child(view, "messageList");
        const bar = child(list, "messageScrollBar");
        tryVerify(() => bar.thin && !bar.interactive && !bar.reservesSpace);
        rowAt(view, 0);
        list.positionViewAtIndex(70, ListView.Center);
        rowAt(view, 70);
        list.positionViewAtBeginning();
        const newest = rowAt(view, 0);
        const older = rowAt(view, 1);
        compare(newest.id, 120);
        const plain = child(newest, "messageBody");
        compare(plain.textFormat, TextEdit.AutoText);
        plain.selectAll();
        compare(plain.selectedText, "hello 120");
        const formatted = child(older, "messageBody");
        compare(formatted.textFormat, TextEdit.AutoText);
        compare(formatted.getText(0, formatted.length).replace(/\u2028/g, "\n"), "a & b\nc");
        const top = child(newest, "messageBlock");
        const previous = child(older, "messageBlock");
        const gap = top.mapToItem(list, 0, 0).y - previous.mapToItem(list, 0, previous.height).y;
        verify(gap >= Theme.space4);
        compare(child(newest, "messageFlash").opacity, 0);
        view.destroy();
    }

    function test_mobileReusedBubbleDoesNotDisplaySerializedHtml() {
        messages.fillMessages([message(1, {html: '<a href="user:2">@anna</a>'})]);
        const view = chat({mobile: true, width: 360, height: 640});
        const row = rowAt(view, 0);
        const body = child(row, "messageBody");
        const height = body.height;
        for (let i = 0; i < 5; ++i) {
            compare(body.getText(0, body.length), "@anna");
            row.html = "short reply";
            compare(body.getText(0, body.length), "short reply");
            fuzzyCompare(body.height, height, 1);
            row.html = "a &amp; b";
            compare(body.getText(0, body.length), "a & b");
            row.html = "short reply";
            row.edited = true;
            verify(body.getText(0, body.length).startsWith("short reply "));
            row.edited = false;
            compare(body.getText(0, body.length), "short reply");
            row.html = '<a href="user:2">@anna</a>';
        }
        view.destroy();
    }

    function test_mixedHeightRowsKeepTheirPositionAfterReversal_data() {
        return [{tag: "mobile", mobile: true}, {tag: "desktop", mobile: false}];
    }

    function test_mixedHeightRowsKeepTheirPositionAfterReversal(data) {
        messages.autoPlayMedia = false;
        const rows = history(100, 100);
        for (let i = 0; i < rows.length; ++i) {
            const kind = i % 13;
            const row = rows[i];
            row.grouped = i % 4 !== 3;
            row.day = kind === 5 ? "Oct 18" : "";
            if (kind === 6 || kind === 7) {
                row.html = "";
                row.attachments = [attachment(i + 1, kind === 6 ? "image" : "animation",
                                              {width: 756, height: kind === 6 ? 472 : 654})];
            } else if (kind < 6) {
                row.html = '<a href="https://example.test/">https://example.test/long-wrapping-link-1234567</a>';
            }
        }
        messages.fillMessages(rows);
        const view = chat({mobile: data.mobile, width: data.mobile ? 412 : 960, height: 812});
        const list = child(view, "messageList");
        rowAt(view, 0);
        // contentY alone misses jumps when a row outside the viewport changes height.
        for (const step of [-54, 54]) {
            for (let i = 0; i < 72; ++i) {
                const anchor = list.itemAt(list.width / 2, list.contentY + list.height / 2);
                verify(anchor !== null);
                const id = anchor.id;
                const y = anchor.mapToItem(list, 0, 0).y;
                list.contentY += step;
                settle();
                compare(anchor.id, id);
                fuzzyCompare(anchor.mapToItem(list, 0, 0).y, y - step, 1, "the visible row must move with the list");
            }
        }
        view.destroy();
    }

    function test_mobileScrollPreservesSelection_data() {
        return [{tag: "edge"}, {tag: "messageBody"}, {tag: "messageAuthor"}, {tag: "selectedMessage"}];
    }

    function test_mobileScrollPreservesSelection(data) {
        failOnWarning(/.*Binding loop detected.*/);
        messages.fillMessages(history(80, 80));
        const view = chat({mobile: true, width: 360, height: 640});
        const list = child(view, "messageList");
        const row = rowAt(view, 3);
        const body = child(row, "messageBody");
        const selected = data.tag === "selectedMessage";
        if (selected) {
            view.toggleMessage(row);
            settle();
        }
        body.forceActiveFocus(Qt.OtherFocusReason);
        body.selectAll();
        tryCompare(body, "activeFocus", true);
        body.select(1, 4);
        compare(body.selectedText, "ell");
        const start = list.contentY;
        const touch = touchEvent(list);
        const from = data.tag === "edge" ? Qt.point(3, 180)
            : child(rowAt(view, 4), selected ? "messageBody" : data.tag).mapToItem(list, 8, 8);
        const x = Math.round(from.x);
        const y = Math.round(from.y);
        touch.press(0, list, x, y).commit();
        touch.move(0, list, x, y + 48).commit();
        touch.move(0, list, x, y + 108).commit();
        tryVerify(() => list.contentY < start - 10);
        compare(body.selectedText, "ell");
        compare(body.activeFocus, false);
        touch.move(0, list, x, y + 30).commit();
        touch.release(0, list, x, y + 30).commit();
        list.cancelFlick();
        tryCompare(list, "moving", false);
        const top = body.mapToItem(list, 0, 0).y;
        verify(top >= 0 && top + body.height <= list.height);
        tryCompare(body, "activeFocus", true);
        compare(body.selectedText, "ell");
        compare(view.menuVisible, false);

        list.positionViewAtIndex(72, ListView.Center);
        tryVerify(() => list.itemAtIndex(3) === null);
        wait(180);
        verify(!child(rowAt(view, 72), "messageBody").hasSelection);
        verify(view.pausedSelection !== null);
        if (selected)
            compare(view.selectedFragment(), "ell");
        list.positionViewAtBeginning();
        const restored = child(rowAt(view, 3), "messageBody");
        tryCompare(restored, "activeFocus", true);
        compare(restored.selectedText, "ell");
        compare(restored.selectionStart, 1);
        compare(restored.selectionEnd, 4);
        compare(view.textSelectionOwner, restored);
        const other = child(rowAt(view, 1), "messageBody");
        const tap = touchEvent(other);
        tap.press(0, other, 8, 8).commit();
        tap.release(0, other, 8, 8).commit();
        tryCompare(restored, "selectedText", "");
        compare(view.menuVisible, false);
        if (selected) {
            compare(view.selectedMessageIds, [77]);
            verify(view.handleBack());
            compare(view.selecting, false);
        }
        view.destroy();
    }

    function test_mobileFastFlicksReverseWithoutReboundingAtLatest() {
        messages.fillMessages(history(140, 140));
        const view = chat({mobile: true, width: 360, height: 640});
        const list = child(view, "messageList");
        rowAt(view, 0);
        list.positionViewAtBeginning();
        settle();
        const latest = list.contentY;
        const x = Math.floor(list.width / 2);
        const y = Math.floor(list.height / 2);
        const touch = touchEvent(list);
        function swipe(direction) {
            touch.press(0, list, x, y).commit();
            wait(10);
            // The previous flick may advance until this press is delivered.
            const start = list.contentY;
            touch.move(0, list, x, y + 48 * direction).commit();
            wait(10);
            touch.move(0, list, x, y + 120 * direction).commit();
            wait(10);
            // Check the drag while the finger is down. After release the next
            // animation tick can already include kinetic travel on a busy runner.
            const target = Math.min(latest, start - direction * 120);
            fuzzyCompare(list.contentY, target, 2, "each swipe follows the finger to the edge");
            touch.release(0, list, x, y + 120 * direction).commit();
            verify(list.contentY <= latest + 1);
        }
        swipe(-1);
        fuzzyCompare(list.contentY, latest, 1, "no empty space below the latest message");
        for (const direction of [1, -1]) {
            for (let i = 0; i < 5; ++i)
                swipe(direction);
        }
        list.cancelFlick();
        tryVerify(() => !list.moving);
        const newest = rowAt(view, 0);
        verify(newest.listMoving, "media stays paused between consecutive swipes");
        tryCompare(newest, "listMoving", false);
        list.contentY = latest - 45;
        list.flick(0, -3500);
        tryCompare(list, "atYEnd", true);
        verify(list.contentY <= latest + 1, "the kinetic scroll must not reveal an empty strip");
        tryCompare(list, "moving", false);
        fuzzyCompare(list.contentY, latest, 1);
        view.destroy();
    }

    function test_mouseDragKeepsHistoryStillAndTouchDragScrolls() {
        messages.fillMessages(history(80, 80));
        const view = chat({ mobile: false });
        const list = child(view, "messageList");
        rowAt(view, 0);
        list.positionViewAtIndex(30, ListView.Center);
        rowAt(view, 30);
        verify(!list.atYBeginning && !list.atYEnd);

        // The left gutter has no selectable text, link, or scrollbar to take the press.
        const x = Theme.space4;
        const y = Math.floor(list.height / 2);
        const start = list.contentY;
        mouseDrag(list, x, y, 0, -96);
        compare(list.contentY, start);
        compare(list.dragging, false);

        const touch = touchEvent(list);
        touch.press(0, list, x, y).commit();
        touch.move(0, list, x, y - 32).commit();
        touch.move(0, list, x, y - 96).commit();
        touch.release(0, list, x, y - 96).commit();
        tryVerify(() => Math.abs(list.contentY - start) > 1);
        view.destroy();
    }

    function test_mouseWheelAnimatesHistoryInBothDirectionsAndSettlesAtBounds() {
        messages.fillMessages(history(80, 80));
        const view = chat();
        const list = child(view, "messageList");
        rowAt(view, 0);
        list.positionViewAtBeginning();
        settle();
        const start = list.contentY;
        mouseWheel(list, list.width / 2, list.height / 2, 0, 120);
        tryVerify(() => list.moving && Math.abs(list.contentY - start) > 1);
        tryVerify(() => !list.moving);
        const afterForward = list.contentY;
        mouseWheel(list, list.width / 2, list.height / 2, 0, -120);
        tryVerify(() => list.moving && Math.abs(list.contentY - afterForward) > 1);
        tryVerify(() => !list.moving);
        tryVerify(() => Math.abs(list.contentY - start) < Math.abs(afterForward - start));
        list.maximumFlickVelocity = 10000;
        mouseWheel(list, list.width / 2, list.height / 2, 0, -12000);
        tryCompare(list, "atYEnd", true);
        mouseWheel(list, list.width / 2, list.height / 2, 0, 12000);
        tryCompare(list, "atYBeginning", true);
    }

    function test_messageRowsHaveNoHoverToolbarAndFooterStaysAtBottom() {
        const longText = "A long message that wraps into multiple lines. ".repeat(12);
        messages.fillMessages([message(2, {text: longText, html: longText, time: "Today at 14:02", mine: true}),
                               message(1, {text: longText, html: longText, grouped: true})]);
        const view = chat();
        const list = child(view, "messageList");
        rowAt(view, 0);
        list.positionViewAtBeginning();
        settle();

        const row = rowAt(view, 0);
        const footer = child(row, "messageFooter");
        const time = child(footer, "messageTime");
        const status = child(footer, "messageDeliveryStatus");
        compare(findChild(row, "messageToolbar"), null);
        compare(time.text, "Today at 14:02");
        tryVerify(() => footer.height > 0 && status.visible);
        const footerBottom = footer.mapToItem(row, 0, footer.height).y;
        verify(footerBottom <= row.height + 1, "the timestamp and status stay inside the row footer");
        verify(status.mapToItem(footer, 0, 0).x > time.mapToItem(footer, 0, 0).x,
               "the delivery status follows the timestamp at the right edge");

        const x = list.width / 2;
        const y = list.height / 2;
        mouseMove(list, x, y);
        compare(findChild(row, "messageToolbar"), null);

        mouseWheel(list, x, y, 0, 120);
        tryCompare(list, "moving", true);
        compare(findChild(row, "messageToolbar"), null);
        tryCompare(list, "moving", false);
        view.destroy();
    }

    function test_messageFooterShowsCompactClockAndKeepsFullTimeInTooltip() {
        messages.fillMessages([message(1, {time: "Today at 14:02", clockTime: "14:02"})]);
        const view = chat();
        const list = child(view, "messageList");
        const scrollbar = child(list, "messageScrollBar");
        const time = child(rowAt(view, 0), "messageTime");
        compare(time.text, "14:02");
        const timeRight = time.mapToItem(list, time.width, 0).x;
        verify(scrollbar.x - timeRight >= Theme.space4, "the clock has a gap before the scrollbar");
        mouseMove(time, time.width / 2, time.height / 2);
        tryVerify(() => findChild(time, "messageTimeTooltip") !== null);
        const tooltip = child(time, "messageTimeTooltip");
        tryCompare(tooltip, "visible", true);
        compare(tooltip.text, "Today at 14:02");
        const tooltipRight = time.mapToItem(list, tooltip.x + tooltip.width, 0).x;
        verify(scrollbar.x - tooltipRight >= Theme.space4, "the full date also clears the scrollbar");
        view.destroy();
    }

    function test_shortDesktopMessageKeepsTheClockOnTheTextLine_data() {
        return [{tag: "with avatar", grouped: false, kind: ""},
                {tag: "grouped", grouped: true, kind: ""},
                {tag: "system join", grouped: false, kind: "join"}];
    }

    function test_shortDesktopMessageKeepsTheClockOnTheTextLine(data) {
        messages.fillMessages([message(1, {html: "A short line", text: "A short line", grouped: data.grouped,
                                          kind: data.kind, clockTime: "14:02"})]);
        const view = chat();
        const row = rowAt(view, 0);
        const body = child(row, "messageBody");
        const time = child(row, "messageTime");
        const block = child(row, "messageBlock");
        const bodyTop = body.mapToItem(row, 0, 0).y;
        const timeTop = time.mapToItem(row, 0, 0).y;

        verify(timeTop < bodyTop + body.height && timeTop + time.height > bodyTop,
               "a short message does not gain an extra line for its clock");
        verify(time.mapToItem(row, 0, 0).x >= body.mapToItem(row, body.contentWidth, 0).x,
               "the clock leaves the text unobstructed");
        const avatar = findChild(row, "messageAvatar");
        if (avatar && avatar.visible) {
            verify(avatar.mapToItem(row, 0, avatar.height).y <= row.height,
                   "a compact row still contains its avatar");
            fuzzyCompare(block.height - avatar.mapToItem(block, 0, avatar.height).y,
                         block.contentPadding, 1,
                         "a short row keeps the avatar's lower inset proportional to its message padding");
        }
        view.destroy();
    }

    function test_messageRowBottomInsetMatchesItsContentPadding_data() {
        return [{tag: "avatar"}, {tag: "grouped", grouped: true}, {tag: "system", kind: "join"},
                {tag: "reply", reply: true}, {tag: "attachment", attachment: true}, {tag: "reactions", reactions: true}];
    }

    function test_messageRowBottomInsetMatchesItsContentPadding(data) {
        const fields = {html: "A short line", text: "A short line", grouped: data.grouped ?? false,
                        kind: data.kind ?? ""};
        if (data.reply) {
            fields.replyId = 2;
            fields.replyAuthorName = "kira";
            fields.replyExcerpt = "Original message";
        }
        if (data.attachment)
            fields.attachments = [attachment(41, "file")];
        if (data.reactions)
            fields.reactions = [{emoji: "👍", graphic: "", count: 1, mine: false, who: "kira"}];
        messages.fillMessages([message(1, fields)]);
        const view = chat();
        const row = rowAt(view, 0);
        const block = child(row, "messageBlock");
        const content = child(row, "messageContent");
        const footer = child(row, "messageFooter");
        let contentBottom = Math.max(content.mapToItem(block, 0, content.height).y,
                                     footer.mapToItem(block, 0, footer.height).y);
        const avatar = findChild(row, "messageAvatar");
        const systemIcon = findChild(row, "messageSystemIcon");
        if (avatar && avatar.visible)
            contentBottom = Math.max(contentBottom, avatar.mapToItem(block, 0, avatar.height).y);
        if (systemIcon && systemIcon.visible)
            contentBottom = Math.max(contentBottom, systemIcon.mapToItem(block, 0, systemIcon.height).y);
        const check = findChild(row, "messageSelectionCheck");
        if (check)
            contentBottom = Math.max(contentBottom, block.contentPadding + check.height);
        else if (!row.mobile)
            contentBottom = Math.max(contentBottom, block.contentPadding + Theme.dp(20));
        fuzzyCompare(block.height - contentBottom, block.contentPadding, 1,
                     "%1 row bottom inset follows its content padding".arg(data.tag));
        view.destroy();
    }

    function test_desktopSelectionKeepsPaddingAndAlignsTheCheckWithTheFooter_data() {
        return [{tag: "text"}, {tag: "attachment", withAttachment: true}];
    }

    function test_desktopSelectionKeepsPaddingAndAlignsTheCheckWithTheFooter(data) {
        messages.fillMessages([message(1, {
            html: "zzz", text: "zzz", mine: true, clockTime: "14:02", day: "Today",
            attachments: data.withAttachment ? [attachment(41, "image", {width: 320, height: 180})] : []
        })]);
        const view = chat();
        const row = rowAt(view, 0);
        view.toggleMessage(row);
        settle();
        const block = child(row, "messageBlock");
        const avatar = child(row, "messageAvatar");
        const body = child(row, "messageBody");
        const footer = child(row, "messageFooter");
        const check = child(row, "messageSelectionCheck");

        verify(avatar.mapToItem(block, 0, 0).y >= Theme.space8, "the avatar has space inside the selected row");
        if (!data.withAttachment)
            compare(block.height - avatar.mapToItem(block, 0, avatar.height).y,
                    block.contentPadding,
                    "the compact selected row keeps the avatar's lower inset proportional to its message padding");
        verify(block.height - body.mapToItem(block, 0, body.height).y >= Theme.space4,
               "the selected row has padding below the text");
        fuzzyCompare(check.mapToItem(block, 0, check.height / 2).y,
                     footer.mapToItem(block, 0, footer.height / 2).y, 1,
                     "the selected check and the metadata share a row");
        view.destroy();
    }

    function test_messageRowBackgroundFollowsPointerHoverAndKeyboardFocus() {
        messages.fillMessages([message(1)]);
        const view = chat();
        const row = rowAt(view, 0);
        const block = child(row, "messageBlock");
        const sampleBackground = () => {
            waitForRendering(view);
            const point = block.mapToItem(view, 4, block.height - 2);
            const image = grabImage(view);
            return image.pixel(Math.round(point.x), Math.round(point.y));
        };

        mouseMove(view, view.width / 2, 4);
        tryCompare(row, "lit", false);
        const restingBackground = sampleBackground();

        hover(row);
        tryCompare(row, "lit", true);
        verify(!Qt.colorEqual(sampleBackground(), restingBackground),
               "pointer hover highlights the message background");

        mouseMove(view, view.width / 2, 4);
        tryCompare(row, "lit", false);
        verify(Qt.colorEqual(sampleBackground(), restingBackground),
               "pointer leave restores the resting background");

        row.forceActiveFocus();
        tryCompare(row, "activeFocus", true);
        verify(!Qt.colorEqual(sampleBackground(), restingBackground),
               "keyboard focus highlights the message background");
        view.destroy();
    }

    function test_mouseWheelOvershootUsesASmallerImpulseAtBothBounds_data() {
        return [{ tag: "long history", count: 80 }, { tag: "short history", count: 1 }];
    }

    function test_mouseWheelOvershootUsesASmallerImpulseAtBothBounds(data) {
        messages.fillMessages(history(data.count, data.count));
        const view = chat();
        const list = child(view, "messageList");
        rowAt(view, 0);
        const delta = 120 * 9 / Qt.styleHints.wheelScrollLines;
        for (const direction of [-1, 1]) {
            if (direction < 0)
                list.positionViewAtBeginning();
            else
                list.positionViewAtEnd();
            settle();
            const boundary = list.contentY;
            const inset = Math.min(80, Math.max(0, list.contentHeight - list.height) / 2);
            list.contentY = boundary + direction * inset;
            settle();
            mouseWheel(list, list.width / 2, list.height / 2, 0, direction * delta);
            let peak = 0;
            const deadline = Date.now() + 2000;
            do {
                wait(16);
                peak = Math.max(peak, -direction * (list.contentY - boundary));
            } while (list.moving && Date.now() < deadline);
            verify(peak > 1, "the boundary retains a visible rebound");
            verify(peak < 40, "a wheel notch at the boundary has a small overshoot: " + peak);
            tryVerify(() => !list.moving);
            verify(Math.abs(list.contentY - boundary) < 1, "the rebound returns to the same boundary");
        }
        view.destroy();
    }

    function test_renderedMentionsKeepTheirLinkColourAndHitboxWithoutUnderlining() {
        messages.fillMessages([message(1, {
            html: '<a href="user:2" style="text-decoration:none">@anna</a>',
            text: "@anna"
        })]);
        const view = chat();
        const row = rowAt(view, 0);
        const body = child(row, "messageBody");
        const snapshot = () => {
            waitForRendering(view);
            const position = body.mapToItem(view, 0, 0);
            const captured = {
                image: grabImage(view),
                x: Math.round(position.x),
                y: Math.round(position.y),
                width: Math.ceil(body.width),
                height: Math.ceil(body.height)
            };
            verify(captured.x >= 0 && captured.y >= 0
                    && captured.x + captured.width <= captured.image.width
                    && captured.y + captured.height <= captured.image.height);
            return captured;
        };
        mouseMove(child(view, "chatHeader"), 1, 1);
        const mentionImage = snapshot();
        let hit = null;
        for (let y = 0; y < body.height && hit === null; ++y) {
            for (let x = 0; x < body.contentWidth; ++x) {
                if (body.linkAt(x, y) === "user:2") {
                    hit = Qt.point(x, y);
                    break;
                }
            }
        }
        verify(hit !== null, "the rendered mention retains its user link");
        spy.target = row;
        spy.signalName = "linkRequested";
        spy.clear();
        mouseClick(body, hit.x, hit.y);
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], "user:2");
        mouseMove(child(view, "chatHeader"), 1, 1);

        row.html = "@anna";
        body.color = Theme.linkText;
        const plainMentionImage = snapshot();
        const differences = (first, second) => {
            compare(first.width, second.width);
            compare(first.height, second.height);
            let changed = 0;
            for (let y = 0; y < first.height; ++y) {
                for (let x = 0; x < first.width; ++x) {
                    if (!Qt.colorEqual(first.image.pixel(first.x + x, first.y + y),
                                       second.image.pixel(second.x + x, second.y + y)))
                        ++changed;
                }
            }
            return changed;
        };
        compare(differences(mentionImage, plainMentionImage), 0,
                "the mention matches plain text in the theme's link colour");

        body.color = Theme.textNormal;
        row.html = '<a href="https://example.test">https://example.test</a>';
        const urlImage = snapshot();
        row.html = "https://example.test";
        body.color = Theme.linkText;
        const plainUrlImage = snapshot();
        verify(differences(urlImage, plainUrlImage) > 0, "ordinary URLs retain their underline");
        view.destroy();
    }

    function test_searchPinsAndTyping() {
        messages.fillMessages([message(1)]);
        const view = chat();
        messages.typingText = "Anna, Bob and 2 more are typing…";
        compare(child(view, "typingIndicator").text, messages.typingText);
        compare(child(view, "typingIndicator").textFormat, Text.PlainText);
        settle();
        mouseClick(child(view, "chatSearchButton"));
        const search = child(view, "messageSearchInput");
        tryCompare(search, "activeFocus", true);
        keyClick(Qt.Key_H);
        keyClick(Qt.Key_I);
        tryCompare(messages, "searching", false);
        tryVerify(() => calls("search").length > 0);
        compare(calls("search").slice(-1)[0], ["hi"]);
        messages.searchResults = [{id: 99, author: "<b>Anna</b>", text: "hello", time: "Today"}];
        const results = child(view, "messageSearchResults");
        tryCompare(results, "count", 1);
        settle();
        mouseClick(results, 50, 20);
        compare(calls("jump").slice(-1)[0], [99]);

        // Closing the panel ends the search: nothing is asked again in the background.
        mouseClick(child(view, "closeMessageBrowseButton"));
        compare(calls("search").slice(-1)[0], [""]);
        compare(search.text, "");
        mouseClick(child(view, "chatSearchButton"));
        compare(search.text, "", "the search starts afresh");
        messages.pinnedMessages = [{id: 99, author: "Anna", text: "hello", time: "Today"}];
        messages.fillMessages([message(99)]);
        tryCompare(child(view, "pinnedMessageBar"), "visible", true);
        messages.inContext = true;
        settle();
        mouseClick(child(view, "jumpToLatestButton"));
        compare(calls("latest").length, 1);
        messages.inContext = false;
        tryCompare(child(view, "jumpToLatestButton"), "visible", false);
        messages.canPin = true;
        const menu = openMessageMenu(view, rowAt(view, 0));
        mouseClick(child(menu, "menuPinMessage"));
        compare(calls("pin").slice(-1)[0], [99, false]);
    }

    function test_mentionsCompleteWithoutSendingAndOpenMemberProfile() {
        messages.mentionUsers = [{id: 2, username: "anna", displayName: "Anna"}, {id: 3, username: "анна", displayName: "Анна"}];
        const field = make("ChatInput", {messages: messages, width: 400, y: 200});
        field.focusInput();
        const input = child(field, "chatInputArea");
        input.text = "hello @an";
        input.cursorPosition = input.length;
        tryCompare(child(field, "mentionPopup"), "visible", true);
        spy.target = field;
        spy.signalName = "submitted";
        spy.clear();
        keyClick(Qt.Key_Return);
        compare(input.text, "hello @anna ");
        compare(spy.count, 0);
        keyClick(Qt.Key_Return);
        compare(spy.count, 1);
        input.text = "@ан";
        input.cursorPosition = input.length;
        tryCompare(child(field, "mentionPopup"), "visible", true);
        keyClick(Qt.Key_Escape);
        tryCompare(child(field, "mentionPopup"), "visible", false);
        compare(input.text, "@ан");
        spy.clear();
        keyClick(Qt.Key_Return);
        compare(spy.count, 1);
        compare(input.text, "@ан");
        field.destroy();

        messages.fillMessages([message(1, {html: '<a href="user:2">@anna</a>'})]);
        const view = chat();
        spy.signalName = "";
        spy.target = view;
        spy.signalName = "memberProfileRequested";
        spy.clear();
        rowAt(view, 0).linkRequested("user:2");
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], 2);
        compare(view.linkDialogVisible, false);
        compare(calls("openLink").length, 0);
    }

    function test_mentionsScrollThroughAllUsersWithAvatarsAndKeyboard() {
        messages.mentionUsers = Array.from({length: 24}, (_, index) => ({
            id: index + 1, username: "user" + index, displayName: "User " + index,
            avatarUrl: index === 0 ? "qrc:/icons/user.svg" : ""
        }));
        const field = make("ChatInput", {messages: messages, width: 400, y: 500});
        const input = child(field, "chatInputArea");
        field.focusInput();
        input.text = "@";
        input.cursorPosition = input.length;
        const popup = child(field, "mentionPopup");
        tryCompare(popup, "opened", true);
        const list = child(field, "mentionList");
        compare(list.count, 24);
        tryVerify(() => list.itemAtIndex(0) !== null);
        const choice = list.itemAtIndex(0);
        compare(child(choice, "mentionAvatar").avatarUrl, "qrc:/icons/user.svg");
        function verifyCentered(row) {
            for (const name of ["mentionAvatar", "mentionNames"]) {
                const part = child(row, name);
                tryVerify(() => Math.abs(part.mapToItem(row, 0, part.height / 2).y - row.height / 2) <= 1);
            }
        }
        verifyCentered(choice);
        verify(popup.y + popup.height <= -Theme.space4);
        verify(list.contentHeight > list.height);
        spy.target = field;
        spy.signalName = "submitted";
        spy.clear();
        keyClick(Qt.Key_Up);
        tryCompare(list, "currentIndex", 23);
        tryVerify(() => list.currentItem !== null && list.contentY > 0);
        verify(list.currentItem.y >= list.contentY);
        verify(list.currentItem.y + list.currentItem.height <= list.contentY + list.height + 1);
        keyClick(Qt.Key_Down);
        tryCompare(list, "currentIndex", 0);
        tryCompare(list, "contentY", 0);
        for (let index = 0; index < 12; ++index)
            keyClick(Qt.Key_Down);
        tryCompare(list, "currentIndex", 12);
        keyClick(Qt.Key_Return);
        compare(input.text, "@user12 ");
        compare(spy.count, 0);

        input.text = "@";
        input.cursorPosition = input.length;
        tryCompare(popup, "opened", true);
        mouseWheel(list, list.width / 2, list.height / 2, 0, -240);
        tryVerify(() => list.contentY > 0);
        tryVerify(() => !list.moving);
        list.positionViewAtEnd();
        tryVerify(() => list.itemAtIndex(23) !== null);
        mouseClick(list.itemAtIndex(23));
        compare(input.text, "@user23 ");
        compare(spy.count, 0);

        input.text = "@user12";
        input.cursorPosition = input.length;
        tryCompare(popup, "opened", true);
        tryCompare(list, "count", 1);
        tryVerify(() => list.currentItem !== null && list.currentItem.highlighted);
        tryCompare(list, "height", list.currentItem.height);
        verifyCentered(list.currentItem);
        field.destroy();
    }

    function test_roleMentionCompletionInsertsStableRoleToken() {
        messages.mentionUsers = [{id: 10, username: "Players", displayName: "Role", insertion: "<@&102>"}];
        const field = make("ChatInput", {messages: messages, width: 400, y: 200});
        field.focusInput();
        const input = child(field, "chatInputArea");
        input.text = "hello @pla";
        input.cursorPosition = input.length;
        tryCompare(child(field, "mentionPopup"), "visible", true);
        spy.target = field;
        spy.signalName = "submitted";
        spy.clear();
        keyClick(Qt.Key_Return);
        compare(input.text, "hello @Players ");
        compare(field.serializedText, "hello <@&102> ");
        compare(input.textFormat, TextEdit.PlainText);
        compare(spy.count, 0);
        field.destroy();
    }

    function test_roleMentionIdentityDoesNotComeFromItsVisibleName_data() {
        return [{tag: "everyone", roleName: "everyone"},
                {tag: "ordinary-role", roleName: "Players"},
                {tag: "untrusted-name", roleName: "<b>Ops</b>"}];
    }

    function test_roleMentionIdentityDoesNotComeFromItsVisibleName(data) {
        messages.mentionUsers = [
            {id: 2, username: data.roleName, displayName: "User"},
            {id: 10, username: data.roleName, displayName: "Role", insertion: "<@&102>"}
        ];
        const field = make("ChatInput", {messages: messages, width: 400, y: 200});
        const input = child(field, "chatInputArea");
        field.focusInput();
        input.text = "@";
        input.cursorPosition = input.length;
        tryCompare(child(field, "mentionPopup"), "visible", true);
        keyClick(Qt.Key_Down);
        keyClick(Qt.Key_Return);
        compare(input.text, "@" + data.roleName + " ");
        compare(field.serializedText, "<@&102> ");
        compare(input.textFormat, TextEdit.PlainText);

        field.setSerializedText("");
        input.text = "@";
        input.cursorPosition = input.length;
        tryCompare(child(field, "mentionPopup"), "visible", true);
        keyClick(Qt.Key_Return);
        compare(input.text, "@" + data.roleName + " ");
        compare(field.serializedText, input.text, "choosing the same-named user never synthesizes a role token");
        field.destroy();
    }

    function test_roleMentionEditsAndNativeUndoRedoPreserveIdentity() {
        messages.mentionUsers = [{id: 10, username: "everyone", displayName: "Role", insertion: "<@&102>"}];
        const field = make("ChatInput", {messages: messages, width: 400, y: 200});
        const input = child(field, "chatInputArea");
        field.setSerializedText("before <@&102> after <@&999>");
        field.focusInput();
        compare(input.text, "before @everyone after <@&999>");
        compare(field.serializedText, "before <@&102> after <@&999>");

        input.cursorPosition = 0;
        keyClick(Qt.Key_X);
        compare(field.serializedText, "xbefore <@&102> after <@&999>");
        keySequence(StandardKey.Undo);
        compare(field.serializedText, "before <@&102> after <@&999>");
        const roleStart = input.text.indexOf("@everyone");
        input.select(roleStart + 1, roleStart + 2);
        keyClick(Qt.Key_X);
        const edited = input.text;
        compare(field.serializedText, edited, "editing inside a mention removes its hidden role identity");
        keySequence(StandardKey.Undo);
        compare(input.text, "before @everyone after <@&999>");
        compare(field.serializedText, "before <@&102> after <@&999>");
        keySequence(StandardKey.Redo);
        compare(input.text, edited);
        compare(field.serializedText, edited);
        field.destroy();
    }

    function test_composerKeepsRoleTokensInEditsDraftsAndFailedSends() {
        channel();
        messages.mentionUsers = [
            {id: 2, username: "everyone", displayName: "User"},
            {id: 10, username: "everyone", displayName: "Role", insertion: "<@&102>"},
            {id: 11, username: "Players", displayName: "Role", insertion: "<@&103>"}
        ];
        messages.fillMessages([message(2, {text: "hello <@&102>", canEdit: true})]);
        const composer = make("Composer", {width: 600}, testCase.Window.contentItem);
        const field = child(composer, "composerInput");
        composer.text = "draft <@&103>";
        compare(field.text, "draft @Players");
        compare(composer.remaining, messages.remaining("draft <@&103>"));

        messages.startEdit(2);
        compare(field.text, "hello @everyone");
        compare(field.serializedText, "hello <@&102>");
        composer.submit();
        compare(calls("edit").slice(-1)[0], [2, "hello <@&102>"]);
        compare(field.text, "draft @Players");
        compare(composer.text, "draft <@&103>");

        composer.submit();
        compare(calls("send").slice(-1)[0], ["draft <@&103>"]);
        compare(field.text, "");
        composer.text = "next <@&102>";
        messages.sendFailed();
        compare(field.text, "draft @Players\nnext @everyone");
        compare(composer.text, "draft <@&103>\nnext <@&102>");
        composer.destroy();
    }

    function test_conversationNotificationSelectorWritesPreference() {
        messages.place = App.Messages.Place.Direct;
        messages.savedMessages = false;
        messages.notificationMode = App.Messages.NotificationMode.Inherit;
        const view = chat();
        const bell = child(view, "chatNotificationsButton");
        tryCompare(bell, "visible", true);
        settle();
        mouseClick(bell);
        tryCompare(child(view, "conversationNotificationsDialog"), "opened", true);
        const selector = child(view, "messageNotificationModeBox");
        compare(selector.currentValue, App.Messages.NotificationMode.Inherit);
        selector.activated(selector.indexOfValue(App.Messages.NotificationMode.Mentions));
        compare(messages.notificationMode, App.Messages.NotificationMode.Mentions);
        selector.activated(selector.indexOfValue(App.Messages.NotificationMode.None));
        compare(messages.notificationMode, App.Messages.NotificationMode.None);
        view.destroy();
    }

    function test_conversationNotificationSelectorCanSelectAndDismiss() {
        messages.place = App.Messages.Place.Direct;
        messages.savedMessages = false;
        messages.notificationMode = App.Messages.NotificationMode.Inherit;
        const window = testCase.Window.window;
        const originalWidth = window.width;
        const originalHeight = window.height;
        window.width = 600;
        window.height = 500;
        const view = chat({width: 600, height: 500});
        try {
            const bell = child(view, "chatNotificationsButton");
            tryCompare(bell, "visible", true);
            settle();
            mouseClick(bell);
            const dialog = child(view, "conversationNotificationsDialog");
            tryCompare(dialog, "opened", true);
            const selector = child(view, "messageNotificationModeBox");
            const windowContent = window.contentItem;
            const popup = selector.popup;
            mouseClick(selector, selector.width / 2, selector.height / 2);
            tryCompare(popup, "opened", true);
            const popupBottom = popup.contentItem.mapToItem(windowContent, 0, popup.height).y;
            verify(popupBottom <= window.height,
                   "The notification options must remain inside the 600x500 window");
            keyClick(Qt.Key_Escape);
            tryCompare(popup, "visible", false);

            mouseClick(selector, selector.width / 2, selector.height / 2);
            tryCompare(popup, "opened", true);
            const popupList = selector.popup.contentItem;
            tryVerify(() => popupList.itemAtIndex(1) !== null);
            mouseClick(popupList.itemAtIndex(1));
            tryCompare(popup, "visible", false);
            compare(selector.currentValue, App.Messages.NotificationMode.All);
            compare(messages.notificationMode, App.Messages.NotificationMode.All);

            mouseClick(selector, selector.width / 2, selector.height / 2);
            tryCompare(popup, "opened", true);
            const setting = child(view, "messageNotificationSettingText");
            mouseClick(setting, setting.width / 2, setting.height / 2);
            tryCompare(popup, "visible", false);
            compare(messages.notificationMode, App.Messages.NotificationMode.All);

            // Reopen while the exit fade is still running. This catches a
            // second click being swallowed by the previous popup transition.
            for (const delay of [20, 50, 100]) {
                mouseClick(selector, selector.width / 2, selector.height / 2);
                tryCompare(popup, "opened", true);
                mouseClick(selector, selector.width / 2, selector.height / 2);
                wait(delay);
                mouseClick(selector, selector.width / 2, selector.height / 2);
                tryCompare(popup, "opened", true);
                popup.close();
                tryCompare(popup, "visible", false);
            }
        } finally {
            view.destroy();
            window.width = originalWidth;
            window.height = originalHeight;
        }
    }

    function test_conversationNotificationDialogFitsItsWindowAndKeepsTextVisible() {
        messages.place = App.Messages.Place.Direct;
        messages.savedMessages = false;
        const window = testCase.Window.window;
        const originalWidth = window.width;
        const originalHeight = window.height;
        const view = chat({width: originalWidth, height: originalHeight});
        let dialog = null;
        let row = null;
        let setting = null;
        let title = null;
        let selector = null;

        try {
            for (const width of [600, 800, 1100]) {
                window.width = width;
                window.height = 700;
                view.width = width;
                view.height = 700;
                settle();
                if (!view.notificationSettingsVisible)
                    mouseClick(child(view, "chatNotificationsButton"));
                if (!dialog) {
                    dialog = child(view, "conversationNotificationsDialog");
                    row = child(view, "messageNotificationSettingRow");
                    setting = child(view, "messageNotificationSettingText");
                    title = child(setting, "settingTextTitle");
                    selector = child(view, "messageNotificationModeBox");
                }
                tryCompare(dialog, "opened", true);
                settle();

                compare(dialog.width, Math.min(560, width - Theme.space32));
                compare(title.text, "Message notifications");
                verify(title.width >= title.implicitWidth,
                       "The notification title must fit without elision at window width " + width);
                verify(setting.width >= 240,
                       "The notification description needs readable width at window width " + width);
                verify(selector.mapToItem(row, 0, 0).x >= setting.mapToItem(row, setting.width, 0).x,
                       "The selector must stay to the right of the description at window width " + width);
            }

            for (const width of [320, 360, 640]) {
                const height = width === 640 ? 360 : 640;
                window.width = width;
                window.height = height;
                view.width = width;
                view.height = height;
                settle();
                compare(dialog.width, Math.min(560, Math.max(1, width - Theme.space32)));
                verify(title.width >= title.implicitWidth,
                       "The notification title must fit at narrow window width " + width);
                const settingPosition = setting.mapToItem(row, 0, 0);
                const selectorPosition = selector.mapToItem(row, 0, 0);
                if (row.columns === 1) {
                    verify(selector.width >= row.width - 1,
                           "The narrow notification selector must use the full text-block width");
                    verify(selectorPosition.y >= settingPosition.y + setting.height,
                           "The narrow selector must sit below its readable text block");
                } else {
                    verify(selectorPosition.x >= settingPosition.x + setting.width,
                           "The wide notification selector must stay beside the text block");
                }

                const popup = selector.popup;
                mouseClick(selector, selector.width / 2, selector.height / 2);
                tryCompare(popup, "opened", true);
                const options = popup.contentItem;
                tryVerify(() => options.itemAtIndex(width === 320 ? 2 : 3) !== null);
                const option = options.itemAtIndex(width === 320 ? 2 : 3);
                const optionPosition = option.mapToItem(options, 0, 0);
                const touch = touchEvent(options);
                touch.press(0, options, optionPosition.x + option.width / 2, optionPosition.y + option.height / 2).commit();
                touch.release(0, options, optionPosition.x + option.width / 2, optionPosition.y + option.height / 2).commit();
                tryCompare(popup, "visible", false);
                compare(messages.notificationMode,
                        width === 320 ? App.Messages.NotificationMode.Mentions : App.Messages.NotificationMode.None);
            }
        } finally {
            dialog.close();
            view.destroy();
            window.width = originalWidth;
            window.height = originalHeight;
        }
    }

    function test_inlineMediaSave_data() {
        return [{tag: "image", type: "ImageAttachment", kind: "image"},
                {tag: "gif", type: "ImageAttachment", kind: "gif"},
                {tag: "animation", type: "AnimationAttachment", kind: "animation"},
                {tag: "video", type: "VideoAttachment", kind: "video"}];
    }

    function test_inlineMediaSave(data) {
        const player = make("AttachmentPlayer", {});
        const props = {attachment: attachment(123, data.kind, {name: "original.bin", bytes: 999999999})};
        if (data.kind === "video") props.player = player;
        const media = make(data.type, props, testCase.Window.contentItem);
        const button = child(media, "attachmentSaveButton");
        verify(button.Accessible.name !== "");
        const saving = child(button, "attachmentSaveDialog");
        mouseClick(button);
        tryCompare(saving, "visible", true);
        saving.save("file:///tmp/original.bin");
        saving.reject();
        tryCompare(saving, "visible", false);
        activate();
        compare(calls("saveAs"), [[123, "file:///tmp/original.bin"]]);
        compare(calls("fetch").filter(args => !args[1]).length, 0);
        media.destroy();
        player.destroy();
    }

    SignalSpy {
        id: spy
    }

    // What a failed test leaves open must not catch the next test's clicks.
    function cleanup() {
        for (const object of created)
            if (object && typeof object.destroy === "function")
                object.destroy();
        created = [];
        cleanupLoadedObjects();
        spy.target = null;
        spy.signalName = "";
        mouseMove(testCase.Window.contentItem, 0, 0);
        activate();
    }

    // A file dialog, or a video's full screen, takes the keyboard to a window of its own.
    function activate() {
        const window = testCase.Window.window;
        window.requestActivate();
        tryVerify(() => window.active);
    }

    function make(typeName, properties, parentObject) {
        const object = load(typeName, properties, parentObject);
        created.push(object);
        return object;
    }

    // The window lays out what changed before a click finds its target.
    function settle() {
        waitForPolish(testCase.Window.window);
    }

    function wavHex(milliseconds) {
        const rate = 8000;
        const samples = rate * milliseconds / 1000;
        const little = (value, bytes) => {
            let text = "";
            for (let at = 0; at < bytes; ++at)
                text += ((value >> (8 * at)) & 255).toString(16).padStart(2, "0");
            return text;
        };
        return "52494646" + little(36 + samples, 4) + "57415645" + "666d7420" + little(16, 4) + little(1, 2) + little(1, 2) + little(rate, 4) + little(rate, 4) + little(1, 2) + little(8, 2) + "64617461" + little(samples, 4) + "80".repeat(samples);
    }

    function sound(name) {
        return messages.writeFile(name, wavHex(20000)).toString();
    }

    function message(id, fields) {
        return Object.assign({
            id: id,
            authorId: 2,
            displayName: "kira",
            html: "hello " + id,
            text: "hello " + id,
            time: "Today at 14:02",
            missedCall: false
        }, fields ?? {});
    }

    function history(count, newest) {
        const rows = [];
        for (let id = newest; id > newest - count; --id)
            rows.push(message(id));
        return rows;
    }

    function attachment(id, kind, fields) {
        return Object.assign({
            id: id,
            kind: kind,
            name: kind + "-" + id,
            sizeText: "1 MB",
            bytes: 1000,
            width: 0,
            height: 0,
            preview: "",
            source: "",
            progress: -1,
            title: "",
            artist: ""
        }, fields ?? {});
    }

    function channel() {
        messages.place = App.Messages.Place.Channel;
        messages.channelId = 7;
        messages.title = "general";
    }

    function direct() {
        messages.place = App.Messages.Place.Direct;
        messages.peerId = 5;
        messages.title = "kira";
        messages.subtitle = "@kira_k";
        messages.peerStatus = "online";
    }

    function test_directChatHeaderShowsThePeersServerTag() {
        direct();
        messages.peerServerTag = "NOVA";
        messages.peerServerTagIcon = "planet";
        messages.peerServerTagColor = "#00a8fc";
        messages.peerServerTagServerName = "Nova Club";
        const view = chat();
        const badge = child(view, "chatPeerServerTag");
        compare(badge.visible, true);
        compare(badge.tagText, "NOVA");
        compare(badge.icon, "planet");
        compare(badge.serverName, "Nova Club");
        compare(child(badge, "serverTagIcon").source, "qrc:/icons/server-tag-planet.svg");
        messages.peerServerTag = "";
        messages.peerServerTagIcon = "";
        messages.peerServerTagColor = "";
        messages.peerServerTagServerName = "";
        view.destroy();
    }

    function chat(properties) {
        if (messages.place === App.Messages.Place.None)
            channel();
        const view = make("ChatView", Object.assign({
            width: 760,
            height: 560,
            windowActive: true
        }, properties ?? {}), testCase.Window.contentItem);
        return view;
    }

    function rowAt(view, index) {
        const list = child(view, "messageList");
        tryVerify(() => list.itemAtIndex(index) !== null);
        settle();
        return list.itemAtIndex(index);
    }

    function calls(name) {
        return messages.callsTo(name);
    }

    function test_groupSettingsIsReachableFromTheMobileActionsMenu() {
        messages.openGroup(9);
        const view = chat({width: 320});
        const button = child(view, "chatActionsButton");
        compare(view.compactHeader, true);
        settle();
        spy.target = view;
        spy.signalName = "groupSettingsRequested";
        spy.clear();
        mouseClick(button);
        const menu = child(view, "chatActionsMenu");
        tryCompare(menu, "opened", true);
        const action = child(menu, "mobileGroupSettingsAction");
        compare(action.visible, true);
        settle();
        mouseClick(action);
        compare(spy.count, 1);
        tryCompare(menu, "visible", false);
        direct();
        mouseClick(button);
        tryCompare(menu, "opened", true);
        compare(action.visible, false);
        menu.close();
    }

    function test_headerCollapsesByAvailableWidthAndKeepsItsActions_data() {
        return [{tag: "direct", place: "direct", callable: true},
                {tag: "group", place: "group", callable: true},
                {tag: "channel", place: "channel", callable: false}];
    }

    function test_headerCollapsesByAvailableWidthAndKeepsItsActions(data) {
        if (data.place === "direct")
            direct();
        else if (data.place === "group")
            messages.openGroup(9);
        else
            channel();
        messages.title = "A very long conversation name that must leave room for the header actions";
        messages.hasUnreadThreads = data.place === "channel";
        const view = chat({width: 320, membersAvailable: true});
        const button = child(view, "chatActionsButton");
        const call = child(view, "chatCallButton");
        const menu = child(view, "chatActionsMenu");
        const title = child(view, "chatTitle");
        const openMenu = () => {
            mouseClick(button);
            tryCompare(menu, "opened", true);
            settle();
        };
        settle();
        compare(view.compactHeader, true);
        compare(button.visible, true);
        compare(call.visible, data.callable);
        verify(button.width >= Theme.controlHeight);
        for (const name of ["chatNotificationsButton", "chatSearchButton", "nextUnreadThreadButton",
                            "chatPinsButton", "groupSettingsButton", "chatMuteButton",
                            "chatBlockButton", "chatMembersButton"])
            compare(child(view, name).visible, false, name + " moves into the actions menu");
        const titlePosition = title.mapToItem(view, 0, 0);
        const primary = data.callable ? call : button;
        const primaryPosition = primary.mapToItem(view, 0, 0);
        verify(title.width > 0);
        verify(titlePosition.x + title.width <= primaryPosition.x - Theme.space8 + 1);
        verify(button.mapToItem(view, button.width, 0).x <= view.width - Theme.space16 + 1);
        if (data.callable) {
            spy.target = view;
            spy.signalName = "callRequested";
            spy.clear();
            mouseClick(call);
            compare(spy.count, 1);
            view.callPending = true;
            compare(call.enabled, false);
            view.callPending = false;
        }

        openMenu();
        compare(child(menu, "mobileNotificationsAction").visible, true);
        compare(child(menu, "mobileSearchAction").visible, true);
        compare(child(menu, "mobilePinsAction").visible, true);
        compare(child(menu, "mobileGroupSettingsAction").visible, data.place === "group");
        compare(child(menu, "mobileMuteAction").visible, data.place === "direct");
        compare(child(menu, "mobileBlockAction").visible, data.place === "direct");
        compare(child(menu, "mobileUnreadThreadAction").visible, data.place === "channel");
        compare(child(menu, "mobileMembersAction").visible, true);
        mouseClick(child(menu, "mobileNotificationsAction"));
        tryCompare(menu, "visible", false);
        const notifications = child(view, "conversationNotificationsDialog");
        tryCompare(notifications, "opened", true);
        notifications.close();
        tryCompare(notifications, "visible", false);

        openMenu();
        mouseClick(child(menu, "mobilePinsAction"));
        tryCompare(menu, "visible", false);
        compare(view.panel, ChatView.Panel.Pins);
        view.panel = ChatView.Panel.Closed;
        openMenu();
        mouseClick(child(menu, "mobileSearchAction"));
        tryCompare(menu, "visible", false);
        compare(view.panel, ChatView.Panel.Search);
        view.panel = ChatView.Panel.Closed;
        if (data.place === "channel") {
            openMenu();
            mouseClick(child(menu, "mobileUnreadThreadAction"));
            compare(calls("openNextUnreadThread").length, 1);
            tryCompare(menu, "visible", false);
        }
        openMenu();
        spy.target = view;
        spy.signalName = "membersRequested";
        spy.clear();
        mouseClick(child(menu, "mobileMembersAction"));
        compare(spy.count, 1);
        tryCompare(menu, "visible", false);

        openMenu();
        view.width = 760;
        tryCompare(menu, "visible", false);
        tryCompare(view, "compactHeader", false);
        compare(button.visible, false);
        compare(child(view, "chatSearchButton").visible, true);
        compare(child(view, "chatPinsButton").visible, true);
        compare(child(view, "chatNotificationsButton").visible, true);
        compare(call.visible, data.callable);
        view.headerInset = 450;
        tryCompare(view, "compactHeader", true);
        view.headerInset = 0;
        tryCompare(view, "compactHeader", false);
        view.width = 320;
        tryCompare(view, "compactHeader", true);
        settle();
        openMenu();
        view.width = 330;
        tryCompare(menu, "visible", false);
        compare(view.compactHeader, true);
        view.width = 320;
        settle();
        openMenu();
        messages.title = "A renamed conversation";
        compare(menu.visible, true);
        messages.channelId = 99;
        tryCompare(menu, "visible", false);
        view.destroy();
    }

    function test_groupSettingsUsesMembersEntryAndKeepsEditsDuringUpdates() {
        messages.openGroup(9);
        messages.title = "Friends";
        messages.groupName = "Friends";
        messages.setGroupMembers([{id: 2, displayName: "<b>Anna</b>", avatarUrl: "", mine: false}]);
        const dialog = make("GroupConversationDialog", {});
        dialog.openFor("members");
        tryCompare(dialog, "opened", true);
        compare(dialog.page, "members");
        const member = child(dialog, "groupSettingsMember_2");
        verify(member !== null);
        spy.target = dialog;
        spy.signalName = "memberProfileRequested";
        spy.clear();
        mouseClick(member);
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], 2);
        mouseClick(child(dialog, "groupOverviewTab"));
        const field = child(dialog, "groupNameField");
        const save = child(dialog, "groupRenameButton");
        compare(field.text, "Friends");
        field.text = "   ";
        compare(save.enabled, false);
        field.text = "  Weekend  ";
        messages.title = "Remote rename";
        messages.groupName = "Remote rename";
        compare(field.text, "  Weekend  ");
        mouseClick(save);
        compare(calls("renameGroup").slice(-1)[0], ["Weekend"]);
        messages.groupSaving = true;
        compare(save.enabled, false);
        compare(child(dialog, "groupLeaveButton").enabled, false);
        messages.groupSaving = false;
        messages.title = "Weekend";
        messages.groupName = "Weekend";
        compare(field.text, "Weekend");
        compare(save.enabled, false);
        mouseClick(child(dialog, "groupNotificationsTab"));
        const notificationMode = child(dialog, "messageNotificationModeBox");
        compare(notificationMode.currentValue, App.Messages.NotificationMode.Inherit);
        notificationMode.activated(notificationMode.indexOfValue(App.Messages.NotificationMode.Mentions));
        compare(messages.notificationMode, App.Messages.NotificationMode.Mentions);
        messages.openGroup(10);
        tryCompare(dialog, "visible", false);
    }

    function test_leavingGroupRequiresConfirmationAndWaitsForRemoval() {
        messages.openGroup(9);
        messages.title = "Friends";
        const dialog = make("GroupConversationDialog", {});
        dialog.openFor("overview");
        tryCompare(dialog, "opened", true);
        mouseClick(child(dialog, "groupLeaveButton"));
        const confirm = child(dialog, "leaveGroupDialog");
        tryCompare(confirm, "opened", true);
        compare(calls("leaveGroup").length, 0);
        confirm.reject();
        tryCompare(confirm, "visible", false);
        mouseClick(child(dialog, "groupLeaveButton"));
        tryCompare(confirm, "opened", true);
        mouseClick(child(confirm, "confirmLeaveGroupButton"));
        compare(calls("leaveGroup").length, 1);
        compare(dialog.visible, true);
        messages.place = App.Messages.Place.None;
        messages.openGroup(10);
        tryCompare(dialog, "visible", false);
    }

    function hover(row) {
        const block = child(row, "messageBlock");
        mouseMove(block, block.width / 2, block.height / 2 - 1);
        mouseMove(block, block.width / 2, block.height / 2);
    }

    function openMessageMenu(view, row) {
        const list = child(view, "messageList");
        if (row.index === 0)
            list.positionViewAtBeginning();
        else
            list.positionViewAtIndex(row.index, ListView.Center);
        settle();
        waitForRendering(view);
        const body = child(row, "messageBody");
        if (view.menuVisible)
            tryCompare(view, "menuVisible", false);
        mouseMove(body, body.width / 2, body.height / 2);
        waitForRendering(view);
        mouseClick(body, body.width / 2, body.height / 2, Qt.RightButton);
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true, 5000,
                   "right-click opens the menu for message %1 (%2)".arg(row.id).arg(row.kind));
        return menu;
    }

    function test_rowsShowTheirAuthorTimeBodyAndDividers() {
        messages.fillMessages([message(3, {
                    grouped: true,
                    edited: true
                }), message(2, {
                    displayName: "<b>kira</b>",
                    day: "Today",
                    firstUnread: true
                }), message(1, {
                    displayName: "sova",
                    roleColor: "#faa61a",
                    time: "Yesterday at 21:14"
                })]);
        const view = chat();
        const oldest = rowAt(view, 2);
        const marked = rowAt(view, 1);
        const grouped = rowAt(view, 0);

        compare(child(oldest, "messageAuthor").text, "sova");
        compare(child(oldest, "messageAuthor").textFormat, Text.PlainText);
        verify(Qt.colorEqual(child(oldest, "messageAuthor").color, "#faa61a"));
        compare(child(oldest, "messageTime").text, "Yesterday at 21:14");
        compare(child(oldest, "messageBody").text, "hello 1");
        compare(child(oldest, "messageBody").textFormat, Text.RichText);
        compare(findChild(oldest, "messageSystemNameProbe"), null);
        compare(child(oldest, "messageBody").clip, true);
        compare(child(oldest, "messageHeader").visible, true);
        compare(child(oldest, "messageAvatar").visible, true);
        compare(child(oldest, "messageDivider").visible, false);

        compare(child(marked, "messageAuthor").text, "<b>kira</b>");
        verify(Qt.colorEqual(child(marked, "messageAuthor").color, Theme.textStrong));
        compare(child(marked, "messageDivider").visible, true);
        compare(child(marked, "messageDay").text, "Today");
        compare(child(marked, "messageNewBadge").visible, true);
        // The dividers stand above the message they belong to.
        verify(child(marked, "messageDivider").mapToItem(marked, 0, 0).y < child(marked, "messageBlock").y);

        compare(child(grouped, "messageHeader").visible, false);
        compare(findChild(grouped, "messageAvatar"), null);
        verify(child(grouped, "messageBody").text.indexOf("(edited)") !== -1);
        compare(child(oldest, "messageBody").text.indexOf("(edited)"), -1);
        verify(grouped.height < oldest.height);
        // The newest message is the lowest row.
        verify(grouped.y > marked.y && marked.y > oldest.y);
        view.destroy();
    }

    function test_ownMessageShowsClockUntilServerConfirmsIt() {
        messages.fillMessages([message(2, {mine: true, pending: true}),
                               message(1, {mine: true})]);
        const view = chat();
        const pending = rowAt(view, 0);
        const sent = rowAt(view, 1);
        compare(child(pending, "messageDeliveryStatus").source.toString(), "qrc:/icons/clock.svg");
        compare(child(sent, "messageDeliveryStatus").source.toString(), "qrc:/icons/check.svg");
        compare(child(pending, "messageDeliveryStatus").Accessible.name, "Sending");
        compare(child(sent, "messageDeliveryStatus").Accessible.name, "Sent");
        compare(findChild(pending, "messageToolbar"), null);
        view.destroy();
    }

    function test_escapedMarkupStaysTextAndLoadsNoPicture() {
        const picture = uiTestHarness.makeImage(96, 96, "red").toString();
        messages.fillMessages([message(2, {
                    html: "<img src=\"" + picture + "\">"
                }), message(1, {
                    html: "&lt;img src=\"" + picture + "\"&gt;"
                })]);
        // Keep the escaped temporary file URL on one line even with a long Windows path.
        const view = chat({width: testCase.Window.contentItem.width});
        const escaped = child(rowAt(view, 1), "messageBody");
        const raw = child(rowAt(view, 0), "messageBody");
        // The core never sends the second body: it shows what its escaping prevents.
        tryVerify(() => raw.height >= 96);
        verify(escaped.height < 40, "an escaped tag must not lay out a picture: " + escaped.height);
        verify(escaped.text.indexOf("&lt;img") !== -1);
        view.destroy();
    }

    function test_aLinkOpensOnlyAfterItsAddressIsConfirmed() {
        const address = "https://example.com/tasks/412?from=chat&lang=en";
        messages.fillMessages([message(1, {
                    html: "<a href=\"" + address + "\">the task</a>"
                })]);
        const view = chat();
        const row = rowAt(view, 0);
        const body = child(row, "messageBody");
        tryVerify(() => body.linkAt(10, body.height / 2) === address);

        mouseClick(body, 10, body.height / 2);
        const dialog = child(view, "linkConfirmDialog");
        tryCompare(dialog, "opened", true);
        compare(calls("openLink").length, 0);
        const shown = child(dialog, "linkAddress");
        verify(shown.text.indexOf(">example.com</font></b>") !== -1, shown.text);
        verify(shown.text.indexOf("from=chat&amp;lang=en") !== -1, shown.text);
        compare(child(dialog, "linkHost").visible, false);
        dialog.reject();
        tryCompare(dialog, "visible", false);
        compare(calls("openLink").length, 0);

        mouseClick(body, 10, body.height / 2);
        tryCompare(dialog, "opened", true);
        child(dialog, "confirmOpenLinkButton").clicked();
        compare(calls("openLink"), [[address]]);
        tryCompare(dialog, "visible", false);

        // The core names no host for what is not a web address: nothing opens.
        row.linkRequested("javascript:alert(1)");
        row.linkRequested("file:///etc/passwd");
        wait(50);
        compare(dialog.visible, false);
        compare(calls("openLink").length, 1);
        view.destroy();
    }

    function test_ownLinksOpenInsideTheApp() {
        messages.fillMessages([message(1, {
                    html: "invite"
                })]);
        const view = chat();
        const row = rowAt(view, 0);
        row.linkRequested("https://api.test/invites/aB3dE6gH");
        compare(calls("openInternal"), [["https://api.test/invites/aB3dE6gH"]]);
        wait(50);
        compare(view.linkDialogVisible, false);
        row.linkRequested("https://example.com/x");
        const dialog = child(view, "linkConfirmDialog");
        tryCompare(dialog, "opened", true);
        dialog.reject();
        view.destroy();
    }

    function test_theLinkDialogNamesAHostItCannotFindInTheAddress() {
        const dialog = make("LinkConfirmDialog", {}, testCase.Window.contentItem);
        dialog.url = "https://xn--e1afmkfd.example/";
        dialog.host = "пример.example";
        compare(dialog.hostAt, -1);
        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(child(dialog, "linkHost").visible, true);
        compare(child(dialog, "linkHost").text, "пример.example");
        compare(child(dialog, "linkHost").textFormat, Text.PlainText);
        // A host spelled in the user name is not the host.
        dialog.url = "https://example.com@evil.example/path";
        dialog.host = "evil.example";
        compare(dialog.hostAt, "https://example.com@".length);
        // The address is someone's text: its markup is shown, not obeyed.
        dialog.url = "https://evil.example/<img src=x>&amp;";
        compare(child(dialog, "linkAddress").text.indexOf("<img"), -1);
        verify(child(dialog, "linkAddress").text.indexOf("/&lt;img src=x&gt;&amp;amp;") !== -1, child(dialog, "linkAddress").text);
        dialog.close();
        tryCompare(dialog, "visible", false);
        dialog.openFor("ftp://example.com/file");
        compare(dialog.visible, false);
        compare(dialog.url, "https://evil.example/<img src=x>&amp;");
        dialog.destroy();
    }

    function test_textSelectionMovesBetweenMessagesAndKeepsItsContextMenu() {
        messages.fillMessages([message(2, {html: "second message", text: "second message"}),
                               message(1, {html: "first message", text: "first message"})]);
        const view = chat();
        const first = child(rowAt(view, 1), "messageBody");
        const secondRow = rowAt(view, 0);
        const second = child(secondRow, "messageBody");
        const drag = (body, end) => {
            const from = body.positionToRectangle(0);
            const to = body.positionToRectangle(end);
            mousePress(body, from.x + 1, from.y + from.height / 2);
            mouseMove(body, to.x, to.y + to.height / 2, 50);
            mouseRelease(body, to.x, to.y + to.height / 2);
        };
        drag(first, 5);
        compare(first.selectedText, "first");
        drag(second, 6);
        compare(first.selectedText, "", "the old message must stop looking selected");
        compare(second.selectedText, "second");
        mouseClick(second, 25, 8, Qt.RightButton);
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true);
        compare(menu.selectionText, "second");
        compare(second.selectedText, "second", "opening the context menu retains its fragment");
        menu.close();
        tryCompare(menu, "visible", false);
        compare(second.selectedText, "second", "restoring focus does not clear the current selection");
        mouseClick(first, 2, 8);
        compare(second.selectedText, "", "a plain left click on another message also clears selection");
        first.forceActiveFocus();
        keyClick(Qt.Key_A, Qt.ControlModifier);
        compare(first.selectedText, "first message");
        child(secondRow, "messageAuthor").selectAll();
        compare(first.selectedText, "", "nickname selection has the same owner as message text");
        compare(child(secondRow, "messageAuthor").selectedText, "kira");
        drag(first, 5);
        compare(child(secondRow, "messageAuthor").selectedText, "");
        compare(first.selectedText, "first");
        mouseClick(second, 25, 8, Qt.RightButton);
        tryCompare(menu, "opened", true);
        compare(first.selectedText, "", "a menu for another message cannot leave a misleading fragment behind");
        compare(menu.selectionText, "");
        menu.close();
        view.destroy();
    }

    function test_replyToSelectionKeepsTheCapturedFragment() {
        messages.fillMessages([message(1, {
            displayName: "<b>kira</b>",
            html: "One &lt;part&gt; remains",
            text: "One <part> remains"
        })]);
        const view = chat();
        const row = rowAt(view, 0);
        const body = child(row, "messageBody");
        const excerpt = child(view, "composerAimExcerpt");
        const bar = child(view, "composerAimBar");
        const menu = openMessageMenu(view, row);
        const quoteReply = child(menu, "menuReplyToSelection");
        compare(quoteReply.visible, false);
        menu.close();
        tryCompare(menu, "visible", false);

        body.select(4, 10);
        compare(body.selectedText, "<part>");
        openMessageMenu(view, row);
        compare(quoteReply.visible, true);
        compare(quoteReply.Accessible.name, "Reply to selection");
        compare(child(menu, "menuReply").visible, true);
        body.deselect();
        mouseClick(quoteReply);
        tryCompare(menu, "visible", false);
        tryCompare(bar, "visible", true);
        compare(calls("reply"), [[1, "<part>"]]);
        compare(child(view, "composerAimTitle").text, "Reply to <b>kira</b>");
        compare(excerpt.text, "<part>");
        compare(excerpt.textFormat, Text.PlainText);
        child(view, "composerInput").text = "My answer";
        compare(excerpt.text, "<part>");
        settle();
        mouseClick(child(view, "composerAimClose"));
        tryCompare(bar, "visible", false);

        body.select(4, 10);
        openMessageMenu(view, row);
        compare(quoteReply.visible, true);
        mouseClick(child(menu, "menuReply"));
        tryCompare(menu, "visible", false);
        tryCompare(bar, "visible", true);
        compare(calls("reply"), [[1, "<part>"], [1]]);
        compare(excerpt.text, "One <part> remains");
        view.destroy();
    }

    function test_selectedMessagesHaveCircularChecksAndBatchContextActions() {
        messages.fillMessages([message(2, {canDelete: false, threadReplyCount: 0}),
                               message(1, {canDelete: true, canEdit: true, threadReplyCount: 0})]);
        const view = chat();
        const newer = rowAt(view, 0);
        const older = rowAt(view, 1);
        const clipboard = Qt.createQmlObject("import QtQuick; TextEdit { visible: false }", testCase.Window.contentItem);
        clipboard.paste();
        const previous = clipboard.text;
        try {
            view.toggleMessage(older);
            const selectedBlock = child(older, "messageBlock");
            const highlight = child(older, "messageSelectionBackground");
            const selectedCheck = child(older, "messageSelectionCheck");
            compare(selectedBlock.radius, 0);
            compare(highlight.visible, true);
            verify(highlight.width >= selectedCheck.mapToItem(highlight, selectedCheck.width, 0).x,
                   "the selected background reaches through the check column");
            const check = child(newer, "messageSelectionCheck");
            compare(check.radius, check.width / 2);
            verify(check.mapToItem(newer, 0, 0).x > child(newer, "messageBody").mapToItem(newer, 0, 0).x,
                   "message selection checks sit at the right edge");
            mouseClick(check);
            compare(view.selectedMessages.length, 2);
            mouseClick(child(newer, "messageBody"), 20, 8, Qt.RightButton);
            const menu = child(view, "messageMenu");
            tryCompare(menu, "opened", true);
            compare(menu.batchMode, true);
            compare(menu.selectedCount, 2);
            compare(child(menu, "menuCopyText").text, "Copy selected as text");
            compare(child(menu, "menuEditMessage").visible, false);
            compare(child(menu, "menuPinMessage").visible, false);
            compare(child(menu, "menuDiscussThread").visible, false);
            compare(child(menu, "menuSelectText").visible, false);
            compare(child(menu, "menuDeleteSelected").visible, true);
            compare(child(menu, "menuDeleteSelected").enabled, false);
            mouseClick(child(menu, "menuCopyText"));
            tryCompare(menu, "visible", false);
            clipboard.text = "";
            clipboard.paste();
            compare(clipboard.text, "kira: hello 1\n\nkira: hello 2");
            mouseClick(child(older, "messageBody"), 20, 8, Qt.RightButton);
            tryCompare(menu, "opened", true);
            mouseClick(child(menu, "menuForwardSelected"));
            const forward = child(view, "forwardMessageDialog");
            tryCompare(forward, "opened", true);
            compare(forward.messageIds, [1, 2]);
            forward.close();
            tryCompare(forward, "visible", false);
            mouseClick(child(newer, "messageSelectionCheck"));
            compare(view.selectedMessages.length, 1);
            mouseClick(child(older, "messageBody"), 20, 8, Qt.RightButton);
            tryCompare(menu, "opened", true);
            compare(child(menu, "menuDeleteSelected").enabled, true);
            mouseClick(child(menu, "menuDeleteSelected"));
            const confirmation = child(view, "deleteSelectedMessagesDialog");
            tryCompare(confirmation, "opened", true);
            compare(calls("remove").length, 0);
            confirmation.reject();
            tryCompare(confirmation, "visible", false);
            mouseClick(child(older, "messageBody"), 20, 8, Qt.RightButton);
            tryCompare(menu, "opened", true);
            mouseClick(child(menu, "menuClearSelection"));
            tryCompare(menu, "visible", false);
            tryCompare(view, "selecting", false);
            compare(check.visible, false);
            mouseClick(child(older, "messageBody"), 20, 8, Qt.RightButton);
            tryCompare(menu, "opened", true);
            compare(menu.batchMode, false);
            compare(child(menu, "menuDiscussThread").visible, true, "normal-message discussions stay available");
            menu.close();
        } finally {
            clipboard.text = previous;
            clipboard.selectAll();
            clipboard.copy();
            clipboard.destroy();
            view.destroy();
        }
    }

    function test_messageTextCanBeSelectedCopiedAndCannotBeEdited() {
        messages.fillMessages([message(1, {html: "hello <b>world</b>", text: "hello world"})]);
        const view = chat();
        const row = rowAt(view, 0);
        const body = child(row, "messageBody");
        const clipboard = Qt.createQmlObject("import QtQuick; TextEdit { visible: false }", testCase.Window.contentItem);
        clipboard.paste();
        const previous = clipboard.text;
        try {
            const from = body.positionToRectangle(0);
            const to = body.positionToRectangle(5);
            mousePress(body, from.x + 1, from.y + from.height / 2);
            mouseMove(body, to.x, to.y + to.height / 2, 50);
            mouseRelease(body, to.x, to.y + to.height / 2);
            compare(body.selectedText, "hello");
            keyClick(Qt.Key_C, Qt.ControlModifier);
            clipboard.text = "";
            clipboard.paste();
            compare(clipboard.text, "hello");
            mouseClick(body, to.x, to.y + to.height / 2, Qt.RightButton);
            const menu = child(view, "messageMenu");
            tryCompare(menu, "opened", true);
            compare(menu.selectionText, "hello");
            mouseClick(child(menu, "menuCopyText"));
            tryCompare(menu, "visible", false);
            clipboard.text = "";
            clipboard.paste();
            compare(clipboard.text, "hello", "the context menu copies the selected fragment");
            const original = body.text;
            keyClick(Qt.Key_X);
            compare(body.text, original, "selected chat text remains read-only");
            mouseDoubleClickSequence(body, to.x + 8, to.y + to.height / 2);
            verify(body.selectedText.length > 0);
            compare(calls("reply").length, 0, "double-click selects text without replying");
        } finally {
            clipboard.text = previous;
            clipboard.selectAll();
            clipboard.copy();
            clipboard.destroy();
            view.destroy();
        }
    }

    function test_desktopMessageMenuDoesNotOfferTextSelection() {
        messages.fillMessages([message(1)]);
        const view = chat();
        const row = rowAt(view, 0);
        mouseClick(child(row, "messageBlock"), 200, 10, Qt.RightButton);
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true);
        compare(child(menu, "menuSelectText").visible, false);
        compare(child(menu, "menuCopyMedia").visible, false);
        menu.close();
        tryCompare(menu, "visible", false);
        view.destroy();
    }

    function test_mediaContextMenuKeepsClickedAttachmentAndShadesOnlyIt() {
        const preview = "data:image/svg+xml," + encodeURIComponent("<svg xmlns='http://www.w3.org/2000/svg' width='400' height='60'><rect width='400' height='60' fill='white'/></svg>");
        messages.fillMessages([message(1, {attachments: [
            attachment(31, "image", {width: 400, height: 60, preview: preview}),
            attachment(32, "image", {width: 400, height: 60, preview: preview})
        ]})]);
        const view = chat();
        const row = rowAt(view, 0);
        const first = child(row, "messageAttachmentSlot0");
        const second = child(row, "messageAttachmentSlot1");
        const firstShade = child(first, "messageMediaContextShade");
        const secondShade = child(second, "messageMediaContextShade");
        tryCompare(child(first, "attachmentPreview"), "status", Image.Ready);
        tryCompare(child(second, "attachmentPreview"), "status", Image.Ready);
        const sample = item => {
            waitForRendering(view);
            const point = item.mapToItem(view, 350, 45);
            return grabImage(view).pixel(Math.round(point.x), Math.round(point.y));
        };
        const firstPixel = sample(first);
        const secondPixel = sample(second);
        compare(firstShade.visible, false);
        compare(secondShade.visible, false);
        mouseClick(second, 10, 10, Qt.RightButton);
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true);
        compare(menu.mediaId, 32);
        compare(child(menu, "menuCopyMedia").visible, true);
        compare(firstShade.visible, false);
        compare(secondShade.visible, true);
        waitForRendering(view);
        verify(Qt.colorEqual(sample(first), firstPixel), "unselected media keeps its appearance");
        verify(!Qt.colorEqual(sample(second), secondPixel), "selected media is dimmed");
        mouseMove(first, 10, 10);
        compare(menu.mediaId, 32, "the target is fixed when the menu opens");
        mouseClick(child(menu, "menuCopyMedia"));
        tryCompare(menu, "visible", false);
        compare(calls("copyMedia"), [[32]]);
        compare(secondShade.visible, false);

        mouseClick(first, 10, 10, Qt.RightButton);
        tryCompare(menu, "opened", true);
        compare(menu.mediaId, 31);
        compare(firstShade.visible, true);
        compare(secondShade.visible, false);
        menu.close();
        tryCompare(menu, "visible", false);
        compare(firstShade.visible, false);
        mouseClick(child(row, "messageBody"), 5, 5, Qt.RightButton);
        tryCompare(menu, "opened", true);
        compare(menu.mediaId, -1, "a click outside several media does not reuse the previous target");
        compare(child(menu, "menuCopyMedia").visible, false);
        menu.close();
        tryCompare(menu, "visible", false);
        view.destroy();
    }

    function test_messageSelectionCopiesInOrderAndRespectsDeletePermission() {
        messages.fillMessages([message(2), message(1, {canDelete: true})]);
        const view = chat();
        const newer = rowAt(view, 0);
        const older = rowAt(view, 1);
        const clipboard = Qt.createQmlObject("import QtQuick; TextEdit { visible: false }", testCase.Window.contentItem);
        clipboard.paste();
        const previous = clipboard.text;
        try {
            mouseClick(child(newer, "messageBlock"), 200, 10, Qt.RightButton);
            const menu = child(view, "messageMenu");
            tryCompare(menu, "opened", true);
            mouseClick(child(menu, "menuSelectMessage"));
            tryCompare(menu, "visible", false);
            tryCompare(view, "selecting", true);
            compare(newer.selected, true);
            mouseClick(child(older, "messageBlock"), 50, 10);
            compare(view.selectedMessages.length, 2);
            compare(older.selected, true);
            compare(child(view, "deleteSelectedMessages").enabled, false);
            mouseClick(child(view, "copySelectedMessages"));
            clipboard.text = "";
            clipboard.paste();
            compare(clipboard.text, "kira: hello 1\n\nkira: hello 2");
            mouseClick(child(newer, "messageBody"), 20, 8);
            compare(view.selectedMessages.length, 1);
            compare(child(view, "deleteSelectedMessages").enabled, true);
            mouseClick(child(view, "deleteSelectedMessages"));
            const confirmation = child(view, "deleteSelectedMessagesDialog");
            tryCompare(confirmation, "opened", true);
            compare(calls("remove").length, 0);
            confirmation.reject();
            tryCompare(confirmation, "visible", false);
            keyClick(Qt.Key_Escape);
            tryCompare(view, "selecting", false);
            view.toggleMessage(older);
            messages.channelId = 8;
            tryCompare(view, "selecting", false, 5000, "selection is scoped to its conversation");
        } finally {
            clipboard.text = previous;
            clipboard.selectAll();
            clipboard.copy();
            clipboard.destroy();
            view.destroy();
        }
    }

    function test_forwardingKeepsItsSourceAndSelectionUntilTheRequestSucceeds() {
        messages.currentLocation = {serverId: 1, channelId: 7};
        messages.fillConversations([{id: 9, displayName: "Bob", groupId: -1},
                                    {id: 4, displayName: "Team", groupId: 4}]);
        messages.fillMessages([message(2), message(1)]);
        const view = chat();
        view.toggleMessage(rowAt(view, 1));
        view.toggleMessage(rowAt(view, 0));
        mouseClick(child(view, "forwardSelectedMessages"));
        const dialog = child(view, "forwardMessageDialog");
        tryCompare(dialog, "opened", true);
        compare(dialog.messageIds, [1, 2]);
        compare(dialog.source, {serverId: 1, channelId: 7});
        const destinations = child(dialog, "forwardDestinationsList");
        tryCompare(destinations, "count", 2);
        tryVerify(() => destinations.itemAtIndex(0) !== null);
        mouseClick(destinations.itemAtIndex(0));
        mouseClick(child(dialog, "forwardConfirmButton"));
        compare(calls("forward"), [[{serverId: 1, channelId: 7}, {userId: 9}, [1, 2]]]);
        compare(dialog.visible, true, "wait for actual forwarding result");
        compare(child(dialog, "forwardConfirmButton").enabled, false);
        compare(calls("openDirect").length, 0);
        messages.finishForward("Destination no longer available");
        tryCompare(child(dialog, "forwardErrorText"), "visible", true);
        compare(view.selectedMessages.length, 2, "failure keeps the batch available for retry");
        mouseClick(child(dialog, "forwardConfirmButton"));
        messages.finishForward();
        tryCompare(dialog, "visible", false);
        tryCompare(view, "selecting", false);
        view.destroy();
    }

    function test_forwardedAuthorIsLiteralTextAndQuickReactionsUseTheirMessage() {
        messages.fillMessages([message(1, {forwardedAuthor: "<b>Alice</b>"})]);
        const view = chat();
        const row = rowAt(view, 0);
        const origin = child(row, "messageForwardedAuthor");
        compare(origin.visible, true);
        compare(origin.text, "Forwarded from <b>Alice</b>");
        compare(origin.textFormat, Text.PlainText);
        mouseClick(child(row, "messageBlock"), 200, 10, Qt.RightButton);
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true);
        const quick = child(menu, "menuQuickReactions");
        compare(quick.visible, true);
        mouseClick(child(quick, "menuQuickReaction"));
        tryCompare(menu, "visible", false);
        compare(calls("react"), [[1, "❤️", true]]);
        view.destroy();
    }

    function test_quickReactionMenuUsesBundledGraphics() {
        const menu = load("MessageMenu", {clickPoint: Qt.point(100, 100), reactions: []}, testCase.Window.contentItem);
        menu.open();
        tryCompare(menu, "opened", true);
        const reactions = child(menu, "menuQuickReactionItems");
        const graphics = ["2764", "1f44d", "1f602", "1f525"];
        compare(reactions.count, graphics.length);
        for (let i = 0; i < graphics.length; ++i) {
            const image = child(reactions.itemAt(i), "menuQuickReactionImage");
            compare(String(image.source), "qrc:/emoji/svg/" + graphics[i] + ".svg");
            tryCompare(image, "status", Image.Ready);
        }
        menu.close();
    }

    function test_theContextMenuActionsRespectPermissionsAndOperateOnTheirMessage() {
        messages.fillMessages([message(2, {
                    displayName: "maks",
                    mine: true,
                    canEdit: true,
                    canDelete: true,
                    threadReplyCount: 2
                }), message(1)]);
        const view = chat();
        const own = rowAt(view, 0);
        const other = rowAt(view, 1);

        compare(findChild(own, "messageToolbar"), null);
        const menu = openMessageMenu(view, own);
        compare(child(menu, "menuEditMessage").visible, true);
        compare(child(menu, "menuDeleteMessage").visible, true);
        mouseClick(child(menu, "menuCopyText"));
        compare(calls("copyText"), [[2]]);
        tryCompare(menu, "visible", false);

        // Deleting asks for confirmation from the context menu.
        openMessageMenu(view, own);
        mouseClick(child(menu, "menuDeleteMessage"));
        const confirmation = child(view, "deleteMessageDialog");
        tryCompare(confirmation, "opened", true);
        compare(child(confirmation, "deleteMessageAuthor").text, "maks");
        compare(child(confirmation, "deleteMessageAuthor").textFormat, Text.PlainText);
        compare(child(confirmation, "deleteMessageText").text, "hello 2");
        verify(child(confirmation, "deleteMessageWarning").text.indexOf("2 thread replies") >= 0);
        confirmation.threadReplyCount = 0;
        verify(child(confirmation, "deleteMessageWarning").text.indexOf("thread") < 0);
        confirmation.threadReplyCount = 2;
        compare(calls("remove").length, 0);
        confirmation.reject();
        tryCompare(confirmation, "visible", false);
        compare(calls("remove").length, 0);

        openMessageMenu(view, own);
        mouseClick(child(menu, "menuDeleteMessage"));
        tryCompare(confirmation, "opened", true);
        child(confirmation, "confirmDeleteMessageButton").clicked();
        compare(calls("remove"), [[2]]);
        tryCompare(confirmation, "visible", false);

        openMessageMenu(view, own);
        mouseClick(child(menu, "menuEditMessage"));
        tryCompare(menu, "visible", false);
        compare(calls("startEdit"), [[2]]);
        tryCompare(own, "targeted", true);
        // The closed menu leaves the keyboard with the panel's field.
        tryCompare(child(view, "composerInput"), "inputFocused", true);
        compare(calls("edit").length, 0);
        keyClick(Qt.Key_Escape);
        tryCompare(own, "targeted", false);

        openMessageMenu(view, other);
        compare(child(menu, "menuReply").visible, true);
        mouseClick(child(menu, "menuReply"));
        tryCompare(menu, "visible", false);
        compare(calls("reply"), [[1]]);
        tryCompare(other, "targeted", true);
        tryCompare(child(view, "composerInput"), "inputFocused", true);
        messages.composeNew();

        // Someone else's message offers neither.
        openMessageMenu(view, other);
        compare(menu.messageId, 1);
        compare(child(menu, "menuEditMessage").visible, false);
        compare(child(menu, "menuDeleteMessage").visible, false);
        menu.close();
        compare(calls("remove").length, 1);
        compare(calls("edit").length, 0);
        view.destroy();
    }

    function test_openingTheMessageMenuDoesNotFocusReplyUntilKeyboardNavigation() {
        messages.fillMessages([message(1)]);
        const view = chat();
        const row = rowAt(view, 0);
        const menu = openMessageMenu(view, row);
        const reply = child(menu, "menuReply");

        mouseMove(child(view, "chatHeader"), 1, 1);
        tryVerify(() => !reply.lit);
        compare(reply.activeFocus, false);

        keyClick(Qt.Key_Down);
        const first = child(menu, "menuReply");
        tryCompare(first, "activeFocus", true);
        compare(first.lit, true);
        view.destroy();
    }

    function test_threadsOpenFromTheRootAndReturnToTheChannel() {
        channel();
        messages.fillMessages([
            message(3, {threadReplyCount: 2, threadUnread: true}),
            message(2),
            message(1)
        ]);
        const view = chat();
        const nextUnread = child(view, "nextUnreadThreadButton");
        compare(nextUnread.visible, false);
        messages.hasUnreadThreads = true;
        tryCompare(nextUnread, "visible", true);
        settle();
        mouseClick(nextUnread);
        compare(calls("openNextUnreadThread"), [[]]);
        messages.hasUnreadThreads = false;

        const original = rowAt(view, 0);
        const threadButton = child(original, "messageThreadButton");
        compare(threadButton.visible, true);
        compare(child(threadButton, "messageThreadCount").text, "2");
        verify(Qt.colorEqual(child(threadButton, "messageThreadCount").color, Theme.brand));
        compare(threadButton.Accessible.name, "Open thread with 2 replies");
        const zeroReply = rowAt(view, 1);
        compare(findChild(zeroReply, "messageThreadButton"), null,
                "zero replies do not add a permanent inline action");
        mouseClick(child(zeroReply, "messageBlock"), 200, 10, Qt.RightButton);
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true);
        compare(child(menu, "menuDiscussThread").text, "Discuss",
                "an omitted server count is represented as zero replies");
        mouseClick(child(menu, "menuDiscussThread"));
        tryCompare(menu, "visible", false);
        compare(calls("openThread"), [[2]]);
        messages.clearCalls();

        messages.composer = App.Messages.Composer.ReadOnly;
        compare(threadButton.visible, true, "read-only users can still open existing threads");
        mouseClick(child(zeroReply, "messageBlock"), 200, 10, Qt.RightButton);
        tryCompare(menu, "opened", true);
        compare(child(menu, "menuDiscussThread").visible, false,
                "read-only users cannot start a new thread");
        menu.close();
        tryCompare(menu, "visible", false);
        messages.composer = App.Messages.Composer.Ready;
        mouseClick(threadButton);
        compare(calls("openThread"), [[3]]);
        messages.clearCalls();

        mouseClick(child(original, "messageBlock"), 200, 10, Qt.RightButton);
        tryCompare(menu, "opened", true);
        compare(child(menu, "menuDiscussThread").visible, true);
        mouseClick(child(menu, "menuDiscussThread"));
        tryCompare(menu, "visible", false);
        compare(calls("openThread"), [[3]]);

        messages.threadRoot = {
            id: 3,
            displayName: "<b>kira</b>",
            avatarUrl: "",
            roleColor: "",
            text: "<b>Topic</b>"
        };
        messages.inThread = true;
        tryCompare(child(view, "threadTitle"), "visible", true);
        tryCompare(child(view, "threadRootPreview"), "visible", true);
        compare(child(view, "threadRootAuthor").text, "<b>kira</b>");
        compare(child(view, "threadRootAuthor").textFormat, Text.PlainText);
        compare(child(view, "threadRootText").text, "<b>Topic</b>");
        compare(child(view, "threadRootText").textFormat, Text.PlainText);
        compare(child(view, "messageList").model, messages.messages);
        compare(child(view, "composerInput").visible, true);
        const composer = child(view, "composer");
        child(view, "composerInput").text = "failed draft";
        composer.stash = "edit draft";
        composer.held = true;
        composer.shownComposing = App.Messages.Composing.Edit;
        mouseClick(child(view, "threadBackButton"));
        compare(calls("closeThread").length, 1);

        messages.threadRoot = {};
        messages.inThread = false;
        compare(child(view, "composerInput").text, "");
        compare(composer.stash, "");
        compare(composer.held, false);
        compare(composer.shownComposing, App.Messages.Composing.New);
        view.destroy();
    }

    function test_editingOpensTheMessageInThePanelAndGivesTheDraftBack() {
        messages.fillMessages([message(3, {
                    text: "newest <b>own</b>",
                    canEdit: true
                }), message(2, {
                    text: "old text",
                    canEdit: true
                }), message(1)]);
        const view = chat();
        const row = rowAt(view, 1);
        const input = child(view, "composerInput");
        const bar = child(view, "composerAimBar");
        const send = child(view, "composerSendButton");
        input.text = "my draft";
        const edit = () => {
            const menu = openMessageMenu(view, row);
            mouseClick(child(menu, "menuEditMessage"));
            tryCompare(bar, "visible", true);
            tryCompare(input, "inputFocused", true);
        };

        compare(bar.visible, false);
        edit();
        compare(calls("startEdit"), [[2]]);
        compare(child(view, "composerAimTitle").text, "Edit message");
        compare(child(view, "composerAimExcerpt").text, "old text");
        compare(child(view, "composerAimExcerpt").textFormat, Text.PlainText);
        compare(input.text, "old text");
        compare(row.targeted, true);
        compare(send.visible, true);
        compare(child(view, "composerAttachButton").visible, false, "an edit keeps its attachments");
        compare(child(row, "messageBody").visible, true, "the row keeps its text: the panel edits it");
        input.text = "new text";
        keyClick(Qt.Key_Return);
        compare(calls("edit"), [[2, "new text"]]);
        tryCompare(bar, "visible", false);
        compare(input.text, "my draft");
        compare(row.targeted, false);

        edit();
        input.text = "discarded";
        keyClick(Qt.Key_Escape);
        tryCompare(bar, "visible", false);
        compare(input.text, "my draft");
        compare(calls("edit").length, 1);

        edit();
        settle();
        mouseClick(child(view, "composerAimClose"));
        tryCompare(bar, "visible", false);
        compare(input.text, "my draft");

        // The panel's limit holds for an edit too.
        edit();
        input.text = "x".repeat(4003);
        verify(Qt.colorEqual(child(view, "composerField").border.color, Theme.danger));
        compare(child(view, "composerOverLimit").visible, true);
        keyClick(Qt.Key_Return);
        compare(calls("edit").length, 1);
        compare(bar.visible, true);
        keyClick(Qt.Key_Escape);
        tryCompare(bar, "visible", false);

        // Up in an empty field edits our newest message.
        input.text = "";
        input.focusInput();
        keyClick(Qt.Key_Up);
        compare(calls("editLast").length, 1);
        tryCompare(bar, "visible", true);
        compare(input.text, "newest <b>own</b>");
        keyClick(Qt.Key_Escape);
        tryCompare(bar, "visible", false);
        compare(input.text, "");
        input.text = "typed";
        input.focusInput();
        keyClick(Qt.Key_Up);
        compare(calls("editLast").length, 1, "only from an empty field");
        view.destroy();
    }

    function test_theComposerSendsOnEnterWhenTheCoreAllows() {
        channel();
        const composer = make("Composer", {
            width: 600
        }, testCase.Window.contentItem);
        const input = child(composer, "composerInput");
        const placeholder = child(composer, "chatInputPlaceholder");
        compare(placeholder.text, "Message #general");
        compare(placeholder.textFormat, Text.PlainText);
        compare(placeholder.visible, true);

        composer.focusInput();
        tryCompare(input, "inputFocused", true);
        keyClick(Qt.Key_Return);
        compare(calls("send").length, 0);

        keyClick(Qt.Key_A);
        keyClick(Qt.Key_Return, Qt.ShiftModifier);
        keyClick(Qt.Key_B);
        compare(input.text, "a\nb");
        compare(placeholder.visible, false);
        compare(calls("send").length, 0);

        keyClick(Qt.Key_Return);
        compare(calls("send"), [["a\nb"]]);
        compare(input.text, "");
        messages.sent();
        compare(input.text, "");

        input.text = "retry me";
        keyClick(Qt.Key_Return);
        compare(input.text, "");
        messages.sendFailed();
        compare(input.text, "retry me");

        keyClick(Qt.Key_Return);
        input.text = "next draft";
        messages.sendFailed();
        compare(input.text, "retry me\nnext draft");

        input.text = "while sending";
        messages.sending = App.Messages.Sending.Sending;
        keyClick(Qt.Key_Return);
        compare(calls("send").length, 3);
        compare(input.text, "while sending");
        compare(child(composer, "composerCoolingHint").visible, false);

        direct();
        compare(placeholder.text, "Message @kira");
        composer.destroy();
    }

    function test_pastedFilesAttachInsteadOfTheirAddresses() {
        channel();
        messages.clipboardFiles = true;
        const composer = make("Composer", {
            width: 600
        }, testCase.Window.contentItem);
        const input = child(composer, "composerInput");
        composer.focusInput();
        tryCompare(input, "inputFocused", true);
        keySequence(StandardKey.Paste);
        compare(calls("attachClipboard").length, 1);
        compare(input.text, "");
        composer.destroy();
    }

    function test_screenshotPasteFromHistoryKeepsTheDraftAndLeavesSearchAlone() {
        channel();
        messages.clipboardFiles = true;
        messages.canAttach = true;
        const view = chat();
        const input = child(view, "chatInputArea");
        tryCompare(input, "activeFocus", true);
        input.text = "draft";
        const history = child(view, "messageList");
        history.forceActiveFocus();
        tryCompare(history, "activeFocus", true);
        keySequence(StandardKey.Paste);
        compare(calls("attachClipboard").length, 1);
        compare(input.text, "draft");
        tryCompare(input, "activeFocus", true);
        keySequence(StandardKey.Paste);
        compare(calls("attachClipboard").length, 2);
        compare(calls("send").length, 0);
        view.openSearch();
        tryCompare(child(view, "messageSearchInput"), "activeFocus", true);
        keySequence(StandardKey.Paste);
        compare(calls("attachClipboard").length, 2);
        view.destroy();
    }

    function test_theComposerCountsDownAndRefusesTextOverTheLimit() {
        channel();
        const composer = make("Composer", {
            width: 600
        }, testCase.Window.contentItem);
        const input = child(composer, "composerInput");
        const counter = child(composer, "composerCounter");
        const field = child(composer, "composerField");
        const over = child(composer, "composerOverLimit");
        composer.focusInput();
        const singleLine = composer.height;

        input.text = "x".repeat(3799);
        compare(counter.visible, false);
        input.text = "x".repeat(3962);
        compare(counter.visible, true);
        compare(counter.text, "38");
        verify(Qt.colorEqual(counter.color, Theme.textMuted));
        compare(field.border.width, 0);
        compare(over.visible, false);

        input.text = "x".repeat(4124);
        compare(counter.text, "-124");
        verify(Qt.colorEqual(counter.color, Theme.dangerText));
        compare(field.border.width, 1);
        verify(Qt.colorEqual(field.border.color, Theme.danger));
        compare(over.visible, true);
        compare(over.text, "Message is 124 characters over the 4000 limit.");
        keyClick(Qt.Key_Return);
        compare(calls("send").length, 0);
        compare(input.text.length, 4124);

        // A long draft grows the field to its eight lines and no further.
        tryVerify(() => composer.height > singleLine * 2);
        const tall = composer.height;
        input.text = "x\n".repeat(40);
        tryVerify(() => composer.height > 0 && composer.height <= tall);
        input.text = "x";
        tryVerify(() => composer.height < tall / 2);
        composer.destroy();
    }

    function test_theCoolingHintShowsAfterARefusedSendAndKeepsTheText() {
        channel();
        const composer = make("Composer", {
            width: 600
        }, testCase.Window.contentItem);
        const input = child(composer, "composerInput");
        const hint = child(composer, "composerCoolingHint");
        composer.focusInput();
        input.text = "one more";

        messages.sending = App.Messages.Sending.Cooling;
        compare(hint.visible, false);
        keyClick(Qt.Key_Return);
        compare(calls("send").length, 0);
        compare(hint.visible, true);
        compare(hint.text, "Slow down: you can send again in a moment.");
        compare(input.text, "one more");

        messages.sending = App.Messages.Sending.Idle;
        compare(hint.visible, false);
        keyClick(Qt.Key_Return);
        compare(calls("send"), [["one more"]]);
        // The next cooldown starts without the hint.
        messages.sending = App.Messages.Sending.Cooling;
        compare(hint.visible, false);
        composer.destroy();
    }

    function test_theComposerSaysWhyNothingCanBeWritten() {
        direct();
        messages.title = "<b>kira</b>";
        const composer = make("Composer", {
            width: 600
        }, testCase.Window.contentItem);
        const field = child(composer, "composerField");
        const readOnly = child(composer, "composerReadOnlyBar");
        const blocked = child(composer, "composerBlockedBar");
        const refused = child(composer, "composerRefusedBar");
        const input = child(composer, "composerInput");
        compare(field.visible, true);
        compare(readOnly.visible, false);
        compare(blocked.visible, false);
        compare(refused.visible, false);

        messages.composer = App.Messages.Composer.Pending;
        compare(field.visible, true);
        compare(readOnly.visible, false);
        compare(child(composer, "composerSendButton").enabled, false);
        compare(child(composer, "composerAttachButton").enabled, false);
        compare(child(composer, "composerEmojiButton").Accessible.name, "Emoji");
        composer.focusInput();
        tryVerify(() => input.inputFocused);
        input.text = "draft while loadin";
        keyClick(Qt.Key_End);
        keyClick(Qt.Key_G);
        keyClick(Qt.Key_Return);
        compare(calls("send"), []);
        compare(calls("canSend"), [], "pending Enter must not ask the core to send");
        compare(input.text, "draft while loading");
        verify(input.inputFocused);
        messages.composer = App.Messages.Composer.Ready;
        compare(input.text, "draft while loading");
        compare(child(composer, "composerSendButton").enabled, true);

        messages.composer = App.Messages.Composer.ReadOnly;
        compare(field.visible, false);
        compare(readOnly.visible, true);
        compare(child(composer, "composerReadOnlyBarText").text, "You do not have permission to send messages in this channel.");
        compare(child(composer, "composerReadOnlyBarButton").visible, false);

        messages.composer = App.Messages.Composer.Blocked;
        compare(field.visible, false);
        compare(readOnly.visible, false);
        compare(blocked.visible, true);
        compare(child(composer, "composerBlockedBarText").text, "You blocked <b>kira</b>. Neither of you can send messages here.");
        compare(child(composer, "composerBlockedBarText").textFormat, Text.PlainText);
        mouseClick(child(composer, "composerBlockedBarButton"));
        compare(calls("unblock"), [[5]]);

        messages.composer = App.Messages.Composer.Refused;
        compare(blocked.visible, false);
        compare(refused.visible, true);
        compare(child(composer, "composerRefusedBarText").text, "You can't message this user.");
        compare(field.visible, true);
        tryVerify(() => refused.mapToItem(composer, 0, refused.height).y <= field.mapToItem(composer, 0, 0).y);
        composer.focusInput();
        child(composer, "composerInput").text = "again";
        keyClick(Qt.Key_Return);
        compare(calls("send"), [["again"]]);
        composer.destroy();
    }

    function test_theComposerAttachesFilesAndShowsThemAsChips() {
        channel();
        const composer = make("Composer", {
            width: 700
        }, testCase.Window.contentItem);
        const attach = child(composer, "composerAttachButton");
        const chips = child(composer, "composerUploads");
        compare(attach.visible, true);
        verify(attach.Accessible.name !== "");
        compare(child(composer, "composerFilePicker").fileMode, FileDialog.OpenFiles);
        compare(chips.visible, false);
        const bare = composer.height;

        composer.attachFiles(["file:///tmp/one.png", "file:///tmp/two.mp4"]);
        compare(calls("attach"), [["file:///tmp/one.png"], ["file:///tmp/two.mp4"]]);

        const thumbnail = uiTestHarness.makeImage(32, 32, "blue").toString();
        messages.fillUploads([{
                    id: 1,
                    name: "one.png",
                    sizeText: "412 KB",
                    state: App.Messages.UploadState.Ready,
                    thumbnail: thumbnail
                }, {
                    id: 2,
                    name: "two.mp4",
                    state: App.Messages.UploadState.Uploading,
                    progress: 0.64
                }, {
                    id: 3,
                    name: "<b>three</b>.mkv",
                    state: App.Messages.UploadState.Failed,
                    problem: "Over 50 MB"
                }]);
        tryCompare(chips, "count", 3);
        tryCompare(chips, "visible", true);
        verify(composer.height > bare);
        tryVerify(() => chips.itemAtIndex(2) !== null);
        const ready = chips.itemAtIndex(0);
        const uploading = chips.itemAtIndex(1);
        const failed = chips.itemAtIndex(2);

        compare(child(ready, "uploadChipName").text, "one.png");
        compare(child(ready, "uploadChipDetail").text, "412 KB");
        compare(child(ready, "uploadChipDetail").visible, true);
        compare(child(ready, "uploadChipProgress").visible, false);
        compare(child(ready, "uploadChipThumbnail").source.toString(), thumbnail);
        compare(child(ready, "uploadChipThumbnail").autoTransform, true);
        compare(child(ready, "uploadChipFrame").border.width, 0);

        compare(child(uploading, "uploadChipProgress").visible, true);
        compare(child(uploading, "uploadChipDetail").visible, false);
        compare(child(uploading, "uploadChipPercent").text, "64%");
        fuzzyCompare(child(uploading, "uploadChipProgressFill").width / child(uploading, "uploadChipProgress").width, 0.64, 0.01);

        compare(child(failed, "uploadChipName").text, "<b>three</b>.mkv");
        compare(child(failed, "uploadChipName").textFormat, Text.PlainText);
        compare(child(failed, "uploadChipDetail").text, "Over 50 MB");
        verify(Qt.colorEqual(child(failed, "uploadChipDetail").color, Theme.dangerText));
        compare(child(failed, "uploadChipFrame").border.width, 1);
        // Every state keeps one chip size.
        compare(failed.height, ready.height);
        compare(uploading.height, ready.height);

        const textOnly = child(composer, "sendTextOnly");
        verify(!textOnly.visible);
        composer.text = "urgent";
        tryCompare(textOnly, "visible", true);
        composer.submit();
        compare(calls("send"), []);
        settle();
        mouseClick(textOnly);
        compare(calls("send"), [["urgent", false]]);
        compare(chips.count, 3);

        verify(child(failed, "uploadChipRemove").Accessible.name !== "");
        mouseClick(child(failed, "uploadChipRemove"));
        mouseClick(child(uploading, "uploadChipRemove"));
        compare(calls("detach"), [[3], [2]]);

        messages.maxUploads = 3;
        compare(attach.enabled, false);
        messages.canAttach = false;
        compare(attach.visible, false);
        composer.destroy();
    }

    function test_filesDroppedOnTheChatAreAttachedWhereAttachingIsAllowed() {
        const view = chat();
        compare(child(view, "chatDropArea").keys, ["text/uri-list"]);
        view.attachDropped(["file:///tmp/dropped.png", "file:///tmp/more.zip"]);
        compare(calls("attach"), [["file:///tmp/dropped.png"], ["file:///tmp/more.zip"]]);

        messages.canAttach = false;
        view.attachDropped(["file:///tmp/refused.png"]);
        messages.canAttach = true;
        messages.composer = App.Messages.Composer.ReadOnly;
        view.attachDropped(["file:///tmp/refused.png"]);
        compare(calls("attach").length, 2);
        view.destroy();
    }

    function test_anImageKeepsItsFrameAndFetchesItsPreviewOnce() {
        channel();
        const frame = (fields, maxWidth) => {
            const item = make("ImageAttachment", {
                attachment: attachment(41, "image", fields),
                maxWidth: maxWidth ?? 600
            }, testCase.Window.contentItem);
            const size = [item.width, item.height];
            item.destroy();
            return size;
        };
        compare(frame({
            width: 1920,
            height: 1080
        }), [400, 225]);
        compare(frame({
            width: 600,
            height: 1200
        }), [150, 300]);
        compare(frame({
            width: 100,
            height: 50
        }), [100, 50]);
        compare(frame({}), [320, 180]);
        compare(frame({
            width: 1920,
            height: 1080
        }, 200), [200, 113]);
        compare(calls("fetch").length, 5);
        messages.clearCalls();

        const preview = uiTestHarness.makeImage(64, 36, "green").toString();
        messages.fillMessages([message(1, {
                    attachments: [attachment(41, "image", {
                            width: 1920,
                            height: 1080
                        })]
                })]);
        const view = chat();
        const row = rowAt(view, 0);
        const image = child(row, "imageAttachment");
        const picture = child(image, "attachmentPreview");
        // The frame is there before the picture.
        compare([image.width, image.height], [400, 225]);
        compare(child(image, "attachmentPlaceholder").visible, true);
        compare(picture.autoTransform, true);
        compare(picture.status, Image.Null);
        compare(calls("fetch"), [[41, true]]);
        const height = row.height;

        messages.fillMessages([message(1, {
                    attachments: [attachment(41, "image", {
                            width: 1920,
                            height: 1080,
                            progress: 0.5
                        })]
                })]);
        messages.fillMessages([message(1, {
                    attachments: [attachment(41, "image", {
                            width: 1920,
                            height: 1080,
                            preview: preview
                        })]
                })]);
        tryCompare(picture, "status", Image.Ready);
        // The same picture took the update: nothing was built again or asked again.
        compare(picture.cache, false);
        compare(picture.sourceSize, Qt.size(400 * picture.Screen.devicePixelRatio, 300 * picture.Screen.devicePixelRatio));
        compare(child(row, "imageAttachment"), image);
        compare([image.width, image.height], [400, 225]);
        compare(row.height, height);
        compare(calls("fetch"), [[41, true]]);
        view.destroy();

        // A preview already there, or already on its way, is not asked for.
        messages.clearCalls();
        const cached = make("ImageAttachment", {
            inView: false,
            attachment: attachment(42, "image", {
                preview: preview
            })
        }, testCase.Window.contentItem);
        const cachedPicture = child(cached, "attachmentPreview");
        compare(cachedPicture.status, Image.Null);
        cached.inView = true;
        tryCompare(cachedPicture, "status", Image.Ready);
        cached.inView = false;
        tryCompare(cachedPicture, "status", Image.Null);
        cached.destroy();
        make("ImageAttachment", {
            attachment: attachment(43, "image", {
                progress: 0.2
            })
        }, testCase.Window.contentItem).destroy();
        compare(calls("fetch").length, 0);
    }

    function test_restoredImageRequestsPreviewOncePerVisibleVisit() {
        messages.canFetchAttachments = false;
        const show = fields => messages.fillMessages([message(1, {attachments: [
            attachment(41, "image", Object.assign({width: 1200, height: 400}, fields))
        ]})]);
        show({});
        const view = chat();
        const row = rowAt(view, 0);
        const image = child(row, "imageAttachment");
        verify(!image.enabled);
        compare(calls("fetch"), []);

        messages.canFetchAttachments = true;
        tryCompare(image, "enabled", true);
        compare(calls("fetch"), [[41, true]]);
        // A failed preview leaves its URL empty. Unrelated row updates must not poll.
        show({progress: 0.5});
        show({});
        compare(calls("fetch"), [[41, true]]);
        row.viewTop = row.height + 1;
        tryCompare(image, "inView", false);
        compare(calls("fetch"), [[41, true]]);
        row.viewTop = 0;
        tryCompare(image, "inView", true);
        compare(calls("fetch"), [[41, true], [41, true]]);

        const preview = uiTestHarness.makeImage(64, 36, "green").toString();
        show({preview: preview});
        tryCompare(child(image, "attachmentPreview"), "status", Image.Ready);
        row.viewTop = row.height + 1;
        row.viewTop = 0;
        compare(calls("fetch").length, 2);
        view.destroy();
    }

    function test_anImageOpensInTheLightboxWhichFetchesTheOriginal() {
        const preview = uiTestHarness.makeImage(64, 36, "green").toString();
        const original = uiTestHarness.makeImage(640, 360, "blue").toString();
        const shown = fields => [message(1, {
                    attachments: [attachment(41, "image", Object.assign({
                                name: "<i>after</i>.png",
                                sizeText: "412 KB",
                                width: 1920,
                                height: 1080,
                                preview: preview
                            }, fields ?? {}))]
                })];
        messages.fillMessages(shown());
        const view = chat();
        const image = child(rowAt(view, 0), "imageAttachment");
        compare(calls("fetch").length, 0);
        verify(image.Accessible.name.indexOf("<i>after</i>.png") !== -1);

        mouseClick(image);
        const lightbox = child(view, "lightbox");
        tryCompare(lightbox, "opened", true);
        compare(calls("fetch"), [[41, false]]);
        const frame = child(lightbox, "lightboxFrame");
        const still = child(lightbox, "lightboxPreview");
        compare(still.source.toString(), preview);
        compare(still.visible, true);
        compare(still.status, Image.Ready);
        compare(still.autoTransform, true);
        // It covers the window, and the frame has the picture's shape at once.
        compare([lightbox.width, lightbox.height], [testCase.Window.contentItem.width, testCase.Window.contentItem.height]);
        fuzzyCompare(frame.width / frame.height, 16 / 9, 0.01);
        compare(child(lightbox, "lightboxName").text, "<i>after</i>.png");
        compare(child(lightbox, "lightboxName").textFormat, Text.PlainText);
        compare(child(lightbox, "lightboxDetail").text, "1920 × 1080 - 412 KB");
        verify(child(lightbox, "lightboxSaveButton").Accessible.name !== "");
        verify(child(lightbox, "lightboxCloseButton").Accessible.name !== "");
        const size = [frame.width, frame.height];

        messages.fillMessages(shown({
            source: original
        }));
        const full = child(lightbox, "lightboxOriginal");
        tryCompare(full, "status", Image.Ready);
        compare(full.source.toString(), original);
        compare(full.autoTransform, true);
        compare(full.visible, true);
        compare(still.visible, false);
        compare([frame.width, frame.height], size);
        compare(calls("fetch").length, 1);

        const saving = child(lightbox, "lightboxSaveDialog");
        mouseClick(child(lightbox, "lightboxSaveButton"));
        tryCompare(saving, "visible", true);
        saving.save("file:///tmp/saved.png");
        saving.reject();
        tryCompare(saving, "visible", false);
        activate();
        compare(calls("saveAs"), [[41, "file:///tmp/saved.png"]]);
        compare(lightbox.opened, true);

        // A click on the picture stays; a click on the scrim, Escape and the button close.
        mouseClick(frame);
        wait(50);
        compare(lightbox.opened, true);
        mouseClick(child(lightbox, "lightboxScrim"), 20, 300);
        tryCompare(lightbox, "visible", false);

        mouseClick(image);
        tryCompare(lightbox, "opened", true);
        // The original is there: nothing more to ask for.
        compare(calls("fetch").length, 1);
        keyClick(Qt.Key_Escape);
        tryCompare(lightbox, "visible", false);

        mouseClick(image);
        tryCompare(lightbox, "opened", true);
        mouseClick(child(lightbox, "lightboxCloseButton"));
        tryCompare(lightbox, "visible", false);

        // A deleted message takes its picture away.
        mouseClick(image);
        tryCompare(lightbox, "opened", true);
        messages.fillMessages([]);
        tryCompare(lightbox, "visible", false);
        view.destroy();
    }

    function test_aGifPlaysByItselfOnlyUnderTheLimitInSightAndInAnActiveWindow() {
        messages.autoPlayMedia = true;
        channel();
        const movie = messages.writeFile("two.gif", gifHex).toString();
        const light = make("ImageAttachment", {
            attachment: attachment(51, "gif", {
                bytes: messages.autoGifBytes,
                width: 200,
                height: 100
            })
        }, testCase.Window.contentItem);
        compare(calls("fetch"), [[51, true], [51, false]]);
        compare(child(light, "gifBadge").visible, true);
        compare(child(light, "gifLoadButton").visible, false);
        compare(findChild(light, "attachmentAnimation"), null);
        compare(light.moving, false);

        light.attachment = attachment(51, "gif", {
            bytes: messages.autoGifBytes,
            width: 200,
            height: 100,
            source: movie
        });
        tryCompare(light, "moving", true);
        const animation = child(light, "attachmentAnimation");
        compare(animation.source.toString(), movie);
        compare(animation.frameCount, 2);
        compare(animation.autoTransform, true);
        compare(animation.playing, true);
        compare(child(light, "gifBadge").visible, false);
        compare([light.width, light.height], [200, 100]);
        light.active = false;
        compare(animation.playing, false);
        light.active = true;
        compare(animation.playing, true);
        // A playing GIF opens like a picture.
        spy.target = light;
        spy.signalName = "opened";
        spy.clear();
        mouseClick(light);
        compare(spy.count, 1);
        compare(calls("fetch").length, 2);
        light.destroy();

        // Over the limit it is a still with a button.
        messages.clearCalls();
        const heavy = make("ImageAttachment", {
            attachment: attachment(52, "gif", {
                bytes: messages.autoGifBytes + 1,
                sizeText: "12.6 MB",
                width: 252,
                height: 189
            })
        }, testCase.Window.contentItem);
        compare(calls("fetch"), [[52, true]]);
        compare(child(heavy, "gifLoadButton").visible, true);
        compare(child(heavy, "gifLoadText").text, "GIF - 12.6 MB");
        compare(child(heavy, "gifBadge").visible, false);
        spy.target = heavy;
        spy.clear();
        mouseClick(heavy);
        compare(spy.count, 0);
        compare(calls("fetch"), [[52, true], [52, false]]);
        heavy.attachment = attachment(52, "gif", {
            bytes: messages.autoGifBytes + 1,
            sizeText: "12.6 MB",
            width: 252,
            height: 189,
            progress: 0.37
        });
        compare(child(heavy, "gifLoadText").text, "GIF - 37%");
        mouseClick(heavy);
        compare(calls("fetch").length, 2);
        heavy.attachment = attachment(52, "gif", {
            bytes: messages.autoGifBytes + 1,
            sizeText: "12.6 MB",
            width: 252,
            height: 189,
            source: movie
        });
        tryCompare(heavy, "moving", true);
        compare(child(heavy, "gifLoadButton").visible, false);
        compare([heavy.width, heavy.height], [252, 189]);
        heavy.destroy();
    }

    function test_aGifInTheListStopsOutOfSightAndInAnInactiveWindow() {
        messages.autoPlayMedia = true;
        const movie = messages.writeFile("two.gif", gifHex).toString();
        const rows = history(40, 40);
        rows[0].attachments = [attachment(51, "gif", {
                width: 200,
                height: 100,
                preview: uiTestHarness.makeImage(200, 100, "green").toString(),
                source: movie
            })];
        messages.fillMessages(rows);
        const view = chat();
        const list = child(view, "messageList");
        const animation = child(rowAt(view, 0), "attachmentAnimation");
        tryCompare(animation, "playing", true);
        const preview = child(rowAt(view, 0), "attachmentPreview");
        tryCompare(preview, "status", Image.Null);

        view.windowActive = false;
        compare(animation.playing, false);
        view.windowActive = true;
        compare(animation.playing, true);

        mouseClick(child(rowAt(view, 0), "imageAttachment"));
        const lightbox = child(view, "lightbox");
        tryCompare(lightbox, "opened", true);
        compare(animation.playing, false);
        lightbox.close();
        tryCompare(animation, "playing", true);

        // Scrolled up by less than the cache keeps: the row lives on, out of sight.
        list.contentY -= list.height;
        tryVerify(() => list.itemAtIndex(0) !== null && !list.atYEnd);
        compare(animation.playing, false);
        list.positionViewAtBeginning();
        tryCompare(animation, "playing", true);
        view.destroy();
    }

    function test_mobileFlickDefersCachedGifUntilVisibleAndSettled() {
        messages.autoPlayMedia = true;
        const movie = messages.writeFile("scroll.gif", gifHex).toString();
        messages.fillMessages([message(1, {attachments: [
            attachment(51, "gif", {source: movie, width: 200, height: 100})
        ]})]);
        const view = chat({mobile: true, width: 360, height: 640});
        const row = rowAt(view, 0);
        const gif = child(row, "imageAttachment");
        tryCompare(gif, "moving", true);
        view.panel = ChatView.Panel.Search;
        tryCompare(gif, "active", false);
        compare(gif.mediaItem, null);
        view.panel = ChatView.Panel.Closed;
        tryCompare(gif, "moving", true);
        const playing = gif.mediaItem;
        row.listMoving = true;
        compare(gif.mediaItem, playing);
        row.viewTop = row.height + 1;
        tryCompare(gif, "mediaItem", null);
        row.viewTop = 0;
        compare(gif.active, false);
        compare(gif.mediaItem, null);
        row.listMoving = false;
        tryCompare(gif, "moving", true);
        view.destroy();
    }

    function test_gifAutomaticLoadingRequiresTheSettingAndAnActiveRow() {
        const item = make("ImageAttachment", {
            active: false,
            attachment: attachment(51, "gif", {width: 200, height: 100})
        }, testCase.Window.contentItem);
        compare(calls("fetch"), [[51, true]]);
        compare(findChild(item, "attachmentAnimation"), null);
        messages.autoPlayMedia = true;
        compare(calls("fetch"), [[51, true]]);
        item.active = true;
        compare(calls("fetch"), [[51, true], [51, false]]);
        item.active = false;
        compare(calls("cancel"), [[51, false]]);
        item.active = true;
        compare(calls("fetch"), [[51, true], [51, false], [51, false]]);
        messages.autoPlayMedia = false;
        compare(calls("cancel"), [[51, false], [51, false]]);
        compare(child(item, "gifLoadButton").visible, true);
    }

    function test_aCachedGifWaitsForTheSettingOrAnExplicitPlay() {
        const movie = messages.writeFile("two.gif", gifHex).toString();
        const item = make("ImageAttachment", {
            attachment: attachment(51, "gif", {source: movie, width: 200, height: 100})
        }, testCase.Window.contentItem);
        compare(findChild(item, "attachmentAnimation"), null);
        compare(item.moving, false);
        messages.autoPlayMedia = true;
        tryCompare(item, "moving", true);
        const automaticAnimation = child(item, "attachmentAnimation");
        messages.autoPlayMedia = false;
        compare(automaticAnimation.playing, false);
        compare(item.mediaActive, false);
        compare(item.mediaItem, null);
        tryCompare(item, "moving", false);
        tryVerify(() => findChild(item, "attachmentAnimation") === null);

        mouseClick(item);
        tryCompare(item, "moving", true);
        const animation = child(item, "attachmentAnimation");
        compare(animation.playing, true);
        messages.autoPlayMedia = true;
        messages.autoPlayMedia = false;
        compare(animation.playing, true);
        compare(calls("fetch"), [[51, true]]);
    }

    function test_automaticGifDownloadStopsWhenItsCardIsDestroyedOrReused() {
        messages.autoPlayMedia = true;
        const item = make("ImageAttachment", {
            attachment: attachment(51, "gif", {width: 200, height: 100})
        }, testCase.Window.contentItem);
        compare(calls("fetch"), [[51, true], [51, false]]);
        item.attachment = attachment(52, "gif", {width: 200, height: 100});
        compare(calls("cancel"), [[51, false]]);
        compare(calls("fetch"), [[51, true], [51, false], [52, true], [52, false]]);
        item.destroy();
        tryVerify(() => calls("cancel").length === 2);
        compare(calls("cancel"), [[51, false], [52, false]]);
    }

    function test_destroyingAGifCardKeepsAnExplicitDownloadAlive() {
        messages.autoPlayMedia = true;
        const item = make("ImageAttachment", {
            attachment: attachment(51, "gif", {width: 200, height: 100})
        }, testCase.Window.contentItem);
        mouseClick(item);
        compare(item.manuallyRequested, true);
        item.destroy();
        wait(0);
        compare(calls("cancel"), []);
    }

    function test_openingAnAutomaticGifKeepsTheLightboxDownloadAlive() {
        messages.autoPlayMedia = true;
        messages.fillMessages([message(1, {attachments: [attachment(51, "gif", {width: 200, height: 100})]})]);
        const view = chat();
        const item = child(rowAt(view, 0), "imageAttachment");
        compare(calls("fetch"), [[51, true], [51, false]]);
        mouseClick(item);
        tryCompare(child(view, "lightbox"), "opened", true);
        messages.autoPlayMedia = false;
        compare(calls("cancel"), []);
        compare(item.manuallyRequested, true);
    }

    function test_pendingMediaWaitsForConfirmation_data() {
        return [{tag: "image", kind: "image", type: "imageAttachment", fetches: [[51, true]]},
                {tag: "gif", kind: "gif", type: "imageAttachment", fetches: [[51, true], [51, false]]},
                {tag: "animation", kind: "animation", type: "animationAttachment", fetches: [[51, true], [51, false]]},
                {tag: "audio", kind: "audio", type: "audioAttachment", fetches: [[51, true]]},
                {tag: "video", kind: "video", type: "videoAttachment", fetches: []}];
    }

    function test_pendingMediaWaitsForConfirmation(data) {
        messages.autoPlayMedia = true;
        messages.streamSource = sound("confirmed.wav");
        const shown = pending => messages.fillMessages([message(1, {
            pending: pending,
            attachments: [attachment(51, data.kind, {width: 200, height: 100})]
        })]);
        shown(true);
        const view = chat();
        const item = child(rowAt(view, 0), data.type);
        compare(item.enabled, false);
        compare(calls("fetch"), []);
        compare(calls("stream"), []);

        shown(false);
        tryCompare(item, "enabled", true);
        compare(child(rowAt(view, 0), data.type), item);
        compare(calls("fetch"), data.fetches);
        compare(calls("stream"), data.kind === "video" ? [[51]] : []);
        shown(false);
        compare(calls("fetch"), data.fetches);
        compare(calls("stream"), data.kind === "video" ? [[51]] : []);
    }

    function test_theLightboxZoomsPansAndStepsThroughTheMessagesPictures() {
        const preview = uiTestHarness.makeImage(64, 36, "green").toString();
        messages.fillMessages([message(1, {
                    attachments: [attachment(41, "image", {
                            width: 1920,
                            height: 1080,
                            preview: preview
                        }), attachment(42, "file"), attachment(43, "gif", {
                            width: 64,
                            height: 48,
                            preview: preview
                        })]
                })]);
        const view = chat();
        mouseClick(child(rowAt(view, 0), "imageAttachment"));
        const lightbox = child(view, "lightbox");
        tryCompare(lightbox, "opened", true);
        compare(lightbox.shown.id, 41);
        const frame = child(lightbox, "lightboxFrame");
        const scrim = child(lightbox, "lightboxScrim");
        const centre = scrim.mapFromItem(frame, frame.width / 2, frame.height / 2);
        const beside = Qt.point(centre.x - frame.width / 2 - 10, centre.y);

        mouseWheel(scrim, centre.x, centre.y, 0, 600);
        verify(lightbox.zoom > 2);
        compare(frame.layer.enabled, false);
        compare(child(lightbox, "lightboxName").visible, false);
        const before = lightbox.shownPanX;
        mouseDrag(scrim, centre.x, centre.y, 40, 0);
        fuzzyCompare(lightbox.shownPanX, before + 40, 1);
        mouseClick(scrim, beside.x, beside.y);
        wait(50);
        compare(lightbox.opened, true);

        mouseDoubleClickSequence(scrim, centre.x, centre.y);
        compare(lightbox.zoom, 1);
        compare(frame.layer.enabled, frame.maskSupported);
        mouseDoubleClickSequence(scrim, centre.x, centre.y);
        fuzzyCompare(lightbox.zoom, Math.max(2, 1920 / frame.width), 0.02);
        mouseWheel(scrim, centre.x, centre.y, -30, -20);
        mouseDoubleClickSequence(scrim, centre.x, centre.y);
        compare(lightbox.zoom, 1);

        compare(lightbox.canPrev, false);
        compare(lightbox.canNext, true);
        compare(child(lightbox, "lightboxPrevButton").visible, false);
        const fetches = calls("fetch").length;
        keyClick(Qt.Key_Right);
        compare(lightbox.shown.id, 43);
        compare(calls("fetch").length, fetches + 1);
        compare(calls("fetch")[fetches], [43, false]);
        compare(lightbox.canNext, false);
        mouseClick(child(lightbox, "lightboxPrevButton"));
        compare(lightbox.shown.id, 41);
        mouseClick(child(lightbox, "lightboxNextButton"));
        compare(lightbox.shown.id, 43);
        keyClick(Qt.Key_Left);
        compare(lightbox.shown.id, 41);

        mouseWheel(scrim, centre.x, centre.y, -300, 0);
        compare(lightbox.shown.id, 43);
        mouseWheel(scrim, centre.x, centre.y, 300, 0);
        compare(lightbox.shown.id, 43);
        wait(500);
        mouseWheel(scrim, centre.x, centre.y, 300, 0);
        compare(lightbox.shown.id, 41);
        mouseDrag(scrim, centre.x, centre.y, -200, 0);
        compare(lightbox.shown.id, 43);
        compare(lightbox.opened, true);

        mouseClick(scrim, beside.x, beside.y);
        tryCompare(lightbox, "visible", false);
        view.destroy();
    }

    function test_thePeersAvatarOpensLarge() {
        direct();
        const picture = uiTestHarness.makeImage(256, 256, "purple").toString();
        messages.peerAvatarUrl = twoFrameAvatar(picture);
        messages.fillMessages([]);
        const view = chat();
        const avatar = child(view, "peerIntroAvatar");
        tryVerify(() => avatar.visible && avatar.width > 0);
        mouseClick(avatar);
        const lightbox = child(view, "lightbox");
        tryCompare(lightbox, "opened", true);
        compare(lightbox.shown.source, avatar.avatarUrl);
        compare(lightbox.shown.preview, picture);
        const enlarged = child(lightbox, "lightboxAvatar");
        verifyAvatarFrames(enlarged);
        compare(child(lightbox, "lightboxSaveButton").visible, false);
        compare(child(lightbox, "lightboxDetail").visible, false);
        compare(child(lightbox, "lightboxName").text, "kira");
        compare(lightbox.canNext, false);
        compare(calls("fetch").length, 0);
        keyClick(Qt.Key_Escape);
        tryCompare(lightbox, "visible", false);
        compare(view.shownAvatar, null);
        view.destroy();
    }

    function test_aLongTouchOpensTheDesktopMessageMenu() {
        messages.fillMessages([message(1)]);
        const view = chat({mobile: false});
        const block = child(rowAt(view, 0), "messageBlock");
        const touch = touchEvent(block);
        touch.press(0, block, 200, 10).commit();
        wait(Qt.styleHints.mousePressAndHoldInterval + 200);
        touch.release(0, block, 200, 10).commit();
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true);
        menu.close();
        view.destroy();
    }

    function test_posterWaitsForTheLastVisibleRow() {
        messages.posterSource = uiTestHarness.makeImage(64, 36, "blue");
        const player = make("AttachmentPlayer");
        verify(player.queueVideoPoster(81, messages));
        verify(player.queueVideoPoster(81, messages));
        player.cancelVideoPoster(81);
        compare(player.videoPosterQueue.length, 1);
        tryVerify(() => player.videoPoster(81) !== "");
        compare(calls("poster"), [[81]]);
        compare(calls("posterStore"), [[81]]);
        verify(player.queueVideoPoster(82, messages));
        player.cancelVideoPoster(82);
        compare(player.videoPosterQueue.length, 0);
        player.destroy();
    }

    function test_videoShowsTheFirstFrameWithoutStartingPlayback() {
        failOnWarning(/.*queueVideoPoster.*null.*/);
        const source = uiTestHarness.makeImage(64, 36, "blue").toString();
        messages.posterSource = source;
        const player = make("AttachmentPlayer");
        const video = make("VideoAttachment", {
            player: player,
            attachment: attachment(81, "video"),
            inView: false
        }, testCase.Window.contentItem);
        compare(calls("poster"), []);
        video.inView = true;
        const poster = child(video, "videoPoster");
        tryCompare(poster, "status", Image.Ready);
        compare(poster.source.toString(), source);
        compare(video.posterRequestedId, -1);
        compare(poster.visible, true);
        compare(player.attachmentId, -1);
        compare(calls("stream"), []);
        compare(calls("poster"), [[81]]);
        video.inView = false;
        tryCompare(poster, "status", Image.Null);
        video.inView = true;
        tryCompare(poster, "status", Image.Ready);
        wait(0);
        compare(calls("poster"), [[81]]);
        compare(calls("posterStore"), [[81]]);
        video.destroy();
        player.destroy();

        const restoredPlayer = make("AttachmentPlayer");
        const restoredVideo = make("VideoAttachment", {
            player: restoredPlayer,
            attachment: attachment(81, "video"),
            inView: true
        }, testCase.Window.contentItem);
        const restoredPoster = child(restoredVideo, "videoPoster");
        tryCompare(restoredPoster, "status", Image.Ready);
        compare(restoredPoster.source.toString(), source);
        compare(calls("poster"), [[81]]);
        compare(calls("posterStore"), [[81]]);
        compare(restoredPlayer.attachmentId, -1);
        compare(calls("stream"), []);
        restoredVideo.destroy();
        restoredPlayer.destroy();
    }

    function test_videoDragSeeksOnlyAfterRelease() {
        messages.streamSource = sound("seek.wav");
        messages.fillMessages([message(1, {attachments: [attachment(81, "video")]})]);
        const view = chat();
        const video = child(rowAt(view, 0), "videoAttachment");
        const player = child(view, "chatPlayer");
        mouseClick(child(video, "videoLoadButton"));
        tryCompare(player, "seekable", true);
        player.pause();
        tryCompare(player, "playing", false);
        const seek = child(video, "playbackSeek");
        const before = player.position;
        const center = seek.height / 2;
        mousePress(seek, seek.width * 0.1, center);
        mouseMove(seek, seek.width * 0.45, center);
        mouseMove(seek, seek.width * 0.6, center);
        verify(seek.position > 0.45);
        compare(player.position, before, "dragging previews the target without seeking");
        mouseRelease(seek, seek.width * 0.6, center);
        tryVerify(() => player.position >= 10000);

        const dragged = player.position;
        seek.forceActiveFocus(Qt.TabFocusReason);
        tryCompare(seek, "activeFocus", true);
        keyClick(Qt.Key_Right);
        tryCompare(player, "position", dragged + 1000);
        mouseClick(seek, seek.width * 0.25, center);
        tryVerify(() => player.position < dragged);
        view.destroy();
    }

    function test_aVideoStreamsOnClickAndControlsFollowHover() {
        const film = sound("film.wav");
        messages.streamSource = film;
        const rows = history(40, 40);
        const shown = fields => {
            rows[0].attachments = [attachment(81, "video", Object.assign({
                        name: "<b>soak</b>.mp4",
                        sizeText: "23.4 MB"
                    }, fields ?? {}))];
            messages.fillMessages(rows);
        };
        shown();
        const view = chat();
        const list = child(view, "messageList");
        const player = child(view, "chatPlayer");
        const video = child(rowAt(view, 0), "videoAttachment");
        const start = child(video, "videoLoadButton");
        // A fixed 16:9 frame over its bar, and nothing asked of the server.
        compare([video.width, video.height], [400, 225]);
        compare(calls("fetch").length, 0);
        compare(child(video, "videoName").text, "<b>soak</b>.mp4");
        compare(child(video, "videoName").textFormat, Text.PlainText);
        compare(child(video, "videoSize").text, "23.4 MB");
        compare(child(video, "videoPlaceholder").visible, true);
        compare(findChild(video, "videoOutput"), null);
        verify(start.Accessible.name !== "");

        mouseClick(start);
        compare(calls("stream"), [[81]]);
        compare(calls("fetch").length, 0);
        compare(player.attachmentId, 81);
        tryCompare(player, "playing", true);
        compare(player.source.toString(), film);
        const output = child(video, "videoOutput");
        compare(player.videoOutput, output);
        compare(child(video, "videoPlaceholder").visible, false);
        const controls = child(video, "videoControls");
        verify(child(controls, "videoPlayButton").Accessible.name !== "");
        verify(child(controls, "playbackMute").Accessible.name !== "");
        verify(child(controls, "videoFullscreenButton").Accessible.name !== "");
        compare(child(controls, "playbackSeek").to, player.duration);
        compare([video.width, video.height], [400, 225]);

        const panel = child(video, "videoControlPanel");
        mouseMove(view, 1, 1);
        tryCompare(panel, "opacity", 0);
        mouseMove(video, video.width / 2, 20);
        tryCompare(panel, "opacity", 1);
        child(controls, "videoPlayButton").forceActiveFocus(Qt.TabFocusReason);
        mouseMove(view, 1, 1);
        tryCompare(panel, "opacity", 1);
        view.forceActiveFocus(Qt.OtherFocusReason);
        tryCompare(panel, "opacity", 0);
        mouseMove(video, video.width / 2, 20);

        mouseClick(child(controls, "videoPlayButton"));
        tryCompare(player, "playing", false);
        mouseMove(view, 1, 1);
        tryCompare(panel, "opacity", 0);
        mouseMove(video, video.width / 2, 20);
        player.position = 5000;
        tryVerify(() => child(controls, "playbackSeek").value >= 5000);
        verify(child(controls, "playbackTime").text.indexOf("0:05 / 0:20") === 0, child(controls, "playbackTime").text);
        mouseClick(child(controls, "playbackMute"));
        compare(player.muted, true);
        mouseClick(child(controls, "playbackMute"));
        compare(player.muted, false);
        mouseClick(child(controls, "videoPlayButton"));
        tryCompare(player, "playing", true);

        // Full screen is a second surface in a window of its own.
        mouseClick(child(controls, "videoFullscreenButton"));
        const wide = child(video, "videoFullscreenWindow");
        tryCompare(wide, "fullscreenVisible", true);
        compare(player.videoOutput, child(wide.contentItem, "videoFullscreenOutput"));
        compare(player.playing, true);
        video.leaveFullscreen();
        tryCompare(wide, "fullscreenVisible", false);
        compare(player.videoOutput, output);
        activate();

        mouseDoubleClickSequence(child(video, "videoSurface"));
        tryCompare(wide, "fullscreenVisible", true);
        tryCompare(player, "playing", true);
        const wideSurface = child(wide.contentItem, "videoFullscreenSurface");
        tryVerify(() => wideSurface.width > 0 && wideSurface.height > 0);
        mouseDoubleClickSequence(wideSurface);
        tryCompare(wide, "fullscreenVisible", false);
        tryCompare(player, "playing", true);
        activate();

        // Its picture lives in the row: out of sight it pauses.
        list.contentY -= list.height;
        tryCompare(player, "playing", false);
        compare(player.attachmentId, 81);
        view.destroy();
    }

    function test_videoAutomaticPlaybackIsMutedAndFollowsTheSettingAndWindow() {
        messages.streamSource = sound("automatic.wav");
        messages.fillMessages([message(1, {attachments: [attachment(81, "video")]})]);
        const view = chat({windowActive: false});
        const player = child(view, "chatPlayer");
        const video = child(rowAt(view, 0), "videoAttachment");
        compare(calls("stream"), []);
        messages.autoPlayMedia = true;
        compare(calls("stream"), []);
        view.windowActive = true;
        tryCompare(player, "playing", true);
        compare(calls("stream"), [[81]]);
        compare(player.automatic, true);
        compare(player.muted, true);
        compare(player.loops, MediaPlayer.Infinite);

        view.windowActive = false;
        tryCompare(player, "attachmentId", -1);
        compare(player.playing, false);
        view.windowActive = true;
        tryCompare(player, "playing", true);
        compare(calls("stream"), [[81], [81]]);
        messages.autoPlayMedia = false;
        tryCompare(player, "attachmentId", -1);
        compare(player.playing, false);

        // Explicit playback retains its sound controls and survives a settings change.
        mouseClick(child(video, "videoLoadButton"));
        tryCompare(player, "playing", true);
        compare(player.automatic, false);
        compare(player.muted, false);
        compare(player.loops, 1);
        messages.autoPlayMedia = true;
        messages.autoPlayMedia = false;
        compare(player.attachmentId, 81);
        compare(player.playing, true);
        view.mobile = true;
        view.panel = ChatView.Panel.Pins;
        tryCompare(player, "playing", false);
        compare(player.attachmentId, 81);
    }

    function test_reversingHistoryReclaimsTheSameVideo_data() {
        return [{tag: "thumb", wheel: false}, {tag: "wheel", wheel: true}];
    }

    function test_reversingHistoryReclaimsTheSameVideo(data) {
        messages.autoPlayMedia = true;
        messages.streamSource = sound("reversal.wav");
        const rows = history(120, 120);
        const gif = messages.writeFile("reversal.gif", gifHex).toString();
        for (let i = 0; i < rows.length; i += 10) {
            rows[i].attachments = [attachment(1000 + i, "video")];
            rows[i + 3].day = "Oct 17";
            rows[i + 4].attachments = [attachment(1004 + i, "gif", {width: 756, height: 654, source: gif})];
            rows[i + 5].attachments = [attachment(1005 + i, "image", {width: 756, height: 472})];
        }
        messages.fillMessages(rows);
        const view = chat({mobile: false, height: 720});
        const list = child(view, "messageList");
        const player = child(view, "chatPlayer");
        const bar = child(view, "messageScrollBar");
        tryVerify(() => !bar.sizeDirty && player.playing && player.attachmentId === 1000);
        const callsBefore = calls("stream").length;
        const thumb = bar.contentItem;
        const x = bar.width / 2;
        const start = thumb.mapToItem(bar, 0, thumb.height / 2).y;
        // The thumb seeks directly. Wheel events reverse an unfinished flick.
        if (data.wheel)
            list.maximumFlickVelocity = 10000;
        else
            mousePress(bar, x, start);
        for (let lap = 0; lap < 3; ++lap) {
            if (data.wheel) {
                mouseWheel(list, list.width / 2, list.height / 2, 0, 2400);
            } else {
                for (let step = 1; step <= 5; ++step)
                    mouseMove(bar, x, start - step * 12);
            }
            tryVerify(() => !list.atYEnd && player.automaticPaused && !player.playing);
            compare(player.attachmentId, 1000);
            if (data.wheel) {
                verify(list.moving);
                mouseWheel(list, list.width / 2, list.height / 2, 0, -3600);
            } else {
                for (let step = 4; step >= 0; --step)
                    mouseMove(bar, x, start - step * 12);
            }
            tryVerify(() => list.atYEnd);
            compare(calls("stream").length, callsBefore);
        }
        if (!data.wheel)
            mouseRelease(bar, x, start);
        tryVerify(() => player.playing && !player.scrolling);
        compare(player.attachmentId, 1000);
        compare(calls("stream").length, callsBefore);
        view.destroy();
    }

    function test_mobileReversalKeepsOneMutedStreamUntilScrollSettles() {
        messages.autoPlayMedia = true;
        messages.streamSource = sound("automatic.wav");
        const player = make("AttachmentPlayer", {mobile: true});
        const video = make("VideoAttachment", {
            player: player, mobile: true, attachment: attachment(81, "video")
        }, testCase.Window.contentItem);
        tryCompare(player, "playing", true);
        const output = child(video, "videoOutput");
        compare(player.audioOutput, null);
        compare(findChild(video, "videoFullscreenWindow"), null);
        for (let i = 0; i < 5; ++i) {
            video.inView = false;
            player.scrolling = true;
            tryCompare(player, "playing", false);
            compare(player.attachmentId, 81);
            player.scrolling = false;
            video.inView = true;
            tryCompare(player, "playing", true);
            compare(player.muted, true);
            compare(player.videoOutput, output);
        }
        compare(calls("stream"), [[81]]);
        player.scrolling = true;
        video.inView = false;
        const next = make("VideoAttachment", {
            player: player, mobile: true, attachment: attachment(82, "video")
        }, testCase.Window.contentItem);
        player.scrolling = false;
        tryCompare(player, "attachmentId", 82);
        compare(calls("stream"), [[81], [82]]);
        compare(player.audioOutput, null);
        player.muted = false;
        verify(player.audioOutput !== null);
        compare(player.automatic, false);
        player.scrolling = true;
        next.inView = false;
        player.open(91, sound("manual.wav"));
        player.scrolling = false;
        tryCompare(player, "playing", true);
        compare(player.attachmentId, 91);
        verify(player.audioOutput !== null);
        compare(player.muted, false);
        video.destroy();
        next.destroy();
        player.destroy();
    }

    function test_mobileReversalKeepsOnlyTheSameAnimationPaused() {
        messages.autoPlayMedia = true;
        const clip = sound("animation.wav");
        const card = make("AnimationAttachment", {
            mobile: true, attachment: attachment(71, "animation", {source: clip})
        }, testCase.Window.contentItem);
        const player = child(card, "animationPlayer");
        tryCompare(player, "playing", true);
        card.retainPaused = true;
        card.active = false;
        tryCompare(player, "playing", false);
        card.active = true;
        card.retainPaused = false;
        compare(child(card, "animationPlayer"), player);
        tryCompare(player, "playing", true);
        card.retainPaused = true;
        card.active = false;
        card.attachment = attachment(72, "animation", {source: clip});
        tryCompare(card, "mediaItem", null);
        card.retainPaused = false;
        compare(card.mediaItem, null);
        card.destroy();
    }

    function test_automaticVideosYieldToVisibleVideosAndNeverTakeManualPlayback() {
        messages.autoPlayMedia = true;
        messages.streamSource = sound("automatic.wav");
        const player = make("AttachmentPlayer");
        const first = make("VideoAttachment", {
            player: player,
            attachment: attachment(81, "video")
        }, testCase.Window.contentItem);
        const second = make("VideoAttachment", {
            player: player,
            attachment: attachment(82, "video")
        }, testCase.Window.contentItem);
        tryCompare(player, "playing", true);
        compare(player.attachmentId, 81);
        compare(calls("stream"), [[81]]);
        first.inView = false;
        tryCompare(player, "attachmentId", 82);
        tryCompare(player, "playing", true);
        compare(player.muted, true);
        compare(calls("stream"), [[81], [82]]);
        second.inView = false;
        tryCompare(player, "attachmentId", -1);

        const music = sound("manual.wav");
        player.open(91, music);
        tryCompare(player, "playing", true);
        first.inView = true;
        second.inView = true;
        messages.autoPlayMedia = false;
        messages.autoPlayMedia = true;
        compare(player.attachmentId, 91);
        compare(player.automatic, false);
        compare(player.muted, false);
        compare(player.source.toString(), music);
        compare(calls("stream"), [[81], [82]]);
        first.destroy();
        second.destroy();
        player.destroy();
    }

    function test_unmutingAnAutomaticVideoMakesItManual() {
        messages.autoPlayMedia = true;
        messages.streamSource = sound("automatic.wav");
        messages.fillMessages([message(1, {attachments: [attachment(81, "video")]})]);
        const view = chat();
        const player = child(view, "chatPlayer");
        const video = child(rowAt(view, 0), "videoAttachment");
        tryCompare(player, "playing", true);
        compare(player.muted, true);
        const controls = child(video, "videoControls");
        mouseMove(video, video.width / 2, 20);
        mouseClick(child(controls, "playbackMute"));
        compare(player.muted, false);
        compare(player.automatic, false);
        messages.autoPlayMedia = false;
        compare(player.attachmentId, 81);
        compare(player.playing, true);
    }

    function test_fullscreenKeepsAnAutomaticVideoAfterTheChatLosesFocus() {
        messages.autoPlayMedia = true;
        messages.streamSource = sound("automatic.wav");
        messages.fillMessages([message(1, {attachments: [attachment(81, "video")]})]);
        const view = chat();
        const player = child(view, "chatPlayer");
        const video = child(rowAt(view, 0), "videoAttachment");
        tryCompare(player, "playing", true);
        const controls = child(video, "videoControls");
        mouseMove(video, video.width / 2, 20);
        mouseClick(child(controls, "videoFullscreenButton"));
        const wide = child(video, "videoFullscreenWindow");
        tryCompare(wide, "fullscreenVisible", true);
        compare(player.automatic, false);
        view.windowActive = false;
        video.inView = false;
        messages.autoPlayMedia = false;
        compare(player.attachmentId, 81);
        compare(player.playing, true);
        compare(wide.fullscreenVisible, true);
        video.leaveFullscreen();
        tryCompare(wide, "fullscreenVisible", false);
        activate();
    }

    function test_audioCoverRetriesOnlyWhenTheCardReturns() {
        const card = make("AudioAttachment", {
            player: make("AttachmentPlayer"),
            inView: false,
            attachment: attachment(91, "audio", {width: 300, height: 300})
        }, testCase.Window.contentItem);
        compare(calls("fetch"), []);
        card.inView = true;
        card.attachment = Object.assign({}, card.attachment, {title: "Updated"});
        compare(calls("fetch"), [[91, true]]);
        card.inView = false;
        card.inView = true;
        compare(calls("fetch"), [[91, true], [91, true]]);
        card.destroy();
    }

    function test_anAudioCardShowsItsTagsAndFetchesOnlyItsCover() {
        channel();
        const player = make("AttachmentPlayer");
        const cover = uiTestHarness.makeImage(120, 120, "orange").toString();
        const tagged = make("AudioAttachment", {
            player: player,
            attachment: attachment(91, "audio", {
                name: "tram.mp3",
                sizeText: "8.4 MB",
                title: "<b>Midnight tram</b>",
                artist: "<i>North wind</i>",
                width: 300,
                height: 300
            })
        }, testCase.Window.contentItem);
        compare(child(tagged, "audioTitle").text, "<b>Midnight tram</b>");
        compare(child(tagged, "audioTitle").textFormat, Text.PlainText);
        compare(child(tagged, "audioDetail").text, "<i>North wind</i> - 8.4 MB");
        compare(child(tagged, "audioDetail").textFormat, Text.PlainText);
        // The server has a cover: it is the one thing asked for.
        compare(calls("fetch"), [[91, true]]);
        compare(child(tagged, "audioCoverPlaceholder").visible, true);
        compare([tagged.width, tagged.height], [400, 76]);
        tagged.attachment = attachment(91, "audio", {
            name: "tram.mp3",
            sizeText: "8.4 MB",
            title: "<b>Midnight tram</b>",
            artist: "<i>North wind</i>",
            width: 300,
            height: 300,
            preview: cover
        });
        const picture = child(tagged, "audioCover");
        tryCompare(picture, "status", Image.Ready);
        compare(picture.autoTransform, true);
        compare([picture.width, picture.height], [56, 56]);
        compare(child(tagged, "audioCoverPlaceholder").visible, false);
        compare([tagged.width, tagged.height], [400, 76]);
        compare(calls("fetch").length, 1);
        verify(child(tagged, "audioPlayButton").Accessible.name !== "");
        verify(child(tagged, "audioSaveButton").Accessible.name !== "");
        tagged.destroy();

        // No tags: the file's name. No cover: a placeholder and no request at all.
        messages.clearCalls();
        const bare = make("AudioAttachment", {
            player: player,
            attachment: attachment(92, "audio", {
                name: "voice-memo.wav",
                sizeText: "14.9 MB",
                preview: cover
            })
        }, testCase.Window.contentItem);
        compare(child(bare, "audioTitle").text, "voice-memo.wav");
        compare(child(bare, "audioDetail").text, "14.9 MB");
        compare(child(bare, "audioCover").source.toString(), "");
        compare(child(bare, "audioCoverPlaceholder").visible, true);
        compare(calls("fetch").length, 0);

        const saving = child(bare, "audioSaveDialog");
        mouseClick(child(bare, "audioSaveButton"));
        tryCompare(saving, "visible", true);
        saving.save("file:///tmp/memo.wav");
        saving.reject();
        tryCompare(saving, "visible", false);
        activate();
        compare(calls("saveAs"), [[92, "file:///tmp/memo.wav"]]);
        bare.destroy();
        player.destroy();
    }

    function test_audioIsFetchedOnPlayAndPlaysThroughTheChatsPlayer() {
        const song = sound("song.wav");
        const shown = fields => messages.fillMessages([message(1, {
                    attachments: [attachment(91, "audio", fields)]
                })]);
        shown();
        const view = chat();
        const player = child(view, "chatPlayer");
        const card = child(rowAt(view, 0), "audioAttachment");
        const play = child(card, "audioPlayButton");
        compare(calls("fetch").length, 0);
        compare(card.height, 76);
        compare(findChild(card, "audioControls"), null);

        mouseClick(play);
        compare(calls("fetch"), [[91, false]]);
        compare(player.attachmentId, 91);
        compare(player.source.toString(), "");
        // The card opens its second row for the download and keeps that size.
        compare(card.height, 114);

        shown({
            progress: 0.41
        });
        tryCompare(card, "downloading", true);
        fuzzyCompare(child(card, "audioProgressFill").width / child(card, "audioProgress").width, 0.41, 0.01);
        compare(child(rowAt(view, 0), "audioAttachment"), card);
        mouseClick(play);
        compare(calls("cancel"), [[91, false]]);
        compare(player.attachmentId, -1);
        shown();
        tryCompare(card, "height", 76);

        mouseClick(play);
        compare(calls("fetch").length, 2);
        shown({
            progress: 0.9
        });
        shown({
            source: song
        });
        tryCompare(player, "playing", true);
        compare(player.source.toString(), song);
        compare(player.videoOutput, null);
        compare(calls("fetch").length, 2);
        compare(card.height, 114);
        const controls = child(card, "audioControls");
        compare(child(card, "audioProgress").visible, false);
        compare(child(controls, "playbackSeek").to, player.duration);
        compare(child(controls, "playbackDuration").text, "0:20");
        verify(child(controls, "playbackSeek").Accessible.name !== "");
        verify(child(controls, "playbackVolume").Accessible.name !== "");

        mouseClick(play);
        tryCompare(player, "playing", false);
        player.position = 12000;
        tryVerify(() => child(controls, "playbackSeek").value >= 12000);
        compare(child(controls, "playbackTime").text, "0:12");
        mouseClick(child(controls, "playbackMute"));
        compare(player.muted, true);
        mouseClick(play);
        tryCompare(player, "playing", true);

        // Leaving the place ends the playback.
        messages.channelId = 8;
        tryCompare(player, "playing", false);
        compare(player.attachmentId, -1);
        compare(player.source.toString(), "");
        view.destroy();
    }

    function test_startingAnotherAttachmentTakesThePlayer() {
        const first = sound("first.wav");
        const second = sound("second.wav");
        const film = sound("film.wav");
        messages.streamSource = film;
        messages.fillMessages([message(1, {
                    attachments: [attachment(91, "audio", {
                            source: first
                        }), attachment(92, "audio", {
                            source: second
                        }), attachment(93, "video", {
                            source: film
                        })]
                })]);
        const view = chat({
            height: 700
        });
        const player = child(view, "chatPlayer");
        const row = rowAt(view, 0);
        const cards = [];
        const collect = item => {
            if (item.objectName === "audioAttachment")
                cards.push(item);
            for (const kid of item.children)
                collect(kid);
        };
        collect(row);
        compare(cards.length, 2);
        const video = child(row, "videoAttachment");
        // A file already on disk plays at once, with nothing fetched.
        mouseClick(child(cards[0], "audioPlayButton"));
        tryCompare(player, "playing", true);
        compare(player.attachmentId, 91);
        compare(player.source.toString(), first);
        compare(cards[0].height, 114);
        compare(cards[1].height, 76);

        mouseClick(child(cards[1], "audioPlayButton"));
        tryCompare(player, "attachmentId", 92);
        tryCompare(player, "playing", true);
        compare(player.source.toString(), second);
        compare(cards[0].height, 76);
        compare(findChild(cards[0], "audioControls"), null);
        verify(findChild(cards[1], "audioControls") !== null);

        mouseClick(child(video, "videoLoadButton"));
        tryCompare(player, "attachmentId", 93);
        tryCompare(player, "playing", true);
        compare(player.source.toString(), film);
        compare(player.videoOutput, child(video, "videoOutput"));
        compare(cards[1].height, 76);

        mouseClick(child(cards[0], "audioPlayButton"));
        tryCompare(player, "attachmentId", 91);
        tryCompare(player, "playing", true);
        compare(player.videoOutput, null);
        compare(findChild(video, "videoOutput"), null);
        compare(child(video, "videoPlaceholder").visible, true);
        compare(calls("fetch").length, 0);
        view.destroy();
    }

    function test_musicKeepsPlayingWhileItsRowIsDestroyedAndBuiltAgain() {
        const song = sound("song.wav");
        const rows = history(80, 80);
        rows[0].attachments = [attachment(91, "audio", {
                source: song
            })];
        messages.fillMessages(rows);
        const view = chat();
        const list = child(view, "messageList");
        const player = child(view, "chatPlayer");
        mouseClick(child(rowAt(view, 0), "audioPlayButton"));
        tryCompare(player, "playing", true);

        list.positionViewAtEnd();
        tryVerify(() => list.itemAtIndex(0) === null);
        wait(50);
        compare(player.playing, true);
        compare(player.attachmentId, 91);
        compare(player.source.toString(), song);

        list.positionViewAtBeginning();
        const card = child(rowAt(view, 0), "audioAttachment");
        // The new card finds the player already its own.
        compare(card.height, 114);
        verify(findChild(card, "audioControls") !== null);
        compare(player.playing, true);
        const position = player.position;
        tryVerify(() => player.position > position);
        mouseClick(child(card, "audioPlayButton"));
        tryCompare(player, "playing", false);
        compare(calls("fetch").length, 0);
        view.destroy();
    }

    function test_aFileIsSavedWhereTheUserChoosesAndNeverOpened() {
        channel();
        const card = make("FileAttachment", {
            attachment: attachment(61, "file", {
                name: "<b>driscord</b>-2026-10-13.log",
                sizeText: "184 KB"
            })
        }, testCase.Window.contentItem);
        const save = child(card, "fileSaveButton");
        const cancel = child(card, "fileCancelButton");
        const dialog = child(card, "fileSaveDialog");
        compare(child(card, "fileName").text, "<b>driscord</b>-2026-10-13.log");
        compare(child(card, "fileName").textFormat, Text.PlainText);
        compare(child(card, "fileName").elide, Text.ElideMiddle);
        compare(child(card, "fileSize").text, "184 KB");
        compare(save.visible, true);
        compare(cancel.visible, false);
        compare(child(card, "fileProgress").visible, false);
        verify(save.Accessible.name !== "");
        compare([card.width, card.height], [400, 64]);
        compare(dialog.fileMode, FileDialog.SaveFile);
        compare(calls("fetch").length, 0);

        mouseClick(save);
        tryCompare(dialog, "visible", true);
        compare(dialog.attachmentId, 61);
        dialog.save("file:///tmp/driscord.log");
        dialog.reject();
        tryCompare(dialog, "visible", false);
        activate();
        compare(calls("saveAs"), [[61, "file:///tmp/driscord.log"]]);

        card.attachment = attachment(61, "file", {
            name: "driscord.log",
            sizeText: "17.8 of 43.2 MB",
            progress: 0.41
        });
        compare(save.visible, false);
        compare(cancel.visible, true);
        verify(cancel.Accessible.name !== "");
        compare(child(card, "fileProgress").visible, true);
        tryVerify(() => child(card, "fileProgress").width > 0);
        fuzzyCompare(child(card, "fileProgressFill").width / child(card, "fileProgress").width, 0.41, 0.01);
        compare(child(card, "fileSize").text, "17.8 of 43.2 MB");
        compare([card.width, card.height], [400, 64]);
        mouseClick(cancel);
        compare(calls("cancel"), [[61, false]]);
        compare(calls("openLink").length, 0);
        card.destroy();
    }

    function test_theSaveDialogSuggestsTheNameAsAFileNeverAsAPath() {
        const dialog = make("SaveAsDialog", {}, testCase.Window.contentItem);
        compare(dialog.currentFolder.toString(), "file:///tmp/downloads");
        dialog.openFor(7, "../..\\etc/cron.d/x y");
        compare(dialog.attachmentId, 7);
        compare(dialog.selectedFile.toString(), "file:///tmp/downloads/.._.._etc_cron.d_x y");
        dialog.reject();
        compare(calls("saveAs").length, 0);
        dialog.destroy();
    }

    function test_theListAsksForOlderMessagesOncePerApproach() {
        messages.hasMore = true;
        messages.fillMessages(history(80, 80));
        const view = chat();
        const list = child(view, "messageList");
        tryVerify(() => list.itemAtIndex(0) !== null);
        wait(50);
        compare(calls("loadOlder").length, 0);
        compare(list.verticalLayoutDirection, ListView.BottomToTop);
        compare(list.boundsBehavior, Flickable.DragAndOvershootBounds);

        list.positionViewAtEnd();
        tryVerify(() => calls("loadOlder").length === 1);
        list.contentY += 10;
        list.contentY -= 10;
        wait(50);
        compare(calls("loadOlder").length, 1);

        // Away and back is a new approach.
        list.positionViewAtBeginning();
        wait(50);
        compare(calls("loadOlder").length, 1);
        list.positionViewAtEnd();
        tryVerify(() => calls("loadOlder").length === 2);

        // Not while a page is loading; the answer may bring the next request.
        list.positionViewAtBeginning();
        wait(50);
        messages.history = App.Messages.History.Loading;
        list.positionViewAtEnd();
        wait(50);
        compare(calls("loadOlder").length, 2);
        messages.history = App.Messages.History.Idle;
        tryVerify(() => calls("loadOlder").length === 3);

        // A page that arrives leaves the view where it was, now far from the top.
        messages.fillMessages(history(160, 80));
        wait(50);
        compare(calls("loadOlder").length, 3);
        list.positionViewAtEnd();
        tryVerify(() => calls("loadOlder").length === 4);

        messages.hasMore = false;
        list.positionViewAtBeginning();
        wait(50);
        list.positionViewAtEnd();
        wait(50);
        compare(calls("loadOlder").length, 4);
        view.destroy();
    }

    function test_messageScrollThumbStaysStableAcrossVariableHeightRows() {
        const longText = "A long message that wraps into multiple lines. ".repeat(16);
        const rows = history(80, 80);
        for (let index = 40; index < rows.length; ++index) {
            rows[index].text = longText;
            rows[index].html = longText;
        }
        messages.fillMessages(rows);

        const view = chat();
        const list = child(view, "messageList");
        const bar = child(view, "messageScrollBar");
        tryVerify(() => !bar.sizeDirty && bar.estimatedHeight > list.height);
        const thumbHeight = bar.contentItem.height;
        verify(thumbHeight > 0);

        for (const index of [0, 20, 39, 40, 60, 79]) {
            list.positionViewAtIndex(index, ListView.Center);
            settle();
            verify(Math.abs(bar.contentItem.height - thumbHeight) <= 1,
                   "scrolling to message index " + index + " keeps the thumb height stable");
        }

        for (const fraction of [0.2, 0.5, 0.8]) {
            const thumb = bar.contentItem;
            const y = thumb.mapToItem(bar, 0, thumb.height / 2).y;
            const targetY = bar.topPadding + (bar.availableHeight - thumb.height) * fraction + thumb.height / 2;
            mousePress(bar, bar.width / 2, y);
            mouseMove(bar, bar.width / 2, targetY);
            settle();
            const heldTop = thumb.y;
            mouseRelease(bar, bar.width / 2, targetY);
            settle();
            fuzzyCompare(thumb.y, heldTop, 1, "wrapped messages keep the dragged thumb position on release");
        }

        for (const end of [false, true]) {
            const thumb = bar.contentItem;
            const y = thumb.mapToItem(bar, 0, thumb.height / 2).y;
            mouseDrag(bar, bar.width / 2, y, 0, end ? bar.height : -bar.height);
            settle();
            compare(end ? list.atYEnd : list.atYBeginning, true, "dragging reaches the physical history edge");
            fuzzyCompare(bar.position, end ? 1 - bar.size : 0, 0.0001);
        }

        const moreRows = history(100, 100).map(row => row.id <= 40
            ? message(row.id, {text: longText, html: longText})
            : row);
        messages.fillMessages(moreRows);
        tryCompare(list, "count", 100);
        verify(waitForRendering(list));
        settle();
        tryVerify(() => !bar.sizeDirty, 5000, "scrollbar estimates settle after replacing the history");
        fuzzyCompare(bar.contentItem.height, bar.availableHeight * Math.max(bar.size, bar.minimumSize), 1,
                     "the thumb respects its estimated and minimum size after replacing history with 100 rows");

        const beforeResize = bar.contentItem.height;
        view.height += 80;
        tryVerify(() => !bar.sizeDirty && bar.contentItem.height > beforeResize + 1);

        messages.fillMessages([message(1)]);
        tryCompare(list, "count", 1);
        tryCompare(bar, "size", 1);
        const editedText = longText.repeat(8);
        messages.fillMessages([message(1, {text: editedText, html: editedText})]);
        tryVerify(() => bar.size < 1, 2000, "editing a message updates the estimate without changing the row count");
        view.destroy();
    }

    function test_scrollThumbTracksUniformHistoryCountAboveItsMinimum() {
        messages.fillMessages(history(8, 8));
        const view = chat({height: 420});
        const list = child(view, "messageList");
        const bar = child(view, "messageScrollBar");
        tryVerify(() => !bar.sizeDirty && bar.estimatedHeight > list.height);
        const eightRows = bar.estimatedHeight;
        const eightThumb = bar.contentItem.height;
        verify(eightThumb > bar.availableHeight * bar.minimumSize + 1,
               "eight short rows begin above the minimum thumb size");

        messages.fillMessages(history(16, 16));
        tryCompare(list, "count", 16);
        tryVerify(() => !bar.sizeDirty && bar.estimatedHeight > eightRows);
        verify(bar.contentItem.height < eightThumb - 1,
               "doubling a uniform history makes the thumb shorter");
        verify(bar.contentItem.height > bar.availableHeight * bar.minimumSize + 1,
               "the doubled short history still stays above the minimum thumb size");
        view.destroy();
    }

    function test_emptyThreadMarksItsDisplayedRootReadOnlyWhileActive() {
        channel();
        messages.inThread = true;
        messages.threadRoot = {id: 100, displayName: "Alice", text: "Original post"};
        messages.fillMessages([]);
        const view = chat({windowActive: false});
        const preview = child(view, "threadRootPreview");
        tryVerify(() => preview.visible && preview.height > 0);
        compare(calls("seen").length, 0);
        view.windowActive = true;
        tryCompare(messages, "history", App.Messages.History.Idle);
        tryVerify(() => calls("seen").length === 1);
        compare(calls("seen"), [[100]]);
        view.reportSeen();
        compare(calls("seen").length, 1);
        view.visible = false;
        view.reportSeen();
        compare(calls("seen").length, 1);
        view.destroy();
    }

    function test_theListReportsTheNewestMessageSeenAtTheBottomOfAnActiveWindow() {
        messages.fillMessages(history(60, 60));
        const view = chat();
        const list = child(view, "messageList");
        tryVerify(() => calls("seen").length === 1);
        compare(calls("seen"), [[60]]);
        list.contentY -= 1;
        list.positionViewAtBeginning();
        wait(50);
        compare(calls("seen").length, 1);

        messages.fillMessages(history(61, 61));
        tryVerify(() => calls("seen").length === 2);
        compare(calls("seen")[1], [61]);
        compare(list.atYEnd, true);

        // Read further up: a new message is not seen until the view returns.
        list.contentY -= 300;
        tryCompare(list, "atYEnd", false);
        messages.fillMessages(history(62, 62));
        wait(50);
        compare(calls("seen").length, 2);
        list.positionViewAtBeginning();
        tryVerify(() => calls("seen").length === 3);
        compare(calls("seen")[2], [62]);

        view.windowActive = false;
        messages.fillMessages(history(63, 63));
        wait(50);
        compare(calls("seen").length, 3);
        view.windowActive = true;
        tryVerify(() => calls("seen").length === 4);
        compare(calls("seen")[3], [63]);

        view.visible = false;
        messages.fillMessages(history(64, 64));
        wait(50);
        compare(calls("seen").length, 4);
        view.visible = true;
        tryVerify(() => calls("seen").length === 5);
        compare(calls("seen")[4], [64]);
        view.destroy();
    }

    function test_threadRepliesAreSeenOnlyAtTheVisibleBottomOfAnActiveWindow() {
        channel();
        messages.threadRoot = {id: 1, displayName: "Bob", text: "Topic"};
        messages.inThread = true;
        messages.fillMessages(history(59, 60));
        const view = chat({windowActive: false});
        const list = child(view, "messageList");
        rowAt(view, 0);
        settle();
        compare(calls("seen").length, 0);
        view.windowActive = true;
        tryVerify(() => calls("seen").length === 1);
        compare(calls("seen"), [[60]]);
        list.contentY -= 300;
        tryCompare(list, "atYEnd", false);
        messages.fillMessages(history(60, 61));
        settle();
        compare(calls("seen").length, 1);
        messages.inContext = true;
        list.positionViewAtBeginning();
        settle();
        compare(calls("seen").length, 1);
        messages.inContext = false;
        view.reportSeen();
        tryVerify(() => calls("seen").length === 2);
        compare(calls("seen")[1], [61]);
        view.destroy();
    }

    function test_theListStaysAtTheBottomOrKeepsWhatIsRead() {
        messages.fillMessages(history(60, 60));
        const view = chat();
        const list = child(view, "messageList");
        const composer = child(view, "composer");
        tryVerify(() => list.itemAtIndex(0) !== null);
        compare(list.atYEnd, true);

        messages.fillMessages(history(61, 61));
        tryVerify(() => list.itemAtIndex(0) !== null && list.itemAtIndex(0).id === 61);
        compare(list.atYEnd, true);
        const newest = list.itemAtIndex(0);
        fuzzyCompare(newest.y + newest.height, list.contentY + list.height - list.bottomMargin, 1);

        // A taller composer pushes the messages up; the newest stays in sight.
        const low = composer.height;
        composer.text = "a\nb\nc\nd";
        tryVerify(() => composer.height > low + 40);
        wait(50);
        tryCompare(list, "atYEnd", true);
        composer.text = "";
        tryCompare(composer, "height", low);
        settle();
        compare(list.atYEnd, true);

        list.contentY -= 700;
        tryVerify(() => list.itemAt(100, list.contentY + 60) !== null);
        const read = list.itemAt(100, list.contentY + 60);
        const readId = read.id;
        const offset = read.y - list.contentY;
        const steady = () => {
            const now = list.itemAt(100, list.contentY + 60);
            return now !== null && now.id === readId && Math.abs(now.y - list.contentY - offset) < 1;
        };

        messages.fillMessages(history(62, 62));
        tryCompare(list, "count", 62);
        wait(50);
        verify(steady(), "a new message moved what was being read");
        messages.fillMessages(history(122, 62));
        tryCompare(list, "count", 122);
        wait(50);
        verify(steady(), "an older page moved what was being read");
        compare(list.atYEnd, false);
        view.destroy();
    }

    function test_theHistoryShowsItsLoadingFailureAndBeginning() {
        direct();
        messages.history = App.Messages.History.Loading;
        const view = chat();
        const state = child(view, "historyState");
        const spinner = child(view, "historyLoading");
        compare(state.visible, true);
        compare(spinner.running, true);
        compare(child(view, "historyStateText").text, "Loading messages…");
        compare(child(view, "historyRetryButton").visible, false);

        messages.history = App.Messages.History.Failed;
        compare(spinner.running, false);
        compare(child(view, "historyStateText").text, "Messages did not load.");
        settle();
        mouseClick(child(view, "historyRetryButton"));
        compare(calls("loadOlder").length, 1);

        // Nothing more to load: the place says how it began.
        messages.history = App.Messages.History.Idle;
        compare(state.visible, false);
        const intro = child(view, "historyIntro");
        compare(intro.visible, true);
        compare(child(view, "historyIntroText").text, "This is the beginning of your direct message history with kira.");
        compare(child(view, "historyIntroText").textFormat, Text.PlainText);

        messages.hasMore = true;
        messages.fillMessages(history(3, 3));
        tryVerify(() => calls("loadOlder").length === 2);
        compare(intro.visible, false);
        messages.history = App.Messages.History.Loading;
        compare(child(view, "olderLoading").running, true);
        compare(state.visible, false);
        messages.history = App.Messages.History.Failed;
        compare(child(view, "olderLoading").running, false);
        const retry = child(view, "olderRetryButton");
        tryVerify(() => retry.visible);
        mouseClick(retry);
        compare(calls("loadOlder").length, 3);
        view.destroy();
    }

    function test_theHeaderNamesThePlaceAndOffersItsActions() {
        channel();
        messages.title = "<b>general</b>";
        const view = chat();
        const title = child(view, "chatTitle");
        const block = child(view, "chatBlockButton");
        compare(title.text, "<b>general</b>");
        compare(title.textFormat, Text.PlainText);
        compare(child(view, "chatSubtitle").visible, false);
        compare(child(view, "chatPeerAvatar").visible, false);
        compare(block.visible, false);

        direct();
        compare(title.text, "kira");
        compare(child(view, "chatSubtitle").visible, true);
        compare(child(view, "chatSubtitle").text, "@kira_k");
        compare(child(view, "chatSubtitle").textFormat, Text.PlainText);
        compare(child(view, "chatPeerAvatar").visible, true);
        compare(child(view, "chatPeerAvatar").status, "online");
        compare(block.visible, true);
        compare(block.Accessible.name, "Block user");
        mouseClick(block);
        compare(calls("block"), [[5]]);
        messages.composer = App.Messages.Composer.Blocked;
        compare(block.Accessible.name, "Unblock user");
        mouseClick(block);
        compare(calls("unblock"), [[5]]);

        settle();
        const mute = child(view, "chatMuteButton");
        compare(mute.visible, true);
        compare(mute.Accessible.name, "Mute conversation");
        mouseClick(mute);
        compare(calls("mute"), [[5, true]]);
        messages.peerMuted = true;
        compare(mute.Accessible.name, "Unmute conversation");
        mouseClick(mute);
        compare(calls("mute"), [[5, true], [5, false]]);
        view.destroy();
    }

    function test_aChangeOfPlaceEndsWhatBelongedToTheOldOne() {
        messages.fillMessages([message(1)]);
        const view = chat();
        rowAt(view, 0);
        mouseClick(child(view, "composerEmojiButton"));
        const panel = child(view, "emojiPicker");
        tryCompare(panel, "opened", true);
        // A new title or status of the same place changes nothing.
        messages.title = "renamed";
        compare(panel.visible, true);
        messages.channelId = 9;
        tryCompare(panel, "visible", false);
        view.destroy();
    }

    function test_directConversationsShowUnreadAndSelectionAndAskToOpen() {
        messages.fillConversations([{
                    id: 5,
                    displayName: "<b>kira</b>",
                    username: "kira_k",
                    status: "online",
                    groupId: -1,
                    selected: true
                }, {
                    id: 6,
                    displayName: "sova",
                    status: "online",
                    groupId: -1,
                    unread: true
                }, {
                    id: 7,
                    displayName: "teapot",
                    groupId: -1,
                    status: "offline"
                }]);
        const panel = make("DirectList", {
            width: 240,
            height: 400
        }, testCase.Window.contentItem);
        const list = child(panel, "directRows");
        compare(list.count, 3);
        compare(list.boundsBehavior, Flickable.DragAndOvershootBounds);
        tryVerify(() => list.itemAtIndex(2) !== null);
        const selected = list.itemAtIndex(0);
        const unread = list.itemAtIndex(1);
        const offline = list.itemAtIndex(2);
        compare(child(panel, "directHeading").text, "CONVERSATIONS");

        compare(child(selected, "directRowName").text, "<b>kira</b>");
        compare(child(selected, "directRowName").textFormat, Text.PlainText);
        verify(Qt.colorEqual(child(selected, "directRowBackground").color, Theme.bgSelected));
        verify(Qt.colorEqual(child(selected, "directRowAvatar").statusBackground, Theme.bgSelected));
        compare(child(selected, "directRowAvatar").status, "online");
        compare(child(selected, "directRowUnread").visible, false);
        compare(child(selected, "directRowName").font.weight, Font.Medium);

        compare(child(unread, "directRowUnread").visible, true);
        compare(child(unread, "directRowName").font.weight, Font.Bold);
        verify(Qt.colorEqual(child(unread, "directRowName").color, Theme.textStrong));
        verify(Qt.colorEqual(child(unread, "directRowBackground").color, "transparent"));
        compare(unread.Accessible.name, "sova, online, unread");

        verify(Qt.colorEqual(child(offline, "directRowName").color, Theme.textMuted));
        compare(offline.Accessible.name, "teapot, offline");
        compare(offline.height, selected.height);

        spy.target = panel;
        spy.signalName = "conversationRequested";
        spy.clear();
        mouseClick(unread);
        tryCompare(spy, "count", 1);
        compare(spy.signalArguments[0][0], 6);

        // The keyboard reaches the search, the new-message button and each row.
        const search = child(panel, "directSearchButton");
        search.forceActiveFocus(Qt.TabFocusReason);
        tryCompare(search, "activeFocus", true);
        keyClick(Qt.Key_Tab);
        compare(child(panel, "directNewButton").activeFocus, true);
        verify(child(panel, "directNewButton").Accessible.name !== "");
        keyClick(Qt.Key_Tab);
        compare(selected.activeFocus, true);
        keyClick(Qt.Key_Tab);
        compare(unread.activeFocus, true);
        keyClick(Qt.Key_Tab);
        compare(offline.activeFocus, true);
        keyClick(Qt.Key_Return);
        compare(spy.count, 2);
        compare(spy.signalArguments[1][0], 7);

        spy.signalName = "searchRequested";
        spy.clear();
        mouseClick(search);
        mouseClick(child(panel, "directNewButton"));
        compare(spy.count, 2);

        messages.fillConversations([]);
        tryCompare(list, "count", 0);
        tryCompare(child(panel, "directEmpty"), "visible", true);
        panel.destroy();
    }

    function test_groupContextActionsKeepTheirConversationAndCancelCleanly() {
        messages.fillConversations([
            { id: -9, groupId: 9, displayName: "Friends", status: "", selected: false },
            { id: -10, groupId: 10, displayName: "Weekend", status: "", selected: false }
        ]);
        const panel = make("DirectList", { width: 240, height: 400 }, testCase.Window.contentItem);
        const list = child(panel, "directRows");
        tryVerify(() => list.itemAtIndex(1) !== null);
        const menu = child(panel, "groupConversationMenu");
        const settings = child(menu, "groupContextSettingsAction");
        const clear = child(menu, "groupContextClearHistoryAction");

        spy.target = panel;
        spy.signalName = "groupSettingsRequested";
        spy.clear();
        mouseClick(list.itemAtIndex(0), 30, 20, Qt.RightButton);
        tryCompare(menu, "opened", true);
        compare(menu.conversationId, 9);
        menu.close();
        tryCompare(menu, "visible", false);
        compare(spy.count, 0, "closing the menu without choosing an action is inert");

        mouseClick(list.itemAtIndex(0), 30, 20, Qt.RightButton);
        tryCompare(menu, "opened", true);
        messages.fillConversations([
            { id: -10, groupId: 10, displayName: "Weekend", status: "", selected: true },
            { id: -9, groupId: 9, displayName: "Friends", status: "", selected: false }
        ]);
        list.forceLayout();
        settle();
        tryVerify(() => list.itemAtIndex(0) !== null && list.itemAtIndex(0).groupId === 10
                    && list.itemAtIndex(1) !== null && list.itemAtIndex(1).groupId === 9);
        mouseClick(settings);
        tryCompare(menu, "visible", false);
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], 9, "the action uses the group captured when its menu opened");

        spy.signalName = "groupClearHistoryRequested";
        spy.clear();
        mouseClick(list.itemAtIndex(1), 30, 20, Qt.RightButton);
        tryCompare(menu, "opened", true);
        compare(menu.conversationId, 9);
        mouseClick(clear);
        tryCompare(menu, "visible", false);
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], 9);
        panel.destroy();
    }

    function test_groupContextHoverClearsOutsideAndKeyboardKeepsFocus() {
        messages.fillConversations([
            { id: -9, groupId: 9, displayName: "Friends", status: "", selected: false }
        ]);
        const panel = make("DirectList", { width: 240, height: 400 }, testCase.Window.contentItem);
        const list = child(panel, "directRows");
        tryVerify(() => list.itemAtIndex(0) !== null);
        const menu = child(panel, "groupConversationMenu");
        const settings = child(menu, "groupContextSettingsAction");
        const clear = child(menu, "groupContextClearHistoryAction");
        mouseClick(list.itemAtIndex(0), 30, 20, Qt.RightButton);
        tryCompare(menu, "opened", true);
        verify(settings.y < clear.y, "Settings appears before Clear history");
        mouseMove(settings, settings.width / 2, settings.height / 2);
        tryCompare(settings, "highlighted", true);
        verify(Qt.colorEqual(settings.background.color, Theme.brand));

        mouseMove(panel, panel.width - 1, panel.height - 1);
        tryCompare(settings, "hovered", false);
        compare(clear.hovered, false);
        tryVerify(() => Qt.colorEqual(settings.background.color, "transparent"));
        compare(menu.visible, true);

        keyClick(Qt.Key_Down);
        tryCompare(clear, "highlighted", true);
        tryVerify(() => Qt.colorEqual(clear.background.color, Theme.danger));
        keyClick(Qt.Key_Up);
        tryCompare(settings, "highlighted", true);
        verify(Qt.colorEqual(settings.background.color, Theme.brand));
        spy.target = panel;
        spy.signalName = "groupSettingsRequested";
        spy.clear();
        keyClick(Qt.Key_Return);
        tryCompare(menu, "visible", false);
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], 9);
        panel.destroy();
    }

    function chipsOf(row) {
        return child(row, "messageReactions").children.filter(item => item.objectName === "reactionChip");
    }

    function verifySystemProfile(row, userId) {
        const body = child(row, "messageBody");
        const probe = child(row, "messageSystemNameProbe");
        const wanted = "user:" + userId;
        let first = -1;
        let last = -1;
        for (let at = 0; at < probe.width; ++at) {
            if (probe.linkAt(at, probe.height / 2) === wanted) {
                if (first < 0)
                    first = at;
                last = at;
            }
        }
        verify(first >= 0, "system row does not expose link " + wanted);
        // Avoid the antialiased edge of the first glyph at x=0.
        const before = spy.count;
        mouseClick(body, Math.min(last, first + 4), body.height / 2);
        compare(spy.count, before + 1);
        const [id, anchor] = spy.signalArguments[before];
        compare(id, userId);
        fuzzyCompare(anchor.mapToItem(body, 0, 0).x, first, 1);
        fuzzyCompare(anchor.mapToItem(body, anchor.width, 0).x, last + 1, 1);
    }

    function test_aSystemMessageIsOneLineWithItsIconAndTime() {
        messages.canPin = true;
        messages.fillMessages([message(4, {
                    kind: "kick",
                    authorId: 6,
                    html: '<a href="user:6"><b>sova</b></a> was kicked from the server.',
                    displayName: "sova",
                    canDelete: true
                }), message(3, {
                    kind: "join",
                    html: 'Say hi to <a href="user:2"><b>&lt;i&gt;kira</b></a>!',
                    displayName: "<i>kira"
                }), message(2, {
                    kind: "leave",
                    html: "<b>max</b> left the server."
                }), message(1)]);
        const view = chat();
        const kick = rowAt(view, 0);
        const join = rowAt(view, 1);
        const leave = rowAt(view, 2);

        compare(findChild(join, "messageAvatar"), null);
        compare(child(join, "messageHeader").visible, false);
        compare(child(join, "messageSystemIcon").visible, true);
        compare(child(join, "messageSystemIcon").source, "qrc:/icons/user-plus.svg");
        compare(child(leave, "messageSystemIcon").source, "qrc:/icons/user-minus.svg");
        compare(child(kick, "messageSystemIcon").source, "qrc:/icons/user-x.svg");
        compare(findChild(rowAt(view, 3), "messageSystemIcon"), null);
        const line = child(join, "messageBody");
        compare(line.textFormat, TextEdit.RichText);
        verify(line.text.indexOf("Say hi to <b>&lt;i&gt;kira</b>!") === 0, "shown without its underlined link: " + line.text);
        compare(child(child(join, "messageFooter"), "messageTime").text, "Today at 14:02");
        verify(line.text.indexOf("Today at 14:02") === -1, "the system message keeps its timestamp in the footer");
        verify(join.height < rowAt(view, 3).height);

        // The name opens the member's profile; the rest of the line does nothing.
        spy.target = view;
        spy.signalName = "memberProfileRequested";
        spy.clear();
        const kicked = child(kick, "messageBody");
        verifySystemProfile(kick, 6);
        mouseClick(kicked, kicked.contentWidth - 4, kicked.height / 2);
        compare(spy.count, 1);
        verifySystemProfile(join, 2);
        compare(calls("openInternal").length, 0);

        // Nobody edits it; deleting is the model's to allow.
        compare(child(join, "messageReactions").visible, false);
        let menu = openMessageMenu(view, join);
        compare(child(menu, "menuReply").visible, true);
        compare(child(menu, "menuQuickReactions").visible, true);
        mouseClick(child(menu, "menuMoreReactions"));
        const picker = child(view, "emojiPicker");
        tryCompare(picker, "opened", true);
        compare(picker.messageId, join.id);
        picker.close();
        tryCompare(picker, "visible", false);
        menu = openMessageMenu(view, kick);
        compare(child(menu, "menuReply").visible, true);
        compare(child(menu, "menuPinMessage").visible, true);
        compare(child(menu, "menuMoreReactions").visible, true);
        menu.close();
        menu = openMessageMenu(view, kick);
        compare(child(menu, "menuDeleteMessage").visible, true);
        view.destroy();
    }

    function test_callAndGroupSystemRowsShowOutcomeAndRouteBothParticipantLinks() {
        messages.canPin = true;
        messages.fillMessages([
            message(4, {
                kind: "call",
                missedCall: false,
                reactions: [{emoji: "👍", graphic: "", count: 1, mine: false, who: "Kira"}],
                html: '<a href="user:2"><b>kira</b></a> started a call - 2:14'
            }),
            message(3, {
                kind: "call",
                missedCall: true,
                html: '<a href="user:6"><b>sova</b></a> missed a call - 0:12'
            }),
            message(2, {
                kind: "group_join",
                reactions: [{emoji: "👍", graphic: "", count: 1, mine: false, who: "Kira"}],
                html: '<a href="user:6"><b>sova</b></a> added <a href="user:8"><b>max</b></a> to the group.'
            }),
            message(1, {
                kind: "group_leave",
                html: '<a href="user:8"><b>max</b></a> left the group.'
            })
        ]);
        const view = chat();
        const completed = rowAt(view, 0);
        const missed = rowAt(view, 1);
        const joined = rowAt(view, 2);
        const left = rowAt(view, 3);

        compare(child(completed, "messageSystemIcon").source, "qrc:/icons/phone.svg");
        verify(Qt.colorEqual(child(completed, "messageSystemIcon").color, Theme.green));
        compare(child(missed, "messageSystemIcon").source, "qrc:/icons/phone-off.svg");
        verify(Qt.colorEqual(child(missed, "messageSystemIcon").color, Theme.textMuted));
        compare(child(missed, "messageMissedCallMark").visible, true);
        verify(Qt.colorEqual(child(missed, "messageMissedCallMark").color, Theme.yellow));
        verify(Qt.colorEqual(child(missed, "messageBlock").color,
                             Qt.rgba(Theme.yellow.r, Theme.yellow.g, Theme.yellow.b, 0.08)));
        compare(child(joined, "messageSystemIcon").source, "qrc:/icons/arrow-right.svg");
        verify(Qt.colorEqual(child(joined, "messageSystemIcon").color, Theme.green));
        compare(child(left, "messageSystemIcon").source, "qrc:/icons/arrow-left.svg");
        verify(Qt.colorEqual(child(left, "messageSystemIcon").color, Theme.textMuted));

        for (const row of [completed, missed]) {
            compare(child(row, "messageReactions").visible, false);
            const rowMenu = openMessageMenu(view, row);
            compare(child(rowMenu, "menuQuickReactions").visible, false);
            compare(child(rowMenu, "menuMoreReactions").visible, false);
            compare(child(rowMenu, "menuReply").visible, false);
            rowMenu.close();
        }
        let menu = openMessageMenu(view, joined);
        compare(child(menu, "menuReply").visible, true);
        mouseClick(child(menu, "menuMoreReactions"));
        const picker = child(view, "emojiPicker");
        tryCompare(picker, "opened", true);
        compare(picker.messageId, joined.id);
        picker.close();
        tryCompare(picker, "visible", false);
        compare(child(joined, "messageReactions").visible, true);
        compare(chipsOf(joined).length, 1);
        compare(child(left, "messageReactions").visible, false);
        menu = openMessageMenu(view, completed);
        compare(child(menu, "menuReply").visible, false);
        compare(child(menu, "menuPinMessage").visible, false);
        compare(child(menu, "menuMoreReactions").visible, false);
        compare(child(menu, "menuCopyText").visible, true);
        mouseClick(child(menu, "menuCopyText"));
        compare(calls("copyText"), [[4]]);
        compare(calls("reply").length, 0);
        compare(calls("react").length, 0);
        compare(calls("pin").length, 0);

        menu = openMessageMenu(view, joined);
        compare(child(menu, "menuReply").visible, true);
        compare(child(menu, "menuPinMessage").visible, true);
        compare(child(menu, "menuMoreReactions").visible, true);
        menu.close();
        tryCompare(menu, "visible", false);

        spy.target = view;
        spy.signalName = "memberProfileRequested";
        spy.clear();
        verifySystemProfile(joined, 6);
        verifySystemProfile(joined, 8);
        view.destroy();
    }

    function test_reactionPeopleFromMenuAndChip_data() {
        return [{tag: "rightClick", touch: false}, {tag: "hold", touch: true}];
    }

    function test_reactionPeopleFromMenuAndChip(data) {
        const directory = session.directory;
        const original = directory.memberProfiles;
        directory.memberProfiles = {
            "7": {displayName: "<b>Max</b>"},
            "8": {displayName: "Anna"},
            "9": {displayName: "Alex"}
        };
        messages.fillMessages([message(1, {reactions: [
            {emoji: "👍", graphic: "qrc:/emoji/svg/1f44d.svg", count: 4, mine: true, userIds: [7, 8, 9, 10]},
            {emoji: "🎉", graphic: "qrc:/emoji/svg/1f389.svg", count: 1, mine: false, userIds: [7]}
        ]})]);
        const view = chat({mobile: data.touch, width: data.touch ? 360 : 740});
        try {
            const row = rowAt(view, 0);
            const menu = openMessageMenu(view, row);
            const summary = child(menu, "menuReactionPeople");
            verify(summary.visible);
            compare(menu.participants.count, 5);
            mouseClick(summary);
            const list = child(menu, "reactionPeopleList");
            tryCompare(list, "count", 4);
            verify(child(menu, "reactionPeopleBack").visible);
            verify(list.y > 0);
            tryVerify(() => list.itemAtIndex(0) !== null);
            const name = child(list.itemAtIndex(0), "reactionPersonName");
            compare(name.text, "<b>Max</b>");
            compare(name.textFormat, Text.PlainText);
            compare(list.itemAtIndex(0).modelData.emoji.length, 2);
            tryVerify(() => list.itemAtIndex(3) !== null);
            compare(list.itemAtIndex(3).modelData.userId, 10);
            directory.memberProfiles = Object.assign({}, directory.memberProfiles, {"10": {displayName: "Ira"}});
            tryCompare(child(list.itemAtIndex(3), "reactionPersonName"), "text", "Ira");
            mouseClick(child(menu, "reactionPeopleBack"));
            tryCompare(summary, "visible", true);
            menu.close();
            tryCompare(menu, "visible", false);

            const chip = chipsOf(row)[1];
            const x = Math.floor(chip.width / 2);
            const y = Math.floor(chip.height / 2);
            if (data.touch) {
                const touch = touchEvent(chip);
                touch.press(0, chip, x, y).commit();
                wait(Qt.styleHints.mousePressAndHoldInterval + 200);
                touch.release(0, chip, x, y).commit();
            } else {
                mouseClick(chip, x, y, Qt.RightButton);
            }
            tryCompare(menu, "opened", true);
            tryCompare(list, "count", 1);
            compare(summary.visible, false);
            compare(menu.reactionFilter, "🎉");
            tryVerify(() => list.itemAtIndex(0) !== null);
            compare(list.itemAtIndex(0).modelData.userId, 7);
            compare(list.itemAtIndex(0).modelData.emoji.length, 1);
            compare(list.itemAtIndex(0).modelData.emoji[0].text, "🎉");
            compare(calls("react"), []);
            if (data.touch)
                compare(findChild(chip, "reactionChipTip"), null);
            compare(child(menu, "reactionPeopleBack").visible, false);
            compare(list.y, 0);
            tryCompare(list, "height", list.itemAtIndex(0).height);
            if (data.touch) {
                const outside = touchEvent(view);
                outside.press(0, view, 2, 2).commit();
                outside.release(0, view, 2, 2).commit();
            } else {
                keyClick(Qt.Key_Escape);
            }
            tryCompare(menu, "visible", false);
            if (data.touch) {
                const tap = touchEvent(chip);
                tap.press(0, chip, x, y).commit();
                tap.release(0, chip, x, y).commit();
            } else {
                mouseClick(chip);
            }
            tryVerify(() => calls("react").length === 1);
            compare(calls("react"), [[1, "🎉", true]]);
            compare(menu.visible, false);
            messages.fillMessages([message(2)]);
            openMessageMenu(view, rowAt(view, 0));
            compare(menu.reactionFilter, "");
            compare(summary.visible, false);
            compare(list.visible, false);
            menu.close();
            tryCompare(menu, "visible", false);
        } finally {
            view.destroy();
            directory.memberProfiles = original;
        }
    }

    function test_reactionPersonClickOpensProfile_data() {
        return [
            {tag: "fullMouse", touch: false, filtered: false},
            {tag: "filteredMouse", touch: false, filtered: true},
            {tag: "fullTouch", touch: true, filtered: false},
            {tag: "filteredTouch", touch: true, filtered: true}
        ];
    }

    function test_reactionPersonClickOpensProfile(data) {
        messages.fillMessages([message(1, {reactions: [
            {emoji: "👍", graphic: "qrc:/emoji/svg/1f44d.svg", count: 2, mine: false, userIds: [7, 8]}
        ]})]);
        const view = chat({mobile: data.touch, width: data.touch ? 360 : 740});
        const row = rowAt(view, 0);
        let menu = null;
        if (data.filtered) {
            const chip = chipsOf(row)[0];
            const x = Math.floor(chip.width / 2);
            const y = Math.floor(chip.height / 2);
            if (data.touch) {
                const hold = touchEvent(chip);
                hold.press(0, chip, x, y).commit();
                wait(Qt.styleHints.mousePressAndHoldInterval + 200);
                hold.release(0, chip, x, y).commit();
            } else {
                mouseClick(chip, x, y, Qt.RightButton);
            }
            menu = child(view, "messageMenu");
            tryCompare(menu, "opened", true);
        } else {
            menu = openMessageMenu(view, row);
            mouseClick(child(menu, "menuReactionPeople"));
        }
        const list = child(menu, "reactionPeopleList");

        tryCompare(list, "count", 2);
        tryVerify(() => list.itemAtIndex(1) !== null);
        const clicked = list.itemAtIndex(1);
        verify(clicked.visible);
        compare(menu.width, Theme.dp(Platform.isMobile ? 264 : 272));
        compare(clicked.width, list.width);
        compare(clicked.height, Platform.isMobile ? Theme.touchTarget : Theme.controlHeight);
        spy.target = view;
        spy.signalName = "memberProfileRequested";
        spy.clear();
        if (data.touch) {
            const tap = touchEvent(clicked);
            tap.press(0, clicked, Math.floor(clicked.width / 2), Math.floor(clicked.height / 2)).commit();
            tap.release(0, clicked, Math.floor(clicked.width / 2), Math.floor(clicked.height / 2)).commit();
        } else {
            mouseClick(clicked);
        }
        tryCompare(menu, "visible", false);
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], 8);
        compare(spy.signalArguments[0][1], row);
        verify(row.visible, "The profile anchor remains visible after the menu closes");
        compare(calls("react"), []);
        view.destroy();
    }

    function test_reactionChipsToggleOursAndTellWhoReacted() {
        messages.fillMessages([message(1, {
                    reactions: [
                        {
                            emoji: "👍",
                            graphic: "qrc:/emoji/svg/1f44d.svg",
                            count: 2,
                            mine: true,
                            who: "Me and <b>kira</b>"
                        },
                        {
                            emoji: "🎉",
                            graphic: "qrc:/emoji/svg/1f389.svg",
                            count: 1,
                            mine: false,
                            who: "sova"
                        },
                        {
                            emoji: "🫩",
                            graphic: "",
                            count: 1,
                            mine: false,
                            who: "max"
                        }
                    ]
                })]);
        const view = chat();
        const row = rowAt(view, 0);
        const chips = chipsOf(row);
        compare(chips.length, 3);
        compare(child(chips[0], "reactionChipCount").text, "2");
        compare(String(child(chips[0], "reactionChipImage").source), "qrc:/emoji/svg/1f44d.svg");
        tryCompare(child(chips[0], "reactionChipImage"), "status", Image.Ready);
        verify(Qt.colorEqual(child(chips[0], "reactionChipFrame").border.color, Theme.brand));
        verify(Qt.colorEqual(child(chips[0], "reactionChipFrame").color, Theme.brandSoft));
        verify(!Qt.colorEqual(child(chips[1], "reactionChipFrame").color, Theme.brandSoft));
        compare(child(chips[2], "reactionChipImage").visible, false, "no graphic: the emoji itself");

        mouseClick(chips[0]);
        mouseClick(chips[1]);
        compare(calls("react"), [[1, "👍", false], [1, "🎉", true]]);

        mouseMove(chips[0], 5, 5);
        const tip = child(chips[0], "reactionChipTip");
        tryCompare(tip, "visible", !view.mobile);
        compare(tip.contentItem.textFormat, Text.PlainText);
        compare(tip.contentItem.text, "Me and <b>kira</b> reacted with 👍");

        // The context menu opens the picker for this message.
        const menu = openMessageMenu(view, row);
        mouseClick(child(menu, "menuMoreReactions"));
        const picker = child(view, "emojiPicker");
        tryCompare(picker, "opened", true);
        compare(picker.messageId, 1);
        picker.close();
        tryCompare(picker, "visible", false);

        // A message without reactions has no row of chips.
        messages.fillMessages([message(1)]);
        tryCompare(child(rowAt(view, 0), "messageReactions"), "visible", false);
        view.destroy();
    }

    function test_emojiPicturesSitInTheirLineAndAloneAreLarge() {
        const picture = size => "<img src=\"qrc:/emoji/svg/1f600.svg\" width=\"" + size + "\" height=\"" + size + "\" align=\"middle\">";
        messages.fillMessages([message(2, {
                    html: picture(44)
                }), message(1, {
                    html: "hello " + picture(20) + " world"
                })]);
        const view = chat();
        const inline = child(rowAt(view, 1), "messageBody");
        const large = child(rowAt(view, 0), "messageBody");
        tryVerify(() => large.height >= 44);
        verify(inline.height >= 20 && inline.height < 30, "one line: " + inline.height);
        verify(inline.contentWidth > 60);
        const oneLineHeight = inline.height;
        const availableWidth = inline.width;
        inline.width = Theme.fontLg * 2;
        tryVerify(() => inline.height > oneLineHeight, 5000, "inline emoji and text wrap together");
        inline.width = availableWidth;
        tryCompare(inline, "height", oneLineHeight);
        view.destroy();
    }

    function test_thePickerFindsEmojiByNameAndBuildsOnlyWhatIsInSight() {
        messages.fillMessages([message(5)]);
        const view = chat();
        const row = rowAt(view, 0);
        let menu = openMessageMenu(view, row);
        mouseClick(child(menu, "menuMoreReactions"));
        const picker = child(view, "emojiPicker");
        tryCompare(picker, "opened", true);
        const grid = child(picker, "emojiGrid");
        const search = child(picker, "emojiSearch");
        tryCompare(search, "activeFocus", true);
        compare(grid.count, 1914);
        tryVerify(() => grid.itemAtIndex(0) !== null);
        compare(picker.columns, 9);
        compare(grid.width >= picker.columns * picker.cell, true,
                "the overflowing scrollbar gutter must not remove the ninth emoji column");
        compare(grid.indexAt(8 * picker.cell + picker.cell / 2, picker.cell / 2), 8,
                "the center of the last cell in the first row remains inside the grid");
        const built = grid.contentItem.children.filter(item => item.objectName === "emojiChoice").length;
        verify(built > 0 && built < 400, "cells built: " + built);
        compare(grid.itemAtIndex(1900), null);

        // A group's tab jumps to it.
        const tabs = child(picker, "emojiGroups").children.filter(item => item.objectName === "emojiGroupTab");
        compare(tabs.length, 9);
        mouseClick(tabs[8]);
        tryVerify(() => grid.itemAtIndex(1914 - 270) !== null);

        search.text = "THUMBS";
        tryCompare(grid, "count", 2);
        compare(child(picker, "emojiGroups").visible, false);
        tryVerify(() => grid.itemAtIndex(0) !== null);
        mouseClick(grid.itemAtIndex(0));
        tryCompare(picker, "visible", false);
        compare(calls("react"), [[5, "👍", true]]);

        // The choice leads next time, under Recent.
        menu = openMessageMenu(view, row);
        mouseClick(child(menu, "menuMoreReactions"));
        tryCompare(picker, "opened", true);
        compare(search.text, "");
        tryCompare(grid, "count", 1915);
        compare(messages.emoji.groups[0].name, "Recent");
        compare(grid.model.emojiAt(0), "👍");
        compare(grid.model.firstEmoji(), "👍");
        search.text = "nothing like this";
        tryCompare(grid, "count", 0);
        compare(child(picker, "emojiNothingFound").visible, true);
        keyClick(Qt.Key_Escape);
        tryCompare(picker, "visible", false);
        tryCompare(grid, "model", null);
        compare(calls("react").length, 1);
        view.destroy();
    }

    function test_reopeningEmojiPickerResetsBeforeOpeningAndKeepsEarlyInput() {
        const view = chat();
        const button = child(view, "composerEmojiButton");

        mouseClick(button);
        const picker = child(view, "emojiPicker");
        const search = child(picker, "emojiSearch");
        const grid = child(picker, "emojiGrid");
        tryCompare(picker, "opened", true);
        search.text = "THUMBS";
        tryCompare(grid, "count", 2);
        keyClick(Qt.Key_Escape);
        tryCompare(picker, "visible", false);

        mouseClick(button);
        compare(search.text, "", "reopening clears the previous search before the enter transition finishes");
        compare(picker.query, "");
        verify(!picker.opened, "the test types during the enter transition");
        search.text = "THUMBS";
        tryCompare(picker, "opened", true);
        compare(search.text, "THUMBS", "onOpened must preserve input entered during the transition");
        compare(picker.query, "THUMBS");
        tryCompare(grid, "count", 2);
        view.destroy();
    }

    function test_menuReactionOpensTheExistingPickerAfterClosingAndKeepsMessageId() {
        messages.fillMessages([message(5)]);
        const view = chat();
        const row = rowAt(view, 0);
        const menu = openMessageMenu(view, row);
        const react = child(menu, "menuMoreReactions");
        mouseClick(react);
        tryCompare(menu, "visible", false);
        const picker = child(view, "emojiPicker");
        tryCompare(picker, "opened", true);
        compare(picker.messageId, 5);
        compare(picker.gifs, false);
        const search = child(picker, "emojiSearch");
        compare(search.activeFocus, !Platform.isMobile);
        search.text = "THUMBS";
        const grid = child(picker, "emojiGrid");
        tryCompare(grid, "count", 2);
        tryVerify(() => grid.itemAtIndex(0) !== null);
        mouseClick(grid.itemAtIndex(0));
        tryCompare(picker, "visible", false);
        compare(calls("react"), [[5, "👍", true]]);
        view.destroy();
    }

    function test_theComposerPutsAPickedEmojiAtTheCursor() {
        const view = chat();
        const input = child(view, "composerInput");
        input.text = "hi there";
        child(input, "chatInputArea").cursorPosition = 2;
        mouseClick(child(view, "composerEmojiButton"));
        const picker = child(view, "emojiPicker");
        tryCompare(picker, "opened", true);
        verify(picker.y + picker.height <= child(view, "composerEmojiButton").mapToItem(picker.parent, 0, 0).y, "above the button");
        const search = child(picker, "emojiSearch");
        tryCompare(search, "activeFocus", true);
        search.text = "grinning face";
        keyClick(Qt.Key_Return);
        tryCompare(picker, "visible", false);
        compare(input.text, "hi😀 there");
        tryCompare(input, "inputFocused", true);
        compare(calls("react").length, 0);
        view.destroy();
    }

    function test_jumpToLatestShowsWhileScrolledUpAndASendReturns() {
        messages.fillMessages(history(60, 60));
        const view = chat();
        const list = child(view, "messageList");
        const jump = child(view, "jumpToLatestButton");
        tryVerify(() => list.itemAtIndex(0) !== null);
        compare(list.atYEnd, true);
        compare(jump.visible, false);

        list.contentY -= 400;
        tryCompare(jump, "visible", true);
        mouseClick(jump);
        tryCompare(list, "atYEnd", true);
        compare(jump.visible, false);

        list.contentY -= 400;
        tryCompare(list, "atYEnd", false);
        messages.fillMessages(history(61, 61));
        messages.sent();
        tryCompare(list, "atYEnd", true);
        tryVerify(() => list.itemAtIndex(0) !== null && list.itemAtIndex(0).id === 61);
        view.destroy();
    }

    function touchMessage(item, x, y, hold) {
        const finger = touchEvent(item);
        finger.press(0, item, x, y).commit();
        if (hold)
            wait(Qt.styleHints.mousePressAndHoldInterval + 150);
        finger.release(0, item, x, y).commit();
        settle();
    }

    function test_mobileAuthorTapOpensOnlyTheProfile() {
        messages.fillMessages([message(1, {authorId: 9, displayName: "kira", clockTime: "14:02"})]);
        const view = chat({mobile: true, width: 360, height: 640});
        const row = rowAt(view, 0);
        spy.target = view;
        spy.signalName = "memberProfileRequested";
        for (const name of ["messageAuthor", "messageAvatar"]) {
            const target = child(row, name);
            verify(target.visible, name);
            spy.clear();
            touchMessage(target, Math.floor(target.width / 2), Math.floor(target.height / 2), false);
            compare(view.menuVisible, false, name);
            compare(view.menuRow, null, name);
            compare(spy.count, 1, name);
            compare(spy.signalArguments[0][0], 9);
            compare(spy.signalArguments[0][1], target);
        }
        spy.clear();
        touchMessage(child(row, "messageAuthor"), 6, 6, true);
        compare(spy.count, 0);
        compare(view.menuVisible, false);
        compare(row.selected, true);
        touchMessage(child(row, "messageBlock"), 3, 3, false);
        compare(view.selecting, false);
        compare(view.menuVisible, false);
        view.destroy();
    }

    function test_mobileTapOpensMenuAndWaitsForAnotherTap() {
        messages.fillMessages([message(1, {html: "hello world", text: "hello world", canDelete: true})]);
        const view = chat({mobile: true, width: 390, height: 720});
        const row = rowAt(view, 0);
        const body = child(row, "messageBody");
        const word = body.positionToRectangle(8);
        touchMessage(body, Math.round(word.x), Math.round(word.y + word.height / 2), false);
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true);
        compare(view.selecting, false);
        compare(body.selectedText, "");
        compare(calls("reply"), []);
        compare(calls("remove"), []);
        compare(calls("react"), []);
        if (Platform.isMobile) {
            verify(menu.width <= Theme.dp(248));
            verify(menu.height <= menu.mobileBounds.height * 0.55 + 1);
            const reply = child(menu, "menuReply");
            mouseMove(reply, 9, 8);
            compare(reply.lit, false);
            const select = child(menu, "menuSelectText");
            const scroll = child(menu, "messageMenuScroll");
            scroll.contentY = Math.max(0, scroll.contentHeight - scroll.height);
            settle();
            touchMessage(select, 40, 16, false);
            tryCompare(menu, "visible", false);
            tryCompare(body, "selectedText", "world");
            verify(view.handleBack());
        } else {
            menu.close();
            tryCompare(menu, "visible", false);
        }
        touchMessage(child(row, "messageBlock"), 3, 3, false);
        tryCompare(menu, "opened", true);
        compare(menu.textPosition, -1);
        menu.close();
        view.destroy();
    }

    function test_mobileTapsKeepTheirOwnTargets() {
        const preview = uiTestHarness.makeImage(64, 36, "green").toString();
        messages.fillMessages([
            message(2, {text: "", html: "", clockTime: "14:02",
                        attachments: [attachment(41, "image", {width: 320, height: 160, preview: preview})]}),
            message(1, {html: '<a href="https://example.com/">a link</a>'})
        ]);
        const view = chat({mobile: true, width: 360, height: 640});
        const link = child(rowAt(view, 1), "messageBody");
        touchMessage(link, 10, 8, false);
        const dialog = child(view, "linkConfirmDialog");
        tryCompare(dialog, "opened", true);
        compare(view.menuVisible, false);
        dialog.reject();
        tryCompare(dialog, "visible", false);
        const row = rowAt(view, 0);
        const image = child(row, "imageAttachment");
        touchMessage(image, 30, 30, false);
        const lightbox = child(view, "lightbox");
        tryCompare(lightbox, "opened", true);
        compare(view.menuVisible, false);
        lightbox.close();
        tryCompare(lightbox, "visible", false);
        touchMessage(child(row, "messageTime"), 5, 6, false);
        const menu = child(view, "messageMenu");
        tryCompare(menu, "opened", true);
        compare(child(menu, "menuCopyMedia").visible, true);
        compare(child(menu, "menuSelectText").visible, false);
        compare(child(menu, "menuCopyText").visible, !Platform.isMobile);
        menu.close();
        tryCompare(menu, "visible", false);
        touchMessage(image, 30, 30, true);
        compare(menu.visible, false);
        compare(lightbox.visible, false);
        compare(view.selectedMessageIds, [2]);
        verify(view.handleBack());
        compare(view.selecting, false);
        view.destroy();
    }

    function test_mobileSelectionUsesTheGutterWithoutRewrappingHistory() {
        const rows = history(30, 30);
        for (const item of rows) {
            item.mine = true;
            item.clockTime = "18:51";
            item.html = "QA local Saved Messages sample 294/300.<br>Synthetic layout and scrolling fixture.";
        }
        messages.fillMessages(rows);
        const view = chat({mobile: true, width: 428, height: 860});
        const row = rowAt(view, 6);
        const block = child(row, "messageBlock");
        const body = child(row, "messageBody");
        const width = block.maxBubbleWidth;
        const y = body.mapToItem(view, 0, 0).y;
        touchMessage(body, 36, 8, true);
        compare(row.selected, true);
        compare(block.maxBubbleWidth, width);
        fuzzyCompare(body.mapToItem(view, 0, 0).y, y, 2);
        verify(view.handleBack());
        settle();
        fuzzyCompare(body.mapToItem(view, 0, 0).y, y, 2);
        view.destroy();
    }

    function test_mobileHoldSelectsMessagesThenOneWord() {
        const text = "Первое слово, затем последнее.";
        messages.fillMessages([message(2, {text: text, html: "Первое <b>слово</b>, затем последнее."}), message(1)]);
        const view = chat({mobile: true, width: 320, height: 640});
        const row = rowAt(view, 0);
        const other = rowAt(view, 1);
        const body = child(row, "messageBody");
        touchMessage(body, 10, 8, true);
        compare(view.selectedMessageIds, [2]);
        compare(view.menuVisible, false);
        compare(body.selectedText, "");
        const another = child(other, "messageBody");
        touchMessage(another, 10, 8, false);
        compare(view.selectedMessageIds, [1, 2]);
        touchMessage(another, 10, 8, false);
        compare(view.selectedMessageIds, [2]);
        for (const word of ["слово", "последнее"]) {
            const end = text.indexOf(word) + word.length;
            const edge = body.positionToRectangle(end);
            touchMessage(body, Math.floor(edge.x - 1), Math.round(edge.y + edge.height / 2), true);
            compare(view.menuVisible, false);
            compare(view.selectedMessageIds, [2]);
            tryCompare(body, "selectedText", word);
            compare(view.selectedFragment(), word);
            if (word === "слово") {
                verify(view.handleBack());
                compare(body.selectedText, "");
                compare(view.selectedMessageIds, [2]);
            }
        }
        mouseClick(child(view, "replySelectedMessage"));
        compare(calls("reply"), [[2, "последнее"]]);
        compare(view.selecting, false);
        compare(body.selectedText, "");
        view.destroy();
    }

    function test_mobileReactionsShareTheLastLineWithTheClock() {
        const reaction = {emoji: "👍", graphic: "qrc:/emoji/svg/1f44d.svg", count: 2, mine: true, who: "Kira"};
        messages.fillMessages([
            message(3, {html: "OK", clockTime: "14:05", mine: true, sendState: "read", reactions: [reaction]}),
            message(2, {html: "This message should wrap before the reactions and leave space for the clock.",
                        clockTime: "14:05", reactions: [reaction]}),
            message(1, {html: "Hi", clockTime: "14:05", reactions: Array(9).fill(reaction)})
        ]);
        const view = chat({mobile: true, width: 390, height: 720});
        for (const width of [390, 320]) {
            view.width = width;
            settle();
            for (let i = 0; i < 3; ++i) {
                const row = rowAt(view, i);
                const block = child(row, "messageBlock");
                const time = child(row, "messageTime");
                const chips = chipsOf(row);
                const last = chips[chips.length - 1];
                if (i === 0)
                    verify(block.width < width * 0.6, "Short text with a reaction stays compact");
                if (i === 2)
                    verify(last.y > chips[0].y);
                const end = last.mapToItem(block, last.width, last.height / 2);
                const clock = time.mapToItem(block, 0, time.height / 2);
                verify(clock.x >= end.x + Theme.space8 - 1);
                verify(Math.abs(end.y - clock.y) <= 1, "Clock centered beside the last reaction");
                verify(block.height - end.y - last.height / 2 <= Theme.space8);
            }
        }
        messages.fillMessages([message(3, {html: "OK", mine: true, clockTime: "14:05",
                                           reactions: Array(5).fill(reaction)})]);
        settle();
        const crowded = rowAt(view, 0);
        const lastChip = chipsOf(crowded)[4];
        const footer = child(crowded, "messageFooter");
        verify(footer.mapToItem(lastChip, 0, 0).y >= lastChip.height, "A full row pushes the clock below");
        messages.fillMessages([message(3, {html: "OK", mine: true, clockTime: "14:05"})]);
        settle();
        verify(child(rowAt(view, 0), "messageBlock").width < view.width * 0.6);
        view.destroy();
    }

    function test_desktopAttachmentSharesSpaceWithTheClock() {
        failOnWarning(/.*Binding loop detected.*/);
        messages.fillMessages([message(1, {html: "", text: "", mine: true, clockTime: "15:42",
            attachments: [attachment(41, "image", {width: 800, height: 240})]})]);
        const view = chat({mobile: false, width: 760});
        const row = rowAt(view, 0);
        const media = child(row, "messageAttachmentSlot0");
        const footer = child(row, "messageFooter");
        const wideHeight = row.height;
        const wideClock = footer.mapToItem(media, 0, 0);
        verify(wideClock.x >= media.width + Theme.space8 && wideClock.y < media.height);
        view.width = 480;
        settle();
        verify(footer.mapToItem(media, 0, 0).y >= media.height, "The clock clears a full-width image");
        view.width = 760;
        settle();
        fuzzyCompare(row.height, wideHeight, 1);
        view.destroy();
    }

    function test_desktopClockFollowsTheLastReactionBelowMedia() {
        const reaction = {emoji: "👍", graphic: "qrc:/emoji/svg/1f44d.svg", count: 1, mine: false, who: "Kira"};
        messages.fillMessages([message(1, {html: "", text: "", mine: true, sendState: "read", clockTime: "15:42",
            attachments: [attachment(41, "image", {width: 800, height: 240})], reactions: Array(9).fill(reaction)})]);
        const view = chat({mobile: false, width: 900});
        const row = rowAt(view, 0);
        const flow = child(row, "messageReactions");
        const footer = child(row, "messageFooter");
        const chips = chipsOf(row);
        const last = chips[chips.length - 1];
        function verifyInline() {
            const clock = footer.mapToItem(last, 0, footer.height / 2);
            verify(clock.x >= last.width + Theme.space8);
            fuzzyCompare(clock.y, last.height / 2, 1);
        }
        verifyInline();
        view.width -= Math.floor(flow.width - last.x - last.width);
        settle();
        compare(last.y, chips[0].y);
        verify(footer.mapToItem(last, 0, 0).y >= last.height);
        view.width -= 2 * (last.width + flow.spacing);
        settle();
        verify(last.y > chips[0].y);
        verifyInline();
        view.destroy();
    }

    function test_wrappedTextSharesItsLastLineWithTheClock_data() {
        return [{tag: "mobile", mobile: true}, {tag: "desktop", mobile: false}];
    }

    function test_wrappedTextSharesItsLastLineWithTheClock(data) {
        const first = "A longer first line uses the full bubble width before the final line.";
        messages.fillMessages([message(1, {html: first + "<br>Hi", mine: true,
                                           clockTime: "14:02", sendState: "read"})]);
        const view = chat({mobile: data.mobile, width: 390, height: 720});
        let row = rowAt(view, 0);
        let body = child(row, "messageBody");
        let footer = child(row, "messageFooter");
        verify(body.lastLine.y > 0);
        compare(row.compactFooter, true);
        compare(body.width, child(row, "messageContent").width);
        verify(footer.mapToItem(body, 0, 0).y < body.height,
               "the clock and delivery status share the final wrapped line");
        verify(footer.mapToItem(body, 0, 0).x >= body.lastLineRight + Theme.space8);

        // Fill the final line using its actual font and available width.
        messages.fillMessages([message(1, {html: first + "<br>W", mine: true, clockTime: "14:02"})]);
        settle();
        row = rowAt(view, 0);
        body = child(row, "messageBody");
        const glyphWidth = body.lastLine.x;
        verify(glyphWidth > 0);
        const fullLine = "W".repeat(Math.floor(body.width / glyphWidth));
        messages.fillMessages([message(1, {html: first + "<br>" + fullLine, mine: true, clockTime: "14:02"})]);
        settle();
        row = rowAt(view, 0);
        body = child(row, "messageBody");
        footer = child(row, "messageFooter");
        compare(row.compactFooter, false);
        verify(footer.mapToItem(body, 0, 0).y >= body.height,
               "a full final line keeps its clock below the text");
        view.destroy();
    }

    function test_mobileBubblesFitTextAndKeepOneAvatarPerGroup_data() {
        return [{tag: "narrow", width: 320, scale: 1.5}, {tag: "normal", width: 390, scale: 1},
                {tag: "small", width: 360, scale: 0.8}];
    }

    function test_mobileBubblesFitTextAndKeepOneAvatarPerGroup(data) {
        const previousScale = Theme.uiScale;
        Theme.uiScale = data.scale;
        try {
            const picture = uiTestHarness.makeImage(64, 64, "blue").toString();
            messages.fillMessages([
                message(4, {html: "OK", clockTime: "14:02", mine: true, sendState: "read"}),
                message(3, {html: "Hi", clockTime: "14:01", grouped: true}),
                message(2, {html: "Hello", clockTime: "14:01", avatarUrl: picture,
                            displayName: "A very long name that needs elision", serverTag: "NOVA"}),
                message(1, {html: "A much longer message that should wrap before the time and the delivery status.",
                            clockTime: "14:00", displayName: "Kira"})
            ]);
            const view = chat({mobile: true, width: data.width, height: 850});
            const mine = rowAt(view, 0);
            const grouped = rowAt(view, 1);
            const first = rowAt(view, 2);
            const longRow = rowAt(view, 3);
            const avatar = child(first, "messageAvatar");
            const block = child(first, "messageBlock");
            verify(avatar.visible);
            compare(avatar.avatarUrl, picture);
            compare(avatar.height, avatar.width);
            verify(avatar.x + avatar.width + Theme.space8 <= block.x);
            verify(avatar.y + avatar.height <= first.height);
            compare(child(longRow, "messageAvatar").displayName, "Kira");
            compare(child(longRow, "messageAvatar").avatarUrl, "");
            compare(findChild(grouped, "messageAvatar"), null);
            compare(child(grouped, "messageBlock").x, block.x);
            compare(findChild(mine, "messageAvatar"), null);
            for (const row of [grouped, mine]) {
                const bubble = child(row, "messageBlock");
                const body = child(row, "messageBody");
                const time = child(row, "messageTime");
                verify(bubble.width < row.width * 0.7);
                verify(time.mapToItem(body, 0, 0).x >= body.contentWidth + Theme.space8 - 1);
                verify(time.mapToItem(body, 0, time.height / 2).y < body.height);
            }
            const text = child(longRow, "messageBody");
            const footer = child(longRow, "messageFooter");
            const clock = footer.mapToItem(text, 0, 0);
            verify(clock.y >= text.height || (clock.y >= text.lastLine.y
                && clock.x >= text.lastLineRight + Theme.space8), "The clock leaves wrapped text unobstructed");
            view.toggleMessage(first);
            settle();
            for (const row of [mine, grouped, first, longRow]) {
                const bubble = child(row, "messageBlock");
                const check = child(row, "messageSelectionCheck");
                verify(check.mapToItem(row, check.width, 0).x <= row.width);
                verify(check.mapToItem(bubble, 0, 0).x >= bubble.width);
            }
            view.destroy();
        } finally {
            Theme.uiScale = previousScale;
        }
    }

    function test_anAuthorsAvatarOrNameAsksForTheirProfile() {
        messages.fillMessages([message(1, {
                    authorId: 9,
                    displayName: "kira"
                })]);
        const view = chat();
        const row = rowAt(view, 0);
        spy.target = view;
        spy.signalName = "memberProfileRequested";
        spy.clear();
        mouseClick(child(row, "messageAvatar"));
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], 9);
        verify(spy.signalArguments[0][1] === child(row, "messageAvatar"));
        mouseClick(child(row, "messageAuthor"));
        compare(spy.count, 2);
        verify(spy.signalArguments[1][1] === child(row, "messageAuthor"));
        const author = child(row, "messageAuthor");
        author.deselect();
        mouseDoubleClickSequence(author, 12, author.height / 2);
        verify(spy.count >= 3, "a double click activates without waiting for the interval");
        compare(author.selectedText, "", "a double click does not select a word");
        view.destroy();
    }

    function test_messageMenuActionsAreReachedByKeyboard() {
        messages.fillMessages([message(1, {
                    canEdit: true,
                    canDelete: true
                })]);
        const view = chat();
        const row = rowAt(view, 0);
        const menu = openMessageMenu(view, row);
        verify(row.Accessible.name.indexOf("kira") !== -1);
        const first = child(menu, "menuReply");
        keyClick(Qt.Key_Down);
        tryCompare(first, "activeFocus", true);
        const edit = child(menu, "menuEditMessage");
        for (let step = 0; step < 8 && !edit.activeFocus; ++step)
            keyClick(Qt.Key_Down);
        tryCompare(edit, "activeFocus", true);
        const remove = child(menu, "menuDeleteMessage");
        for (let step = 0; step < 8 && !remove.activeFocus; ++step)
            keyClick(Qt.Key_Down);
        tryCompare(remove, "activeFocus", true);
        view.destroy();
    }

    function test_newMessageDialogOpensAConversationWithAFoundUser() {
        directory.users = [
            { id: 7, displayName: "Bob", username: "bob", avatarUrl: "" },
            { id: 8, displayName: "Carol", username: "carol", avatarUrl: "" }
        ]
        const dialog = make("NewDirectDialog", {})
        dialog.open()
        tryCompare(dialog, "opened", true)
        const list = child(dialog, "newDirectUsersList")
        tryCompare(list, "count", 2)
        compare(child(dialog, "newDirectEmpty").visible, false)
        child(dialog, "newDirectSearchField").text = "car"
        compare(directory.userSearch, "car")
        tryCompare(list, "count", 1)
        tryVerify(() => list.itemAtIndex(0) !== null)
        const message = findChild(list.itemAtIndex(0), "newDirectMessageButton")
        verify(message !== null)
        message.clicked()
        compare(message.selected, true)
        const create = child(dialog, "newConversationCreateButton")
        tryCompare(create, "visible", true)
        create.clicked()
        compare(session.openDirectCalls, 1)
        compare(session.lastDirectUserId, 8)
        tryCompare(dialog, "visible", false)
        dialog.destroy()
    }

    function test_memberPickerRechecksSelectionWhenTheGroupChanges() {
        messages.openGroup(9);
        const members = [];
        for (let id = 1; id <= 98; ++id)
            members.push({id: id, displayName: "Member " + id});
        messages.setGroupMembers(members);
        directory.users = [{id: 99, displayName: "Ninety Nine", username: "ninetynine", avatarUrl: ""},
                           {id: 100, displayName: "One Hundred", username: "onehundred", avatarUrl: ""}];
        const dialog = make("NewDirectDialog", {addMembers: true});
        dialog.open();
        tryCompare(dialog, "opened", true);
        const list = child(dialog, "newDirectUsersList");
        tryVerify(() => list.itemAtIndex(1) !== null);
        child(list.itemAtIndex(0), "newDirectMessageButton").clicked();
        child(list.itemAtIndex(1), "newDirectMessageButton").clicked();
        const add = child(dialog, "newConversationCreateButton");
        compare(dialog.selectedUsers, [99, 100]);
        compare(add.enabled, true);
        members.push({id: 99, displayName: "Ninety Nine"});
        messages.setGroupMembers(members);
        compare(dialog.selectedUsers, [100]);
        compare(add.enabled, true);
        members.push({id: 101, displayName: "One Hundred One"});
        messages.setGroupMembers(members);
        compare(add.enabled, false);
        compare(calls("addGroupMembers").length, 0);
        messages.openGroup(101);
        tryCompare(dialog, "visible", false);
    }

    function test_aGifOfAMessageHasAStarThatSavesAndRemovesIt() {
        channel();
        const gif = make("ImageAttachment", {
            attachment: attachment(61, "gif", {
                width: 200,
                height: 100
            })
        }, testCase.Window.contentItem);
        const star = child(gif, "gifStarButton");
        compare(star.visible, false);
        mouseMove(gif, 20, 20);
        mouseMove(gif, 40, 30);
        tryCompare(star, "visible", true);
        compare(star.saved, false);
        messages.clearCalls();
        mouseClick(star);
        compare(calls("saveGif"), [[61]]);
        compare(calls("removeGif").length, 0);

        messages.savedGifs = {
            "61": 9
        };
        compare(star.saved, true);
        mouseClick(star);
        compare(calls("removeGif"), [[9]]);
        gif.destroy();

        const still = make("ImageAttachment", {
            attachment: attachment(62, "image", {
                width: 200,
                height: 100
            })
        }, testCase.Window.contentItem);
        mouseMove(still, 20, 20);
        mouseMove(still, 40, 30);
        compare(child(still, "gifStarButton").visible, false);
        still.destroy();
    }

    function test_anAnimationKeepsItsFrameFetchesItselfAndPlaysSilentlyInALoop() {
        messages.autoPlayMedia = true;
        channel();
        const movie = messages.writeFile("clip.mp4", "00").toString();
        const light = make("AnimationAttachment", {
            attachment: attachment(71, "animation", {
                bytes: messages.autoGifBytes,
                width: 200,
                height: 100
            })
        }, testCase.Window.contentItem);
        compare([light.width, light.height], [200, 100]);
        compare(calls("fetch"), [[71, true], [71, false]]);
        compare(child(light, "gifBadge").visible, true);
        compare(child(light, "gifLoadButton").visible, false);
        compare(light.moving, false);

        light.attachment = attachment(71, "animation", {
            bytes: messages.autoGifBytes,
            width: 200,
            height: 100,
            source: movie
        });
        const player = child(light, "animationPlayer");
        compare(player.loops, MediaPlayer.Infinite);
        compare(player.audioOutput, null);
        compare(player.source.toString(), movie);
        compare(player.wanted, true);
        light.active = false;
        compare(player.wanted, false);
        light.active = true;
        compare(player.wanted, true);
        spy.target = light;
        spy.signalName = "opened";
        spy.clear();
        mouseClick(light, 20, 50);
        compare(spy.count, 1);
        compare(calls("fetch").length, 2);
        light.destroy();

        messages.clearCalls();
        const heavy = make("AnimationAttachment", {
            attachment: attachment(72, "animation", {
                bytes: messages.autoGifBytes + 1,
                sizeText: "12.6 MB",
                width: 252,
                height: 189
            })
        }, testCase.Window.contentItem);
        compare(calls("fetch"), [[72, true]]);
        compare(child(heavy, "gifLoadButton").visible, true);
        compare(child(heavy, "gifLoadText").text, "GIF - 12.6 MB");
        spy.target = heavy;
        spy.clear();
        mouseClick(heavy, 20, 100);
        compare(spy.count, 0);
        compare(calls("fetch"), [[72, true], [72, false]]);
        heavy.attachment = attachment(72, "animation", {
            bytes: messages.autoGifBytes + 1,
            sizeText: "12.6 MB",
            width: 252,
            height: 189,
            progress: 0.37
        });
        compare(child(heavy, "gifLoadText").text, "GIF - 37%");
        heavy.destroy();
    }

    function test_anAnimationInAMessageRowIsShownLikeAGif() {
        channel();
        messages.fillMessages([message(1, {
                    attachments: [attachment(73, "animation", {
                            width: 200,
                            height: 100
                        })]
                })]);
        const view = chat();
        const row = rowAt(view, 0);
        verify(child(row, "animationAttachment") !== null);
        view.destroy();
    }

    function test_aGifLinkShowsTheGifInPlaceOfItsTextAtTheSizeItCarries() {
        messages.autoPlayMedia = true;
        channel();
        const movie = messages.writeFile("linked.mp4", "00").toString();
        const picture = messages.writeFile("linked.gif", gifHex).toString();
        messages.fillMessages([message(1, {
                    html: "",
                    text: movie,
                    linked: {
                        url: movie,
                        kind: "movie",
                        width: 300,
                        height: 600,
                        still: picture
                    }
                }), message(2)]);
        const view = chat();
        const row = rowAt(view, 0);
        compare(child(row, "messageBody").visible, false);
        const gif = child(row, "linkedGif");
        compare([gif.width, gif.height], [150, 300], "fitted into 400 by 300 before the media loads");
        const still = findChild(gif, "linkedGifStill");
        compare(still.source.toString(), picture);
        compare(still.visible, true, "the still stands in until the clip plays");
        const player = findChild(gif, "linkedGifPlayer");
        verify(player !== null);
        compare(player.source.toString(), movie);
        compare(player.loops, MediaPlayer.Infinite);
        compare(player.audioOutput, null);
        compare(child(rowAt(view, 1), "messageLinkedGif").visible, false);
        view.destroy();
    }

    function test_linkedGifsWaitForTheSettingOrAnExplicitPlayAndPauseOffscreen() {
        const picture = messages.writeFile("linked.gif", gifHex).toString();
        const item = make("LinkedGif", {
            linked: {url: picture, kind: "picture", width: 200, height: 100, still: picture}
        }, testCase.Window.contentItem);
        compare(findChild(item, "linkedGifPicture"), null);
        compare(child(item, "linkedGifPlayButton").visible, true);
        messages.autoPlayMedia = true;
        tryCompare(item, "shown", true);
        const automaticAnimation = child(item, "linkedGifPicture");
        compare(automaticAnimation.playing, true);
        messages.autoPlayMedia = false;
        compare(automaticAnimation.playing, false);
        compare(item.wanted, false);
        compare(item.shown, false);
        tryVerify(() => findChild(item, "linkedGifPicture") === null);

        mouseClick(item);
        tryCompare(item, "shown", true);
        messages.autoPlayMedia = true;
        messages.autoPlayMedia = false;
        compare(child(item, "linkedGifPicture").playing, true);
        item.linked = Object.assign({}, item.linked);
        compare(child(item, "linkedGifPicture").playing, true);
        const manualAnimation = child(item, "linkedGifPicture");
        item.active = false;
        compare(manualAnimation.playing, false);
        compare(item.wanted, false);
        compare(item.shown, false);
        tryVerify(() => findChild(item, "linkedGifPicture") === null);
        item.active = true;
        tryCompare(item, "shown", true);
        compare(child(item, "linkedGifPicture").playing, true);
        compare(calls("fetch"), []);
        compare(calls("stream"), []);
    }

    function test_pendingLinkedGifDoesNotLoadUntilConfirmed() {
        messages.autoPlayMedia = true;
        const picture = messages.writeFile("linked.gif", gifHex).toString();
        const shown = pending => messages.fillMessages([message(1, {
            pending: pending,
            linked: {url: picture, kind: "picture", width: 200, height: 100, still: picture}
        })]);
        shown(true);
        const view = chat();
        const item = child(rowAt(view, 0), "linkedGif");
        compare(findChild(item, "linkedGifPicture"), null);
        shown(false);
        tryCompare(item, "shown", true);
        compare(child(rowAt(view, 0), "linkedGif"), item);
    }

    function test_spaceRoomInvitationUsesTheSpaceCardAndExplicitVoiceJoin() {
        directory.spacesEnabled=true;
        directory.channelCards={"2:20":{member:true,serverName:"Work",channelName:"Workshop",channelKind:"space",members:[]}};
        const card=load("ChannelCard",{serverId:2,channelId:20,spaceRoomId:4});
        const join=child(card,"channelCardButton");
        compare(join.text,"Join room voice chat");
        verify(join.enabled);
        verify(!child(card,"channelCardMembers").visible);
        spy.target=card;spy.signalName="openRequested";spy.clear();
        join.clicked();compare(spy.count,1);
        directory.spacesEnabled=false;
        verify(!join.enabled);
        card.destroy();
    }
    function test_aChannelLinkShowsItsServerChannelAndWhoIsInIt() {
        channel();
        directory.channelCards = {
            "2:20": {
                member: true,
                serverName: "Work",
                serverAvatarUrl: "",
                channelName: "Lounge",
                channelKind: "voice",
                members: [{userId: 7, label: "Bob", avatarUrl: ""}, {userId: 8, label: "Cara", avatarUrl: ""},
                          {userId: 9, label: "Dan", avatarUrl: ""}]
            }
        };
        const link = "https://api.driscord.test/servers/2/channels/20";
        messages.fillMessages([message(1, {
                    html: "",
                    text: link,
                    channelLink: {serverId: 2, channelId: 20}
                }), message(2, {
                    html: "",
                    text: "https://api.driscord.test/servers/3/channels/30",
                    channelLink: {serverId: 3, channelId: 30}
                }), message(3)]);
        const view = chat();
        const row = rowAt(view, 0);
        compare(child(row, "messageBody").visible, false);
        const card = child(row, "channelCard");
        compare(child(card, "channelCardServerName").text, "Work");
        compare(child(card, "channelCardChannelName").text, "Lounge");
        compare(child(card, "channelCardMemberText").text, "Bob, Cara and 1 more are here");
        const join = child(card, "channelCardButton");
        compare(join.text, "Join");
        verify(directory.loadedChannelCards.indexOf(2) >= 0, "the card asks for the server's channels");

        spy.target = row;
        spy.signalName = "linkRequested";
        spy.clear();
        mouseClick(join);
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], link);

        view.callChannelId = 20;
        compare(join.text, "Joined");
        compare(join.enabled, false);

        const foreign = child(rowAt(view, 1), "channelCard");
        compare(child(foreign, "channelCardServerName").text, "A server you are not in");
        compare(child(foreign, "channelCardButton").visible, false);
        compare(child(rowAt(view, 2), "messageChannelCard").visible, false);

        directory.channelCards = {
            "2:20": Object.assign({}, directory.channelCards["2:20"], {members: []})
        };
        directory.cardsChanged();
        compare(child(card, "channelCardMemberText").text, "No one is here yet");
        view.destroy();
    }

    function test_reusedChannelCardLoadsAndRefreshesItsNewTarget() {
        directory.channelCards = {
            "2:20": {
                member: true,
                serverName: "Work",
                serverAvatarUrl: "",
                channelName: "Lounge",
                channelKind: "voice",
                members: [{userId: 7, label: "Bob", avatarUrl: ""}]
            }
        };
        const card = make("ChannelCard", {
            directory: directory,
            avatarTint: avatarTint,
            serverId: 2,
            channelId: 20
        });
        settle();
        compare(child(card, "channelCardServerName").text, "Work");
        compare(child(card, "channelCardChannelName").text, "Lounge");
        compare(child(card, "channelCardMemberText").text, "Bob is here");
        verify(directory.loadedChannelCards.indexOf(2) >= 0);

        card.serverId = 3;
        card.channelId = 30;
        tryVerify(() => directory.loadedChannelCards.indexOf(3) >= 0);
        directory.channelCards = {
            "3:30": {
                member: true,
                serverName: "Games",
                serverAvatarUrl: "",
                channelName: "Arcade",
                channelKind: "voice",
                members: [{userId: 7, label: "Bob", avatarUrl: ""}]
            }
        };
        directory.cardsChanged();
        settle();
        compare(card.serverId, 3);
        compare(card.channelId, 30);
        compare(child(card, "channelCardServerName").text, "Games");
        compare(child(card, "channelCardChannelName").text, "Arcade");
        compare(child(card, "channelCardMemberText").text, "Bob is here");
    }

    function test_anInviteLinkShowsTheServerItInvitesTo() {
        channel();
        directory.inviteCards = {
            "aB3dE6gH": {
                state: "ready",
                serverName: "Team",
                serverDescription: "A place to talk",
                avatarUrl: "",
                memberCount: 12,
                onlineCount: 3
            },
            "Ab12Cd34": {
                state: "invalid",
                serverName: "",
                serverDescription: "",
                avatarUrl: "",
                memberCount: 0,
                onlineCount: 0
            }
        };
        const link = "https://api.driscord.test/invites/aB3dE6gH";
        messages.fillMessages([message(1, {
                    html: "",
                    text: link,
                    inviteCode: "aB3dE6gH"
                }), message(2, {
                    html: "",
                    text: "https://api.driscord.test/invites/Ab12Cd34",
                    inviteCode: "Ab12Cd34"
                }), message(3, {
                    html: "",
                    text: "https://api.driscord.test/invites/Zz98Yy76",
                    inviteCode: "Zz98Yy76"
                }), message(4)]);
        const view = chat();
        const row = rowAt(view, 0);
        compare(child(row, "messageBody").visible, false);
        const card = child(row, "inviteCard");
        compare(child(card, "inviteCardServerName").text, "Team");
        compare(child(card, "inviteCardDescription").text, "A place to talk");
        compare(child(card, "inviteCardOnline").text, "3 online");
        compare(child(card, "inviteCardMembers").text, "12 members");
        verify(directory.loadedInviteCards.indexOf("aB3dE6gH") >= 0, "the card asks for its preview");

        spy.target = row;
        spy.signalName = "linkRequested";
        spy.clear();
        mouseClick(child(card, "inviteCardButton"));
        compare(spy.count, 1);
        compare(spy.signalArguments[0][0], link);

        const invalid = child(rowAt(view, 1), "inviteCard");
        compare(child(invalid, "inviteCardServerName").text, "Server invitation");
        compare(child(invalid, "inviteCardButton").visible, false);

        const loading = child(rowAt(view, 2), "inviteCard");
        compare(child(loading, "inviteCardServerName").text, "Loading invitation...");
        settle();
        const height = loading.height;
        directory.inviteCards = Object.assign({}, directory.inviteCards, {
            "Zz98Yy76": Object.assign({}, directory.inviteCards["aB3dE6gH"], {serverName: "Later"})
        });
        directory.cardsChanged();
        settle();
        compare(child(loading, "inviteCardServerName").text, "Later");
        compare(loading.height, height, "the card keeps its size when the preview arrives");

        directory.inviteCards = Object.assign({}, directory.inviteCards, {
            "Zz98Yy76": {
                state: "unavailable",
                serverName: "",
                serverDescription: "",
                avatarUrl: "",
                memberCount: 0,
                onlineCount: 0
            }
        });
        directory.cardsChanged();
        settle();
        compare(child(loading, "inviteCardServerName").text, "Couldn't load this invitation");
        compare(child(loading, "inviteCardButton").visible, true);
        compare(loading.height, height, "an unavailable preview keeps the card geometry");

        directory.inviteCards = Object.assign({}, directory.inviteCards, {
            "Zz98Yy76": {
                state: "invalid",
                serverName: "",
                serverDescription: "",
                avatarUrl: "",
                memberCount: 0,
                onlineCount: 0
            }
        });
        directory.cardsChanged();
        settle();
        compare(child(loading, "inviteCardServerName").text, "Server invitation");
        compare(child(loading, "inviteCardButton").visible, false);
        compare(child(rowAt(view, 3), "messageInviteCard").visible, false);
        view.destroy();
    }

    function test_inviteCardPaintsTheReadyCover() {
        const coverColor = "#597EAC";
        const coverUrl = uiTestHarness.makeImage(480, 160, coverColor).toString();
        directory.inviteCards = {Invite12: {state: "ready", serverName: "Team", coverUrl: coverUrl}};
        const card = load("InviteCard", {directory: directory, code: "Invite12", width: 360},
                          testCase.Window.contentItem);
        try {
            const cover = child(card, "inviteCardCover");
            tryCompare(cover, "status", Image.Ready);
            testCase.Window.window.update();
            verify(waitForRendering(card));
            const center = cover.mapToItem(card, cover.width / 2, cover.height / 2);
            const pixel = grabImage(card).pixel(Math.round(center.x), Math.round(center.y));
            verify(Qt.colorEqual(pixel, coverColor), "The loaded cover is painted. Center pixel: " + pixel);
        } finally {
            card.destroy();
        }
    }

    function test_inviteCardRemainsDistinctWhenMessageIsHovered() {
        const previousPalette = Theme.paletteMode;
        Theme.paletteMode = "amoled";
        channel();
        directory.inviteCards = {Invite12: {state: "ready", serverName: "Team"}};
        messages.fillMessages([message(1, {html: "", text: "https://api.driscord.test/invites/Invite12", inviteCode: "Invite12"})]);
        const view = chat();
        try {
            const row = rowAt(view, 0);
            const block = child(row, "messageBlock");
            const card = child(row, "inviteCard");
            mouseMove(card, card.width / 2, card.height / 2);
            tryVerify(() => row.lit);
            verify(!Qt.colorEqual(card.color, block.color), "the invite and its hovered message need different surfaces");
        } finally {
            view.destroy();
            Theme.paletteMode = previousPalette;
        }
    }

    function test_reusedInviteCardLoadsItsNewCode() {
        const card = make("InviteCard", {directory: directory, code: "OldCode1"});
        verify(directory.loadedInviteCards.indexOf("OldCode1") >= 0);

        card.code = "NewCode2";
        tryVerify(() => directory.loadedInviteCards.indexOf("NewCode2") >= 0);

        directory.inviteCards = {
            "NewCode2": {
                state: "ready",
                serverName: "New server",
                serverDescription: "",
                avatarUrl: "",
                memberCount: 4,
                onlineCount: 2
            }
        };
        directory.cardsChanged();
        compare(child(card, "inviteCardServerName").text, "New server");
    }

    function test_aReplyToAGifAndAFoundGifShowItsStill() {
        channel();
        const picture = messages.writeFile("still.gif", gifHex).toString();
        messages.fillMessages([message(2, {
                    replyId: 1,
                    replyAuthorId: 2,
                    replyAuthorName: "kira",
                    replyExcerpt: "GIF",
                    replyGif: picture
                }), message(1)]);
        const view = chat();
        const reply = child(rowAt(view, 0), "messageReplyGif");
        compare(reply.visible, true);
        const still = findChild(reply, "gifThumbStill");
        verify(still !== null);
        compare(still.source.toString(), picture);
        compare(still.cache, true, "a still seen once is not fetched again");
        tryCompare(still, "status", Image.Ready);
        compare(findChild(reply, "gifThumbPlaceholder").visible, false);
        verify(reply.x < child(rowAt(view, 0), "messageReplyText").x, "left of the excerpt");
        compare(findChild(rowAt(view, 1), "messageReplyGif"), null);

        mouseClick(child(view, "chatSearchButton"));
        messages.searchResults = [{id: 1, author: "kira", text: "GIF", gif: picture, time: "Today"},
                                  {id: 3, author: "kira", text: "hello", time: "Today"}];
        const results = child(view, "messageSearchResults");
        tryCompare(results, "count", 2);
        tryVerify(() => results.itemAtIndex(1) !== null);
        const found = child(results.itemAtIndex(0), "messageBrowseGif");
        compare(found.visible, true);
        compare(findChild(found, "gifThumbStill").source.toString(), picture);
        compare(child(results.itemAtIndex(1), "messageBrowseGif").visible, false);
        view.destroy();
    }

    function klipyItem(slug, still, motion) {
        return {
            id: 1,
            slug: slug,
            title: "title " + slug,
            file: {
                md: {
                    mp4: {
                        url: "https://static.klipy.com/" + slug + "/md.mp4",
                        width: 498,
                        height: 280
                    }
                },
                sm: {
                    jpg: {
                        url: still,
                        width: 220,
                        height: 124
                    },
                    mp4: {
                        url: motion,
                        width: 320,
                        height: 180
                    }
                }
            }
        };
    }

    function klipyPage(items, more) {
        return JSON.stringify({
            result: true,
            data: {
                data: items,
                current_page: 1,
                per_page: 24,
                has_next: more
            }
        });
    }

    function foundTiles(found, row) {
        return found.itemAtIndex(row).children.filter(item => item.objectName === "gifFoundTile");
    }

    function test_searchPausesSavedGifsAndRestoresScrolledRow() {
        channel();
        const file = messages.writeFile("saved.gif", gifHex).toString();
        const items = Array.from({length: 45}, (_, index) => ({
            id: index + 1, kind: "gif", width: 100, height: 100, preview: file, source: file
        }));
        items[13].kind = "animation";
        items[13].source = Qt.resolvedUrl("../fixtures/stream.mp4").toString();
        messages.fillGifs(items);
        const picker = make("GifPicker", {width: 364, height: 400}, testCase.Window.contentItem);
        const grid = child(picker, "gifGrid");
        const field = child(picker, "gifSearchField");
        tryCompare(grid, "count", 15);
        grid.positionViewAtIndex(4, ListView.Beginning);
        settle();
        const y = grid.contentY;
        verify(y > grid.originY);
        const animation = () => findChild(tilesOf(grid.itemAtIndex(4))[0], "gifAnimation");
        const video = () => findChild(tilesOf(grid.itemAtIndex(4))[1], "gifPlayer");
        tryVerify(() => animation()?.playing === true);
        tryVerify(() => video()?.autoPlay === true);
        field.text = "cats";
        child(picker, "gifSearchButton").clicked();
        compare(grid.visible, false);
        settle();
        verify(!animation()?.playing, "the covered grid must stop decoding");
        tryVerify(() => video() === null || video().playbackState !== MediaPlayer.PlayingState);
        field.text = "";
        tryCompare(grid, "visible", true);
        tryVerify(() => animation()?.playing === true);
        tryVerify(() => video()?.autoPlay === true);
        compare(grid.contentY, y);
        compare(tilesOf(grid.itemAtIndex(4))[0].gifId, 13);
    }

    function test_gifDownloadOnlyRefreshesItsOwnRow() {
        channel();
        const items = Array.from({length: 9}, (_, index) => ({
            id: index + 1, kind: "gif", width: 100, height: 100, progress: 0
        }));
        messages.fillGifs(items);
        const picker = make("GifPicker", {width: 364, height: 420}, testCase.Window.contentItem);
        const grid = child(picker, "gifGrid");
        tryVerify(() => grid.itemAtIndex(1) !== null);
        const tile = tilesOf(grid.itemAtIndex(1))[1];
        spy.target = grid.itemAtIndex(0);
        spy.signalName = "gifsChanged";
        spy.clear();
        items[4].progress = 0.5;
        messages.fillGifs(items);
        fuzzyCompare(child(tile, "gifTileProgress").width, tile.width / 2, 0.01);
        compare(spy.count, 0, "progress for another row should not reload our three records");
    }

    function test_typingInTheGifTabSearchesKlipyAndSendsTheGifAsALink() {
        channel();
        const picker = make("GifPicker", {
            width: 364,
            height: 400
        }, testCase.Window.contentItem);
        const field = child(picker, "gifSearchField");
        const grid = child(picker, "gifGrid");
        const found = child(picker, "gifFound");
        compare(field.visible, true);
        compare(grid.visible, true);
        compare(found.visible, false);
        compare(child(picker, "gifAttribution").visible, false);

        const button = child(picker, "gifSearchButton");
        compare(button.enabled, false);
        field.text = "cats";
        wait(50);
        compare(messages.gifFetches().length, 0, "typing alone asks nothing");
        compare(grid.visible, true);
        compare(button.enabled, true);
        field.forceActiveFocus();
        keyClick(Qt.Key_Return);
        compare(grid.visible, false, "a submitted query replaces the saved GIFs");
        compare(found.visible, true);
        compare(child(picker, "gifSearchStatus").text, "Searching…");
        compare(messages.gifFetches().length, 1);
        keyClick(Qt.Key_Return);
        mouseClick(button);
        compare(messages.gifFetches().length, 1, "the same query is not asked again");
        verify(messages.gifFetches()[0].startsWith("/users/me/gifs/search?q=cats&page=1"));

        const still = messages.writeFile("found.gif", gifHex).toString();
        const movie = messages.writeFile("found.mp4", "00").toString();
        messages.answerGifs(klipyPage([klipyItem("one", still, movie), klipyItem("two", still, movie)], true));
        tryCompare(found, "count", 1);
        tryVerify(() => found.itemAtIndex(0) !== null);
        settle();
        compare(child(picker, "gifSearchStatus").visible, false);
        compare(child(picker, "gifAttribution").visible, true);
        compare(child(picker, "gifAttribution").text, "Powered by KLIPY");
        const tiles = foundTiles(found, 0);
        compare(tiles.length, 2);
        compare(tiles[0].height, tiles[1].height);
        fuzzyCompare(tiles[0].width / tiles[0].height, 320 / 180, 0.03);
        compare(child(tiles[0], "gifFoundStill").source.toString(), still);
        tryVerify(() => findChild(tiles[0], "gifPlayer") !== null);
        compare(findChild(tiles[0], "gifPlayer").source.toString(), movie);

        // The whole first page is in sight: the next one is asked for at once.
        tryVerify(() => messages.gifFetches().length === 2);
        verify(messages.gifFetches()[1].indexOf("&page=2") > 0);
        messages.failGifs(429);
        tryCompare(child(picker, "gifSearchStatus"), "text", "GIF search is busy. Try again in a little while.");
        compare(foundTiles(found, 0).length, 2, "what was found stays");

        spy.target = picker;
        spy.signalName = "sent";
        spy.clear();
        messages.sending = App.Messages.Sending.Sending;
        mouseClick(tiles[1]);
        compare(calls("sendLink").length, 0, "one send at a time");
        messages.sending = App.Messages.Sending.Idle;
        mouseClick(tiles[1]);
        compare(calls("sendLink"), [["https://static.klipy.com/two/md.mp4#498x280"]]);
        compare(spy.count, 1);
        compare(calls("sendGif").length, 0);

        field.text = "dogs";
        compare(found.count, 1, "the shown GIFs stay until the new query is submitted");
        mouseClick(button);
        compare(messages.gifFetches().length, 3);
        messages.failGifs(0, "Host api.klipy.com not found");
        tryCompare(child(picker, "gifSearchStatus"), "text", "GIF search is unavailable right now");
        compare(found.count, 0);
        mouseClick(button);
        compare(messages.gifFetches().length, 4, "a failed search is asked again");

        field.text = "birds";
        mouseClick(button);
        compare(messages.gifFetches().length, 5);
        messages.failGifs(403, "{\"result\": false, \"message\": \"Daily request limit exceeded\"}");
        tryCompare(child(picker, "gifSearchStatus"), "text", "GIF search is busy. Try again in a little while.");

        field.text = " ";
        compare(grid.visible, true, "an empty search shows the saved GIFs again");
        compare(found.visible, false);
        picker.destroy();
    }

    function tilesOf(line) {
        return line.children.filter(item => item.objectName === "gifTile");
    }

    function test_uploadingOwnGifsShowsProgressErrorsAndCancelWithoutSending() {
        channel();
        messages.gifsLoaded = true;
        const picker = make("GifPicker", { width: 364, height: 400 }, testCase.Window.contentItem);
        const button = child(picker, "gifUploadButton");
        const filePicker = child(picker, "gifFilePicker");
        const status = child(picker, "gifUploadStatus");
        const cancel = child(picker, "gifUploadCancel");
        const progress = child(picker, "gifUploadProgress");
        const grid = child(picker, "gifGrid");
        compare(button.visible, true, "upload is available with an empty library");
        compare(button.enabled, true);
        compare(filePicker.fileMode, FileDialog.OpenFile);
        verify(filePicker.nameFilters[0].indexOf("*.gif") >= 0);
        verify(filePicker.nameFilters[0].indexOf("*.mp4") >= 0);
        verify(status.text.indexOf("without sound") >= 0);
        compare(cancel.visible, false);
        settle();
        const gridHeight = grid.height;

        const file = messages.writeFile("uploaded.gif", gifHex);
        filePicker.selectedFile = file;
        filePicker.accepted();
        compare(calls("uploadGif"), [[file.toString()]]);
        compare(calls("sendGif").length, 0);
        compare(calls("send").length, 0, "uploading does not send a message");

        messages.gifUploading = true;
        messages.gifUploadProgress = 0.42;
        compare(button.enabled, false);
        compare(cancel.visible, true);
        compare(status.text, "Uploading… 42%");
        compare(progress.opacity, 1);
        settle();
        compare(grid.height, gridHeight, "loading keeps the available content geometry");
        messages.gifUploadProgress = 1;
        compare(status.text, "Processing animation…");
        mouseClick(cancel);
        compare(calls("cancelGifUpload").length, 1);

        messages.gifUploading = false;
        messages.gifUploadError = "The file is too large.";
        compare(button.enabled, true);
        compare(cancel.visible, false);
        compare(status.text, messages.gifUploadError);
        compare(status.textFormat, Text.PlainText);
        compare(status.color, Theme.dangerText);
        compare(progress.opacity, 0);

        messages.gifUploadError = "";
        messages.fillGifs([{ id: 11, kind: "gif", width: 100, height: 100 }]);
        tryVerify(() => grid.itemAtIndex(0) !== null);
        settle();
        compare(button.visible, true, "upload stays available after a GIF is saved");
        mouseClick(child(grid.itemAtIndex(0), "gifTile"));
        compare(calls("sendGif"), [[11]]);
        picker.destroy();
    }

    function test_theGifTabLaysThreeGifsARowAtTheirAspectAndPlaysThemAll() {
        channel();
        const picker = make("GifPicker", {
            width: 364,
            height: 400
        }, testCase.Window.contentItem);
        compare(calls("refreshGifs").length, 1);
        compare(child(picker, "gifLoading").visible, true);
        compare(child(picker, "gifEmpty").visible, false);
        messages.gifsLoaded = true;
        compare(child(picker, "gifLoading").visible, false);
        compare(child(picker, "gifEmpty").visible, true);
        verify(child(picker, "gifEmpty").text.indexOf("Telegram") >= 0);
        verify(child(picker, "gifEmpty").text.indexOf("Upload") >= 0);

        const still = messages.writeFile("one.gif", gifHex).toString();
        const movie = messages.writeFile("two.mp4", "00").toString();
        messages.clearCalls();
        const gifs = [{ id: 1, kind: "gif", width: 200, height: 100, preview: still, source: still },
                      { id: 2, kind: "animation", width: 100, height: 100 },
                      { id: 3, kind: "gif", width: 100, height: 200 },
                      { id: 4, kind: "gif", width: 0, height: 0 },
                      { id: 5, kind: "gif", width: 100, height: 100 }];
        messages.fillGifs(gifs);
        const grid = child(picker, "gifGrid");
        compare(child(picker, "gifEmpty").visible, false);
        tryCompare(grid, "count", 2);
        tryVerify(() => grid.itemAtIndex(1) !== null);
        settle();

        const full = tilesOf(grid.itemAtIndex(0));
        compare(full.length, 3);
        const height = full[0].height;
        verify(height > 0);
        for (const tile of full)
            compare(tile.height, height);
        fuzzyCompare(full[0].width / height, 2, 0.03);
        fuzzyCompare(full[1].width / height, 1, 0.03);
        fuzzyCompare(full[2].width / height, 0.5, 0.03);
        compare(full[0].width + full[1].width + full[2].width + 2 * picker.gap, grid.width, "a full row fills the width");

        const last = tilesOf(grid.itemAtIndex(1));
        compare(last.length, 2);
        compare(last[0].width, last[1].width, "a GIF without its size counts as square");
        verify(last[0].height <= (grid.width - 2 * picker.gap) / 3 + 1, "the last row is no taller than three squares");
        verify(last[0].width + last[1].width + picker.gap < grid.width);

        // Every tile in sight fetches its still and its GIF, and plays it.
        for (const id of [1, 2, 3, 4, 5]) {
            if (id !== 1)
                verify(calls("fetchGif").some(call => call[0] === id && call[1] === true), "still " + id);
            verify(calls("fetchGif").some(call => call[0] === id && call[1] === false) === (id !== 1), "gif " + id);
        }
        tryVerify(() => findChild(full[0], "gifAnimation") !== null);
        compare(findChild(full[1], "gifPlayer"), null, "nothing plays before its file is there");
        gifs[1].source = movie;
        messages.fillGifs(gifs);
        tryVerify(() => findChild(tilesOf(grid.itemAtIndex(0))[1], "gifPlayer") !== null);
        const player = findChild(tilesOf(grid.itemAtIndex(0))[1], "gifPlayer");
        compare(player.loops, MediaPlayer.Infinite);
        compare(player.autoPlay, true);
        compare(player.audioOutput, null);
        compare(player.source.toString(), movie);

        const tile = tilesOf(grid.itemAtIndex(0))[2];
        compare(child(tile, "gifRemoveButton").visible, false);
        mouseMove(tile, 10, tile.height / 2 - 1);
        mouseMove(tile, 10, tile.height / 2);
        tryCompare(child(tile, "gifRemoveButton"), "visible", true);
        mouseClick(child(tile, "gifRemoveButton"));
        compare(calls("removeGif"), [[3]]);
        compare(calls("sendGif").length, 0);

        spy.target = picker;
        spy.signalName = "sent";
        spy.clear();
        messages.sending = App.Messages.Sending.Sending;
        mouseClick(tile, 10, tile.height - 10);
        compare(calls("sendGif").length, 0, "one send at a time");
        messages.sending = App.Messages.Sending.Idle;
        mouseClick(tile, 10, tile.height - 10);
        compare(calls("sendGif"), [[3]]);
        compare(spy.count, 1);

        // Gone from sight, a GIF on its way stops coming.
        gifs[2].progress = 0.4;
        messages.fillGifs(gifs);
        messages.clearCalls();
        picker.destroy();
        tryVerify(() => calls("cancelGif").length > 0);
        compare(calls("cancelGif"), [[3, false]]);
    }

    function test_theSmileOpensOnePanelOfEmojiAndGifsAboveIt() {
        const view = chat();
        messages.gifsLoaded = true;
        const button = child(view, "composerEmojiButton");
        mouseClick(button);
        const panel = child(view, "emojiPicker");
        tryCompare(panel, "opened", true);
        verify(panel.y + panel.height <= button.mapToItem(panel.parent, 0, 0).y, "above the button");
        compare(child(panel, "panelTabs").visible, true);
        compare(visualChild(panel, "gifPicker"), null);
        settle();
        const size = [panel.width, panel.height];
        mouseClick(child(panel, "panelGifTab"));
        tryVerify(() => visualChild(panel, "gifPicker") !== null);
        settle();
        compare([panel.width, panel.height], size);
        messages.fillGifs([{ id: 8, kind: "gif", width: 100, height: 100 }]);
        const grid = child(panel, "gifGrid");
        tryVerify(() => grid.itemAtIndex(0) !== null);
        settle();
        mouseClick(child(grid.itemAtIndex(0), "gifTile"));
        compare(calls("sendGif"), [[8]]);
        tryCompare(panel, "visible", false);
        compare(visualChild(panel, "gifPicker"), null, "nothing of the tab outlives the panel");

        mouseClick(button);
        tryCompare(panel, "opened", true);
        tryVerify(() => visualChild(panel, "gifPicker") !== null, 5000, "the panel opens on the tab last used");
        keyClick(Qt.Key_Escape);
        tryCompare(panel, "visible", false);

        // Without attaching there is no GIF tab.
        messages.canAttach = false;
        mouseClick(button);
        tryCompare(panel, "opened", true);
        compare(child(panel, "panelTabs").visible, false);
        compare(visualChild(panel, "gifPicker"), null);
        tryCompare(child(panel, "emojiSearch"), "activeFocus", true);
        keyClick(Qt.Key_Escape);
        tryCompare(panel, "visible", false);
        view.destroy();
    }

    function test_theSmileOpensThePanelOnlyOnClick() {
        const view = chat();
        const input = child(view, "composerInput");
        tryCompare(input, "inputFocused", true);
        const button = child(view, "composerEmojiButton");
        mouseMove(button);
        wait(400);
        compare(view.emojiPickerVisible, false, "hovering leaves the panel closed");

        mouseClick(button);
        const panel = child(view, "emojiPicker");
        tryCompare(panel, "opened", true);
        verify(panel.y + panel.height <= button.mapToItem(panel.parent, 0, 0).y, "above the button");
        compare(panel.modal, true);
        tryCompare(child(panel, "emojiSearch"), "activeFocus", true);
        mouseMove(view, 1, 1);
        wait(400);
        compare(panel.visible, true, "pointer movement does not close a click-opened panel");
        mouseClick(button);
        tryCompare(panel, "visible", false, 5000, "clicking the smile toggles the panel closed");

        mouseClick(button);
        tryCompare(panel, "opened", true);
        mouseClick(view, 1, 1);
        tryCompare(panel, "visible", false, 5000, "clicking outside closes the panel");

        mouseClick(button);
        tryCompare(panel, "opened", true);
        keyClick(Qt.Key_Escape);
        tryCompare(panel, "visible", false);
        view.destroy();
    }

    function test_theSendButtonShowsWhenThereIsSomethingToSend() {
        channel();
        const composer = make("Composer", {
            width: 600
        }, testCase.Window.contentItem);
        const send = child(composer, "composerSendButton");
        const input = child(composer, "composerInput");
        compare(send.visible, false);
        input.text = "   ";
        compare(send.visible, false);
        input.text = "hi";
        compare(send.visible, true);
        verify(send.Accessible.name !== "");
        mouseClick(send);
        compare(calls("send"), [["hi"]]);
        input.text = "";
        compare(send.visible, false);

        messages.fillUploads([{
                    id: 1,
                    name: "a.png",
                    state: App.Messages.UploadState.Uploading
                }]);
        compare(send.visible, false, "an upload on its way is not sendable yet");
        messages.fillUploads([{
                    id: 1,
                    name: "a.png",
                    state: App.Messages.UploadState.Ready
                }]);
        compare(send.visible, true);
        messages.fillUploads([]);
        compare(send.visible, false);

        compare(child(composer, "composerAttachButton").visible, true);
        messages.canAttach = false;
        compare(child(composer, "composerAttachButton").visible, false);
        composer.destroy();
    }

    function test_aReplyShowsItsBarAndEndsOnEscapeOrTheCross() {
        messages.fillMessages([message(2, {
                    displayName: "<b>kira</b>"
                }), message(1, {
                    canEdit: true
                })]);
        const view = chat();
        const row = rowAt(view, 0);
        const bar = child(view, "composerAimBar");
        const input = child(view, "composerInput");
        const title = child(view, "composerAimTitle");
        input.text = "draft";

        let menu = openMessageMenu(view, row);
        mouseClick(child(menu, "menuReply"));
        tryCompare(menu, "visible", false);
        compare(calls("reply"), [[2]]);
        tryCompare(bar, "visible", true);
        compare(title.text, "Reply to <b>kira</b>");
        compare(title.textFormat, Text.PlainText);
        compare(child(view, "composerAimExcerpt").text, "hello 2");
        compare(child(view, "composerAimExcerpt").maximumLineCount, 1);
        compare(input.text, "draft", "a reply keeps the draft");
        tryCompare(input, "inputFocused", true);
        compare(row.targeted, true);
        keyClick(Qt.Key_Escape);
        tryCompare(bar, "visible", false);
        compare(calls("composeNew").length, 1);
        compare(input.text, "draft");

        menu = openMessageMenu(view, row);
        mouseClick(child(menu, "menuReply"));
        tryCompare(menu, "visible", false);
        compare(calls("reply"), [[2], [2]]);
        tryCompare(bar, "visible", true);

        // An edit replaces the reply, and a reply the edit.
        messages.startEdit(1);
        compare(title.text, "Edit message");
        compare(input.text, "hello 1");
        messages.reply(2);
        compare(title.text, "Reply to <b>kira</b>");
        compare(input.text, "draft");
        compare(rowAt(view, 1).targeted, false);

        // The bar leads to the original.
        settle();
        mouseClick(child(view, "composerAimExcerpt"));
        compare(calls("locate"), [[2]]);
        mouseClick(child(view, "composerAimClose"));
        tryCompare(bar, "visible", false);

        // Nothing is replied to where nothing can be written.
        messages.composer = App.Messages.Composer.ReadOnly;
        menu = openMessageMenu(view, row);
        compare(child(menu, "menuReply").visible, false);
        menu.close();
        compare(calls("reply").length, 3);
        view.destroy();
    }

    function test_replyPreviewFollowsChangesWithoutRecreatingTheMessage_data() {
        return [{
            tag: "desktop",
            mobile: false
        }, {
            tag: "mobile",
            mobile: true
        }];
    }

    function test_replyPreviewFollowsChangesWithoutRecreatingTheMessage(data) {
        messages.fillMessages([message(1)]);
        const view = chat({
            mobile: data.mobile
        });
        const row = rowAt(view, 0);
        const body = child(row, "messageBody");
        const height = row.height;
        compare(findChild(row, "messageReplyText"), null);

        messages.fillMessages([message(1, {
            replyId: 2,
            replyAuthorName: "kira",
            replyExcerpt: "Original text"
        })]);
        compare(row.replyId, 2);
        verify(findChild(row, "messageReplyText") !== null);
        compare(rowAt(view, 0), row);
        compare(child(row, "messageBody"), body);
        compare(child(row, "messageReplyText").text, "Original text");
        settle();
        verify(row.height > height);

        messages.fillMessages([message(1)]);
        tryCompare(child(row, "messageReply"), "height", 0);
        compare(child(row, "messageReply").item, null);
        tryVerify(() => findChild(row, "messageReplyText") === null);
        compare(child(row, "messageBody"), body);
        compare(body.text, "hello 1");
        settle();
        compare(row.height, height);
        view.destroy();
    }

    function test_aReplyShowsItsOriginalAboveAndLeadsToIt() {
        messages.fillMessages([message(5, {
                    replyId: 9,
                    replyDeleted: true
                }), message(4, {
                    replyId: 2,
                    replyAuthorId: 7,
                    replyAuthorName: "max",
                    replyExcerpt: "Photo",
                    replyAttachment: "image"
                }), message(3, {
                    replyId: 2,
                    replyAuthorId: 7,
                    replyAuthorName: "<b>max</b>",
                    replyColor: "#7db7ff",
                    replyExcerpt: "<i>hello</i> 2"
                }), message(2, {
                    authorId: 7,
                    displayName: "max"
                })]);
        const view = chat({
            height: 700
        });
        const original = rowAt(view, 3);
        const answer = rowAt(view, 2);
        const pictured = rowAt(view, 1);
        const orphan = rowAt(view, 0);

        compare(child(original, "messageReply").visible, false);
        compare(child(original, "messageReply").height, 0);

        const line = child(answer, "messageReply");
        compare(line.visible, true);
        verify(line.mapToItem(answer, 0, line.height).y <= child(answer, "messageAuthor").mapToItem(answer, 0, 0).y, "above the header");
        verify(child(answer, "messageReplySpine").visible);
        compare(child(answer, "messageReplyAuthor").text, "<b>max</b>");
        compare(child(answer, "messageReplyAuthor").textFormat, Text.PlainText);
        verify(Qt.colorEqual(child(answer, "messageReplyAuthor").color, "#7db7ff"));
        compare(child(answer, "messageReplyText").text, "<i>hello</i> 2");
        compare(child(answer, "messageReplyText").textFormat, Text.PlainText);
        compare(child(answer, "messageReplyAvatar").visible, true);
        compare(child(answer, "messageReplyText").font.italic, false);

        compare(child(pictured, "messageReplyText").text, "Photo");
        compare(child(pictured, "messageReplyText").font.italic, true);

        compare(child(orphan, "messageReplyText").text, "Original message was deleted");
        compare(child(orphan, "messageReplyAuthor").visible, false);
        compare(child(orphan, "messageReplyAvatar").visible, false);
        mouseClick(child(orphan, "messageReplyText"));
        compare(calls("locate").length, 0, "a deleted original leads nowhere");

        mouseClick(child(answer, "messageReplyText"));
        compare(calls("locate"), [[2]]);
        tryVerify(() => child(original, "messageFlash").opacity > 0, 5000, "the original lights up");
        tryCompare(child(original, "messageFlash"), "opacity", 0, 3000);
        view.destroy();
    }
}
