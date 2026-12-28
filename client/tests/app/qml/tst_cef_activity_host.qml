import QtQuick
import QtQuick.Controls.Basic
import QtTest
import driscord as App

UiTestCase {
    id: testCase
    name: "CefActivityHost"

    Component {
        id: persistentOverlayItem

        Item {
            objectName: "persistentOverlayItem"
            width: 1
            height: 1
            visible: true
        }
    }

    Component {
        id: focusPopup

        Popup {
            id: popup
            property Item overlayParent
            objectName: "activityOverlapPopup"
            parent: overlayParent
            popupType: Popup.Item
            width: 240
            height: 120
            focus: true

            TextField {
                objectName: "activityOverlapPopupInput"
                anchors.fill: parent
                text: "focused popup"
            }
        }
    }

    Component {
        id: tooltipButton

        Button {
            objectName: "activityOverlapTooltipButton"
            text: "Hover target"
            hoverEnabled: true
            ToolTip.visible: hovered
            ToolTip.delay: 0
            ToolTip.timeout: 5000
            ToolTip.text: "Hover tooltip"
        }
    }

    Component {
        id: outsideOverlayFocusTarget

        Item {
            objectName: "outsideOverlayFocusTarget"
            width: 1
            height: 1
            focus: true
            activeFocusOnTab: true
        }
    }

    function makeHost() {
        failOnWarning(/Binding loop detected/);
        connectedCall([]);
        const activities = session.activities;
        activities.apps = [{
            appId: "overlap-test",
            name: "Overlap test",
            running: false,
            participantCount: 0
        }];
        activities.open();
        activities.choose("overlap-test");
        const activitySession = activities.currentSession;
        verify(activitySession !== null);
        compare(activitySession.view, App.ActivitySession.Activity);

        const host = load("CefActivityHost", {
            session: activitySession,
            bridge: activitySession.bridge,
            width: 640,
            height: 360
        }, testCase.Window.contentItem);
        tryCompare(host, "browserPresented", true);
        return host;
    }

    function test_freeCefLayoutUsesTheWholeBrowserWithoutARegisteredVideo() {
        const host=makeHost(),activity=session.activities.currentSession;
        try {
            activity.presentation={layout:"cef",token:"custom",mediaId:"own-ui",title:"Own interface"};
            activity.setPictureInPicture(true);
            const viewer=child(host,"activityPictureInPicture"),browser=child(host,"activityBrowser");
            tryCompare(host,"cefPictureInPicture",true);
            tryCompare(viewer,"presenting",true);
            tryCompare(browser,"width",viewer.width);
            tryCompare(browser,"height",viewer.height);
            compare(browser.opacity,1);compare(viewer.contentAspectRatio,0);
            compare(child(viewer.contentItem,"pictureInPictureContentDragArea").enabled,false);
            activity.setPictureInPicture(false);
            tryCompare(browser,"width",host.width);
        } finally {host.destroy();}
    }

    function test_audioLayoutPlacesCefArtworkOnlyInsideTheThumbnail() {
        const host=makeHost(),activity=session.activities.currentSession;
        try {
            activity.presentation={layout:"audio",token:"music",mediaId:"track",title:"Track",artist:"Artist",cefSurface:true};
            activity.setPictureInPicture(true);
            const viewer=child(host,"activityPictureInPicture"),browser=child(host,"activityBrowser");
            tryCompare(viewer,"presenting",true);
            tryCompare(browser,"width",80);tryCompare(browser,"height",80);
            compare(viewer.contentAspectRatio,0);
            compare(viewer.width,viewer.minimumWidth);compare(viewer.height,128);
            viewer.x=140;viewer.y=180;viewer.width=420;
            activity.presentation={};
            waitForPolish(viewer);
            compare(viewer.layout,"audio");
            compare(viewer.x,140);compare(viewer.y,180);compare(viewer.width,420);compare(viewer.height,128);
            activity.presentation={layout:"audio",token:"music",mediaId:"next",title:"Next track",artist:"Another artist",cefSurface:true};
            waitForPolish(viewer);
            compare(viewer.x,140);compare(viewer.y,180);compare(viewer.width,420);compare(viewer.height,128);
            activity.presentation={layout:"video",token:"video",mediaId:"item",title:"Video",cefSurface:true,aspectRatio:16/9};
            tryCompare(browser,"width",viewer.width);
        } finally {host.destroy();}
    }

    function test_popupsPreserveTheCompositedBrowserAndItsSession() {
        const host = makeHost();
        const browser = child(host, "activityBrowser");
        const overlay = host.Overlay.overlay;
        verify(overlay !== null);
        let persistentItem = null;
        let popup = null;
        let focusTarget = null;
        try {
            persistentItem = persistentOverlayItem.createObject(overlay);
            verify(persistentItem !== null);

            popup = focusPopup.createObject(testCase, {overlayParent: overlay});
            verify(popup !== null);
            popup.open();
            const input = child(popup, "activityOverlapPopupInput");
            input.forceActiveFocus();
            tryCompare(browser, "visible", true);

            popup.close();
            tryCompare(popup, "visible", false);
            tryCompare(overlay, "visible", true);
            tryCompare(browser, "visible", true);
            compare(child(host, "activityBrowser"), browser, "closing the popup keeps the browser instance");
            compare(browser.activities, session.activities.currentSession);
            compare(browser.bridge, session.activities.currentSession.bridge);

            popup.open();
            input.forceActiveFocus();
            tryCompare(browser, "visible", true);
            focusTarget = outsideOverlayFocusTarget.createObject(testCase.Window.contentItem);
            verify(focusTarget !== null);
            focusTarget.forceActiveFocus();
            tryCompare(testCase.Window.window, "activeFocusItem", focusTarget);
            compare(popup.visible, true, "the focused popup remains open after focus moves elsewhere");
            compare(browser.visible, true, "a popup does not hide the composited browser");
            popup.close();
            tryCompare(popup, "visible", false);
            tryCompare(overlay, "visible", true);
            tryCompare(browser, "visible", true);
        } finally {
            popup?.destroy();
            focusTarget?.destroy();
            persistentItem?.destroy();
            host.destroy();
        }
    }

    function test_hiddenActivityKeepsItsMonitorSurfaceRegistered() {
        const host = makeHost();
        const activitySession = session.activities.currentSession;
        const browser = child(host, "activityBrowser");
        try {
            compare(activitySession.videoItem, browser);
            activitySession.videoSurfaceRequested = true;
            activitySession.minimize();
            tryCompare(host, "browserPresented", false);
            compare(activitySession.videoItem, browser);
            host.visible = false;
            compare(activitySession.videoItem, browser);
            activitySession.videoSurfaceRequested = false;
            compare(activitySession.videoItem, browser);
        } finally {
            host.destroy();
        }
        tryCompare(activitySession, "videoItem", null);
    }

    function test_inactiveAuthorizationLifecycleUsesPendingAwareActivitiesCancellation_data() {
        return [
            {tag: "owner-hidden-restored", reason: App.ActivityAuthorization.OwnerHidden},
            {tag: "host-hidden-restored", reason: App.ActivityAuthorization.HostHidden},
            {tag: "host-destroyed", reason: App.ActivityAuthorization.HostDestroyed},
            {tag: "replacement", reason: App.ActivityAuthorization.BridgeChanged}
        ];
    }

    function test_inactiveAuthorizationLifecycleUsesPendingAwareActivitiesCancellation(data) {
        const host = makeHost();
        const activities = session.activities;
        const owner = testCase.Window.window;
        const reasons = [];
        const record = reason => reasons.push(reason);
        let destroyed = false;
        activities.authorizationCancelled.connect(record);
        try {
            compare(activities.currentSession.authorization.active, false);
            if (data.tag === "owner-hidden-restored")
                owner.hide();
            else if (data.tag === "host-hidden-restored")
                host.visible = false;
            else if (data.tag === "replacement")
                activities.replaceBridge();
            else {
                host.destroy();
                destroyed = true;
            }
            tryVerify(() => reasons.includes(data.reason));
            if (data.tag === "owner-hidden-restored")
                owner.show();
            else if (data.tag === "host-hidden-restored")
                host.visible = true;
            compare(activities.currentSession.authorization.active, false);
        } finally {
            activities.authorizationCancelled.disconnect(record);
            owner.show();
            if (!destroyed)
                host.destroy();
        }
    }

    function test_cefPictureUsesTheExistingBrowserWithoutAFrameExportLease() {
        const host = makeHost();
        const activity = session.activities.currentSession;
        try {
            const browser = child(host, "activityBrowser");
            const owner = browser.Window.window;
            host.exportedAspectRatio = 4 / 3;
            activity.presentation = {token:"cef",mediaId:"one",cefSurface:true,aspectRatio:16/9,
                surfaceMode:"inline",surfaceId:"mock-inline"};
            activity.setPictureInPicture(true);
            const viewer = child(host,"activityPictureInPicture");
            tryCompare(viewer,"visible",true);
            tryCompare(browser.Window,"window",viewer);
            compare(viewer.videoItem.objectName,"activityPictureInPictureCefContent");
            compare(videoSinks.sinkCount("preview:activity:"+activity.activityId),0);
            viewer.hide();
            tryCompare(host,"videoPresentationMode","picture-in-picture");
            compare(activity.lastVideoPresentation.presentation,"picture-in-picture");
            viewer.show();
            tryCompare(viewer,"presenting",true);
            compare(browser.opacity,0,"old activity UI stays masked until the SDK acknowledges PiP layout");
            activity.presentation = {token:"cef",mediaId:"one",cefSurface:true,aspectRatio:16/9,
                surfaceMode:"picture-in-picture",surfaceId:host.requestedPresentationId};
            tryCompare(browser,"opacity",1);
            activity.presentation = {token:"cef",mediaId:"one",cefSurface:true,aspectRatio:9/16,
                surfaceMode:"picture-in-picture",surfaceId:host.requestedPresentationId};
            compare(viewer.contentAspectRatio,9/16,"fallback ratio must not replace the CEF aspect binding");
            compare(activity.lastVideoPresentation.presentation,"picture-in-picture");
            activity.presentation = {};
            compare(viewer.videoItem.objectName,"activityPictureInPictureCefContent");
            compare(browser.opacity,0,"clearing an item never reveals its original page");
            activity.open();
            tryCompare(browser.Window,"window",owner);
            tryCompare(browser,"opacity",1,5000,"return after clearing restores the activity controls");
            activity.presentation = {token:"cef",mediaId:"two",cefSurface:true,
                surfaceMode:"inline",surfaceId:host.requestedPresentationId};
            tryCompare(browser,"opacity",1);
            compare(child(host,"activityBrowser"),browser);
            activity.presentation = {};
            tryCompare(browser,"opacity",1,5000,"clearing inline must leave the activity controls visible");
        } finally { host.destroy(); }
    }

    function test_independentVideoStaysPresentedWhenMetadataIsReplacedOrCleared() {
        const host=makeHost();
        const activity=session.activities.currentSession;
        try {
            const browser=child(host,"activityBrowser");
            activity.localVideo={token:"video-owner",sourceId:"source",kind:"video",ready:true,
                width:1280,height:720,cefSurface:true,surfaceMode:"inline",surfaceId:"mock-inline"};
            activity.setPictureInPicture(true);
            const viewer=child(host,"activityPictureInPicture");
            tryCompare(viewer,"presenting",true);
            tryCompare(browser.Window,"window",viewer);
            activity.localVideo={token:"video-owner",sourceId:"source",kind:"video",ready:true,
                width:1280,height:720,cefSurface:true,surfaceMode:"picture-in-picture",surfaceId:host.requestedPresentationId};
            tryCompare(browser,"opacity",1);
            compare(viewer.contentAspectRatio,16/9);
            activity.presentation={token:"controls",mediaId:"one",title:"First",actions:[]};
            activity.presentation={token:"other-controls",mediaId:"two",title:"Second",actions:[],aspectRatio:1};
            activity.presentation={};
            compare(browser.opacity,1);
            compare(activity.localVideo.sourceId,"source");
            compare(viewer.contentAspectRatio,16/9);
            compare(viewer.videoItem.objectName,"activityPictureInPictureCefContent");
            activity.localVideo={token:"video-owner",sourceId:"canvas",kind:"canvas",ready:true,
                width:1024,height:1024,lockAspectRatio:false,cefSurface:true,
                surfaceMode:"picture-in-picture",surfaceId:host.requestedPresentationId};
            compare(viewer.contentAspectRatio,0);
            verify(viewer.minimumWidth<280);
            const minimumWidth=viewer.minimumWidth;
            viewer.width=240;viewer.height=120;
            activity.presentation={token:"metadata-only",mediaId:"three",title:"New title",actions:[],lockAspectRatio:true};
            activity.presentation={};
            compare(viewer.width,240);
            compare(viewer.minimumWidth,minimumWidth);
            activity.localVideo={token:"video-owner",sourceId:"",kind:"none",ready:false,width:0,height:0};
            compare(browser.opacity,0);
            activity.open();
            tryCompare(browser,"opacity",1);
        } finally {host.destroy();}
    }

    function test_hoverTooltipPreservesTheCompositedBrowser() {
        const host = makeHost();
        let tooltip = null;
        try {
            const browser = child(host, "activityBrowser");
            tooltip = tooltipButton.createObject(testCase.Window.contentItem, {x: 660, y: 20});
            verify(tooltip !== null);

            mouseMove(tooltip, tooltip.width / 2, tooltip.height / 2);
            tryVerify(() => tooltip.ToolTip.visible);
            compare(browser.visible, true);
        } finally {
            tooltip?.destroy();
            host.destroy();
        }
    }

    function test_providerCanUnlockArtworkAspectAndShowMutedAudioHintWithoutUnmuting() {
        const host = makeHost();
        const activity = session.activities.currentSession;
        try {
            activity.presentation = {token:"art",mediaId:"cover",cefSurface:true,aspectRatio:1,lockAspectRatio:false};
            activity.setPictureInPicture(true);
            const viewer = child(host,"activityPictureInPicture");
            tryCompare(viewer,"presenting",true);
            compare(viewer.contentAspectRatio,0);
            verify(viewer.minimumWidth < 280);
            viewer.width=240;viewer.height=120;
            compare(viewer.width,240);compare(viewer.height,120);
            session.activities.setAudioMuted(true);
            activity.audioEnableBlocked();
            tryCompare(viewer,"controlsShown",true);
            const mute=child(viewer.contentItem,"pictureInPictureMute");
            tryVerify(()=>findChild(mute,"pipButtonTooltip")!==null);
            verify(child(mute,"pipButtonTooltip").text.includes("speaker"));
            compare(activity.audioMuted,true);
            compare(child(host,"activityBrowser").audioMuted,true);
            session.activities.setAudioMuted(false);
            mouseMove(viewer.contentItem,-20,-20);
            tryVerify(()=>findChild(mute,"pipButtonTooltip")===null);
        } finally {host.destroy();}
    }
}
