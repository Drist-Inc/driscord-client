import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id: spaceTests
    property var views: []
    property var groundSamples: ({})
    property var savedWindowSize: null
    property var savedCamera: null
    function cleanup() { session.spaceScene.stopMovement(); session.spaceScene.movementMode=1; for (const view of views) view.destroy(); views = []; if (savedCamera!==null) { session.spaceScene.canvas.cameraOrientation=savedCamera; savedCamera=null; } if (savedWindowSize) { Window.window.width=savedWindowSize.width; Window.window.height=savedWindowSize.height; savedWindowSize=null; } }
    name: "Spaces"
    function matchingChildren(object,name) {
        let result=[]
        if (object.objectName === name) result.push(object)
        for (const item of object.children ?? []) result=result.concat(matchingChildren(item,name))
        return result
    }
    function monitorGeometry(front) {
        return {id: 1, front: front, selected: false,
                quad: [Qt.point(0, 0), Qt.point(160, 0), Qt.point(160, 90), Qt.point(0, 90)]}
    }
    function test_defaultRoomHasNormalSettingsAndFixedCoverageOnEveryFloor() {
        session.configureSpace(true)
        session.spaceFloorsFixture(true)
        const scene=session.spaceScene
        const global=scene.editor.rooms.find(room=>room.global)
        verify(global && global.id>0)
        const id=global.id
        scene.editor.startRoomEditing()
        scene.editor.selectRoom(id)
        const editor=load("SpaceEditor",{scene:scene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(editor)
        verify(scene.editor.selectedRoomGlobal)
        verify(!child(editor,"spaceChangeRoomOutline").visible)
        verify(!child(editor,"spaceDeleteRoom").visible)
        verify(child(editor,"spaceGlobalRoomCoverage").visible)
        verify(child(editor,"spaceRoomHasVoice").enabled)
        waitForRendering(editor)
        verify(scene.editor.updateRoom("Shared lounge",false,0))
        compare(scene.editor.rooms.find(room=>room.id===id).name,"Shared lounge")
        scene.editor.removeRoom()
        verify(scene.editor.rooms.some(room=>room.id===id),"The fixed default room cannot be deleted")
        scene.editor.redrawRoom()
        verify(scene.editor.tool!==App.SpaceEditSession.DrawRoom,"The fixed coverage cannot be redrawn")
        scene.canvas.viewedFloor=1
        tryCompare(child(editor,"spaceView"),"floorPosition",1)
        verify(scene.editor.rooms.some(room=>room.id===id && room.global))
        scene.editor.selectRoom(id)
        compare(scene.editor.selectedRoomGlobal,true)
        compare(scene.editor.roomName,"Shared lounge")
        compare(scene.editor.roomVoice,false)
        const tiles=matchingChildren(editor,"spaceGroundTile").filter(item=>item.modelData.floor===1 && item.modelData.active)
        verify(tiles.length>0)
        verify(tiles.every(item=>item.modelData.roomTintId!==id),"The default room has no territorial fill")
        verify(tiles.every(item=>item.modelData.roomEdges.every(edge=>edge.roomId!==id)),"Global coverage creates no boundary edge")
        verify(!child(editor,"spaceCustomRoomColor").visible,"The default room has no map appearance controls")
        waitForRendering(editor)
        scene.canvas.viewedFloor=-1
        verify(scene.editor.rooms.some(room=>room.id===id && room.global))
        verify(!scene.canvas.roomOutlines.some(room=>room.id===id),"Global coverage does not create a floor-local polygon")
    }
    function test_disabledMonitorStaysWhiteAndStillOpensViewer() {
        session.spaceScene.monitorPlaybackEnabled=false
        session.configureSpace(false)
        session.spaceMonitorFixture()
        const view = load("SpaceMonitor", {geometry: monitorGeometry(true), session: session,
            videoSinks: videoSinks, width: 160, height: 100,
            playbackEnabled: Qt.binding(() => session.spaceScene.monitorPlaybackEnabled)}, spaceTests.Window.contentItem)
        views.push(view)
        compare(view.playbackEnabled, false)
        compare(view.presenting, false)
        compare(session.monitorPreviewCount(), 0)
        compare(videoSinks.sinkCount("preview:PA_bob"), 0)
        waitForRendering(view)
        const white = grabImage(view)
        verify(white.red(80, 45) > 245 && white.green(80, 45) > 245 && white.blue(80, 45) > 245)
        const before = session.monitorOpenCalls
        mouseClick(view, 80, 45)
        compare(session.monitorOpenCalls, before + 1)
        compare(session.lastMonitorId, 1)
        compare(session.monitorPreviewCount(), 0, "Opening the viewer does not enable monitor playback")
    }
    function test_spacesSettingsToggleMonitorPlayback() {
        session.spaceScene.monitorPlaybackEnabled=true
        const dialog = load("SettingsDialog", {profile: profile, currentPage: 6}, spaceTests.Window.contentItem)
        views.push(dialog)
        dialog.open()
        tryCompare(dialog, "opened", true)
        const toggle = child(dialog.contentItem, "spaceMonitorPlayback")
        compare(toggle.checked, true)
        mouseClick(toggle)
        compare(session.spaceScene.monitorPlaybackEnabled, false)
        mouseClick(toggle)
        compare(session.spaceScene.monitorPlaybackEnabled, true)
        dialog.close()
    }
    function test_monitorToggleRequestsVideoAndBackFaceReleasesIt() {
        session.configureSpace(false)
        session.spaceMonitorFixture()
        const view = load("SpaceMonitor", {geometry: monitorGeometry(true), session: session,
            videoSinks: videoSinks, width: 160, height: 100,
            playbackEnabled: Qt.binding(() => session.spaceScene.monitorPlaybackEnabled)}, spaceTests.Window.contentItem)
        views.push(view)
        session.spaceScene.monitorPlaybackEnabled = true
        tryCompare(view, "presenting", true)
        tryVerify(() => session.monitorPreviewCount() === 1)
        compare(videoSinks.sinkCount("preview:PA_bob"), 1)
        verify(videoSinks.pushFrame("preview:PA_bob", 320, 180))
        tryCompare(child(view, "monitorPreviewSurface"), "hasFrame", true)
        view.geometry = monitorGeometry(false)
        tryCompare(view, "presenting", false)
        compare(session.monitorPreviewCount(), 0)
        compare(videoSinks.sinkCount("preview:PA_bob"), 0)
        waitForRendering(view)
        const back = grabImage(view)
        const casing=Qt.color(Theme.monitorBack)
        verify(Math.abs(back.red(20,20)-casing.r*255)<3 && Math.abs(back.green(20,20)-casing.g*255)<3)
        verify(Math.abs(back.red(80,45)-back.red(20,20))>15,"The rear mount must be distinguishable from the casing")
        const before = session.monitorOpenCalls
        mouseClick(view, 80, 45)
        compare(session.monitorOpenCalls, before, "The back face has no viewer action")
        view.geometry = monitorGeometry(true)
        tryVerify(() => session.monitorPreviewCount() === 1)
        session.spaceScene.monitorPlaybackEnabled = false
        tryVerify(() => session.monitorPreviewCount() === 0)
        compare(videoSinks.sinkCount("preview:PA_bob"), 0)
        mouseClick(view, 80, 45)
        compare(session.monitorOpenCalls, before + 1)
    }
    function test_monitorSourceChangeWaitsForANewFrame() {
        session.configureSpace(false)
        session.spaceMonitorFixture()
        session.spaceScene.monitorPlaybackEnabled=true
        const view=load("SpaceMonitor",{geometry:monitorGeometry(true),session:session,
            videoSinks:videoSinks,width:160,height:100,playbackEnabled:true},spaceTests.Window.contentItem)
        views.push(view)
        const surface=child(view,"monitorPreviewSurface")
        tryCompare(surface,"boundSinkId","preview:PA_bob")
        verify(videoSinks.pushFrame("preview:PA_bob",320,180))
        tryCompare(surface,"hasFrame",true)
        const source=Object.assign({},session.monitorVideos["1"],{key:"PA_other",sinkId:"preview:PA_other",previewSinkId:"preview:PA_other"})
        session.monitorVideos={"1":source}
        tryCompare(surface,"boundSinkId","preview:PA_other")
        compare(surface.hasFrame,false,"A reassigned monitor waits for its new source's first frame")
        compare(videoSinks.sinkCount("preview:PA_bob"),0)
        verify(videoSinks.pushFrame("preview:PA_other",320,180))
        tryCompare(surface,"hasFrame",true)
    }
    function test_monitorKeepsMovingPreviewUntilTheLiveSourceHasAFrame() {
        const checkVideoPixels=spaceTests.GraphicsInfo.api!==GraphicsInfo.Software
        directory.selectServer(1)
        session.configureSpace(false)
        session.spaceMonitorFixture()
        const previewSource=Object.assign({},session.monitorVideos["1"],{
            available:true,previewSinkId:"preview:PA_bob"
        })
        session.monitorVideos={"1":previewSource}
        const view=load("SpaceMonitor",{geometry:monitorGeometry(true),session:session,
            videoSinks:videoSinks,width:160,height:100,playbackEnabled:true},spaceTests.Window.contentItem)
        views.push(view)
        const preview=child(view,"monitorPreviewSurface")
        const live=child(view,"monitorLiveSurface")
        const hasColor=(r,g,b)=>{
            const image=grabImage(view)
            return Math.abs(image.red(80,45)-r)<8 && Math.abs(image.green(80,45)-g)<8 && Math.abs(image.blue(80,45)-b)<8
        }
        tryCompare(preview,"boundSinkId","preview:PA_bob")
        verify(videoSinks.pushBgraFrame("preview:PA_bob",320,180,"#f02030"))
        waitForRendering(view)
        if (checkVideoPixels)
            tryVerify(()=>hasColor(240,32,48))
        view.previewProducer=1
        const started=session.startCall(1,1201)
        started.spaceChannelId=12
        started.spaceRoomId=previewSource.roomId
        started.state=App.Call.Connected
        started.setRow({key:"u:7",label:"Bob",streaming:true})
        session.monitorVideos={"1":Object.assign({},previewSource,{joined:true,key:"u:7",sinkId:"u:7"})}
        tryCompare(live,"boundSinkId","u:7")
        compare(live.hasFrame,false)
        compare(view.previewProducer,1,"Joining preserves the chosen preview producer")
        compare(view.liveReady,false)
        compare(session.monitorPreviewCount(),1)
        compare(videoSinks.sinkCount("preview:PA_bob"),1)
        if (checkVideoPixels)
            tryVerify(()=>hasColor(240,32,48),1000,"Joining retains the current preview frame")
        verify(videoSinks.pushBgraFrame("preview:PA_bob",320,180,"#20d040"))
        if (checkVideoPixels)
            tryVerify(()=>hasColor(32,208,64),1000,"Preview frames keep moving while native video is delayed")
        verify(videoSinks.pushBgraFrame("u:7",320,180,"#2030e0"))
        tryCompare(view,"liveReady",true)
        if (checkVideoPixels)
            tryVerify(()=>hasColor(32,48,224))
        compare(session.monitorPreviewCount(),0)
        compare(videoSinks.sinkCount("preview:PA_bob"),0)
        started.setRow({key:"u:8",label:"Carol",streaming:true})
        session.monitorVideos={"1":Object.assign({},previewSource,{
            joined:true,userId:8,key:"u:8",sinkId:"u:8",previewSinkId:"preview:PA_carol"
        })}
        tryCompare(live,"boundSinkId","u:8")
        compare(view.liveReady,false,"A different source must wait for its own live frame")
        compare(live.hasFrame,false)
        compare(videoSinks.sinkCount("u:7"),0)
        tryCompare(preview,"boundSinkId","preview:PA_carol")
        compare(view.previewProducer,0,"Changing the preview source resets producer selection")
        verify(videoSinks.pushBgraFrame("preview:PA_carol",320,180,"#d0a020"))
        if (checkVideoPixels)
            tryVerify(()=>hasColor(208,160,32))
        compare(session.monitorPreviewCount(),1)
        verify(videoSinks.pushBgraFrame("u:7",320,180,"#f02030"))
        waitForRendering(view)
        if (checkVideoPixels)
            verify(hasColor(208,160,32),"Late frames from the previous live source cannot replace the new preview")
        verify(videoSinks.pushBgraFrame("u:8",320,180,"#8040d0"))
        tryCompare(view,"liveReady",true)
        if (checkVideoPixels)
            tryVerify(()=>hasColor(128,64,208))
        compare(session.monitorPreviewCount(),0)
        compare(videoSinks.sinkCount("preview:PA_carol"),0)
        const replacement=session.startCall(1,1201)
        replacement.spaceChannelId=12
        replacement.spaceRoomId=previewSource.roomId
        replacement.state=App.Call.Connected
        replacement.setRow({key:"u:8",label:"Carol",streaming:true})
        compare(view.liveReady,false,"A replacement call cannot reuse the prior call's last live frame")
        compare(live.hasFrame,false)
        tryCompare(preview,"boundSinkId","preview:PA_carol")
        verify(videoSinks.pushBgraFrame("preview:PA_carol",320,180,"#20d040"))
        if (checkVideoPixels)
            tryVerify(()=>hasColor(32,208,64))
        compare(session.monitorPreviewCount(),1)
        verify(videoSinks.pushBgraFrame("u:8",320,180,"#2030e0"))
        tryCompare(view,"liveReady",true)
        if (checkVideoPixels)
            tryVerify(()=>hasColor(32,48,224))
        compare(session.monitorPreviewCount(),0)
    }
    function test_monitorsReleaseTheirLeaseWhenPannedOutsideTheViewport() {
        session.configureSpace(false)
        session.spaceMonitorFixture()
        savedCamera=session.spaceScene.canvas.cameraOrientation
        session.spaceScene.canvas.cameraOrientation=0
        session.spaceScene.monitorPlaybackEnabled=true
        const view=load("SpaceView",{scene:session.spaceScene,session:session,videoSinks:videoSinks,
            width:900,height:650},spaceTests.Window.contentItem)
        views.push(view)
        const monitor=matchingChildren(view,"spaceMonitor").find(item=>item.geometry.id===1)
        verify(monitor!==undefined)
        tryCompare(monitor,"inViewport",true)
        tryVerify(()=>session.monitorPreviewCount()===1)
        for (const x of [10000,-10000]) {
            view.panX=x
            tryCompare(monitor,"inViewport",false)
            compare(session.monitorPreviewCount(),0)
            compare(videoSinks.sinkCount("preview:PA_bob"),0)
        }
        view.panX=0
        tryCompare(monitor,"inViewport",true)
        tryVerify(()=>session.monitorPreviewCount()===1)
    }
    function test_roomConnectionsListMonitorsFromAllFloorsAndReassign() {
        session.configureSpace(true)
        session.spaceMonitorFixture()
        session.spaceScene.editor.startRoomEditing()
        session.spaceScene.editor.selectRoom(session.spaceScene.editor.rooms.find(room=>room.name==="Monitor source").id)
        const view = load("SpaceRoomPanel", {scene: session.spaceScene, width: 300, height: 650}, spaceTests.Window.contentItem)
        views.push(view)
        compare(session.spaceScene.editor.roomVideoConnections.length, 1)
        child(view, "spaceConnectionSource").currentIndex = 1
        child(view, "spaceAddConnection").clicked()
        compare(session.spaceScene.editor.roomVideoConnections.length, 2)
        compare(session.spaceScene.editor.roomVideoConnections[1].source, "activity")
        tryVerify(() => matchingChildren(view, "spaceVideoConnection").length === 2)
        let rows = matchingChildren(view, "spaceVideoConnection")
        compare(rows.length, 2)
        compare(matchingChildren(rows[0], "spaceConnectionMonitor").length, 1)
        compare(matchingChildren(rows[1], "spaceConnectionMonitor").length, 0)
        verify(child(rows[1], "spaceConnectionEmpty").visible)
        let picker=child(rows[1],"spaceAddConnectionMonitor")
        verify(picker.model.some(option=>option.id===2 && option.name.indexOf("floor 1")>=0))
        verify(picker.model.some(option=>option.id===1 && option.name.indexOf("connection #1")>=0))
        verify(!child(rows[1],"spaceConfirmAddConnectionMonitor").enabled)
        const firstIndex=picker.model.findIndex(option=>option.id===1)
        mouseClick(picker)
        tryCompare(picker.popup,"opened",true)
        tryVerify(()=>picker.popup.contentItem.itemAtIndex(firstIndex)!==null)
        mouseClick(picker.popup.contentItem.itemAtIndex(firstIndex))
        tryCompare(picker,"currentValue",1)
        compare(session.spaceScene.editor.roomVideoConnections[0].monitors[0],1,"Selection alone cannot move a monitor")
        mouseClick(child(rows[1],"spaceConfirmAddConnectionMonitor"))
        compare(session.spaceScene.editor.roomVideoConnections[0].monitors.length, 0)
        compare(session.spaceScene.editor.roomVideoConnections[1].monitors[0], 1)
        compare(session.spaceScene.editor.monitorConnections[0].connectionId, session.spaceScene.editor.roomVideoConnections[1].id)
        rows=matchingChildren(view,"spaceVideoConnection")
        compare(matchingChildren(rows[0],"spaceConnectionMonitor").length,0)
        compare(matchingChildren(rows[1],"spaceConnectionMonitor").length,1)
        picker=child(rows[1],"spaceAddConnectionMonitor")
        verify(!picker.model.some(option=>option.id===1),"Already connected monitors are absent from the add menu")
        picker.currentIndex=picker.model.findIndex(option=>option.id===2)
        child(rows[1],"spaceConfirmAddConnectionMonitor").clicked()
        rows=matchingChildren(view,"spaceVideoConnection")
        compare(matchingChildren(rows[1],"spaceConnectionMonitor").length,2)
        picker=child(rows[1],"spaceAddConnectionMonitor")
        verify(!picker.enabled)
        compare(picker.currentText,"All monitors added")
        const first=matchingChildren(rows[1],"spaceConnectionMonitor").find(row=>row.modelData.id===1)
        child(first,"spaceRemoveConnectionMonitor").clicked()
        rows=matchingChildren(view,"spaceVideoConnection")
        compare(matchingChildren(rows[1],"spaceConnectionMonitor").length,1)
        picker=child(rows[1],"spaceAddConnectionMonitor")
        verify(picker.enabled)
        verify(picker.model.some(option=>option.id===1))
        compare(session.spaceScene.editor.roomVideoConnections[1].monitors[0],2)
        const global=session.spaceScene.editor.rooms.find(room=>room.global)
        session.spaceScene.editor.selectRoom(global.id)
        session.spaceScene.editor.addVideoConnection("any",0)
        rows=matchingChildren(view,"spaceVideoConnection")
        compare(rows.length,1)
        picker=child(rows[0],"spaceAddConnectionMonitor")
        const elsewhere=picker.model.findIndex(option=>option.id===2)
        verify(elsewhere>0)
        verify(picker.model[elsewhere].name.indexOf("Monitor source")>=0)
        picker.currentIndex=elsewhere
        child(rows[0],"spaceConfirmAddConnectionMonitor").clicked()
        compare(session.spaceScene.editor.monitorConnections.find(link=>link.objectId===2).roomId,global.id)
    }
    function test_connectionPickerWithoutMonitorsHasNoAddAction() {
        session.configureSpace(true)
        session.spaceScene.editor.startRoomEditing()
        session.spaceScene.editor.selectRoom(session.spaceScene.editor.rooms.find(room=>room.global).id)
        session.spaceScene.editor.addVideoConnection("any",0)
        const panel=load("SpaceRoomPanel",{scene:session.spaceScene,width:300,height:650},spaceTests.Window.contentItem)
        views.push(panel)
        const row=matchingChildren(panel,"spaceVideoConnection")[0]
        compare(matchingChildren(row,"spaceConnectionMonitor").length,0)
        const picker=child(row,"spaceAddConnectionMonitor")
        verify(!picker.enabled)
        compare(picker.currentText,"No monitors available")
        verify(!child(row,"spaceConfirmAddConnectionMonitor").enabled)
    }

    function test_editorMonitorLabelsShowIdentityAssignmentAndUnassignedState() {
        session.configureSpace(true)
        session.spaceMonitorFixture()
        session.spaceScene.editor.startRoomEditing()
        const view=load("SpaceEditor",{scene:session.spaceScene,session:session,videoSinks:videoSinks,
            width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const monitor=matchingChildren(view,"spaceMonitor").find(item=>item.geometry.id===1)
        verify(monitor!==undefined)
        const label=child(monitor,"spaceMonitorLabel")
        const toggle=child(view,"spaceRoomMonitorLabelsToggle")
        tryCompare(toggle,"visible",true)
        verify(!child(view,"spaceMonitorLabelsToggle").visible)
        verify(!label.visible)
        mouseClick(toggle)
        tryCompare(label,"visible",true)
        const map=child(view,"spaceView")
        const position=label.mapToItem(map,0,0)
        verify(position.x>=0 && position.y>=0,"Labels remain inside the canvas at its upper edge")
        compare(child(label,"spaceMonitorNameLabel").text,"Monitor #1")
        const roomLabel=child(label,"spaceMonitorRoomLabel")
        compare(roomLabel.text,"Room: Monitor source")
        compare(roomLabel.textFormat,Text.PlainText)
        const assignment=child(label,"spaceMonitorConnectionLabel")
        verify(assignment.text.indexOf("Any video")>=0)
        compare(assignment.textFormat,Text.PlainText)
        const room=session.spaceScene.editor.rooms.find(item=>item.name==="Monitor source")
        session.spaceScene.editor.selectRoom(room.id)
        session.spaceScene.editor.addVideoConnection("activity",0)
        const connections=session.spaceScene.editor.roomVideoConnections
        const connection=connections[connections.length-1]
        session.spaceScene.editor.setVideoConnectionMonitor(connection.id,1,true)
        tryVerify(()=>assignment.text.indexOf("Activity")>=0)
        verify(assignment.text.indexOf("connection #"+connection.id)>=0)
        session.spaceScene.editor.removeVideoConnection(connection.id)
        tryCompare(roomLabel,"text","Unassigned")
        compare(assignment.visible,false)
        monitor.labelBounds=Qt.rect(0,-200,80,300)
        monitor.labelAssignment="<b>"+"Long room and user names ".repeat(30)+"</b>"
        tryVerify(()=>label.width<=72)
        verify(label.x>=4 && label.x+label.width<=76)
        verify(label.height<=80,"Long labels stay bounded at narrow or zoomed canvas widths")
        compare(assignment.textFormat,Text.PlainText)
        view.monitorLabelsVisible = false
        tryCompare(label,"visible",false)
    }

    function test_monitorLabelToggleIsSharedBetweenRoomAndObjectEditors() {
        session.configureSpace(true)
        session.spaceMonitorFixture()
        const scene=session.spaceScene
        scene.editor.startRoomEditing()
        const view=load("SpaceEditor",{scene:scene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const roomToggle=child(view,"spaceRoomMonitorLabelsToggle")
        const objectToggle=child(view,"spaceMonitorLabelsToggle")
        tryCompare(roomToggle,"visible",true)
        mouseClick(roomToggle)
        compare(view.monitorLabelsVisible,true)
        scene.editor.editing=false
        scene.editor.editing=true
        tryCompare(objectToggle,"visible",true)
        compare(objectToggle.checked,true)
        mouseClick(objectToggle)
        compare(view.monitorLabelsVisible,false)
        scene.editor.editing=false
        scene.editor.startRoomEditing()
        tryCompare(roomToggle,"visible",true)
        compare(roomToggle.checked,false)
    }

    function test_catalogMonitorsHaveOneLabelPerObject() {
        session.configureSpace(true)
        session.spaceCatalogMonitorFixture()
        const scene=session.spaceScene
        savedCamera=scene.canvas.cameraOrientation
        scene.canvas.cameraOrientation=0
        scene.editor.startRoomEditing()
        const view=load("SpaceEditor",{scene:scene,session:session,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const monitors=matchingChildren(view,"spaceMonitor").filter(item=>item.geometry.id===1)
        compare(monitors.length,2,"Exercise multiple catalog screen surfaces")
        verify(monitors.every(item=>item.geometry.catalog))
        compare(monitors.filter(item=>child(item,"spaceMonitorLabel").visible).length,0)
        mouseClick(child(view,"spaceRoomMonitorLabelsToggle"))
        tryVerify(()=>monitors.filter(item=>child(item,"spaceMonitorLabel").visible).length===1)
        const labelled=monitors.find(item=>item.showLabel)
        const label=child(labelled,"spaceMonitorLabel")
        compare(child(label,"spaceMonitorNameLabel").text,"Monitor #1")
        compare(child(label,"spaceMonitorRoomLabel").text,"Room: Monitor source")
        verify(child(label,"spaceMonitorConnectionLabel").text.indexOf("Any video")>=0)
        const other=scene.editor.rooms.find(room=>room.global)
        scene.editor.selectRoom(other.id)
        tryVerify(()=>label.opacity<1)
        scene.canvas.cameraOrientation=2
        tryVerify(()=>matchingChildren(view,"spaceMonitor").filter(item=>item.geometry.id===1).length===1)
        const rear=matchingChildren(view,"spaceMonitor").find(item=>item.geometry.id===1)
        verify(!rear.front)
        verify(!rear.presenting)
        compare(child(child(rear,"spaceMonitorLabel"),"spaceMonitorNameLabel").text,"Monitor #1")
        mouseClick(child(view,"spaceRoomMonitorLabelsToggle"))
        tryVerify(()=>matchingChildren(view,"spaceMonitor").every(item=>!child(item,"spaceMonitorLabel").visible))
    }

    function test_resourcePackPickerSelectsDefaultOnEditorEntry() {
        session.configureSpace(true)
        session.spaceCatalogMonitorFixture()
        const scene=session.spaceScene
        const view=load("SpaceEditor",{scene:scene,session:session,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)

        const requested=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        requested.target=scene.editor
        requested.signalName="downloadPackRequested"
        compare(scene.editor.selectedPack,"")
        scene.editor.editing=true
        compare(requested.count,1)
        compare(requested.signalArguments[0][0],"preview-version")
        compare(scene.editor.selectedPack,"preview-version")
        const picker=child(view,"spaceDownloadDefaultPack")
        tryCompare(picker,"visible",true)
        compare(picker.model.length,1)
        compare(picker.model[0].id,"preview-version")
        compare(picker.model[0].name,"Preview version")
        compare(picker.model[0].available,true)
        compare(picker.currentIndex,0)
    }

    function test_selectedRoomMonitorsHaveBrighterLabels() {
        session.configureSpace(true)
        session.spaceMonitorFixture()
        const scene=session.spaceScene
        const view=load("SpaceView",{scene:scene,showMonitorLabels:true,
            width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const monitors=matchingChildren(view,"spaceMonitor")
        const first=monitors.find(item=>item.geometry.id===1)
        const second=monitors.find(item=>item.geometry.id===2)
        const firstLabel=child(first,"spaceMonitorLabel")
        const secondLabel=child(second,"spaceMonitorLabel")
        compare(scene.editor.selectedRoom,0)
        compare(firstLabel.opacity,1)
        compare(secondLabel.opacity,1)
        scene.editor.startRoomEditing()
        const source=scene.editor.rooms.find(room=>room.name==="Monitor source")
        const other=scene.editor.rooms.find(room=>room.global)
        scene.editor.selectRoom(other.id)
        scene.editor.addVideoConnection("any",0)
        const connection=scene.editor.roomVideoConnections[scene.editor.roomVideoConnections.length-1]
        scene.editor.setVideoConnectionMonitor(connection.id,2,true)
        scene.editor.selectRoom(source.id)
        tryCompare(firstLabel,"opacity",1)
        verify(secondLabel.opacity<firstLabel.opacity)
        scene.editor.selectRoom(other.id)
        tryCompare(secondLabel,"opacity",1)
        verify(firstLabel.opacity<secondLabel.opacity)
        scene.editor.setVideoConnectionMonitor(connection.id,2,false)
        verify(secondLabel.opacity<1,"Unassigned monitors remain muted while configuring a room")
        scene.editor.setVideoConnectionMonitor(connection.id,1,true)
        tryCompare(firstLabel,"opacity",1)
        compare(first.opacity,1,"Only labels dim, never monitor contents")
        compare(second.opacity,1)
    }

    function test_roomChangesKeepMapAndBorderItemsAlive() {
        session.configureSpace(true)
        session.spaceMonitorFixture()
        const scene=session.spaceScene
        const view=load("SpaceView",{scene:scene,showMonitorLabels:true,
            width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        waitForRendering(view)
        const tiles=matchingChildren(view,"spaceGroundTile")
        const tile=tiles.find(item=>item.modelData.roomEdges.length>0)
        verify(tile!==undefined)
        const floor=matchingChildren(view,"spaceFloorLayer").find(item=>item.level===tile.modelData.floor)
        const border=child(tile,"spaceTileRoomBorder")
        const monitor=matchingChildren(view,"spaceMonitor").find(item=>item.geometry.id===1)
        const cellX=tile.modelData.cellX, cellY=tile.modelData.cellY, level=tile.modelData.floor
        const source=scene.editor.rooms.find(room=>room.name==="Monitor source")
        function verifyItems() {
            compare(matchingChildren(view,"spaceFloorLayer").find(item=>item.level===level),floor)
            const current=matchingChildren(view,"spaceGroundTile").find(item=>item.modelData.floor===level
                && item.modelData.cellX===cellX && item.modelData.cellY===cellY)
            compare(current,tile)
            compare(child(current,"spaceTileRoomBorder"),border)
            compare(matchingChildren(view,"spaceMonitor").find(item=>item.geometry.id===1),monitor)
        }
        scene.editor.startRoomEditing()
        verifyItems()
        scene.editor.selectRoom(source.id)
        verifyItems()
        verify(tile.modelData.roomEdges.some(edge=>edge.roomId===source.id && edge.width===3))
        scene.editor.roomName="Edited without replacing the map"
        verifyItems()
        view.showMonitorLabels=false
        verifyItems()
        view.showMonitorLabels=true
        verifyItems()
        scene.editor.selectRoom(scene.editor.rooms.find(room=>room.global).id)
        verifyItems()
        verify(tile.modelData.roomEdges.every(edge=>edge.width===2))
        scene.editor.editing=false
        verifyItems()
        scene.editor.startRoomEditing()
        verifyItems()
        waitForRendering(view)
    }

    function test_persistentMapItemsHandleTopologyGrowthAndRemoval() {
        session.configureSpace(true)
        const scene=session.spaceScene
        scene.editor.editing=true
        scene.editor.brushSize=1
        const view=load("SpaceView",{scene:scene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        waitForRendering(view)
        const baseFloors=scene.canvas.floorPositions.length, baseTiles=scene.canvas.tiles.length
        const retainedTile=matchingChildren(view,"spaceGroundTile").find(tile=>tile.modelData.floor===0 && tile.modelData.cellX===0 && tile.modelData.cellY===0)
        verify(retainedTile!==undefined)

        const objectIds=scene.canvas.objects.map(item=>item.id)
        const target=scene.canvas.tiles.find(tile=>tile.floor===0 && tile.cellX===8 && tile.cellY===6)
        verify(target!==undefined)
        const point=Qt.point(target.x+scene.canvas.tileSize.width/2,target.y+scene.canvas.tileSize.height/2)
        scene.editor.tool=App.SpaceEditSession.PlacePlanter
        scene.editor.click(point)
        tryCompare(scene.canvas.objects,"length",objectIds.length+1)
        tryVerify(()=>matchingChildren(view,"spaceObjectSprite").length===objectIds.length+1)
        const added=scene.canvas.objects.find(item=>objectIds.indexOf(item.id)<0)
        verify(added!==undefined)
        scene.editor.removeSelection(added.id)
        tryVerify(()=>matchingChildren(view,"spaceObjectSprite").length===objectIds.length)
        scene.editor.tool=App.SpaceEditSession.EraseGround
        scene.editor.click(point)
        scene.editor.tool=App.SpaceEditSession.Teleport
        compare(scene.canvas.tiles.length,baseTiles-1)
        tryVerify(()=>matchingChildren(view,"spaceGroundTile").length===baseTiles-1)
        scene.editor.tool=App.SpaceEditSession.AddGround
        scene.editor.click(point)
        scene.editor.tool=App.SpaceEditSession.Teleport
        compare(scene.canvas.tiles.length,baseTiles)
        tryVerify(()=>matchingChildren(view,"spaceGroundTile").length===baseTiles)
        const newFloor=[1,-1,2,-2,3,-3,4,-4].find(level=>scene.canvas.floors.indexOf(level)<0)
        verify(newFloor!==undefined)
        scene.editor.addFloor(newFloor)
        compare(scene.canvas.floors.length,baseFloors+1,scene.editor.status)
        compare(scene.canvas.floorPositions.length,baseFloors+1)
        compare(view.floors.length,baseFloors+1)
        tryVerify(()=>matchingChildren(view,"spaceFloorLayer").length===baseFloors+1)
        verify(matchingChildren(view,"spaceGroundTile").length>baseTiles)
        scene.editor.removeFloor()
        tryVerify(()=>matchingChildren(view,"spaceFloorLayer").length===baseFloors)
        tryVerify(()=>matchingChildren(view,"spaceGroundTile").length===baseTiles)
        scene.editor.undoEdit()
        compare(view.floors.length,baseFloors+1)
        tryVerify(()=>matchingChildren(view,"spaceFloorLayer").length===baseFloors+1)
        scene.editor.redoEdit()
        compare(view.floors.length,baseFloors)
        tryVerify(()=>matchingChildren(view,"spaceFloorLayer").length===baseFloors)
        tryVerify(()=>matchingChildren(view,"spaceGroundTile").length===baseTiles)
        verify(matchingChildren(view,"spaceGroundTile").indexOf(retainedTile)>=0,"Unchanged cell keeps its delegate")
        compare(retainedTile.modelData.cellX,0)
        compare(retainedTile.modelData.cellY,0)
        waitForRendering(view)
    }

    function test_monitorLabelsRemainVisibleOnAFadedFloor() {
        session.configureSpace(true)
        session.spaceMonitorFixture()
        const view=load("SpaceView",{scene:session.spaceScene,showMonitorLabels:true,
            width:700,height:500},spaceTests.Window.contentItem)
        views.push(view)
        const monitor=matchingChildren(view,"spaceMonitor").find(item=>item.geometry.id===2)
        verify(monitor!==undefined)
        const point=monitor.mapToItem(view,monitor.width/2,monitor.height/2)
        view.panX+=view.width/2-point.x
        view.panY+=view.height/2-point.y
        waitForPolish(view)
        const floor=matchingChildren(view,"spaceFloorLayer").find(item=>item.level===1)
        compare(floor.opacity,0.5)
        verify(floor.labelPadding>=80)
        const label=child(monitor,"spaceMonitorLabel")
        tryCompare(label,"visible",true)
        waitForRendering(view)
        wait(100)
        const image=grabImage(view)
        const sample=label.mapToItem(view,5,5)
        verify(sample.x>=0 && sample.y>=0 && sample.x<view.width && sample.y<view.height)
        verify(image.red(Math.round(sample.x),Math.round(sample.y))>5,
            "Faded-floor compositing retains the label background above the monitor")
    }

    function test_monitorProjectionInSpaceView_data() {
        return [{tag:"front",camera:3,front:true},{tag:"rear",camera:1,front:false}]
    }
    function test_monitorProjectionInSpaceView(data) {
        session.configureSpace(true)
        session.spaceMonitorFixture(true)
        savedCamera=session.spaceScene.canvas.cameraOrientation
        session.spaceScene.canvas.cameraOrientation=data.camera
        const view=load("SpaceView",{scene:session.spaceScene,session:session,videoSinks:videoSinks,
            width:1100,height:700,zoom:0.85},spaceTests.Window.contentItem)
        views.push(view)
        Qt.createQmlObject('import QtQuick; import driscord; Rectangle { anchors.fill: parent; color: Theme.bgDeepest; z: -1 }',view)
        const monitors=matchingChildren(view,"spaceMonitor")
        compare(monitors.length,2)
        verify(monitors.every(monitor=>monitor.front===data.front))
        verify(session.spaceScene.canvas.objects.some(object=>object.monitor && object.quad[1].y!==object.quad[0].y))
        waitForRendering(view)
        wait(100)
        const image=grabImage(view)
        for (const monitor of monitors) {
            const center=monitor.quad.reduce((sum,point)=>Qt.point(sum.x+point.x/4,sum.y+point.y/4),Qt.point(0,0))
            const point=monitor.mapToItem(view,center.x,center.y)
            verify(point.x>0 && point.x<view.width && point.y>0 && point.y<view.height)
            const x=Math.round(point.x),y=Math.round(point.y)
            if (data.front)
                verify(image.red(x,y)>245 && image.green(x,y)>245 && image.blue(x,y)>245,
                    "Both projected monitor faces must render white with playback disabled")
            else
                verify(image.red(x,y)>35 && image.red(x,y)<220,"The rear mount remains visible in either screen orientation")
        }
    }
    function test_soundboardFollowsAvatarOutsideMapDepth() {
        session.configureSpace(false)
        session.spaceMembers([{userId:42,isYou:true,name:"Alice"},{userId:7,name:"Bob"}])
        session.spacePresence([{userId:7,name:"Bob",avatarUrl:"",cellX:3,cellY:7,floor:0,streaming:true}],2,7)
        const editor=load("SpaceEditor",{scene:session.spaceScene,session:session,roomVoiceActive:true,
            width:1100,height:700},spaceTests.Window.contentItem)
        views.push(editor)
        const layer=child(editor,"spaceAvatarPopups")
        verify(layer.z>child(editor,"spaceMapLayer").z)
        const badges=()=>matchingChildren(layer,"spaceSoundboardPopup")
        session.soundboard.playbackStarted(99,5000)
        compare(badges().length,0)
        for (const id of [42,7,7]) session.soundboard.playbackStarted(id,5000)
        compare(badges().length,2)
        const popup=badges()[0].parent
        compare(popup.actor,7)
        compare(badges()[1].parent.actor,42)
        const avatar=child(editor,"spaceMemberAvatar")
        const stream=child(avatar,"spaceBroadcastBadge")
        verify(popup.y+popup.height < stream.mapToItem(layer,0,0).y)
        compare(popup.z,avatar.frame.depth)
        const before=popup.x
        session.spaceMotion({userId:7,from:[3,7],to:[3,9],kind:1})
        tryVerify(()=>Math.abs(popup.x-before)>1)
        const marker=child(editor,"spaceMemberAvatar")
        const center=marker.mapToItem(layer,marker.width/2,0)
        fuzzyCompare(popup.x+popup.width/2,center.x,1)
        compare(popup.z,marker.frame.depth)
        session.spacePresence([],2,7)
        compare(badges().length,1)
        editor.voiceRoomId=3
        compare(badges().length,0)
    }
    function test_broadcastBadgeClickDoesNotOpenProfileOrTeleport() {
        session.configureSpace(false)
        session.spacePresence([{userId:7,name:"Bob",avatarUrl:"",cellX:3,cellY:7,floor:0,streaming:true}],2,7)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const broadcast=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        broadcast.target=view; broadcast.signalName="broadcastRequested"
        const profile=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        profile.target=view; profile.signalName="memberProfileRequested"
        const avatar=child(view,"spaceMemberAvatar")
        const badge=child(avatar,"spaceBroadcastBadge")
        verify(badge.visible)
        waitForRendering(view)
        const map=child(view,"spaceMapLayer")
        const point=badge.mapToItem(map,badge.width/2,badge.height/2)
        mouseClick(map,point.x,point.y)
        compare(broadcast.count,1)
        compare(broadcast.signalArguments[0][0],7)
        compare(profile.count,0)
        session.spacePresence([{userId:7,name:"Bob",avatarUrl:"",cellX:3,cellY:7,floor:0,streaming:false}],2,7)
        verify(!child(child(view,"spaceMemberAvatar"),"spaceBroadcastBadge").visible)
    }
    function test_spaceAvatarFallbackMatchesTheSharedAvatarPalette() {
        session.configureSpace(false)
        session.spacePresence([{userId:7,name:"spaces_guest",avatarUrl:"",cellX:3,cellY:7,floor:0}],0,1)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const remote=child(view,"spaceMemberAvatar")
        compare(child(remote,"spaceAvatarFallback").color,Theme.hashColor("spaces_guest",Theme.brand,avatarTint))
        const self=child(view,"spaceAvatar")
        compare(child(self,"spaceAvatarFallback").color,Theme.hashColor(self.displayName,Theme.brand,avatarTint))
    }
    function test_roomAppearanceRepaintsOnlyItsExistingCanvases() {
        session.configureSpace(true);session.spaceRoomFixture();session.spaceScene.editor.startRoomEditing();session.spaceScene.editor.selectRoom(1)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        waitForRendering(view)
        const tiles=matchingChildren(view,"spaceGroundTile")
        const hall=tiles.find(tile=>tile.modelData.roomTintId===1)
        const lounge=tiles.find(tile=>tile.modelData.roomTintId===3 && tile.modelData.roomEdges.every(edge=>edge.roomId===3))
        verify(hall!==undefined && lounge!==undefined)
        const affected=child(hall,"spaceTileRoomBorder")
        const unchanged=child(lounge,"spaceTileRoomBorder")
        const changedPaint=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        changedPaint.target=affected;changedPaint.signalName="painted"
        const stablePaint=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        stablePaint.target=unchanged;stablePaint.signalName="painted"
        waitForRendering(view);wait(50)
        changedPaint.clear();stablePaint.clear()
        session.spaceScene.editor.previewRoomAppearance("#ee1144",80)
        tryVerify(()=>changedPaint.count>0)
        compare(stablePaint.count,0)
        compare(matchingChildren(view,"spaceGroundTile")[0],tiles[0])
        session.spaceScene.editor.clearRoomAppearancePreview()
    }
    function test_sharedBordersRenderAllContributors_data() {
        return [0,1,2,3].map(camera => ({tag:String(camera),camera:camera}))
    }
    function test_sharedBordersRenderAllContributors(data) {
        session.configureSpace(false)
        session.spaceSharedBordersFixture()
        session.spaceScene.canvas.cameraOrientation=data.camera
        const view=load("SpaceView",{scene:session.spaceScene,width:900,height:650},spaceTests.Window.contentItem)
        views.push(view)
        waitForRendering(view)
        tryVerify(() => {
            const image=grabImage(view)
            const seen=new Set()
            for (const tile of matchingChildren(view,"spaceGroundTile")) {
                for (const edge of tile.modelData.roomEdges) {
                    if(edge.sharedCount!==3) continue
                    const p=tile.mapToItem(view,(edge.from.x+edge.to.x)/2,(edge.from.y+edge.to.y)/2)
                    const color=Qt.color(edge.color)
                    const channel=color.r>color.g && color.r>color.b ? "red" : color.g>color.b ? "green" : "blue"
                    for(let dy=-1;dy<=1;++dy) for(let dx=-1;dx<=1;++dx) {
                        const x=Math.round(p.x)+dx,y=Math.round(p.y)+dy
                        if(x>=0 && y>=0 && x<view.width && y<view.height && image[channel](x,y)>200)
                            seen.add(edge.roomId)
                    }
                }
            }
            return seen.size===3
        },5000,"Every shared-border contributor must remain visible")
    }
    function test_movementDefaultsAndLocalStop() {
        session.configureSpace(false)
        session.leaveSpace()
        compare(session.spaceScene.movementMode,1)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        compare(findChild(view,"spaceMovementMode"),null)
        session.spaceScene.movementMode=2
        session.spaceScene.editor.click(Qt.point(-224,192))
        verify(session.spaceScene.moving)
        verify(child(view,"stopSpaceMovement").visible)
        waitForRendering(view)
        mouseClick(child(view,"stopSpaceMovement"))
        verify(!session.spaceScene.moving)
        wait(450)
        verify(!session.spaceScene.moving)
    }
    function test_remoteMotionSurvivesPresenceDelegateRebuild() {
        session.configureSpace(false)
        session.spacePresence([{userId:7,name:"Bob",avatarUrl:"",cellX:3,cellY:7,floor:0}],2,7)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const before=child(view,"spaceMemberAvatar").x
        session.spaceMotion({userId:7,from:[3,7],to:[3,9],kind:1})
        wait(80)
        const moving=child(view,"spaceMemberAvatar").x
        verify(Math.abs(moving-before)>1)
        session.spacePresence([{userId:7,name:"Robert",avatarUrl:"",cellX:3,cellY:9,floor:0,speaking:true}],2,7)
        const rebuilt=child(view,"spaceMemberAvatar")
        compare(rebuilt.displayName,"Robert")
        verify(Math.abs(rebuilt.x-(3-9)*32+22)>1)
        wait(400)
        compare(rebuilt.x,(3-9)*32-22)
        compare(rebuilt.y,(3+9+1)*16-54)
        compare(session.spaceScene.canvas.memberAt(Qt.point((3-9)*32,(3+9+1)*16-32)),7)
    }
    function test_blockPaletteIncludesEraseAndCachedSlabPreviews() {
        session.configureSpace(true)
        session.spaceScene.editor.editing=true
        session.spaceScene.editor.tool=App.SpaceEditSession.PaintGrass
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const materials=matchingChildren(view,"spaceMaterialSwatch")
        compare(materials.length,6)
        for(const swatch of materials) {
            const image=child(swatch,"spaceMaterialPreview")
            tryCompare(image,"status",Image.Ready)
            compare(image.sourceSize.width,136); compare(image.sourceSize.height,112)
        }
        child(view,"spaceEraseSwatch").clicked()
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.EraseGround)
        materials[2].clicked()
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.PaintWood)
        compare(session.spaceScene.editor.groundMaterial,2)
        verify(child(view,"spaceEditorSection1").visible)
        verify(child(view,"spaceEditorSection2").visible)
    }
    function test_objectSelectionFollowsInspectorVisibility() {
        session.configureSpace(true); session.spaceScene.editor.editing=true
        session.spaceScene.editor.selectObject(1)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const marked=()=>matchingChildren(view,"spaceObjectSelection").some(marker=>marker.visible)
        tryVerify(marked)
        child(view,"spaceEditorSection3").clicked()
        tryVerify(()=>!marked())
        compare(session.spaceScene.editor.selectedObject.id,1)
        child(view,"spaceEditorSection0").clicked()
        tryVerify(marked)
        const toggle=child(view,"spaceInspectorToggle")
        toggle.clicked()
        tryVerify(()=>!marked())
        toggle.clicked()
        tryVerify(marked)
    }
    function test_slotGalleryShowsContentsAndOnlyCompatiblePreviews() {
        session.configureSpace(true); session.spaceScene.editor.editing=true
        session.spaceScene.editor.selectObject(1)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const card=child(view,"spaceMainObjectCard")
        let slots=matchingChildren(card,"spaceObjectSlot")
        compare(slots.map(slot=>slot.modelData.index),[0,1,2])
        verify(slots[1].modelData.source.indexOf("mug")>=0)
        slots[1].clicked()
        const gallery=child(card,"spaceSlotGallery")
        tryCompare(gallery,"opened",true)
        const choices=matchingChildren(gallery.contentItem,"spaceSlotChoice")
        compare(choices.map(choice=>choice.modelData.asset).sort((a,b)=>a-b),[3,4,6,7,8,9])
        verify(choices.every(choice=>choice.modelData.name.length>0 && choice.modelData.preview.length>0))
        verify(gallery.contentItem.mapToItem(view,0,0).x < slots[1].mapToItem(view,0,0).x)
        choices.find(choice=>choice.modelData.asset===3).clicked()
        tryCompare(gallery,"opened",false)
        verify(session.spaceScene.editor.selectedObject.slots[1].source.indexOf("planter")>=0)
        slots=matchingChildren(card,"spaceObjectSlot"); slots[1].clicked()
        tryCompare(gallery,"opened",true)
        child(gallery.contentItem,"spaceSelectSlotItem").clicked()
        const childPopup=child(view,"spaceChildObjectPopup")
        tryCompare(childPopup,"opened",true)
        const attachedCard=child(childPopup.contentItem,"spaceChildObjectCard")
        verify(attachedCard.info.mirrorable)
        compare(session.spaceScene.editor.selectedObject.id,1,"Parent remains selected while editing its attachment")
        verify(childPopup.contentItem.mapToItem(view,0,0).x > child(view,"spaceMainObjectCard").mapToItem(view,0,0).x)
        session.spaceScene.editor.setObjectMirrored(true, attachedCard.objectId)
        verify(session.spaceScene.editor.objectInfo(attachedCard.objectId).mirrored)
        verify(!session.spaceScene.editor.selectedObject.mirrored)
        childPopup.close()
        matchingChildren(card,"spaceObjectSlot")[1].clicked()
        tryCompare(gallery,"opened",true)
        child(gallery.contentItem,"spaceClearSlot").clicked()
        compare(session.spaceScene.editor.selectedObject.slots[1].objectId,0)
        matchingChildren(card,"spaceObjectSlot")[0].clicked()
        tryCompare(gallery,"opened",true)
        compare(matchingChildren(gallery.contentItem,"spaceSlotChoice").map(choice=>choice.modelData.asset).sort((a,b)=>a-b),[2,5])
        session.setSpacePermission(false)
        tryCompare(gallery,"opened",false)
    }
    function test_cameraControlsRotateWithoutEditing() {
        session.configureSpace(false)
        session.spaceScene.canvas.cameraOrientation=0
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const right=child(view,"rotateSpaceRight"), left=child(view,"rotateSpaceLeft")
        verify(right.visible && left.visible)
        compare(right.text,""); compare(left.text,"")
        const direction=child(view,"spaceViewDirection")
        compare(direction.Accessible.name,"Viewing Space from the northeast")
        for(let turn=1;turn<=4;++turn) {
            mouseClick(right)
            compare(session.spaceScene.canvas.cameraOrientation,turn%4)
            compare(direction.Accessible.name,["Viewing Space from the northeast","Viewing Space from the southeast","Viewing Space from the southwest","Viewing Space from the northwest"][turn%4])
            verify(!session.spaceScene.editor.editing)
            compare(session.spaceScene.editor.tool,App.SpaceEditSession.Teleport)
            const textures=matchingChildren(view,"spaceGroundTopTexture")
            verify(textures.length>0)
            compare(textures[0].rotation,(turn%4)*90)
        }
        mouseClick(left)
        compare(session.spaceScene.canvas.cameraOrientation,3)
        session.spaceScene.canvas.cameraOrientation=0
    }
    function test_serverSpaceVisitsByDefaultAndRevocationClosesEditor() {
        session.configureSpace(true)
        const view = load("SpaceEditor", {scene: session.spaceScene, width: 1100, height: 700}, spaceTests.Window.contentItem)
        views.push(view)
        const edit = child(view, "editSpaceButton")
        const panel = child(view, "spaceEditorPanel")
        tryCompare(edit, "visible", true)
        verify(!panel.visible)
        compare(session.spaceScene.editor.tool, App.SpaceEditSession.Teleport)
        mouseClick(edit)
        tryCompare(session.spaceScene.editor, "editing", true)
        verify(panel.visible)
        session.spaceScene.editor.tool = App.SpaceEditSession.DrawRoom
        compare(session.spaceScene.editor.tool, App.SpaceEditSession.DrawRoom)
        session.setSpacePermission(false)
        tryCompare(session.spaceScene.editor, "editing", false)
        verify(!panel.visible)
        verify(!edit.visible)
        compare(session.spaceScene.editor.tool, App.SpaceEditSession.Teleport)
    }
    function test_remoteAvatarPositionAndNameFollowPresence() {
        session.configureSpace(false)
        const view = load("SpaceEditor", {scene: session.spaceScene, width: 1100, height: 700}, spaceTests.Window.contentItem)
        views.push(view)
        session.spacePresence([{userId: 7, name: "Bob", avatarUrl: "", x: 100, y: 200, depth: 4.9}], 0, 0)
        let avatar = child(view, "spaceMemberAvatar")
        compare(avatar.displayName, "Bob")
        compare(avatar.x, 100 - session.spaceScene.avatars.avatarSize.width / 2)
        session.spacePresence([{userId: 7, name: "Robert", avatarUrl: "", x: 180, y: 240, depth: 6.9}], 0, 0)
        avatar = child(view, "spaceMemberAvatar")
        compare(avatar.displayName, "Robert")
        compare(avatar.x, 180 - session.spaceScene.avatars.avatarSize.width / 2)
        compare(avatar.y, 240 - session.spaceScene.avatars.avatarSize.height)
    }
    function test_visitorHasNoEditingEntryPoint() {
        session.configureSpace(false)
        const view = load("SpaceEditor", {scene: session.spaceScene, width: 1100, height: 700}, spaceTests.Window.contentItem)
        views.push(view)
        verify(!child(view, "editSpaceButton").visible)
        verify(!child(view, "spaceEditorPanel").visible)
        session.spaceScene.editor.tool = App.SpaceEditSession.PaintGrass
        compare(session.spaceScene.editor.tool, App.SpaceEditSession.Teleport)
    }
    function test_itemPropertiesRespectArtworkAndEditing() {
        session.configureSpace(true)
        session.spaceScene.editor.editing=true
        session.spaceScene.editor.tool=App.SpaceEditSession.PlacePlanter
        session.spaceScene.editor.click(Qt.point(0,16))
        compare(session.spaceScene.editor.selectedObject.frames,1)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        const blocking=child(view,"spaceObjectBlocking")
        const mirrored=child(view,"spaceObjectMirrored")
        verify(blocking.visible && mirrored.visible)
        compare(mirrored.text, "")
        compare(String(mirrored.icon.source), "qrc:/icons/mirror-object.svg")
        compare(mirrored.y,child(view,"rotateSpaceObject").y)
        verify(blocking.checked)
        verify(!child(view,"rotateSpaceObject").enabled)
        waitForRendering(view)
        mouseClick(blocking)
        compare(session.spaceScene.editor.selectedObject.blocksAvatars,false)
        mouseClick(mirrored)
        compare(session.spaceScene.editor.selectedObject.mirrored,true)
        tryVerify(()=>matchingChildren(view,"spaceObjectSprite").some(image=>image.mirror))
        session.setSpacePermission(false)
        verify(!session.spaceScene.editor.editing)
        verify(!child(view,"spaceEditorPanel").visible)
    }
    function test_avatarUsesVoiceChatMuteAndDeafenIcons() {
        const avatar = load("SpaceAvatar", {voice: 0}, spaceTests.Window.contentItem)
        views.push(avatar)
        verify(!child(avatar,"spaceVoiceBadge").visible)
        avatar.voice = 1
        verify(child(avatar,"spaceMutedIcon").visible)
        compare(String(child(avatar,"spaceMutedIcon").source),"qrc:/icons/mic-off.svg")
        verify(!child(avatar,"spaceDeafenedIcon").visible)
        avatar.voice = 2
        verify(child(avatar,"spaceMutedIcon").visible)
        verify(child(avatar,"spaceDeafenedIcon").visible)
        compare(String(child(avatar,"spaceDeafenedIcon").source),"qrc:/icons/headphones-off.svg")
        waitForRendering(avatar)
        tryVerify(() => {
            const image=grabImage(avatar)
            for (let y=27;y<44;++y)
                for (let x=15;x<44;++x)
                    if (image.red(x,y)>100 && image.red(x,y)>image.green(x,y)*1.5)
                        return true
            return false
        },5000,"Badge must contain visible red glyphs, including under software rendering")
    }
    function test_spaceRowsAreCompactAndRosterSurvivesTextSelection() {
        directory.selectedServerId = 1
        directory.selectedChannelId = 12
        directory.spaceChannels = [{id:12,name:"Workshop",selected:true}]
        session.configureSpace(false)
        session.spaceMembers([{userId:42,isYou:true,speaking:true}])
        session.spaceRosters = {"12":{rooms:[
            {roomId:1,floor:0,name:"Hall",count:1,previews:[{userId:42,displayName:"You"}]},
            {roomId:2,floor:1,name:"Other room",count:1,previews:[{userId:7,displayName:"Bob"}]}
        ],otherCount:0}}
        const view = load("ChannelList", {width:300,height:650},spaceTests.Window.contentItem)
        views.push(view)
        const row=child(view,"spaceChannelRow")
        tryCompare(row,"height",Theme.channelHeight)
        compare(String(child(view,"spaceChannelIcon").source),"qrc:/icons/space.svg")
        const rows=matchingChildren(view,"spaceRoomRow")
        compare(rows.length,2)
        compare(child(rows[0],"spaceRoomName").text,"Hall")
        verify(child(rows[0],"spaceRoomAvatar").speaking)
        verify(!child(rows[1],"spaceRoomAvatar").speaking)
        compare(child(rows[1],"spaceRoomName").text,"Other room - Floor 1")
        directory.selectedChannelId = 13
        compare(matchingChildren(view,"spaceRoomRow").length,2)
        verify(!Qt.colorEqual(row.color,Theme.bgSelected))
        mouseClick(rows[1])
        compare(session.spaceRosters.lastTarget.roomId,2)
        compare(session.spaceRosters.lastTarget.floor,1)

    }

    function test_allSpaceVoiceRoomsAndControlsBelongToTheCanvasOverlay() {
        directory.selectedServerId=1
        directory.selectedChannelId=12
        directory.voiceChannels=[]
        directory.spaceChannels=[{id:12,name:"Workshop",selected:true}]
        session.configureSpace(true)
        session.spaceSidebarFixture()
        const scene=session.spaceScene
        const global=scene.voiceRooms.find(room=>room.global)
        const upper=scene.voiceRooms.find(room=>room.voiceChannelId===20)
        const empty=scene.voiceRooms.find(room=>room.voiceChannelId===30)
        verify(global && upper && empty)
        const started=session.startCall(1,global.voiceChannelId)
        started.spaceChannelId=12;started.spaceRoomId=global.id;started.state=App.Call.Connected
        session.activities.setAudioAvailable(true)
        session.activities.apps=[{appId:"sample-app",name:"Shared activity",running:true}]
        session.activities.joinForVideoSurface("sample-app")
        session.activities.channelActivities={
            "1:10":[{activityId:session.activities.currentSession.activityId,appId:"sample-app",appName:"Shared activity",participantCount:2,participantUserIds:[42,7]}],
            "1:20":[{activityId:"remote-board",appId:"board",appName:"Board",participantCount:1,participantUserIds:[8]}]
        }
        session.spaceRosters={"12":{rooms:[{roomId:global.id,floor:0,name:"Default room",count:2,
            previews:[{userId:42,displayName:"You"},{userId:7,displayName:"Bob"}]}],otherCount:1}}
        const sidebar=load("ChannelList",{width:280,height:700},spaceTests.Window.contentItem)
        views.push(sidebar)
        compare(matchingChildren(sidebar,"spaceRoomRow").length,1,"Keep the existing compact occupancy summary")
        compare(matchingChildren(sidebar,"spaceRoomAvatar").length,2)
        verify(child(sidebar,"spaceMoreMembers").visible)
        compare(matchingChildren(sidebar,"spaceSidebarVoiceRoom").length,0)
        compare(matchingChildren(sidebar,"memberRow").length,0)
        const view=load("SpaceEditor",{scene:scene,session:session,width:1100,height:700,
            channelActivities:session.activities.channelActivities,activitiesAvailable:true,roomVoiceActive:true,voiceRoomId:global.id},spaceTests.Window.contentItem)
        views.push(view)
        child(view,"spaceToggleRooms").clicked()
        verify(!child(view,"spaceAddActivity").visible)
        const groups=()=>matchingChildren(view,"spaceVoiceRoom")
        compare(groups().length,3,"Empty rooms on every floor are available on the canvas")
        compare(groups()[0].modelData.id,global.id,"The default room is first")
        verify(child(groups()[0],"spaceRoomAddActivity").visible)
        verify(!child(groups()[1],"spaceRoomAddActivity").visible)
        compare(groups()[0].modelData.members.length,2,"Global members share one card across floors")
        const peers=matchingChildren(groups()[0],"spaceRoomMember")
        const alice=peers.find(peer=>peer.key==="u:42"),bob=peers.find(peer=>peer.key==="u:7")
        verify(alice && bob)
        verify(child(alice,"memberMutedIcon").visible)
        verify(child(bob,"memberMutedIcon").visible && child(bob,"memberDeafenedIcon").visible)
        verify(child(bob,"memberLivePill").visible && child(bob,"memberCameraIcon").visible)
        verify(child(bob,"memberActivityIcon").visible)
        const other=groups().find(group=>group.modelData.id===upper.id)
        verify(!child(other,"spaceRoomActivity").enabled)
        verify(matchingChildren(other,"spaceRoomMember").some(peer=>peer.voiceDisconnected))
        const profile=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        profile.target=view;profile.signalName="memberProfileRequested"
        const menu=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        menu.target=view;menu.signalName="memberMenuRequested"
        waitForRendering(view)
        mouseClick(bob)
        compare(profile.count,1);compare(profile.signalArguments[0][0],7)
        mouseClick(bob,bob.width/2,bob.height/2,Qt.RightButton)
        compare(menu.count,1);compare(menu.signalArguments[0][0],7)
        const mute=child(groups()[0],"activityAudioToggle")
        verify(mute.visible)
        mouseClick(mute);compare(session.activities.audioMuted,true)
        mouseClick(mute);compare(session.activities.audioMuted,false)
        compare(session.activities.audioListening,false,"Unmuting does not opt a passive canvas viewer into audio")
        mouseClick(mute)
        view.roomActivityRequested.connect(app=>session.activities.choose(app))
        mouseClick(child(groups()[0],"spaceRoomActivity"))
        compare(session.activities.currentSession.view,App.ActivitySession.Activity)
        compare(session.activities.audioMuted,true)
        const order=groups().map(group=>group.modelData.id).join(",")
        scene.canvas.viewedFloor=1
        compare(groups().map(group=>group.modelData.id).join(","),order)
        const emptyGroup=groups().find(group=>group.modelData.id===empty.id)
        const moves=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        moves.target=scene; moves.signalName="moveRequested"
        mouseClick(child(emptyGroup,"moveToSpaceRoom"))
        mouseClick(child(emptyGroup,"spaceRoomVoiceToggle"))
        compare(moves.count,2)
        compare(Array.prototype.slice.call(moves.signalArguments[0],0,3),Array.prototype.slice.call(moves.signalArguments[1],0,3))
        compare(moves.signalArguments[0][2],2)
        compare(moves.signalArguments[0][3],0)
        compare(moves.signalArguments[1][3],empty.id)
        verify(!session.spaceRosters.lastTarget)
        view.leaveRoomVoiceRequested.connect(()=>{session.leaveCall();view.roomVoiceActive=false})
        view.joinRoomVoiceRequested.connect(()=>session.joinSpaceVoice())
        mouseClick(child(groups()[0],"spaceRoomVoiceToggle"))
        compare(session.call,null)
        verify(scene.live)
        mouseClick(child(groups()[0],"spaceRoomVoiceToggle"))
        compare(session.spaceRosters.lastTarget.roomId,global.id)
    }

    function test_canvasRoomMembersReflectSpeakingAndBroadcastUpdates() {
        session.configureSpace(false)
        session.spaceSidebarFixture()
        const scene=session.spaceScene
        const view=load("SpaceEditor",{scene:scene,session:session,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        child(view,"spaceToggleRooms").clicked()
        const bob=()=>matchingChildren(view,"spaceRoomMember").find(peer=>peer.key==="u:7")
        verify(bob() && bob().inCall)
        session.spaceMembers(scene.members.map(peer=>Object.assign({},peer,
            peer.userId===7 ? {speaking:true} : peer.userId===42 ? {streaming:true} : {})))
        tryVerify(()=>bob().speaking)
        session.spaceMembers(scene.members.map(peer=>Object.assign({},peer,
            peer.userId===7 ? {streaming:false} : {})))
        tryVerify(()=>!bob().streaming)
    }

    function test_spaceAvatarSpeakingRing() {
        session.configureSpace(false)
        session.spaceMembers([{userId:42,isYou:true,speaking:true},{userId:7,speaking:true}])
        session.spacePresence([{userId:7,name:"Bob",avatarUrl:"",voice:0,speaking:true,x:100,y:100,depth:3}],0,0)
        const view=load("SpaceView",{scene:session.spaceScene,width:700,height:500},spaceTests.Window.contentItem)
        views.push(view)
        const self=child(view,"spaceAvatar")
        const remote=child(view,"spaceMemberAvatar")
        verify(self.speaking)
        verify(remote.speaking)
        const ring=child(self,"speakingRing")
        tryCompare(ring,"opacity",1)
        compare(ring.border.color,Theme.green)
        session.spaceMembers([{userId:42,isYou:true,speaking:false}])
        tryCompare(ring,"opacity",0)
        remote.voice=1
        tryCompare(child(remote,"speakingRing"),"opacity",0)
    }
    function test_roomListStartsClosedAndTogglesWithoutResizingMap_data() {
        return [{tag:"phone",width:390},{tag:"desktop",width:1100}]
    }
    function test_roomListStartsClosedAndTogglesWithoutResizingMap(data) {
        session.configureSpace(false)
        session.spaceRoomFixture()
        const view=load("SpaceEditor",{scene:session.spaceScene,width:data.width,height:720},spaceTests.Window.contentItem)
        views.push(view)
        waitForRendering(view)
        const toggle=child(view,"spaceToggleRooms")
        const map=child(view,"spaceView")
        const height=map.height
        verify(toggle.visible)
        const bar=child(view,"spaceRoomBar")
        const drawer=child(view,"spaceVoiceRoomsPanel")
        compare(bar.parent,map.parent)
        verify(Math.abs(bar.x + bar.width / 2 - map.width / 2) <= 1)
        verify(bar.y > height / 2)
        verify(!drawer.visible)
        verify(!view.roomsExpanded)
        verify(matchingChildren(view,"spaceVoiceRoom").every(room=>!room.visible))
        mouseClick(toggle)
        tryVerify(()=>view.roomsExpanded)
        verify(matchingChildren(view,"spaceVoiceRoom").some(room=>room.visible))
        compare(map.height,height)
        verify(drawer.visible)
        verify(drawer.y + drawer.height <= bar.y)
        compare(toggle.text,bar.current.name)
        mouseClick(child(view,"spaceCloseRooms"))
        tryVerify(()=>!view.roomsExpanded)
    }
    function test_roomConversationsOverlayKeepsEmptyRoomsAndHandlesClicks() {
        session.configureSpace(false)
        session.spaceRoomFixture()
        let people=[]
        for (let i=0;i<20;++i) people.push({userId:i+1,name:"Member "+i,avatarUrl:"",roomId:1,isYou:false,voice:0,speaking:false})
        people.push({userId:99,name:"Quiet member",avatarUrl:"",roomId:2,isYou:false,voice:1})
        session.spaceMembers(people)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        child(view,"spaceToggleRooms").clicked()
        const overlay=child(view,"spaceVoiceRoomsPanel")
        const map=child(view,"spaceView")
        verify(overlay.visible)
        compare(overlay.parent,map.parent)
        compare(map.width,view.width-Theme.space8*2)
        const mapWidth=map.width
        const rooms=matchingChildren(view,"spaceVoiceRoom").filter(room=>!room.modelData.global)
        compare(rooms.length,2)
        compare(rooms[0].modelData.name,"Hall")
        compare(rooms[0].modelData.members.length,20)
        compare(matchingChildren(view,"spaceRoomMember").length,20)
        const move=child(rooms[0],"moveToSpaceRoom")
        verify(move.enabled)
        waitForRendering(view)
        const viewport=child(view,"spaceMapLayer").parent.parent
        const mapY=viewport.contentY
        verify(overlay.contentHeight>overlay.height)
        mouseWheel(overlay,overlay.width/2,overlay.height/2,0,-240)
        tryVerify(() => overlay.contentItem.contentY>0)
        compare(viewport.contentY,mapY)
        overlay.contentItem.contentY=0
        let moves=0
        const onMove=() => ++moves
        session.spaceScene.moveRequested.connect(onMove)
        waitForRendering(view)
        mouseClick(move)
        compare(moves,1)
        const profile=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        profile.target=view; profile.signalName="memberProfileRequested"
        const menu=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        menu.target=view; menu.signalName="memberMenuRequested"
        const member=child(rooms[0],"spaceRoomMember")
        verify(child(member,"memberMutedIcon") !== null)
        verify(child(member,"memberActivityIcon") !== null)
        mouseClick(member,member.width/2,member.height/2)
        tryCompare(profile,"count",1)
        mouseClick(member,member.width/2,member.height/2,Qt.RightButton)
        compare(menu.count,1)
        mouseClick(rooms[0],2,2)
        compare(moves,1)
        session.spaceScene.moveRequested.disconnect(onMove)
        session.spaceScene.editor.editing=true
        // This visitor has no editing permission and stays in visit mode.
        verify(move.enabled)
        session.spaceMembers([{userId:99,name:"Moved member",avatarUrl:"",roomId:3,isYou:false,voice:0}])
        const updated=matchingChildren(view,"spaceVoiceRoom").filter(room=>!room.modelData.global)
        compare(updated.length,2)
        const lounge=updated.find(room=>room.modelData.name==="Lounge")
        verify(lounge)
        compare(lounge.modelData.members.length,1)
        verify(overlay.height<map.height)
        session.spaceMembers([])
        compare(matchingChildren(view,"spaceVoiceRoom").filter(room=>!room.modelData.global).length,2)
        verify(overlay.visible,"The current default room remains available after other rooms empty")
        compare(map.width,mapWidth)
    }
    function test_currentQuietRoomAndEmptyVoiceRoomStayVisible() {
        session.configureSpace(false)
        session.spaceRoomFixture()
        session.spacePresence([], 1, 1)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        child(view,"spaceToggleRooms").clicked()
        let rooms=matchingChildren(view,"spaceVoiceRoom")
        compare(rooms.filter(room=>room.modelData.voice).length,3)
        const quiet=rooms.find(room=>room.modelData.current)
        compare(quiet.modelData.name,"Quiet child")
        verify(child(quiet,"spaceQuietRoomName").visible)
        verify(!child(quiet,"moveToSpaceRoom").visible)
        session.spacePresence([],0,1)
        rooms=matchingChildren(view,"spaceVoiceRoom")
        compare(rooms.length,3)
        const hall=rooms.find(room=>room.modelData.current)
        compare(hall.modelData.name,"Hall")
        verify(child(hall,"moveToSpaceRoom").visible)
        session.spacePresence([],6,7)
        verify(child(view,"spaceVoiceRoomsPanel").visible)
        compare(matchingChildren(view,"spaceVoiceRoom")[0].modelData.global,true)
    }
    function test_roomOccupantsAreDistinguishedAfterLeavingVoice() {
        session.configureSpace(false);session.spaceRoomFixture();session.spacePresence([],0,1)
        const occupants = [
            {userId:7,name:"Bob",roomId:1,voice:1,isYou:false,inVoice:true},
            {userId:8,name:"Alice",roomId:1,voice:0,isYou:false,inVoice:true},
            {userId:9,name:"Claire",roomId:1,voice:0,isYou:false,inVoice:false}]
        session.spaceMembers(occupants)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},spaceTests.Window.contentItem)
        views.push(view)
        child(view,"spaceToggleRooms").clicked()
        let members=matchingChildren(view,"spaceRoomMember")
        verify(child(members[0],"memberMutedIcon").visible)
        occupants[0].inVoice=false
        session.spaceMembers(occupants)
        members=matchingChildren(view,"spaceRoomMember")
        compare(members.map(member=>member.label).join(","),"Alice,Bob,Claire")
        const disconnected=members[1]
        verify(disconnected.visible && disconnected.voiceDisconnected)
        compare(disconnected.detail,"")
        const nickname=child(disconnected,"memberNickname")
        compare(nickname.text,"Bob")
        compare(nickname.color,Theme.textMuted)
        tryCompare(child(members[0],"memberNickname"),"color",Theme.textStrong)
        verify(!child(disconnected,"memberMutedIcon").visible)
        verify(!child(disconnected,"memberDetail").visible)
        const dividers=matchingChildren(view,"spaceRoomNonVoiceDivider").filter(item=>item.visible)
        compare(dividers.length,1)
        waitForRendering(view)
        verify(nickname.width>20)
        verify(dividers[0].mapToItem(view,0,0).y>members[0].mapToItem(view,0,0).y)
        verify(dividers[0].mapToItem(view,0,0).y<disconnected.mapToItem(view,0,0).y)
        occupants[0].inVoice=true;occupants[2].inVoice=true
        session.spaceMembers(occupants)
        compare(matchingChildren(view,"spaceRoomNonVoiceDivider").filter(item=>item.visible).length,0)
    }
    function test_currentRoomHasExplicitVoiceJoinLeave() {
        session.configureSpace(false)
        session.spaceRoomFixture()
        session.spacePresence([],0,1)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700,roomVoiceActive:true,voiceRoomId:1},spaceTests.Window.contentItem)
        views.push(view)
        child(view,"spaceToggleRooms").clicked()
        const leave=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        leave.target=view;leave.signalName="leaveRoomVoiceRequested"
        const join=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        join.target=view;join.signalName="joinRoomVoiceRequested"
        const current=matchingChildren(view,"spaceVoiceRoom").find(room=>room.modelData.current)
        const action=child(current,"spaceRoomVoiceToggle")
        verify(action.visible)
        verify(action.enabled)
        compare(String(action.icon.source),"qrc:/icons/phone-off.svg")
        action.clicked()
        compare(leave.count,1)
        view.roomVoiceActive=false
        verify(action.enabled)
        compare(String(action.icon.source),"qrc:/icons/phone.svg")
        compare(action.Accessible.name,"Join voice chat")
        compare(child(current,"spaceVoiceRoomName").color,Theme.textMuted)
        action.clicked()
        compare(join.count,1)
        compare(leave.count,1)
        child(current,"moveToSpaceRoom").clicked()
        compare(join.count,2)
        session.spacePresence([],1,1)
        const quiet=matchingChildren(view,"spaceVoiceRoom").find(room=>room.modelData.current)
        verify(!child(quiet,"spaceRoomVoiceToggle").visible)
    }
    function test_roomActivitySummaryUsesTheManagedVoiceChannel() {
        directory.selectServer(1)
        session.configureSpace(false)
        session.spaceRoomFixture()
        session.spaceMembers([{userId:7,name:"Bob",roomId:1,voice:1,isYou:false,inVoice:true}])
        session.spacePresence([],0,1)
        compare(session.spaceScene.serverId,1)
        compare(session.spaceScene.voiceRooms[0].voiceChannelId,1201)
        const view=load("SpaceEditor",{scene:session.spaceScene,session:session,width:1100,height:700,
            activitiesAvailable:true,roomVoiceActive:true,voiceRoomId:1,channelActivities:{"1:1201":[
                {activityId:"activity-1",appId:"sample-app",appName:"Shared activity",participantCount:1,participantUserIds:[]},
                {activityId:"activity-2",appId:"second-app",appName:"Another shared activity with a longer title",participantCount:3,participantUserIds:[7]}
            ]}},spaceTests.Window.contentItem)
        views.push(view)
        child(view,"spaceToggleRooms").clicked()
        const room=matchingChildren(view,"spaceVoiceRoom").find(item=>item.modelData.voiceChannelId===1201)
        const activity=child(room,"spaceRoomActivity")
        verify(activity.visible)
        verify(activity.enabled)
        verify(activity instanceof ActivityChip)
        compare(activity.summary.appName,"Shared activity")
        compare(activity.participantCount,1)
        verify(activity.implicitWidth<64,"Use the compact shared voice-channel activity button")
        const activities=matchingChildren(room,"spaceRoomActivity")
        compare(activities.length,2)
        compare(activities[1].summary.appName,"Another shared activity with a longer title")
        compare(activities[1].participantCount,3)
        const member=child(room,"spaceRoomMember")
        verify(child(member,"memberActivityIcon").visible)
        verify(child(member,"memberMutedIcon").visible)
        const requested=Qt.createQmlObject('import QtTest; SignalSpy {}',view)
        requested.target=view;requested.signalName="roomActivityRequested"
        waitForRendering(view)
        mouseClick(activity)
        compare(requested.count,1)
        compare(requested.signalArguments[0][0],"sample-app")
        mouseClick(activities[1])
        compare(requested.count,2)
        compare(requested.signalArguments[1][0],"second-app")
        for (const item of activities) {
            verify(item.contentItem.height>=item.contentItem.implicitHeight,"Activity content fits within the row")
            verify(item.contentItem.y>=0 && item.contentItem.y+item.contentItem.height<=item.height)
        }
        view.roomVoiceActive=false
        session.spacePresence([],10,1)
        const otherActivity=child(matchingChildren(view,"spaceVoiceRoom").find(room=>room.modelData.id===1),"spaceRoomActivity")
        verify(!otherActivity.enabled)
        view.channelActivities={}
        tryVerify(()=>matchingChildren(view,"spaceRoomActivity").length===0)
        const refreshedRoom=matchingChildren(view,"spaceVoiceRoom").find(item=>item.modelData.voiceChannelId===1201)
        verify(!child(child(refreshedRoom,"spaceRoomMember"),"memberActivityIcon").visible)
    }
    function test_spaceRosterIsCappedAndInviteReusesExistingSignal() {
        directory.selectedServerId=1
        directory.selectedChannelId=12
        directory.spaceChannels=[{id:12,name:"Workshop",selected:true}]
        session.leaveSpace()
        session.spaceRosters={"12":{rooms:[1,2,3].map(id=>({roomId:id,floor:0,name:"Room "+id,count:4,
            previews:[1,2,3].map(user=>({userId:id*10+user,displayName:"Member "+user}))})),otherCount:2}}
        const view=load("ChannelList",{width:300,height:650},spaceTests.Window.contentItem)
        views.push(view)
        compare(matchingChildren(view,"spaceRoomRow").length,3)
        compare(matchingChildren(view,"spaceRoomAvatar").length,9)
        const more=child(view,"spaceMoreMembers")
        verify(more.visible)
        verify(more.text.indexOf("2")>=0)
        let invited=0
        view.inviteUsersRequested.connect(() => ++invited)
        const row=child(view,"spaceChannelRow")
        mouseMove(row,row.width/2,row.height/2)
        const invite=child(view,"spaceInviteButton")
        tryCompare(invite,"visible",true)
        waitForRendering(view)
        wait(Theme.animFast)
        mouseClick(invite)
        compare(invited,1)
        directory.canInviteSelectedUsers=false
        directory.canCreateSelectedInvite=false
        tryCompare(invite,"visible",false)
    }
    function test_voiceRosterIsCappedWithoutTruncatingItsModel() {
        directory.selectedServerId=1
        directory.spaceChannels=[]
        directory.voiceChannels=[{id:10,name:"Lounge"}]
        let members=[]
        for (let i=0;i<13;++i) members.push({id:"p"+i,label:"Member "+i,avatarUrl:"",voice:0})
        session.setRooms({"10":{members:members}})
        const view=load("ChannelList",{width:300,height:650},spaceTests.Window.contentItem)
        views.push(view)
        const rows=matchingChildren(view,"memberRow")
        compare(rows.length,13)
        compare(rows.filter(row=>row.visible).length,10)
        const more=child(view,"voiceMoreMembers")
        verify(more.visible)
        verify(more.text.indexOf("3")>=0)
    }

    function test_groundMaterialIsSharedAndCropped_data() {
        const rows=[]
        const bands=[[[0,8]],[[0,16]],[[0,16]],
                     [[0,8],[24,8]],[[0,16]],[[0,32]],
                     [[0,8]],[[0,16]],[[0,16]]]
        for (let terrain=0;terrain<3;++terrain)
            for (let i=0;i<3;++i) rows.push({tag:"material-"+terrain+"-drop-"+[1,2,8][i],
                terrain:terrain,drop:[1,2,8][i],bands:bands[terrain*3+i],thickness:[16,32,16][terrain]})
        return rows
    }
    function test_groundMaterialIsSharedAndCropped(data) {
        session.configureSpace(false)
        session.spaceHeights(data.drop,data.terrain)
        const view=load("SpaceView",{scene:session.spaceScene,width:700,height:500},spaceTests.Window.contentItem)
        views.push(view)
        const tile=matchingChildren(view,"spaceGroundTile")[0]
        const top=child(tile,"spaceGroundTopTexture")
        tryCompare(top,"status",Image.Ready)
        compare(top.sourceSize.width,32)
        compare(top.sourceSize.height,32)
        compare(tile.modelData.thickness,data.thickness)
        compare(tile.z,2)
        const east=matchingChildren(tile,"spaceGroundEastFace")
        const south=matchingChildren(tile,"spaceGroundSouthFace")
        compare(east.length,data.bands.length)
        compare(south.length,data.bands.length)
        for (const [faces,name] of [[east,"East"],[south,"South"]])
            for (let i=0;i<faces.length;++i) {
                const face=faces[i]
                compare(face.modelData.offset,data.bands[i][0])
                compare(face.height,data.bands[i][1])
                verify(face.clip)
                const texture=child(face,"spaceGround"+name+"Texture")
                tryCompare(texture,"status",Image.Ready)
                compare(String(texture.source),String(top.source))
                compare(texture.fillMode,Image.Tile)
                compare(texture.width,32)
                compare(texture.y,-face.modelData.offset)
            }
        waitForRendering(view)
        const at=(image,item,x,y) => {
            const point=item.mapToItem(view,x,y)
            return {r:image.red(Math.round(point.x),Math.round(point.y)),
                g:image.green(Math.round(point.x),Math.round(point.y)),
                b:image.blue(Math.round(point.x),Math.round(point.y))}
        }
        const sampleY=Math.min(4,east[0].height/2)
        tryVerify(() => {
            const image=grabImage(view)
            const bright=at(image,east[0],16,sampleY)
            const shaded=at(image,south[0],16,sampleY)
            return bright.r>shaded.r && bright.r<200 && shaded.r>20
        },5000,"Shared material must retain directional shading on both faces")
        const cropped=grabImage(view)
        for (const face of [east[0],south[0]]) {
            const key=data.terrain+"-"+face.objectName
            const samples=[]
            for (const x of [8,16,24]) {
                const pixel=at(cropped,face,x,sampleY)
                samples.push(pixel.r,pixel.g,pixel.b)
            }
            if (groundSamples[key]!==undefined)
                compare(samples.join(","),groundSamples[key],"Thickness caps must preserve material scale and phase")
            else groundSamples[key]=samples.join(",")
        }
    }
    function test_borderThicknessVisibleAtZeroAndNegativeElevation_data() {
        const rows=[]
        for (const terrain of [1,3,4,5])
            for (const elevation of [0,-4])
                rows.push({tag:terrain+"/"+elevation,terrain:terrain,elevation:elevation,thickness:[0,32,0,64,2,2][terrain]})
        return rows
    }
    function test_borderThicknessVisibleAtZeroAndNegativeElevation(data) {
        session.configureSpace(false)
        session.spaceMaterialMap(data.terrain,1,data.elevation)
        const view=load("SpaceView",{scene:session.spaceScene,width:500,height:400},spaceTests.Window.contentItem)
        views.push(view)
        const tile=child(view,"spaceGroundTile")
        const east=child(tile,"spaceGroundEastFace")
        const south=child(tile,"spaceGroundSouthFace")
        compare(east.height,data.thickness)
        compare(south.height,data.thickness)
        waitForRendering(view)
        const image=grabImage(view)
        for (const face of [east,south]) {
            const point=face.mapToItem(view,16,data.thickness-1)
            verify(point.y>0 && point.y<view.height)
            const x=Math.round(point.x), y=Math.round(point.y)
            verify(image.red(x,y)>20,"Lowest border side must render inside the viewport")
        }
    }
    function test_terrainPatternsVaryAndStayStableAcrossRebuilds_data() {
        return [{tag:"weighted-grass-textures",terrain:0,variants:4},
                {tag:"aligned-stone",terrain:1,variants:1},{tag:"aligned-wood",terrain:2,variants:1}]
    }
    function test_terrainPatternsVaryAndStayStableAcrossRebuilds(data) {
        session.configureSpace(false)
        session.spaceMaterialMap(data.terrain)
        const view=load("SpaceView",{scene:session.spaceScene,width:700,height:500},spaceTests.Window.contentItem)
        views.push(view)
        const tiles=matchingChildren(view,"spaceGroundTile")
        const variants=tiles.map(tile=>tile.modelData.variant)
        const sources=[]
        for (const tile of tiles) {
            const texture=child(tile,"spaceGroundTopTexture")
            tryCompare(texture,"status",Image.Ready)
            compare(texture.sourceSize.width,32)
            sources.push(String(texture.source))
            verify(tile.modelData.variant>=0 && tile.modelData.variant<data.variants)
            verify(!child(tile,"spaceGroundTop").clip)
        }
        if (data.variants>1) {
            verify(new Set(variants).size>1,"Grass must choose distinct artwork rather than UV shifts")
            verify(new Set(sources).size>1)
        } else {
            compare(new Set(sources).size,1,"Connecting slabs retain one aligned texture")
            compare(new Set(variants).size,1)
        }
        session.spaceMaterialMap(data.terrain)
        const rebuilt=matchingChildren(view,"spaceGroundTile")
        compare(rebuilt.map(tile=>tile.modelData.variant).join(","),variants.join(","))
        compare(rebuilt.map(tile=>tile.modelData.source).join(","),sources.join(","))
    }
    function test_crossFloorJumpRetainsContinuousVisibilityAndDepth() {
        session.configureSpace(false)
        session.spaceGhostWallsFixture(2)
        session.spacePresence([{userId:7,name:"Jumper",avatarUrl:"",cellX:3,cellY:3,floor:0}],0,0)
        const view=load("SpaceView",{scene:session.spaceScene,width:850,height:650},spaceTests.Window.contentItem)
        views.push(view)
        session.spaceMotion({userId:7,from:[3,3],to:[0,0],fromFloor:0,toFloor:2,kind:1})
        const flight=child(view,"spaceFlyingMember")
        verify(flight.active)
        verify(flight.item.opacity>0.9,"A jump must not immediately inherit the hidden destination floor")
        compare(flight.parent.objectName,"spaceOrigin")
        const nativeFrame=session.spaceScene.avatars.memberFrame(7)
        verify(Math.abs(flight.z-nativeFrame.depth)<100)
        const opaqueGround=matchingChildren(view,"spaceGroundTile").find(tile=>tile.modelData.floor===0)
        compare(opaqueGround.parent.objectName,"spaceOrigin","Opaque terrain and flying avatars share depth sorting")
        wait(80)
        verify(flight.item.opacity>0 && flight.item.opacity<1)
        tryCompare(flight,"active",false,1500)
        session.spaceMotion({userId:0,from:[0,0],to:[0,0],fromFloor:0,toFloor:2,kind:1})
        const ownFlight=child(view,"spaceFlyingSelf")
        verify(ownFlight.active)
        verify(ownFlight.item.opacity>0.9,"Own jump begins at its source floor opacity")
        tryCompare(ownFlight,"active",false,1500)
        tryCompare(view,"floorPosition",2,1000)
        session.spaceMotion({userId:0,from:[0,0],to:[0,0],fromFloor:2,toFloor:0,kind:0})
        verify(!session.spaceScene.avatars.avatarMoving)
        verify(ownFlight.active,"Teleport floor transfer also keeps its interpolated body separate")
        verify(ownFlight.item.opacity>0.9)
        tryCompare(ownFlight,"active",false,1500)
    }
    function test_ghostFloorFadesCompletedOcclusionOnce() {
        savedWindowSize=Qt.size(spaceTests.Window.window.width,spaceTests.Window.window.height)
        spaceTests.Window.window.width=1100
        spaceTests.Window.window.height=1100
        session.configureSpace(false)
        session.spaceGhostWallsFixture()
        const view=load("SpaceView",{scene:session.spaceScene,width:1000,height:1000},spaceTests.Window.contentItem)
        views.push(view)
        Qt.createQmlObject('import QtQuick; import driscord; Rectangle { anchors.fill: parent; color: Theme.bgDeepest; z: -1 }',view)
        wait(500);waitForRendering(view)
        const opaque=grabImage(view)
        const samples=[]
        const tiles=matchingChildren(view,"spaceGroundTile").filter(tile=>tile.modelData.floor===0)
        for (const tile of tiles) {
            for (let y=8;y<32+tile.modelData.thickness;y+=8) {
                for (let x=8;x<64;x+=8) {
                    const point=tile.mapToItem(view,x,y)
                    const px=Math.round(point.x),py=Math.round(point.y)
                    if (px<1 || py<1 || px>=view.width-1 || py>=view.height-1) continue
                    samples.push({cellX:tile.modelData.cellX,cellY:tile.modelData.cellY,x:x,y:y,
                        r:opaque.red(px,py),g:opaque.green(px,py),b:opaque.blue(px,py)})
                }
            }
        }
        verify(samples.length>100)
        session.spaceScene.canvas.viewedFloor=1
        tryCompare(view,"floorPosition",1,1000)
        waitForRendering(view)
        const ghost=grabImage(view)
        const background=Qt.color(Theme.bgDeepest)
        const rebuilt=matchingChildren(view,"spaceGroundTile").filter(tile=>tile.modelData.floor===0)
        for (const sample of samples) {
            const tile=rebuilt.find(tile=>tile.modelData.cellX===sample.cellX && tile.modelData.cellY===sample.cellY)
            const point=tile.mapToItem(view,sample.x,sample.y)
            const px=Math.round(point.x),py=Math.round(point.y)
            if (px<1 || py<1 || px>=view.width-1 || py>=view.height-1) continue
            for (const [channel,bg] of [["red",background.r],["green",background.g],["blue",background.b]]) {
                const key=channel.charAt(0)
                const expected=(sample[key]+bg*255)/2
                verify(Math.abs(ghost[channel](px,py)-expected)<4,
                    "Ghost floor must blend its completed image once: "+channel+" at "+px+","+py+" expected "+expected+" actual "+ghost[channel](px,py)+" cell "+sample.cellX+","+sample.cellY+" offset "+sample.x+","+sample.y)
            }
        }
    }
    function test_roomOverlayNamesUseRoomColor() {
        session.configureSpace(false)
        session.spaceRoomFixture()
        session.spacePresence([],0,0)
        const view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700,roomVoiceActive:true,voiceRoomId:1},spaceTests.Window.contentItem)
        views.push(view)
        child(view,"spaceToggleRooms").clicked()
        const current=matchingChildren(view,"spaceVoiceRoom").find(room=>room.modelData.current)
        verify(current)
        compare(child(current,"spaceVoiceRoomName").color,Qt.color("#5865f2"))
        session.spacePresence([],1,1)
        const quiet=matchingChildren(view,"spaceQuietRoomName").find(label=>label.visible)
        verify(quiet)
        compare(quiet.color,Qt.color("#5865f2"))
    }
    function test_floorViewTransferEasesAndGhostsAdjacentFloors() {
        session.configureSpace(true)
        session.spaceFloorsFixture(true)
        const view=load("SpaceView",{scene:session.spaceScene,width:850,height:650},spaceTests.Window.contentItem)
        views.push(view)
        const tiles=matchingChildren(view,"spaceGroundTile")
        compare(tiles.filter(tile=>tile.modelData.floor===0).length,16)
        const upper=tiles.find(tile=>tile.modelData.floor===1)
        const lower=tiles.find(tile=>tile.modelData.floor===-1)
        const floorLayers=matchingChildren(view,"spaceFloorLayer")
        compare(floorLayers.find(layer=>layer.level===1).opacity,0.5)
        compare(floorLayers.find(layer=>layer.level===-1).opacity,0.5)
        verify(floorLayers.find(layer=>layer.level===1).layer.enabled)
        compare(upper.opacity,1); compare(lower.opacity,1)
        const current=tiles.filter(tile=>tile.modelData.floor===0)
        const up=tiles.filter(tile=>tile.modelData.floor===1)
        const down=tiles.filter(tile=>tile.modelData.floor===-1)
        verify(Math.max(...up.map(tile=>tile.y+tile.height+tile.modelData.thickness)) < Math.min(...current.map(tile=>tile.y-96)))
        verify(Math.max(...current.map(tile=>tile.y+tile.height+tile.modelData.thickness)) < Math.min(...down.map(tile=>tile.y-96)))
        verify(matchingChildren(view,"spaceTileRoomBorder").length>0)
        session.spaceScene.canvas.viewedFloor=1
        verify(view.floorPosition<1,"Transfer must not snap to the target")
        wait(120)
        verify(view.floorPosition>0 && view.floorPosition<1,"Transfer passes through intermediate positions")
        tryCompare(view,"floorPosition",1,1000)
        const rebuilt=matchingChildren(view,"spaceGroundTile")
        const rebuiltLayers=matchingChildren(view,"spaceFloorLayer")
        compare(rebuiltLayers.find(layer=>layer.level===1).opacity,1)
        compare(rebuiltLayers.find(layer=>layer.level===0).opacity,0.5)
        compare(rebuiltLayers.find(layer=>layer.level===-1).opacity,0)
        compare(session.spaceScene.avatars.avatarFloor,0,"Viewing a floor does not teleport")
    }

    function test_roomBorderStaysBelowTheAvatar() {
        session.configureSpace(true)
        session.spaceFloorsFixture()
        const view=load("SpaceView",{scene:session.spaceScene,width:850,height:650},spaceTests.Window.contentItem)
        views.push(view)
        const avatar=child(view,"spaceAvatar")
        waitForRendering(view)
        const point=avatar.mapToItem(view,avatar.width/2,38)
        const before=grabImage(view)
        session.spaceScene.editor.editing=true
        session.spaceScene.editor.selectRoom(1)
        session.spaceScene.editor.removeRoom()
        waitForRendering(view)
        const after=grabImage(view)
        for (let dx=-1;dx<=1;++dx) {
            const x=Math.round(point.x)+dx, y=Math.round(point.y)
            compare(before.red(x,y),after.red(x,y),"Room border must not tint the avatar")
            compare(before.green(x,y),after.green(x,y))
            compare(before.blue(x,y),after.blue(x,y))
        }
    }

}
