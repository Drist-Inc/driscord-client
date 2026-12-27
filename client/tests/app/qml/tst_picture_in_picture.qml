import QtQuick
import QtMultimedia
import QtTest
import driscord

UiTestCase {
    id: testCase
    name: "PictureInPicture"

    Component {
        id: content
        Rectangle {
            objectName: "suppliedPictureInPictureContent"
            color: Theme.bgDeepest
        }
    }

    Component {
        id: pipIcon
        Image {
            source: "qrc:/icons/picture-in-picture.svg"
            width: 24
            height: 24
            sourceSize: Qt.size(24, 24)
        }
    }

    Component {
        id: hoverContent
        Rectangle {
            color: Theme.bgDeepest
            MouseArea { anchors.fill: parent; hoverEnabled: true }
        }
    }
    Component {
        id: interactiveContent
        MouseArea {
            objectName: "freeCefActivityInput"
            property int clicks: 0
            onClicked: ++clicks
        }
    }

    function test_audioLayoutCentersMetadataAndActionsAboveAFullWidthTimeline() {
        failOnWarning(/Binding loop detected|Cannot stack/);
        const calls = [];
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "<b>Track</b>", muteText: "Mute", stopText: "Leave", audioMuted: false,
            presentation: {layout:"audio",token:"audio",mediaId:"track",artist:"Artist",backgroundColor:Theme.brand,
                actions:[{id:"previous",label:"Previous",icon:"skip-back",enabled:true},{id:"toggle",label:"Pause",icon:"pause",enabled:true},
                    {id:"next",label:"Next",icon:"skip-forward",enabled:true}],timeline:{position:42,duration:120,rate:0,seekable:true}},
            audioState:{token:"gain",ready:true,volume:70,maximum:100,muted:false},volumeCallback:()=>{},
            returnCallback: () => calls.push("return"), muteCallback: muted => {}, stopCallback: () => calls.push("stop"), closeCallback: () => {},
            actionCallback: (token,media,id) => calls.push(id), seekCallback: (token,media,position) => {}
        });
        waitForPolish(viewer);
        mouseMove(viewer.contentItem, viewer.width / 2, viewer.height / 2);
        tryCompare(viewer, "audioExpansion", 1);
        compare(viewer.width,viewer.minimumWidth);compare(viewer.height,128);
        compare(viewer.activateOnPointer,false);
        compare(Boolean(viewer.flags & Qt.WindowDoesNotAcceptFocus),Qt.platform.os === "windows");
        const cover = child(viewer.contentItem,"suppliedPictureInPictureContent");
        const track = child(viewer.contentItem,"pictureInPictureTrack");
        const artist = child(viewer.contentItem,"pictureInPictureArtist");
        const progress = child(viewer.contentItem,"pictureInPictureProgress");
        compare(cover.width,80);compare(cover.height,80);
        compare(cover.mapToItem(viewer.contentItem,0,0).x,Theme.space16);
        compare(track.text,"<b>Track</b>");compare(track.textFormat,Text.PlainText);
        compare(track.horizontalAlignment,Text.AlignHCenter);compare(artist.horizontalAlignment,Text.AlignHCenter);
        const next=child(viewer.contentItem,"pictureInPictureAction-next"),previous=child(viewer.contentItem,"pictureInPictureAction-previous");
        const previousPoint=previous.mapToItem(viewer.contentItem,0,0), nextPoint=next.mapToItem(viewer.contentItem,next.width,0);
        const titlePoint=track.mapToItem(viewer.contentItem,track.width/2,0);
        fuzzyCompare((previousPoint.x+nextPoint.x)/2,titlePoint.x,1);
        const pause=child(viewer.contentItem,"pictureInPictureAction-toggle");
        fuzzyCompare(pause.mapToItem(viewer.contentItem,0,pause.height/2).y,
            child(viewer.contentItem,"pictureInPictureMute").mapToItem(viewer.contentItem,0,Theme.controlHeightCompact/2).y,1);
        fuzzyCompare(pause.mapToItem(viewer.contentItem,pause.width/2,0).x,titlePoint.x,1);
        verify(previous.width<pause.width);verify(next.width<pause.width);
        verify(progress.mapToItem(viewer.contentItem,0,0).y > cover.mapToItem(viewer.contentItem,0,cover.height).y);
        verify(progress.width > viewer.width*0.9);
        compare(child(viewer.contentItem,"pictureInPictureStop").visible,false);
        mouseMove(viewer.contentItem,-20,-20);tryCompare(viewer,"controlsShown",false);
        tryCompare(viewer,"audioExpansion",0);
        mouseMove(viewer.contentItem,viewer.width/2,viewer.height/2);tryCompare(viewer,"audioExpansion",1);
        mouseClick(previous);mouseClick(child(viewer.contentItem,"pictureInPictureAction-toggle"));mouseClick(next);
        mouseClick(child(viewer.contentItem,"pictureInPictureReturn"));
        compare(calls,["previous","toggle","next","return"]);
        viewer.width=viewer.minimumWidth;
        waitForPolish(viewer);
        verify(track.width>0);
        verify(next.mapToItem(viewer.contentItem,next.width,0).x < child(viewer.contentItem,"pictureInPictureMute").mapToItem(viewer.contentItem,0,0).x);
        const stableCenter=pause.mapToItem(viewer.contentItem,pause.width/2,0).x;
        const stableTop=pause.mapToItem(viewer.contentItem,0,0).y;
        viewer.presentation=Object.assign({},viewer.presentation,{actions:viewer.presentation.actions.map(action=>Object.assign({},action,{enabled:action.id!=="previous" && action.id!=="next"}))});
        waitForPolish(viewer);
        fuzzyCompare(pause.mapToItem(viewer.contentItem,pause.width/2,0).x,stableCenter,1);
        compare(previous.visible,true);compare(previous.enabled,false);
        mouseClick(previous);
        compare(next.visible,true);compare(next.enabled,false);
        mouseClick(next);
        compare(calls,["previous","toggle","next","return"],"a shown disabled action must not dispatch");
        viewer.label="A much longer replacement track title that still needs an ellipsis after the second line";
        viewer.presentation=Object.assign({},viewer.presentation,{artist:""});
        waitForPolish(viewer);
        fuzzyCompare(pause.mapToItem(viewer.contentItem,0,0).y,stableTop,1);
        compare(track.lineCount, 2);
        compare(track.truncated, true);
        verify(track.mapToItem(viewer.contentItem, 0, track.height).y <= stableTop);
        const mute=child(viewer.contentItem,"pictureInPictureMute");
        mouseMove(mute,mute.width/2,mute.height/2);
        const popup=child(viewer.contentItem,"pictureInPictureVolumePopup"),volume=child(viewer.contentItem,"pictureInPictureVolume");
        tryCompare(popup,"visible",true);
        compare(volume.orientation,Qt.Horizontal);verify(volume.width>80);compare(popup.height,Theme.controlHeightCompact);
        verify(popup.y+popup.height <= pause.mapToItem(viewer.contentItem,0,0).y);
        verify(popup.x+popup.width <= child(viewer.contentItem,"pictureInPictureClose").mapToItem(viewer.contentItem,0,0).x);
        const volumeX=volume.x,volumeWidth=volume.width;
        viewer.audioState=Object.assign({},viewer.audioState,{volume:5});
        waitForPolish(viewer);
        compare(volume.x,volumeX);compare(volume.width,volumeWidth);
        viewer.audioState=Object.assign({},viewer.audioState,{volume:100});
        waitForPolish(viewer);
        compare(volume.x,volumeX);compare(volume.width,volumeWidth);
        const mutePoint=mute.mapToItem(viewer.contentItem,mute.width/2,0);
        mouseMove(viewer.contentItem,mutePoint.x,(popup.y+popup.height+mutePoint.y)/2);
        wait(160);
        compare(popup.visible,true,"the route from speaker to slider must keep the popup open");
        mouseMove(volume,volume.width/2,volume.height/2);
        mouseClick(volume,volume.width/2,volume.height/2);
        compare(calls,["previous","toggle","next","return"],"changing volume must not press an underlying playback action");

        viewer.presentation=Object.assign({},viewer.presentation,{backgroundColor:"#f0f0f0"});
        compare(track.color, Theme.bgDeepest);
        compare(artist.color, Theme.neutral);
        compare(pause.iconColor, Theme.bgDeepest);
        compare(child(viewer.contentItem,"pictureInPictureAudioElapsed").color, Theme.bgDeepest);
        compare(child(viewer.contentItem,"pictureInPicturePlayedProgress").color, Theme.bgDeepest);
        compare(popup.color, Theme.bgDeepest);
        viewer.presentation=Object.assign({},viewer.presentation,{backgroundColor:"#171717"});
        compare(track.color, Theme.textStrong);
        compare(artist.color, Theme.textNormal);
        compare(pause.iconColor, Theme.textStrong);
        compare(child(viewer.contentItem,"pictureInPicturePlayedProgress").color, Theme.textStrong);
    }

    function test_audioHoverExpandsContentWithoutMovingOrResizingTheWindow() {
        const viewer=load("PictureInPicture",{videoContent:content,label:"A long track title with room to wrap",muteText:"Mute",stopText:"Leave",audioMuted:false,
            presentation:{layout:"audio",artist:"Artist",actions:[{id:"toggle",label:"Pause",icon:"pause",enabled:true}],
                timeline:{position:2,duration:100,rate:1,seekable:true}},
            returnCallback:()=>{},muteCallback:()=>{},stopCallback:()=>{},closeCallback:()=>{},actionCallback:()=>{},seekCallback:()=>{}});
        mouseMove(viewer.contentItem,-20,-20);
        tryCompare(viewer,"audioExpansion",0);
        const cover=child(viewer.contentItem,"suppliedPictureInPictureContent"),artist=child(viewer.contentItem,"pictureInPictureArtist"),track=child(viewer.contentItem,"pictureInPictureTrack");
        const controls=child(viewer.contentItem,"pictureInPictureControlPane"),actions=child(viewer.contentItem,"pictureInPicturePlaybackActions"),close=child(viewer.contentItem,"pictureInPictureClose");
        const bounds=Qt.rect(viewer.x,viewer.y,viewer.width,viewer.height),large=cover.width;
        compare(large,104);compare(track.font.pixelSize,Theme.fontTitle);compare(artist.font.pixelSize,Theme.fontMd);
        compare(track.lineCount, 2);
        compare(track.truncated, false);
        compare(controls.opacity,0);compare(actions.opacity,0);compare(close.opacity,0);
        compare(controls.enabled,false);compare(actions.enabled,false);
        mouseMove(viewer.contentItem,viewer.width/2,viewer.height/2);
        tryCompare(viewer,"audioExpansion",1);
        tryCompare(cover,"width",80);compare(track.font.pixelSize,Theme.fontMd);
        compare(controls.opacity,1);compare(actions.opacity,1);compare(close.opacity,1);
        compare(Qt.rect(viewer.x,viewer.y,viewer.width,viewer.height),bounds);
        mouseMove(viewer.contentItem,-20,-20);
        wait(Theme.animFast);
        verify(viewer.audioExpansion>0 && viewer.audioExpansion<1,"collapse animates instead of snapping");
        mouseMove(viewer.contentItem,viewer.width/2,viewer.height/2);
        tryCompare(viewer,"audioExpansion",1,1000,"an interrupted transition reverses immediately");
        mouseMove(viewer.contentItem,-20,-20);tryCompare(viewer,"audioExpansion",0);
        tryCompare(cover,"width",large);compare(Qt.rect(viewer.x,viewer.y,viewer.width,viewer.height),bounds);
    }

    function test_audioKeyboardInteractionRevealsControlsUntilEscape() {
        const viewer=load("PictureInPicture",{videoContent:content,label:"Track",muteText:"Mute",stopText:"Leave",audioMuted:false,
            presentation:{layout:"audio",artist:"Artist",actions:[{id:"toggle",label:"Pause",icon:"pause",enabled:true}]},
            returnCallback:()=>{},muteCallback:()=>{},stopCallback:()=>{},closeCallback:()=>{},actionCallback:()=>{}});
        // Let the first frame deliver its initial hover before moving the pointer outside.
        verify(waitForRendering(viewer.contentItem));
        mouseMove(viewer.contentItem,-20,-20);tryCompare(viewer,"audioExpansion",0);
        if (Qt.platform.os === "windows") {verify(viewer.flags & Qt.WindowDoesNotAcceptFocus);return;}
        viewer.requestActivate();
        const area=child(viewer.contentItem,"pictureInPictureContentDragArea");
        area.forceActiveFocus();
        uiTestHarness.pressTab(viewer);
        tryCompare(viewer,"audioKeyboardControls",true);tryCompare(viewer,"audioExpansion",1);
        uiTestHarness.pressEscape(viewer);
        tryCompare(viewer,"audioKeyboardControls",false);tryCompare(viewer,"audioExpansion",0);
    }

    function test_audioActionsWithDuplicateIconsKeepDistinctClickableSlots() {
        failOnWarning(/Binding loop detected|Cannot stack/);
        const calls=[],entries=[{id:"a",label:"A",icon:"play",enabled:true},{id:"b",label:"B",icon:"rotate-left",enabled:true},
            {id:"c",label:"C",icon:"more-horizontal",enabled:true},{id:"d",label:"D",icon:"more-horizontal",enabled:true}];
        const viewer=load("PictureInPicture",{videoContent:content,label:"Track",muteText:"Mute",stopText:"Leave",audioMuted:false,
            presentation:{layout:"audio",token:"opaque",mediaId:"one",actions:entries},
            returnCallback:()=>{},muteCallback:()=>{},stopCallback:()=>{},closeCallback:()=>{},actionCallback:(token,media,id)=>calls.push(id)});
        waitForPolish(viewer);
        mouseMove(viewer.contentItem,viewer.width/2,viewer.height/2);
        tryCompare(viewer,"audioExpansion",1);
        const buttons=entries.map(entry=>child(viewer.contentItem,"pictureInPictureAction-"+entry.id));
        const points=buttons.map(button=>button.mapToItem(viewer.contentItem,0,0));
        for(let i=0;i<buttons.length;++i) {
            for(let j=i+1;j<buttons.length;++j) verify(Math.abs(points[i].x-points[j].x)>=Math.min(buttons[i].width,buttons[j].width));
            mouseClick(buttons[i]);
        }
        compare(calls,["a","b","c","d"]);
    }

    function test_freeCefLayoutLeavesContentInputAndOnlyProvidesClose() {
        let closed=0;
        const viewer = load("PictureInPicture", {
            videoContent: interactiveContent, label:"Own UI", muteText:"Mute",stopText:"Leave",audioMuted:false,
            presentation:{token:"volume",mediaId:"item",volume:{value:75,maximum:100,muted:false}},
            volumeCallback:()=>{},contentDraggable:true,contentClickCallback:()=>fail("native video click must not intercept free CEF"),
            returnCallback:()=>fail("unexpected return"),muteCallback:()=>{},stopCallback:()=>{},closeCallback:()=>++closed
        });
        waitForPolish(viewer);
        viewer.requestActivate();
        child(viewer.contentItem,"pictureInPictureVolume").forceActiveFocus(Qt.TabFocusReason);
        tryCompare(child(viewer.contentItem,"pictureInPictureVolumePopup"),"visible",true);
        viewer.layout="cef";
        compare(viewer.activateOnPointer,true);
        verify(!(viewer.flags & Qt.WindowDoesNotAcceptFocus));
        tryCompare(child(viewer.contentItem,"pictureInPictureVolumePopup"),"visible",false);
        compare(child(viewer.contentItem,"pictureInPictureContentDragArea").enabled,false);
        compare(child(viewer.contentItem,"pictureInPictureName").visible,false);
        compare(child(viewer.contentItem,"pictureInPictureControlPane").visible,false);
        compare(child(viewer.contentItem,"pictureInPicturePlayback").visible,false);
        const own=child(viewer.contentItem,"freeCefActivityInput");
        compare(own.width,viewer.width);compare(own.height,viewer.height);
        mouseClick(own,70,70);compare(own.clicks,1);
        mouseMove(viewer.contentItem,viewer.width/2,viewer.height/2);
        mouseClick(child(viewer.contentItem,"pictureInPictureClose"));
        compare(closed,1);
    }
    Component {
        id: broadcastContent
        VideoSurface {
            objectName: "suppliedBroadcastContent"
            videoSinks: testCase.videoSinks
            sinkId: "pip-corners"
            radius: 0
            fillMode: VideoOutput.PreserveAspectCrop
        }
    }

    function test_videoSurfaceArrivalEdgesAndPreviewWatchdogs() {
        const surface = createTemporaryObject(broadcastContent, testCase);
        let arrivals = 0;
        surface.frameArrived.connect(() => ++arrivals);
        videoSinks.pushFrame(surface.sinkId, 64, 36);
        videoSinks.pushFrame(surface.sinkId, 128, 72);
        compare(arrivals, 1);
        surface.active = false;
        compare(surface.hasFrame, false);
        surface.active = true;
        videoSinks.pushFrame(surface.sinkId, 64, 36);
        compare(arrivals, 2);

        surface.sinkId = "preview:activity:test";
        videoSinks.pushFrame(surface.sinkId, 64, 36);
        videoSinks.pushFrame(surface.sinkId, 64, 36);
        compare(arrivals, 4);
        surface.sinkId = "pip-corners";
        compare(arrivals, 4);
        videoSinks.pushFrame(surface.sinkId, 64, 36);
        videoSinks.pushFrame(surface.sinkId, 64, 36);
        compare(arrivals, 5);
    }

    function test_opaqueVideoContentIsClippedAtAllFourCorners() {
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "Video", muteText: "Mute", stopText: "Leave", audioMuted: false,
            returnCallback: () => {}, muteCallback: muted => {}, stopCallback: () => {}, closeCallback: () => {}
        });
        waitForPolish(viewer);
        const supplied = child(viewer.contentItem, "suppliedPictureInPictureContent");
        supplied.color = Theme.brand;
        mouseMove(viewer.contentItem, -20, -20);
        verify(waitForRendering(supplied));
        const pixels = grabImage(viewer.contentItem);
        const right = viewer.width - 1, bottom = viewer.height - 1;
        compare(pixels.alpha(0, 0), 0, "top-left");
        compare(pixels.alpha(right, 0), 0, "top-right");
        compare(pixels.alpha(0, bottom), 0, "bottom-left");
        compare(pixels.alpha(right, bottom), 0, "bottom-right");
        compare(pixels.alpha(viewer.width / 2, viewer.height / 2), 255);
    }

    function test_broadcastVideoFrameIsClippedAtAllFourCorners() {
        const viewer = load("PictureInPicture", {
            videoContent: broadcastContent, label: "Stream", muteText: "Mute", stopText: "Leave", audioMuted: false,
            returnCallback: () => {}, muteCallback: muted => {}, stopCallback: () => {}, closeCallback: () => {}
        });
        waitForPolish(viewer);
        const supplied = child(viewer.contentItem, "suppliedBroadcastContent");
        compare(child(supplied, "surfaceVideo").cornerRadius, viewer.cornerRadius);
        videoSinks.pushBgraFrame("pip-corners", 640, 360, Theme.brand);
        tryCompare(supplied, "hasFrame", true);
        mouseMove(viewer.contentItem, -20, -20);
        verify(waitForRendering(supplied));
        const pixels = grabImage(viewer.contentItem);
        const right = viewer.width - 1, bottom = viewer.height - 1;
        compare(pixels.alpha(0, 0), 0, "top-left video");
        compare(pixels.alpha(right, 0), 0, "top-right video");
        compare(pixels.alpha(0, bottom), 0, "bottom-left video");
        compare(pixels.alpha(right, bottom), 0, "bottom-right video");
        compare(pixels.alpha(viewer.width / 2, viewer.height / 2), 255);
        mouseMove(viewer.contentItem, viewer.width / 2, viewer.height / 2);
        tryCompare(child(viewer.contentItem, "pictureInPictureControls"), "opacity", 1);
        const hovered = grabImage(viewer.contentItem);
        compare(hovered.alpha(0, 0), 0, "hovered top-left video");
        compare(hovered.alpha(right, 0), 0, "hovered top-right video");
        compare(hovered.alpha(0, bottom), 0, "hovered bottom-left video");
        compare(hovered.alpha(right, bottom), 0, "hovered bottom-right video");
    }

    function test_imageHoverShowsControlsAboveAHoverAcceptingContentItem() {
        const viewer = load("PictureInPicture", {
            videoContent: hoverContent, label: "Video", muteText: "Mute", stopText: "Leave", audioMuted: false,
            contentDraggable: true,
            returnCallback: () => {}, muteCallback: muted => {}, stopCallback: () => {}, closeCallback: () => {}
        });
        waitForPolish(viewer);
        const chrome = child(viewer.contentItem, "pictureInPictureControls");
        const area = child(viewer.contentItem, "pictureInPictureContentDragArea");
        mouseMove(viewer.contentItem, -20, -20);
        tryCompare(chrome, "opacity", 0);
        mouseMove(viewer.contentItem, viewer.width / 2, viewer.height / 2);
        tryCompare(area, "containsMouse", true);
        tryCompare(chrome, "opacity", 1);
        mouseMove(viewer.contentItem, -20, -20);
        tryCompare(chrome, "opacity", 0);
    }

    function test_pictureInPictureIconIsBundledAndPainted() {
        const icon = createTemporaryObject(pipIcon, testCase);
        verify(icon !== null);
        tryCompare(icon, "status", Image.Ready);
        verify(waitForRendering(icon));
        verify(grabImage(icon).alpha(3, 12) > 0);
    }

    function test_contentAndActionsComeFromTheCaller() {
        const actions = [];
        const viewer = load("PictureInPicture", {
            videoContent: content,
            label: "An activity",
            muteText: "Mute activity",
            stopText: "Leave activity",
            audioMuted: false,
            contentDraggable: true,
            returnCallback: () => actions.push("return"),
            muteCallback: muted => actions.push("mute:" + muted),
            stopCallback: () => actions.push("stop"),
            closeCallback: () => actions.push("close")
        });
        waitForPolish(viewer);
        const supplied = child(viewer.contentItem, "suppliedPictureInPictureContent");
        compare(supplied.width, viewer.width);
        compare(supplied.height, viewer.height);
        compare(viewer.contentHeightInset, 0);
        verify((viewer.flags & Qt.FramelessWindowHint) !== 0);
        const dragArea = child(viewer.contentItem, "pictureInPictureContentDragArea");
        verify(dragArea.width > 0 && dragArea.height > 0);
        compare(dragArea.acceptedButtons, Qt.LeftButton);
        compare(dragArea.cursorShape, Qt.OpenHandCursor);
        compare(typeof viewer.startSystemMove, "function");
        compare(typeof viewer.startSystemResize, "function");
        mouseClick(child(viewer.contentItem, "pictureInPictureReturn"));
        mouseClick(child(viewer.contentItem, "pictureInPictureMute"));
        viewer.audioMuted = true;
        mouseClick(child(viewer.contentItem, "pictureInPictureMute"));
        mouseClick(child(viewer.contentItem, "pictureInPictureStop"));
        viewer.close();
        compare(actions, ["return", "mute:true", "mute:false", "stop", "close"]);
    }

    function test_videoClickAndWindowDragAreSeparateGestures() {
        const clicks = [];
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "Video", muteText: "Mute", stopText: "Leave", audioMuted: false,
            returnCallback: () => {}, muteCallback: muted => {}, stopCallback: () => {}, closeCallback: () => {},
            contentDraggable: true, contentClickCallback: point => clicks.push(point)
        });
        waitForPolish(viewer);
        const area = child(viewer.contentItem, "pictureInPictureContentDragArea");
        mouseClick(area, 60, 60);
        compare(clicks.length, 1);
        const distance = area.drag.threshold + 10;
        mousePress(area, 60, 60);
        mouseMove(area, 60 + distance, 60, 10);
        verify(area.movingWindow);
        mouseRelease(area, 60 + distance, 60);
        compare(clicks.length, 1);

        viewer.presentation = {layout: "audio"};
        mousePress(area, 60, 60);
        verify(area.movingWindow, "Audio must start moving on press even when the host supplies a video click callback");
        mouseRelease(area, 60, 60);
        compare(clicks.length, 1);
    }

    function test_controlsOverlayTheWholeVideoAndHideAfterPointerLeaves() {
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "<b>Literal title</b>", muteText: "Mute", stopText: "Leave", audioMuted: false,
            returnCallback: () => {}, muteCallback: muted => {}, stopCallback: () => {}, closeCallback: () => {}
        });
        waitForPolish(viewer);
        const chrome = child(viewer.contentItem, "pictureInPictureControls");
        mouseMove(viewer.contentItem, -20, -20);
        tryCompare(chrome, "opacity", 0);
        mouseMove(viewer.contentItem, viewer.width / 2, viewer.height / 2);
        tryCompare(chrome, "opacity", 1);
        const title = child(viewer.contentItem, "pictureInPictureName");
        compare(title.text, "<b>Literal title</b>");
        compare(title.textFormat, Text.PlainText);
        compare(child(viewer.contentItem, "pictureInPictureProgress").visible, false);
        compare(child(viewer.contentItem, "pictureInPictureVolumePopup").visible, false);
        viewer.requestActivate();
        const back = child(viewer.contentItem, "pictureInPictureReturn");
        back.forceActiveFocus(Qt.TabFocusReason);
        mouseMove(viewer.contentItem, -20, -20);
        tryCompare(chrome, "opacity", 1);
        uiTestHarness.pressEscape(viewer);
        tryCompare(chrome, "opacity", 0);
        mouseMove(viewer.contentItem, -20, -20);
        tryCompare(chrome, "opacity", 0);
    }

    function test_providerActionsAndSeekKeepTheirIdentityAcrossTimelineUpdates() {
        const calls = [];
        const metadata = (token, mediaId, position) => ({
            token: token, mediaId: mediaId,
            actions: [{ id: "flip", label: "Flip", icon: "rotate-left", enabled: true }],
            timeline: { position: position, duration: 100, rate: 0, seekable: true }
        });
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "Other app", muteText: "Mute", stopText: "Leave", audioMuted: false,
            returnCallback: () => {}, muteCallback: muted => {}, stopCallback: () => {}, closeCallback: () => {},
            presentation: metadata("registration", "first", 20),
            actionCallback: (token, mediaId, id) => calls.push(["action", token, mediaId, id]),
            seekCallback: (token, mediaId, value) => calls.push(["seek", token, mediaId, value])
        });
        waitForPolish(viewer);
        const action = child(viewer.contentItem, "pictureInPictureAction-flip");
        const slider = child(viewer.contentItem, "pictureInPictureProgress");
        viewer.presentation = metadata("registration", "first", 30);
        compare(child(viewer.contentItem, "pictureInPictureAction-flip"), action);
        compare(child(viewer.contentItem, "pictureInPictureProgress"), slider);
        mouseClick(action);
        compare(calls[0], ["action", "registration", "first", "flip"]);
        mousePress(slider, slider.width * 0.3, slider.height / 2);
        viewer.presentation = metadata("replacement", "second", 10);
        mouseMove(slider, slider.width * 0.7, slider.height / 2, 10);
        mouseRelease(slider, slider.width * 0.7, slider.height / 2);
        compare(calls[1].slice(0, 3), ["seek", "registration", "first"]);
        verify(calls[1][3] > 60 && calls[1][3] < 80);
        compare(slider, child(viewer.contentItem, "pictureInPictureProgress"));
    }

    function test_unavailableActionsHideAndCannotLeakAnInProgressPressToTheVideo() {
        const calls = [];
        const metadata = enabled => ({token:"one",mediaId:"track",actions:[
            {id:"toggle",label:"Pause",icon:"pause",enabled:true},
            {id:"next",label:"Next",icon:"skip-forward",enabled:enabled}
        ]});
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "Video", muteText: "Mute", stopText: "Leave", audioMuted: false,
            contentDraggable: true, contentClickCallback: () => calls.push("video"),
            returnCallback: () => {}, muteCallback: muted => {}, stopCallback: () => {}, closeCallback: () => {},
            presentation: metadata(false), actionCallback: (token, media, action) => calls.push(action)
        });
        waitForPolish(viewer);
        const next = child(viewer.contentItem, "pictureInPictureAction-next");
        compare(next.visible, false);
        viewer.presentation = metadata(true);
        tryCompare(next, "visible", true);
        waitForPolish(viewer);
        const position = next.mapToItem(viewer.contentItem, next.width / 2, next.height / 2);
        mousePress(next, next.width / 2, next.height / 2);
        viewer.presentation = metadata(false);
        tryCompare(next, "visible", false);
        mouseRelease(viewer.contentItem, position.x, position.y);
        compare(calls.length, 0);
        viewer.presentation = metadata(true);
        tryCompare(next, "visible", true);
        waitForPolish(viewer);
        mouseClick(next);
        compare(calls, ["next"]);
    }

    function test_muteHoverOffersOnlyTheProvidersDeclaredVolumeRange() {
        const changes = [];
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "Volume provider", muteText: "Mute", stopText: "Leave", audioMuted: false,
            returnCallback: () => {}, muteCallback: muted => {}, stopCallback: () => {}, closeCallback: () => {},
            presentation: { token: "volume", mediaId: "first", volume: { value: 70, maximum: 100, muted: false } },
            volumeCallback: (token, mediaId, value, muted) => changes.push({token, mediaId, value, muted})
        });
        waitForPolish(viewer);
        const mute = child(viewer.contentItem, "pictureInPictureMute");
        const popup = child(viewer.contentItem, "pictureInPictureVolumePopup");
        const slider = child(viewer.contentItem, "pictureInPictureVolume");
        mouseMove(mute, mute.width / 2, mute.height / 2);
        tryCompare(popup, "visible", true);
        compare(slider.to, 100);
        compare(slider.value, 70);
        mouseMove(slider, slider.width / 2, slider.height / 2);
        mousePress(slider, slider.width / 2, slider.height / 2);
        verify(slider.pressed);
        mouseRelease(slider, slider.width / 2, slider.height / 2);
        verify(changes.length > 0);
        compare(changes[changes.length - 1].token, "volume");
        verify(changes[changes.length - 1].value >= 0 && changes[changes.length - 1].value <= 100);
        viewer.presentation = { token: "volume", mediaId: "first", volume: { value: 150, maximum: 200, muted: false } };
        compare(slider.to, 200);
        compare(slider.value, 150);
        viewer.presentation = {};
        tryCompare(popup, "visible", false);
        mouseMove(viewer.contentItem, -20, -20);
        tryCompare(child(viewer.contentItem, "pictureInPictureControls"), "opacity", 0);
    }

    function test_providerMuteOnlyChangesLocalVolumeAndRetainsTheLastLevelAcrossMedia() {
        const provider = [], native = [];
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "Local sound", muteText: "Mute", stopText: "Leave", audioMuted: false,
            returnCallback: () => {}, muteCallback: muted => native.push(muted), stopCallback: () => {}, closeCallback: () => {},
            presentation: {token:"local",mediaId:"one",volume:{value:70,maximum:100,muted:false}},
            volumeCallback: (token, mediaId, value, muted) => provider.push({token,mediaId,value,muted})
        });
        waitForPolish(viewer);
        const mute = child(viewer.contentItem, "pictureInPictureMute");
        mouseClick(mute);
        compare(provider, [{token:"local",mediaId:"one",value:70,muted:true}]);
        compare(native.length, 0);
        viewer.presentation = {token:"local",mediaId:"one",volume:{value:70,maximum:100,muted:true}};
        mouseClick(mute);
        compare(provider[1], {token:"local",mediaId:"one",value:70,muted:false});
        viewer.presentation = {token:"local",mediaId:"two",volume:{value:0,maximum:100,muted:true}};
        mouseClick(mute);
        compare(provider[2], {token:"local",mediaId:"two",value:70,muted:false});
        compare(native.length, 0);
        viewer.presentation = {};
        mouseClick(mute);
        compare(native, [true]);
    }

    function test_audioActionsAndStateHaveTheirOwnIdentityWithoutPresentationMedia() {
        const muted = [], volume = [], native = [];
        const viewer = load("PictureInPicture", {
            videoContent: content, label: "Audio API", muteText: "Mute", stopText: "Leave", audioMuted: false,
            returnCallback: () => {}, muteCallback: value => native.push(value), stopCallback: () => {}, closeCallback: () => {},
            presentation: {},
            audioState: {token:"audio-one",volume:70,maximum:100,muted:false,ready:true},
            audioMuteCallback: (token, value) => muted.push({token,value}),
            volumeCallback: (token, mediaId, value) => volume.push({token,mediaId,value})
        });
        waitForPolish(viewer);
        const mute = child(viewer.contentItem,"pictureInPictureMute");
        mouseClick(mute);
        compare(muted,[{token:"audio-one",value:true}]);
        compare(volume.length,0);
        compare(native.length,0);
        viewer.audioState = {token:"audio-one",volume:0,maximum:100,muted:true,ready:true};
        mouseClick(mute);
        compare(muted[1],{token:"audio-one",value:false});
        mousePress(mute);
        viewer.audioState = {token:"audio-two",volume:50,maximum:100,muted:false,ready:true};
        mouseRelease(mute);
        compare(muted.length,2);
        mouseMove(mute,mute.width/2,mute.height/2);
        const slider = child(viewer.contentItem,"pictureInPictureVolume");
        tryCompare(child(viewer.contentItem,"pictureInPictureVolumePopup"),"visible",true);
        mouseClick(slider,slider.width/2,slider.height/3);
        verify(volume.length>0);
        compare(volume[volume.length-1].token,"audio-two");
        compare(volume[volume.length-1].mediaId,"");
    }
}
