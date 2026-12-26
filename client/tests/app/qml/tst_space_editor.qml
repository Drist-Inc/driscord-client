import QtQuick
import QtTest
import driscord
import driscord as App

UiTestCase {
    id:testCase
    name:"SpaceEditorTools"
    property var view:null
    property var savedWindowSize:null
    function cleanup() {session.spaceScene.editor.endStroke();if(view) view.destroy();view=null;if(savedWindowSize){Window.window.width=savedWindowSize.width;Window.window.height=savedWindowSize.height;savedWindowSize=null;}}
    function fixture() {
        session.configureSpace(true)
        session.spaceScene.editor.editing=true
        view=load("SpaceEditor",{scene:session.spaceScene,width:1100,height:700},Window.contentItem)
    }
    function tile(x,y) {return session.spaceScene.canvas.tiles.find(t=>t.cellX===x && t.cellY===y && t.floor===0);}
    function descendants(item,name) {
        let result=[];
        if(item.objectName===name) result.push(item);
        for(const child of item.children ?? []) result=result.concat(descendants(child,name));
        return result;
    }
    function test_floorControlRemainsAvailableInEveryEditorSection() {
        fixture();session.spaceFloorsFixture(true);session.spaceScene.editor.editing=true
        const scene=session.spaceScene
        const floorPicker=child(view,"spaceFloorSelector")
        const avatarFloor=scene.avatars.avatarFloor
        for(let section=0;section<5;++section) {
            child(view,"spaceEditorSection"+section).clicked()
            verify(floorPicker.visible,"Floor picker remains visible in editor section "+section)
            floorPicker.activated(scene.canvas.floors.indexOf(1))
            compare(scene.canvas.viewedFloor,1)
            compare(scene.avatars.avatarFloor,avatarFloor,"Changing viewed floor does not move the avatar")
            floorPicker.activated(scene.canvas.floors.indexOf(0))
            compare(scene.canvas.viewedFloor,0)
        }
        scene.editor.editing=false
        scene.editor.startRoomEditing()
        verify(floorPicker.visible,"Floor picker stays visible in Rooms too")
    }
    function test_toolbarReservesMembersToggle_data() {
        return [
            {tag:"narrow", width:480},
            {tag:"medium", width:680},
            {tag:"wide", width:1100}
        ];
    }
    function test_toolbarReservesMembersToggle(data) {
        fixture()
        session.spaceScene.editor.editing=false
        view.width=data.width
        view.headerInset=Theme.controlHeightCompact+Theme.space16
        waitForRendering(view)
        const toolbar=child(view,"spaceToolbar")
        const zoom=child(view,"spaceZoomControls")
        const right=view.width-(view.compactLayout ? Theme.space4 : Theme.space8)-view.headerInset
        verify(toolbar.mapToItem(view,toolbar.width,0).x<=right+1)
        verify(zoom.mapToItem(view,0,0).y>=toolbar.mapToItem(view,0,toolbar.height).y,"Zoom controls stay below the header row reserved for the members toggle")
        verify(zoom.mapToItem(view,zoom.width,0).x<=view.width+1,"Zoom controls stay inside the map width")
        verify(child(view,view.compactLayout ? "spaceCompactFloor" : "spaceFloorSelector").visible)
        view.headerInset=0
        tryVerify(() => toolbar.mapToItem(view,toolbar.width,0).x>right)
    }
    function test_objectPlacementAndPropertiesHaveSeparateTools() {
        fixture()
        const scene=session.spaceScene
        scene.editor.selectObject(1)
        const card=child(view,"spaceMainObjectCard")
        verify(card.visible)
        compare(card.objectId,1)
        const order = child(card,"spaceObjectDrawPriority")
        order.activated(order.model.findIndex(item => item.value === App.SpaceEditSession.DrawInFront))
        compare(scene.editor.selectedObject.drawPriority,App.SpaceEditSession.DrawInFront)
        order.activated(order.model.findIndex(item => item.value === App.SpaceEditSession.AutomaticDrawOrder))
        compare(scene.editor.selectedObject.drawPriority,App.SpaceEditSession.AutomaticDrawOrder)
        const move=child(card,"spaceMoveObjectTool")
        verify(move.visible)
        compare(move.parent,child(card,"rotateSpaceObject").parent)
        move.clicked()
        compare(scene.editor.tool,App.SpaceEditSession.MoveObject)
        waitForRendering(view)
        const tools=child(view,"spaceObjectTools")
        const palettes=descendants(view,"spaceObjectSwatch")
        verify(palettes.length>0)
        verify(palettes[0].mapToItem(view,0,0).y < tools.mapToItem(view,0,0).y)
        verify(tools.mapToItem(view,0,0).y < card.mapToItem(view,0,0).y)
        child(view,"spaceDeleteObjectTool").clicked()
        compare(scene.editor.tool,App.SpaceEditSession.DeleteObject)
        child(view,"spaceSelectObjectTool").clicked()
        compare(scene.editor.tool,App.SpaceEditSession.SelectObject)
        palettes[1].clicked()
        compare(scene.editor.tool,palettes[1].modelData.tool)
        scene.editor.click(Qt.point(0,16))
        verify(scene.editor.selectedObject.id>1)
        compare(card.objectId,scene.editor.selectedObject.id)
        verify(card.visible)
    }
    function test_wallToolAndVisibilityControls() {
        fixture()
        const scene = session.spaceScene
        const previousMode = scene.canvas.wallMode
        scene.canvas.wallMode = App.SpaceCanvas.ShowAllWalls
        child(view,"spaceEditorSection4").clicked()
        compare(scene.editor.tool,App.SpaceEditSession.DrawWalls)
        verify(scene.editor.strokeTool)
        const edge = Qt.point(-16,123)
        scene.editor.click(edge)
        compare(scene.canvas.wallSurfaces.length,1)
        const visibility = child(view,"spaceWallVisibility")
        visibility.clicked()
        compare(scene.canvas.wallMode,App.SpaceCanvas.CutawayWalls)
        visibility.clicked()
        compare(scene.canvas.wallMode,App.SpaceCanvas.ShowLowWalls)
        child(view,"spaceWallToolErase").clicked()
        compare(scene.editor.tool,App.SpaceEditSession.EraseWalls)
        scene.editor.click(edge)
        compare(scene.canvas.wallSurfaces.length,0)
        scene.canvas.wallMode = previousMode
    }
    function test_roomPickerWheelAndControlWheelZoom() {
        savedWindowSize={width:Window.window.width,height:Window.window.height}
        Window.window.width=1200;Window.window.height=800
        fixture();session.spaceRoomFixture();session.spaceScene.editor.startRoomEditing();session.spaceScene.editor.selectRoom(1)
        const picker=child(view,"spaceRoomsPicker")
        const map=child(view,"spaceView")
        waitForRendering(view)
        mouseWheel(picker,picker.width/2,picker.height/2,0,-120)
        tryCompare(session.spaceScene.editor, "selectedRoom",2)
        const before=map.zoom
        mouseWheel(picker,picker.width/2,picker.height/2,0,120,Qt.NoButton,Qt.ControlModifier)
        tryVerify(() => map.zoom>before)
        compare(session.spaceScene.editor.selectedRoom,2)
        const mapZoom=map.zoom
        mouseWheel(map,map.width*0.6,map.height*0.6,0,120,Qt.NoButton,Qt.ControlModifier)
        tryVerify(() => map.zoom>mapZoom)
        verify(Math.abs(map.zoom-mapZoom*1.1)<0.001)
        session.spaceScene.editor.selectRoom(0)
        compare(picker.currentIndex,-1)
        compare(picker.contentItem.text,"Not selected")
        compare(picker.contentItem.color,Theme.textMuted)
    }
    function test_exitConfirmsOnlyUnsavedChanges() {
        fixture()
        const scene=session.spaceScene
        const exit=child(view,"editSpaceButton")
        const save=child(view,"saveSpaceDocument")
        verify(!save.enabled)
        const dialog=child(view,"discardSpaceChangesDialog")
        exit.clicked()
        verify(!scene.editor.editing)
        verify(!dialog.visible)
        exit.clicked()
        verify(scene.editor.editing)
        scene.editor.tool=App.SpaceEditSession.RaiseGround
        scene.editor.click(Qt.point(0,16))
        verify(scene.editor.unsavedChanges)
        verify(save.enabled)
        const edited=tile(0,0).elevation
        exit.clicked()
        tryCompare(dialog,"visible",true)
        verify(scene.editor.editing)
        dialog.reject()
        verify(scene.editor.editing)
        compare(tile(0,0).elevation,edited)
        exit.clicked()
        dialog.accept()
        verify(!scene.editor.editing)
        compare(tile(0,0).elevation,0)
        verify(!save.enabled)
    }
    function test_customRoomColorIsStagedAndAppliedAsOneUndoStep() {
        fixture()
        session.spaceRoomFixture()
        const scene=session.spaceScene
        scene.editor.editing=true
        scene.editor.tool=App.SpaceEditSession.SelectRoom
        scene.editor.selectRoom(1)
        const initial=scene.editor.roomColor
        child(view,"spaceCustomRoomColor").clicked()
        const dialog=child(view,"spaceRoomColorDialog")
        tryCompare(dialog,"visible",true)
        tryCompare(dialog,"opened",true)
        compare(dialog.pickedColor.toString(),initial.toString())
        const slider=child(view,"spaceRoomFillOpacity")
        compare(slider.value,20)
        const historyBefore=scene.editor.canUndo
        dialog.accept()
        tryCompare(dialog,"visible",false)
        compare(scene.editor.canUndo,historyBefore,"Applying the preselected color is a no-op")
        child(view,"spaceCustomRoomColor").clicked()
        tryCompare(dialog,"opened",true)
        dialog.hue=0.37
        dialog.saturation=0.62
        dialog.brightness=0.81
        slider.value=73
        compare(scene.editor.roomFillOpacity,73)
        compare(scene.editor.roomColor.toString(),dialog.pickedColor.toString())
        compare(scene.editor.canUndo,historyBefore,"Live preview must not create history")
        dialog.reject()
        tryCompare(dialog,"visible",false)
        compare(scene.editor.roomColor,initial)
        child(view,"spaceCustomRoomColor").clicked()
        tryCompare(dialog,"opened",true)
        compare(slider.value,20)
        compare(dialog.pickedColor.toString(),initial.toString())
        dialog.hue=0.37
        dialog.saturation=0.62
        dialog.brightness=0.81
        slider.value=73
        const picked=dialog.pickedColor
        verify(child(view,"spaceCustomRoomColor").visible)
        dialog.accept()
        compare(scene.editor.roomFillOpacity,73)
        compare(scene.editor.roomColor.toString(),picked.toString())
        scene.editor.undoEdit()
        compare(scene.editor.roomFillOpacity,20)
        compare(scene.editor.roomColor,initial)
        scene.editor.redoEdit()
        compare(scene.editor.roomFillOpacity,73)
        compare(scene.editor.roomColor.toString(),picked.toString())
    }
    function test_colorTriangleVerticesAndKeyboard() {
        fixture()
        session.spaceScene.editor.tool=App.SpaceEditSession.DrawRoom
        child(view,"spaceCustomRoomColor").clicked()
        const dialog=child(view,"spaceRoomColorDialog")
        tryCompare(dialog,"visible",true)
        const triangle=child(view,"spaceRoomColorTriangle")
        triangle.choose(triangle.width/2,0)
        compare(dialog.saturation,1)
        compare(dialog.brightness,1)
        triangle.choose(0,triangle.height)
        compare(dialog.saturation,0)
        compare(dialog.brightness,1)
        triangle.choose(triangle.width,triangle.height)
        compare(dialog.brightness,0)
        triangle.forceActiveFocus()
        keyClick(Qt.Key_Up)
        verify(dialog.brightness>0)
        const hue=child(view,"spaceRoomColorHue")
        hue.value=0.52
        hue.moved()
        fuzzyCompare(dialog.hue,0.52,0.001)
        child(view,"spaceRoomFillOpacity").value=0
        dialog.accept()
        compare(session.spaceScene.editor.roomFillOpacity,0)
        child(view,"spaceCustomRoomColor").clicked()
        child(view,"spaceRoomFillOpacity").value=100
        dialog.accept()
        compare(session.spaceScene.editor.roomFillOpacity,100)
    }
    function test_groundCategoriesFilterWithoutChangingBrushAndKeepErase() {
        fixture()
        session.spaceScene.editor.tool=App.SpaceEditSession.PaintGrass
        const picker=child(view,"spaceGroundCategory")
        compare(picker.model.map(item=>item.id).join(","),",nature,surfaces,neon")
        const choose=id=>picker.activated(picker.model.findIndex(item=>item.id===id))
        choose("nature")
        let cards=descendants(view,"spaceMaterialSwatch")
        compare(cards.length,2)
        verify(cards.every(card=>card.modelData.category==="nature"))
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.PaintGrass)
        cards.find(card=>card.modelData.material===3).clicked()
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.PaintNaturalStone)
        choose("surfaces")
        compare(session.spaceScene.editor.tool,16,"Browsing must not change the active brush")
        compare(descendants(view,"spaceMaterialSwatch").length,2)
        child(view,"spaceEraseSwatch").clicked()
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.EraseGround)
        choose("neon")
        cards=descendants(view,"spaceMaterialSwatch")
        verify(cards.every(card=>card.modelData.category==="neon"))
        compare(descendants(view,"spaceEraseSwatch").length,1)
        choose("")
        compare(descendants(view,"spaceMaterialSwatch").length,6)
        verify(!session.spaceScene.editor.canUndo)
    }
    function test_objectCategoriesKeepSlotOnlyItemsOutOfFloorPalette() {
        fixture()
        const picker=child(view,"spaceObjectCategory")
        const choose=id=>{
            picker.clicked()
            const branch=child(view,"spaceObjectBranch_"+id)
            verify(branch.visible)
            const count=branch.modelData.items.length
            branch.clicked()
            compare(descendants(view,"spaceObjectSwatch").length,count)
        }
        compare(descendants(view,"spaceObjectSwatch").length,4)
        waitForRendering(view)
        const cardWidth=descendants(view,"spaceObjectSwatch")[0].width
        verify(cardWidth>=64 && cardWidth<=100,"Object previews stay readable and compact")
        choose("furniture")
        let cards=descendants(view,"spaceObjectSwatch")
        compare(cards.length,2)
        cards.find(card=>card.modelData.asset===1).clicked()
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.PlaceChair)
        choose("decorations")
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.PlaceChair)
        cards=descendants(view,"spaceObjectSwatch")
        compare(cards.length,1)
        compare(cards[0].modelData.asset,3)
        waitForRendering(view)
        verify(Math.abs(cards[0].width-cardWidth)<1,"A filtered card keeps the three-column scale")
        cards[0].clicked()
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.PlacePlanter)
        choose("functional")
        cards=descendants(view,"spaceObjectSwatch")
        compare(cards.length,1)
        compare(cards[0].modelData.asset,5)
        cards[0].clicked()
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.PlaceMonitor)
        choose("")
        const search=child(view,"spaceObjectSearch")
        search.text="no such item"
        compare(descendants(view,"spaceObjectSwatch").length,0)
        search.clear()
        compare(descendants(view,"spaceObjectSwatch").length,4)
        verify(!session.spaceScene.editor.canUndo)
    }
    function test_materialSwatchesAndOptionsFollowTool() {
        fixture()
        session.spaceScene.editor.tool=App.SpaceEditSession.PaintNeonPink
        compare(child(view,"spaceEditor").currentIndex,2)
        const swatches=descendants(view,"spaceMaterialSwatch")
        compare(swatches.length,6)
        waitForRendering(view)
        for(const swatch of swatches) {
            const picture=child(swatch,"spaceMaterialPreview")
            tryCompare(picture,"status",Image.Ready)
        }
        session.spaceScene.editor.brushSize=4
        compare(child(view,"spaceBrushSize").value,4)
        session.spaceScene.editor.tool=App.SpaceEditSession.LevelGround
        verify(child(view,"spaceGroundLevel").visible)
        session.spaceScene.editor.groundLevel=-2
        compare(child(view,"spaceGroundLevel").value,-2)
    }
    function test_mapTabShowsAutomaticFloorSize() {
        fixture()
        session.spaceScene.editor.tool=App.SpaceEditSession.PaintGrass
        child(view,"spaceEditorSection3").clicked()
        compare(child(view,"spaceEditor").currentIndex,2)
        verify(child(view,"spaceFloorSize").visible)
        compare(session.spaceScene.editor.tool,App.SpaceEditSession.Teleport)
    }
    function test_floorBoundsUseOneSafeValidationRule() {
        fixture()
        const editor=session.spaceScene.editor
        editor.previewBounds(-1025,0,1,1)
        verify(!editor.boundsValid)
        compare(editor.boundsPreview.length,0)
        editor.previewBounds(0,0,257,4)
        verify(!editor.boundsValid)
        compare(editor.boundsPreview.length,0)
        editor.previewBounds(-1024,-1024,-960,-960)
        verify(!editor.boundsValid,"a resize cannot make the combined drawable area exceed its limit")
        compare(editor.boundsPreview.length,0)
        editor.previewBounds(-1,-1,9,9)
        verify(editor.boundsValid)
        verify(editor.boundsPreview.length>0)
        editor.cancelBounds()
        verify(!editor.boundsPending)
    }
    function test_dragPaintIsOneUndoAndDoesNotPan() {
        fixture()
        session.spaceScene.editor.tool=App.SpaceEditSession.PaintNeonPink
        session.spaceScene.editor.brushSize=1
        const canvas=child(view,"spaceView"),map=child(view,"spaceMapLayer"),origin=child(view,"spaceOrigin")
        const before=tile(0,0).source
        waitForRendering(view)
        const a=origin.mapToItem(map,0,16),b=origin.mapToItem(map,-96,64)
        mousePress(map,a.x,a.y)
        mouseMove(map,b.x,b.y,60)
        mouseRelease(map,b.x,b.y)
        verify(tile(0,0).source!==before)
        verify(tile(0,1).source!==before)
        compare(canvas.panX,0);compare(canvas.panY,0)
        verify(session.spaceScene.editor.canUndo)
        mouseClick(child(view,"spaceUndoEdit"))
        compare(tile(0,0).source,before)
        verify(!session.spaceScene.editor.canUndo)
        verify(session.spaceScene.editor.canRedo)
        mouseClick(child(view,"spaceRedoEdit"))
        verify(tile(0,0).source!==before)
    }
    function test_keyboardUndoRedoAndEmptyExpansion() {
        fixture()
        const scene=session.spaceScene
        const map=child(view,"spaceView")
        const before=tile(0,0).source
        scene.editor.tool=App.SpaceEditSession.PaintNeonPink
        scene.editor.brushSize=1
        scene.editor.beginStroke(Qt.point(0,16));scene.editor.endStroke()
        verify(scene.editor.canUndo)
        map.forceActiveFocus()
        keyClick(Qt.Key_Z,Qt.ControlModifier)
        tryCompare(scene.editor, "canUndo",false)
        compare(tile(0,0).source,before)
        keySequence(StandardKey.Redo)
        tryCompare(scene.editor, "canUndo",true)
        scene.editor.beginStroke(Qt.point(-64,-16))
        scene.editor.endStroke()
        compare(scene.editor.mapLeft,-2)
        verify(tile(-2,0).active)
        verify(!tile(-1,0)?.active)
        map.forceActiveFocus()
        keyClick(Qt.Key_Z,Qt.ControlModifier)
        tryCompare(scene.editor, "mapLeft",0)
        compare(scene.editor.mapTop,0)
    }
    function test_brushAllowsMiddleDragAndArrowPanWithoutEdits() {
        fixture()
        const scene=session.spaceScene
        scene.editor.tool=App.SpaceEditSession.PaintNeonPink
        const canvas=child(view,"spaceView")
        waitForRendering(view)
        const source=tile(0,0).source
        const avatar=scene.avatars.avatarPosition
        const pan=child(view,"spaceMiddlePan")
        mousePress(pan,pan.width/2,pan.height/2,Qt.MiddleButton)
        mouseMove(pan,pan.width/2+64,pan.height/2+32,40)
        mouseRelease(pan,pan.width/2+64,pan.height/2+32,Qt.MiddleButton)
        compare(canvas.panX,64)
        compare(canvas.panY,32)
        keyClick(Qt.Key_Left)
        compare(canvas.panX,96)
        keyClick(Qt.Key_Right)
        compare(canvas.panX,64)
        keyClick(Qt.Key_Up,Qt.ShiftModifier)
        compare(canvas.panY,128)
        keyClick(Qt.Key_Down)
        compare(canvas.panY,96)
        compare(scene.editor.tool,App.SpaceEditSession.PaintNeonPink)
        compare(tile(0,0).source,source)
        compare(scene.avatars.avatarPosition,avatar)
        verify(!scene.editor.canUndo)
        // Panning works on empty canvas and when the map fits the viewport too.
        mousePress(pan,10,10,Qt.MiddleButton)
        mouseMove(pan,30,40,40)
        mouseRelease(pan,30,40,Qt.MiddleButton)
        compare(canvas.panX,84)
        compare(canvas.panY,126)
        // Editor text fields retain ordinary arrow-key handling.
        scene.editor.tool=App.SpaceEditSession.SelectRoom
        const name=child(view,"spaceRoomName")
        name.forceActiveFocus()
        keyClick(Qt.Key_Left)
        compare(canvas.panX,84)
    }
    function test_groundGuidesFollowSectionAndRestoreTheSelectedBrush() {
        fixture()
        const scene=session.spaceScene
        scene.editor.tool=App.SpaceEditSession.EraseGround
        scene.editor.click(Qt.point(0,16))
        compare(tile(0,0).active,false)
        const section=index=>child(view,"spaceEditorSection"+index)
        for(let i=0;i<3;++i) {
            mouseClick(section(0))
            compare(scene.editor.tool,App.SpaceEditSession.SelectObject)
            verify(!tile(0,0))
            scene.editor.brushSize=i+1
            compare(child(view,"spaceEditor").currentIndex,0)
            mouseClick(section(1))
            compare(scene.editor.tool,App.SpaceEditSession.EraseGround)
            compare(tile(0,0).active,false)
        }
        mouseClick(section(3))
        compare(scene.editor.tool,App.SpaceEditSession.Teleport)
        verify(!tile(0,0))
        verify(child(view,"spaceLayoutFloorSelector").visible)
        verify(child(view,"spaceFloorSelector").visible)
        mouseClick(section(0));mouseClick(section(3))
        compare(view.groundPage,2)
        mouseClick(section(1))
        compare(scene.editor.tool,App.SpaceEditSession.EraseGround)
        verify(child(view,"spaceEraseSwatch").visible)
        verify(!child(view,"spaceEffectBrushLevel").visible)
        mouseClick(section(2))
        verify(!child(view,"spaceEraseSwatch").visible)
        verify(child(view,"spaceEffectBrushLevel").visible)
        child(view,"spaceEffectBrushLevel").clicked()
        compare(scene.editor.tool,App.SpaceEditSession.LevelGround)
        verify(child(view,"spaceGroundLevel").visible)
        mouseClick(section(0));mouseClick(section(1));mouseClick(section(2))
        compare(scene.editor.tool,App.SpaceEditSession.LevelGround)
        verify(section(2).selected)
        compare(child(view,"spaceEffectsCategory").visible,scene.editor.canEditStyles)
        child(view,"spaceEffectBrushLower").clicked();compare(scene.editor.tool,App.SpaceEditSession.LowerGround)
        child(view,"spaceEffectBrushRaise").clicked();compare(scene.editor.tool,App.SpaceEditSession.RaiseGround)
    }
    function test_toolCategoryRestoresHeightBrushAndKeepsSelectionInAllTools() {
        session.configureSpace(true)
        const edit=session.spaceScene.editor
        edit.editing=true
        edit.tool=App.SpaceEditSession.LevelGround
        view=load("SpaceEffectsPalette",{editSession:edit,stylesAvailable:true,heightTool:edit.tool,width:276},Window.contentItem)
        const category=child(view,"spaceEffectsCategory")
        const level=child(view,"spaceEffectBrushLevel"),style=child(view,"spaceEffectBrushStyle")
        verify(level.visible && style.visible)
        style.clicked()
        compare(edit.tool,App.SpaceEditSession.PaintStyle)
        category.activated(1)
        compare(edit.tool,App.SpaceEditSession.LevelGround)
        verify(level.visible && !style.visible)
        category.activated(2)
        compare(edit.tool,App.SpaceEditSession.PaintStyle)
        verify(!level.visible && !style.visible)
        category.activated(0)
        compare(edit.tool,App.SpaceEditSession.PaintStyle)
        verify(level.visible && style.visible)
    }
    function test_roomsHaveIndependentEntryPointAndDiscardConfirmation() {
        fixture()
        session.spaceRoomFixture()
        session.setSpacePermissions(false,true)
        const scene=session.spaceScene
        verify(!child(view,"editSpaceButton").visible)
        const rooms=child(view,"manageSpaceRoomsButton")
        verify(rooms.visible)
        rooms.clicked()
        verify(scene.editor.roomEditing)
        verify(scene.editor.editing)
        compare(child(view,"spaceEditor").currentIndex,1)
        verify(!child(view,"spaceEditorSection0").visible)
        verify(child(view,"spaceFloorSelector").visible)
        verify(!child(view,"spaceLayoutFloorSelector").visible)
        scene.editor.selectRoom(1)
        scene.editor.roomFillOpacity=65
        rooms.clicked()
        const dialog=child(view,"discardSpaceChangesDialog")
        tryCompare(dialog,"visible",true)
        dialog.reject()
        verify(scene.editor.roomEditing)
        compare(scene.editor.roomFillOpacity,65)
        rooms.clicked();dialog.accept()
        verify(!scene.editor.editing)
        verify(!scene.editor.roomEditing)
        scene.editor.selectRoom(1);compare(scene.editor.roomFillOpacity,20)
        session.setSpacePermissions(true,false)
        verify(!rooms.visible)
        verify(child(view,"editSpaceButton").visible)
        child(view,"editSpaceButton").clicked()
        compare(child(view,"spaceEditor").currentIndex,0)
        scene.editor.editing=false
        session.setSpacePermissions(true,true)
        rooms.clicked()
        verify(scene.editor.roomEditing)
        rooms.clicked() // Clean exit must reset the inspector too.
        verify(!scene.editor.editing)
        child(view,"editSpaceButton").clicked()
        compare(child(view,"spaceEditor").currentIndex,0)
    }
    function test_roomCreationHasItsOwnSaveCancelForm() {
        fixture();session.spaceRoomFixture()
        const scene=session.spaceScene
        scene.editor.editing=false
        child(view,"manageSpaceRoomsButton").clicked()
        scene.editor.selectRoom(1)
        const count=scene.editor.rooms.length
        child(view,"spaceAddRoom").clicked()
        compare(scene.editor.tool,App.SpaceEditSession.DrawRoom)
        verify(!child(view,"spaceRoomsPicker").visible)
        verify(!child(view,"spaceAddRoom").visible)
        verify(child(view,"spaceCreateRoomSave").visible)
        const corners=[Qt.point(5,0),Qt.point(7,0),Qt.point(7,2),Qt.point(5,2)]
        for(const c of corners) scene.editor.click(scene.canvas.projectVertex(c))
        scene.editor.click(scene.canvas.projectVertex(corners[0]))
        compare(scene.editor.rooms.length,count,"Outlining must not create the room before Save")
        child(view,"spaceCreateRoomCancel").clicked()
        compare(scene.editor.selectedRoom,1)
        compare(scene.editor.rooms.length,count)
        verify(child(view,"spaceRoomsPicker").visible)
        child(view,"spaceAddRoom").clicked()
        for(const c of corners) scene.editor.click(scene.canvas.projectVertex(c))
        scene.editor.roomName="Corner room"
        scene.editor.roomVoice=true
        scene.editor.roomColor="#123456"
        const custom=child(view,"spaceCustomRoomColor")
        compare(custom.background.color,scene.editor.roomColor)
        compare(custom.background.border.width,3)
        child(view,"spaceCreateRoomSave").clicked()
        compare(scene.editor.rooms.length,count+1)
        verify(scene.editor.selectedRoom>3)
        compare(scene.editor.roomName,"Corner room")
        verify(scene.editor.roomVoice)
        verify(child(view,"spaceRoomsPicker").visible)
        verify(!child(view,"spaceCreateRoomSave").visible)
    }
}
