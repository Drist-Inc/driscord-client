import QtQuick
import QtQuick.Controls.Basic
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "SecurityXss"

    readonly property QtObject messages: session.messages
    readonly property QtObject canary: NetworkCanary

    function settleAndFlush(item) {
        const target = item && item.window !== undefined ? item : testCase.Window.contentItem;
        waitForRendering(target);
        waitForRendering(target);
        verify(canary.flushNetworkBarrier(3000), "network canary barrier must complete cleanly");
    }

    function makeMessage(id, rawText, fields) {
        const html = uiTestHarness.formatMessageHtml(rawText);
        return Object.assign({
            id: id,
            authorId: 2,
            displayName: "alice",
            html: html,
            text: rawText,
            time: "Today at 14:02",
            missedCall: false
        }, fields ?? {});
    }

    // Positive control runs first to prove the loopback canary actually catches
    // outbound HTTP image fetches from Qt Quick rich text rendering.
    function test_00_positiveControlDetectsRichTextImageFetch() {
        verify(canary.listening, "loopback canary server must be listening");
        verify(canary.baseUrl.startsWith("http://127.0.0.1:"), "canary must bind strictly to 127.0.0.1");
        canary.reset();
        compare(canary.requestCount, 0);

        const controlPath = "/control.png";
        const probe = Qt.createQmlObject(
            'import QtQuick; Text { width: 200; height: 60; textFormat: Text.RichText }',
            testCase.Window.contentItem);
        try {
            probe.text = '<img src="' + canary.baseUrl + controlPath + '">';
            waitForRendering(probe);
            verify(canary.waitForRequests(1, 3000),
                   "positive control must trigger a real loopback HTTP fetch");
            verify(canary.requestCount >= 1);
            verify(canary.requestedPaths().indexOf(controlPath) !== -1,
                   "expected " + controlPath + " in " + JSON.stringify(canary.requestedPaths()));
        } finally {
            probe.destroy();
            uiTestHarness.flushDeferredDeletes();
        }

        canary.reset();
        compare(canary.requestCount, 0);
        compare(canary.requestedPaths().length, 0);
    }

    function test_01_messageRowAndRecycledDelegatesPreventXssAndFetches() {
        canary.reset();
        const base = canary.baseUrl;
        const imgPayload = '<img src="' + base + '/msg-img.png">';
        const jsLinkPayload = '<a href="javascript:alert(1)">click me</a>';
        const scriptPayload = '<script>alert(1)</script>';
        const entityPayload = '&lt;img src="' + base + '/msg-entity.png"&gt;';
        const evilName = '<img src="' + base + '/msg-author.png">EvilAuthor';
        const evilForward = '<img src="' + base + '/msg-forward.png">EvilForward';
        const evilReplyAuthor = '<img src="' + base + '/msg-reply-author.png">ReplyEvil';
        const evilReplyExcerpt = '<img src="' + base + '/msg-reply-excerpt.png">ReplyBody';
        const evilTag = '<img src="' + base + '/msg-tag.png">TAG';

        const rows = [];
        const payloads = [
            imgPayload,
            jsLinkPayload,
            scriptPayload,
            entityPayload,
            "plain benign message",
            imgPayload + " and " + jsLinkPayload
        ];
        for (let i = 0; i < 36; ++i) {
            const id = 100 - i;
            const raw = payloads[i % payloads.length] + " #" + id;
            rows.push(makeMessage(id, raw, {
                authorId: (i % 3) + 1,
                displayName: i % 2 === 0 ? evilName : "benign-" + i,
                forwardedAuthor: i % 4 === 0 ? evilForward : "",
                replyId: i % 5 === 0 ? 200 : -1,
                replyAuthorName: i % 5 === 0 ? evilReplyAuthor : "",
                replyExcerpt: i % 5 === 0 ? evilReplyExcerpt : "",
                serverTag: i % 3 === 0 ? evilTag : "",
                serverTagServerName: i % 3 === 0 ? evilName : ""
            }));
        }

        messages.place = App.Messages.Place.Channel;
        messages.channelId = 10;
        messages.title = '<img src="' + base + '/chat-header-title.png">general';
        messages.subtitle = '<img src="' + base + '/chat-header-sub.png">topic';
        messages.fillMessages(rows);

        const view = load("ChatView", {
            messages: messages,
            directory: directory,
            avatarTint: avatarTint,
            width: 760,
            height: 420,
            windowActive: true
        }, testCase.Window.contentItem);
        try {
            const list = child(view, "messageList");
            verify(list !== null);
            tryVerify(() => list.itemAtIndex(0) !== null);
            settleAndFlush(view);

            const firstRow = list.itemAtIndex(0);
            const author = child(firstRow, "messageAuthor");
            const body = child(firstRow, "messageBody");
            verify(author !== null);
            verify(body !== null);
            compare(author.textFormat, Text.PlainText);
            compare(author.text, evilName);
            const renderedText = body.getText(0, body.length);
            verify(renderedText.indexOf("<img src=") !== -1,
                   "raw img tag must render literally as plain text, got: " + renderedText);

            // Force ListView delegate recycling by scrolling across the full timeline and back.
            list.positionViewAtEnd();
            settleAndFlush(view);
            list.positionViewAtIndex(Math.floor(rows.length / 2), ListView.Center);
            settleAndFlush(view);
            list.positionViewAtBeginning();
            settleAndFlush(view);

            const recycledRow = list.itemAtIndex(0);
            verify(recycledRow !== null);
            const recycledBody = child(recycledRow, "messageBody");
            verify(recycledBody !== null);
            const recycledText = recycledBody.getText(0, recycledBody.length);
            verify(recycledText.indexOf("<img src=") !== -1,
                   "recycled delegate must still render raw img tag literally, got: " + recycledText);

            // Verify javascript: link payload does not produce an active clickable link.
            list.positionViewAtIndex(1, ListView.Beginning);
            settleAndFlush(view);
            const jsRow = list.itemAtIndex(1);
            verify(jsRow !== null);
            const jsBody = child(jsRow, "messageBody");
            verify(jsBody !== null);
            compare(jsBody.linkAt(4, jsBody.height / 2), "");
            verify(jsBody.getText(0, jsBody.length).indexOf("javascript:alert(1)") !== -1);

            // Also verify system messages (MessageRow.qml messageSystemNameProbe StyledText)
            // trigger 0 outbound fetches.
            messages.fillMessages([
                makeMessage(500, imgPayload + " joined the server", {
                    kind: "join",
                    displayName: evilName
                })
            ]);
            settleAndFlush(view);

            // Explicitly exercise MessageRow mobile mode (TextEdit.AutoText + <span> wrapper).
            const player = load("AttachmentPlayer");
            const mobileRow = load("MessageRow", {
                messages: messages,
                directory: directory,
                avatarTint: avatarTint,
                player: player,
                mobile: true,
                width: 360,
                id: 501,
                authorId: 2,
                displayName: evilName,
                forwardedAuthor: evilForward,
                avatarUrl: "",
                avatarFrame: "",
                displayNameStyle: "",
                displayNameFont: "",
                displayNameColor: "",
                roleColor: "",
                serverTag: evilTag,
                serverTagIcon: "",
                serverTagColor: "",
                serverTagServerName: evilName,
                html: uiTestHarness.formatMessageHtml(imgPayload + "\n" + jsLinkPayload),
                text: imgPayload + "\n" + jsLinkPayload,
                time: "Today at 14:02",
                clockTime: "14:02",
                day: "",
                firstUnread: false,
                grouped: false,
                edited: true,
                mine: false,
                sendState: "",
                pending: false,
                canEdit: false,
                canDelete: false,
                attachments: [],
                kind: "",
                missedCall: false,
                reactions: [],
                replyId: -1,
                replyAuthorId: -1,
                replyAuthorName: "",
                replyAvatar: "",
                replyColor: "",
                replyExcerpt: "",
                replyAttachment: "",
                replyDeleted: false,
                replyKind: "",
                replyGif: "",
                threadRootId: -1,
                threadReplyCount: 0,
                threadUnread: false,
                linked: { url: "", kind: "", width: 0, height: 0 },
                channelLink: { serverId: -1, channelId: -1 },
                inviteCode: "",
                listMoving: false
            }, testCase.Window.contentItem);
            try {
                settleAndFlush(mobileRow);
                const mobileBody = child(mobileRow, "messageBody");
                verify(mobileBody !== null);
                compare(mobileBody.textFormat, TextEdit.AutoText);
                verify(mobileBody.getText(0, mobileBody.length).indexOf("<img src=") !== -1);
            } finally {
                mobileRow.destroy();
                player.destroy();
                uiTestHarness.flushDeferredDeletes();
            }

            compare(canary.requestCount, 0,
                    "MessageRow and recycled delegates must make 0 outbound fetches, saw: "
                    + JSON.stringify(canary.requestedPaths()));
        } finally {
            view.destroy();
            uiTestHarness.flushDeferredDeletes();
        }
    }

    function test_02_linkConfirmDialogRejectsUnsafeSchemesAndEscapesMarkup() {
        canary.reset();
        const base = canary.baseUrl;
        const dialog = load("LinkConfirmDialog", {
            messages: messages
        }, testCase.Window.contentItem);
        try {
            const unsafeLinks = [
                "javascript:alert(1)",
                "JAVASCRIPT:alert(1)",
                "file:///etc/passwd",
                "ftp://127.0.0.1/file",
                "data:text/html,<img src=\"" + base + "/data-link.png\">"
            ];
            for (const link of unsafeLinks) {
                dialog.openFor(link);
                compare(dialog.visible, false, "unsafe scheme must not open LinkConfirmDialog: " + link);
            }
            compare(messages.callsTo("openLink").length, 0);

            const evilUrl = base + '/<img src="' + base + '/link-img.png"><script>alert(1)</script>&amp;';
            dialog.openFor(evilUrl);
            tryCompare(dialog, "opened", true);
            settleAndFlush(testCase.Window.contentItem);

            const address = child(dialog, "linkAddress");
            const hostLabel = child(dialog, "linkHost");
            verify(address !== null);
            verify(hostLabel !== null);
            compare(hostLabel.textFormat, Text.PlainText);
            compare(address.text.indexOf("<img"), -1, "raw <img> must never appear in StyledText");
            compare(address.text.indexOf("<script"), -1, "raw <script> must never appear in StyledText");
            verify(address.text.indexOf("&lt;img") !== -1, "escaped img tag expected in: " + address.text);
            verify(address.text.indexOf("&lt;script&gt;") !== -1, "escaped script tag expected in: " + address.text);

            dialog.close();
            tryCompare(dialog, "visible", false);
            compare(canary.requestCount, 0,
                    "LinkConfirmDialog must make 0 outbound fetches, saw: "
                    + JSON.stringify(canary.requestedPaths()));
        } finally {
            dialog.destroy();
            uiTestHarness.flushDeferredDeletes();
        }
    }

    function test_03_updatePanelMarkdownPreventsRemoteFetchAndUnsafeLinks() {
        canary.reset();
        const base = canary.baseUrl;
        updateManager.releaseNotes = [
            {
                version: '1.2.3-<img src="' + base + '/update-ver.png">',
                channel: "stable",
                notes: [
                    "# Release Notes",
                    "![canary](" + base + "/update-md-img.png)",
                    "\\\\![bypass](" + base + "/update-md-backslash.png)",
                    "![ref][r]",
                    "![short]",
                    "[![nested](" + base + "/update-md-nested.png)](https://driscord.org)",
                    "![![double](" + base + "/update-md-double.png)](" + base + "/update-md-double2.png)",
                    '<img src="' + base + '/update-raw-img.png">',
                    '<IMG/src="' + base + '/update-raw-slash.png">',
                    "[evil-js](javascript:alert(1))",
                    "[evil-file](file:///etc/passwd)",
                    "[safe-link](https://driscord.org/releases)",
                    "",
                    "[r]: " + base + "/update-md-ref.png",
                    "[short]: " + base + "/update-md-short.png"
                ].join("\n\n")
            }
        ];

        const opened = [];
        const panel = load("UpdatePanel", {
            updateManager: updateManager,
            linkOpener: link => opened.push(link),
            width: 560
        }, testCase.Window.contentItem);
        try {
            const notesItem = child(panel, "updateNotes");
            const headingItem = child(panel, "updateNotesHeading");
            verify(notesItem !== null);
            verify(headingItem !== null);
            compare(headingItem.textFormat, Text.PlainText);
            settleAndFlush(panel);

            // Normal markdown formatting and ordinary code snippets stay untouched.
            compare(panel.sanitizeMarkdownNotes("## Changes\n\n- **one**\n- `two`"),
                    "## Changes\n\n- **one**\n- `two`");
            compare(panel.sanitizeMarkdownNotes("Fixed the loop condition `i < table.length`."),
                    "Fixed the loop condition `i < table.length`.");
            compare(panel.sanitizeMarkdownNotes("Fixed `i < img.width` and `std::vector<img>`."),
                    "Fixed `i < img.width` and `std::vector<img>`.");

            // Non-HTTP(S) schemes must be rejected by onLinkActivated; HTTP(S) allowed.
            const blockedLinks = [
                "javascript:alert(1)",
                "JAVASCRIPT:alert(1)",
                "file:///etc/passwd",
                "data:text/html,<h1>x</h1>",
                "ftp://example.com/file",
                "http://",
                "https://"
            ];
            for (const link of blockedLinks) {
                compare(panel.isAllowedNoteLink(link), false, "unsafe link must be rejected: " + link);
                notesItem.linkActivated(link);
            }
            compare(opened.length, 0, "unsafe links must never reach linkOpener");

            const allowedLink = "https://driscord.org/releases";
            verify(panel.isAllowedNoteLink(allowedLink));
            notesItem.linkActivated(allowedLink);
            compare(opened, [allowedLink]);

            compare(canary.requestCount, 0,
                    "UpdatePanel release notes must make 0 outbound image fetches, saw: "
                    + JSON.stringify(canary.requestedPaths()));
        } finally {
            panel.destroy();
            uiTestHarness.flushDeferredDeletes();
        }
    }

    function test_04_accountServerChannelAndControlLabelsPreventFetches() {
        canary.reset();
        const base = canary.baseUrl;
        const memberPayload = '<img src="' + base + '/label-member.png">Alice';
        const serverPayload = '<img src="' + base + '/label-server.png">Srv';
        const channelPayload = '<img src="' + base + '/label-channel.png">general';
        const selfPayload = '<img src="' + base + '/label-self.png">Me';
        const buttonPayload = '<img src="' + base + '/label-button.png">Click';
        const dialogPayload = '<img src="' + base + '/label-dialog.png">Title';
        const audioErrPayload = '<img src="' + base + '/label-audio-err.png">Mic failed';

        profile.displayName = selfPayload;
        profile.username = selfPayload;

        directory.servers = [
            { id: 1, name: serverPayload, iconUrl: "", selected: true }
        ];
        directory.selectedServerId = 1;
        messages.fillTextChannels([
            { id: 10, name: channelPayload, unread: false, selected: true }
        ]);
        audio.deviceError = audioErrPayload;

        const memberRow = load("MemberRow", {
            key: "u:9",
            label: memberPayload,
            avatarUrl: "",
            voice: App.VoiceMode.Active,
            streaming: false,
            camera: false,
            speaking: false,
            isYou: false,
            inCall: true,
            width: 240
        }, testCase.Window.contentItem);
        const serverColumn = load("ServerColumn", {
            directory: directory,
            width: 72,
            height: 360
        }, testCase.Window.contentItem);
        const channelList = load("ChannelList", {
            session: session,
            width: 240,
            height: 360
        }, testCase.Window.contentItem);
        const selfPanel = load("SelfPanel", {
            profile: profile,
            inCall: false,
            width: 240
        }, testCase.Window.contentItem);
        const button = load("DiscordButton", {
            text: buttonPayload,
            width: 200
        }, testCase.Window.contentItem);
        const dialog = load("DiscordDialog", {
            title: dialogPayload,
            preferredWidth: 360
        }, testCase.Window.contentItem);
        const audioPage = load("AudioSettingsPage", {
            width: 520,
            height: 400
        }, testCase.Window.contentItem);
        try {
            dialog.open();
            tryCompare(dialog, "opened", true);
            settleAndFlush(testCase.Window.contentItem);

            const memberNick = child(memberRow, "memberNickname");
            const audioErrorLabel = child(audioPage, "audioDeviceError");
            verify(memberNick !== null);
            verify(audioErrorLabel !== null);
            compare(memberNick.textFormat, Text.PlainText);
            compare(memberNick.text, memberPayload);
            compare(audioErrorLabel.textFormat, Text.PlainText);
            compare(audioErrorLabel.text, audioErrPayload);
            compare(button.contentItem.textFormat, Text.PlainText);
            compare(button.contentItem.text, buttonPayload);

            dialog.close();
            tryCompare(dialog, "visible", false);

            compare(canary.requestCount, 0,
                    "Account/server/channel/control labels must make 0 outbound fetches, saw: "
                    + JSON.stringify(canary.requestedPaths()));
        } finally {
            audioPage.destroy();
            dialog.destroy();
            button.destroy();
            selfPanel.destroy();
            channelList.destroy();
            serverColumn.destroy();
            memberRow.destroy();
            uiTestHarness.flushDeferredDeletes();
        }
    }

    function test_05_serverMembersChannelTooltipUsesPlainTextAndPreventsFetches() {
        canary.reset();
        const base = canary.baseUrl;
        const evilChannel = '<img src="' + base + '/member-channel-tooltip.png"><b>Voice</b>';
        directory.members = [
            {
                id: 1,
                displayName: "Alice",
                username: "alice",
                avatarUrl: "",
                isYou: false,
                status: "online",
                activity: {
                    voiceChannelId: 10,
                    streaming: false,
                    watching: false
                },
                inVoice: true,
                channelId: 10,
                channelName: evilChannel,
                section: "In voice"
            }
        ];

        const panel = load("ServerMembersPanel", {
            directory: directory,
            width: 240,
            height: 400
        }, testCase.Window.contentItem);
        try {
            const list = child(panel, "serverMembersList");
            tryVerify(() => list.itemAtIndex(0) !== null);
            const row = list.itemAtIndex(0);
            const detail = child(row, "serverMemberDetail");
            verify(detail !== null);
            compare(detail.text, evilChannel);
            compare(detail.textFormat, Text.PlainText);
            compare(findChild(detail, "serverMemberChannelTooltip"), null);

            mouseMove(detail, detail.width / 2, detail.height / 2);
            tryVerify(() => findChild(detail, "serverMemberChannelTooltip") !== null);
            const tip = child(detail, "serverMemberChannelTooltip");
            tryCompare(tip, "visible", true);
            compare(tip.text, evilChannel);
            compare(tip.contentItem.textFormat, Text.PlainText);
            compare(tip.contentItem.text, evilChannel);
            settleAndFlush(panel);

            mouseMove(testCase.Window.contentItem, 0, 0);
            tryVerify(() => findChild(detail, "serverMemberChannelTooltip") === null);

            compare(canary.requestCount, 0,
                    "ServerMembersPanel channel tooltip must make 0 outbound fetches, saw: "
                    + JSON.stringify(canary.requestedPaths()));
        } finally {
            panel.destroy();
            uiTestHarness.flushDeferredDeletes();
        }
    }
}
