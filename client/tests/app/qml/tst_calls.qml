import QtQuick
import QtQuick.Controls.Basic
import QtMultimedia
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "Calls"

    function overlayRowFor(object, key) {
        const viewport = visualChild(object, "overlayParticipantsViewport");
        if (!viewport)
            return null;
        for (let index = 0; index < viewport.count; ++index) {
            const row = viewport.itemAtIndex(index);
            if (row && row.index === index && row.key === key)
                return row;
        }
        return null;
    }

    function verifyNativeWheelMotion(item, flickable, x, y, label) {
        const minimumY = flickable.originY;
        const maximumY = minimumY + flickable.contentHeight - flickable.height;
        verify(maximumY > minimumY, label + " has a vertical scroll range");

        const moveAndSettle = delta => {
            const start = flickable.contentY;
            mouseWheel(item, x, y, 0, delta);
            let moved = false;
            tryVerify(() => moved = flickable.moving && Math.abs(flickable.contentY - start) > 1);
            tryVerify(() => !flickable.moving);
            if (Math.abs(delta) <= 120)
                verify(Math.abs(flickable.contentY - start) > 1,
                       label + " settles at a different position after wheel delta " + delta);
            verify(flickable.contentY >= minimumY - 1 && flickable.contentY <= maximumY + 1,
                   label + " settles within its scroll bounds");
        };

        flickable.contentY = minimumY + (maximumY - minimumY) / 2;
        moveAndSettle(120);
        moveAndSettle(-120);

        flickable.contentY = minimumY + 1;
        moveAndSettle(12000);
        flickable.contentY = maximumY - 1;
        moveAndSettle(-12000);
    }

    function test_voiceOverlayTracksSpeakersAndVoiceState() {
        overlaySettings.enabled = true;
        const started = connectedCall([
            { key: "p1", label: "<b>Bob</b>" },
            { key: "p2", label: "Carol", voice: App.VoiceMode.Muted }
        ]);
        const overlay = load("VoiceOverlay", { call: started, shown: true });
        tryCompare(overlay, "participantCount", 3);
        tryCompare(overlay, "visible", true);
        compare(overlay.transientParent, null);
        verify((overlay.flags & Qt.WindowStaysOnTopHint) !== 0);
        verify((overlay.flags & Qt.WindowTransparentForInput) !== 0);
        verify((overlay.flags & Qt.WindowDoesNotAcceptFocus) !== 0);
        tryVerify(() => overlayRowFor(overlay.contentItem, "p1") !== null
            && overlayRowFor(overlay.contentItem, "p2") !== null);
        let bob = overlayRowFor(overlay.contentItem, "p1");
        const carol = overlayRowFor(overlay.contentItem, "p2");
        verify(bob !== null);
        verify(carol !== null);
        compare(child(bob, "overlayParticipantName").text, "<b>Bob</b>");
        compare(child(bob, "overlayParticipantName").textFormat, Text.PlainText);
        verify(child(bob, "overlayNameplate").width < overlay.width);
        compare(child(carol, "overlayMutedIcon").visible, true);
        compare(child(bob, "overlayStreamingIcon").visible, false);
        started.setRow({ key: "p1", camera: true });
        compare(child(bob, "overlayStreamingIcon").visible, false);
        started.setRow({ key: "p1", streaming: true, watching: false });
        tryCompare(child(bob, "overlayStreamingIcon"), "visible", true);
        compare(child(carol, "overlayStreamingIcon").visible, false);

        overlaySettings.onlySpeaking = true;
        tryCompare(overlay, "participantCount", 0);
        tryCompare(overlay, "visible", false);
        started.setSpeaking(["p1"]);
        tryCompare(overlay, "visible", true);
        tryCompare(overlay, "participantCount", 1);
        tryVerify(() => {
            const row = overlayRowFor(overlay.contentItem, "p1");
            return row !== null && row.index >= 0 && row.speaking;
        });
        bob = overlayRowFor(overlay.contentItem, "p1");
        compare(bob.speaking, true);
        compare(bob.visible, true);
        tryVerify(() => overlayRowFor(overlay.contentItem, "p2") === null);

        started.setRow({ key: "p1", voice: App.VoiceMode.Deafened });
        compare(child(bob, "overlayMutedIcon").visible, true);
        compare(child(bob, "overlayDeafenedIcon").visible, true);
        compare(child(bob, "overlayStreamingIcon").visible, true);
        started.setRow({ key: "p1", streaming: false });
        tryCompare(child(bob, "overlayStreamingIcon"), "visible", false);
        started.removeRow("p1");
        tryCompare(overlay, "participantCount", 0);
        tryCompare(overlay, "visible", false);

        overlaySettings.onlySpeaking = false;
        tryCompare(overlay, "visible", true);
        overlaySettings.enabled = false;
        tryCompare(overlay, "visible", false);
        overlaySettings.enabled = true;
        tryCompare(overlay, "visible", true);
        overlay.shown = false;
        tryCompare(overlay, "visible", false);
        overlay.shown = true;
        started.state = App.Call.Ended;
        tryCompare(overlay, "visible", false);
        overlay.destroy();
    }

    function test_voiceOverlayFitsTheWorkAreaAndCorners() {
        overlaySettings.enabled = true;
        const peers = [];
        for (let i = 0; i < 20; ++i)
            peers.push({ key: "peer" + i, label: "Participant " + i });
        const started = connectedCall(peers);
        const overlay = load("VoiceOverlay", { call: started, shown: true });
        overlay.area = Qt.rect(-1280, 40, 1280, 680);
        tryCompare(overlay, "participantCount", 21);
        verify(overlay.maxRows <= 8);
        verify(overlay.hiddenCount > 0);
        verify(overlay.height <= overlay.area.height - 2 * Theme.space16);
        verify(child(overlay, "overlayOverflow").visible);
        const corners = [App.OverlaySettings.TopLeft, App.OverlaySettings.TopRight,
                         App.OverlaySettings.BottomLeft, App.OverlaySettings.BottomRight];
        for (const corner of corners) {
            overlaySettings.corner = corner;
            const left = corner === App.OverlaySettings.TopLeft || corner === App.OverlaySettings.BottomLeft;
            const top = corner === App.OverlaySettings.TopLeft || corner === App.OverlaySettings.TopRight;
            tryCompare(overlay, "x", left ? -1280 + Theme.space16 : -overlay.width - Theme.space16);
            tryCompare(overlay, "y", top ? 40 + Theme.space16 : 720 - overlay.height - Theme.space16);
        }
        overlay.area = Qt.rect(-640, -480, 220, 180);
        tryVerify(() => overlay.width <= 188 && overlay.height <= 148);
        verify(overlay.maxRows < 8);
        verify(child(overlay, "overlayParticipantsViewport").height >= 0);
        overlay.destroy();
    }

    function test_voiceOverlayTracksLocalAndRemoteSpeakers() {
        overlaySettings.enabled = true;
        overlaySettings.onlySpeaking = true;
        const started = connectedCall([{ key: "p1", label: "Bob" }]);
        const overlay = load("VoiceOverlay", { call: started, shown: true });
        started.setRow({ key: "me", streaming: true });
        tryCompare(overlay, "participantCount", 0);
        tryCompare(overlay, "visible", false);

        for (const keys of [["me"], ["p1"], ["me", "p1"], ["p1"]]) {
            started.setSpeaking(keys);
            tryCompare(overlay, "participantCount", keys.length);
            tryCompare(overlay, "visible", true);
            tryVerify(() => overlay.hudHeight >= overlay.rowHeight);
            for (const key of keys) {
                tryVerify(() => {
                    const row = overlayRowFor(overlay.contentItem, key);
                    return row !== null && row.index >= 0 && row.speaking
                        && child(row, "overlayStreamingIcon").visible === (key === "me")
                        && row.visible && row.height >= overlay.rowHeight;
                });
            }
        }
        started.setSpeaking([]);
        tryCompare(overlay, "participantCount", 0);
        tryCompare(overlay, "visible", false);
        overlay.destroy();
    }

    function test_voiceOverlayKeepsSpeakersVisibleWithTinySavedViewport() {
        overlaySettings.enabled = true;
        overlaySettings.onlySpeaking = true;
        overlaySettings.viewportSize = Qt.size(1, 1);
        const started = connectedCall([{ key: "p1", label: "Bob" }]);
        const overlay = load("VoiceOverlay", { call: started, shown: true });
        for (const keys of [["me"], ["me", "p1"], ["p1"]]) {
            started.setSpeaking(keys);
            tryCompare(overlay, "participantCount", keys.length);
            tryCompare(overlay, "visible", true);
            tryVerify(() => {
                for (const key of keys) {
                    const row = overlayRowFor(overlay.contentItem, key);
                    if (row !== null && row.index >= 0 && row.speaking
                        && row.visible && row.height >= overlay.rowHeight)
                        return true;
                }
                return false;
            });
        }
        started.setSpeaking([]);
        tryCompare(overlay, "visible", false);
        overlay.destroy();
    }

    function test_voiceOverlayLoaderFollowsCallAndDisableSetting() {
        overlaySettings.enabled = true;
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 }, testCase.Window.contentItem);
        const loader = child(screen, "voiceOverlayLoader");
        compare(loader.active, false);
        const first = connectedCall([{ key: "p1", label: "Bob" }]);
        tryCompare(loader, "active", true);
        tryVerify(() => loader.item !== null);
        compare(loader.item.call, first);
        loader.item.shown = true;
        tryCompare(loader.item, "visible", true);
        overlaySettings.enabled = false;
        tryCompare(loader, "active", false);
        tryCompare(loader, "item", null);
        compare(session.call, first);
        overlaySettings.enabled = true;
        tryVerify(() => loader.item !== null);
        compare(loader.item.call, first);
        session.endCall();
        tryCompare(loader, "active", false);
        tryCompare(loader, "item", null);
        const second = connectedCall([{ key: "p2", label: "Carol" }]);
        tryVerify(() => loader.item !== null);
        compare(loader.item.call, second);
        screen.destroy();
    }

    function test_voiceOverlayEditorPreviewsWithoutEnablingOrJoining() {
        profile.displayName = "Alice";
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 }, testCase.Window.contentItem);
        const loader = child(screen, "voiceOverlayLoader");
        compare(overlaySettings.enabled, false);
        compare(loader.active, false);

        keybinds.triggered(App.Keybinds.ToggleOverlayEdit);
        tryVerify(() => loader.item !== null);
        const editor = loader.item;
        tryCompare(editor, "visible", true);
        compare(editor.call, null);
        compare(editor.previewName, "Alice");
        verify(child(editor, "overlayPreviewNameplate").visible);
        const dragSurface = child(editor, "overlayDragHandle");
        verify(dragSurface.visible);
        compare(dragSurface.x, 0);
        compare(dragSurface.y, 0);
        tryCompare(dragSurface, "width", editor.width);
        tryCompare(dragSurface, "height", editor.height);
        compare(dragSurface.cursorShape, Qt.OpenHandCursor);
        verify(child(editor, "overlayEditDoneButton").parent.z > dragSurface.z);
        compare(editor.flags & Qt.WindowTransparentForInput, 0);
        compare(editor.flags & Qt.WindowDoesNotAcceptFocus, 0);
        compare(overlaySettings.enabled, false);
        compare(session.call, null);
        compare(session.joinVoiceChannelCalls, 0);

        keybinds.triggered(App.Keybinds.ToggleOverlayEdit);
        tryCompare(loader, "active", false);
        tryCompare(loader, "item", null);
        compare(overlaySettings.enabled, false);

        keybinds.triggered(App.Keybinds.ToggleOverlayEdit);
        tryVerify(() => loader.item !== null);
        uiTestHarness.pressEscape(loader.item);
        tryCompare(overlaySettings, "editing", false);
        tryCompare(loader, "item", null);
        compare(overlaySettings.enabled, false);

        const started = connectedCall([{ key: "p1", label: "Bob" }]);
        keybinds.triggered(App.Keybinds.ToggleOverlayEdit);
        tryVerify(() => loader.item !== null);
        started.state = App.Call.Ended;
        tryCompare(overlaySettings, "editing", false);
        tryCompare(loader, "item", null);
        session.endCall();
        tryCompare(screen, "overlayCall", null);
        tryCompare(loader, "item", null);

        keybinds.triggered(App.Keybinds.ToggleOverlayEdit);
        tryVerify(() => loader.item !== null);
        screen.destroy();
        tryCompare(overlaySettings, "editing", false);
    }

    function test_voiceOverlayCommitsWindowMovementWithoutPlacementFeedback() {
        overlaySettings.enabled = true;
        overlaySettings.editing = true;
        const started = connectedCall([{ key: "p1", label: "Bob" }]);
        const overlay = load("VoiceOverlay", { call: started, shown: true });
        tryCompare(overlay, "visible", true);
        const initialX = overlay.x;
        const initialY = overlay.y;
        overlay.geometryInteraction = 1;
        overlay.x = initialX + 40;
        overlay.y = initialY + 30;
        tryCompare(overlay, "x", initialX + 40);
        tryCompare(overlay, "y", initialY + 30);
        compare(overlaySettings.position, Qt.point(0, 0));
        overlaySettings.interactionFinished(overlay);
        tryCompare(overlay, "dragging", false);
        verify(overlaySettings.position.x > 0);
        verify(overlaySettings.position.y > 0);

        const viewport = child(overlay, "overlayParticipantsViewport");
        const hudPosition = viewport.mapToGlobal(0, 0);
        child(overlay, "overlayEditDoneButton").clicked();
        tryCompare(overlaySettings, "editing", false);
        tryCompare(overlay, "visible", true);
        verify((overlay.flags & Qt.WindowTransparentForInput) !== 0);
        verify((overlay.flags & Qt.WindowDoesNotAcceptFocus) !== 0);
        tryVerify(() => Math.abs(viewport.mapToGlobal(0, 0).x - hudPosition.x) <= 1
            && Math.abs(viewport.mapToGlobal(0, 0).y - hudPosition.y) <= 1);
        overlay.destroy();
    }

    function test_voiceOverlayEditorRefreshesFromPreviewToCallRoster() {
        overlaySettings.onlySpeaking = true;
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 }, testCase.Window.contentItem);
        const loader = child(screen, "voiceOverlayLoader");
        overlaySettings.editing = true;
        tryVerify(() => loader.item !== null);
        compare(loader.item.call, null);
        verify(child(loader.item, "overlayPreviewNameplate").visible);

        const first = connectedCall([{ key: "p1", label: "Bob" }]);
        const editor = loader.item;
        compare(overlaySettings.editing, true);
        tryCompare(editor, "call", first);
        tryCompare(editor, "participantCount", 2);
        compare(child(editor, "overlayPreviewNameplate").visible, false);
        tryVerify(() => overlayRowFor(editor.contentItem, "p1") !== null);
        compare(overlayRowFor(editor.contentItem, "p1").speaking, false);
        first.setRow({ key: "p2", label: "Carol" });
        tryCompare(editor, "participantCount", 3);
        tryVerify(() => overlayRowFor(editor.contentItem, "p2") !== null);
        compare(overlaySettings.onlySpeaking, true);
        compare(overlaySettings.enabled, false);

        // MockSession emits an intermediate null when replacing a call.
        // Restore the pre-handoff observer state to deliver the atomic
        // replacement notification used by the real Session.
        const second = session.startCall(1, 11);
        second.state = App.Call.Connected;
        second.setRow({ key: "next", label: "Next room" });
        screen.overlayCall = first;
        overlaySettings.editing = true;
        first.state = App.Call.Ended;
        compare(overlaySettings.editing, true);
        session.callChanged();
        compare(overlaySettings.editing, true);
        tryCompare(loader.item, "call", second);
        tryCompare(loader.item, "participantCount", 1);
        tryVerify(() => overlayRowFor(loader.item.contentItem, "next") !== null);
        compare(overlayRowFor(loader.item.contentItem, "p1"), null);

        second.state = App.Call.Ended;
        tryCompare(overlaySettings, "editing", false);
        tryCompare(loader, "item", null);
        screen.destroy();
    }

    function test_voiceOverlayResizePersistsViewportAndKeepsTheNaturalHudAnchor() {
        overlaySettings.enabled = true;
        overlaySettings.corner = App.OverlaySettings.BottomRight;
        overlaySettings.editing = true;
        const peers = [];
        for (let i = 0; i < 12; ++i)
            peers.push({ key: "p" + i, label: "Participant " + i,
                voice: i === 0 ? App.VoiceMode.Muted : App.VoiceMode.Active });
        const started = connectedCall(peers);
        const overlay = load("VoiceOverlay", { call: started, shown: true });
        tryCompare(overlay, "visible", true);
        tryVerify(() => overlayRowFor(overlay.contentItem, "p0") !== null);
        const oldRows = overlay.maxRows;
        const oldWidth = overlay.width;
        const oldScale = overlay.rowScale;
        const avatar = child(overlayRowFor(overlay.contentItem, "p0"), "overlayParticipantAvatar");
        const nameplate = child(overlayRowFor(overlay.contentItem, "p0"), "overlayNameplate");
        const name = child(overlayRowFor(overlay.contentItem, "p0"), "overlayParticipantName");
        const mutedIcon = child(overlayRowFor(overlay.contentItem, "p0"), "overlayMutedIcon");
        compare(mutedIcon.visible, true);
        const targetWindowWidth = Math.min(overlay.maximumWidth, oldWidth + 80);
        const targetHudWidth = targetWindowWidth - 2 * overlay.framePadding;
        const targetScale = Math.max(1, Math.min(3, targetHudWidth / Theme.membersPanelWidth));
        const targetRowHeight = Math.round(Theme.controlHeightCompact * targetScale);
        const targetSpacing = Math.round(Theme.space4 * targetScale);
        const targetViewportHeight = 3 * (targetRowHeight + targetSpacing);
        verify(targetScale > oldScale);
        for (const edges of [Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge, Qt.BottomEdge,
            Qt.LeftEdge | Qt.TopEdge, Qt.RightEdge | Qt.TopEdge,
            Qt.LeftEdge | Qt.BottomEdge, Qt.RightEdge | Qt.BottomEdge])
            verify(child(overlay, "overlayResizeHandle" + edges).enabled);

        overlay.geometryInteraction = 2;
        overlay.width = targetWindowWidth;
        overlay.height = overlay.chromeHeight + targetViewportHeight;
        overlaySettings.interactionFinished(overlay);
        verify(overlay.maxRows < oldRows);
        compare(overlaySettings.viewportSize.width, targetHudWidth);
        compare(overlaySettings.viewportSize.height, targetViewportHeight);
        const savedSize = overlaySettings.viewportSize;
        const viewport = child(overlay, "overlayParticipantsViewport");
        tryCompare(overlay, "hudWidth", savedSize.width);
        tryCompare(overlay, "viewportHeight", savedSize.height);
        tryCompare(overlay, "rowScale", targetScale);
        tryCompare(overlay, "rowHeight", targetRowHeight);
        tryCompare(overlay, "rowSpacing", targetSpacing);
        tryCompare(overlay, "avatarSize", Math.round(Theme.space24 * targetScale));
        tryCompare(overlay, "captionSize", Math.round(Theme.fontCaption * targetScale));
        tryCompare(overlay, "iconSize", Math.round(Theme.space16 * targetScale));
        tryCompare(avatar, "width", Math.round(Theme.space24 * targetScale));
        tryCompare(nameplate, "height", Math.round(Theme.space24 * targetScale));
        tryVerify(() => name.font.pixelSize === Math.round(Theme.fontCaption * targetScale));
        tryCompare(mutedIcon, "size", Math.round(Theme.space16 * targetScale));
        verify(avatar.width > Theme.space24);
        verify(nameplate.height > Theme.space24);
        verify(name.font.pixelSize > Theme.fontCaption);
        verify(mutedIcon.size > Theme.space16);
        tryCompare(viewport, "width", savedSize.width);
        tryCompare(viewport, "height", 2 * (overlay.rowHeight + overlay.rowSpacing) - overlay.rowSpacing);
        const hudPosition = viewport.mapToGlobal(0, 0);
        child(overlay, "overlayEditDoneButton").clicked();
        tryCompare(overlaySettings, "editing", false);
        tryVerify(() => Math.abs(viewport.mapToGlobal(0, 0).x - hudPosition.x) <= 1
            && Math.abs(viewport.mapToGlobal(0, 0).y - hudPosition.y) <= 1);
        verify(overlay.height <= savedSize.height);
        compare(overlaySettings.viewportSize, savedSize);
        overlaySettings.editing = true;
        tryCompare(overlay, "height", savedSize.height + overlay.chromeHeight);
        overlay.area = Qt.rect(-640, -480, 220, 180);
        tryVerify(() => overlay.width <= overlay.maximumWidth && overlay.height <= overlay.maximumHeight);
        verify(overlay.x >= overlay.area.x && overlay.y >= overlay.area.y);
        overlaySettings.editing = false;
        overlay.destroy();
    }

    function sessionCall() {
        return call ?? session.startCall(1, 10);
    }

    function streamPreview(properties) {
        return load("StreamPreview", Object.assign({
            call: sessionCall(),
            anchorItem: testCase,
            key: "p1",
            label: "Bob",
            avatarUrl: "",
            isYou: false
        }, properties ?? {}), testCase.Window.contentItem);
    }

    function memberRowFor(object, key) {
        if (object.objectName === "memberRow" && object.key === key)
            return object;
        for (const item of object.children) {
            const row = memberRowFor(item, key);
            if (row)
                return row;
        }
        return null;
    }

    Component {
        id: slowPreviewEnter
        Transition {
            NumberAnimation {
                property: "opacity"
                from: 0
                to: 1
                duration: 1000
            }
        }
    }

    function test_streamPreviewRequestsFramesWhileOpening_data() {
        return [
            {
                tag: "joined",
                inCall: true
            },
            {
                tag: "otherRoom",
                inCall: false
            }
        ];
    }

    function test_streamPreviewRequestsFramesWhileOpening(data) {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        const transition = createTemporaryObject(slowPreviewEnter, testCase);
        const preview = streamPreview({
            inCall: data.inCall,
            channelId: 11,
            enter: transition
        });
        tryCompare(preview, "visible", true);
        compare(preview.opened, false);
        verify(preview.previewActive);
        verify(preview.framesRequested);
        compare(videoSinks.sinkCount("preview:p1"), 1);
        if (data.inCall) {
            compare(started.streamPreview(preview), "p1");
            compare(session.roomStreamPreviewCount(), 0);
        } else {
            compare(session.roomStreamPreview(preview), "p1");
            compare(started.streamPreviewCount(), 0);
        }
        preview.close();
        compare(started.streamPreviewCount(), 0);
        compare(session.roomStreamPreviewCount(), 0);
        compare(videoSinks.sinkCount("preview:p1"), 0);
        preview.destroy();
    }

    function test_streamPreviewIsSilentAndReleasesItsSubscription() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        const preview = streamPreview();
        tryCompare(preview, "opened", true);
        tryCompare(preview, "previewActive", true);
        compare(started.streamPreview(preview), "p1");
        compare(started.row("p1").watching, false);
        compare(started.joinStreamCalls, 0);
        compare(started.focusKey, "");
        compare(videoSinks.sinkCount("preview:p1"), 1);
        compare(videoSinks.sinkCount("p1"), 0);
        compare(Object.keys(started.tileViewport(preview)).length, 0);

        verify(videoSinks.pushFrame("preview:p1", 320, 180, 100));
        tryCompare(preview, "hasFrame", true);
        const video = child(preview, "streamPreviewVideo");
        tryCompare(video, "videoSize", Qt.size(320, 180));
        verify(videoSinks.pushFrame("preview:p1", 640, 360, 200));
        tryCompare(video, "videoSize", Qt.size(640, 360));

        preview.close();
        tryCompare(preview, "visible", false);
        compare(started.streamPreviewCount(), 0);
        compare(videoSinks.sinkCount("preview:p1"), 0);
        compare(Object.keys(started.tileViewport(preview)).length, 0);
        compare(started.leaveStreamCalls, 0);
        preview.destroy();
    }

    function test_streamPreviewPreservesTheStreamAlreadyBeingWatched() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true,
                watching: true
            }
        ]);
        const preview = streamPreview();
        tryCompare(preview, "opened", true);
        compare(started.streamPreviewCount(), 1);
        preview.destroy();
        tryVerify(() => started.streamPreviewCount() === 0);
        compare(started.row("p1").watching, true);
        compare(started.leaveStreamCalls, 0);
        compare(videoSinks.sinkCount("p1"), 0);
    }

    function test_streamPreviewReleasesFramesWhileReconnecting() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        const preview = streamPreview();
        tryCompare(preview, "opened", true);
        verify(videoSinks.pushFrame("preview:p1", 640, 360));
        tryCompare(preview, "hasFrame", true);
        started.state = App.Call.Reconnecting;
        tryCompare(preview, "previewActive", false);
        compare(started.streamPreviewCount(), 0);
        compare(videoSinks.sinkCount("preview:p1"), 0);
        compare(preview.hasFrame, false);
        started.state = App.Call.Connected;
        tryCompare(preview, "previewActive", true);
        compare(started.streamPreview(preview), "p1");
        preview.destroy();
        tryVerify(() => started.streamPreviewCount() === 0);
    }

    function test_streamPreviewStopsRequestsWhenNoThumbnailArrives() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        const preview = streamPreview();
        tryCompare(preview, "opened", true);
        child(preview, "previewFirstFrameTimeout").interval = 20;
        tryCompare(preview, "timedOut", true);
        compare(preview.framesRequested, false);
        compare(started.streamPreviewCount(), 0);
        const button = child(preview, "previewWatchButton");
        compare(button.enabled, true);
        mouseClick(button);
        tryCompare(started, "joinStreamCalls", 1);
        preview.destroy();
        tryVerify(() => videoSinks.sinkCount("preview:p1") === 0);
    }

    function test_streamPreviewUpdatesRenderedFrames() {
        if (testCase.GraphicsInfo.api === GraphicsInfo.Software)
            skip("VideoOutput pixel checks need the RHI renderer");
        connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        const preview = streamPreview();
        try {
            tryCompare(preview, "opened", true);
            const video = child(preview, "streamPreviewVideo");
            for (const color of [Theme.green, Theme.red]) {
                verify(videoSinks.pushBgraFrame("preview:p1", 320, 180, color));
                tryCompare(video, "visible", true);
                tryVerify(() => {
                    const image = grabImage(video);
                    const x = image.width / 2;
                    const y = image.height / 2;
                    return Math.abs(image.red(x, y) - Math.round(color.r * 255)) <= 1 && Math.abs(image.green(x, y) - Math.round(color.g * 255)) <= 1 && Math.abs(image.blue(x, y) - Math.round(color.b * 255)) <= 1;
                });
            }
        } finally {
            preview.destroy();
        }
    }

    function test_streamPreviewFramesStaySeparateFromNormalViewing() {
        connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true,
                watching: true
            }
        ]);
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            sinkId: "p1"
        }, testCase.Window.contentItem);
        const preview = streamPreview();
        try {
            tryCompare(preview, "opened", true);
            verify(videoSinks.pushFrame("p1", 1920, 1080));
            const mainVideo = child(tile, "tileVideo");
            tryCompare(mainVideo, "videoSize", Qt.size(1920, 1080));
            verify(videoSinks.pushFrame("preview:p1", 640, 360));
            const thumbnailVideo = child(preview, "streamPreviewVideo");
            tryCompare(thumbnailVideo, "videoSize", Qt.size(640, 360));
            compare(mainVideo.videoSize, Qt.size(1920, 1080));
            preview.close();
            tryCompare(preview, "visible", false);
            compare(mainVideo.videoSize, Qt.size(1920, 1080));
        } finally {
            preview.destroy();
            tile.destroy();
        }
    }

    function test_streamPreviewWatchButtonOpensNormalViewing() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        const preview = streamPreview();
        tryCompare(preview, "opened", true);
        mouseClick(child(preview, "previewWatchButton"));
        tryCompare(started, "joinStreamCalls", 1);
        compare(started.focusKey, "p1");
        compare(started.row("p1").watching, true);
        tryCompare(preview, "visible", false);
        compare(started.streamPreviewCount(), 0);
        preview.destroy();
    }

    function test_sidebarStreamPreviewWatchOpensTheMainCallStage() {
        const started = connectedCall([{ key: "p1", label: "Bob", streaming: true }]);
        directory.voiceChannels = [{ id: 10, name: "Lounge" }];
        directory.selectedServerId = 1;
        session.content = App.Session.Content.ServerHome;
        const screen = load("MainScreen", { session: session, width: 1100, height: 700 },
                            testCase.Window.contentItem);
        try {
            const panel = child(screen, "contentPanel");
            const callLoader = child(panel, "activeCallViewLoader");
            tryCompare(callLoader, "active", true);
            compare(callLoader.visible, false);

            const row = memberRowFor(screen, "p1");
            verify(row !== null);
            mouseMove(row, row.width / 2, row.height / 2);
            const previewLoader = child(screen, "streamPreviewLoader");
            tryCompare(previewLoader, "active", true);
            const preview = previewLoader.item;
            tryCompare(preview, "opened", true);
            mouseClick(child(preview, "previewWatchButton"));

            compare(session.showCallChannelCalls, 1);
            compare(session.content, App.Session.Content.VoiceChannel);
            tryCompare(callLoader, "visible", true);
            tryCompare(started, "focusKey", "p1");
            tryCompare(started, "joinStreamCalls", 1);
            compare(started.row("p1").watching, true);
            const stage = child(panel, "callStage");
            tryCompare(stage, "stripShown", true);
            verify(stage.focusedTile !== null);
            compare(stage.focusedTile.kind, App.TileKind.Stream);
            compare(stage.focusedTile.key, "p1");
            compare(stage.focusedTile.parent, stage);
            compare(panel.view.fullscreen, false);
            compare(child(panel, "callFullscreenWindow").visible, false);
            tryCompare(previewLoader, "active", false);
        } finally {
            screen.destroy();
        }
    }

    function test_streamPreviewWatchButtonKeepsTheFocusedStreamOpen() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        started.toggleFocus(App.TileKind.Stream, "p1");
        tryCompare(started, "joinStreamCalls", 1);
        const preview = streamPreview();
        tryCompare(preview, "opened", true);
        mouseClick(child(preview, "previewWatchButton"));
        compare(started.focusKey, "p1");
        compare(started.joinStreamCalls, 1);
        compare(started.row("p1").watching, true);
        preview.destroy();
    }

    function test_streamPreviewWatchButtonSwitchesFromTheSameUsersCamera() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true,
                camera: true
            }
        ]);
        started.toggleFocus(App.TileKind.Participant, "p1");
        compare(started.joinStreamCalls, 0);
        const preview = streamPreview();
        tryCompare(preview, "opened", true);
        mouseClick(child(preview, "previewWatchButton"));
        tryCompare(started, "joinStreamCalls", 1);
        compare(started.focusKey, "p1");
        compare(started.row("p1").watching, true);
        preview.destroy();
    }

    function test_streamPreviewOfYourOwnScreenRequestsBoundedFrames() {
        connectedCall([]);
        const preview = streamPreview({
            key: "me",
            label: "Alice",
            isYou: true
        });
        tryCompare(preview, "opened", true);
        compare(call.streamPreview(preview), "me");
        compare(media.previewEnabled, false);
        compare(videoSinks.sinkCount("preview:me"), 1);
        compare(videoSinks.sinkCount("me"), 0);
        verify(videoSinks.pushFrame("preview:me", 640, 360));
        tryCompare(preview, "hasFrame", true);
        preview.destroy();
        tryVerify(() => videoSinks.sinkCount("preview:me") === 0);
        tryVerify(() => call.streamPreviewCount() === 0);
    }

    function test_streamPreviewDisabledDynamicModeRetainsOneFrame() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        media.dynamicStreamPreviewDisabled = true;
        const preview = streamPreview();
        tryCompare(preview, "opened", true);
        compare(started.streamPreview(preview), "p1");
        verify(videoSinks.pushBgraFrame("preview:p1", 640, 360, Theme.green));
        tryCompare(preview, "hasFrame", true);
        tryVerify(() => started.streamPreviewCount() === 0);
        compare(videoSinks.sinkCount("preview:p1"), 1);
        const video = child(preview, "streamPreviewVideo");
        compare(video.videoSize, Qt.size(640, 360));
        media.dynamicStreamPreviewDisabled = false;
        tryVerify(() => started.streamPreview(preview) === "p1");
        media.dynamicStreamPreviewDisabled = true;
        tryVerify(() => started.streamPreviewCount() === 0);
        compare(preview.hasFrame, true);
        preview.destroy();
        tryVerify(() => videoSinks.sinkCount("preview:p1") === 0);
    }

    function test_memberHoverOpensStreamPreviewAndKeepsItReachable() {
        const started = connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ]);
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        const list = load("ChannelList", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const members = [];
        const collect = item => {
            if (item.objectName === "memberRow")
                members.push(item);
            for (const childItem of item.children)
                collect(childItem);
        };
        collect(list);
        const row = members.find(item => item.key === "p1");
        verify(row !== undefined);
        const loader = child(list, "streamPreviewLoader");
        mouseMove(row, row.width / 2, row.height / 2);
        wait(100);
        compare(loader.active, false);
        compare(started.streamPreview(list), "p1");
        mouseMove(list, 100, list.height - 24);
        wait(50);
        compare(started.streamPreviewCount(), 0);
        mouseMove(row, row.width / 2, row.height / 2);
        tryCompare(loader, "active", true);
        const preview = loader.item;
        tryCompare(preview, "opened", true);
        compare(started.streamPreview(preview), "p1");
        compare(started.streamPreview(list), "");
        compare(started.streamPreviewCount(), 1);

        mouseMove(child(preview, "streamPreviewFrame"), 30, 30);
        wait(250);
        verify(loader.active);
        compare(started.streamPreview(preview), "p1");
        started.setRow({
            key: "p1",
            streaming: false
        });
        tryCompare(loader, "active", false);
        compare(started.streamPreviewCount(), 0);
        compare(videoSinks.sinkCount("p1"), 0);
        list.destroy();
    }

    function test_memberProfileSuppressesHoverPreviewAndRestoresItAfterClosing_data() {
        return [
            {
                tag: "pending-joined",
                inCall: true,
                alreadyOpen: false
            },
            {
                tag: "open-joined",
                inCall: true,
                alreadyOpen: true
            },
            {
                tag: "pending-other-room",
                inCall: false,
                alreadyOpen: false
            },
            {
                tag: "open-other-room",
                inCall: false,
                alreadyOpen: true
            }
        ];
    }

    function test_memberProfileSuppressesHoverPreviewAndRestoresItAfterClosing(data) {
        directory.servers = [
            {
                id: 1,
                name: "Team"
            }
        ];
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        directory.memberProfiles = {
            "9": {
                id: 9,
                displayName: "Bob",
                username: "bob",
                avatarUrl: "",
                status: "online",
                isYou: false,
                rolesSupported: false,
                inVoice: true,
                channelId: 10,
                channelName: "Lounge",
                peerKey: "u:9",
                roles: [],
                assignableRoles: [],
                activity: {
                    voiceChannelId: 10,
                    streaming: true,
                    watching: false
                }
            }
        };
        const started = data.inCall ? connectedCall([
            {
                key: "u:9",
                label: "Bob",
                streaming: true
            },
            {
                key: "u:10",
                label: "Carol",
                streaming: true
            }
        ]) : null;
        if (!data.inCall)
            session.setRooms({
                "10": {
                    members: [
                        {
                            id: "u:9",
                            label: "Bob",
                            avatarUrl: "",
                            streaming: true
                        },
                        {
                            id: "u:10",
                            label: "Carol",
                            avatarUrl: "",
                            streaming: true
                        }
                    ]
                }
            });
        const screen = load("MainScreen", {
            session: session,
            width: 1100,
            height: 700
        }, testCase.Window.contentItem);
        const requests = () => data.inCall ? started.streamPreviewCount() : session.roomStreamPreviewCount();
        try {
            const row = memberRowFor(screen, "u:9");
            const otherRow = memberRowFor(screen, "u:10");
            verify(row !== null);
            verify(otherRow !== null);
            const loader = child(screen, "streamPreviewLoader");
            mouseMove(row, row.width / 2, row.height / 2);
            if (data.alreadyOpen) {
                tryCompare(loader, "active", true);
                tryCompare(loader.item, "opened", true);
            } else {
                wait(100);
                compare(loader.active, false);
            }
            compare(requests(), 1);
            mouseClick(row, row.width / 2, row.height / 2);
            const profilePopup = child(screen, "serverMemberDialog");
            tryCompare(profilePopup, "opened", true);
            compare(profilePopup.userId, 9);
            tryCompare(loader, "active", false);
            tryVerify(() => requests() === 0);
            tryVerify(() => videoSinks.sinkCount("preview:u:9") === 0);
            mouseMove(otherRow, otherRow.width / 2, otherRow.height / 2);
            compare(otherRow.streamPreviewEnabled, false);
            compare(otherRow.streamHovered, false);
            wait(450);
            compare(profilePopup.visible, true);
            compare(loader.active, false);
            compare(requests(), 0);
            compare(videoSinks.sinkCount("preview:u:9"), 0);
            compare(videoSinks.sinkCount("preview:u:10"), 0);
            mouseMove(screen, screen.width - 24, screen.height - 24);
            child(profilePopup, "closeMemberProfileButton").clicked();
            tryCompare(profilePopup, "visible", false);
            compare(requests(), 0);
            compare(videoSinks.sinkCount("preview:u:9"), 0);
            mouseMove(screen, screen.width - 24, screen.height - 24);
            mouseMove(row, row.width / 2, row.height / 2);
            tryCompare(loader, "active", true);
            tryCompare(loader.item, "opened", true);
            compare(data.inCall ? started.streamPreview(loader.item) : session.roomStreamPreview(loader.item), "u:9");
            compare(requests(), 1);
            tryVerify(() => videoSinks.sinkCount("preview:u:9") === 1);
        } finally {
            screen.destroy();
        }
        tryVerify(() => requests() === 0);
        tryVerify(() => videoSinks.sinkCount("preview:u:9") === 0);
    }

    function test_memberContextMenuSuppressesHoverPreviewAndRestoresItAfterClosing_data() {
        return [
            {
                tag: "pending",
                alreadyOpen: false
            },
            {
                tag: "open",
                alreadyOpen: true
            }
        ];
    }

    function test_memberContextMenuSuppressesHoverPreviewAndRestoresItAfterClosing(data) {
        const started = connectedCall([
            {
                key: "u:9",
                label: "Bob",
                streaming: true
            }
        ]);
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
        try {
            const row = memberRowFor(sidebar, "u:9");
            verify(row !== null);
            const loader = child(sidebar, "streamPreviewLoader");
            const menu = child(sidebar, "participantMenu");
            mouseMove(row, row.width / 2, row.height / 2);
            if (data.alreadyOpen) {
                tryCompare(loader, "active", true);
                tryCompare(loader.item, "opened", true);
            } else {
                wait(100);
                compare(loader.active, false);
            }
            compare(started.streamPreviewCount(), 1);
            mouseClick(row, row.width / 2, row.height / 2, Qt.RightButton);
            tryCompare(menu, "opened", true);
            tryCompare(loader, "active", false);
            compare(started.streamPreviewCount(), 0);
            compare(videoSinks.sinkCount("preview:u:9"), 0);
            mouseMove(row, row.width / 2, row.height / 2);
            wait(450);
            compare(menu.visible, true);
            compare(loader.active, false);
            compare(started.streamPreviewCount(), 0);
            menu.close();
            tryCompare(menu, "visible", false);
            mouseMove(testCase.Window.contentItem, 500, 500);
            mouseMove(row, row.width / 2, row.height / 2);
            tryCompare(loader, "active", true);
            tryCompare(loader.item, "opened", true);
            compare(started.streamPreview(loader.item), "u:9");
            compare(started.streamPreviewCount(), 1);
        } finally {
            sidebar.destroy();
        }
        tryVerify(() => started.streamPreviewCount() === 0);
        tryVerify(() => videoSinks.sinkCount("preview:u:9") === 0);
    }

    function test_unjoinedStreamShowsTheRoomJoinAction() {
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        session.setRooms({
            "10": {
                members: [
                    {
                        id: "p1",
                        label: "Bob",
                        avatarUrl: "",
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
        const row = child(list, "memberRow");
        mouseMove(row, row.width / 2, row.height / 2);
        const loader = child(list, "streamPreviewLoader");
        wait(100);
        compare(loader.active, false);
        compare(session.roomStreamPreview(list), "p1");
        mouseMove(list, 100, list.height - 24);
        wait(50);
        compare(session.roomStreamPreviewCount(), 0);
        mouseMove(row, row.width / 2, row.height / 2);
        tryCompare(loader, "active", true);
        tryCompare(loader.item, "opened", true);
        compare(loader.item.previewActive, true);
        compare(session.roomStreamPreview(loader.item), "p1");
        compare(session.roomStreamPreview(list), "");
        compare(session.roomStreamPreviewCount(), 1);
        compare(session.roomPreviewChannelId(), 10);
        compare(videoSinks.sinkCount("preview:p1"), 1);
        compare(videoSinks.sinkCount("p1"), 0);
        compare(session.joinVoiceChannelCalls, 0);
        verify(videoSinks.pushFrame("preview:p1", 640, 360));
        tryCompare(loader.item, "hasFrame", true);
        mouseMove(child(loader.item, "streamPreviewFrame"), 30, 30);
        wait(250);
        verify(loader.active);
        compare(session.roomStreamPreview(loader.item), "p1");
        const button = child(loader.item, "previewWatchButton");
        compare(button.text, "Войти в комнату");
        mouseClick(button);
        compare(session.joinVoiceChannelCalls, 1);
        compare(session.lastJoinedServerId, 1);
        compare(session.lastJoinedChannelId, 10);
        compare(session.roomStreamPreviewCount(), 0);
        list.destroy();
    }

    function test_voiceChannelChatButtonOpensWithoutJoining() {
        directory.voiceChannels = [{ id: 10, name: "Lounge" }];
        directory.selectedServerId = 1;
        const list = load("ChannelList", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const row = child(list, "voiceChannelRow");
        const button = child(row, "voiceChannelChatButton");
        mouseMove(list, 100, list.height - 24);
        tryCompare(button, "width", 0);
        mouseMove(row, row.width / 2, row.height / 2);
        tryCompare(button, "width", Theme.space24);
        mouseClick(button);
        compare(session.voiceChannelChatOpen, true);
        compare(directory.selectedChannelId, 10);
        const open = session.messages.calls.find(entry => entry.name === "openChannel");
        verify(open !== undefined);
        compare(open.args, [1, 10]);
        compare(session.joinVoiceChannelCalls, 0);

        session.closeVoiceChannelChat();
        mouseMove(list, 100, list.height - 24);
        verify(button.activeFocusOnTab);
        list.forceActiveFocus(Qt.OtherFocusReason);
        keyClick(Qt.Key_Tab);
        tryCompare(button, "activeFocus", true);
        tryCompare(button, "width", Theme.space24);
        keyClick(Qt.Key_Space);
        compare(session.voiceChannelChatOpen, true);
        compare(session.joinVoiceChannelCalls, 0);
        list.destroy();
    }

    function test_ownMemberWaitsForPopupBeforeRequestingPreview() {
        const started = connectedCall([]);
        started.setRow({
            key: "me",
            streaming: true
        });
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        const list = load("ChannelList", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const row = child(list, "memberRow");
        const loader = child(list, "streamPreviewLoader");
        mouseMove(row, row.width / 2, row.height / 2);
        wait(100);
        compare(loader.active, false);
        compare(started.streamPreviewCount(), 0);
        tryCompare(loader, "active", true);
        tryCompare(loader.item, "opened", true);
        compare(started.streamPreview(loader.item), "me");
        compare(started.streamPreviewCount(), 1);
        list.destroy();
        tryVerify(() => started.streamPreviewCount() === 0);
    }

    function test_prefetchStopsWhenTheChannelListIsGone_data() {
        return [
            {
                tag: "joined",
                inCall: true
            },
            {
                tag: "otherRoom",
                inCall: false
            }
        ];
    }

    function test_prefetchStopsWhenTheChannelListIsGone(data) {
        const started = data.inCall ? session.startCall(1, 10) : null;
        if (started) {
            started.state = App.Call.Connected;
            started.setRow({
                key: "p1",
                label: "Bob",
                streaming: true
            });
        } else {
            session.setRooms({
                "10": {
                    members: [
                        {
                            id: "p1",
                            label: "Bob",
                            avatarUrl: "",
                            streaming: true
                        }
                    ]
                }
            });
        }
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.selectedServerId = 1;
        const list = load("ChannelList", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        const row = child(list, "memberRow");
        const loader = child(list, "streamPreviewLoader");
        const requests = () => started ? started.streamPreviewCount() : session.roomStreamPreviewCount();
        mouseMove(row, row.width / 2, row.height / 2);
        wait(100);
        compare(loader.active, false);
        compare(requests(), 1);
        directory.selectedChannelId = 11;
        compare(requests(), 0);
        mouseMove(list, 100, list.height - 24);
        mouseMove(row, row.width / 2, row.height / 2);
        wait(100);
        compare(requests(), 1);
        list.destroy();
        tryVerify(() => requests() === 0);
    }

    function test_otherRoomPreviewKeepsCurrentCallAndRetainsStaticFrame() {
        const started = connectedCall([
            {
                key: "p2",
                label: "Jane",
                streaming: true,
                watching: true
            }
        ]);
        const preview = streamPreview({
            inCall: false,
            channelId: 11,
            key: "p9"
        });
        tryCompare(preview, "opened", true);
        compare(session.roomStreamPreview(preview), "p9");
        compare(started.streamPreviewCount(), 0);
        compare(started.row("p2").watching, true);
        compare(session.joinVoiceChannelCalls, 0);
        compare(session.leaveCallCalls, 0);
        compare(videoSinks.sinkCount("p9"), 0);
        media.dynamicStreamPreviewDisabled = true;
        verify(videoSinks.pushBgraFrame("preview:p9", 640, 360, Theme.green));
        tryCompare(preview, "hasFrame", true);
        tryVerify(() => session.roomStreamPreviewCount() === 0);
        compare(videoSinks.sinkCount("preview:p9"), 1);
        media.dynamicStreamPreviewDisabled = false;
        tryVerify(() => session.roomStreamPreview(preview) === "p9");
        preview.destroy();
        tryVerify(() => session.roomStreamPreviewCount() === 0);
        tryVerify(() => videoSinks.sinkCount("preview:p9") === 0);
        compare(session.call, started);
        compare(started.row("p2").watching, true);
    }

    function test_otherRoomPreviewStopsDemandOnTimeout() {
        const preview = streamPreview({
            call: null,
            inCall: false,
            channelId: 11,
            key: "p9"
        });
        tryCompare(preview, "opened", true);
        compare(session.roomStreamPreview(preview), "p9");
        child(preview, "previewFirstFrameTimeout").interval = 20;
        tryCompare(preview, "timedOut", true);
        compare(session.roomStreamPreviewCount(), 0);
        compare(session.joinVoiceChannelCalls, 0);
        compare(child(preview, "previewWatchButton").enabled, true);
        preview.destroy();
    }

    function mediaTile(properties, parentObject) {
        return load("MediaTile", Object.assign({
            call: sessionCall(),
            width: 320,
            height: 180,
            kind: App.TileKind.Participant,
            key: "p1",
            label: "Bob",
            avatarUrl: "",
            isYou: false,
            speaking: false,
            camera: false,
            sinkId: "",
            screenPaused: false,
            cameraPaused: false,
            voice: App.VoiceMode.Active,
            viewers: []
        }, properties ?? {}), parentObject);
    }

    function openMenu(tile) {
        const menu = load("ParticipantMenu", {
            call: sessionCall()
        });
        menu.openAt(testCase, 10, 10, tile);
        tryCompare(menu, "opened", true);
        return menu;
    }

    function callPanel() {
        testCase.Window.window.requestActivate();
        tryCompare(testCase.Window.window, "active", true);
        return load("ContentPanel", {
            session: session,
            width: 1000,
            height: 600
        }, testCase.Window.contentItem);
    }

    function endStream(key) {
        call.setRow({
            key: key,
            streaming: false
        });
    }

    function physicalScreenSize() {
        return {
            width: Math.ceil(Screen.width * Screen.devicePixelRatio),
            height: Math.ceil(Screen.height * Screen.devicePixelRatio)
        };
    }

    function test_localPreviewOnlyCapturesForPresentedScreenTiles() {
        const window = Qt.createQmlObject("import QtQuick; Window { width: 640; height: 360; visible: true }", testCase);
        try {
            const tile = mediaTile({
                kind: App.TileKind.Stream,
                key: "me",
                isYou: true,
                sinkId: "me"
            }, window.contentItem);
            // Start before the first video frame arrives.
            tryCompare(media, "previewEnabled", true);
            compare(tile.hasFrame, false);
            tile.active = false;
            tryCompare(media, "previewEnabled", false);
            tile.active = true;
            tryCompare(media, "previewEnabled", true);
            tile.visible = false;
            tryCompare(media, "previewEnabled", false);
            tile.visible = true;
            tryCompare(media, "previewEnabled", true);
            tile.ended = true;
            tryCompare(media, "previewEnabled", false);
            tile.ended = false;
            tryCompare(media, "previewEnabled", true);
            window.visibility = Window.Minimized;
            tryCompare(media, "previewEnabled", false);
            window.visibility = Window.Windowed;
            tryCompare(media, "previewEnabled", true);
            tile.isYou = false;
            tryCompare(media, "previewEnabled", false);
            tile.isYou = true;
            tryCompare(media, "previewEnabled", true);
            tile.kind = App.TileKind.Participant;
            tryCompare(media, "previewEnabled", false);
            tile.kind = App.TileKind.Stream;
            tryCompare(media, "previewEnabled", true);
            tile.sinkId = "";
            tryCompare(media, "previewEnabled", false);
            tile.sinkId = "me";
            tryCompare(media, "previewEnabled", true);
            tile.destroy();
            tryCompare(media, "previewEnabled", false);
        } finally {
            window.destroy();
        }
    }

    function test_localPreviewRegistersBeforeRequestingItsFirstFrame() {
        const window = Qt.createQmlObject("import QtQuick; Window { width: 640; height: 360; visible: true }", testCase);
        let delivered = false;
        const deliverFirstFrame = function () {
            if (media.previewEnabled && !delivered) {
                delivered = true;
                videoSinks.pushBgraFrame("me", 640, 360, "#ff0000");
            }
        };
        media.previewChanged.connect(deliverFirstFrame);
        try {
            const tile = mediaTile({
                kind: App.TileKind.Stream,
                key: "me",
                isYou: true,
                sinkId: "me"
            }, window.contentItem);
            tryCompare(tile, "hasFrame", true);
        } finally {
            media.previewChanged.disconnect(deliverFirstFrame);
            window.destroy();
        }
    }

    function test_localPreviewStaysEnabledWhileAnotherWindowShowsIt() {
        const firstWindow = Qt.createQmlObject("import QtQuick; Window { width: 640; height: 360; visible: true }", testCase);
        const secondWindow = Qt.createQmlObject("import QtQuick; Window { width: 640; height: 360; visible: true }", testCase);
        try {
            const first = mediaTile({
                kind: App.TileKind.Stream,
                key: "me",
                isYou: true,
                sinkId: "me"
            }, firstWindow.contentItem);
            const second = mediaTile({
                kind: App.TileKind.Stream,
                key: "me",
                isYou: true,
                sinkId: "me"
            }, secondWindow.contentItem);
            tryCompare(media, "previewEnabled", true);
            firstWindow.visibility = Window.Minimized;
            compare(media.previewEnabled, true);
            second.destroy();
            tryCompare(media, "previewEnabled", false);
            firstWindow.visibility = Window.Windowed;
            tryCompare(media, "previewEnabled", true);
            first.destroy();
            tryCompare(media, "previewEnabled", false);
        } finally {
            firstWindow.destroy();
            secondWindow.destroy();
        }
    }

    function test_localPreviewUsesSourceResolutionOnlyWhileFullscreenIsPresented() {
        const firstWindow = Qt.createQmlObject("import QtQuick; Window { width: 640; height: 360; visible: true }", testCase);
        const secondWindow = Qt.createQmlObject("import QtQuick; Window { width: 640; height: 360; visible: true }", testCase);
        try {
            const first = mediaTile({
                kind: App.TileKind.Stream,
                key: "me",
                isYou: true,
                sinkId: "me"
            }, firstWindow.contentItem);
            tryCompare(media, "previewEnabled", true);
            compare(media.previewFullResolution, false);
            const second = mediaTile({
                kind: App.TileKind.Stream,
                key: "me",
                isYou: true,
                sinkId: "me",
                fullscreen: true
            }, secondWindow.contentItem);
            tryCompare(media, "previewFullResolution", true);
            // Fullscreen changes can request a new size without another visibility change.
            second.fullscreen = false;
            tryCompare(media, "previewFullResolution", false);
            second.fullscreen = true;
            tryCompare(media, "previewFullResolution", true);
            secondWindow.visibility = Window.Minimized;
            tryCompare(media, "previewFullResolution", false);
            compare(media.previewEnabled, true);
            secondWindow.visibility = Window.Windowed;
            tryCompare(media, "previewFullResolution", true);
            second.destroy();
            tryCompare(media, "previewFullResolution", false);
            compare(media.previewEnabled, true);
            first.fullscreen = true;
            tryCompare(media, "previewFullResolution", true);
            first.fullscreen = false;
            tryCompare(media, "previewFullResolution", false);
            first.destroy();
            tryCompare(media, "previewEnabled", false);
        } finally {
            firstWindow.destroy();
            secondWindow.destroy();
        }
    }

    function visibleNamed(item, name) {
        const found = [];
        const collect = each => {
            if (each.objectName === name && each.visible)
                found.push(each);
            for (let i = 0; i < each.children.length; ++i)
                collect(each.children[i]);
        };
        collect(item);
        return found;
    }

    function test_streamViewersAndPopOutShareARowBelowTheClassicTitle() {
        if (!Platform.supportsSeparateWindows)
            skip("Call pop-out requires native desktop windows");
        const saved = Theme.captureAppearanceState();
        connectedCall([{ key: "p1", label: "Bob" }], ["p1"]);
        const panel = callPanel();
        try {
            const popOut = child(panel, "callPopOutButton");
            const home = popOut.parent;
            call.toggleFocus(App.TileKind.Stream, "p1");
            const tile = child(panel, "expandedTile");
            const viewers = child(tile, "streamViewersButton");
            const bottom = child(tile, "tileControls");
            const title = child(tile, "classicStreamTitlebar");
            const mode = child(title, "classicCrtModeButton");
            for (const theme of ["light", "dark", "classic-98-graphite"]) {
                Theme.applyAppearance({}, theme === "light" ? "light" : "dark", theme);
                tryVerify(() => {
                    if (!viewers.visible || !popOut.visible || popOut.parent === home)
                        return false;
                    const left = viewers.mapToItem(tile, viewers.width, 0);
                    const right = popOut.mapToItem(tile, 0, 0);
                    const lowerEdge = bottom.mapToItem(tile, bottom.width, bottom.height);
                    return left.y === right.y && viewers.height === popOut.height
                        && Math.abs(right.x - left.x - Theme.space8) < 0.01
                        && Math.abs(right.x + popOut.width - lowerEdge.x) < 0.01
                        && Math.abs(tile.width - lowerEdge.x - Theme.space12) < 0.01
                        && Math.abs(right.y - tile.classicTitleHeight - (tile.height - lowerEdge.y)) < 0.01;
                });
            }
            verify(title.visible);
            tryVerify(() => mode.width > 0 && Math.abs(mode.mapToItem(tile, mode.width, 0).x
                - popOut.mapToItem(tile, popOut.width, 0).x) <= 0.5);
            endStream("p1");
            const ended = child(panel, "expandedTile");
            tryCompare(child(ended, "streamViewersButton"), "visible", false);
            tryVerify(() => popOut.visible && popOut.mapToItem(ended, 0, 0).y >= ended.classicTitleHeight);
            call.clearFocus();
            tryCompare(popOut, "parent", home);
        } finally {
            panel.destroy();
            Theme.restoreAppearanceState(saved);
        }
    }

    function test_streamViewersUpdateNamesCountAndEmptyState() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            },
            {
                key: "p2",
                label: "<b>Carol</b>"
            }
        ]);
        call.setRow({
            key: "me",
            streaming: true,
            viewers: ["p1"]
        });
        const panel = callPanel();
        const tile = child(panel, "tileGrid").itemAt(1);
        const button = child(tile, "streamViewersButton");
        compare(button.viewerCount, 1);
        verify(!button.visible);
        tile.activated();
        tryCompare(button, "visible", true);
        tryCompare(tile, "x", tile.slot.x);
        tryCompare(tile, "y", tile.slot.y);
        tryCompare(tile, "width", tile.slot.width);
        tryCompare(tile, "height", tile.slot.height);
        waitForRendering(button);
        mouseClick(button);
        const popup = child(button, "streamViewersPopup");
        tryCompare(popup, "opened", true);
        tryVerify(() => visibleNamed(popup.contentItem, "streamViewerName").length === 1);
        compare(visibleNamed(popup.contentItem, "streamViewerName")[0].text, "Bob");
        call.setRow({
            key: "me",
            viewers: ["p1", "p2"]
        });
        tryCompare(button, "viewerCount", 2);
        tryVerify(() => visibleNamed(popup.contentItem, "streamViewerName").length === 2);
        const names = visibleNamed(popup.contentItem, "streamViewerName");
        compare(names[1].text, "<b>Carol</b>");
        compare(names[1].textFormat, Text.PlainText);
        call.setRow({
            key: "p1",
            label: "Bob B"
        });
        tryVerify(() => visibleNamed(popup.contentItem, "streamViewerName")[0].text === "Bob B");
        call.setRow({
            key: "me",
            viewers: []
        });
        tryCompare(button, "viewerCount", 0);
        verify(child(popup, "noStreamViewers").visible);
        call.clearFocus();
        tryCompare(button, "visible", false);
        tryCompare(popup, "opened", false);
        panel.destroy();
    }

    function test_streamViewersStayInsideTheWindowNearItsBottomEdge() {
        const window = Qt.createQmlObject("import QtQuick; Window { width: 360; height: 200; visible: true }", testCase);
        try {
            const button = load("StreamViewers", {
                avatarTint: avatarTint,
                x: 290,
                y: 130,
                viewers: [
                    {
                        label: "Bob",
                        avatarUrl: "",
                        isYou: false
                    },
                    {
                        label: "Carol",
                        avatarUrl: "",
                        isYou: false
                    },
                    {
                        label: "Alice",
                        avatarUrl: "",
                        isYou: true
                    }
                ]
            }, window.contentItem);
            waitForRendering(button);
            mouseClick(button);
            const popup = child(button, "streamViewersPopup");
            tryCompare(popup, "opened", true);
            const popupTop = () => popup.contentItem.parent.mapToItem(window.contentItem, 0, 0).y;
            tryVerify(() => popupTop() >= Theme.space8);
            tryVerify(() => popupTop() + popup.height <= window.height - Theme.space8);
            const scroll = child(popup, "streamViewersScroll");
            verify(scroll.contentItem.contentHeight <= scroll.height);
        } finally {
            window.destroy();
        }
    }

    function test_streamViewersCanScrollToTheLastViewerAfterResizing() {
        const window = Qt.createQmlObject("import QtQuick; Window { width: 360; height: 200; visible: true }", testCase);
        try {
            const viewers = [];
            for (let i = 0; i < 12; ++i)
                viewers.push({
                    label: "Viewer " + (i + 1),
                    avatarUrl: "",
                    isYou: false
                });
            const button = load("StreamViewers", {
                avatarTint: avatarTint,
                viewers: viewers,
                x: 290,
                y: 130
            }, window.contentItem);
            waitForRendering(button);
            mouseClick(button);
            const popup = child(button, "streamViewersPopup");
            tryCompare(popup, "opened", true);
            const scroll = child(popup, "streamViewersScroll");
            const flickable = scroll.contentItem;
            tryVerify(() => scroll.height > 0 && flickable.contentHeight > scroll.height);
            tryVerify(() => child(popup, "streamViewersScrollBar").size < 1);
            mouseWheel(scroll, 40, 40, 0, -360);
            tryVerify(() => flickable.contentY > 0);

            const previousHeight = scroll.height;
            window.height = 120;
            tryVerify(() => popup.height <= window.height - Theme.space16);
            tryVerify(() => scroll.height < previousHeight);
            mouseWheel(scroll, 40, 30, 0, -10000);
            tryCompare(flickable, "atYEnd", true);
            const rows = visibleNamed(popup.contentItem, "streamViewerRow");
            const last = rows[rows.length - 1];
            const bottom = last.mapToItem(scroll, 0, last.height).y;
            verify(bottom <= scroll.height + 1, "the last viewer is inside the scrolling viewport");

            const bar = child(popup, "streamViewersScrollBar");
            waitForRendering(bar);
            const thumbCenter = bar.contentItem.mapToItem(bar, bar.contentItem.width / 2, bar.contentItem.height / 2);
            mouseDrag(bar, thumbCenter.x, thumbCenter.y, 0, -bar.height);
            tryVerify(() => flickable.contentY < flickable.contentHeight - scroll.height);
        } finally {
            window.destroy();
        }
    }

    function test_streamPickersUseServerSettingsSoftWheelBounds() {
        const targets = [];
        for (let i = 0; i < 12; ++i)
            targets.push({ type: 1, id: "window-" + i, name: "Window " + i });
        media.videoTargets = targets;

        const shareDialog = load("ShareDialog");
        shareDialog.open();
        tryCompare(shareDialog, "opened", true);
        const grid = child(shareDialog, "shareTargetGrid");
        tryVerify(() => grid.contentHeight > grid.height);
        compare(grid.boundsBehavior, Flickable.DragAndOvershootBounds,
                "the stream target picker uses the same soft bounds as settings pages");
        verifyNativeWheelMotion(grid, grid, grid.width / 2, grid.height / 2, "stream target grid");
        shareDialog.destroy();

        const viewers = [];
        for (let i = 0; i < 12; ++i)
            viewers.push({ label: "Viewer " + i, avatarUrl: "", isYou: false });
        const button = load("StreamViewers", {
            avatarTint: avatarTint,
            viewers: viewers,
            x: 200,
            y: 100
        }, testCase.Window.contentItem);
        try {
            verify(waitForRendering(button));
            mouseClick(button);
            const popup = child(button, "streamViewersPopup");
            tryCompare(popup, "opened", true);
            const scroll = child(popup, "streamViewersScroll");
            const flickable = scroll.contentItem;
            tryVerify(() => flickable.contentHeight > scroll.height);
            compare(flickable.boundsBehavior, Flickable.DragAndOvershootBounds,
                    "the viewer list uses the same soft bounds as settings pages");
            verifyNativeWheelMotion(scroll, flickable, 40, 40, "stream viewers list");
        } finally {
            button.destroy();
        }
    }

    function test_adaptiveViewportTracksVisibilitySizeAndDestruction() {
        const tile = mediaTile({
            camera: true
        }, testCase.Window.contentItem);
        tryVerify(() => call.tileViewport(tile).width === Math.ceil(320 * Screen.devicePixelRatio));
        compare(call.tileViewport(tile).height, Math.ceil(180 * Screen.devicePixelRatio));
        tile.width = 640;
        tryVerify(() => call.tileViewport(tile).width === Math.ceil(640 * Screen.devicePixelRatio));
        tile.active = false;
        tryVerify(() => call.tileViewport(tile).width === undefined);
        tile.active = true;
        tryVerify(() => call.tileViewport(tile).width === Math.ceil(640 * Screen.devicePixelRatio));
        tile.visible = false;
        tryVerify(() => call.tileViewport(tile).width === undefined);
        tile.visible = true;
        tile.camera = false;
        tryVerify(() => call.tileViewport(tile).width === undefined);
        tile.kind = App.TileKind.Stream;
        tile.sinkId = "screen:p1";
        tryVerify(() => call.tileViewport(tile).kind === App.TileKind.Stream);
        compare(call.tileViewport(tile).width, Math.ceil(Math.max(Screen.width, tile.width) * Screen.devicePixelRatio));
        compare(call.tileViewport(tile).height, Math.ceil(Math.max(Screen.height, tile.height) * Screen.devicePixelRatio));
        tile.isYou = true;
        tryVerify(() => call.tileViewport(tile).width === undefined);
        tile.destroy();
    }

    function test_remoteStreamViewportUsesThePhysicalMonitorInsteadOfTheTile() {
        const size = physicalScreenSize();
        verify(size.width > 0 && size.height > 0);
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            sinkId: "screen:p1",
            width: Math.min(180, Screen.width),
            height: Math.min(100, Screen.height)
        }, testCase.Window.contentItem);
        try {
            tryVerify(() => call.tileViewport(tile).width === size.width);
            compare(call.tileViewport(tile).height, size.height);
            tile.expanded = true;
            tile.width = Screen.width * 0.75;
            tile.height = Screen.height * 0.75;
            tryVerify(() => call.tileViewport(tile).width === size.width);
            compare(call.tileViewport(tile).height, size.height);
            tile.camera = true;
            compare(call.tileViewport(tile).kind, App.TileKind.Stream);
            compare(call.tileViewport(tile).width, size.width);
        } finally {
            tile.destroy();
        }
    }

    function test_remoteStreamViewportFollowsEachWindowsPresentation() {
        const firstWindow = Qt.createQmlObject("import QtQuick; Window { width: 640; height: 360; visible: true }", testCase);
        const secondWindow = Qt.createQmlObject("import QtQuick; Window { width: 640; height: 360; visible: true }", testCase);
        const size = physicalScreenSize();
        try {
            const first = mediaTile({
                kind: App.TileKind.Stream,
                sinkId: "screen:p1"
            }, firstWindow.contentItem);
            const second = mediaTile({
                kind: App.TileKind.Stream,
                sinkId: "screen:p1"
            }, secondWindow.contentItem);
            tryVerify(() => call.tileViewport(first).width === size.width);
            tryVerify(() => call.tileViewport(second).width === size.width);
            firstWindow.visibility = Window.Minimized;
            tryVerify(() => call.tileViewport(first).width === undefined);
            compare(call.tileViewport(second).width, size.width);
            secondWindow.visible = false;
            tryVerify(() => call.tileViewport(second).width === undefined);
            firstWindow.visibility = Window.Windowed;
            tryVerify(() => call.tileViewport(first).width === size.width);
            compare(call.tileViewport(second).width, undefined);
            first.active = false;
            tryVerify(() => call.tileViewport(first).width === undefined);
            first.active = true;
            tryVerify(() => call.tileViewport(first).width === size.width);
            first.visible = false;
            tryVerify(() => call.tileViewport(first).width === undefined);
            first.visible = true;
            tryVerify(() => call.tileViewport(first).width === size.width);
            first.width = 0;
            tryVerify(() => call.tileViewport(first).width === undefined);
            first.width = 320;
            tryVerify(() => call.tileViewport(first).width === size.width);
            first.ended = true;
            tryVerify(() => call.tileViewport(first).width === undefined);
            first.ended = false;
            tryVerify(() => call.tileViewport(first).width === size.width);
            secondWindow.visible = true;
            tryVerify(() => call.tileViewport(second).width === size.width);
            first.isYou = true;
            tryVerify(() => call.tileViewport(first).width === undefined);
            compare(call.tileViewport(second).width, size.width);
            second.sinkId = "";
            tryVerify(() => call.tileViewport(second).width === undefined);
        } finally {
            firstWindow.destroy();
            secondWindow.destroy();
        }
    }

    function test_adaptiveViewportFollowsTheStripAndKeepsTheFocusedTile() {
        const rows = [];
        for (let i = 0; i < 20; ++i)
            rows.push({
                key: "p" + i,
                label: "Bob",
                camera: true
            });
        connectedCall(rows);
        const panel = callPanel();
        const grid = child(panel, "tileGrid");
        compare(grid.count, 21);
        const first = grid.itemAt(1);
        const last = grid.itemAt(20);
        tryVerify(() => call.tileViewport(first).width > 0);
        tryVerify(() => call.tileViewport(last).width > 0);
        const stage = child(panel, "callStage");
        verify(last.y + last.height <= stage.height, "the whole grid fits without scrolling");

        call.toggleFocus(App.TileKind.Participant, "p0");
        compare(first.objectName, "expandedTile");
        compare(first.expanded, true);
        tryVerify(() => call.tileViewport(first).width > call.tileViewport(last).width * 4);
        tryVerify(() => last.y > first.y + first.height, 5000, "the others line up under the focused tile");

        panel.view.stripOpen = false;
        tryVerify(() => call.tileViewport(last).width === undefined);
        verify(call.tileViewport(first).width > 0);
        panel.view.stripOpen = true;
        tryVerify(() => call.tileViewport(last).width > 0);
        panel.destroy();
    }

    function test_mobileSideStripPausesOnlyFullyClippedCameras() {
        const peers = [];
        for (let i = 0; i < 9; ++i)
            peers.push({ key: "p" + i, label: "Viewer " + i, camera: true });
        connectedCall(peers);
        const panel = callPanel();
        panel.width = 800;
        panel.height = 360;
        const stage = child(panel, "callStage");
        stage.mobile = true;
        const strip = child(stage, "participantSideStrip");
        const grid = child(stage, "tileGrid");
        call.toggleFocus(App.TileKind.Participant, "p0");
        tryCompare(stage, "sideStrip", true);
        const focus = stage.focusedTile;
        const top = grid.itemAt(2);
        const bottom = grid.itemAt(9);
        tryVerify(() => call.tileViewport(focus).width > 0 && call.tileViewport(top).width > 0);
        verify(bottom.y >= strip.height);
        tryVerify(() => call.tileViewport(bottom).width === undefined);

        strip.contentY = top.y + top.height - 1;
        verify(top.active);
        strip.contentY = top.y + top.height;
        tryVerify(() => call.tileViewport(top).width === undefined);
        strip.contentY = bottom.y - strip.height;
        verify(!bottom.active);
        strip.contentY += 1;
        tryVerify(() => call.tileViewport(bottom).width > 0);
        verify(call.tileViewport(focus).width > 0);
        strip.contentY = 0;
        tryVerify(() => call.tileViewport(top).width > 0 && call.tileViewport(bottom).width === undefined);

        call.toggleFocus(App.TileKind.Participant, "p0");
        tryCompare(stage, "sideStrip", false);
        tryVerify(() => call.tileViewport(bottom).width > 0);
        panel.destroy();
    }

    function test_callTilesDoNotOverlapWhileResizing_data() {
        return [
            {
                tag: "gridFiveTiles",
                peers: 3,
                focused: false
            },
            {
                tag: "gridManyTiles",
                peers: 19,
                focused: false
            },
            {
                tag: "focusedFiveTiles",
                peers: 3,
                focused: true
            },
            {
                tag: "focusedManyTiles",
                peers: 19,
                focused: true
            }
        ];
    }

    function test_callTilesDoNotOverlapWhileResizing(data) {
        const peers = [];
        for (let i = 0; i < data.peers; ++i)
            peers.push({
                key: "p" + i,
                label: "Viewer " + i
            });
        connectedCall(peers, ["me"]);
        if (data.focused)
            call.toggleFocus(App.TileKind.Participant, "p0");
        const window = Qt.createQmlObject("import QtQuick; Window { width: 1100; height: 600; visible: true }", testCase);
        try {
            const panel = load("ContentPanel", {
                session: session
            }, window.contentItem);
            panel.anchors.fill = window.contentItem;
            const grid = child(panel, "tileGrid");
            const stage = child(panel, "callStage");
            tryCompare(grid, "count", data.peers + 2);
            waitForRendering(panel);
            wait(Theme.animSlow + 50);

            const sizes = [Qt.size(720, 600), Qt.size(1100, 420), Qt.size(700, 500), Qt.size(960, 320), Qt.size(550, 600), Qt.size(1100, 600)];
            for (const size of sizes) {
                window.width = size.width;
                window.height = size.height;
                for (let frame = 0; frame < 6; ++frame) {
                    wait(16);
                    for (let i = 0; i < grid.count; ++i) {
                        const tile = grid.itemAt(i);
                        if (!tile.visible)
                            continue;
                        for (let j = i + 1; j < grid.count; ++j) {
                            const other = grid.itemAt(j);
                            if (!other.visible)
                                continue;
                            const overlapWidth = Math.min(tile.x + tile.width, other.x + other.width) - Math.max(tile.x, other.x);
                            const overlapHeight = Math.min(tile.y + tile.height, other.y + other.height) - Math.max(tile.y, other.y);
                            verify(overlapWidth <= 0.5 || overlapHeight <= 0.5, "tiles " + i + " and " + j + " overlap while resizing to " + size);
                        }
                        verify(tile.x >= -0.5 && tile.y >= -0.5 && tile.x + tile.width <= stage.width + 0.5 && tile.y + tile.height <= stage.height + 0.5, "tile " + i + " stays inside the stage while resizing to " + size);
                    }
                }
            }
        } finally {
            window.visible = false;
            window.destroy();
            testCase.Window.window.requestActivate();
            tryVerify(() => testCase.Window.window.active);
        }
    }

    function test_connectionPauseIsShownForEachSourceAndClears() {
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            sinkId: "u:7",
            screenPaused: true
        }, testCase.Window.contentItem);
        const hint = child(tile, "connectionPausedHint");
        compare(hint.visible, true);
        tile.screenPaused = false;
        compare(hint.visible, false);
        tile.kind = App.TileKind.Participant;
        tile.camera = true;
        tile.cameraPaused = true;
        compare(hint.visible, true);
        tile.cameraPaused = false;
        compare(hint.visible, false);
        tile.destroy();
    }

    function test_pauseModelUpdatesReachTiles() {
        connectedCall([
            {
                key: "p1",
                label: "Bob",
                camera: true,
                streaming: true,
                watching: true
            }
        ]);
        const panel = callPanel();
        call.setRow({
            key: "p1",
            screenPaused: true,
            cameraPaused: true
        });
        tryVerify(() => visibleNamed(panel, "connectionPausedHint").length === 2);
        call.setRow({
            key: "p1",
            screenPaused: false
        });
        tryVerify(() => visibleNamed(panel, "connectionPausedHint").length === 1);
        call.setRow({
            key: "p1",
            cameraPaused: false
        });
        tryVerify(() => visibleNamed(panel, "connectionPausedHint").length === 0);
        panel.destroy();
    }

    function test_shareDialogStaysOpenWhenCaptureFails() {
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        dialog.selectedIndex = 0;

        media.sharingSucceeds = false;
        dialog.goLive();
        compare(media.startSharingCalls, 1);
        compare(dialog.starting, true);
        tryCompare(dialog, "starting", false);
        compare(dialog.opened, true);

        media.sharingSucceeds = true;
        dialog.goLive();
        compare(media.startSharingCalls, 2);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogGridUsesAvailableWidthAndFooterButtonsFitRussianText() {
        languageSettings.language = "ru";
        media.videoTargets = [
            { type: 0, id: "screen-1", name: "Screen 1" },
            { type: 1, id: "window-2", name: "Window 2" },
            { type: 1, id: "window-3", name: "Window 3" },
            { type: 1, id: "window-4", name: "Window 4" },
            { type: 1, id: "window-5", name: "Window 5" },
            { type: 1, id: "window-6", name: "Window 6" },
            { type: 1, id: "window-7", name: "Window 7" },
            { type: 1, id: "window-8", name: "Window 8" },
            { type: 1, id: "window-9", name: "Window 9" }
        ];
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog.targets, "count", 9);

        const grid = child(dialog, "shareTargetGrid");
        const scrollBar = child(dialog, "shareTargetScrollBar");
        tryVerify(() => grid.width > 0 && grid.cellWidth > 0);
        tryCompare(scrollBar, "overflowing", true);
        const availableWidth = grid.width - scrollBar.width - Theme.space8;
        compare(grid.cellWidth, Math.floor(availableWidth / 3));
        verify(grid.cellWidth * 3 <= availableWidth);
        verify(availableWidth - grid.cellWidth * 3 < 3);
        tryVerify(() => grid.itemAtIndex(0) !== null && grid.itemAtIndex(8) !== null);
        const firstTile = grid.itemAtIndex(0);
        const lastTile = grid.itemAtIndex(8);
        verify(firstTile !== null && lastTile !== null);
        verify(firstTile.x >= 0);
        const scrollBarLeft = scrollBar.mapToItem(grid, 0, 0).x;
        // GridView updates cellWidth when contentOverflows flips; wait for delegate polish before measuring.
        tryVerify(() => lastTile.mapToItem(grid, lastTile.width, 0).x <= scrollBarLeft - Theme.space8,
                  5000,
                  "last tile right edge %1 overlaps scrollbar gutter at %2 (bar x=%3, width=%4)"
                      .arg(lastTile.mapToItem(grid, lastTile.width, 0).x)
                      .arg(scrollBarLeft - Theme.space8)
                      .arg(scrollBarLeft).arg(scrollBar.width));
        compare(grid.x, Theme.space24);
        compare(child(dialog, "shareDialogFooter").x, Theme.space24);

        const cancel = child(dialog, "shareCancelButton");
        const apply = child(dialog, "shareGoLiveButton");
        tryCompare(cancel, "width", dialog.actionButtonWidth);
        tryCompare(apply, "width", dialog.actionButtonWidth);
        compare(apply.text, "Начать");
        tryCompare(apply.contentItem, "truncated", false);
        tryCompare(cancel, "width", dialog.actionButtonWidth);
        tryCompare(apply, "width", dialog.actionButtonWidth);
        const startRight = apply.mapToItem(dialog.contentItem, apply.width, 0).x;
        verify(startRight <= dialog.contentItem.width - Theme.space24,
               "Start button right edge %1 exceeds footer inset boundary %2"
                   .arg(startRight).arg(dialog.contentItem.width - Theme.space24));
        dialog.destroy();

        media.sharing = true;
        media.sharingResolution = Qt.size(1280, 720);
        media.sharingFps = 30;
        media.sharingTargetIndex = 0;
        const editDialog = load("ShareDialog");
        editDialog.openForEditing();
        tryCompare(editDialog, "opened", true);
        const editCancel = child(editDialog, "shareCancelButton");
        const applyChanges = child(editDialog, "shareGoLiveButton");
        compare(applyChanges.text, "Применить");
        tryCompare(applyChanges.contentItem, "truncated", false);
        tryCompare(editCancel, "width", editDialog.actionButtonWidth);
        tryCompare(applyChanges, "width", editDialog.actionButtonWidth);
        const applyRight = applyChanges.mapToItem(editDialog.contentItem, applyChanges.width, 0).x;
        verify(applyRight <= editDialog.contentItem.width - Theme.space24,
               "Apply button right edge %1 exceeds footer inset boundary %2"
                   .arg(applyRight).arg(editDialog.contentItem.width - Theme.space24));
        editDialog.destroy();
    }

    function test_shareDialogEditsActiveShareAndAppliesOnlyAfterSuccess() {
        media.videoTargets = [
            { type: 0, id: "1", name: "Screen 1" },
            { type: 1, id: "2", name: "Window 2" }
        ];
        media.audioSources = [
            { scope: 0, id: "", name: "" },
            { scope: 2, id: "app-7", name: "Player" }
        ];
        media.sharing = true;
        media.sharingResolution = Qt.size(1280, 720);
        media.sharingFps = 30;
        media.sharingTargetIndex = 1;
        media.sharingAudioTargetIndex = 1;
        media.screenResolution = Qt.size(1920, 1080);
        media.screenFps = 60;

        const dialog = load("ShareDialog");
        dialog.openForEditing();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 2);
        tryCompare(dialog.audioTargets, "count", 4);
        compare(dialog.editMode, true);
        compare(dialog.title, "Stream Settings");
        compare(child(dialog, "shareGoLiveButton").text, "Apply");
        compare(dialog.selectedIndex, 1);
        compare(child(dialog, "shareAudioSource").currentIndex, 1);
        compare(child(dialog, "shareQuality").currentIndex,
                dialog.qualityPresets.findIndex(preset => preset.w === 1280 && preset.h === 720));
        compare(dialog.fpsPresets[child(dialog, "shareFps").currentIndex], 30);

        const quality = child(dialog, "shareQuality");
        const fps = child(dialog, "shareFps");
        quality.currentIndex = 0;
        quality.activated(0);
        const thirtyFps = dialog.fpsPresets.indexOf(30);
        verify(thirtyFps >= 0);
        fps.currentIndex = thirtyFps;
        fps.activated(thirtyFps);
        dialog.selectedIndex = 0;
        child(dialog, "shareAudioSource").currentIndex = 0;
        compare(media.screenResolution, Qt.size(1920, 1080));
        compare(media.screenFps, 60);

        let videoLists = 0;
        let audioLists = 0;
        dialog.targets.listed.connect(() => ++videoLists);
        dialog.audioTargets.listed.connect(() => ++audioLists);
        media.refreshCaptureTargets(240, 150);
        tryVerify(() => videoLists > 0 && audioLists > 0);
        compare(dialog.selectedIndex, 0);
        compare(child(dialog, "shareAudioSource").currentIndex, 0);

        media.updateSharingSucceeds = false;
        dialog.goLive();
        compare(media.updateSharingCalls, 1);
        compare(media.startSharingCalls, 0);
        tryCompare(dialog, "starting", false);
        compare(dialog.opened, true);
        compare(media.sharing, true);
        compare(media.screenResolution, Qt.size(1920, 1080));
        compare(media.screenFps, 60);

        media.updateSharingSucceeds = true;
        dialog.goLive();
        compare(media.updateSharingCalls, 2);
        compare(media.startSharingCalls, 0);
        compare(media.lastUpdatedSharingTarget.type, 0);
        compare(media.lastUpdatedSharingTarget.id, "1");
        compare(media.lastUpdatedSharingTarget.maxWidth, 2560);
        compare(media.lastUpdatedSharingTarget.maxHeight, 1440);
        compare(media.lastUpdatedSharingTarget.fps, 30);
        compare(media.lastUpdatedSharingTarget.audio, 0);
        tryCompare(dialog, "opened", false);
        compare(media.screenResolution, Qt.size(2560, 1440));
        compare(media.screenFps, 30);
        dialog.destroy();
    }

    function test_shareDialogCancelingAnEditLeavesTheActiveShareAndPreferencesAlone() {
        media.sharing = true;
        media.sharingResolution = Qt.size(1280, 720);
        media.sharingFps = 30;
        media.screenResolution = Qt.size(1920, 1080);
        media.screenFps = 60;
        const dialog = load("ShareDialog");
        const originalParent = dialog.parent;
        const anchor = Qt.createQmlObject("import QtQuick; Item { width: 40; height: 40 }",
                                          testCase.Window.contentItem);
        dialog.openForEditing(anchor);
        tryCompare(dialog, "opened", true);
        compare(dialog.parent, anchor);
        const quality = child(dialog, "shareQuality");
        quality.currentIndex = 0;
        quality.activated(0);
        compare(media.screenResolution, Qt.size(1920, 1080));
        compare(media.screenFps, 60);
        child(dialog, "shareCancelButton").clicked();
        tryCompare(dialog, "opened", false);
        tryCompare(dialog, "visible", false);
        tryCompare(dialog, "parent", originalParent);
        compare(media.sharing, true);
        compare(media.updateSharingCalls, 0);
        compare(media.screenResolution, Qt.size(1920, 1080));
        compare(media.screenFps, 60);
        anchor.destroy();
        dialog.destroy();
    }

    function test_shareDialogClosesWhenTheActiveShareStopsDuringAnUpdate() {
        media.sharing = true;
        const dialog = load("ShareDialog");
        dialog.openForEditing();
        tryCompare(dialog, "opened", true);
        dialog.starting = true;
        media.sharing = false;
        tryCompare(dialog, "opened", false);
        compare(dialog.starting, false);
        compare(media.updateSharingCalls, 0);
        dialog.destroy();
    }

    function test_shareDialogStartsAtTheLargestQualityAndDefaultFrameRate() {
        const dialog = load("ShareDialog");
        compare(dialog.qualityPresets.map(preset => preset.label), ["2K", "1080p", "720p", "480p", "360p"]);
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        compare(child(dialog, "shareQuality").currentIndex, 0);
        compare(child(dialog, "shareFps").currentIndex, dialog.fpsPresets.indexOf(60));
        compare(media.screenResolution, Qt.size(-1, -1));
        compare(media.screenFps, media.defaultScreenFps);
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.fps, media.defaultScreenFps);
        compare(media.lastSharingTarget.fps, 60);
        compare(media.lastSharingTarget.maxWidth, 2560);
        compare(media.lastSharingTarget.maxHeight, 1440);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogDisablesQualityAndFramesAboveTheChannelLimits() {
        const dialog = load("ShareDialog", {
            maxHeight: 1080,
            maxFps: 30
        });
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        const quality = child(dialog, "shareQuality");
        const fps = child(dialog, "shareFps");
        compare(dialog.qualityItems.map(item => item.enabled), [false, true, true, true, true]);
        compare(dialog.fpsItems.map(item => item.enabled), [false, false, false, false, false, true, true]);
        compare(dialog.qualityPresets[quality.currentIndex].label, "1080p");
        compare(fps.currentIndex, dialog.fpsPresets.indexOf(30));
        verify(child(dialog, "shareLimitHint").visible);
        compare(child(dialog, "shareLimitHint").text, "This channel limits streams to 1080p, 30 FPS.");
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.maxHeight, 1080);
        compare(media.lastSharingTarget.fps, 30);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogLimitsFollowTheChannelWhileOpenAndHideTheHintWithout() {
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        compare(child(dialog, "shareLimitHint").visible, false);
        compare(dialog.qualityItems.every(item => item.enabled), true);
        dialog.maxHeight = 720;
        tryCompare(child(dialog, "shareQuality"), "currentIndex", 2);
        compare(child(dialog, "shareLimitHint").text, "This channel limits streams to 720p.");
        dialog.maxHeight = 0;
        tryCompare(child(dialog, "shareLimitHint"), "visible", false);
        dialog.destroy();
    }

    function test_shareDialogCanLimitResolution() {
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        const quality = child(dialog, "shareQuality");
        compare(quality.currentIndex, 0);
        quality.currentIndex = 2;
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.maxWidth, 1280);
        compare(media.lastSharingTarget.maxHeight, 720);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogUsesTheSelectedResolutionsFrameRates() {
        media.screenResolution = Qt.size(1920, 1080);
        media.screenFps = 240;
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        const quality = child(dialog, "shareQuality");
        const fps = child(dialog, "shareFps");
        compare(dialog.fpsPresets, [240, 160, 144, 120, 60, 30, 15]);
        compare(dialog.fpsPresets[fps.currentIndex], 240);

        quality.currentIndex = 0;
        quality.activated(0);
        compare(dialog.fpsPresets, [160, 144, 120, 60, 30, 15]);
        compare(dialog.fpsPresets[fps.currentIndex], 160);
        quality.currentIndex = 3;
        quality.activated(3);
        compare(dialog.fpsPresets, [60, 30, 15]);
        compare(dialog.fpsPresets[fps.currentIndex], 60);
        quality.currentIndex = 4;
        quality.activated(4);
        compare(dialog.fpsPresets, [30, 15]);
        compare(dialog.fpsPresets[fps.currentIndex], 30);
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.maxHeight, 360);
        compare(media.lastSharingTarget.fps, 30);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogFrameRatesFollowTheEffectiveChannelLimitedResolution() {
        media.screenResolution = Qt.size(1280, 720);
        media.screenFps = 240;
        const dialog = load("ShareDialog", { maxHeight: 480 });
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        const quality = child(dialog, "shareQuality");
        const fps = child(dialog, "shareFps");
        compare(dialog.qualityPresets[quality.currentIndex].label, "480p");
        compare(dialog.fpsPresets, [60, 30, 15]);
        compare(dialog.fpsPresets[fps.currentIndex], 60);
        compare(media.screenResolution, Qt.size(1280, 720));
        compare(media.screenFps, 240);

        dialog.maxHeight = 360;
        dialog.maxFps = 15;
        tryCompare(quality, "currentIndex", 4);
        compare(dialog.fpsPresets, [30, 15]);
        compare(dialog.fpsPresets[fps.currentIndex], 15);
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.maxHeight, 360);
        compare(media.lastSharingTarget.fps, 15);
        compare(media.screenResolution, Qt.size(1280, 720));
        compare(media.screenFps, 240);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialog4kOffersUpTo120Frames() {
        media.screenQualities = [{
                label: "4K", w: 3840, h: 2160, frameRates: [120, 60, 30, 15]
            }];
        media.screenFps = 240;
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        compare(dialog.fpsPresets, [120, 60, 30, 15]);
        compare(dialog.fpsPresets[child(dialog, "shareFps").currentIndex], 120);
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.maxHeight, 2160);
        compare(media.lastSharingTarget.fps, 120);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogRemembersQualityAndFrameRateAfterRecreation() {
        const first = load("ShareDialog");
        first.open();
        tryCompare(first, "opened", true);
        const quality = child(first, "shareQuality");
        const fps = child(first, "shareFps");
        quality.currentIndex = 2;
        quality.activated(2);
        fps.currentIndex = first.fpsPresets.indexOf(30);
        fps.activated(fps.currentIndex);
        compare(media.screenResolution, Qt.size(1280, 720));
        compare(media.screenFps, 30);
        first.reject();
        tryCompare(first, "visible", false);
        first.destroy();

        const reopened = load("ShareDialog");
        reopened.open();
        tryCompare(reopened, "opened", true);
        tryCompare(reopened.targets, "count", 1);
        compare(child(reopened, "shareQuality").currentIndex, 2);
        compare(child(reopened, "shareFps").currentIndex, reopened.fpsPresets.indexOf(30));
        reopened.selectedIndex = 0;
        reopened.goLive();
        compare(media.lastSharingTarget.maxWidth, 1280);
        compare(media.lastSharingTarget.maxHeight, 720);
        compare(media.lastSharingTarget.fps, 30);
        tryCompare(reopened, "opened", false);
        reopened.destroy();
    }

    function test_shareDialogUnavailableSavedQualityUsesLargestWithoutChangingPreference() {
        media.screenResolution = Qt.size(3840, 2160);
        media.screenFps = 30;
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        compare(child(dialog, "shareQuality").currentIndex, 0);
        compare(child(dialog, "shareFps").currentIndex, dialog.fpsPresets.indexOf(30));
        compare(media.screenResolution, Qt.size(3840, 2160));
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.maxWidth, 2560);
        compare(media.lastSharingTarget.maxHeight, 1440);
        compare(media.lastSharingTarget.fps, 30);
        compare(media.screenResolution, Qt.size(3840, 2160));
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogExplicitFrameRateChoiceSavesItsDisplayedResolution() {
        media.screenResolution = Qt.size(3840, 2160);
        media.screenFps = 120;
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        const fps = child(dialog, "shareFps");
        fps.currentIndex = dialog.fpsPresets.indexOf(160);
        fps.activated(fps.currentIndex);
        compare(media.screenResolution, Qt.size(2560, 1440));
        compare(media.screenFps, 160);
        dialog.destroy();
    }

    function test_shareDialogFollowsDisplayRefreshWithoutOverwritingSavedFps() {
        const slow = [{ label: "2K", w: 2560, h: 1440, frameRates: [60, 30, 15] }];
        media.screenQualities = slow;
        media.screenResolution = Qt.size(2560, 1440);
        media.screenFps = 120;
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        const fps = child(dialog, "shareFps");
        compare(dialog.fpsPresets[fps.currentIndex], 60);
        compare(media.screenFps, 120);

        media.screenQualities = [{ label: "2K", w: 2560, h: 1440, frameRates: [144, 120, 60, 30, 15] }];
        tryCompare(fps, "currentIndex", 1);
        compare(dialog.fpsPresets[fps.currentIndex], 120);
        media.screenQualities = slow;
        tryCompare(fps, "currentIndex", 0);
        compare(media.screenFps, 120);
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.fps, 60);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogRestoresQualityAfterDisplayPresetsChange() {
        const qualities = media.screenQualities.map(preset => ({
                    label: preset.label,
                    w: preset.w,
                    h: preset.h,
                    frameRates: preset.frameRates
                }));
        media.screenResolution = Qt.size(1280, 720);
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        const quality = child(dialog, "shareQuality");
        compare(quality.currentIndex, 2);
        media.screenQualities = qualities.slice(1);
        compare(dialog.qualityPresets.map(preset => preset.label), ["1080p", "720p", "480p", "360p"]);
        tryCompare(quality, "currentIndex", 1);
        compare(dialog.qualityPresets[quality.currentIndex].label, "720p");
        compare(media.screenResolution, Qt.size(1280, 720));
        media.screenQualities = qualities.slice(3);
        compare(dialog.qualityPresets.map(preset => preset.label), ["480p", "360p"]);
        tryCompare(quality, "currentIndex", 0);
        compare(dialog.qualityPresets[quality.currentIndex].label, "480p");
        compare(media.screenResolution, Qt.size(1280, 720));
        media.screenQualities = qualities;
        compare(dialog.qualityPresets.map(preset => preset.label), ["2K", "1080p", "720p", "480p", "360p"]);
        tryCompare(quality, "currentIndex", 2);
        compare(dialog.qualityPresets[quality.currentIndex].label, "720p");
        compare(media.screenResolution, Qt.size(1280, 720));
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.maxWidth, 1280);
        compare(media.lastSharingTarget.maxHeight, 720);
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_voiceStatusButtonsFollowOurOwnMedia() {
        const panel = load("VoiceStatusPanel", {
            call: connectedCall([]),
            width: 300,
            height: 120
        });
        let asked = "";
        panel.cameraRequested.connect(() => asked = "camera");
        panel.shareRequested.connect(() => asked = "share");
        const camera = child(panel, "cameraButton");
        const share = child(panel, "shareButton");

        compare(camera.active, false);
        compare(camera.variant, "neutral");
        compare(camera.background.color, Theme.neutral);
        camera.clicked();
        compare(asked, "camera");
        media.cameraOn = true;
        compare(camera.active, true);
        compare(camera.variant, "primary");
        tryCompare(camera.background, "color", Theme.brand);
        camera.clicked();
        compare(media.stopCameraCalls, 1);
        compare(camera.active, false);
        compare(camera.variant, "neutral");
        tryCompare(camera.background, "color", Theme.neutral);

        compare(share.active, false);
        share.clicked();
        compare(asked, "share");
        media.sharing = true;
        compare(share.active, true);
        compare(share.variant, "primary");
        tryCompare(share.background, "color", Theme.brand);
        share.clicked();
        compare(media.stopSharingCalls, 1);
        compare(share.active, false);
        compare(share.variant, "neutral");
        compare(media.startCameraCalls, 0);
        compare(media.startSharingCalls, 0);
        session.activities.apps = [{ appId: "unknown-app", name: "Test", running: true }];
        session.activities.setAvailable(true);
        session.activities.choose("unknown-app");
        const activity = child(panel, "activityButton");
        compare(activity.active, true);
        compare(activity.variant, "primary");
        tryCompare(activity.background, "color", Theme.brand);
        panel.destroy();
    }

    function test_voiceStatusStopsOurStreamFromItsOwnRow() {
        const panel = load("VoiceStatusPanel", {
            call: connectedCall([]),
            width: 300,
            height: 160
        }, testCase.Window.contentItem);
        const row = child(panel, "streamRow");
        const divider = child(panel, "streamStatusDivider");
        compare(row.visible, false);
        compare(divider.visible, false);
        compare(panel.implicitHeight, 92);
        media.sharingSource = "Screen 1";
        media.sharing = true;
        compare(row.visible, true);
        tryCompare(divider, "visible", true);
        compare(divider.implicitHeight, 1);
        compare(panel.implicitHeight, 141);
        compare(child(panel, "streamSource").text, "Screen 1");
        let settingsRequests = 0;
        panel.shareRequested.connect(() => ++settingsRequests);
        const settings = child(panel, "streamSettingsButton");
        compare(settings.Accessible.name, "Stream settings");
        settings.clicked();
        compare(settingsRequests, 1);
        compare(media.stopSharingCalls, 0);
        child(panel, "stopStreamButton").clicked();
        compare(media.stopSharingCalls, 1);
        compare(row.visible, false);
        tryCompare(divider, "visible", false);
        compare(panel.implicitHeight, 92);
        panel.destroy();
    }

    function test_voiceStatusFollowsTheCall() {
        const started = session.startCall(1, 10);
        started.serverName = "Team";
        started.channelName = "General";
        const panel = load("VoiceStatusPanel", {
            call: started,
            width: 300,
            height: 120
        }, testCase.Window.contentItem);
        compare(child(panel, "voiceLocation").text, "Team / General");
        compare(panel.isConnecting, true);
        compare(panel.implicitHeight, 48);
        compare(child(panel, "activityButton").visible, false);
        child(panel, "voiceStatsButton").clicked(null);
        compare(findChild(panel, "voiceStatsPopup"), null);

        started.state = App.Call.Connected;
        compare(panel.isConnecting, false);
        compare(panel.implicitHeight, 92);
        compare(child(panel, "activityButton").visible, true);
        started.setStats({
            rttHistory: [
                {
                    t: 1,
                    rtt: 30
                },
                {
                    t: 2,
                    rtt: -1
                },
                {
                    t: 3,
                    rtt: 45
                }
            ],
            packetsLost: 3,
            remoteVoiceTracks: 1
        });
        child(panel, "voiceStatsButton").clicked(null);
        const stats = child(panel, "voiceStatsPopup");
        tryCompare(stats, "opened", true);
        compare(started.stats.rttHistory.length, 3);
        stats.close();
        tryCompare(stats, "visible", false);

        started.state = App.Call.Reconnecting;
        compare(panel.isReconnecting, true);
        compare(panel.implicitHeight, 48);
        compare(child(panel, "activityButton").visible, false);
        panel.destroy();
    }

    function test_tileNicknameSelectsWithoutChangingFocusAndKeepsItsMenu() {
        connectedCall([{key: "p1", label: "Selectable participant nickname"}], ["p1"]);
        const panel = callPanel();
        call.toggleFocus(App.TileKind.Participant, "p1");
        const tile = child(panel, "expandedTile");
        const nickname = child(tile, "tileName");
        tryVerify(() => nickname.visible && nickname.width > 80);
        let activated = 0;
        tile.activated.connect(() => ++activated);
        mousePress(nickname, 2, nickname.height / 2);
        mouseMove(nickname, 70, nickname.height / 2, 50);
        mouseRelease(nickname, 70, nickname.height / 2);
        tryVerify(() => nickname.selectedText.length > 0);
        compare(activated, 0);
        compare(call.focusKey, "p1");
        mouseClick(nickname, 24, nickname.height / 2, Qt.RightButton);
        const menu = child(panel, "participantMenu");
        tryCompare(menu, "opened", true);
        compare(menu.key, "p1");
        menu.close();
        panel.destroy();
    }

    function test_participantMenuIsThemed() {
        connectedCall([{key: "p1", label: "Bob"}], ["p1"]);
        const menu = load("ParticipantMenu", {
            call: call,
            // Sample the theme color without blending it during the opening fade.
            enter: null
        });
        menu.openAt(testCase, 180, 120, {
            kind: App.TileKind.Participant,
            key: "p1",
            isYou: false
        });
        tryCompare(menu, "opened", true);
        verify(Qt.colorEqual(menu.background.color, Theme.popup), "menu background " + menu.background.color);
        verify(Qt.colorEqual(menu.background.border.color, Theme.popupBorder));

        const scene = testCase.Window.contentItem;
        const pixelRatio = testCase.Screen.devicePixelRatio;
        verify(waitForRendering(menu.background));
        tryVerify(() => {
            // Sample the padding above the menu rows in the rendered window.
            const point = menu.background.mapToItem(scene, menu.background.width / 2, menu.topPadding / 2);
            const image = grabImage(scene);
            const x = Math.floor(point.x * pixelRatio);
            const y = Math.floor(point.y * pixelRatio);
            return Qt.colorEqual(image.pixel(x, y), Theme.popup);
        }, 5000, "the menu is drawn in Theme.popup");
        menu.destroy();
    }

    function test_participantMenuActsOnTheClickedPeer() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        call.joinStream("p1");
        const menu = load("ParticipantMenu", {
            call: call
        });
        menu.openAt(testCase, 5000, 5000, {
            kind: App.TileKind.Stream,
            key: "p1",
            isYou: false
        });
        tryCompare(menu, "opened", true);
        verify(menu.x + menu.width <= testCase.width, "menu is kept inside the window");
        verify(menu.y + menu.height <= testCase.height, "menu is kept inside the window");
        compare(child(menu, "menuLeaveStream").visible, true);
        compare(child(menu, "menuWatchStream").visible, false);

        child(menu, "menuMutePeer").triggered();
        compare(call.streamMuted("p1"), true);
        compare(call.peerMuted("p1"), false);
        menu.setVolume(0.5);
        compare(call.streamVolume("p1"), 0.5);

        let statsToggles = 0;
        menu.streamStatsToggled.connect(() => statsToggles++);
        child(menu, "menuStreamStats").triggered();
        compare(statsToggles, 1);

        child(menu, "menuLeaveStream").triggered();
        compare(call.leaveStreamCalls, 1);
        compare(call.row("p1").watching, false);
        tryCompare(menu, "opened", false);

        menu.openAt(testCase, 10, 10, {
            kind: App.TileKind.Participant,
            key: "p1",
            isYou: false
        });
        tryCompare(menu, "opened", true);
        compare(menu.peerMuted, false);
        compare(child(menu, "menuLeaveStream").visible, false);
        child(menu, "menuMutePeer").triggered();
        compare(call.peerMuted("p1"), true);
        menu.destroy();
    }

    function test_participantMenuProfileSoundboardAndVideoActions() {
        session.soundboard.setUserMuted(7, false);
        directory.selectedServerId = 1;
        directory.memberProfiles = {
            "7": {
                id: 7,
                displayName: "Bob",
                username: "bob",
                isYou: false
            }
        };
        const started = connectedCall([{ key: "u:7", label: "Bob" }]);
        const menu = load("ParticipantMenu", { call: started });
        let requestedUser = -1;
        let requestedAnchor = null;
        menu.profileRequested.connect((userId, anchor) => {
            requestedUser = userId;
            requestedAnchor = anchor;
        });

        menu.openAt(testCase, 10, 10, {
            kind: App.TileKind.Participant,
            key: "u:7",
            serverId: 1
        });
        tryCompare(menu, "opened", true);
        compare(child(menu, "menuProfile").visible, true);
        child(menu, "menuProfile").triggered();
        tryCompare(menu, "opened", false);
        compare(requestedUser, 7);
        compare(requestedAnchor, testCase);

        menu.openAt(testCase, 10, 10, {
            kind: App.TileKind.Participant,
            key: "u:7",
            serverId: 1
        });
        tryCompare(menu, "opened", true);
        const muteUser = child(menu, "menuMutePeer");
        const muteSoundboard = child(menu, "menuMuteSoundboard");
        const disableVideo = child(menu, "menuDisableVideo");
        compare(muteUser.visible, true);
        compare(muteUser.checked, false);
        muteUser.triggered();
        compare(started.peerMuted("u:7"), true);
        compare(muteUser.checked, true);
        compare(muteSoundboard.visible, true);
        compare(muteSoundboard.checked, false);
        muteSoundboard.triggered();
        compare(session.soundboard.userMuted(7), true);
        compare(muteSoundboard.checked, true);

        compare(disableVideo.visible, true);
        compare(disableVideo.checked, false);
        disableVideo.triggered();
        compare(started.peerVideoDisabled("u:7"), true);
        compare(disableVideo.checked, true);
        menu.close();

        menu.openAt(testCase, 10, 10, {
            kind: App.TileKind.Participant,
            key: "u:7",
            serverId: 1
        });
        tryCompare(menu, "opened", true);
        compare(child(menu, "menuMutePeer").checked, true);
        compare(child(menu, "menuMuteSoundboard").checked, true);
        compare(child(menu, "menuDisableVideo").checked, true);
        menu.destroy();
    }

    function cleanup() {
        session.soundboard.setUserMuted(7, false);
        cleanupLoadedObjects();
        mouseMove(testCase.Window.contentItem, 0, 0);
        activate();
    }

    function test_memberCanBePokedOutsideACallWithAnOptionalMessage() {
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
        const menu = load("ParticipantMenu", { call: null });
        menu.openAt(testCase, 10, 10, {
            kind: App.TileKind.Participant,
            key: "u:7",
            serverId: 1
        });
        tryCompare(menu, "opened", true);
        const poke = child(menu, "menuPokeUser");
        compare(poke.visible, true);
        poke.triggered();
        tryCompare(menu, "opened", false);

        const dialog = child(menu, "pokeDialog");
        tryCompare(dialog, "visible", true);
        tryCompare(dialog, "opened", true);
        waitForPolish(testCase.Window.window);
        const message = child(dialog, "pokeMessage");
        message.text = "Hello, Bob!";
        const send = child(dialog, "pokeSendButton");
        const cancel = send.parent.children.find(button => button.text === qsTr("Cancel"));
        verify(cancel !== undefined, "PokeDialog must retain its Cancel button");
        const buttonGeometry = button => {
            const position = button.mapToItem(testCase.Window.contentItem, 0, 0);
            return [position.x, position.y, button.width, button.height];
        };
        const buttonLayout = () => [buttonGeometry(send), buttonGeometry(cancel)];
        const idleGeometry = buttonLayout();
        compare(send.text, qsTr("Poke"));
        compare(send.enabled, true);
        send.click();
        compare(session.pokeCalls, 1);
        compare(session.lastPokedServerId, 1);
        compare(session.lastPokedUserId, 7);
        compare(session.lastPokeMessage, "Hello, Bob!");
        tryCompare(session, "pokePending", true);
        compare(send.text, qsTr("Sending…"));
        waitForPolish(testCase.Window.window);
        compare(buttonLayout(), idleGeometry, "sending label keeps both footer buttons in place");
        session.finishPoke(false, qsTr("Please wait before sending another poke."));
        tryCompare(session, "pokePending", false);
        compare(child(dialog, "pokeError").text, qsTr("Please wait before sending another poke."));
        compare(send.enabled, true);
        compare(send.text, qsTr("Poke"));
        waitForPolish(testCase.Window.window);
        compare(buttonLayout(), idleGeometry, "rate-limit feedback keeps both footer buttons in place");

        send.click();
        tryCompare(session, "pokePending", true);
        waitForPolish(testCase.Window.window);
        compare(buttonLayout(), idleGeometry, "retry keeps both footer buttons in place");
        session.finishPoke(true);
        tryCompare(dialog, "visible", false);
        menu.destroy();
    }

    function test_participantMenuKickUsesMemberPolicy_data() {
        return [
            {
                tag: "lower member",
                canKick: true,
                expected: true
            },
            {
                tag: "permission or hierarchy denied",
                canKick: false,
                expected: false
            },
            {
                tag: "self",
                canKick: true,
                isYou: true,
                expected: false
            },
            {
                tag: "owner",
                canKick: true,
                isOwner: true,
                expected: false
            },
            {
                tag: "other server",
                canKick: true,
                serverId: 2,
                expected: false
            },
            {
                tag: "stream",
                canKick: true,
                stream: true,
                expected: false
            },
            {
                tag: "non-account identity",
                canKick: true,
                key: "p1",
                expected: false
            }
        ];
    }

    function test_participantMenuKickUsesMemberPolicy(data) {
        directory.selectedServerId = data.serverId ?? 1;
        directory.memberProfiles = {
            "7": {
                id: 7,
                displayName: "Bob",
                username: "bob",
                status: "online",
                canKick: data.canKick,
                isYou: !!data.isYou,
                isOwner: !!data.isOwner
            }
        };
        const key = data.key ?? "u:7";
        const started = connectedCall([
            {
                key: key,
                label: "Bob",
                isYou: !!data.isYou,
                streaming: true
            }
        ]);
        const menu = load("ParticipantMenu", {
            call: started
        });
        let requested = -1;
        menu.kickRequested.connect(userId => requested = userId);
        menu.openAt(testCase, 10, 10, {
            kind: data.stream ? App.TileKind.Stream : App.TileKind.Participant,
            key: key
        });
        tryCompare(menu, "opened", true);
        const kick = child(menu, "menuKickMember");
        compare(kick.visible, data.expected);
        compare(kick.enabled, data.expected);
        kick.triggered();
        compare(requested, data.expected ? 7 : -1);
        compare(directory.lastRoleCall.action, undefined);
        menu.destroy();
    }

    function test_participantMenuKickRefreshesPermissionsAndClosesOnServerChange() {
        directory.selectedServerId = 1;
        const member = {
            id: 7,
            displayName: "Bob",
            username: "bob",
            status: "online",
            canKick: true
        };
        directory.memberProfiles = {
            "7": member
        };
        const menu = load("ParticipantMenu", {
            call: connectedCall([
                {
                    key: "u:7",
                    label: "Bob"
                }
            ])
        });
        let requested = -1;
        menu.kickRequested.connect(userId => requested = userId);
        menu.openAt(testCase, 10, 10, {
            kind: App.TileKind.Participant,
            key: "u:7"
        });
        tryCompare(menu, "opened", true);
        compare(child(menu, "menuKickMember").visible, true);
        directory.memberProfiles = {
            "7": Object.assign({}, member, {
                canKick: false
            })
        };
        tryCompare(menu, "canKick", false);
        child(menu, "menuKickMember").triggered();
        compare(requested, -1);
        directory.selectedServerId = 2;
        tryCompare(menu, "visible", false);
        menu.destroy();
    }

    function test_contextKickConfirmationRechecksPermissionAndServer() {
        directory.selectedServerId = 1;
        const member = {
            id: 7,
            displayName: "Bob",
            username: "bob",
            status: "online",
            canKick: true
        };
        directory.memberProfiles = {
            "7": member
        };
        const profile = load("ServerMemberDialog", {
            directory: directory
        }, testCase.Window.contentItem);
        profile.confirmKick(7);
        compare(profile.canKick, true);
        compare(profile.userId, 7);
        const confirmation = child(profile, "kickMemberConfirmation");
        tryCompare(confirmation, "opened", true);
        compare(profile.visible, false);
        compare(confirmation.acceptEnabled, true);
        directory.memberProfiles = {
            "7": Object.assign({}, member, {
                canKick: false
            })
        };
        tryCompare(confirmation, "acceptEnabled", false);
        confirmation.accepted();
        compare(directory.lastRoleCall.action, undefined);
        directory.memberProfiles = {
            "7": member
        };
        tryCompare(confirmation, "acceptEnabled", true);
        directory.selectedServerId = 2;
        tryCompare(confirmation, "visible", false);
        compare(confirmation.acceptEnabled, false);
        confirmation.accepted();
        compare(directory.lastRoleCall.action, undefined);
        profile.destroy();
    }

    function test_sidebarKickConfirmsTheClickedMember() {
        directory.selectedServerId = 1;
        directory.selectedChannelId = 10;
        directory.voiceChannels = [
            {
                id: 10,
                name: "Lounge"
            }
        ];
        directory.memberProfiles = {
            "7": {
                id: 7,
                displayName: "<b>Bob</b>",
                username: "bob",
                status: "online",
                canKick: true
            },
            "8": {
                id: 8,
                displayName: "Carol",
                username: "carol",
                status: "online",
                canKick: true
            }
        };
        connectedCall([
            {
                key: "u:7",
                label: "Bob"
            },
            {
                key: "u:8",
                label: "Carol"
            }
        ]);
        session.setRooms({
            "10": {
                startedAtMs: Date.now(),
                members: []
            }
        });
        const panel = load("MainScreen", {
            session: session,
            width: testCase.width,
            height: testCase.height
        }, testCase.Window.contentItem);
        const sidebar = child(panel, "sidebarResizeHandle").parent;
        tryVerify(() => memberRowFor(sidebar, "u:7") !== null);
        const bob = memberRowFor(sidebar, "u:7");
        tryCompare(bob, "inCall", true);
        waitForRendering(sidebar);
        verify(bob.visible);
        verify(bob.width > 60 && bob.height > 10, "The live voice row must have been laid out before clicking");
        let menuRequests = 0;
        bob.menuRequested.connect(() => ++menuRequests);
        mouseClick(bob, 60, 10, Qt.RightButton);
        compare(menuRequests, 1);
        const menu = child(sidebar, "participantMenu");
        tryCompare(menu, "opened", true);
        compare(menu.key, "u:7");
        child(menu, "menuKickMember").triggered();
        const profile = child(panel, "serverMemberDialog");
        const confirmation = child(profile, "kickMemberConfirmation");
        compare(profile.canKick, true);
        compare(profile.userId, 7);
        tryCompare(confirmation, "opened", true);
        compare(profile.userId, 7);
        compare(child(confirmation, "kickMemberConfirmationText").textFormat, Text.PlainText);
        compare(directory.lastRoleCall.action, undefined);
        confirmation.reject();
        tryCompare(confirmation, "visible", false);
        tryCompare(menu, "visible", false);
        compare(directory.lastRoleCall.action, undefined);
        mouseClick(memberRowFor(sidebar, "u:8"), 60, 10, Qt.RightButton);
        tryCompare(menu, "opened", true);
        child(menu, "menuKickMember").triggered();
        tryCompare(confirmation, "opened", true);
        compare(profile.userId, 8);
        child(confirmation, "confirmKickMemberButton").clicked();
        compare(directory.lastRoleCall.action, "kick");
        compare(directory.lastRoleCall.userId, 8);
        panel.destroy();
    }

    function test_contentPanelKeepsTilesWhileRejoining() {
        connectedCall([
            {
                key: "u:7",
                label: "Bob"
            }
        ], ["u:7"]);
        const panel = load("ContentPanel", {
            session: session,
            width: 1000,
            height: 600
        });
        const grid = child(panel, "tileGrid");
        tryVerify(() => grid.itemAt(2) !== null);
        const bobTile = grid.itemAt(1);

        const bobAvatar = avatar("gray");
        call.setRow({
            key: "u:7",
            avatarUrl: bobAvatar
        });
        compare(grid.itemAt(1), bobTile);
        compare(bobTile.avatarUrl, bobAvatar);

        call.state = App.Call.Reconnecting;
        wait(50);
        compare(grid.count, 3);
        compare(grid.itemAt(1), bobTile);

        session.endCall();
        compare(panel.view, null);
        compare(panel.inCall, false);
        panel.destroy();
    }

    function test_callViewFollowsTheSessionsCall() {
        failOnWarning(/^(?!.*Cannot open: qrc:\/icons\/)(?!Couldn't (load|resolve) (va|pipewire))/);
        const panel = callPanel();
        compare(panel.view, null);
        const first = connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        verify(panel.view !== null);
        compare(panel.call, first);
        const firstView = panel.view;
        const grid = child(panel, "tileGrid");
        tryVerify(() => grid.itemAt(2) !== null);

        session.endCall();
        compare(panel.view, null);
        wait(0);
        wait(0);
        tryVerify(() => panel.call === null);

        const second = connectedCall([]);
        verify(panel.view !== null);
        verify(panel.view !== firstView);
        compare(panel.call, second);
        tryCompare(child(panel, "tileGrid"), "count", 1);
        panel.destroy();
    }

    function test_callTilesFollowTheCall() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        const panel = callPanel();
        const grid = child(panel, "tileGrid");
        tryVerify(() => grid.itemAt(1) !== null);
        const bob = grid.itemAt(1);
        compare(bob.label, "Bob");
        compare(grid.itemAt(0).isYou, true);

        call.setSpeaking(["p1"]);
        compare(bob.border.width, 3);
        compare(bob.border.color, Theme.green);
        call.setSpeaking([]);
        compare(bob.border.width, 0);

        call.setRow({
            key: "p1",
            camera: true
        });
        compare(bob.sinkId, "cam:p1");
        compare(videoSinks.sinkCount("cam:p1"), 1);
        call.setRow({
            key: "p1",
            camera: false
        });
        compare(videoSinks.sinkCount("cam:p1"), 0);
        call.setRow({
            key: "me",
            camera: true
        });
        compare(grid.itemAt(0).sinkId, "cam:self");
        compare(videoSinks.sinkCount("cam:self"), 1);

        call.setRow({
            key: "me",
            streaming: true
        });
        tryCompare(grid, "count", 3);
        const own = grid.itemAt(1);
        compare(own.kind, App.TileKind.Stream);
        compare(grid.itemAt(2), bob);
        compare(own.isYou, true);
        compare(videoSinks.sinkCount("me"), 1);
        call.setRow({
            key: "me",
            streaming: false
        });
        tryCompare(grid, "count", 2);
        tryVerify(() => videoSinks.sinkCount("me") === 0);
        panel.destroy();
    }

    function test_mediaTileTintFollowsTheAvatar() {
        const nameColour = Theme.hashColor("Bob", Theme.bgTertiary, avatarTint);
        const first = avatar("gray");
        const second = avatar("gray");
        const third = avatar("gray");
        const tile = mediaTile({
            avatarUrl: first
        });
        compare(avatarTint.prefetchCalls, 1);
        avatarTint.setColor(first, "red");
        verify(Qt.colorEqual(tile.color, "red"));

        tile.avatarUrl = second;
        verify(Qt.colorEqual(tile.color, nameColour));
        compare(avatarTint.prefetchCalls, 2);

        avatarTint.setColor(third, "blue");
        tile.avatarUrl = third;
        verify(Qt.colorEqual(tile.color, "blue"));
        compare(avatarTint.prefetchCalls, 2);
        tile.destroy();
    }

    function test_mediaTileBindsAndReleasesItsSink() {
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            sinkId: "p1"
        }, testCase.Window.contentItem);
        compare(videoSinks.sinkCount("p1"), 1);
        compare(tile.playing, true);
        compare(tile.hasFrame, false);
        videoSinks.pushFrame("p1", 64, 36);
        tryCompare(tile, "hasFrame", true);

        tile.sinkId = "p2";
        compare(videoSinks.sinkCount("p1"), 0);
        compare(videoSinks.sinkCount("p2"), 1);
        tryCompare(tile, "hasFrame", false);

        tile.sinkId = "";
        compare(videoSinks.sinkCount("p2"), 0);
        compare(tile.playing, false);
        tile.sinkId = "p2";
        compare(videoSinks.sinkCount("p2"), 1);
        tile.active = false;
        compare(videoSinks.sinkCount("p2"), 0);
        tile.active = true;
        compare(videoSinks.sinkCount("p2"), 1);
        tile.destroy();
        tryVerify(() => videoSinks.sinkCount("p2") === 0);
    }

    function test_mediaTileRightClickReportsTileCoordinates() {
        const tile = mediaTile({}, testCase.Window.contentItem);
        let clickedAt = null;
        tile.menuRequested.connect((x, y) => clickedAt = Qt.point(x, y));
        waitForRendering(tile);
        mouseClick(tile, 30, 40, Qt.RightButton);
        verify(clickedAt !== null);
        compare(clickedAt.x, 30);
        compare(clickedAt.y, 40);
        tile.destroy();
    }

    function test_aClickedTileIsEnlargedByTheCall() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        call.joinStream("p1");
        const panel = callPanel();
        const grid = child(panel, "tileGrid");
        tryVerify(() => grid.itemAt(2) !== null);
        compare(videoSinks.sinkCount("p1"), 1);
        verify(findChild(panel, "expandedTile") === null);

        const stream = grid.itemAt(2);
        compare(stream.kind, App.TileKind.Stream);
        stream.activated();
        compare(call.focusKey, "p1");
        const tile = child(panel, "expandedTile");
        compare(tile, stream);
        compare(tile.expanded, true);
        compare(tile.sinkId, "p1");
        compare(videoSinks.sinkCount("p1"), 1);
        verify(grid.itemAt(1).visible, "the others stay in the strip");
        tryVerify(() => grid.itemAt(1).height < tile.height / 2);

        tile.activated();
        compare(call.focusKey, "");
        compare(stream.expanded, false);
        tryVerify(() => findChild(panel, "expandedTile") === null);
        compare(videoSinks.sinkCount("p1"), 1);
        panel.destroy();
    }

    function test_clickingAStreamWithAMenuOpenOnlyClosesTheMenu_data() {
        return [
            {
                tag: "remoteGrid",
                key: "p1",
                enlarged: false
            },
            {
                tag: "remoteEnlarged",
                key: "p1",
                enlarged: true
            },
            {
                tag: "ownGrid",
                key: "me",
                enlarged: false
            },
            {
                tag: "ownEnlarged",
                key: "me",
                enlarged: true
            }
        ];
    }

    function test_clickingAStreamWithAMenuOpenOnlyClosesTheMenu(data) {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], [data.key]);
        if (data.key !== "me")
            call.joinStream(data.key);
        if (data.enlarged)
            call.toggleFocus(App.TileKind.Stream, data.key);
        const panel = callPanel();
        try {
            const grid = child(panel, "tileGrid");
            let stream = null;
            for (let i = 0; i < grid.count; ++i) {
                const tile = grid.itemAt(i);
                if (tile.kind === App.TileKind.Stream && tile.key === data.key)
                    stream = tile;
            }
            verify(stream !== null);
            tryCompare(stream, "x", stream.slot.x);
            tryCompare(stream, "y", stream.slot.y);
            tryCompare(stream, "width", stream.slot.width);
            tryCompare(stream, "height", stream.slot.height);
            waitForRendering(stream);

            mouseClick(stream, 24, 24, Qt.RightButton);
            const menu = child(panel, "participantMenu");
            tryCompare(menu, "opened", true);
            const clickX = stream.width - 40;
            const clickY = stream.height / 2;
            const point = stream.mapToItem(menu.parent, clickX, clickY);
            verify(point.x > menu.x + menu.width, "the click is outside the menu");

            mouseClick(stream, clickX, clickY);
            tryCompare(menu, "visible", false);
            compare(call.focusKey, data.enlarged ? data.key : "", "the first click only closes the menu");
            compare(panel.view.enlarged, data.enlarged);

            mouseClick(stream, clickX, clickY);
            tryCompare(call, "focusKey", data.enlarged ? "" : data.key, 5000, "the next click toggles the stream focus");
            tryCompare(panel.view, "enlarged", !data.enlarged);
        } finally {
            panel.destroy();
        }
    }

    function test_theEnlargedStreamReconnectsWhenItsStreamerReturns() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        const panel = callPanel();
        call.toggleFocus(App.TileKind.Stream, "p1");
        tryCompare(call, "joinStreamCalls", 1);
        let tile = child(panel, "expandedTile");
        compare(tile.playing, true);
        compare(tile.ended, false);

        endStream("p1");
        compare(call.focusEnded, true);
        tile = child(panel, "expandedTile");
        compare(tile.ended, true);
        compare(tile.playing, false);
        verify(child(tile, "streamEndedText").visible);

        call.setRow({
            key: "p1",
            streaming: true
        });
        tryCompare(call, "watchAlongsideCalls", 1);
        compare(call.focusEnded, false);
        compare(call.focusKey, "p1");
        compare(call.row("p1").watching, true);
        tile = child(panel, "expandedTile");
        compare(tile.ended, false);
        compare(tile.playing, true);
        verify(!child(tile, "streamEndedText").visible);
        compare(videoSinks.sinkCount("p1"), 1);
        compare(call.joinStreamCalls, 1);
        call.setRow({
            key: "p1",
            streaming: true
        });
        wait(20);
        compare(call.watchAlongsideCalls, 1);
        panel.destroy();
    }

    function test_fullscreenReturnsToARejoinedStreamer() {
        connectedCall([
            {
                key: "p1",
                label: "Bob",
                streaming: true
            }
        ], ["me"]);
        media.sharing = true;
        const panel = callPanel();
        try {
            call.toggleFocus(App.TileKind.Stream, "me");
            const tile = child(panel, "expandedTile");
            tile.fullscreenToggled();
            const viewer = child(panel, "callFullscreenWindow");
            tryCompare(viewer, "fullscreenVisible", true);

            call.clearFocus();
            compare(panel.view.fullscreen, true);
            const fullscreenStage = child(viewer.contentItem, "fullscreenStage");
            const fullscreenGrid = child(fullscreenStage, "fullscreenTileGrid");
            let remoteStream = null;
            tryVerify(() => {
                for (let index = 0; index < fullscreenGrid.count; ++index) {
                    const candidate = fullscreenGrid.itemAt(index);
                    if (candidate?.isStream && candidate.key === "p1") {
                        remoteStream = candidate;
                        return true;
                    }
                }
                return false;
            });
            remoteStream.activated();
            tryCompare(call, "joinStreamCalls", 1);
            tryVerify(() => call.row("p1").watching);
            tryVerify(() => child(viewer.contentItem, "fullscreenTile")?.key === "p1");

            call.removeRow("p1");
            compare(panel.view.fullscreen, true);
            tryCompare(viewer, "fullscreenVisible", true);
            verify(fullscreenGrid.count > 0, "the fullscreen window stays on its grid during departure");

            call.setRow({ key: "p1", label: "Bob", camera: true });
            call.setRow({ key: "p1", label: "Bob", camera: true, streaming: true, watching: true });
            tryCompare(call, "focusKey", "p1");
            tryVerify(() => child(viewer.contentItem, "fullscreenTile")?.key === "p1");
            compare(child(panel, "callFullscreenWindow"), viewer, "the same fullscreen window is reused");
            compare(panel.view.fullscreen, true);
        } finally {
            panel.view.leaveFullscreen();
            panel.destroy();
        }
    }

    function test_exitingFullscreenDuringStreamerAbsenceCancelsRestore() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        const panel = callPanel();
        try {
            call.toggleFocus(App.TileKind.Stream, "p1");
            tryCompare(call, "joinStreamCalls", 1);
            tryVerify(() => call.row("p1").watching);
            const tile = child(panel, "expandedTile");
            tile.fullscreenToggled();
            tryCompare(panel.view, "fullscreen", true);

            call.removeRow("p1");
            compare(panel.view.fullscreen, true);
            panel.view.leaveFullscreen();
            compare(panel.view.fullscreen, false);

            call.setRow({ key: "p1", label: "Bob", camera: true });
            call.setRow({ key: "p1", label: "Bob", camera: true, streaming: true, watching: true });
            tryVerify(() => call.row("p1").watching);
            compare(call.focusKey, "");
            compare(panel.view.fullscreen, false);
        } finally {
            panel.view.leaveFullscreen();
            panel.destroy();
        }
    }

    function test_theReturningEnlargedStreamKeepsOtherStreamsWatched() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            },
            {
                key: "p2",
                label: "Carol"
            }
        ], ["p1", "p2"]);
        call.toggleFocus(App.TileKind.Stream, "p1");
        tryCompare(call, "joinStreamCalls", 1);
        endStream("p1");
        compare(call.focusEnded, true);
        call.watchAlongside("p2");
        compare(call.focusKey, "p1");
        compare(call.row("p2").watching, true);

        call.setRow({
            key: "p1",
            streaming: true
        });
        tryCompare(call, "watchAlongsideCalls", 2);
        compare(call.focusKey, "p1");
        compare(call.focusEnded, false);
        compare(call.row("p1").watching, true);
        compare(call.row("p2").watching, true);
        compare(call.joinStreamCalls, 1);
    }

    function test_anEndedStreamDoesNotReconnectAfterChangingTheView_data() {
        return [
            {
                tag: "closed",
                action: "close",
                focusKey: "",
                joins: 1
            },
            {
                tag: "participant",
                action: "participant",
                focusKey: "p2",
                joins: 1
            },
            {
                tag: "switched",
                action: "switch",
                focusKey: "",
                joins: 2
            },
            {
                tag: "left",
                action: "leave",
                focusKey: "",
                joins: 1
            }
        ];
    }

    function test_anEndedStreamDoesNotReconnectAfterChangingTheView(data) {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            },
            {
                key: "p2",
                label: "Carol"
            }
        ], ["p1", "p2"]);
        call.toggleFocus(App.TileKind.Stream, "p1");
        tryCompare(call, "joinStreamCalls", 1);
        endStream("p1");
        compare(call.focusEnded, true);

        if (data.action === "close")
            call.clearFocus();
        else if (data.action === "participant")
            call.toggleFocus(App.TileKind.Participant, "p2");
        else if (data.action === "switch")
            call.joinStream("p2");
        else
            call.leaveStream("p1");
        compare(call.focusKey, data.focusKey);

        call.setRow({
            key: "p1",
            streaming: true
        });
        wait(20);
        compare(call.focusKey, data.focusKey);
        compare(call.row("p1").watching, false);
        compare(call.joinStreamCalls, data.joins);
        compare(call.watchAlongsideCalls, 0);
        if (data.action === "switch")
            compare(call.row("p2").watching, true);
    }

    function test_streamInvitationFitsWithoutOverlappingItsName_data() {
        return [
            {
                tag: "screenshot",
                width: 392,
                height: 220
            },
            {
                tag: "normal",
                width: 320,
                height: 180
            },
            {
                tag: "narrow",
                width: 180,
                height: 150
            },
            {
                tag: "compact",
                width: 216,
                height: 122
            },
            {
                tag: "smallScreenshot",
                width: 180,
                height: 100
            },
            {
                tag: "tiny",
                width: 100,
                height: 56
            },
            {
                tag: "minimumScale",
                width: 88,
                height: 48
            }
        ];
    }

    function test_streamBackdropKeepsTheCornersTransparent() {
        const backdrop = Qt.createQmlObject("import QtQuick; Rectangle { width: 188; height: 108; color: 'magenta' }", testCase.Window.contentItem);
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            width: 180,
            height: 100,
            x: 4,
            y: 4
        }, backdrop);
        try {
            waitForRendering(tile);
            const image = grabImage(backdrop);
            verify(Qt.colorEqual(image.pixel(4, 4), backdrop.color));
            verify(Qt.colorEqual(image.pixel(183, 4), backdrop.color));
            verify(!Qt.colorEqual(image.pixel(image.width / 2, 5), backdrop.color));
        } finally {
            backdrop.destroy();
        }
    }

    function test_ownStreamStatsUseTheSameMenuAndOverlay() {
        connectedCall([], ["me"]);
        media.sharing = true;
        const panel = callPanel();
        try {
            const menu = openMenu({
                kind: App.TileKind.Stream,
                key: "me",
                isYou: true
            });
            compare(child(menu, "menuStreamStats").visible, true);
            menu.destroy();
            panel.view.showStreamStats = true;
            call.toggleFocus(App.TileKind.Stream, "me");
            const tile = child(panel, "expandedTile");
            const stats = child(tile, "tileStreamStats");
            tryCompare(stats, "active", true);
            compare(stats.outgoing, true);
            verify(child(stats, "videoEncoder").visible);
            verify(child(stats, "videoAcceleration").visible);
            verify(child(stats, "videoSourceResolution").visible);
            verify(child(stats, "videoResolution").visible);
            compare(child(stats, "videoResolution").label, "Encoded size / FPS");
            verify(!child(stats, "receivedVideoResolution").visible);
            verify(!child(stats, "decodedVideoResolution").visible);
            const copy = child(stats, "copyStreamStatsButton");
            verify(copy.visible);
            verify(copy.enabled);
            compare(copy.text, "Copy");
            compare(child(stats, "videoLimitation").value, "No video frames sent");
            verify(!child(stats, "delayChart").visible);
            media.sharing = false;
            tryVerify(() => findChild(tile, "tileStreamStats") === null);
        } finally {
            panel.destroy();
        }
    }

    function test_copyStatsReceivesTheClickInsideTheExpandedTile_data() {
        return [
            {
                tag: "windowed",
                key: "p1",
                fullscreen: false
            },
            {
                tag: "fullscreen",
                key: "p1",
                fullscreen: true
            },
            {
                tag: "ownWindowed",
                key: "me",
                fullscreen: false
            },
            {
                tag: "ownFullscreen",
                key: "me",
                fullscreen: true
            }
        ];
    }

    function test_copyStatsReceivesTheClickInsideTheExpandedTile(data) {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["me", "p1"]);
        media.sharing = true;
        if (data.key !== "me")
            call.joinStream(data.key);
        const panel = callPanel();
        const clipboard = Qt.createQmlObject("import QtQuick; TextEdit { visible: false }", testCase.Window.contentItem);
        clipboard.paste();
        const previous = clipboard.text;
        try {
            panel.view.showStreamStats = true;
            call.toggleFocus(App.TileKind.Stream, data.key);
            let tile = child(panel, "expandedTile");
            if (data.fullscreen) {
                tile.fullscreenToggled();
                const viewer = child(panel, "callFullscreenWindow");
                tryCompare(viewer, "fullscreenVisible", true);
                tile = child(viewer.contentItem, "fullscreenTile");
                tryVerify(() => tile.width > 0 && tile.width === viewer.width && tile.height === viewer.height);
                tryCompare(viewer, "active", true);
            }
            const overlay = child(tile, "tileStreamStats");
            tryCompare(overlay, "active", true);
            if (data.key === "me") {
                compare(overlay.outgoing, true);
                compare(overlay.stats.outgoing, false, "the empty snapshot does not know the outgoing direction");
            }
            const copy = child(overlay, "copyStreamStatsButton");
            tryVerify(() => copy.visible && copy.width > 0 && copy.height > 0);
            waitForRendering(copy);
            let clicked = 0;
            let activated = 0;
            copy.clicked.connect(() => ++clicked);
            tile.activated.connect(() => ++activated);
            clipboard.text = "before copy";
            clipboard.selectAll();
            clipboard.copy();
            mouseClick(copy);
            compare(clicked, 1);
            compare(activated, 0);
            compare(call.focusKey, data.key);
            compare(panel.view.fullscreen, data.fullscreen);
            verify(overlay.active);
            clipboard.text = "";
            clipboard.paste();
            if (data.key === "me") {
                verify(clipboard.text.startsWith("YOUR STREAM\n"), "Copy keeps the displayed outgoing direction before statistics arrive");
                verify(clipboard.text.includes("Encoded size / FPS: -- / 0.0"));
                verify(!clipboard.text.includes("Received size:"));
                verify(!clipboard.text.includes("Decoded size:"));
            } else {
                verify(clipboard.text.startsWith("STREAM\n"), "Copy invokes the C++ clipboard method");
                verify(clipboard.text.includes("Received size: --"));
                verify(clipboard.text.includes("Decoded size: --"));
            }
            mouseDoubleClickSequence(copy);
            verify(clicked > 1);
            compare(activated, 0);
            compare(call.focusKey, data.key);
            compare(panel.view.fullscreen, data.fullscreen);
        } finally {
            clipboard.text = previous;
            clipboard.selectAll();
            clipboard.copy();
            clipboard.destroy();
            panel.view.leaveFullscreen();
            panel.destroy();
        }
    }

    function test_streamStatsOnlyFollowTheExpandedStream() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        call.joinStream("p1");
        const panel = callPanel();
        try {
            panel.view.showStreamStats = true;
            const tile = child(panel, "tileGrid").itemAt(2);
            compare(findChild(tile, "tileStreamStats"), null);
            call.toggleFocus(App.TileKind.Stream, "p1");
            tryVerify(() => findChild(tile, "tileStreamStats") !== null);
            tryCompare(child(tile, "tileStreamStats"), "active", true);
            call.clearFocus();
            tryVerify(() => findChild(tile, "tileStreamStats") === null);
        } finally {
            panel.destroy();
        }
    }

    function test_receiverStatsFitTheCompactOverlay() {
        const overlay = load("StreamStatsOverlay", {
            call: sessionCall(),
            compact: true
        }, testCase.Window.contentItem);
        try {
            compare(overlay.width, 280);
            const decoder = child(overlay, "videoDecoder");
            compare(decoder.label, "Local decoder");
            decoder.value = "NVDEC H264 (hardware)";
            const codec = child(overlay, "videoCodec");
            verify(codec.visible);
            compare(codec.label, "Codec");
            codec.value = "video/H264";
            const frames = child(overlay, "receivedVideoFrames");
            frames.value = "60 / 19";
            const delays = child(overlay, "videoDelays");
            delays.value = "47 ms / 85 ms";
            const received = child(overlay, "receivedVideoResolution");
            compare(received.label, "Received size");
            received.value = "3840 × 2160";
            const decoded = child(overlay, "decodedVideoResolution");
            verify(decoded.visible);
            compare(decoded.label, "Decoded size");
            decoded.value = "1920 × 1080";
            const copy = child(overlay, "copyStreamStatsButton");
            verify(copy.visible);
            verify(copy.enabled);
            compare(copy.text, "Copy");
            waitForRendering(overlay);
            for (const line of [decoder, codec, frames, delays, received, decoded]) {
                const label = child(line, "statLabel");
                const value = child(line, "statValue");
                verify(!value.truncated, line.label + " keeps its value visible");
                verify(label.x + label.width <= value.x, line.label + " does not overlap its value");
                verify(line.mapToItem(overlay, 0, line.height).y <= overlay.height - Theme.space8, line.label + " stays inside the panel");
            }
            verify(copy.mapToItem(overlay, 0, 0).x >= Theme.space8, "Copy stays inside the header");
            verify(copy.mapToItem(overlay, copy.width, copy.height).x <= overlay.width - Theme.space8, "Copy keeps its full width visible");
            compare(child(overlay, "videoFrames").label, "V keyframes - s⁻¹");
            verify(child(overlay, "receivedVideoResolution").visible);
            verify(child(overlay, "videoDecodeTime").visible);
        } finally {
            overlay.destroy();
        }
    }

    function test_streamInvitationFitsWithoutOverlappingItsName(data) {
        connectedCall([
            {
                key: "p1",
                label: "Директор Интернета"
            }
        ], ["p1"]);
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            key: "p1",
            label: "Директор Интернета",
            width: data.width,
            height: data.height
        }, testCase.Window.contentItem);
        try {
            waitForRendering(tile);
            const name = child(tile, "tileNamePill");
            const watch = child(tile, "watchStreamButton");
            const avatar = child(tile, "streamPlaceholderAvatar");
            if (watch.visible) {
                verify(!name.visible, "the invitation already names the stream");
                const bottom = watch.mapToItem(tile, 0, watch.height).y;
                verify(bottom <= tile.height - Theme.space8, "the watch button stays inside the tile");
                verify(watch.mapToItem(tile, 0, 0).x >= Theme.space8, "the watch button fits narrow tiles");
                const buttonCenter = watch.parent.mapToItem(tile, watch.parent.width / 2, 0).x;
                verify(Math.abs(buttonCenter - tile.width / 2) <= 0.5, "the buttons stay centered within half a logical pixel");
                const title = child(tile, "streamAnnouncement");
                verify(avatar.mapToItem(tile, 0, avatar.height).y <= title.mapToItem(tile, 0, 0).y);
                verify(title.mapToItem(tile, 0, title.height).y <= watch.mapToItem(tile, 0, 0).y);
            } else {
                compare(name.visible, !tile.minimal, "only minimal tiles replace the name with a tooltip");
                if (avatar.visible)
                    verify(avatar.mapToItem(tile, 0, avatar.height).y <= (name.visible ? name.y : tile.height - Theme.space8));
            }
        } finally {
            tile.destroy();
        }
    }

    function test_theEyeWatchesAStreamAlongsideTheOthers() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            key: "p1"
        }, testCase.Window.contentItem);
        const watch = child(tile, "watchStreamButton");
        const eye = child(tile, "watchAlongsideButton");
        verify(watch.visible);
        verify(eye.visible);
        waitForRendering(tile);
        mouseClick(eye);
        compare(call.watchAlongsideCalls, 1);
        compare(call.joinStreamCalls, 0);
        compare(call.focusKey, "");
        compare(call.row("p1").watching, true);
        tile.destroy();
    }

    function test_expandedTileFollowsItsParticipant() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        const panel = callPanel();
        call.toggleFocus(App.TileKind.Participant, "p1");
        const tile = child(panel, "expandedTile");
        compare(tile.label, "Bob");
        compare(tile.talking, false);
        call.setRow({
            key: "p1",
            label: "Robert",
            camera: true,
            speaking: true
        });
        compare(tile.label, "Robert");
        compare(tile.talking, true);
        compare(videoSinks.sinkCount("cam:p1"), 1);

        call.setRow({
            key: "me",
            streaming: true
        });
        call.toggleFocus(App.TileKind.Stream, "me");
        compare(call.joinStreamCalls, 0);
        const own = child(panel, "expandedTile");
        compare(own.isYou, true);
        compare(own.playing, true);
        compare(videoSinks.sinkCount("me"), 1);
        panel.destroy();
    }

    function test_participantMenuSelfRows() {
        connectedCall([]);
        const menu = openMenu({
            kind: App.TileKind.Participant,
            key: "me",
            isYou: true
        });
        compare(child(menu, "menuMutePeer").visible, false);
        compare(child(menu, "menuVolume").visible, false);

        child(menu, "menuSelfMute").triggered();
        compare(audio.toggleMuteCalls, 1);
        compare(audio.voice, App.VoiceMode.Muted);
        compare(child(menu, "menuSelfMute").checked, true);
        compare(child(menu, "menuSelfDeafen").checked, false);
        child(menu, "menuSelfDeafen").triggered();
        compare(audio.toggleDeafenCalls, 1);
        compare(audio.voice, App.VoiceMode.Deafened);
        compare(child(menu, "menuSelfDeafen").checked, true);
        menu.destroy();
    }

    function test_participantMenuWatchesAStream() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        const menu = openMenu({
            kind: App.TileKind.Stream,
            key: "p1",
            isYou: false
        });
        const watch = child(menu, "menuWatchStream");
        compare(watch.visible, true);
        compare(child(menu, "menuLeaveStream").visible, false);
        watch.triggered();
        compare(call.joinStreamCalls, 1);
        compare(call.row("p1").watching, true);
        tryCompare(menu, "opened", false);
        menu.destroy();
    }

    function test_participantMenuWatchesAStreamAlongside() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        const menu = openMenu({
            kind: App.TileKind.Stream,
            key: "p1",
            isYou: false
        });
        const alongside = child(menu, "menuWatchAlongside");
        compare(alongside.visible, true);
        alongside.triggered();
        compare(call.watchAlongsideCalls, 1);
        compare(call.joinStreamCalls, 0);
        compare(call.row("p1").watching, true);
        tryCompare(menu, "opened", false);
        menu.destroy();
    }

    function test_participantMenuLoadsStoredPreferences() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        call.setPeerVolume("p1", 0.3);
        call.setPeerMuted("p1", true);
        const menu = openMenu({
            kind: App.TileKind.Participant,
            key: "p1",
            isYou: false
        });
        fuzzyCompare(child(menu, "menuVolume").value, 0.3, 0.001);
        compare(child(menu, "menuMutePeer").checked, true);
        menu.destroy();
    }

    function test_participantMenuSliderSetsVolume() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ]);
        const menu = openMenu({
            kind: App.TileKind.Participant,
            key: "p1",
            isYou: false
        });
        const slider = child(menu, "menuVolume");
        tryVerify(() => slider.availableWidth > 0);
        mouseClick(slider, slider.leftPadding + slider.availableWidth * 0.75, slider.height / 2);
        verify(slider.value > 1, "slider value " + slider.value);
        fuzzyCompare(call.peerVolume("p1"), slider.value, 0.001);
        menu.destroy();
    }

    function test_participantMenuClosesWhenItsPeerLeaves() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            },
            {
                key: "p2",
                label: "Carol"
            }
        ], ["p1"]);
        const menu = openMenu({
            kind: App.TileKind.Participant,
            key: "p1",
            isYou: false
        });
        call.removeRow("p2");
        wait(20);
        compare(menu.opened, true);
        call.removeRow("p1");
        tryCompare(menu, "opened", false);

        call.setRow({
            key: "p1",
            label: "Bob",
            streaming: true
        });
        menu.openAt(testCase, 10, 10, {
            kind: App.TileKind.Stream,
            key: "p1",
            isYou: false
        });
        tryCompare(menu, "opened", true);
        endStream("p1");
        tryCompare(menu, "opened", false);
        menu.destroy();
    }

    function test_pausedShareHintIsOnOurOwnStreamOnly() {
        const window = testCase.Window.contentItem;
        const own = mediaTile({
            kind: App.TileKind.Stream,
            key: "me",
            isYou: true
        }, window);
        const other = mediaTile({
            kind: App.TileKind.Stream,
            key: "p1"
        }, window);
        const ownCamera = mediaTile({
            kind: App.TileKind.Participant,
            key: "me",
            isYou: true
        }, window);
        verify(!child(own, "sharingPausedHint").visible);

        media.sharingPaused = true;
        verify(child(own, "sharingPausedHint").visible);
        verify(!child(other, "sharingPausedHint").visible);
        verify(!child(ownCamera, "sharingPausedHint").visible);

        media.sharingPaused = false;
        verify(!child(own, "sharingPausedHint").visible);
        own.destroy();
        other.destroy();
        ownCamera.destroy();
    }

    function test_streamSettingsGearIsOnlyShownOnYourActiveStreamTile() {
        media.sharing = true;
        const window = testCase.Window.contentItem;
        const own = mediaTile({
            kind: App.TileKind.Stream,
            key: "me",
            isYou: true,
            expanded: true
        }, window);
        const other = mediaTile({
            kind: App.TileKind.Stream,
            key: "p1",
            expanded: true
        }, window);
        let requests = 0;
        own.shareSettingsRequested.connect(anchor => {
            compare(anchor, own);
            ++requests;
        });
        const ownControls = child(own, "tileControls");
        const ownSettings = child(own, "shareSettingsButton");
        const otherControls = child(other, "tileControls");
        const otherSettings = child(other, "shareSettingsButton");
        // Expose the hover-only action strip so this test can compare its two delegates.
        ownControls.visible = true;
        otherControls.visible = true;
        verify(ownSettings.visible);
        verify(!otherSettings.visible);
        compare(child(own, "stopStreamButton").visible, true);
        compare(ownSettings.Accessible.name, "Stream settings");
        ownSettings.clicked();
        compare(requests, 1);
        own.destroy();
        other.destroy();
    }

    function test_mainScreenRoutesActiveStreamSettingsGearAndFullscreenPopup() {
        connectedCall([], ["me"]);
        media.sharing = true;
        media.videoTargets = [{ type: 0, id: "1", name: "Display" }];
        media.sharingTargetIndex = 0;
        const screen = load("MainScreen", {
            session: session,
            width: 1100,
            height: 700
        }, testCase.Window.contentItem);
        const panel = child(screen, "contentPanel");
        const view = panel.view;
        compare(findChild(screen, "shareDialog"), null);

        try {
            call.toggleFocus(App.TileKind.Stream, "me");
            const tile = child(panel, "expandedTile");
            mouseMove(tile, tile.width / 2, tile.height / 2);
            const settingsButton = child(tile, "shareSettingsButton");
            tryVerify(() => settingsButton.visible);
            settingsButton.clicked();
            const dialog = child(screen, "shareDialog");
            tryCompare(dialog, "opened", true);
            tryCompare(dialog, "editMode", true);
            compare(dialog.parent, testCase.Window.window.contentItem);
            dialog.close();
            tryCompare(dialog, "visible", false);
            compare(dialog.parent, screen);

            if (Platform.supportsSeparateWindows) {
                tile.fullscreenToggled();
                tryCompare(view, "fullscreen", true);
                const fullscreenWindow = child(panel, "callFullscreenWindow");
                tryCompare(fullscreenWindow, "visible", true);
                const fullscreenTile = child(fullscreenWindow.contentItem, "fullscreenTile");
                mouseMove(fullscreenTile, fullscreenTile.width / 2, fullscreenTile.height / 2);
                const fullscreenSettings = child(fullscreenTile, "shareSettingsButton");
                tryVerify(() => fullscreenSettings.visible);
                fullscreenSettings.clicked();
                tryCompare(dialog, "opened", true);
                tryCompare(dialog, "editMode", true);
                compare(dialog.parent, fullscreenWindow.contentItem);
                dialog.close();
                tryCompare(dialog, "visible", false);
                compare(dialog.parent, screen);
                view.leaveFullscreen();
                tryCompare(view, "fullscreen", false);
            }
        } finally {
            screen.destroy();
        }
    }

    function test_callPopOutMovesTheStageAndCloseReturnsToTheSameCall() {
        if (!Platform.supportsSeparateWindows)
            skip("Call pop-out requires native desktop windows");

        const started = connectedCall([{ key: "p1", label: "Bob" }]);
        const panel = callPanel();
        const owner = testCase.Window.window;
        const stage = child(panel, "callStage");

        try {
            verify(stage !== null);
            const popOutButton = child(panel, "callPopOutButton");
            verify(popOutButton !== null);

            mouseClick(popOutButton);

            tryVerify(() => {
                const window = child(panel, "callPopOutWindow");
                return window !== null && window.visible;
            });
            const popOut = child(panel, "callPopOutWindow");
            verify((popOut.flags & Qt.WindowStaysOnTopHint) !== 0);
            compare(child(popOut.contentItem, "callStage"), stage);
            compare(stage.Window.window, popOut);
            compare(session.call, started);

            session.content = App.Session.Content.Direct;
            tryCompare(panel, "callShown", false);
            owner.showMinimized();
            tryCompare(popOut, "visible", true);
            compare(stage.visible, true);

            popOut.close();

            tryVerify(() => {
                const window = child(panel, "callPopOutWindow");
                return window === null || !window.visible;
            });
            tryVerify(() => stage.Window.window === owner);
            tryCompare(panel, "callShown", true);
            compare(child(panel, "callStage"), stage);
            compare(session.call, started);
            compare(started.state, App.Call.Connected);
        } finally {
            const popOut = child(panel, "callPopOutWindow");
            if (popOut && popOut.visible)
                popOut.close();
            owner.showNormal();
            panel.destroy();
        }
    }

    function test_callPopOutTogglesLinkedChatAndReturnsTheSameComposer() {
        if (!Platform.supportsSeparateWindows)
            skip("Call pop-out requires native desktop windows");

        directory.voiceChannels = [{ id: 10, name: "Lounge" }, { id: 11, name: "Other" }];
        directory.selectedServerId = 1;
        const started = connectedCall([{ key: "p1", label: "Bob" }]);
        const screen = load("MainScreen", { session, width: 1100, height: 700, mobile: false }, testCase.Window.contentItem);
        const popOut = child(screen, "callPopOutWindow");
        const sidebar = child(screen, "voiceChannelChatPanel");
        const loader = child(sidebar, "voiceChannelChatLoader");
        try {
            popOut.width = popOut.minimumWidth;
            mouseClick(child(screen, "callPopOutButton"));
            tryCompare(popOut, "visible", true);
            const button = child(popOut.contentItem, "callPopOutChatButton");
            const chrome = child(popOut.contentItem, "callPopOutChrome");
            const dock = child(popOut.contentItem, "callPopOutChat");
            const originalWidth = popOut.width;
            verify(button.visible && button.activeFocusOnTab);
            compare(dock.visible, false);
            mouseMove(popOut.contentItem, -20, -20);
            button.forceActiveFocus(Qt.TabFocusReason);
            tryCompare(chrome, "opacity", 1);
            keyClick(Qt.Key_Space);
            tryCompare(dock, "visible", true);
            compare(session.messages.calls.find(entry => entry.name === "openChannel").args, [1, 10]);
            compare(sidebar.visible, false);
            tryVerify(() => loader.item !== null);
            compare(loader.item.Window.window, popOut);
            tryCompare(popOut.contentItem, "width", popOut.width);
            compare(dock.x, chrome.width);
            compare(dock.x + dock.width, popOut.width);
            compare(dock.height, popOut.height);
            compare(chrome.width, originalWidth);

            mouseClick(button);
            tryCompare(loader, "active", false);
            tryCompare(popOut, "width", originalWidth);
            tryCompare(popOut.contentItem, "width", originalWidth);
            session.openVoiceChannelChat(1, 11);
            tryCompare(sidebar, "visible", true);
            compare(dock.visible, false);
            mouseClick(button);
            tryCompare(directory, "selectedChannelId", 10);
            tryCompare(dock, "visible", true);
            tryCompare(popOut.contentItem, "width", popOut.width);
            tryVerify(() => loader.item !== null);
            const moveArea = child(loader.item, "chatHeaderMoveArea");
            tryCompare(moveArea, "visible", true);
            let moveRequests = 0;
            moveArea.onPressed.connect(() => ++moveRequests);
            mouseClick(child(loader.item, "chatTitle"));
            compare(moveRequests, 1);
            const actions = child(loader.item, "chatActionsMenu");
            mouseClick(child(loader.item, "chatActionsButton"));
            tryCompare(actions, "opened", true);
            actions.close();
            tryCompare(actions, "visible", false);
            mouseClick(child(loader.item, "closeChatPanelButton"));
            compare(moveRequests, 1);
            tryCompare(dock, "visible", false);
            tryCompare(popOut, "width", originalWidth);
            tryCompare(popOut.contentItem, "width", originalWidth);

            mouseClick(button);
            tryVerify(() => loader.item !== null);
            const input = child(loader.item, "composerInput");
            input.text = "Unsent draft";
            popOut.close();
            tryCompare(sidebar, "visible", true);
            compare(child(loader.item, "chatHeaderMoveArea").visible, false);
            compare(child(loader.item, "composerInput"), input);
            compare(input.text, "Unsent draft");
            compare(input.Window.window, testCase.Window.window);
            compare(session.call, started);
            compare(session.joinVoiceChannelCalls, 0);
            compare(session.leaveCallCalls, 0);
        } finally {
            if (popOut.visible)
                popOut.close();
            screen.destroy();
        }
    }

    function test_callPopOutRightEdgeResizesChatAndLeftEdgeResizesCall() {
        if (!Platform.supportsSeparateWindows)
            skip("Call pop-out requires native desktop windows");
        directory.voiceChannels = [{ id: 10, name: "Lounge" }];
        directory.selectedServerId = 1;
        connectedCall([]);
        const screen = load("MainScreen", { session, width: 1100, height: 700, mobile: false }, testCase.Window.contentItem);
        const popOut = child(screen, "callPopOutWindow");
        try {
            popOut.width = Theme.dp(380);
            mouseClick(child(screen, "callPopOutButton"));
            tryCompare(popOut, "visible", true);
            const stage = child(popOut.contentItem, "callPopOutChrome");
            const chat = child(popOut.contentItem, "callPopOutChat");
            session.openVoiceChannelChat(1, 10);
            tryCompare(chat, "width", Theme.dp(360));
            tryCompare(stage, "width", Theme.dp(380));
            const stageWidths = [];
            stage.widthChanged.connect(() => stageWidths.push(stage.width));
            const grow = (edge, dx) => {
                const x = edge === Qt.LeftEdge ? popOut.x - dx : popOut.x;
                const width = popOut.width + dx;
                popOut.resizeFromEdges(edge, Qt.rect(x, popOut.y, width, popOut.height));
                tryCompare(popOut.contentItem, "width", width);
            };
            grow(Qt.RightEdge, 40);
            tryCompare(chat, "width", Theme.dp(360) + 40);
            compare(stage.width, Theme.dp(380));
            grow(Qt.RightEdge, -60);
            tryCompare(chat, "width", Theme.dp(360) - 20);
            compare(stage.width, Theme.dp(380));
            for (const width of [640, 760, 685, 730, 690, 720])
                popOut.resizeFromEdges(Qt.RightEdge, Qt.rect(popOut.x, popOut.y, Theme.dp(width), popOut.height));
            tryCompare(popOut.contentItem, "width", Theme.dp(720));
            tryCompare(chat, "width", Theme.dp(340));
            compare(stageWidths, [], "Right-edge resizing must never resize the call, even between frames");
            grow(Qt.LeftEdge, 30);
            tryCompare(stage, "width", Theme.dp(380) + 30);
            compare(chat.width, Theme.dp(360) - 20);
            session.closeVoiceChannelChat();
            tryCompare(popOut, "width", Theme.dp(380) + 30);
            grow(Qt.RightEdge, 20);
            tryCompare(stage, "width", Theme.dp(380) + 50);
            compare(chat.visible, false);
        } finally {
            if (popOut.visible)
                popOut.close();
            screen.destroy();
        }
    }

    function test_callPopOutModesFollowSpeakingAndVideo() {
        if (!Platform.supportsSeparateWindows)
            skip("Call pop-out requires native desktop windows");

        const started = connectedCall([
            { key: "p1", label: "Bob", camera: true },
            { key: "p2", label: "Carol" }
        ], ["p2"]);
        const panel = callPanel();
        const stage = child(panel, "callStage");
        const grid = child(stage, "tileGrid");
        const popOut = child(panel, "callPopOutWindow");

        try {
            started.toggleFocus(App.TileKind.Participant, "p1");
            panel.view.stripOpen = false;
            popOut.height = Theme.dp(280);
            mouseClick(child(panel, "callPopOutButton"));
            tryCompare(popOut, "visible", true);
            tryCompare(stage, "count", 4);
            compare(stage.columnMode, true);
            compare(stage.stripShown, false);
            compare(stage.focusedTile.key, "p1");

            const dragArea = child(stage.focusedTile, "tileZoomArea");
            verify(dragArea.dragWindow);
            tryVerify(() => dragArea.width > 0 && dragArea.height > 0);
            const dragStart = dragArea.mapToItem(popOut.contentItem, dragArea.width / 2, dragArea.height / 2);
            mouseDrag(popOut.contentItem, dragStart.x, dragStart.y, 55, 15, Qt.LeftButton);
            verify(dragArea.moved);
            compare(started.focusKey, "p1");

            const chrome = child(popOut.contentItem, "callPopOutChrome");
            const all = child(chrome, "callPopOutLayout-" + App.VisibleTiles.All);
            const speaker = child(chrome, "callPopOutLayout-" + App.VisibleTiles.Speaker);
            const video = child(chrome, "callPopOutLayout-" + App.VisibleTiles.Video);
            compare(all.checked, true);
            compare(speaker.text, "");

            mouseMove(popOut.contentItem, -20, -20);
            tryCompare(chrome, "opacity", 0);
            mouseMove(popOut.contentItem, popOut.width / 2, popOut.height / 2);
            tryCompare(chrome, "opacity", 1);

            const viewport = child(stage, "callPopOutColumnViewport");
            const scrollUp = child(popOut.contentItem, "callPopOutScrollUp");
            const scrollDown = child(popOut.contentItem, "callPopOutScrollDown");
            const first = grid.itemAt(0);
            const second = grid.itemAt(1);
            const third = grid.itemAt(2);
            const fourth = grid.itemAt(3);
            const position = tile => tile.mapToItem(viewport, 0, 0);
            const firstPosition = position(first);
            const secondPosition = position(second);
            compare(viewport.clip, true);
            verify(first.height > 0 && second.height > 0);
            verify(firstPosition.y >= -1);
            verify(secondPosition.y >= firstPosition.y + first.height - 1);
            verify(secondPosition.y + second.height <= viewport.height + 1);
            for (const tile of [second, third, fourth]) {
                fuzzyCompare(position(tile).x, firstPosition.x, 1);
                fuzzyCompare(tile.width, first.width, 1);
            }
            tryVerify(() => first.active && second.active && !third.active && !fourth.active);

            mouseClick(scrollDown);
            tryVerify(() => !first.active && second.active && third.active && !fourth.active);
            tryVerify(() => Math.abs(position(second).y - firstPosition.y) <= 1);
            fuzzyCompare(position(third).y, secondPosition.y, 1);

            mouseClick(scrollUp);
            tryVerify(() => first.active && second.active && !third.active && !fourth.active);
            tryVerify(() => Math.abs(position(first).y - firstPosition.y) <= 1);
            fuzzyCompare(position(second).y, secondPosition.y, 1);

            mouseMove(speaker, speaker.width / 2, speaker.height / 2);
            tryVerify(() => findChild(speaker, "callPopOutTooltip") !== null);
            compare(child(speaker, "callPopOutTooltip").text, "Speaker only");

            started.setSpeaking(["p2"]);
            mouseClick(speaker);
            tryCompare(stage, "count", 1);
            compare(stage.columnMode, false);
            compare(speaker.checked, true);
            compare(grid.itemAt(0).key, "p2");
            started.setSpeaking(["p1", "p2"]);
            compare(grid.itemAt(0).key, "p2");
            started.setSpeaking(["p1"]);
            tryVerify(() => grid.itemAt(0)?.key === "p1");
            started.setSpeaking([]);
            compare(grid.itemAt(0).key, "p1");

            mouseClick(video);
            tryCompare(stage, "count", 2);
            compare(stage.columnMode, false);
            compare(video.checked, true);
            started.setRow({ key: "p1", camera: false });
            tryCompare(stage, "count", 1);
            compare(grid.itemAt(0).isStream, true);
            started.setRow({ key: "p2", streaming: false });
            tryCompare(stage, "count", 0);

            mouseMove(popOut.contentItem, -20, -20);
            tryCompare(chrome, "opacity", 0);

            popOut.close();
            tryCompare(stage, "count", 3);
            compare(started.focusKey, "p1");
        } finally {
            if (popOut.visible)
                popOut.close();
            testCase.Window.window.showNormal();
            panel.destroy();
        }
    }

    function test_callPopOutColumnFitsRowsToHeightAndScale() {
        if (!Platform.supportsSeparateWindows)
            skip("Call pop-out requires native desktop windows");

        connectedCall(Array.from({ length: 7 }, (_, index) => ({
            key: "p" + index,
            label: "Participant " + index
        })));
        const panel = callPanel();
        const stage = child(panel, "callStage");
        const grid = child(stage, "tileGrid");
        const popOut = child(panel, "callPopOutWindow");
        const previousScale = Theme.uiScale;
        const activeRows = () => {
            const rows = [];
            for (let index = 0; index < grid.count; ++index) {
                if (grid.itemAt(index)?.active)
                    rows.push(index);
            }
            return rows.join(",");
        };

        try {
            Theme.uiScale = 1;
            const tallHeight = Theme.dp(780);
            const shortHeight = Theme.dp(280);
            popOut.height = tallHeight;
            mouseClick(child(panel, "callPopOutButton"));
            tryCompare(popOut, "visible", true);
            tryCompare(stage, "count", 8);
            tryCompare(stage, "columnPageSize", 7);
            tryVerify(() => activeRows() === "0,1,2,3,4,5,6");

            Theme.uiScale = 1.5;
            tryCompare(stage, "columnPageSize", 4);
            tryVerify(() => activeRows() === "0,1,2,3");

            Theme.uiScale = 1;
            // The 150% minimum width can leave a 510 px window, which would switch to a row.
            popOut.width = Theme.dp(480);
            popOut.height = shortHeight;
            tryCompare(stage, "horizontalPage", false);
            tryCompare(stage, "columnPageSize", 2);
            stage.scrollColumn(6);
            tryVerify(() => activeRows() === "6,7");

            popOut.height = tallHeight;
            tryCompare(stage, "columnPageSize", 7);
            tryCompare(stage, "columnFirstRow", 1);
            tryVerify(() => activeRows() === "1,2,3,4,5,6,7");
        } finally {
            Theme.uiScale = previousScale;
            if (popOut.visible)
                popOut.close();
            testCase.Window.window.showNormal();
            panel.destroy();
        }
    }

    function test_callPopOutReflowsRowGridAndColumn() {
        if (!Platform.supportsSeparateWindows)
            skip("Call pop-out requires native desktop windows");

        connectedCall(Array.from({ length: 6 }, (_, index) => ({
            key: "p" + index, label: "Participant " + index
        })));
        const panel = callPanel();
        const stage = child(panel, "callStage");
        const grid = child(stage, "tileGrid");
        const popOut = child(panel, "callPopOutWindow");
        const viewport = child(stage, "callPopOutColumnViewport");
        const position = index => grid.itemAt(index).mapToItem(viewport, 0, 0);
        const active = () => Array.from({ length: grid.count }, (_, i) => i)
            .filter(i => grid.itemAt(i)?.active).join(",");
        const previousScale = Theme.uiScale;
        try {
            Theme.uiScale = 1;
            popOut.width = 1320;
            popOut.height = 210;
            mouseClick(child(panel, "callPopOutButton"));
            tryCompare(popOut, "visible", true);
            tryCompare(stage, "count", 7);
            tryVerify(() => active() === "0,1,2,3,4,5,6");
            verify(stage.horizontalPage);
            for (let i = 1; i < grid.count; ++i) {
                fuzzyCompare(position(i).y, 0, 1);
                fuzzyCompare(position(i).x - position(i - 1).x, grid.itemAt(i).width + stage.gap, 1);
            }

            popOut.width = 808;
            tryVerify(() => active() === "0,1,2,3");
            const previous = child(popOut.contentItem, "callPopOutScrollUp");
            const next = child(popOut.contentItem, "callPopOutScrollDown");
            compare(previous.label, "Scroll left");
            compare(next.label, "Scroll right");
            verify(previous.x < next.x);
            mouseClick(next);
            tryVerify(() => active() === "1,2,3,4");
            fuzzyCompare(position(1).x, 0, 1);

            // Drag diagonally across the threshold for two 256 x 144 tiles per axis.
            popOut.width = 536;
            popOut.height = 312;
            tryCompare(stage, "columnFirstRow", 0);
            tryVerify(() => active() === "0,1,2,3");
            compare(next.label, "Scroll down");
            fuzzyCompare(position(1).x, 264, 1);
            fuzzyCompare(position(2).y, 152, 1);
            mouseWheel(grid.itemAt(0), 40, 80, 0, -120);
            tryVerify(() => active() === "2,3,4,5");
            mouseClick(next);
            tryVerify(() => active() === "4,5,6");
            fuzzyCompare(position(6).x, 132, 1);
            fuzzyCompare(position(6).y, 152, 1);
            verify(!next.enabled);

            popOut.width = 808;
            tryVerify(() => active() === "0,1,2,3,4,5,6");
            tryCompare(stage, "columnFirstRow", 0);
            verify(!next.visible);
            popOut.width = 344;
            popOut.height = 664;
            tryVerify(() => active() === "0,1,2,3,4,5");
            fuzzyCompare(position(0).x, position(5).x, 1);
            verify(position(5).y > position(0).y);
        } finally {
            Theme.uiScale = previousScale;
            if (popOut.visible)
                popOut.close();
            testCase.Window.window.showNormal();
            panel.destroy();
        }
    }

    function test_shareDialogUpdatesThumbnailsInPlace() {
        const screen1 = {
            type: 0,
            id: "1",
            name: "Screen 1"
        };
        media.videoTargets = [screen1,
            {
                type: 1,
                id: "42",
                name: "Window"
            }
        ];
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        const grid = child(dialog, "shareTargetGrid");
        tryVerify(() => grid.itemAtIndex(1) !== null);
        const first = grid.itemAtIndex(0);
        const second = grid.itemAtIndex(1);

        media.emitThumbnail(screen1.type, screen1.id, 24, 15);
        compare(grid.itemAtIndex(0), first);
        compare(first.thumbnail, "image://thumbs/0:1");
        const image = child(first, "shareTargetThumbnail");
        tryCompare(image, "status", Image.Ready);
        compare(grid.itemAtIndex(1), second);
        compare(second.thumbnail, "");
        dialog.destroy();
    }

    function test_shareDialogOffersThePortalPickerAsOneTarget() {
        const portal = {
            type: 2,
            id: "7",
            name: ""
        };
        media.videoTargets = [portal];
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        compare(dialog.selectedIndex, 0);
        compare(media.thumbnailCalls, 0);
        const grid = child(dialog, "shareTargetGrid");
        tryVerify(() => grid.itemAtIndex(0) !== null);
        compare(grid.itemAtIndex(0).portal, true);
        compare(grid.itemAtIndex(0).name, "Screen or window");

        dialog.goLive();
        compare(media.startSharingCalls, 1);
        compare(media.lastSharingTarget.type, 2);
        compare(media.lastSharingTarget.id, "7");
        tryCompare(dialog, "opened", false);
        dialog.destroy();
    }

    function test_shareDialogSharesTheSourcesSoundUnlessAnotherIsPicked() {
        media.audioSources = [
            {
                scope: 0,
                id: "",
                name: ""
            },
            {
                scope: 2,
                id: "app-7",
                name: "Player"
            }
        ];
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.audioTargets, "count", 4);
        const source = child(dialog, "shareAudioSource");
        verify(source.visible);
        compare(source.currentIndex, 0);
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.audio, 0);
        compare(media.lastSharingTarget.audioKind, 0);
        tryCompare(dialog, "opened", false);

        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(media, "thumbnailCalls", 2);
        source.currentIndex = 1;
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.audio, 1);
        compare(media.lastSharingTarget.audioKind, 1);
        tryCompare(dialog, "opened", false);

        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(media, "thumbnailCalls", 3);
        compare(source.currentIndex, 0);
        source.currentIndex = 3;
        dialog.selectedIndex = 0;
        dialog.goLive();
        compare(media.lastSharingTarget.audio, 3);
        compare(media.lastSharingTarget.audioKind, 2);
        compare(media.lastSharingTarget.audioScope, 2);
        compare(media.lastSharingTarget.audioTarget, "app-7");
        tryCompare(dialog, "opened", false);

        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(source.currentIndex, 0);
        tryCompare(media, "thumbnailCalls", 4);
        compare(source.currentIndex, 0);
        dialog.destroy();
    }

    function test_shareDialogOffersSoundChoicesEvenWithoutApplications() {
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(dialog.targets, "count", 1);
        compare(dialog.audioTargets.count, 2);
        const source = child(dialog, "shareAudioSource");
        verify(source.visible);
        compare(source.currentIndex, 0);
        dialog.destroy();
    }

    function test_shareDialogRequestsThumbnailsForListedTargets() {
        media.videoTargets = [
            {
                type: 0,
                id: "1",
                name: "Screen 1"
            },
            {
                type: 1,
                id: "42",
                name: "Editor"
            }
        ];
        const dialog = load("ShareDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        tryCompare(media, "thumbnailCalls", 2);
        compare(dialog.selectedIndex, -1);
        dialog.destroy();
    }

    function test_speakersGetAGreenRing() {
        const tile = mediaTile({
            key: "p1",
            kind: App.TileKind.Stream
        }, testCase.Window.contentItem);
        tile.speaking = true;
        compare(tile.border.width, 0);
        tile.destroy();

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
        const sidebar = load("Sidebar", {
            session: session,
            width: 240,
            height: 600
        }, testCase.Window.contentItem);
        tryVerify(() => visibleNamed(sidebar, "memberRow").length === 2);
        compare(visibleNamed(sidebar, "speakingRing").length, 0);
        call.setSpeaking(["p1"]);
        tryVerify(() => visibleNamed(sidebar, "speakingRing").length === 1);
        call.setSpeaking(["me", "p1"]);
        tryVerify(() => visibleNamed(sidebar, "speakingRing").length === 2);
        sidebar.destroy();
    }

    function test_cameraDialogPreviewsAndTurnsTheCameraOn() {
        const dialog = load("CameraDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(media.openPreviewCalls, 1);
        compare(videoSinks.sinkCount("cam:self"), 1);
        const devices = child(dialog, "cameraDeviceBox");
        compare(devices.count, 2);
        compare(devices.currentValue, "cam-a");
        const message = child(dialog, "cameraPreviewMessage");
        verify(message.visible);

        devices.currentIndex = 1;
        devices.activated(1);
        compare(media.lastCameraDevice, "cam-b");

        videoSinks.pushFrame("cam:self", 64, 36);
        tryCompare(dialog, "hasFrame", true);
        compare(message.visible, false);
        compare(child(dialog, "cameraPreview").fillMode, VideoOutput.PreserveAspectFit);

        dialog.accept();
        compare(media.startCameraCalls, 1);
        tryCompare(dialog, "opened", false);
        tryCompare(media, "closePreviewCalls", 1);
        compare(videoSinks.sinkCount("cam:self"), 0);
        dialog.destroy();
    }

    function test_cameraPreviewFollowsWindowVisibilityWhileDialogIsOpen() {
        const win = Qt.createQmlObject(
            'import QtQuick; Window { width: 640; height: 700; visible: true }', testCase);
        const dialog = load("CameraDialog", {}, win.contentItem);
        try {
            dialog.open();
            tryCompare(dialog, "opened", true);
            compare(media.openPreviewCalls, 1);
            win.visibility = Window.Minimized;
            tryCompare(media, "closePreviewCalls", 1);
            compare(videoSinks.sinkCount("cam:self"), 0);
            win.visibility = Window.Windowed;
            tryCompare(media, "openPreviewCalls", 2);
            compare(videoSinks.sinkCount("cam:self"), 1);
            win.hide();
            tryCompare(media, "closePreviewCalls", 2);
            dialog.close();
            tryCompare(dialog, "visible", false);
            win.show();
            tryCompare(win, "visible", true);
            compare(media.openPreviewCalls, 2);
            compare(media.closePreviewCalls, 2);
            compare(videoSinks.sinkCount("cam:self"), 0);
        } finally {
            dialog.destroy();
            win.destroy();
        }
    }

    function test_cameraViewsKeepTheWholeFrame_data() {
        return [
            { tag: "preview_4_3", preview: true, self: true, width: 640, height: 480 },
            { tag: "preview_wide", preview: true, self: true, width: 1280, height: 360 },
            { tag: "remote_4_3", preview: false, self: false, width: 640, height: 480 },
            { tag: "remote_wide", preview: false, self: false, width: 1280, height: 360 },
            { tag: "self_4_3", preview: false, self: true, width: 640, height: 480 },
            { tag: "self_wide", preview: false, self: true, width: 1280, height: 360 }
        ];
    }

    function test_cameraViewsKeepTheWholeFrame(data) {
        const sinkId = data.self ? "cam:self" : "cam:p1";
        const view = data.preview ? load("CameraDialog") : mediaTile({
            key: data.self ? "me" : "p1",
            isYou: data.self,
            camera: true,
            sinkId: sinkId,
            width: 320,
            height: 180
        }, testCase.Window.contentItem);
        if (data.preview) {
            view.open();
            tryCompare(view, "opened", true);
        }
        const video = child(view, data.preview ? "cameraPreview" : "tileVideo");
        videoSinks.pushFrame(sinkId, data.width, data.height);
        tryCompare(video, "videoSize", Qt.size(data.width, data.height));
        tryCompare(video, "visible", true);
        tryVerify(() => video.contentRect.height > 0
            && Math.abs(video.contentRect.width / video.contentRect.height - data.width / data.height) < 0.01,
            5000, "The camera keeps its source aspect ratio");

        const rect = video.contentRect;
        verify(rect.x >= -1 && rect.y >= -1, "The whole frame starts inside the viewport");
        verify(rect.x + rect.width <= video.width + 1, "The frame fits horizontally");
        verify(rect.y + rect.height <= video.height + 1, "The frame fits vertically");
        compare(video.transform[0].xScale, data.self ? -1 : 1);

        if (data.preview) {
            view.close();
            tryCompare(view, "opened", false);
        }
        view.destroy();
        tryVerify(() => videoSinks.sinkCount(sinkId) === 0);
    }

    function test_cameraDialogSaysWhyThereIsNoPicture_data() {
        return [
            {
                tag: "availableDevices",
                devices: [{ id: "cam-a", name: "Front" }]
            },
            {
                tag: "unavailableDevices",
                devices: []
            }
        ];
    }

    function test_cameraDialogSaysWhyThereIsNoPicture(data) {
        media.cameraDevices = data.devices;
        const dialog = load("CameraDialog");
        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(media.openPreviewCalls, 1);
        const turnOn = child(dialog, "cameraOnButton");
        compare(turnOn.enabled, data.devices.length > 0);
        media.failCameraPreview("permission");
        const message = child(dialog, "cameraPreviewMessage");
        verify(message.text.indexOf("allowed") !== -1, message.text);
        compare(turnOn.enabled, false);

        dialog.reject();
        tryCompare(dialog, "opened", false);
        tryCompare(media, "closePreviewCalls", 1);
        compare(media.startCameraCalls, 0);

        dialog.open();
        tryCompare(dialog, "opened", true);
        compare(turnOn.enabled, data.devices.length > 0);
        compare(media.openPreviewCalls, 2);
        dialog.close();
        tryCompare(media, "closePreviewCalls", 2);
        dialog.destroy();
    }

    function test_mediaTileKeepsItsAvatarVisibleDuringResize_data() {
        return [
            { tag: "participant", kind: App.TileKind.Participant, name: "tileAvatar" },
            { tag: "stream placeholder", kind: App.TileKind.Stream, name: "streamPlaceholderAvatar" }
        ];
    }

    function test_mediaTileKeepsItsAvatarVisibleDuringResize(data) {
        const tile = mediaTile({
            kind: data.kind,
            avatarUrl: avatar("blue")
        }, testCase.Window.contentItem);
        const box = child(tile, data.name);
        const fallback = box.children[0];
        verify(box.visible);
        tryCompare(fallback, "visible", false);

        for (const height of [257, 129, 181]) {
            const previousSize = box.width;
            tile.height = height;
            verify(box.width !== previousSize);
            compare(fallback.visible, false, "Loaded avatar must stay visible while the tile resizes");
        }

        tile.avatarUrl = "";
        tryCompare(fallback, "visible", true);
        tile.destroy();
    }

    function test_mediaTileShowsTheCameraInPlaceOfTheAvatar() {
        const tile = mediaTile({
            key: "p1"
        }, testCase.Window.contentItem);
        const video = child(tile, "tileVideo");
        const avatar = child(tile, "tileAvatar");
        compare(tile.cameraShown, false);
        compare(videoSinks.sinkCount("cam:p1"), 0);

        tile.camera = true;
        tile.sinkId = "cam:p1";
        compare(videoSinks.sinkCount("cam:p1"), 1);
        verify(avatar.visible);
        compare(video.visible, false);
        videoSinks.pushFrame("cam:p1", 64, 36);
        tryCompare(video, "visible", true);
        compare(avatar.visible, false);
        compare(video.fillMode, VideoOutput.PreserveAspectFit);
        compare(video.transform[0].xScale, 1);

        const ring = child(tile, "tileRing");
        compare(ring.visible, false);
        tile.speaking = true;
        verify(ring.visible);
        compare(ring.border.width, 3);
        compare(ring.border.color, Theme.green);

        tile.camera = false;
        tile.sinkId = "";
        compare(videoSinks.sinkCount("cam:p1"), 0);
        tryCompare(video, "visible", false);
        verify(avatar.visible);
        tile.destroy();

        const own = mediaTile({
            key: "me",
            isYou: true
        }, testCase.Window.contentItem);
        own.camera = true;
        own.sinkId = "cam:self";
        compare(videoSinks.sinkCount("cam:self"), 1);
        compare(child(own, "tileVideo").transform[0].xScale, -1);
        own.destroy();
        tryVerify(() => videoSinks.sinkCount("cam:self") === 0);
    }

    function test_classicStreamFitsBelowTitleAndZoomsAtPointer_data() {
        return [
            { tag: "classic-98", edge: 2 },
            { tag: "classic-98-graphite", edge: 2 },
            { tag: "classic-hl1", edge: 1 }
        ];
    }

    function test_classicStreamFitsBelowTitleAndZoomsAtPointer(data) {
        const saved = Theme.captureAppearanceState();
        Theme.applyAppearance({}, data.tag === "classic-98" ? "light" : "dark", data.tag);
        const tile = mediaTile({kind: App.TileKind.Stream, sinkId: "p1", expanded: true}, testCase.Window.contentItem);
        try {
            videoSinks.pushFrame("p1", 64, 36);
            tryCompare(tile, "zoomable", true);
            const video = child(tile, "tileVideo");
            const title = child(tile, "classicStreamTitlebar");
            verify(title.visible);
            const rect = video.contentRect;
            const bottom = () => video.mapToItem(tile, rect.x, rect.y + rect.height).y;
            fuzzyCompare(video.mapToItem(tile, rect.x, rect.y).y, title.y + title.height, 0.01);
            fuzzyCompare(bottom(), tile.height - data.edge, 0.01);

            const point = video.mapFromItem(tile, 100, 84);
            mouseWheel(tile, 100, 84, 0, 600);
            verify(tile.zoom > 2);
            compare(video.softwareZoom, tile.zoom);
            const zoomed = video.mapToItem(tile, point.x, point.y);
            fuzzyCompare(zoomed.x, 100, 0.01);
            fuzzyCompare(zoomed.y, 84, 0.01);
            mouseClick(child(tile, "zoomPill"));
            fuzzyCompare(bottom(), tile.height - data.edge, 0.01);
            compare(video.softwareZoom, 1);
            tile.fullscreen = true;
            compare(video.height, tile.height);
            compare(tile.shownPanY, 0);
        } finally {
            tile.destroy();
            Theme.restoreAppearanceState(saved);
        }
    }

    function test_anExpandedStreamZoomsAroundTheCursorAndPans() {
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            key: "p1",
            sinkId: "p1",
            expanded: true
        }, testCase.Window.contentItem);
        let activated = 0;
        tile.activated.connect(() => ++activated);
        videoSinks.pushFrame("p1", 64, 36);
        tryCompare(tile, "zoomable", true);
        const size = physicalScreenSize();
        tryVerify(() => call.tileViewport(tile).width === size.width);
        compare(call.tileViewport(tile).height, size.height);

        mouseWheel(tile, 80, 45, 0, 600);
        verify(tile.zoom > 2);
        fuzzyCompare((80 - tile.shownPanX) / tile.zoom, 80, 0.01);
        fuzzyCompare((45 - tile.shownPanY) / tile.zoom, 45, 0.01);
        verify(child(tile, "zoomPill").visible);
        tryVerify(() => call.tileViewport(tile).width === Math.max(size.width, Math.ceil(320 * Screen.devicePixelRatio * tile.zoom)));
        tryVerify(() => call.tileViewport(tile).height === Math.max(size.height, Math.ceil(180 * Screen.devicePixelRatio * tile.zoom)));

        const before = tile.shownPanX;
        mouseDrag(tile, 160, 90, 40, 0);
        fuzzyCompare(tile.shownPanX, before + 40, 1);
        compare(activated, 0);
        mouseDrag(tile, 160, 90, 2000, 2000);
        compare(tile.shownPanX, 0);
        compare(tile.shownPanY, 0);
        mouseWheel(tile, 80, 45, 0, 120000);
        compare(tile.zoom, tile.maxZoom);

        mouseClick(child(tile, "zoomPill"));
        compare(tile.zoom, 1);
        tryVerify(() => call.tileViewport(tile).width === size.width);
        tryVerify(() => call.tileViewport(tile).height === size.height);
        compare(tile.shownPanX, 0);
        compare(activated, 0);

        tile.expanded = false;
        mouseWheel(tile, 80, 45, 0, 600);
        compare(tile.zoom, 1);
        tile.destroy();
    }

    function test_anExpandedStreamPansWithTwoFingers() {
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            key: "p1",
            sinkId: "p1",
            expanded: true
        }, testCase.Window.contentItem);
        videoSinks.pushFrame("p1", 64, 36);
        tryCompare(tile, "zoomable", true);

        mouseWheel(tile, 160, 90, 0, -30);
        compare(tile.zoom, 1);
        mouseWheel(tile, 160, 90, 0, 240, Qt.NoButton, Qt.ControlModifier);
        verify(tile.zoom > 1.4);
        const zoom = tile.zoom;

        let before = tile.shownPanX;
        mouseWheel(tile, 160, 90, -30, -20);
        fuzzyCompare(tile.shownPanX, before - 15, 0.01);
        compare(tile.zoom, zoom);

        before = tile.shownPanX;
        const touch = touchEvent(tile);
        touch.press(0, tile, 120, 90).press(1, tile, 160, 90).commit();
        for (let step = 1; step <= 6; ++step)
            touch.move(0, tile, 120 + step * 10, 90).move(1, tile, 160 + step * 10, 90).commit();
        touch.release(0, tile, 180, 90).release(1, tile, 220, 90).commit();
        verify(tile.shownPanX > before + 20, "pan " + before + " -> " + tile.shownPanX);
        fuzzyCompare(tile.zoom, zoom, 0.05);
        tile.destroy();
    }

    function test_aDoubleClickTogglesFullScreenAndAHoldOpensTheMenu() {
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            key: "p1",
            sinkId: "p1",
            expanded: true
        }, testCase.Window.contentItem);
        let activated = 0;
        let fullscreen = 0;
        let menus = 0;
        tile.activated.connect(() => ++activated);
        tile.fullscreenToggled.connect(() => ++fullscreen);
        tile.menuRequested.connect(() => ++menus);

        mouseClick(tile, 160, 90);
        compare(activated, 1, "a click leaves an expanded tile at once");
        wait(Qt.styleHints.mouseDoubleClickInterval + 100);
        mouseDoubleClickSequence(tile, 160, 90);
        compare(activated, 2);
        compare(fullscreen, 0, "the second click of a double click does not follow the collapse");

        tile.fullscreen = true;
        wait(Qt.styleHints.mouseDoubleClickInterval + 100);
        mouseDoubleClickSequence(tile, 160, 90);
        compare(fullscreen, 1);
        wait(Qt.styleHints.mouseDoubleClickInterval + 100);
        compare(activated, 2);
        mouseClick(tile, 160, 90);
        compare(activated, 2);
        tryVerify(() => activated === 3);

        mousePress(tile, 160, 90);
        wait(Qt.styleHints.mousePressAndHoldInterval + 200);
        mouseRelease(tile, 160, 90);
        compare(menus, 1);
        wait(Qt.styleHints.mouseDoubleClickInterval + 100);
        compare(activated, 3);

        tile.fullscreen = false;
        tile.expanded = false;
        mouseDoubleClickSequence(tile, 160, 90);
        compare(activated, 4);
        compare(fullscreen, 2);
        tile.destroy();
    }

    function test_aTalkingParticipantAnimatesTheirAvatarWithoutASecondRing() {
        const tile = mediaTile({ speaking: true }, testCase.Window.contentItem);
        const avatar = child(tile, "tileAvatar");
        compare(avatar.animating, true);
        // The tile's own border shows who talks.
        compare(avatar.speaking, false);
        tile.speaking = false;
        compare(avatar.animating, false);
        tile.destroy();
    }

    function test_anExpandedStreamZoomsWithAPinch() {
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            key: "p1",
            sinkId: "p1",
            expanded: true
        }, testCase.Window.contentItem);
        let activated = 0;
        tile.activated.connect(() => ++activated);
        videoSinks.pushFrame("p1", 64, 36);
        tryCompare(tile, "zoomable", true);

        // Two fingers around (160, 90), ending `to` apart after starting `from` apart.
        // The gesture is measured from where it is recognised, a few steps in.
        const pinch = (from, to) => {
            const touch = touchEvent(tile);
            touch.press(0, tile, 160 - from / 2, 90).press(1, tile, 160 + from / 2, 90).commit();
            const steps = Math.abs(to - from) / 20;
            for (let step = 1; step <= steps; ++step) {
                const apart = from + (to - from) * step / steps;
                touch.move(0, tile, 160 - apart / 2, 90).move(1, tile, 160 + apart / 2, 90).commit();
            }
            touch.release(0, tile, 160 - to / 2, 90).release(1, tile, 160 + to / 2, 90).commit();
        };

        pinch(20, 200);
        tryVerify(() => tile.zoom > 2);
        // The point between the fingers stays under them.
        fuzzyCompare((160 - tile.shownPanX) / tile.zoom, 160, 1);
        fuzzyCompare((90 - tile.shownPanY) / tile.zoom, 90, 1);
        verify(child(tile, "zoomPill").visible);
        compare(activated, 0);

        pinch(200, 20);
        tryCompare(tile, "zoom", 1);
        compare(tile.shownPanX, 0);
        compare(activated, 0);

        tile.expanded = false;
        pinch(20, 200);
        compare(tile.zoom, 1);
        tile.destroy();
    }

    function test_ownStreamKeepsItsPreviewWhenEnteringAndLeavingFullscreen_data() {
        return [
            {
                tag: "720p",
                width: 1280,
                height: 720
            },
            {
                tag: "1080p",
                width: 1920,
                height: 1080
            }
        ];
    }

    function test_ownStreamKeepsItsPreviewWhenEnteringAndLeavingFullscreen(data) {
        connectedCall([], ["me"]);
        media.sharing = true;
        const panel = callPanel();
        try {
            const tile = child(panel, "tileGrid").itemAt(1);
            const video = child(tile, "tileVideo");
            const windowedVisibility = panel.Window.window.visibility;
            compare(tile.shownSinkId, tile.sinkId);
            compare(videoSinks.sinkCount(tile.sinkId), 1);
            verify(videoSinks.pushBgraFrame(tile.sinkId, data.width, data.height, "white"));
            tryCompare(video, "visible", true);
            compare(child(tile, "streamPlaceholder").visible, false);
            compare(child(tile, "streamLoadingIndicator").visible, false);
            compare(child(tile, "watchStreamButton").visible, false);
            call.toggleFocus(App.TileKind.Stream, "me");
            compare(child(panel, "expandedTile"), tile);
            compare(child(tile, "fullscreenButton").enabled, true);
            tile.fullscreenToggled();
            compare(panel.view.fullscreen, true);
            compare(tile.fullscreen, false);
            const viewer = child(panel, "callFullscreenWindow");
            tryCompare(viewer, "fullscreenVisible", true);
            verify(viewer.excludeFromCapture);
            compare(panel.Window.window.visibility, windowedVisibility);
            const fullscreenTile = child(viewer.contentItem, "fullscreenTile");
            const fullscreenVideo = child(fullscreenTile, "tileVideo");
            tryCompare(fullscreenTile, "fullscreen", true);
            tryCompare(fullscreenTile, "opacity", 1);
            tryCompare(viewer, "videoPlaying", false);
            tryVerify(() => videoSinks.sinkCount(tile.sinkId) === 1);
            compare(tile.shownSinkId, "");
            compare(tile.hasFrame, false);
            tryCompare(video, "visible", false);
            verify(video.videoSize.width <= 0 && video.videoSize.height <= 0);
            for (const color of [
                {
                    value: "#355b7d",
                    r: 53,
                    g: 91,
                    b: 125
                },
                {
                    value: "#923150",
                    r: 146,
                    g: 49,
                    b: 80
                },
                {
                    value: "#267c45",
                    r: 38,
                    g: 124,
                    b: 69
                }
            ]) {
                verify(videoSinks.pushBgraFrame(tile.sinkId, data.width, data.height, color.value));
                tryCompare(fullscreenVideo, "visible", true);
                tryCompare(viewer, "videoPlaying", true);
                compare(tile.hasFrame, false);
                compare(video.visible, false);
                verify(video.videoSize.width <= 0 && video.videoSize.height <= 0);
                if (testCase.GraphicsInfo.api !== GraphicsInfo.Software) {
                    tryVerify(() => fullscreenVideo.width > 0 && fullscreenVideo.height > 0);
                    waitForRendering(fullscreenVideo);
                    tryVerify(() => {
                        const image = grabImage(fullscreenVideo);
                        const x = fullscreenVideo.width / 2;
                        const y = fullscreenVideo.height / 2;
                        return Math.abs(image.red(x, y) - color.r) <= 2 && Math.abs(image.green(x, y) - color.g) <= 2 && Math.abs(image.blue(x, y) - color.b) <= 2;
                    }, 5000, "fullscreen must present each newly submitted RGB frame");
                }
            }
            tryCompare(viewer, "active", true);
            uiTestHarness.pressEscape(viewer);
            compare(panel.view.fullscreen, false);
            compare(panel.Window.window.visibility, windowedVisibility);
            tryCompare(viewer, "visible", false);
            tryCompare(viewer, "videoPlaying", false);
            call.clearFocus();
            compare(tile.expanded, false);
            compare(videoSinks.sinkCount(tile.sinkId), 1);
            compare(tile.hasFrame, false);
            verify(videoSinks.pushBgraFrame(tile.sinkId, data.width, data.height, "#913b69"));
            tryCompare(video, "visible", true);
            tryCompare(video, "videoSize", Qt.size(data.width, data.height));
            compare(media.sharing, true);
            compare(media.stopSharingCalls, 0);
        } finally {
            panel.view.leaveFullscreen();
            panel.destroy();
        }
    }

    function test_switchingBetweenOwnAndRemoteStreamsKeepsFullscreen() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["me", "p1"]);
        media.sharing = true;
        const panel = callPanel();
        const viewer = child(panel, "callFullscreenWindow");
        let windowedTile = null;
        let entryChecked = false;
        let exitChecked = false;
        let leaving = false;
        const onSinksChanged = () => {
            if (!windowedTile || videoSinks.sinkCount(windowedTile.sinkId) !== 1)
                return;
            if (!leaving && !entryChecked && panel.view.fullscreen && windowedTile.shownSinkId === "") {
                const fullscreenTile = child(viewer.contentItem, "fullscreenTile");
                verify(fullscreenTile !== null && call.tileViewport(fullscreenTile).width > 0
                    && call.tileViewport(fullscreenTile).height > 0,
                    "fullscreen viewport is registered before the preview sink is released");
                entryChecked = true;
            } else if (leaving && !exitChecked && !panel.view.fullscreen) {
                verify(call.tileViewport(windowedTile).width > 0 && call.tileViewport(windowedTile).height > 0,
                    "preview viewport is registered before the fullscreen sink is released");
                exitChecked = true;
            }
        };
        videoSinks.sinksChanged.connect(onSinksChanged);
        try {
            call.toggleFocus(App.TileKind.Stream, "p1");
            windowedTile = child(panel, "expandedTile");
            const windowedVideo = child(windowedTile, "tileVideo");
            verify(child(windowedTile, "fullscreenButton").enabled);
            tryVerify(() => windowedTile.sinkId !== "" && videoSinks.sinkCount(windowedTile.sinkId) === 1);
            verify(videoSinks.pushFrame(windowedTile.sinkId, 640, 360));
            tryCompare(windowedVideo, "visible", true);
            windowedTile.fullscreenToggled();
            compare(panel.view.fullscreen, true);
            const firstRemote = child(viewer.contentItem, "fullscreenTile");
            tryVerify(() => videoSinks.sinkCount(firstRemote.sinkId) === 1);
            verify(entryChecked);
            tryCompare(windowedVideo, "visible", false);
            compare(windowedTile.hasFrame, false);
            verify(windowedVideo.videoSize.width <= 0 && windowedVideo.videoSize.height <= 0);
            tryVerify(() => call.tileViewport(windowedTile).width === undefined);
            tryVerify(() => call.tileViewport(firstRemote).width > 0 && call.tileViewport(firstRemote).height > 0);

            call.toggleFocus(App.TileKind.Stream, "me");
            compare(panel.view.fullscreen, true);
            const own = child(viewer.contentItem, "fullscreenTile");
            compare(own.isYou, true);
            verify(viewer.excludeFromCapture);
            compare(child(own, "fullscreenButton").enabled, true);
            compare(videoSinks.sinkCount(own.sinkId), 1);
            compare(videoSinks.sinkCount(firstRemote.sinkId), 0);
            verify(videoSinks.pushBgraFrame(own.sinkId, 640, 360, "#355b7d"));
            tryCompare(child(own, "tileVideo"), "visible", true);
            call.toggleFocus(App.TileKind.Stream, "p1");
            compare(panel.view.fullscreen, true);
            const remote = child(viewer.contentItem, "fullscreenTile");
            compare(remote, firstRemote);
            verify(!viewer.excludeFromCapture);
            tryVerify(() => remote.sinkId !== "" && videoSinks.sinkCount(remote.sinkId) === 1);
            compare(videoSinks.sinkCount(own.sinkId), 0);
            tryVerify(() => call.tileViewport(remote).width > 0 && call.tileViewport(remote).height > 0);
            verify(videoSinks.pushFrame(remote.sinkId, 1280, 720));
            tryCompare(child(remote, "tileVideo"), "visible", true);
            compare(windowedTile.hasFrame, false);
            tryCompare(viewer, "active", true);
            leaving = true;
            uiTestHarness.pressEscape(viewer);
            compare(panel.view.fullscreen, false);
            verify(exitChecked);
            compare(videoSinks.sinkCount(windowedTile.sinkId), 1);
            compare(windowedTile.hasFrame, false);
            verify(videoSinks.pushFrame(windowedTile.sinkId, 320, 180, 100));
            tryCompare(windowedVideo, "visible", true);
            tryCompare(windowedVideo, "videoSize", Qt.size(320, 180));
            tryVerify(() => call.tileViewport(windowedTile).width > 0 && call.tileViewport(windowedTile).height > 0);
        } finally {
            videoSinks.sinksChanged.disconnect(onSinksChanged);
            panel.view.leaveFullscreen();
            panel.destroy();
        }
    }

    function test_ownFullscreenClosesWhenTheOwnerHidesOrTheViewerCloses() {
        connectedCall([], ["me"]);
        media.sharing = true;
        const panel = callPanel();
        const owner = panel.Window.window;
        try {
            call.toggleFocus(App.TileKind.Stream, "me");
            const tile = child(panel, "expandedTile");
            const viewer = child(panel, "callFullscreenWindow");
            tile.fullscreenToggled();
            tryCompare(viewer, "visible", true);
            owner.hide();
            tryCompare(panel.view, "fullscreen", false);
            tryCompare(viewer, "visible", false);

            owner.show();
            tile.fullscreenToggled();
            tryCompare(viewer, "visible", true);
            verify(viewer.close());
            tryCompare(panel.view, "fullscreen", false);
            tryCompare(viewer, "visible", false);
            compare(media.sharing, true);
            compare(media.stopSharingCalls, 0);
        } finally {
            panel.view.leaveFullscreen();
            owner.show();
            panel.destroy();
        }
    }

    function test_pendingFullscreenEntryIsCancelled_data() {
        return [
            { tag: "leave", endCall: false },
            { tag: "destroyView", endCall: true }
        ];
    }

    function test_pendingFullscreenEntryIsCancelled(data) {
        failOnWarning(/^(?!.*Cannot open: qrc:\/icons\/)(?!Couldn't (load|resolve) (va|pipewire))/);
        connectedCall([{ key: "p1", label: "Bob" }], ["p1"]);
        const panel = callPanel();
        try {
            call.toggleFocus(App.TileKind.Stream, "p1");
            const stage = child(panel, "callStage");
            const tile = child(panel, "expandedTile");
            const video = child(tile, "tileVideo");
            tryVerify(() => tile.sinkId !== "" && videoSinks.sinkCount(tile.sinkId) === 1);
            const sinkId = tile.sinkId;
            tile.fullscreenToggled();
            compare(panel.view.fullscreen, true);
            compare(stage.visible, true);
            if (data.endCall)
                session.endCall();
            else
                panel.view.leaveFullscreen();
            wait(0);
            wait(0);
            if (data.endCall) {
                compare(panel.view, null);
                compare(videoSinks.sinkCount(sinkId), 0);
                verify(findChild(panel, "callFullscreenWindow") === null);
            } else {
                compare(panel.view.fullscreen, false);
                compare(stage.visible, true);
                compare(videoSinks.sinkCount(sinkId), 1);
                verify(videoSinks.pushFrame(sinkId, 320, 180, 100));
                tryCompare(video, "visible", true);
            }
        } finally {
            if (panel.view)
                panel.view.leaveFullscreen();
            panel.destroy();
        }
    }

    function test_ownStreamReleasesHiddenSinksAndResumesWithAFreshFrame() {
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            key: "me",
            sinkId: "me",
            isYou: true
        }, testCase.Window.contentItem);
        const video = child(tile, "tileVideo");
        try {
            verify(videoSinks.pushBgraFrame("me", 320, 180, "#355b7d"));
            tryCompare(video, "visible", true);
            tile.visible = false;
            compare(videoSinks.sinkCount("me"), 0);
            compare(tile.hasFrame, false);
            tile.visible = true;
            compare(videoSinks.sinkCount("me"), 1);
            compare(tile.hasFrame, false);
            verify(videoSinks.pushBgraFrame("me", 320, 180, "#913b69"));
            tryCompare(video, "visible", true);
            tile.active = false;
            compare(videoSinks.sinkCount("me"), 0);
            tile.active = true;
            compare(videoSinks.sinkCount("me"), 1);
            tile.ended = true;
            compare(videoSinks.sinkCount("me"), 0);
            compare(tile.hasFrame, false);
        } finally {
            tile.destroy();
        }
    }

    function test_recapturingOwnStreamDoesNotChangeItsColors_data() {
        return [
            {
                tag: "preview",
                fullscreen: false
            },
            {
                tag: "fullscreen",
                fullscreen: true
            }
        ];
    }

    function test_recapturingOwnStreamDoesNotChangeItsColors(data) {
        if (testCase.GraphicsInfo.api === GraphicsInfo.Software)
            skip("VideoOutput pixel checks need the RHI renderer");
        const tile = mediaTile({
            kind: App.TileKind.Stream,
            key: "me",
            sinkId: "me",
            isYou: true,
            expanded: data.fullscreen,
            fullscreen: data.fullscreen
        }, testCase.Window.contentItem);
        const video = child(tile, "tileVideo");
        let frames = 0;
        const onRecaptured = () => ++frames;
        videoSinks.frameRecaptured.connect(onRecaptured);
        try {
            verify(videoSinks.pushBgraFrame("me", 320, 180, "#355b7d"));
            tryCompare(video, "visible", true);
            for (let i = 0; i < 24; ++i) {
                verify(videoSinks.recaptureFrame("me", video));
                tryVerify(() => frames > i);
            }
            const image = grabImage(video);
            fuzzyCompare(image.red(160, 90), 53, 1);
            fuzzyCompare(image.green(160, 90), 91, 1);
            fuzzyCompare(image.blue(160, 90), 125, 1);
        } finally {
            videoSinks.frameRecaptured.disconnect(onRecaptured);
            tile.destroy();
        }
    }

    function test_pictureInPictureControlsKeepStreamAudioSeparateAndReturnToClient() {
        connectedCall([{key: "p1", label: "<b>Bob</b>"}], ["p1"]);
        call.watchAlongside("p1");
        const panel = callPanel();
        try {
            call.openStream("p1");
            const tile = child(panel, "expandedTile");
            mouseMove(tile, tile.width / 2, tile.height / 2);
            const button = child(tile, "pictureInPictureButton");
            tryCompare(button, "visible", true);
            mouseClick(button);
            tryCompare(call, "pictureInPictureKey", "p1");
            const stage = child(panel, "callStage");
            tryCompare(stage, "enlarged", false);
            compare(call.row("p1").watching, true);
            const grid = child(stage, "tileGrid");
            for (let index = 0; index < grid.count; ++index)
                verify(grid.itemAt(index).kind !== App.TileKind.Stream || grid.itemAt(index).key !== "p1");
            const viewer = child(panel, "broadcastPictureInPicture");
            tryCompare(viewer, "visible", true);
            compare(viewer.transientParent, null);
            verify((viewer.flags & Qt.WindowStaysOnTopHint) !== 0);
            const surface = child(viewer.contentItem, "pictureInPictureTile");
            compare(surface.label, "<b>Bob</b>");
            compare(viewer.label, "<b>Bob</b>'s stream");
            compare(surface.boundSinkId, "p1");
            verify(videoSinks.pushBgraFrame("p1", 640, 360, "#355b7d"));
            tryCompare(surface, "hasFrame", true);
            tryVerify(() => call.tileViewport(surface).width > 0);

            const mute = child(viewer.contentItem, "pictureInPictureMute");
            mouseClick(mute);
            compare(call.streamMuted("p1"), true);
            compare(call.peerMuted("p1"), false);
            compare(viewer.audioMuted, true);
            call.setStreamMuted("p1", false);
            compare(viewer.audioMuted, false);

            viewer.width = viewer.minimumWidth;
            viewer.height = viewer.minimumHeight;
            const back = child(viewer.contentItem, "pictureInPictureReturn");
            const stop = child(viewer.contentItem, "pictureInPictureStop");
            verify(back.x >= 0 && stop.x + stop.width <= stop.parent.width);
            mouseClick(back);
            tryCompare(call, "pictureInPictureKey", "");
            compare(call.focusKey, "p1");
            compare(call.row("p1").watching, true);
            tryCompare(stage, "enlarged", true);
        } finally {
            call.pictureInPictureKey = "";
            panel.destroy();
        }
    }

    function test_pictureInPictureSurvivesNavigationMinimizeAndTargetReplacement() {
        connectedCall([{key: "p1", label: "Bob"}, {key: "p2", label: "Carol"}], ["p1", "p2"]);
        call.watchAlongside("p1");
        const panel = callPanel();
        const owner = testCase.Window.window;
        try {
            panel.openPictureInPicture("p1");
            const viewer = child(panel, "broadcastPictureInPicture");
            const surface = child(viewer.contentItem, "pictureInPictureTile");
            owner.showMinimized();
            tryCompare(viewer, "visible", true);
            compare(surface.boundSinkId, "p1");
            tryVerify(() => call.tileViewport(surface).width > 0);
            owner.showNormal();
            viewer.showMinimized();
            tryCompare(surface, "active", false);
            tryVerify(() => !call.tileViewport(surface).width);
            viewer.showNormal();
            tryCompare(surface, "active", true);
            tryVerify(() => call.tileViewport(surface).width > 0);

            call.openStream("p2");
            tryCompare(call, "focusKey", "p2");
            tryCompare(call.row("p1"), "watching", true);
            compare(call.pictureInPictureKey, "p1");
            compare(viewer.tile.key, "p1");
            call.leaveStreams();
            compare(call.row("p1").watching, true);

            call.watchAlongside("p2");
            panel.openPictureInPicture("p2");
            compare(child(panel, "broadcastPictureInPicture"), viewer);
            tryVerify(() => viewer.tile !== null && viewer.tile.key === "p2");
            compare(viewer.tile.boundSinkId, "p2");
            viewer.close();
            tryCompare(call, "pictureInPictureKey", "");
            compare(call.row("p2").watching, true);
        } finally {
            owner.showNormal();
            call.pictureInPictureKey = "";
            panel.destroy();
        }
    }

    function test_pictureInPictureStopsAndCleansUpWhenSourceOrCallEnds_data() {
        return [{tag: "stop"}, {tag: "ended"}, {tag: "left"}, {tag: "call"}];
    }

    function test_pictureInPictureStopsAndCleansUpWhenSourceOrCallEnds(data) {
        const started = connectedCall([{key: "p1", label: "Bob"}], ["p1", "me"]);
        started.watchAlongside("p1");
        const panel = callPanel();
        try {
            panel.openPictureInPicture("me");
            compare(started.pictureInPictureKey, "");
            panel.openPictureInPicture("p1");
            const viewer = child(panel, "broadcastPictureInPicture");
            const surface = child(viewer.contentItem, "pictureInPictureTile");
            tryVerify(() => started.tileViewport(surface).width > 0);
            if (data.tag === "stop") {
                mouseClick(child(viewer.contentItem, "pictureInPictureStop"));
                compare(started.row("p1").watching, false);
            } else if (data.tag === "ended") {
                started.setRow({key: "p1", streaming: false, watching: false});
            } else if (data.tag === "left") {
                started.removeRow("p1");
            } else {
                started.state = App.Call.Ended;
            }
            tryCompare(started, "pictureInPictureKey", "");
            tryVerify(() => findChild(panel, "broadcastPictureInPicture") === null);
        } finally {
            started.pictureInPictureKey = "";
            panel.destroy();
        }
    }

    function test_ownCameraStillAllowsFullscreen() {
        connectedCall([]);
        call.setRow({
            key: "me",
            camera: true
        });
        const panel = callPanel();
        try {
            call.toggleFocus(App.TileKind.Participant, "me");
            const tile = child(panel, "expandedTile");
            verify(child(tile, "fullscreenButton").enabled);
            tile.fullscreenToggled();
            compare(panel.view.fullscreen, true);
            const viewer = child(panel, "callFullscreenWindow");
            tryCompare(viewer, "active", true);
            uiTestHarness.pressEscape(viewer);
            compare(panel.view.fullscreen, false);
        } finally {
            panel.view.leaveFullscreen();
            panel.destroy();
        }
    }

    function test_fullscreenSwitchesBetweenStreamAndGrid_data() {
        return [
            {
                tag: "own",
                key: "me"
            },
            {
                tag: "remote",
                key: "p1"
            }
        ];
    }

    function test_fullscreenSwitchesBetweenStreamAndGrid(data) {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["me", "p1"]);
        media.sharing = true;
        const panel = callPanel();
        try {
            call.toggleFocus(App.TileKind.Stream, data.key);
            const stage = child(panel, "callStage");
            const originalParent = stage.parent;
            const windowedSize = Qt.size(stage.width, stage.height);
            let tile = child(panel, "expandedTile");
            verify(child(tile, "fullscreenButton") !== null);

            tile.fullscreenToggled();
            compare(panel.view.fullscreen, true);
            compare(stage.parent, originalParent);
            compare(Qt.size(stage.width, stage.height), windowedSize);
            const viewer = child(panel, "callFullscreenWindow");
            tryCompare(viewer, "fullscreenVisible", true);
            const fullTile = child(viewer.contentItem, "fullscreenTile");
            const fullscreenStage = child(viewer.contentItem, "fullscreenStage");
            const grid = child(fullscreenStage, "fullscreenTileGrid");
            const focusedIndex = fullscreenStage.focusedRow;
            const exitButton = child(viewer.contentItem, "fullscreenExitButton");
            tryVerify(() => fullTile.width > 0 && fullTile.width === viewer.width && fullTile.height === viewer.height);
            compare(fullTile.fullscreen, true);
            tryCompare(stage, "visible", false);
            compare(tile.shownSinkId, "");
            compare(tile.hasFrame, false);
            compare(videoSinks.sinkCount(fullTile.sinkId), 1);
            if (!fullTile.isYou) {
                tryVerify(() => call.tileViewport(tile).width === undefined);
                tryVerify(() => call.tileViewport(fullTile).width > 0 && call.tileViewport(fullTile).height > 0);
            }

            mouseClick(fullTile, fullTile.width / 2, fullTile.height / 2, Qt.LeftButton);
            tryCompare(call, "focusKey", "");
            compare(panel.view.fullscreen, true);
            compare(viewer.fullscreenVisible, true);
            verify(viewer.excludeFromCapture, "the grid keeps our own preview excluded from capture");
            tryCompare(exitButton, "visible", true);
            compare(grid.count, stage.count);
            for (let index = 0; index < grid.count; ++index) {
                const gridTile = grid.itemAt(index);
                verify(gridTile.visible);
                verify(gridTile.width > 0 && gridTile.height > 0);
                if (gridTile.isStream && gridTile.playing) {
                    compare(videoSinks.sinkCount(gridTile.sinkId), 1);
                    if (!gridTile.isYou)
                        tryVerify(() => call.tileViewport(gridTile).width > 0 && call.tileViewport(gridTile).height > 0);
                }
            }
            const stream = grid.itemAt(focusedIndex);
            compare(stream, fullTile, "switching layouts keeps the same video tile");
            verify(videoSinks.pushBgraFrame(stream.sinkId, 640, 360, "#355b7d"));
            tryCompare(child(stream, "tileVideo"), "visible", true);
            mouseClick(stream, stream.width / 2, stream.height / 2, Qt.LeftButton);
            tryCompare(call, "focusKey", data.key);
            compare(panel.view.fullscreen, true);
            tryVerify(() => stream.width === viewer.width && stream.height === viewer.height);
            compare(stream.fullscreen, true);
            verify(!exitButton.visible);
            compare(videoSinks.sinkCount(stream.sinkId), 1);
            if (!stream.isYou)
                tryVerify(() => call.tileViewport(stream).width > 0 && call.tileViewport(stream).height > 0);

            tryCompare(viewer, "active", true);
            uiTestHarness.pressEscape(viewer);
            compare(panel.view.fullscreen, false);
            compare(call.focusKey, data.key);
            verify(stage.parent !== panel.Window.contentItem);
            compare(stage.visible, true);
            compare(videoSinks.sinkCount(tile.sinkId), 1);
            compare(tile.hasFrame, false);
            verify(videoSinks.pushBgraFrame(tile.sinkId, 320, 180, "#913b69"));
            tryCompare(child(tile, "tileVideo"), "visible", true);
            keyClick(Qt.Key_Escape);
            tryCompare(panel.view, "enlarged", false);

            call.toggleFocus(App.TileKind.Stream, data.key);
            tile = child(panel, "expandedTile");
            tile.fullscreenToggled();
            compare(panel.view.fullscreen, true);
            call.clearFocus();
            compare(panel.view.fullscreen, true);
            const gridExitButton = child(viewer.contentItem, "fullscreenExitButton");
            tryCompare(gridExitButton, "visible", true);
            mouseClick(gridExitButton);
            tryCompare(panel.view, "fullscreen", false);
            compare(media.sharing, true);
            compare(media.stopSharingCalls, 0);
        } finally {
            panel.view.leaveFullscreen();
            panel.destroy();
        }
    }

    function test_escapeLeavesTheEnlargedTileAfterClosingAMenu() {
        connectedCall([
            {
                key: "p1",
                label: "Bob"
            }
        ], ["p1"]);
        const panel = callPanel();
        const grid = child(panel, "tileGrid");
        tryVerify(() => grid.itemAt(2) !== null);
        call.toggleFocus(App.TileKind.Stream, "p1");
        compare(panel.view.enlarged, true);

        const menu = child(panel, "participantMenu");
        menu.openAt(panel, 20, 20, {
            kind: App.TileKind.Stream,
            key: "p1"
        });
        tryCompare(menu, "opened", true);
        keyClick(Qt.Key_Escape);
        tryCompare(menu, "visible", false);
        compare(panel.view.enlarged, true, "the first Escape only closes the menu");

        keyClick(Qt.Key_Escape);
        tryCompare(panel.view, "enlarged", false);
        panel.destroy();
    }

    function test_voiceStatsPopupShowsTheScreenEncoderOnlyWhileSharing() {
        const started = connectedCall([]);
        const panel = load("VoiceStatusPanel", {
            call: started,
            width: 240,
            height: 94
        }, testCase.Window.contentItem);
        child(panel, "voiceStatsButton").clicked(null);
        const row = child(panel, "screenEncoder");
        compare(row.value, "");
        started.setStats({
            screenEncoder: "NVENC",
            screenEncoderHardware: true
        });
        compare(row.value, "NVENC (hardware)");
        started.setStats({
            screenEncoder: "libaom",
            screenEncoderHardware: false
        });
        compare(row.value, "libaom (software)");
        started.setStats({});
        compare(row.value, "");
        panel.destroy();
    }

    function test_voiceStatsPopupTogglesFromTheSignalButton() {
        const started = connectedCall([]);
        const panel = load("VoiceStatusPanel", {
            call: started,
            width: 240,
            height: 94
        }, testCase.Window.contentItem);
        const button = child(panel, "voiceStatsButton");
        mouseClick(button);
        const stats = child(panel, "voiceStatsPopup");
        tryCompare(stats, "opened", true);
        compare(stats.width, panel.width - 16);
        verify(stats.y < 0, "the popup opens above the panel");

        mouseClick(button);
        tryCompare(stats, "visible", false);
        mouseClick(button);
        tryCompare(stats, "opened", true);
        keyClick(Qt.Key_Escape);
        tryCompare(stats, "visible", false);
        panel.destroy();
    }

    function test_contentPanelShowsTheViewOfTheSessionContent() {
        const panel = load("ContentPanel", { session: session, width: 900, height: 600 },
                           testCase.Window.contentItem);
        const welcome = child(panel, "serverWelcomeLoader");
        const chat = child(panel, "chatViewLoader");
        const callLoader = child(panel, "activeCallViewLoader");
        tryCompare(child(panel, "homeChatsLoader"), "active", true);
        compare(welcome.active, false);
        compare(chat.active, false);
        compare(callLoader.active, false);

        session.content = App.Session.Content.Direct;
        tryCompare(chat, "active", true);
        compare(welcome.active, false);
        compare(panel.membersToggleShown, false);
        compare(chat.item.headerInset, 0);

        session.content = App.Session.Content.TextChannel;
        compare(chat.active, true);
        compare(panel.membersToggleShown, true);
        compare(chat.item.headerInset, Theme.controlHeightCompact + Theme.space16);
        panel.membersVisible = true;
        compare(chat.item.headerInset, 0);
        panel.membersVisible = false;

        connectedCall([]);
        tryCompare(session, "content", App.Session.Content.VoiceChannel);
        tryCompare(callLoader, "active", true);
        compare(callLoader.visible, true);
        compare(chat.visible, false);
        compare(chat.active, true);
        compare(welcome.active, false);
        compare(panel.membersToggleShown, true);
        verify(Qt.colorEqual(panel.color, Theme.callBackground));

        session.content = App.Session.Content.Direct;
        tryCompare(chat, "active", true);
        compare(callLoader.active, true);
        compare(callLoader.visible, false);
        verify(Qt.colorEqual(panel.color, Theme.bgPrimary));

        session.content = App.Session.Content.ServerHome;
        tryCompare(welcome, "active", true);
        compare(callLoader.active, true);
        compare(callLoader.visible, false);
        compare(panel.membersToggleShown, true);

        session.showCallChannel();
        tryCompare(callLoader, "visible", true);
        panel.destroy();
    }

    function test_voiceChannelPreviewShowsChatAndRequiresExplicitJoin() {
        directory.voiceChannels = [{ id: 10, name: "Lounge" }];
        directory.selectedServerId = 1;
        directory.selectChannel(10);
        const panel = callPanel();
        const preview = child(panel, "voiceChannelPreviewLoader");
        tryCompare(preview, "active", true);
        tryCompare(child(preview.item, "voicePreviewChannelName"), "text", "Lounge");
        compare(child(preview.item, "voicePreviewJoinButton").text, "Join");
        compare(session.joinVoiceChannelCalls, 0);

        mouseClick(child(preview.item, "voicePreviewChatButton"));
        compare(session.voiceChannelChatOpen, true);
        compare(session.joinVoiceChannelCalls, 0);
        session.closeVoiceChannelChat();
        compare(session.content, App.Session.Content.VoiceChannelPreview);
        compare(session.joinVoiceChannelCalls, 0);

        mouseClick(child(preview.item, "voicePreviewJoinButton"));
        compare(session.joinVoiceChannelCalls, 1);
        compare(session.lastJoinedServerId, 1);
        compare(session.lastJoinedChannelId, 10);
        panel.destroy();
    }

    function test_voiceChatDividerResizesBothPanels_data() {
        return [
            { tag: "preview", joined: false, detached: false },
            { tag: "call", joined: true, detached: false },
            { tag: "popOut", joined: true, detached: true }
        ];
    }

    function test_voiceChatDividerResizesBothPanels(data) {
        if (data.detached && !Platform.supportsSeparateWindows)
            skip("Call pop-out requires native desktop windows");
        directory.voiceChannels = [{ id: 10, name: "Lounge" }];
        directory.selectedServerId = 1;
        if (data.joined)
            connectedCall([]);
        directory.selectChannel(10);
        const screen = load("MainScreen", { session, width: 1100, height: 700, mobile: false }, testCase.Window.contentItem);
        const popOut = data.detached ? child(screen, "callPopOutWindow") : null;
        try {
            if (popOut) {
                mouseClick(child(screen, "callPopOutButton"));
                tryCompare(popOut, "visible", true);
            }
            const host = popOut ? popOut.contentItem : screen;
            const chat = child(host, popOut ? "callPopOutChat" : "voiceChannelChatPanel");
            const stage = child(host, popOut ? "callPopOutChrome" : "contentPanel");
            const handle = child(chat, "voiceChatResizeHandle");
            session.openVoiceChannelChat(1, 10);
            tryCompare(handle, "visible", true);
            tryCompare(chat, "width", Theme.dp(360));
            const windowWidth = host.width;
            const initialStageWidth = stage.width;
            const drag = dx => {
                const point = handle.mapToItem(host, handle.width / 2, handle.height / 2);
                mousePress(host, point.x, point.y);
                mouseMove(host, point.x + Math.sign(dx) * 20, point.y);
                mouseMove(host, point.x + dx, point.y);
                mouseRelease(host, point.x + dx, point.y);
                wait(Qt.styleHints.mouseDoubleClickInterval + 50);
                compare(host.width, windowWidth);
                compare(chat.x + chat.width, windowWidth);
                compare(stage.x + stage.width, chat.x);
            };
            drag(-50);
            tryCompare(chat, "width", Theme.dp(360) + 50);
            compare(stage.width, initialStageWidth - 50);
            drag(-200);
            tryCompare(stage, "width", Theme.dp(340));
            drag(300);
            tryCompare(chat, "width", Theme.dp(280));
            session.closeVoiceChannelChat();
            tryCompare(handle, "visible", false);
            session.openVoiceChannelChat(1, 10);
            tryCompare(chat, "width", Theme.dp(280));
            const point = handle.mapToItem(host, handle.width / 2, handle.height / 2);
            mouseDoubleClickSequence(host, point.x, point.y);
            tryCompare(chat, "width", Theme.dp(360));
            compare(session.joinVoiceChannelCalls, 0);
            compare(session.leaveCallCalls, 0);
        } finally {
            if (popOut && popOut.visible)
                popOut.close();
            screen.destroy();
        }
    }

    function test_voiceChannelChatPanelSharesTheCallAndClosesWithoutLeavingCall() {
        directory.voiceChannels = [{ id: 10, name: "Lounge" }];
        directory.selectedServerId = 1;
        const started = connectedCall([]);
        session.openVoiceChannelChat(1, 10);
        const screen = load("MainScreen", {
            session: session,
            width: 1100,
            height: 700,
            mobile: false
        }, testCase.Window.contentItem);
        const contentPanel = child(screen, "contentPanel");
        const callLoader = child(contentPanel, "activeCallViewLoader");
        const chatPanel = child(screen, "voiceChannelChatPanel");
        const chatLoader = child(chatPanel, "voiceChannelChatLoader");
        tryCompare(chatPanel, "visible", true);
        tryCompare(chatLoader, "active", true);
        verify(chatPanel.width >= Theme.dp(280));
        tryCompare(callLoader, "visible", true);
        verify(child(screen, "voiceCallChatButton").visible);
        verify(contentPanel.callShown);
        tryVerify(() => chatLoader.item !== null);
        const close = child(chatLoader.item, "closeChatPanelButton");
        verify(close.visible);
        mouseClick(close);
        tryCompare(chatPanel, "visible", false);
        tryCompare(chatLoader, "active", false);
        compare(session.voiceChannelChatOpen, false);
        compare(session.call, started);
        tryCompare(callLoader, "visible", true);

        screen.membersOpen = false;
        const chatButton = child(screen, "voiceCallChatButton");
        const membersButton = child(screen, "membersToggleButton");
        tryCompare(membersButton, "visible", true);
        const chatButtonEdge = chatButton.mapToItem(screen, chatButton.width, 0).x;
        verify(chatButtonEdge <= membersButton.mapToItem(screen, 0, 0).x);
        mouseClick(chatButton);
        tryCompare(session, "voiceChannelChatOpen", true);
        compare(session.call, started);
        screen.destroy();
    }
}
