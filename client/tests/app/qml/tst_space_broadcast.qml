import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: testCase
    name: "SpaceBroadcast"
    property var panel: null
    property var savedCamera: null
    function cleanup() { if (panel) panel.destroy(); panel=null; if (savedCamera!==null) { session.spaceScene.canvas.cameraOrientation=savedCamera; savedCamera=null; } }
    function monitorWithId(object,id) {
        if (object.objectName === "spaceMonitor" && object.geometry.id === id) return object
        for (const item of object.children ?? []) {
            const found=monitorWithId(item,id)
            if (found) return found
        }
        return null
    }
    function monitorCenter(monitor,target) {
        const center=monitor.quad.reduce((sum,point)=>Qt.point(sum.x+point.x/4,sum.y+point.y/4),Qt.point(0,0))
        return monitor.mapToItem(target,center.x,center.y)
    }
    function expectMonitorColor(view,id,channel) {
        waitForRendering(panel)
        tryVerify(()=>{
            const monitor=monitorWithId(view,id)
            if (!monitor?.presenting) return false
            const point=monitorCenter(monitor,panel)
            const x=Math.round(point.x),y=Math.round(point.y)
            return x>=0 && x<panel.width && y>=0 && y<panel.height
        },5000,"Monitor "+id+" must be presenting inside the broadcast panel")
        if (testCase.GraphicsInfo.api!==GraphicsInfo.Software) {
            tryVerify(()=>{
                const monitor=monitorWithId(view,id)
                if (!monitor?.presenting) return false
                const point=monitorCenter(monitor,panel)
                const x=Math.round(point.x),y=Math.round(point.y)
                if (x<0 || x>=panel.width || y<0 || y>=panel.height) return false
                const image=grabImage(panel)
                const values=[image.red(x,y),image.green(x,y),image.blue(x,y)]
                return values[channel]>150 && values[channel]-values[(channel+1)%3]>80
                    && values[channel]-values[(channel+2)%3]>80
            },5000,"Monitor "+id+" must display only its room's video")
        }
    }
    function fixture() {
        directory.selectServer(1)
        session.configureSpace(false)
        session.spaceMembers([{userId:42,isYou:true,name:"Alice",streaming:true}, {userId:7,name:"Bob",streaming:true}])
        session.spacePresence([{userId:7,name:"Bob",avatarUrl:"",cellX:3,cellY:7,floor:0,streaming:true}],2,7)
        const started=session.startCall(1,1201)
        started.spaceChannelId=12
        started.state=App.Call.Connected
        started.setRow({key:"u:42",label:"Alice",isYou:true,streaming:true})
        started.setRow({key:"u:7",label:"Bob",streaming:true})
        session.content=App.Session.Content.SpaceChannel
        panel=load("ContentPanel",{session:session,call:started,width:1100,height:700},Window.contentItem)
        return started
    }
    function test_opensExistingViewerAndClosesRemoteWatch() {
        const started=fixture()
        panel.openSpaceBroadcast(7)
        verify(panel.spaceBroadcastOpen)
        compare(started.focusKey,"u:7")
        verify(child(panel,"activeCallViewLoader").visible)
        verify(!child(panel,"serverSpaceLoader").visible)
        compare(session.content,App.Session.Content.SpaceChannel)
        waitForRendering(panel)
        mouseClick(child(panel,"closeSpaceBroadcast"))
        verify(!panel.spaceBroadcastOpen)
        compare(started.focusKey,"")
        compare(started.leaveStreamCalls,1)
        verify(child(panel,"serverSpaceLoader").visible)
    }
    function test_closeStopsStreamsSelectedInViewerStripAndAlongside() {
        const started=fixture()
        started.setRow({key:"u:8",label:"Carol",streaming:true})
        panel.openSpaceBroadcast(7)
        started.watchAlongside("u:8")
        panel.closeSpaceBroadcast()
        verify(!panel.spaceBroadcastOpen)
        compare(started.leaveStreamCalls,2)
    }
    function test_pictureInPictureSurvivesSpaceNavigationAndReturnsToItsBroadcast() {
        const started = fixture();
        panel.openSpaceBroadcast(7);
        tryVerify(() => started.row("u:7").watching);
        panel.openPictureInPicture("u:7");
        tryCompare(started, "pictureInPictureKey", "u:7");
        const viewer = child(panel, "broadcastPictureInPicture");
        compare(panel.spaceBroadcastOpen, false);
        verify(child(panel, "serverSpaceLoader").visible);
        compare(started.row("u:7").watching, true);
        compare(viewer.visible, true);
        session.content = App.Session.Content.TextChannel;
        compare(started.pictureInPictureKey, "u:7");
        compare(viewer.visible, true);
        const returned = session.showCallChannelCalls;
        const back = child(viewer.contentItem, "pictureInPictureReturn");
        tryVerify(() => back.x > 0);
        mouseClick(back);
        tryCompare(started, "pictureInPictureKey", "");
        compare(session.showCallChannelCalls, returned + 1);
        compare(session.content, App.Session.Content.SpaceChannel);
        compare(panel.spaceBroadcastOpen, true);
        compare(started.focusKey, "u:7");
        compare(started.row("u:7").watching, true);
    }
    function test_selfPreviewClosePreservesPublication() {
        const started=fixture()
        panel.openSpaceBroadcast(42)
        verify(panel.spaceBroadcastOpen)
        verify(panel.handleBack())
        verify(!panel.spaceBroadcastOpen)
        compare(started.leaveStreamCalls,1)
    }
    function test_callEndAndContentDepartureCloseViewer() {
        const started=fixture()
        panel.openSpaceBroadcast(7)
        started.state=App.Call.Ended
        tryCompare(panel,"spaceBroadcastOpen",false)
        compare(started.leaveStreamCalls,1)
        started.state=App.Call.Connected
        panel.openSpaceBroadcast(7)
        session.content=App.Session.Content.TextChannel
        tryCompare(panel,"spaceBroadcastOpen",false)
        compare(started.leaveStreamCalls,2)
    }
    function test_unknownMemberCannotStartViewer() {
        const started=fixture()
        panel.openSpaceBroadcast(999)
        verify(!panel.spaceBroadcastOpen)
        compare(started.focusKey,"")
    }
    function test_monitorViewerUsesReadyCallBeforeSpacePresenceCatchesUp() {
        const started=fixture()
        session.spaceMembers([])
        session.monitorViewerRequested(7,"","")
        verify(panel.spaceBroadcastOpen)
        compare(started.focusKey,"u:7")
        panel.closeSpaceBroadcast()
        session.content=App.Session.Content.TextChannel
        session.monitorViewerRequested(7,"","")
        verify(!panel.spaceBroadcastOpen,"A late monitor click cannot reopen a viewer after leaving the Space")
    }
    function test_joinedBroadcastFramesReachTheMonitorThroughTheSpaceEditor() {
        const started=fixture()
        session.spaceMonitorFixture()
        started.spaceRoomId=session.monitorVideos["1"].roomId
        const source=Object.assign({},session.monitorVideos["1"],{
            available:true,joined:true,key:"u:7",sinkId:"u:7"
        })
        session.monitorVideos={"1":source}
        session.spaceScene.monitorPlaybackEnabled=true
        const editor=child(panel,"serverSpaceLoader").item
        compare(editor.videoSinks,videoSinks)
        const view=child(editor,"spaceView")
        compare(view.videoSinks,videoSinks)
        const monitor=monitorWithId(view,1)
        verify(monitor!==null)
        compare(monitor.geometry.id,1)
        compare(monitor.videoSinks,videoSinks)
        tryCompare(monitor,"presenting",true)
        tryVerify(()=>started.videoSurfaceCount()===1)
        const surface=child(monitor,"monitorLiveSurface")
        tryCompare(surface,"boundSinkId","u:7")
        compare(videoSinks.sinkCount("u:7"),1)
        compare(session.monitorPreviewCount(),1,"The detached preview remains active until a live frame arrives")
        compare(started.joinStreamCalls,0,"A wall monitor acquires a silent video surface")
        waitForRendering(panel)
        const center=monitor.quad.reduce((sum,point)=>Qt.point(sum.x+point.x/4,sum.y+point.y/4),Qt.point(0,0))
        const point=monitor.mapToItem(panel,center.x,center.y)
        const x=Math.round(point.x),y=Math.round(point.y)
        verify(point.x>0 && point.x<panel.width && point.y>0 && point.y<panel.height)
        verify(videoSinks.pushBgraFrame("u:7",320,180,"#f02030"))
        tryCompare(surface,"hasFrame",true)
        if (testCase.GraphicsInfo.api!==GraphicsInfo.Software)
            tryVerify(()=>{const image=grabImage(panel);return image.red(x,y)>180 && image.blue(x,y)<100})
        compare(session.monitorPreviewCount(),0)
        verify(videoSinks.pushBgraFrame("u:7",320,180,"#2030e0"))
        if (testCase.GraphicsInfo.api!==GraphicsInfo.Software)
            tryVerify(()=>{const image=grabImage(panel);return image.blue(x,y)>180 && image.red(x,y)<100})
        session.spaceScene.monitorPlaybackEnabled=false
        tryVerify(()=>started.videoSurfaceCount()===0)
        compare(videoSinks.sinkCount("u:7"),0)
    }
    function test_threeRoomsAcrossThreeFloorsKeepIndependentVideoAndHandoffs() {
        directory.selectServer(1)
        session.configureSpace(false)
        savedCamera=session.spaceScene.canvas.cameraOrientation
        session.spaceScene.canvas.cameraOrientation=0
        session.spaceMultiRoomMonitorFixture()
        session.spacePresence([],2,7)
        session.spaceScene.canvas.viewedFloor=0
        session.spaceScene.monitorPlaybackEnabled=true
        const started=session.startCall(1,1201)
        started.spaceChannelId=12
        started.spaceRoomId=session.monitorVideos["2"].roomId
        started.state=App.Call.Connecting
        started.setRow({key:"u:7",label:"Room A broadcaster",streaming:true})
        session.content=App.Session.Content.SpaceChannel
        panel=load("ContentPanel",{session:session,call:started,width:1100,height:700},Window.contentItem)
        const editor=child(panel,"serverSpaceLoader").item
        const view=child(editor,"spaceView")
        compare(editor.videoSinks,videoSinks)
        compare(view.videoSinks,videoSinks)
        const connections=JSON.stringify(session.spaceScene.editor.monitorConnections)
        compare(session.spaceScene.editor.monitorConnections.length,4)
        const roomAId=session.spaceScene.editor.rooms.find(room=>room.name==="Room A").id
        const roomBId=session.monitorVideos["1"].roomId
        verify(roomAId>0 && roomBId>0 && roomAId!==roomBId)
        compare(session.monitorVideos["1"].floor,1,"A floor-zero monitor is bound to the room upstairs")
        compare(session.monitorVideos["2"].roomId,roomAId)
        compare(session.monitorVideos["2"].floor,0,"A floor-one monitor is bound to the room downstairs")
        compare(session.monitorVideos["4"].activityId,"activity-gamma")
        started.spaceRoomId=roomAId

        tryCompare(view,"floorPosition",0)
        tryVerify(()=>monitorWithId(view,1)?.presenting===true)
        compare(monitorWithId(view,4).presenting,false,"A floor two levels away does not consume video")
        compare(videoSinks.sinkCount("preview:activity:activity-gamma"),0)
        verify(videoSinks.pushBgraFrame("preview:PA_beta",320,180,"#2030e0"))
        expectMonitorColor(view,1,2)

        session.spaceScene.canvas.viewedFloor=1
        tryCompare(view,"floorPosition",1)
        tryVerify(()=>monitorWithId(view,2)?.presenting===true && monitorWithId(view,3)?.presenting===true)
        verify(videoSinks.pushBgraFrame("preview:PA_alpha",320,180,"#f02030"))
        verify(videoSinks.pushBgraFrame("preview:PA_beta",320,180,"#2030e0"))
        expectMonitorColor(view,2,0)
        expectMonitorColor(view,3,2)
        compare(started.videoSurfaceCount(),0,"Detached rooms have no native subscription")

        view.panX=10000
        tryVerify(()=>session.monitorPreviewCount()===0)
        compare(videoSinks.sinkCount("preview:PA_alpha"),0)
        compare(videoSinks.sinkCount("preview:PA_beta"),0)
        compare(videoSinks.sinkCount("preview:activity:activity-gamma"),0)
        view.zoom=0.5
        view.panX=0
        tryVerify(()=>monitorWithId(view,2)?.presenting===true && monitorWithId(view,3)?.presenting===true)
        verify(videoSinks.pushBgraFrame("preview:PA_alpha",320,180,"#f02030"))
        verify(videoSinks.pushBgraFrame("preview:PA_beta",320,180,"#2030e0"))
        expectMonitorColor(view,2,0)
        expectMonitorColor(view,3,2)
        view.panX=-10000
        tryVerify(()=>session.monitorPreviewCount()===0)
        view.zoom=1
        view.panX=0

        session.spaceScene.canvas.viewedFloor=2
        tryCompare(view,"floorPosition",2)
        tryVerify(()=>monitorWithId(view,4)?.presenting===true)
        compare(monitorWithId(view,1).presenting,false)
        compare(child(monitorWithId(view,1),"monitorPreviewSurface").boundSinkId,"")
        verify(videoSinks.pushBgraFrame("preview:activity:activity-gamma",320,180,"#20e040"))
        expectMonitorColor(view,4,1)
        compare(session.monitorActivityCount(),0,"A remote activity uses its detached preview without joining")

        session.spaceScene.canvas.viewedFloor=1
        tryCompare(view,"floorPosition",1)
        tryVerify(()=>monitorWithId(view,2)?.presenting===true && monitorWithId(view,3)?.presenting===true)
        verify(videoSinks.pushBgraFrame("preview:PA_alpha",320,180,"#f02030"))
        verify(videoSinks.pushBgraFrame("preview:PA_beta",320,180,"#2030e0"))
        expectMonitorColor(view,2,0)
        expectMonitorColor(view,3,2)
        started.state=App.Call.Connected
        const sources=Object.assign({},session.monitorVideos)
        sources["2"]=Object.assign({},sources["2"],{joined:true,key:"u:7",sinkId:"u:7"})
        session.monitorVideos=sources
        tryVerify(()=>started.videoSurfaceCount()===1,1000,"The joined room immediately acquires its native video lease")
        const roomA=monitorWithId(view,2),roomB=monitorWithId(view,3)
        compare(roomA.previewing,true,"Joining does not interrupt the old preview while native video is pending")
        compare(roomB.joined,false)
        compare(roomB.previewing,true)
        tryCompare(child(roomA,"monitorLiveSurface"),"boundSinkId","u:7")
        compare(child(roomA,"monitorLiveSurface").hasFrame,false)
        verify(videoSinks.pushBgraFrame("preview:PA_alpha",320,180,"#20e040"))
        verify(videoSinks.pushBgraFrame("preview:PA_beta",320,180,"#f02030"))
        expectMonitorColor(view,2,1)
        expectMonitorColor(view,3,0)
        verify(videoSinks.pushBgraFrame("u:7",320,180,"#f02030"))
        tryCompare(roomA,"liveReady",true)
        compare(videoSinks.sinkCount("preview:PA_alpha"),0)
        verify(videoSinks.sinkCount("preview:PA_beta")>0)
        verify(videoSinks.pushBgraFrame("preview:PA_beta",320,180,"#2030e0"))
        expectMonitorColor(view,2,0)
        expectMonitorColor(view,3,2)
        compare(started.joinStreamCalls,0)

        view.panY=10000
        tryVerify(()=>session.monitorPreviewCount()===0 && started.videoSurfaceCount()===0)
        compare(videoSinks.sinkCount("u:7"),0)
        view.panY=0
        tryVerify(()=>started.videoSurfaceCount()===1)
        const map=child(view,"spaceMapLayer")
        const point=monitorCenter(monitorWithId(view,2),map)
        const opened=session.monitorOpenCalls
        mouseClick(map,point.x,point.y)
        compare(session.monitorOpenCalls,opened+1)
        compare(session.lastMonitorId,2,"The upstairs screen sends its own ID, preserving the downstairs room target")
        compare(started.focusKey,"u:7")
        compare(panel.spaceBroadcastOpen,true)
        compare(JSON.stringify(session.spaceScene.editor.monitorConnections),connections,"Viewing, zooming and joining never rewrites room bindings")
    }
}
