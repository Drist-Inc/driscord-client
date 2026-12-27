pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtTest
import driscord
import driscord as App

// This suite checks activity UI and host lifecycle through MockCefBrowser.
// CEF renderer relay behavior is covered by test_relay_cef.mjs, GPU scene
// composition by test_cef_gpu_frames, and browser security policy by C++ tests.
// Mock-backed assertions here do not claim to exercise Chromium navigation.
UiTestCase {
    id: testCase
    name: "Activities"

    Component {
        id: mobileReturnSpy
        SignalSpy { signalName: "returnFromPictureInPictureRequested" }
    }

    function test_mobileHostAcceptsActivityPanelContract() {
        prepareActivity();
        const component = Qt.createComponent(Qt.resolvedUrl("../../../qml/mobile/ActivityHost.qml"));
        compare(component.status, Component.Ready, component.errorString());
        const activity = session.activities.currentSession;
        const host = createTemporaryObject(component, testCase, {
            session: activity,
            bridge: activity.bridge,
            clientSession: session,
            media: media,
            videoSinks: videoSinks,
            width: 400,
            height: 300
        });
        verify(host !== null, component.errorString());
        compare(host.session, activity);
        compare(host.bridge, activity.bridge);
        compare(host.clientSession, session);
        compare(host.media, media);
        compare(host.videoSinks, videoSinks);
        const returned = createTemporaryObject(mobileReturnSpy, testCase, {target: host});
        verify(returned.valid);
        host.returnFromPictureInPictureRequested();
        compare(returned.count, 1);
        verify(controlWithText(host, "Activities are not available on mobile devices.") !== null);
    }

    function prepareActivity(appId, appName) {
        connectedCall([]);
        session.activities.apps = [{
            appId: appId ?? "board",
            name: appName ?? "<b>Board game</b>",
            running: false,
            participantCount: 0
        }];
        session.activities.open();
        session.activities.choose(appId ?? "board");
        compare(session.activities.joined, true);
    }

    function matchingChildren(object, objectName) {
        let matches = object.objectName === objectName ? [object] : [];
        for (const childObject of object.children ?? [])
            matches = matches.concat(matchingChildren(childObject, objectName));
        return matches;
    }

    Component {
        id: activityWindowHarness
        Item {
            id: harness
            required property App.Session session
            readonly property bool spaceActivityOpen: contentPanel.spaceActivityOpen
            readonly property bool membersToggleShown: contentPanel.membersToggleShown
            function handleBack() { return contentPanel.handleBack(); }

            ContentPanel {
                id: contentPanel
                objectName: "contentPanel"
                anchors.fill: parent
                audio: testCase.audio
                media: testCase.media
                videoSinks: testCase.videoSinks
                avatarTint: testCase.avatarTint
                session: harness.session
            }
        }
    }

    function callPanel() {
        const panel = activityWindowHarness.createObject(testCase.Window.contentItem, {
            session: session,
            width: 800,
            height: 600
        });
        verify(panel !== null);
        return panel;
    }

    function loadedHost(panel) {
        tryVerify(() => {
            const loader = findChild(panel, "activityHostLoader");
            return loader !== null && loader.status === Loader.Ready && loader.item !== null;
        });
        return child(panel, "activityHost");
    }

    function loadedBrowser(panel) {
        loadedHost(panel);
        tryVerify(() => findChild(panel, "activityBrowser") !== null);
        const browser = child(panel, "activityBrowser");
        verify(browser !== null);
        compare(browser.error, "");
        return browser;
    }

    function verifyBrowserCoversHost(browser, host) {
        const topLeft = browser.mapToItem(host, 0, 0);
        const bottomRight = browser.mapToItem(host, browser.width, browser.height);
        compare(Math.round(topLeft.x), 0);
        compare(Math.round(topLeft.y), 0);
        compare(Math.round(bottomRight.x), Math.round(host.width));
        compare(Math.round(bottomRight.y), Math.round(host.height));
    }

    function authorizationDescriptor() {
        return {
            url: "https://login.example.test/authorize",
            redirectUri: "https://app.example.test/callback",
            state: "request-state-123456789"
        };
    }

    function polishActivityLayout(host) {
        // ActivityHost's Loader sits between the CEF host and the layout's item.
        const hostLoader = host.parent;
        hostLoader.parent.parent.ensurePolished();
    }

    function controlWithText(item, text) {
        if (!item)
            return null;
        if (item.text === text)
            return item;
        for (const childItem of item.children ?? []) {
            const found = controlWithText(childItem, text);
            if (found !== null)
                return found;
        }
        if (item.contentItem && !(item.children ?? []).includes(item.contentItem))
            return controlWithText(item.contentItem, text);
        return null;
    }

    function popOutActivity(panel) {
        // The HTML player sends this through the scoped SDK bridge. The
        // native request envelope is covered by test_activities.
        const host = loadedHost(panel);
        host.session.pictureInPictureRequested();
        const viewer = child(host, "activityPictureInPicture");
        tryCompare(viewer, "visible", true);
        waitForPolish(viewer);
        tryVerify(() => findChild(host, "activityBrowser") !== null);
        const browser = child(host, "activityBrowser");
        tryCompare(browser.Window, "window", testCase.Window.window);
        compare(browser.videoWindow, viewer);
        return viewer;
    }

    function test_pictureInPictureKeepsTheSameBrowserAcrossNavigationAndMinimize() {
        prepareActivity();
        const activity = session.activities.currentSession;
        const panel = callPanel();
        const owner = testCase.Window.window;
        try {
            compare(findChild(panel, "activityPictureInPictureButton"), null);
            const browser = loadedBrowser(panel);
            const host = child(panel, "activityHost");
            compare(browser.videoWindow, null);
            // A window shown and hidden during construction would already have a native handle.
            verify(!uiTestHarness.hasPlatformWindow(child(host, "activityPictureInPicture")));
            const viewer = popOutActivity(panel);
            verify(uiTestHarness.hasPlatformWindow(viewer));
            compare(browser.videoWindow, viewer);
            compare(viewer.contentDraggable, true);
            compare(viewer.transientParent, null);
            compare(activity.view, App.ActivitySession.PictureInPicture);
            compare(session.activities.view, App.Activities.Call);
            tryCompare(browser.Window, "window", testCase.Window.window);
            compare(activity.videoItem, browser);
            tryCompare(host, "browserPresented", true);
            viewer.requestActivate();
            compare(browser.videoWindow, viewer);
            owner.showMinimized();
            session.content = App.Session.Content.TextChannel;
            session.activities.minimize();
            tryCompare(host, "browserPresented", true);
            compare(browser.Window.window, owner);
            compare(browser.videoWindow, viewer);
            verify(browser.width > 0 && browser.height > 0);
            compare(viewer.visible, true);
            compare(activity.pictureInPicture, true);
            viewer.width = viewer.minimumWidth;
            viewer.height = viewer.minimumHeight;
            waitForPolish(viewer);
            const preview = viewer.videoItem;
            compare(child(preview, "activityPreviewFrame").boundSinkId, "preview:activity:" + activity.activityId);
            compare(session.roomStreamPreview(preview), "activity:" + activity.activityId);
            verify(videoSinks.pushFrame("preview:activity:" + activity.activityId, 640, 360));
            tryCompare(preview, "hasFrame", true);
            const mute = child(viewer.contentItem, "pictureInPictureMute");
            mouseClick(mute);
            compare(activity.audioMuted, true);
            compare(browser.audioMuted, true);
            activity.setAudioMuted(false);
            compare(viewer.audioMuted, false);
            const returned = session.showCallChannelCalls;
            mouseClick(child(viewer.contentItem, "pictureInPictureReturn"));
            tryCompare(activity, "pictureInPicture", false);
            compare(session.showCallChannelCalls, returned + 1);
            compare(session.activities.currentSession, activity);
            compare(session.activities.view, App.Activities.Activity);
            tryCompare(browser.Window, "window", owner);
            compare(browser.videoWindow, null);
            compare(child(panel, "activityBrowser"), browser);
            compare(activity.videoItem, browser);
            compare(call.connected, true);
            verify(owner.visibility !== Window.Minimized);
        } finally {
            owner.showNormal();
            panel.destroy();
        }
    }

    function test_pictureInPictureStaticCanvasKeepsSquareFrameAspect() {
        prepareActivity("artwork-board", "Artwork board");
        const activity = session.activities.currentSession;
        activity.presentation = {token: "artwork", mediaId: "first", title: "First item", visualKind: "canvas"};
        const panel = callPanel();
        try {
            const viewer = popOutActivity(panel);
            const previewId = "preview:activity:" + activity.activityId;
            tryCompare(child(viewer.videoItem, "activityPreviewFrame"), "boundSinkId", previewId);
            verify(videoSinks.pushFrame(previewId, 512, 512));
            tryCompare(viewer.videoItem, "hasFrame", true);
            tryCompare(viewer, "contentAspectRatio", 1);
            tryVerify(() => Math.abs(viewer.width - viewer.height) <= 1);
            compare(viewer.videoPlaying, false);
            const width = viewer.width;
            const height = viewer.height;
            activity.presentation = {token: "artwork", mediaId: "second", title: "Next item", visualKind: "canvas"};
            verify(videoSinks.pushFrame(previewId, 512, 512));
            waitForPolish(viewer);
            compare(viewer.width, width);
            compare(viewer.height, height);
            compare(viewer.label, "Next item");
        } finally {
            panel.destroy();
        }
    }

    function test_pictureInPictureSharesVideoWithoutMovingTheMonitorBrowser() {
        prepareActivity();
        const activity = session.activities.currentSession;
        const panel = callPanel();
        let monitor = null;
        try {
            const browser = loadedBrowser(panel);
            const previewId = "preview:activity:" + activity.activityId;
            session.monitorVideos = {"1": {
                available: true, joined: true, activityId: activity.activityId, previewSinkId: previewId
            }};
            monitor = load("SpaceMonitor", {
                geometry: {id: 1, front: true,
                    quad: [Qt.point(0, 0), Qt.point(160, 0), Qt.point(160, 90), Qt.point(0, 90)]},
                session: session, videoSinks: videoSinks, playbackEnabled: true, width: 160, height: 100
            }, testCase.Window.contentItem);
            compare(videoSinks.sinkCount(previewId), 1);
            verify(videoSinks.pushFrame(previewId, 640, 360));
            tryCompare(monitor, "liveActivity", true);
            browser.fullscreen = true;
            const fullscreen = child(child(panel, "activityHost"), "activityFullscreenWindow");
            tryCompare(browser.Window, "window", fullscreen);
            tryCompare(monitor, "liveActivity", true);
            uiTestHarness.pressEscape(fullscreen);
            tryCompare(browser.Window, "window", testCase.Window.window);
            tryCompare(monitor, "liveActivity", true);
            const viewer = popOutActivity(panel);
            tryCompare(browser.Window, "window", testCase.Window.window);
            compare(activity.videoItem, browser);
            tryCompare(monitor, "liveActivity", true);
            tryCompare(child(viewer.videoItem, "activityPreviewFrame"), "boundSinkId", previewId);
            compare(videoSinks.sinkCount(previewId), 2);
            verify(videoSinks.pushFrame(previewId, 640, 360));
            tryCompare(viewer.videoItem, "hasFrame", true);
            compare(activity.videoItem, browser);
            mouseClick(child(viewer.contentItem, "pictureInPictureReturn"));
            tryCompare(activity, "pictureInPicture", false);
            tryCompare(browser.Window, "window", testCase.Window.window);
            tryCompare(monitor, "liveActivity", true);
            compare(videoSinks.sinkCount(previewId), 1);
            compare(activity.videoItem, browser);
            for (let attempt = 0; attempt < 2; ++attempt) {
                session.activities.present(activity);
                const reopened = popOutActivity(panel);
                tryCompare(monitor, "liveActivity", true);
                verify(videoSinks.pushFrame(previewId, 640, 360));
                tryCompare(reopened.videoItem, "hasFrame", true);
                mouseClick(child(reopened.contentItem, "pictureInPictureClose"));
                tryCompare(activity, "pictureInPicture", false);
                tryCompare(monitor, "liveActivity", true);
                compare(videoSinks.sinkCount(previewId), 1);
                compare(activity.videoItem, browser);
                verify(videoSinks.pushFrame(previewId, 640, 360), "monitor continues receiving video after close");
            }
        } finally {
            if (monitor) monitor.destroy();
            panel.destroy();
        }
    }

    function test_pictureInPictureVideoClicksMapCroppedVideoAndKeepStreaming() {
        prepareActivity();
        const activity = session.activities.currentSession;
        const panel = callPanel();
        media.dynamicStreamPreviewDisabled = true;
        try {
            const browser = loadedBrowser(panel);
            const viewer = popOutActivity(panel);
            const preview = viewer.videoItem;
            const previewId = "preview:activity:" + activity.activityId;
            tryCompare(child(preview, "activityPreviewFrame"), "boundSinkId", previewId);
            child(preview, "activityPreviewFirstFrameTimeout").triggered();
            compare(preview.timedOut, true);
            compare(preview.framesRequested, true);
            compare(session.roomStreamPreview(preview), "activity:" + activity.activityId);
            verify(videoSinks.pushFrame(previewId, 640, 360));
            tryCompare(preview, "hasFrame", true);
            compare(preview.timedOut, false);
            compare(preview.framesRequested, true);
            compare(session.roomStreamPreview(preview), "activity:" + activity.activityId);
            // Force a mismatched aspect to verify full-cover video input mapping.
            viewer.contentAspectRatio = 2;
            waitForPolish(viewer);
            const area = child(viewer.contentItem, "pictureInPictureContentDragArea");
            tryVerify(() => preview.contentRect.y < 0);
            const rect = preview.contentRect;
            verify(rect.x <= 0 && rect.x + rect.width >= preview.width);
            verify(rect.y + rect.height >= preview.height);
            mouseClick(area, rect.x + rect.width / 4, rect.y + rect.height / 2);
            compare(browser.videoClicks.length, 1);
            fuzzyCompare(browser.videoClicks[0].x, 0.25, 0.01);
            fuzzyCompare(browser.videoClicks[0].y, 0.5, 0.01);
            mouseClick(area, area.width / 2, area.height / 4);
            compare(browser.videoClicks.length, 2);
            fuzzyCompare(browser.videoClicks[1].x, 0.5, 0.01);
            fuzzyCompare(browser.videoClicks[1].y, (area.height / 4 - rect.y) / rect.height, 0.01);
            viewer.close();
            tryCompare(activity, "pictureInPicture", false);
            compare(activity.joined, true);
            compare(session.roomStreamPreview(preview), "");
            compare(videoSinks.sinkCount(previewId), 0);
        } finally {
            media.dynamicStreamPreviewDisabled = false;
            panel.destroy();
        }
    }

    function test_pictureInPictureReturnSelectsItsOriginalActivityAfterSwitching() {
        prepareActivity();
        const activity = session.activities.currentSession;
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const viewer = popOutActivity(panel);
            const other = session.activities.createTestSession();
            other.open();
            compare(session.activities.currentSession, other);
            compare(activity.pictureInPicture, true);
            compare(viewer.visible, true);
            mouseClick(child(viewer.contentItem, "pictureInPictureReturn"));
            tryCompare(activity, "pictureInPicture", false);
            compare(session.activities.currentSession, activity);
            compare(activity.view, App.ActivitySession.Activity);
            compare(child(panel, "activityBrowser"), browser);
        } finally {
            panel.destroy();
        }
    }

    function test_pictureInPictureFullscreenKeepsTheSharedVideoSeparate() {
        prepareActivity();
        const activity = session.activities.currentSession;
        activity.presentation = {
            token: "player", mediaId: "clip", title: "Playing video",
            timeline: { position: 22, duration: 922, rate: 1, seekable: true },
            volume: { value: 70, maximum: 100, muted: false }
        };
        const panel = callPanel();
        const owner = testCase.Window.window;
        try {
            const browser = loadedBrowser(panel);
            browser.fullscreen = true;
            const host = child(panel, "activityHost");
            const fullscreen = child(host, "activityFullscreenWindow");
            tryCompare(fullscreen, "visible", true);
            const presentation = activity.presentation;
            const bridge = activity.bridge;
            const viewer = popOutActivity(panel);
            tryCompare(browser, "fullscreen", false);
            tryCompare(fullscreen, "visible", false);
            tryCompare(browser.Window, "window", testCase.Window.window);
            compare(child(panel, "activityBrowser"), browser);
            compare(activity.bridge, bridge);
            compare(activity.presentation, presentation);
            browser.fullscreen = true;
            tryCompare(fullscreen, "visible", true);
            tryCompare(browser.Window, "window", fullscreen);
            compare(fullscreen.transientParent, viewer);
            owner.showMinimized();
            compare(browser.fullscreen, true);
            uiTestHarness.pressEscape(fullscreen);
            tryCompare(browser, "fullscreen", false);
            tryCompare(browser.Window, "window", testCase.Window.window);
            compare(activity.pictureInPicture, true);
            viewer.close();
            tryCompare(activity, "pictureInPicture", false);
            compare(activity.joined, true);
            session.activities.present(activity);
            owner.showNormal();
            tryCompare(browser.Window, "window", owner);
            compare(popOutActivity(panel), viewer);
            tryCompare(browser.Window, "window", testCase.Window.window);
            viewer.close();
        } finally {
            owner.showNormal();
            panel.destroy();
        }
    }

    function test_pictureInPictureKeepsAuthorizationInItsOwnWindow() {
        prepareActivity();
        const activity = session.activities.currentSession;
        const panel = callPanel();
        const owner = testCase.Window.window;
        try {
            const host = loadedHost(panel);
            verify(uiTestHarness.beginActivityAuthorization(authorizationDescriptor()));
            const popup = child(host, "activityAuthorizationWindow");
            session.activities.popOut(activity);
            const viewer = child(host, "activityPictureInPicture");
            tryCompare(viewer, "visible", true);
            tryCompare(popup, "transientParent", viewer);
            wait(50);
            compare(activity.authorization.active, true);
            compare(child(host, "activityAuthorizationWindow"), popup);
            owner.showMinimized();
            wait(50);
            compare(activity.authorization.active, true);
            viewer.returnCallback();
            tryCompare(activity, "pictureInPicture", false);
            tryCompare(popup, "transientParent", owner);
            wait(50);
            compare(activity.authorization.active, true);
            compare(child(host, "activityAuthorizationWindow"), popup);
            session.activities.popOut(activity);
            tryCompare(viewer, "visible", true);
            tryCompare(popup, "transientParent", viewer);
            viewer.showMinimized();
            tryCompare(activity.authorization, "active", false);
            compare(activity.pictureInPicture, true);
            viewer.showNormal();
        } finally {
            owner.showNormal();
            panel.destroy();
        }
    }

    function test_pictureInPictureSwitchesBetweenActivityAndBroadcastWithoutLeavingEither() {
        prepareActivity();
        const activity = session.activities.currentSession;
        call.setRow({key: "p1", label: "Bob", streaming: true});
        call.watchAlongside("p1");
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const viewer = popOutActivity(panel);
            const content = child(panel, "contentPanel");
            content.openPictureInPicture("p1");
            tryCompare(call, "pictureInPictureKey", "p1");
            compare(activity.pictureInPicture, false);
            compare(viewer.visible, false);
            compare(activity.joined, true);
            content.openActivityPictureInPicture(activity);
            tryCompare(activity, "pictureInPicture", true);
            compare(browser.videoWindow, viewer);
            compare(call.pictureInPictureKey, "");
            compare(call.row("p1").watching, true);
            compare(child(host, "activityBrowser"), browser);
        } finally {
            panel.destroy();
            // Drain deletion of the active floating window before base cleanup
            // requests focus for the main test window.
            wait(0);
        }
    }

    function test_pictureInPictureEndsWithItsSource_data() {
        return [{tag: "leave"}, {tag: "remote"}, {tag: "bridge"}, {tag: "call"}, {tag: "panel"}];
    }

    function test_pictureInPictureEndsWithItsSource(data) {
        prepareActivity();
        const activity = session.activities.currentSession;
        let panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const viewer = popOutActivity(panel);
            uiTestHarness.watchActivityBrowser(browser, child(panel, "activityHost"));
            if (data.tag === "leave") mouseClick(child(viewer.contentItem, "pictureInPictureStop"));
            else if (data.tag === "remote") session.activities.endRemoteActivity();
            else if (data.tag === "bridge") session.activities.replaceBridge();
            else if (data.tag === "call") session.leaveCall();
            else { panel.destroy(); panel = null; }
            tryCompare(activity, "pictureInPicture", false);
            tryVerify(() => !uiTestHarness.activityBrowserAlive());
            if (data.tag !== "call") compare(call.connected, true);
            if (data.tag === "bridge") {
                compare(activity.joined, true);
                compare(child(loadedHost(panel), "activityPictureInPicture").visible, false);
            }
        } finally {
            if (panel) panel.destroy();
        }
    }

    function test_authorizationWindowCloseCancelsTheRequest() {
        prepareActivity();
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const loader = child(host, "activityAuthorizationLoader");
            verify(uiTestHarness.beginActivityAuthorization(authorizationDescriptor()));
            tryCompare(loader, "active", true);
            const popup = child(host, "activityAuthorizationWindow");
            const login = child(popup, "activityAuthorizationBrowser");
            compare(login.item.authorization, session.activities.currentSession.authorization);
            compare(String(login.item.url), authorizationDescriptor().url);
            const errors = [];
            session.activities.currentSession.authorization.finished.connect((callback, code) => errors.push(code));
            popup.close();
            tryCompare(session.activities.currentSession.authorization, "active", false);
            compare(errors.length, 1);
            compare(errors[0], "authorization_window_closed");
            tryCompare(loader, "active", false);
            compare(child(panel, "activityBrowser"), browser);
            compare(session.activities.joined, true);
            compare(call.connected, true);
        } finally {
            panel.destroy();
        }
    }

    function test_browserSessionAuthorizationUsesEmbeddedLoginAndCanCancel() {
        let panel = null;
        let authorization = null;
        try {
            prepareActivity();
            authorization = session.activities.currentSession.authorization;
            panel = callPanel();
            const descriptor = {
                version: 1,
                mode: "browser_session",
                url: "https://auth.example.test/signin",
                allowedOrigins: ["https://auth.example.test", "https://identity.example.test"],
                server_now_ms: Date.now(),
                expires_at_ms: Date.now() + 60000,
                cookiePolicy: {
                    url: "https://auth.example.test/",
                    domains: ["auth.example.test"],
                    names: ["session_key"],
                    requiredNames: ["session_key"],
                    path: "/",
                    requireSecure: true
                }
            };
            const host = loadedHost(panel);
            verify(uiTestHarness.beginActivityAuthorization(descriptor));

            const loader = child(host, "activityAuthorizationLoader");
            tryCompare(loader, "active", true);
            const popup = child(host, "activityAuthorizationWindow");
            tryCompare(popup, "visible", true);
            compare(popup.width, 600);
            compare(popup.height, 740);
            verify(!authorization.externalBrowser);
            compare(String(popup.displayedUrl), descriptor.url);
            const browserLoader = child(popup, "activityAuthorizationBrowser");
            verify(browserLoader !== null);
            compare(browserLoader.active, true);
            verify(browserLoader.item !== null);
            compare(browserLoader.item.authorization, authorization);
            compare(String(browserLoader.item.url), descriptor.url);
            compare(browserLoader.item.audioMuted, true);

            const finished = [];
            authorization.finished.connect((callbackUrl, errorCode) => finished.push([callbackUrl, errorCode]));
            const cancelButton = controlWithText(popup, qsTr("Отмена"));
            verify(cancelButton !== null);
            mouseClick(cancelButton);
            tryCompare(authorization, "active", false);
            compare(finished.length, 1);
            compare(finished[0][1], "authorization_cancelled");
            tryCompare(loader, "active", false);
        } finally {
            if (panel !== null)
                panel.destroy();
        }
    }

    function test_authorizationLifecycleCancellationReportsItsFixedReason_data() {
        return [
            {tag: "owner-hidden", code: "authorization_owner_hidden"},
            {tag: "view-changed", code: "authorization_view_changed"},
            {tag: "bridge-changed", code: "authorization_bridge_changed"},
            {tag: "host-hidden", code: "authorization_host_hidden"},
            {tag: "host-destroyed", code: "authorization_host_destroyed"}
        ];
    }

    function test_authorizationLifecycleCancellationReportsItsFixedReason(data) {
        prepareActivity();
        const panel = callPanel();
        const owner = testCase.Window.window;
        let panelDestroyed = false;
        try {
            loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const loader = child(host, "activityAuthorizationLoader");
            verify(uiTestHarness.beginActivityAuthorization(authorizationDescriptor()));
            tryCompare(loader, "active", true);
            const errors = [];
            session.activities.currentSession.authorization.finished.connect((callback, code) => errors.push(code));
            if (data.tag === "owner-hidden")
                owner.hide();
            else if (data.tag === "view-changed")
                session.activities.minimize();
            else if (data.tag === "bridge-changed")
                session.activities.replaceBridge();
            else if (data.tag === "host-hidden")
                child(panel, "activityHost").visible = false;
            else {
                panel.destroy();
                panelDestroyed = true;
            }
            tryCompare(session.activities.currentSession.authorization, "active", false);
            compare(errors.length, 1);
            compare(errors[0], data.code);
        } finally {
            owner.show();
            if (!panelDestroyed)
                panel.destroy();
        }
    }

    function test_immediatelyReplacedAuthorizationGetsAFreshBrowser() {
        prepareActivity();
        const panel = callPanel();
        try {
            loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const loader = child(host, "activityAuthorizationLoader");
            verify(uiTestHarness.beginActivityAuthorization(authorizationDescriptor()));
            tryCompare(loader, "active", true);
            const previousWindow = child(host, "activityAuthorizationWindow");
            const previous = child(previousWindow, "activityAuthorizationBrowser");
            uiTestHarness.watchActivityWindow(previousWindow);
            session.activities.currentSession.authorization.cancel(App.ActivityAuthorization.UserCancelled);
            compare(loader.active, true);
            verify(uiTestHarness.beginActivityAuthorization(authorizationDescriptor()));
            tryVerify(() => !uiTestHarness.activityWindowAlive());
            tryVerify(() => loader.active && findChild(host, "activityAuthorizationWindow") !== null);
            const replacement = child(child(host, "activityAuthorizationWindow"), "activityAuthorizationBrowser");
            verify(replacement !== previous);
            tryVerify(() => replacement.item !== null);
            compare(replacement.item.authorization, session.activities.currentSession.authorization);
            verify(session.activities.currentSession.authorization.active);
            session.activities.currentSession.authorization.cancel(App.ActivityAuthorization.UserCancelled);
            tryCompare(loader, "active", false);
            compare(call.connected, true);
        } finally {
            panel.destroy();
        }
    }

    function test_compactChannelActivityChipUsesServerIconAndKeepsCountCentered_data() {
        return [
            {tag: "server-icon", app: "provider-one", name: "Provider One", iconUrl: "https://api.example/gateway/activities/apps/provider-one/icon.svg", width: 350},
            {tag: "server-icon-narrow", app: "provider-two", name: "Provider Two", iconUrl: "https://api.example/gateway/activities/apps/provider-two/icon.svg", width: 180},
            {tag: "third-party-icon", app: "unlisted-provider", name: "A shared activity with a long name", iconUrl: "https://api.example/gateway/activities/apps/unlisted-provider/icon.svg", width: 350}
        ];
    }

    function test_compactChannelActivityChipUsesServerIconAndKeepsCountCentered(data) {
        connectedCall([]);
        directory.selectedServerId = 1;
        directory.voiceChannels = [{id: 10, name: "Voice"}];
        directory.canConnectChannels = true;
        session.setActivities({"1:10": {
            activityId: "compact-activity", appId: data.app,
            appName: data.name, participantCount: 1, iconUrl: data.iconUrl
        }});
        const list = load("ChannelList", {width: data.width, height: 320}, testCase.Window.contentItem);
        const indicator = child(list, "channelActivityIndicator");
        tryCompare(indicator, "visible", true);
        const serverIcon = child(indicator, "activityServerIcon");
        const fallbackIcon = child(indicator, "activityFallbackIcon");
        tryCompare(indicator, "height", Theme.controlHeightCompact);
        const originalWidth = indicator.width;
        compare(String(serverIcon.source), String(data.iconUrl));
        verify(fallbackIcon.visible);
        const top = fallbackIcon.mapToItem(indicator, 0, 0);
        const bottom = fallbackIcon.mapToItem(indicator, fallbackIcon.width, fallbackIcon.height);
        verify(top.y >= 0);
        verify(bottom.y <= indicator.height);
        compare(Math.round((top.y + bottom.y) / 2), Math.round(indicator.height / 2));
        verify(indicator.implicitWidth < 64);
        verify(indicator.Accessible.name.includes(data.name));
        verify(indicator.Accessible.name.includes("1 joined"));
        session.setActivities({"1:10": {
            activityId: "compact-activity", appId: "other",
            appName: "Another app", participantCount: 1
        }});
        const replacementIndicator = child(list, "channelActivityIndicator");
        tryCompare(replacementIndicator, "height", Theme.controlHeightCompact);
        compare(replacementIndicator.width, originalWidth);
        const replacementServerIcon = child(replacementIndicator, "activityServerIcon");
        const replacementFallbackIcon = child(replacementIndicator, "activityFallbackIcon");
        compare(String(replacementServerIcon.source), "");
        verify(replacementFallbackIcon.visible);
    }

    function test_activityPreviewOnlyShowsDistinctTitles_data() {
        return [
            {tag: "same", title: "Board", shown: false},
            {tag: "padded", title: " Board ", shown: false},
            {tag: "different", title: "Evening game", shown: true}
        ];
    }

    function test_activityPreviewOnlyShowsDistinctTitles(data) {
        connectedCall([]);
        directory.selectedServerId = 1;
        directory.voiceChannels = [{id: 10, name: "Voice"}];
        session.setActivities({"1:10": {
            activityId: "table", appId: "custom", appName: "Board", participantCount: 1,
            previewTitle: data.title, previewSubtitle: "21"
        }});
        const list = load("ChannelList", {width: 240, height: 320}, testCase.Window.contentItem);
        const chip = child(list, "channelActivityIndicator");
        tryCompare(chip, "visible", true);
        chip.forceActiveFocus(Qt.TabFocusReason);
        tryCompare(child(chip, "channelActivityPreview"), "visible", true);
        compare(child(chip, "activityPreviewTitle").visible, data.shown);
        const subtitle = child(chip, "activityPreviewSubtitle");
        verify(subtitle.visible);
        compare(subtitle.text, "21");
    }

    function test_switcherKeepsTheActivityBrowserAndMembershipAlive() {
        prepareActivity();
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const bridge = session.activities.currentSession.bridge;
            mouseClick(child(panel, "switchActivityButton"));
            compare(session.activities.view, App.Activities.Picker);
            verify(session.activities.joined);
            compare(session.activities.currentSession.bridge, bridge);
            compare(child(panel, "activityBrowser"), browser);
            session.activities.open();
            compare(session.activities.currentSession.view, App.ActivitySession.Activity);
            compare(child(panel, "activityBrowser"), browser);
            compare(call.connected, true);
        } finally {
            panel.destroy();
        }
    }

    function test_addingAndRemovingSiblingKeepsExistingBrowserHost() {
        prepareActivity();
        const panel = callPanel();
        try {
            const primary = session.activities.currentSession;
            const primaryLoader = child(panel, "activityViewLoader");
            const primaryHost = loadedHost(panel);
            const primaryBrowser = loadedBrowser(panel);
            verify(primaryLoader.active);
            const secondary = session.activities.createTestSession();
            verify(secondary !== null);
            tryVerify(() => session.activities.sessionsModel.get(1).session === secondary);
            compare(child(panel, "activityViewLoader"), primaryLoader);
            compare(child(panel, "activityHost"), primaryHost);
            compare(child(panel, "activityBrowser"), primaryBrowser);
            secondary.open();
            compare(session.activities.currentSession, secondary);
            compare(primary.view, App.ActivitySession.Call);
            primary.open();
            compare(session.activities.currentSession, primary);
            compare(child(panel, "activityViewLoader"), primaryLoader);
            compare(child(panel, "activityHost"), primaryHost);
            compare(child(panel, "activityBrowser"), primaryBrowser);
            secondary.leave();
            tryVerify(() => session.activities.sessionsModel.get(1).session === undefined);
            compare(child(panel, "activityViewLoader"), primaryLoader);
            compare(child(panel, "activityHost"), primaryHost);
            compare(child(panel, "activityBrowser"), primaryBrowser);
            verify(primary.joined);
        } finally {
            panel.destroy();
        }
    }

    function test_navigatingAwayHidesButKeepsTheJoinedActivityMounted() {
        prepareActivity();
        const panel = callPanel();
        try {
            const loader = child(panel, "activityViewLoader");
            const host = loadedHost(panel);
            const browser = loadedBrowser(panel);
            verify(loader.visible);
            session.content = App.Session.Content.TextChannel;
            tryCompare(loader, "visible", false);
            verify(loader.active);
            compare(session.activities.joined, true);
            compare(child(panel, "activityHost"), host);
            compare(child(panel, "activityBrowser"), browser);
            session.content = App.Session.Content.VoiceChannel;
            tryCompare(loader, "visible", true);
            compare(child(panel, "activityHost"), host);
            compare(child(panel, "activityBrowser"), browser);
        } finally {
            panel.destroy();
        }
    }

    function test_backgroundVideoSurfaceKeepsHostMountedWithoutCoveringContent() {
        prepareActivity();
        const panel = callPanel();
        try {
            const primaryLoader = child(panel, "activityViewLoader");
            const primaryHost = loadedHost(panel);
            const primaryBrowser = loadedBrowser(panel);
            const secondary = session.activities.createTestSession();
            verify(secondary !== null);
            tryVerify(() => session.activities.sessionsModel.get(1).session === secondary);
            secondary.videoSurfaceRequested = true;
            const secondaryLoader = matchingChildren(panel, "activityViewLoader").find(loader => loader.session === secondary);
            verify(secondaryLoader !== undefined);
            tryCompare(secondaryLoader, "visible", true);
            compare(secondaryLoader.opacity, 0);
            compare(secondaryLoader.z, -1);

            session.content = App.Session.Content.TextChannel;
            tryCompare(primaryLoader, "visible", false);
            tryCompare(secondaryLoader, "visible", true);
            compare(primaryLoader.opacity, 0);
            compare(secondaryLoader.opacity, 0);
            compare(primaryLoader.z, -1);
            compare(secondaryLoader.z, -1);
            compare(child(panel, "activityHost"), primaryHost);
            compare(child(panel, "activityBrowser"), primaryBrowser);
        } finally {
            panel.destroy();
        }
    }

    function test_channelActivityUsesTheAcceptedLaunchBeforeTheGatewaySummary_data() {
        return [
            {tag: "start", previous: {}},
            {tag: "switch", previous: {"1:10": {
                activityId: "previous-activity", appId: "previous", appName: "Previous activity",
                participantCount: 5, previewTitle: "Previous preview", previewSubtitle: "Previous subtitle",
                previewVideo: true
            }}}
        ];
    }

    function test_channelActivityUsesTheAcceptedLaunchBeforeTheGatewaySummary(data) {
        connectedCall([]);
        directory.selectedServerId = 1;
        directory.voiceChannels = [{id: 10, name: "Voice"}];
        directory.canConnectChannels = true;
        session.activities.apps = [{appId: "board", name: "<b>Board game</b>", running: false}];
        session.setActivities(data.previous);
        const list = load("ChannelList", {width: 240, height: 320}, testCase.Window.contentItem);
        const indicators = [];
        const collectChips = item => {
            if (item.objectName === "channelActivityIndicator")
                indicators.push(item);
            for (const nested of item.children)
                collectChips(nested);
        };
        collectChips(list);
        compare(indicators.some(chip => chip.visible), data.tag !== "start");
        if (data.tag === "switch")
            verify(indicators.some(chip => chip.summary.appName === "Previous activity"));
        session.activities.open();
        session.activities.choose("board");
        tryVerify(() => {
            indicators.length = 0;
            collectChips(list);
            return indicators.some(chip => chip.current && chip.visible);
        });
        let indicator = indicators.find(chip => chip.current);
        verify(indicator !== undefined);
        compare(indicator.summary.appName, "<b>Board game</b>");
        tryCompare(indicator, "height", Theme.controlHeightCompact);
        indicator.forceActiveFocus(Qt.TabFocusReason);
        tryCompare(child(indicator, "channelActivityPreview"), "visible", true);
        compare(child(indicator, "activityPreviewTitle").text, "Join the activity in this channel");
        compare(child(indicator, "activityPreviewSubtitle").visible, false);
        compare(child(indicator, "activityPreviewLoader").active, false);

        session.activities.currentSession.minimize();
        const opens = session.activities.openCalls;
        mouseClick(indicator);
        compare(session.activities.openCalls, opens + 1);
        compare(session.activities.currentSession.appName, "<b>Board game</b>");
        compare(session.activities.currentSession.view, App.ActivitySession.Activity);
        compare(session.joinVoiceChannelCalls, 0);

        call.state = App.Call.Reconnecting;
        compare(session.activities.currentSession.connected, false);
        call.state = App.Call.Connected;
        compare(session.activities.currentSession.connected, true);

        session.activities.currentSession.leave();
        tryVerify(() => {
            indicators.length = 0;
            collectChips(list);
            return indicators.some(chip => chip.visible) === (data.tag !== "start");
        });
        if (data.tag === "switch")
            verify(indicators.some(chip => chip.summary.appName === "Previous activity"));
        session.activities.open();
        session.activities.choose("board");
        tryVerify(() => {
            indicators.length = 0;
            collectChips(list);
            indicator = indicators.find(chip => chip.current && chip.visible);
            return indicator !== undefined;
        });

        session.setActivities({"1:10": {
            activityId: session.activities.currentSession.activityId, appId: "board", appName: "<b>Board game</b>",
            participantCount: 2, previewTitle: "Current preview"
        }});
        tryVerify(() => {
            indicators.length = 0;
            collectChips(list);
            indicator = indicators.find(chip => chip.current && chip.visible);
            return indicator?.summary?.previewTitle === "Current preview";
        });

        directory.selectedServerId = 2;
        session.setActivities({"2:10": {
            activityId: "other-server-activity", appId: "other", appName: "Other server activity", participantCount: 3
        }});
        indicators.length = 0;
        collectChips(list);
        verify(indicators.some(chip => chip.summary.appName === "Other server activity"));
    }

    function test_activityLoadingFollowsTheFirstBrowserFrame() {
        prepareActivity();
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const loading = child(panel, "activityLoading");
            tryCompare(loading, "visible", true);
            compare(controlWithText(loading, "Opening <b>Board game</b>…").textFormat, Text.PlainText);
            browser.hasFrame = true;
            compare(loading.visible, false);
            session.activities.minimize();
            session.activities.open();
            compare(loading.visible, false);

            browser.hasFrame = false;
            compare(loading.visible, true);
            browser.error = "Page load failed";
            compare(loading.visible, false);
            browser.error = "";
            tryCompare(loading, "visible", true);
            session.activities.minimize();
            compare(loading.visible, false);
            session.activities.open();
            tryCompare(loading, "visible", true);
            session.activities.leave();
            tryVerify(() => !findChild(panel, "activityLoading"));
            session.activities.open();
            session.activities.choose("board");
            loadedBrowser(panel);
            tryCompare(child(panel, "activityLoading"), "visible", true);
        } finally {
            panel.destroy();
        }
    }

    function test_connectionStatusKeepsTheBrowserGeometryStable() {
        prepareActivity();
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const status = child(panel, "activityParticipantCount");
            polishActivityLayout(host);
            const top = host.mapToItem(panel, 0, 0).y;
            const height = host.height;
            call.state = App.Call.Reconnecting;
            polishActivityLayout(host);
            compare(status.text, "Connecting…");
            compare(host.mapToItem(panel, 0, 0).y, top);
            compare(host.height, height);
            compare(child(panel, "activityBrowser"), browser);
            call.state = App.Call.Connected;
            polishActivityLayout(host);
            compare(status.text, "2 joined");
            compare(host.mapToItem(panel, 0, 0).y, top);
            compare(host.height, height);
        } finally {
            panel.destroy();
        }
    }

    function test_channelActivityPillNavigatesTheMainScreenWithoutRejoining_data() {
        return [
            {tag: "call", content: App.Session.Content.VoiceChannel},
            {tag: "text", content: App.Session.Content.TextChannel},
            {tag: "passive-text", content: App.Session.Content.TextChannel, passive: true}
        ];
    }

    function test_channelActivityPillNavigatesTheMainScreenWithoutRejoining(data) {
        if (data.passive) {
            connectedCall([]);
            session.activities.apps = [{appId: "board", name: "Board game", running: true}];
            session.activities.joinForVideoSurface("board");
            verify(session.activities.joined);
        } else {
            prepareActivity();
        }
        directory.selectedServerId = 1;
        directory.voiceChannels = [{id: 10, name: "Voice"}];
        directory.canConnectChannels = true;
        session.setActivities({"1:10": {
            activityId: session.activities.currentSession.activityId, appId: "board",
            appName: "<b>Board game</b>", participantCount: 2
        }});
        session.activities.currentSession.minimize();
        session.content = data.content;
        const screen = load("MainScreen", {
            session: session,
            application: application,
            width: 1100,
            height: 700
        }, testCase.Window.contentItem);
        const panel = child(screen, "contentPanel");
        const activityLoader = child(panel, "activityViewLoader");
        const browser = loadedBrowser(screen);
        const bridge = session.activities.currentSession.bridge;
        const currentCall = call;
        const joins = session.joinVoiceChannelCalls;
        const opens = session.activities.openCalls;
        const navigations = session.showCallChannelCalls;
        compare(activityLoader.visible, false);
        const indicator = child(screen, "channelActivityIndicator");
        tryCompare(indicator, "visible", true);
        tryCompare(indicator, "enabled", true);
        tryVerify(() => indicator.width > 0 && indicator.height > 0);
        verify(waitForRendering(screen));
        mouseClick(indicator);
        verify(waitForRendering(panel));
        compare(session.content, App.Session.Content.VoiceChannel);
        compare(session.activities.currentSession.view, App.ActivitySession.Activity);
        compare(activityLoader.visible, true);
        compare(child(panel, "activeCallViewLoader").visible, false);
        compare(session.showCallChannelCalls, navigations + 1);
        compare(session.activities.openCalls, opens + 1);
        compare(session.joinVoiceChannelCalls, joins);
        compare(session.call, currentCall);
        compare(session.activities.currentSession.bridge, bridge);
        compare(child(screen, "activityBrowser"), browser);
    }

    function test_pickerGroupsFavoritesOnceAndOnlyScrollsWhenConstrained() {
        connectedCall([]);
        const apps = [
            {appId: "video", name: "Video", category: "media", running: false, participantCount: 0},
            {appId: "board", name: "Board", category: "games", running: true, participantCount: 2},
            {appId: "audio", name: "Audio", category: "media", running: false, participantCount: 0}
        ];
        session.activities.apps = apps;
        const picker = load("ActivityPicker", {}, testCase.Window.contentItem);
        try {
            session.activities.open();
            tryCompare(picker, "opened", true);
            const bar = child(picker, "activityPickerScrollBar");
            tryCompare(bar, "overflowing", false);
            const tab = category => child(picker, "activityTab-" + category);
            const ids = () => picker.filteredApps.map(app => app.appId);
            const height = picker.height;
            compare(picker.selectedCategory, "all");
            compare(ids(), ["video", "board", "audio"]);
            mouseClick(tab("favorites"));
            tryCompare(child(picker, "emptyFavoriteActivities"), "visible", true);
            mouseClick(tab("games"));
            compare(ids(), ["board"]);
            verify(waitForRendering(picker.contentItem));
            compare(child(picker, "joinActivityButton").text, "Open");
            mouseClick(child(picker, "favoriteActivityButton"));
            tryVerify(() => picker.filteredApps[0].favorite);
            compare(picker.selectedCategory, "games");
            compare(session.activities.joined, false);
            mouseClick(tab("media"));
            compare(ids(), ["video", "audio"]);
            session.activities.toggleFavorite("audio");
            compare(ids(), ["video", "audio"]);
            mouseClick(tab("all"));
            compare(ids(), ["board", "audio", "video"]);
            session.activities.toggleFavorite("board");
            compare(ids(), ["audio", "video", "board"]);
            session.activities.toggleFavorite("board");
            compare(ids(), ["board", "audio", "video"]);
            mouseClick(tab("favorites"));
            compare(ids(), ["board", "audio"]);
            verify(waitForRendering(picker.contentItem));
            mouseClick(child(picker, "favoriteActivityButton"));
            compare(ids(), ["audio"]);
            compare(picker.height, height);
            tryCompare(bar, "overflowing", false);
            session.activities.toggleFavorite("audio");
            tryCompare(child(picker, "emptyFavoriteActivities"), "visible", true);
            mouseClick(tab("all"));
            compare(ids(), ["video", "board", "audio"]);
            const more = apps.slice();
            for (let i = 0; i < 20; ++i)
                more.push({appId: "item-" + i, name: "Extra", category: "unknown", running: false, participantCount: 0});
            session.activities.apps = more;
            tryCompare(tab("other"), "visible", true);
            tryCompare(bar, "overflowing", true);
            verify(picker.height <= testCase.Window.contentItem.height);
            session.activities.apps = apps;
            tryCompare(bar, "overflowing", false);
        } finally {
            session.activities.minimize();
            picker.destroy();
        }
    }

    function test_voiceConnectionNeedsAnExplicitActivityChoice() {
        connectedCall([]);
        const panel = callPanel();
        try {
            compare(session.activities.joined, false);
            compare(findChild(panel, "activityViewLoader"), null);
            verify(findChild(panel, "activityBrowser") === null);
            session.activities.apps = [{
                appId: "board",
                name: "<b>Board game</b>",
                running: false,
                participantCount: 0
            }];
            const picker = load("ActivityPicker", {}, testCase.Window.contentItem);
            try {
                session.activities.open();
                tryCompare(picker, "opened", true);
                const title = child(picker, "activityAppName");
                compare(title.textFormat, Text.PlainText);
                compare(title.text, "<b>Board game</b>");
                const choose = child(picker, "joinActivityButton");
                compare(choose.text, "Start");
                compare(session.activities.joined, false);
                session.activities.minimize();
                compare(session.activities.joined, false);
                tryCompare(picker, "opened", false);
                session.activities.open();
                tryCompare(picker, "opened", true);
                mouseClick(child(picker, "joinActivityButton"));
                tryCompare(session.activities, "joined", true);
                compare(session.activities.currentSession.appName, "<b>Board game</b>");
                compare(session.joinVoiceChannelCalls, 0);
                tryVerify(() => findChild(panel, "activityBrowser") !== null);
            } finally {
                picker.destroy();
            }
        } finally {
            panel.destroy();
        }
    }

    function test_spaceRoomUsesTheActivityBrowserAndReturnsToSpace() {
        connectedCall([]);
        directory.selectServer(1);
        session.configureSpace(false);
        call.spaceChannelId = 12;
        session.content = App.Session.Content.SpaceChannel;
        session.activities.apps = [{appId: "board", name: "Board game", running: false}];
        const panel = callPanel();
        try {
            verify(!panel.spaceActivityOpen);
            verify(child(panel, "serverSpaceLoader").visible);
            session.activities.open();
            session.activities.choose("board");
            const browser = loadedBrowser(panel);
            verify(panel.spaceActivityOpen);
            verify(!child(panel, "serverSpaceLoader").visible);
            compare(child(panel, "minimizeActivityButton").text, "Return to Space");
            mouseClick(child(panel, "minimizeActivityButton"));
            verify(!panel.spaceActivityOpen);
            verify(child(panel, "serverSpaceLoader").visible);
            compare(session.activities.joined, true);
            compare(child(panel, "activityBrowser"), browser);
            session.activities.open();
            verify(panel.spaceActivityOpen);
            verify(panel.handleBack());
            verify(!panel.spaceActivityOpen);
            compare(session.leaveCallCalls, 0);
        } finally {
            panel.destroy();
        }
    }

    function test_compactActivityStartsOverMapAndKeepsItsBrowser() {
        connectedCall([]);
        directory.selectServer(1);
        session.configureSpace(false);
        call.spaceChannelId = 12;
        session.content = App.Session.Content.SpaceChannel;
        session.activities.apps = [{appId: "board", name: "Board game", running: false}];
        const panel = callPanel();
        try {
            session.activities.open();
            session.activities.choose("board");
            const browser = loadedBrowser(panel);
            const loader = child(panel, "activityViewLoader");
            const map = child(panel, "serverSpaceLoader");
            const key = call.serverId + ":" + call.channelId;
            const app = {activityId: session.activities.currentSession.activityId, compact: true};
            session.activities.channelActivities = {[key]: [app]};
            verify(loader.docked && map.visible);
            verify(waitForPolish(testCase.Window.window));
            mouseClick(child(panel, "dockActivityButton"));
            verify(!loader.docked && !map.visible);
            session.activities.channelActivities = {[key]: [Object.assign({}, app, {participantCount: 2})]};
            verify(!loader.docked);
            session.activities.minimize();
            session.activities.open();
            verify(loader.docked && map.visible);
            compare(child(panel, "activityBrowser"), browser);
        } finally {
            panel.destroy();
        }
    }

    function test_returningToCallAndReconnectingKeepTheSameBrowser() {
        prepareActivity();
        const key = call.serverId + ":" + call.channelId;
        session.activities.channelActivities = {[key]: [{activityId: session.activities.currentSession.activityId, compact: true}]};
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const loader = child(panel, "activityViewLoader");
            verify(!loader.docked && !child(panel, "dockActivityButton").visible);
            compare(loader.visible, true);
            compare(panel.membersToggleShown, true);
            compare(child(panel, "activityPanel").headerInset, child(panel, "contentPanel").membersToggleInset);
            mouseClick(child(panel, "minimizeActivityButton"));
            compare(session.activities.joined, true);
            compare(loader.active, true);
            compare(loader.visible, false);
            compare(child(panel, "activityBrowser"), browser);
            session.activities.open();
            compare(loader.visible, true);
            call.state = App.Call.Reconnecting;
            compare(session.activities.connected, false);
            compare(loader.active, true);
            compare(child(panel, "activityBrowser"), browser);
            call.state = App.Call.Connected;
            compare(session.activities.connected, true);
            compare(child(panel, "activityBrowser"), browser);
            compare(session.leaveCallCalls, 0);
        } finally {
            panel.destroy();
        }
    }

    function test_activityAudioMuteAndDeafenFollowThePersistentBrowser() {
        prepareActivity();
        session.activities.setAudioAvailable(true);
        const panel = callPanel();
        try {
            let browser = loadedBrowser(panel);
            const mute = child(panel, "activityAudioToggle");
            verify(mute.visible);
            compare(browser.audioMuted, false);
            session.activities.currentSession.minimize();
            compare(child(panel, "activityBrowser"), browser);
            compare(browser.audioMuted, false);
            session.activities.open();

            mouseClick(mute);
            tryCompare(browser, "audioMuted", true);
            session.activities.currentSession.audioEnableBlocked();
            tryVerify(() => mute.ToolTip.visible);
            verify(mute.ToolTip.text.includes("speaker"));
            compare(session.activities.audioMuted,true,"sound activation must not clear a saved mute");
            session.activities.currentSession.minimize();
            session.activities.setAudioMuted(false);
            tryCompare(browser, "audioMuted", false);

            session.activities.audioSuppressed = true;
            tryCompare(browser, "audioMuted", true);
            session.activities.open();
            session.activities.audioSuppressed = false;
            tryCompare(browser, "audioMuted", false);

            session.activities.replaceBridge();
            tryVerify(() => {
                const replacement = findChild(panel, "activityBrowser");
                return replacement !== null && replacement !== browser;
            });
            browser = loadedBrowser(panel);
            compare(browser.audioMuted, false);
            compare(session.activities.audioAvailable, true);
            compare(session.activities.audioEnabled, true);
        } finally {
            panel.destroy();
        }
    }

    function test_resizingUpdatesTheViewportWithoutStretchingThePage() {
        prepareActivity();
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const viewport = child(host, "activityViewport");
            polishActivityLayout(host);
            tryCompare(browser, "width", host.width);
            tryCompare(browser, "height", host.height);
            const browserWidth = browser.width;
            const browserHeight = browser.height;

            for (const size of [[840, 640], [920, 700], [820, 660]]) {
                panel.width = size[0];
                panel.height = size[1];
                polishActivityLayout(host);
                compare(browser.width, host.width);
                compare(browser.height, host.height);
                const horizontalUnit = browser.mapToItem(host, 1, 0);
                const verticalUnit = browser.mapToItem(host, 0, 1);
                compare(horizontalUnit.x, 1);
                compare(verticalUnit.y, 1);
                verifyBrowserCoversHost(browser, host);
            }

            verify(host.width > browserWidth);
            verify(host.height > browserHeight);
            compare(browser.parent, viewport);
            verifyBrowserCoversHost(browser, host);
        } finally {
            panel.destroy();
        }
    }

    function test_minimizingDuringResizeKeepsTheBrowserAndCurrentSize() {
        prepareActivity();
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const loader = child(panel, "activityViewLoader");
            polishActivityLayout(host);
            const browserWidth = browser.width;
            const browserHeight = browser.height;

            panel.width = 900;
            panel.height = 680;
            polishActivityLayout(host);
            verify(host.width > browserWidth);
            verify(host.height > browserHeight);
            compare(browser.width, host.width);
            compare(browser.height, host.height);

            session.activities.currentSession.minimize();
            compare(loader.visible, false);
            compare(browser.width, host.width);
            compare(browser.height, host.height);
            session.activities.open();
            tryCompare(loader, "visible", true);
            compare(child(panel, "activityBrowser"), browser);
            compare(browser.width, host.width);
            compare(browser.height, host.height);
        } finally {
            panel.destroy();
        }
    }

    function test_activityMuteRequiresMembershipOrAutomaticListening() {
        prepareActivity();
        session.activities.setAudioAvailable(true);
        session.activities.autoListen = false;
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const toggle = load("ActivityAudioButton", {
                activities: session.activities,
                session: session.activities.currentSession
            }, testCase.Window.contentItem);
            verify(toggle.visible);
            compare(browser.audioMuted, false);
            mouseClick(toggle);
            tryCompare(browser, "audioMuted", true);
            compare(session.activities.audioMuted, true);
            mouseClick(toggle);
            tryCompare(browser, "audioMuted", false);
            compare(session.activities.autoListen, false);
            session.activities.audioSuppressed = true;
            tryCompare(browser, "audioMuted", true);
            session.activities.audioSuppressed = false;
            tryCompare(browser, "audioMuted", false);
            const loader = child(panel, "activityViewLoader");
            mouseClick(child(panel, "leaveActivityButton"));
            compare(session.activities.currentSession, null);
            tryCompare(loader, "active", false);
            tryVerify(() => findChild(panel, "activityBrowser") === null);
            verify(!session.activities.joined);
            verify(!session.activities.audioEnabled);
            compare(session.activities.autoListen, false);
            compare(session.activities.audioListening, false);
            verify(session.call !== null);
        } finally {
            panel.destroy();
        }
    }

    function test_passiveVideoAndRepeatedPreviewDemandNeverEnableSound() {
        connectedCall([]);
        session.activities.apps = [{appId: "board", name: "Board game", running: true}];
        session.activities.setAudioAvailable(true);
        session.activities.setVideoSurfaceRequested(true);
        session.activities.joinForVideoSurface("board");
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            compare(session.activities.autoListen, false);
            compare(session.activities.currentSession.view, App.ActivitySession.Call);
            const toggle = load("ActivityAudioButton", {
                activities: session.activities,
                session: session.activities.currentSession
            }, testCase.Window.contentItem);
            verify(toggle.visible);
            for (let attempt = 0; attempt < 3; ++attempt) {
                session.activities.previewRequested = true;
                compare(session.activities.audioListening, false);
                compare(session.activities.audioEnabled, false);
                compare(browser.audioMuted, true);
                mouseClick(toggle);
                compare(session.activities.audioMuted, true);
                mouseClick(toggle);
                compare(session.activities.audioMuted, false);
                compare(session.activities.audioListening, false);
                compare(browser.audioMuted, true);
                session.activities.previewRequested = false;
                compare(child(panel, "activityBrowser"), browser);
                compare(browser.audioMuted, true);
            }
        } finally {
            session.activities.setVideoSurfaceRequested(false);
            panel.destroy();
        }
    }

    function test_leavingActivityOrVoiceDestroysItsBrowser_data() {
        return [{tag: "activity", voice: false}, {tag: "voice", voice: true}];
    }

    function test_aNewActivityGenerationReplacesTheBrowser() {
        prepareActivity();
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            session.activities.replaceBridge();
            tryVerify(() => {
                const replacement = findChild(panel, "activityBrowser");
                return replacement !== null && replacement !== browser;
            });
            const replacement = loadedBrowser(panel);
            verify(replacement !== browser);
            compare(session.activities.joined, true);
            compare(call.connected, true);
        } finally {
            panel.destroy();
        }
    }

    function test_leavingActivityOrVoiceDestroysItsBrowser(data) {
        prepareActivity();
        const panel = callPanel();
        try {
            loadedBrowser(panel);
            const loader = child(panel, "activityViewLoader");
            if (data.voice)
                session.endCall();
            else
                mouseClick(child(panel, "leaveActivityButton"));
            tryCompare(loader, "active", false);
            tryVerify(() => findChild(panel, "activityBrowser") === null);
            compare(session.activities.joined, false);
            if (!data.voice)
                compare(call.connected, true);
        } finally {
            panel.destroy();
        }
    }

    function test_onlyUserClickedHttpsLinksFromTheTrustedActivityCanOpenExternally() {
        prepareActivity();
        const panel = callPanel();
        try {
            const host = loadedHost(panel);
            loadedBrowser(panel);
            const link = "https://service.example.test/watch?id=item#details";
            verify(host.canOpenExternalUrl(link, true));
            verify(!host.canOpenExternalUrl(link, false), "script-created popups are rejected");
            for (const url of [
                "http://service.example.test/watch",
                "https://user@service.example.test/watch",
                "javascript:alert(1)",
                "file:///private.txt"
            ])
                verify(!host.canOpenExternalUrl(url, true), url);
            session.activities.currentSession.minimize();
            verify(!host.canOpenExternalUrl(link, true), "a hidden activity cannot open links");
        } finally {
            panel.destroy();
        }
    }

    function test_fullscreenKeepsThePlayerAndRestoresThePanel_data() {
        return [{tag: "escape", exit: "escape"}, {tag: "minimize", exit: "minimize"}];
    }

    function test_fullscreenKeepsThePlayerAndRestoresThePanel(data) {
        prepareActivity();
        const panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const viewport = child(host, "activityViewport");
            const fullscreenWindow = child(host, "activityFullscreenWindow");
            browser.fullscreen = true;
            tryCompare(host, "fullscreen", true);
            tryCompare(browser, "width", viewport.width);
            tryCompare(browser, "height", viewport.height);
            compare(browser.parent, viewport);
            compare(viewport.parent, fullscreenWindow.contentItem);
            tryCompare(fullscreenWindow, "visible", true);

            if (data.exit === "escape")
                keyClick(Qt.Key_Escape);
            else
                session.activities.currentSession.minimize();
            tryCompare(host, "fullscreen", false);
            tryCompare(fullscreenWindow, "visible", false);
            compare(browser.parent, viewport);
            compare(viewport.parent, host);
            compare(child(panel, "activityBrowser"), browser);
            compare(session.activities.joined, true);
            compare(call.connected, true);
        } finally {
            panel.destroy();
        }
    }

    function test_endingWhileFullscreenDestroysTheWindowAndBrowser_data() {
        return [
            {tag: "leave", end: "leave"},
            {tag: "remote-host", end: "remote"},
            {tag: "voice", end: "voice"},
            {tag: "replacement", end: "replacement"},
            {tag: "panel", end: "panel"}
        ];
    }

    function test_endingWhileFullscreenDestroysTheWindowAndBrowser(data) {
        prepareActivity();
        let panel = callPanel();
        try {
            const browser = loadedBrowser(panel);
            const host = child(panel, "activityHost");
            const viewport = child(host, "activityViewport");
            const fullscreenWindow = child(host, "activityFullscreenWindow");
            browser.fullscreen = true;
            tryCompare(host, "fullscreen", true);
            uiTestHarness.watchActivityWindow(fullscreenWindow);
            let returnedToDestroyingHost = false;
            viewport.parentChanged.connect(() => {
                if (host.destroying && viewport.parent === host)
                    returnedToDestroyingHost = true;
            });
            if (data.end === "leave")
                session.activities.currentSession.leave();
            else if (data.end === "remote")
                session.activities.endRemoteActivity();
            else if (data.end === "voice")
                session.endCall();
            else if (data.end === "replacement")
                session.activities.replaceBridge();
            else {
                panel.destroy();
                panel = null;
            }
            if (data.end === "replacement") {
                tryVerify(() => {
                    const replacement = findChild(panel, "activityBrowser");
                    return replacement !== null && replacement !== browser;
                });
            } else {
                tryVerify(() => findChild(panel, "activityBrowser") === null);
            }
            tryVerify(() => !uiTestHarness.activityWindowAlive());
            compare(returnedToDestroyingHost, false);
            verify(testCase.Window.window.visible);
            if (data.end === "replacement") {
                const replacement = loadedBrowser(panel);
                verify(replacement !== browser);
                compare(child(panel, "activityHost").fullscreen, false);
                compare(session.activities.joined, true);
            } else if (data.end !== "panel") {
                compare(session.activities.joined, false);
            }
            if (data.end !== "voice")
                compare(call.connected, true);
        } finally {
            if (panel)
                panel.destroy();
        }
    }
}
