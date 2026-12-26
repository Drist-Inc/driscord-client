pragma ComponentBehavior: Bound
import QtQuick
import QtQuick as Quick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord

UiTestCase {
    id: testCase
    name: "Ui"

    Component {
        id: verticalListFixture

        ListView {
            id: list
            width: 280
            height: 200
            model: 80
            spacing: 0
            boundsBehavior: Flickable.DragAndOvershootBounds
            ScrollBar.vertical: DiscordScrollBar { objectName: "fixtureVerticalScrollBar" }

            delegate: Rectangle {
                required property int index
                width: list.width
                height: 80
            }
        }
    }

    Component {
        id: variableHeightListFixture

        ListView {
            id: list
            width: 280
            height: 240
            model: 40
            cacheBuffer: 0
            clip: true
            DiscordListScrollBar { view: list; objectName: "variableHeightScrollBar" }

            delegate: Rectangle {
                required property int index
                width: list.width
                height: index < 20 ? 24 : 160
            }
        }
    }

    Component {
        id: scrollViewFixture

        ScrollView {
            id: scroll
            width: 280
            height: 200
            clip: true
            contentWidth: availableWidth
            ScrollBar.vertical: DiscordScrollBar {}

            ColumnLayout {
                id: contentColumn
                objectName: "scrollContentColumn"
                width: scroll.width
                spacing: 0

                Repeater {
                    model: 80

                    delegate: Rectangle {
                        required property int index
                        Layout.fillWidth: true
                        Layout.preferredHeight: 80
                        Layout.minimumHeight: 80
                        Layout.maximumHeight: 80
                    }
                }
            }
        }
    }

    Component {
        id: nestedScrollViewFixture

        ScrollView {
            id: outerScroll
            width: 360
            height: 320
            contentHeight: outerContent.implicitHeight
            ScrollBar.vertical: DiscordScrollBar {}

            Column {
                id: outerContent
                width: outerScroll.width

                Rectangle {
                    width: outerScroll.width
                    height: 240
                }

                ListView {
                    id: innerList
                    objectName: "innerScrollList"
                    width: outerScroll.width
                    height: 180
                    model: 40
                    spacing: 0
                    boundsBehavior: Flickable.DragAndOvershootBounds
                    ScrollBar.vertical: DiscordScrollBar {}

                    delegate: Rectangle {
                        required property int index
                        width: innerList.width
                        height: 40
                    }
                }

                Rectangle {
                    width: outerScroll.width
                    height: 600
                }
            }
        }
    }

    Component {
        id: horizontalListFixture

        ListView {
            id: list
            width: 280
            height: 200
            model: 80
            spacing: 0
            orientation: ListView.Horizontal
            boundsBehavior: Flickable.DragAndOvershootBounds
            ScrollBar.horizontal: DiscordScrollBar {}

            delegate: Rectangle {
                required property int index
                width: 80
                height: list.height
            }
        }
    }

    function wheelDeltaForNineLines() {
        return Math.round(120 * 9 / Quick.Application.styleHints.wheelScrollLines);
    }

    function wheelFlickable(item) {
        const startY = item.contentY;
        mouseWheel(item, item.width / 2, item.height / 2, 0, -wheelDeltaForNineLines());
        tryVerify(() => item.moving && Math.abs(item.contentY - startY) > 1,
                  2000, "a one-notch wheel event starts moving the target");
        tryVerify(() => !item.moving, 4000, "the wheel movement settles");
        fuzzyCompare(Math.abs(item.contentY - startY), 216, 2);
    }

    function verifyWheelOvershootStaysSmallAtBound(item, direction, label) {
        const minY = item.originY - item.topMargin;
        const maxY = item.originY + item.contentHeight - item.height + item.bottomMargin;
        const stockDeceleration = item.flickDeceleration;
        item.contentY = direction > 0 ? minY + 40 : maxY - 40;
        wait(100);
        const startY = item.contentY;
        mouseWheel(item, item.width / 2, item.height / 2, 0, direction * 12000);
        tryVerify(() => item.moving && Math.abs(item.contentY - startY) > 1,
                  2000, label + " starts a large wheel motion near the edge");

        let maxOvershoot = 0;
        let stableFrames = 0;
        let previousY = item.contentY;
        const settleStart = Date.now();
        while (stableFrames < 8 && Date.now() - settleStart < 4000) {
            wait(16);
            const currentY = item.contentY;
            const overshoot = direction > 0 ? minY - currentY : currentY - maxY;
            maxOvershoot = Math.max(maxOvershoot, overshoot);
            stableFrames = Math.abs(currentY - previousY) < 0.1 ? stableFrames + 1 : 0;
            previousY = currentY;
        }

        verify(maxOvershoot < 40, label + " overshoot was " + maxOvershoot + "px");
        verify(item.contentY >= minY - 1 && item.contentY <= maxY + 1,
               label + " settles inside the list bounds");
        tryVerify(() => !item.moving, 4000, label + " stops moving at the edge");

        const scrollbar = child(item, "fixtureVerticalScrollBar");
        compare(scrollbar.wheelDriving, false, label + " clears wheel-driving state when settled");
        fuzzyCompare(item.flickDeceleration, stockDeceleration, 0.1);

        const boundY = direction > 0 ? minY : maxY;
        item.contentY = boundY;
        wait(50);
        mouseWheel(item, item.width / 2, item.height / 2, 0, direction * 120);
        tryVerify(() => !item.moving && !scrollbar.wheelDriving, 4000,
                  label + " clears wheel-driving state when a wheel arrives at the bound");
        fuzzyCompare(item.contentY, boundY, 1);
        fuzzyCompare(item.flickDeceleration, stockDeceleration, 0.1);
    }

    function test_avatarColourIsTheNamesPaletteColour() {
        verify(Qt.colorEqual(Theme.hashColor("", Theme.brand, avatarTint), Theme.brand))
        const box = load("AvatarBox", { displayName: "Carol" })
        verify(Qt.colorEqual(box.children[0].color, Theme.avatarPalette[3]), String(box.children[0].color))
        box.destroy()
    }

    function test_anAnimatedAvatarPlaysItsReelWhileSpeakingAndHoldsTheFrame() {
        // Any image that loads stands in for the picture and the reel.
        const image = "qrc:/icons/volume.svg"
        const box = load("AvatarBox", { displayName: "Carol", avatarUrl: image }, testCase.Window.contentItem)
        compare(box.reel, null)
        compare(box.pictureUrl, image)
        box.speaking = true
        compare(box.reelWanted, false)
        box.speaking = false

        box.avatarUrl = image + "#reel=4,30," + image
        compare(box.pictureUrl, image)
        compare(box.reel.frames, 4)
        compare(box.reel.fps, 30)
        compare(box.reel.url, image)
        const reel = child(box, "avatarReel")
        // Nothing is fetched until the user speaks.
        compare(box.reelWanted, false)
        compare(reel.ready, false)
        wait(120)
        compare(box.reelFrame, 0)

        box.speaking = true
        tryCompare(reel, "ready", true)
        tryVerify(() => box.reelFrame > 0)
        tryVerify(() => box.reelFrame === 0) // wraps after the last frame
        tryVerify(() => box.reelFrame === 2)
        box.speaking = false
        const held = box.reelFrame
        wait(150)
        compare(box.reelFrame, held)
        compare(reel.ready, true)

        // A malformed reel is no reel; a new picture starts from its first frame.
        box.avatarUrl = image + "#reel=1,30," + image
        compare(box.reel, null)
        compare(box.reelFrame, 0)
        compare(box.reelWanted, false)
        box.destroy()
    }

    function test_avatarReelPausesWhenWindowMinimizedOrHidden() {
        const image = "qrc:/icons/mic.svg"
        const win = Qt.createQmlObject(
            'import QtQuick; import QtQuick.Window; Window { width: 200; height: 200; visible: true }',
            testCase
        )
        const box = load("AvatarBox", {
            displayName: "Carol",
            avatarUrl: image + "#reel=4,30," + image,
            speaking: true
        }, win.contentItem)
        try {
            const reel = child(box, "avatarReel")
            tryCompare(reel, "ready", true)
            tryVerify(() => box.reelFrame > 0)

            win.visibility = Window.Minimized
            wait(50)
            const minimizedFrame = box.reelFrame
            wait(150)
            compare(box.reelFrame, minimizedFrame)

            win.visibility = Window.Windowed
            tryVerify(() => box.reelFrame !== minimizedFrame)

            win.visible = false
            wait(50)
            const hiddenFrame = box.reelFrame
            wait(150)
            compare(box.reelFrame, hiddenFrame)

            win.visible = true
            tryVerify(() => box.reelFrame !== hiddenFrame)
        } finally {
            box.destroy()
            win.destroy()
        }
    }

    function test_avatarStatusShowsOnlineAndOffline() {
        const box = load("AvatarBox", { displayName: "Carol" }, testCase.Window.contentItem)
        const status = child(box, "avatarStatusIndicator")
        compare(status.visible, false)
        box.status = "online"
        compare(status.visible, true)
        verify(Qt.colorEqual(status.color, Theme.green))
        box.status = "offline"
        verify(Qt.colorEqual(status.color, Theme.textMuted))
        box.status = "invisible"
        verify(Qt.colorEqual(status.color, Theme.textMuted))
        box.status = "unknown"
        compare(status.visible, false)
        box.destroy()
    }

    function test_discordSliderReservesRoomForItsHandle() {
        const slider = load("DiscordSlider", { width: 200 })
        verify(slider.implicitHeight >= 16 + slider.topPadding + slider.bottomPadding,
               "implicit height " + slider.implicitHeight)
        verify(slider.handle.y >= 0)
        verify(slider.handle.y + slider.handle.height <= slider.height)
        slider.destroy()
    }

    function test_neutralFillAndSecondaryTabsKeepTheirGeometryOnFocus() {
        const avatar = load("DiscordButton", {
            objectName: "serverAvatarButton",
            text: "Change avatar",
            variant: "neutral",
            width: 160,
            height: Theme.controlHeight
        }, testCase.Window.contentItem)
        const avatarBackground = avatar.background
        const avatarGeometry = [avatar.x, avatar.y, avatar.width, avatar.height,
                                avatar.implicitWidth, avatar.implicitHeight]
        compare(avatarBackground.border.width, 0)
        verify(Qt.colorEqual(avatarBackground.color, Theme.neutral))

        const refresh = load("DiscordButton", {
            objectName: "reloadInvitesButton",
            text: "Refresh",
            variant: "neutral",
            width: 160,
            height: Theme.controlHeight
        }, testCase.Window.contentItem)
        compare(refresh.background.border.width, 0)
        verify(Qt.colorEqual(refresh.background.color, Theme.neutral))

        avatar.forceActiveFocus(Qt.TabFocusReason)
        tryCompare(avatar, "visualFocus", true)
        compare(avatarBackground.border.width, 1)
        tryVerify(() => Qt.colorEqual(avatarBackground.border.color, Theme.focusRing))
        compare([avatar.x, avatar.y, avatar.width, avatar.height,
                 avatar.implicitWidth, avatar.implicitHeight], avatarGeometry)

        const tab = load("DiscordButton", {
            objectName: "serverOverviewTab",
            text: "Overview",
            variant: "secondary",
            width: 160,
            height: Theme.controlHeight
        }, testCase.Window.contentItem)
        const tabBackground = tab.background
        const tabGeometry = [tab.x, tab.y, tab.width, tab.height,
                             tab.implicitWidth, tab.implicitHeight]
        compare(tabBackground.border.width, 0)
        verify(Qt.colorEqual(tabBackground.color, "transparent"))
        tab.forceActiveFocus(Qt.TabFocusReason)
        tryCompare(tab, "visualFocus", true)
        compare(tabBackground.border.width, 1)
        tryVerify(() => Qt.colorEqual(tabBackground.border.color, Theme.focusRing))
        compare([tab.x, tab.y, tab.width, tab.height,
                 tab.implicitWidth, tab.implicitHeight], tabGeometry)

        avatar.destroy()
        refresh.destroy()
        tab.destroy()
    }

    function test_levelMeterBarLightsSegmentsForTheLevel() {
        const bar = load("LevelMeterBar", { width: 400, segments: 10 },
                         testCase.Window.contentItem)
        compare(bar.litSegments, 0)
        bar.level = -50
        compare(bar.litSegments, 5)
        bar.level = 6
        compare(bar.litSegments, 10)
        bar.level = -120
        compare(bar.litSegments, 0)
        bar.destroy()
    }

    function test_zoomAreaTellsAWheelFromATouchpad() {
        const area = load("ZoomArea", { width: 200, height: 100 }, testCase.Window.contentItem)
        const zooms = []
        const pans = []
        area.zoomed.connect((x, y, factor) => zooms.push([x, y, factor]))
        area.panned.connect((dx, dy) => pans.push([dx, dy]))

        mouseWheel(area, 50, 40, 0, 120)
        compare(zooms.length, 1)
        compare([zooms[0][0], zooms[0][1]], [50, 40])
        fuzzyCompare(zooms[0][2], Math.pow(1.0015, 120), 1e-9)
        compare(pans.length, 0)

        mouseWheel(area, 50, 40, 30, 45)
        compare(pans, [[15, 22.5]])
        mouseWheel(area, 50, 40, 0, 45, Qt.NoButton, Qt.ControlModifier)
        compare(zooms.length, 2)
        compare(pans.length, 1)

        area.panEnabled = false
        mouseWheel(area, 50, 40, 30, 45)
        compare(pans.length, 1)
        area.zoomEnabled = false
        mouseWheel(area, 50, 40, 0, 120)
        compare(zooms.length, 2)

        area.panEnabled = true
        mouseDrag(area, 100, 50, 40, 0)
        verify(area.moved)
        fuzzyCompare(pans.slice(1).reduce((sum, pan) => sum + pan[0], 0), 40, 1)
        area.destroy()
    }

    function test_discordScrollBarAppliesNineLineWheelMotionToNormalAndBottomToTopLists() {
        const normal = createTemporaryObject(verticalListFixture, testCase.Window.contentItem);
        verify(normal !== null);
        tryVerify(() => normal.contentHeight > normal.height);
        normal.positionViewAtIndex(40, ListView.Center);
        waitForPolish(testCase.Window.window);
        wheelFlickable(normal);

        const scrollbar = child(normal, "fixtureVerticalScrollBar");
        const thumb = scrollbar.contentItem;
        const thumbPosition = thumb.mapToItem(scrollbar, 0, 0);
        const thumbStartY = normal.contentY;
        mouseDrag(scrollbar, scrollbar.width / 2, thumbPosition.y + thumb.height / 2, 0, 48);
        tryVerify(() => Math.abs(normal.contentY - thumbStartY) > 1,
                  2000, "the visible thumb remains above the wheel hit area and can be dragged");
        tryVerify(() => !normal.moving, 4000);

        const reversed = createTemporaryObject(verticalListFixture, testCase.Window.contentItem);
        verify(reversed !== null);
        reversed.verticalLayoutDirection = ListView.BottomToTop;
        tryVerify(() => reversed.contentHeight > reversed.height);
        reversed.positionViewAtIndex(40, ListView.Center);
        waitForPolish(testCase.Window.window);
        const startY = reversed.contentY;
        mouseWheel(reversed, reversed.width / 2, reversed.height / 2, 0, wheelDeltaForNineLines());
        tryVerify(() => reversed.moving && Math.abs(reversed.contentY - startY) > 1,
                  2000, "the reverse list accepts one wheel notch");
        tryVerify(() => !reversed.moving, 4000);
        fuzzyCompare(Math.abs(reversed.contentY - startY), 216, 2);
    }

    function test_discordScrollBarKeepsItsLengthWhileVariableHeightRowsAreScrolled_data() {
        return [
            { tag: "top-to-bottom", direction: ListView.TopToBottom },
            { tag: "bottom-to-top", direction: ListView.BottomToTop }
        ];
    }

    function test_discordListScrollBarInitializesWhenItsViewportBecomesVisible() {
        const list = createTemporaryObject(variableHeightListFixture, testCase.Window.contentItem, {height: 0});
        verify(list !== null);
        wait(50);
        const scrollbar = child(list, "variableHeightScrollBar");
        list.height = 240;
        tryVerify(() => scrollbar.size < 1, 2000, "the first nonempty viewport gets a scroll thumb");
    }

    function test_discordListScrollBarMovesForwardAcrossVariableHeightRows_data() {
        return test_discordScrollBarKeepsItsLengthWhileVariableHeightRowsAreScrolled_data();
    }

    function test_discordListScrollBarMovesForwardAcrossVariableHeightRows(data) {
        const list = createTemporaryObject(variableHeightListFixture, testCase.Window.contentItem,
                                           {verticalLayoutDirection: data.direction});
        verify(list !== null);
        const bar = child(list, "variableHeightScrollBar");
        tryVerify(() => !bar.sizeDirty);
        let previous = -1;
        let reverseJump = 0;
        for (let row = 0; row < list.count; ++row) {
            const index = data.direction === ListView.BottomToTop ? list.count - row - 1 : row;
            list.positionViewAtIndex(index, ListView.Center);
            waitForPolish(testCase.Window.window);
            wait(20);
            const current = bar.contentItem.y;
            reverseJump = Math.max(reverseJump, previous - current);
            previous = current;
        }
        verify(reverseJump <= 1, "forward scrolling moved the thumb backward by " + reverseJump + "px");
    }

    function test_discordListScrollBarKeepsTheDraggedPositionOnRelease_data() {
        return test_discordScrollBarKeepsItsLengthWhileVariableHeightRowsAreScrolled_data();
    }

    function test_discordListScrollBarAcceptsIncrementActions() {
        const list = createTemporaryObject(variableHeightListFixture, testCase.Window.contentItem);
        verify(list !== null);
        const bar = child(list, "variableHeightScrollBar");
        tryVerify(() => !bar.sizeDirty);
        const before = list.contentY;
        bar.increase();
        tryVerify(() => list.contentY > before + 1, 2000, "the scrollbar increment action moves the list");
    }

    function test_discordListScrollBarPreservesOverscroll_data() {
        return test_discordScrollBarKeepsItsLengthWhileVariableHeightRowsAreScrolled_data();
    }

    function test_discordListScrollBarPreservesOverscroll(data) {
        const list = createTemporaryObject(variableHeightListFixture, testCase.Window.contentItem,
                                           {verticalLayoutDirection: data.direction});
        verify(list !== null);
        const bar = child(list, "variableHeightScrollBar");
        tryVerify(() => !bar.sizeDirty);
        const thumbY = bar.contentItem.mapToItem(bar, 0, bar.contentItem.height / 2).y;
        mouseDrag(bar, bar.width / 2, thumbY, 0, -bar.height);
        waitForPolish(testCase.Window.window);
        wait(50);
        compare(list.atYBeginning, true);
        const boundary = list.contentY;
        const length = bar.contentItem.height;
        list.contentY = boundary - 20;
        waitForPolish(testCase.Window.window);
        wait(50);
        fuzzyCompare(list.contentY, boundary - 20, 1, "thumb updates do not snap an overscrolled list back to its edge");
        verify(bar.contentItem.height < length, "the thumb compresses during overscroll");
    }

    function test_discordListScrollBarKeepsTheDraggedPositionOnRelease(data) {
        const list = createTemporaryObject(variableHeightListFixture, testCase.Window.contentItem,
                                           {verticalLayoutDirection: data.direction});
        verify(list !== null);
        const bar = child(list, "variableHeightScrollBar");
        tryVerify(() => !bar.sizeDirty);
        const thumb = bar.contentItem;
        for (const fraction of [0.2, 0.5, 0.8]) {
            const y = thumb.mapToItem(bar, 0, thumb.height / 2).y;
            const targetY = bar.topPadding + (bar.availableHeight - thumb.height) * fraction + thumb.height / 2;
            mousePress(bar, bar.width / 2, y);
            mouseMove(bar, bar.width / 2, targetY);
            waitForPolish(testCase.Window.window);
            wait(50);
            const heldTop = thumb.y;
            mouseRelease(bar, bar.width / 2, targetY);
            waitForPolish(testCase.Window.window);
            wait(50);
            fuzzyCompare(thumb.y, heldTop, 1, "releasing the thumb keeps its chosen position");
        }
    }

    function test_discordScrollBarKeepsItsLengthWhileVariableHeightRowsAreScrolled(data) {
        const list = createTemporaryObject(variableHeightListFixture, testCase.Window.contentItem,
                                           { verticalLayoutDirection: data.direction });
        verify(list !== null);
        tryVerify(() => list.contentHeight > list.height);
        const scrollbar = child(list, "variableHeightScrollBar");
        waitForPolish(testCase.Window.window);
        const length = scrollbar.contentItem.height;
        const initialEstimate = list.contentHeight;
        verify(length > 0);

        for (const index of [10, 25, 35, 5, 0]) {
            list.positionViewAtIndex(index, ListView.Center);
            waitForPolish(testCase.Window.window);
            wait(50);
            fuzzyCompare(scrollbar.contentItem.height, length, 1,
                         "scrolling to row " + index + " keeps the thumb length when the content estimate changes from "
                         + initialEstimate + " to " + list.contentHeight);
        }

        list.positionViewAtIndex(25, ListView.Center);
        waitForPolish(testCase.Window.window);
        wheelFlickable(list);
        fuzzyCompare(scrollbar.contentItem.height, length, 1);

        for (const end of [true, false]) {
            const thumb = scrollbar.contentItem;
            const y = thumb.mapToItem(scrollbar, 0, thumb.height / 2).y;
            mouseDrag(scrollbar, scrollbar.width / 2, y, 0, end ? scrollbar.height : -scrollbar.height);
            tryVerify(() => end ? list.atYEnd : list.atYBeginning, 2000,
                      "dragging the thumb reaches the " + (end ? "bottom" : "top") + " edge");
            fuzzyCompare(scrollbar.contentItem.height, length, 1);
        }

        const beforeTrackClick = list.contentY;
        mouseClick(scrollbar, scrollbar.width / 2, scrollbar.height * 0.75);
        tryVerify(() => Math.abs(list.contentY - beforeTrackClick) > 1, 2000,
                  "clicking the track changes the scroll position");

        list.height = 360;
        waitForPolish(testCase.Window.window);
        tryVerify(() => scrollbar.contentItem.height > length + 1, 2000,
                  "a taller viewport updates the thumb length");
        list.model = 1;
        tryCompare(scrollbar, "size", 1);
        compare(scrollbar.shown, false, "content that fits does not show a scrollbar");
        list.height = 120;
        waitForPolish(testCase.Window.window);
        compare(scrollbar.size, 1, "fitting content stays hidden when its viewport shrinks");
    }

    function test_discordScrollBarAppliesNineLineWheelMotionToScrollView() {
        const scroll = createTemporaryObject(scrollViewFixture, testCase.Window.contentItem);
        verify(scroll !== null);
        const flickable = scroll.contentItem as Flickable;
        tryVerify(() => flickable.contentHeight > flickable.height);
        flickable.contentY = (flickable.originY + flickable.contentHeight - flickable.height) / 2;
        waitForPolish(testCase.Window.window);

        const startY = flickable.contentY;
        mouseWheel(scroll, scroll.width / 2, scroll.height / 2, 0, -wheelDeltaForNineLines());
        tryVerify(() => flickable.moving && Math.abs(flickable.contentY - startY) > 1,
                  2000, "a wheel event over ScrollView moves its content item");
        tryVerify(() => !flickable.moving, 4000);
        fuzzyCompare(Math.abs(flickable.contentY - startY), 216, 2);
    }

    function test_discordScrollBarKeepsLargeWheelOvershootSmallAtBothBounds() {
        const list = createTemporaryObject(verticalListFixture, testCase.Window.contentItem);
        verify(list !== null);
        tryVerify(() => list.contentHeight > list.height);
        verifyWheelOvershootStaysSmallAtBound(list, 1, "top edge");
        verifyWheelOvershootStaysSmallAtBound(list, -1, "bottom edge");
    }

    function test_discordScrollBarKeepsNestedWheelInputOnTheInnerList() {
        const outer = createTemporaryObject(nestedScrollViewFixture, testCase.Window.contentItem);
        verify(outer !== null);
        const outerFlickable = outer.contentItem as Flickable;
        const inner = child(outer, "innerScrollList");
        tryVerify(() => outerFlickable.contentHeight > outerFlickable.height
                    && inner.contentHeight > inner.height);
        outerFlickable.contentY = 40;
        inner.positionViewAtIndex(15, ListView.Center);
        waitForPolish(testCase.Window.window);

        const outerStartY = outerFlickable.contentY;
        const innerStartY = inner.contentY;
        mouseWheel(inner, inner.width / 2, inner.height / 2, 0, -wheelDeltaForNineLines());
        tryVerify(() => inner.moving && Math.abs(inner.contentY - innerStartY) > 1,
                  2000, "a nested wheel event moves only the inner list");
        tryVerify(() => !inner.moving, 4000);
        fuzzyCompare(Math.abs(inner.contentY - innerStartY), 216, 2);
        fuzzyCompare(outerFlickable.contentY, outerStartY, 1);
    }

    function test_discordScrollBarMapsVerticalWheelInputToHorizontalLists() {
        const list = createTemporaryObject(horizontalListFixture, testCase.Window.contentItem);
        verify(list !== null);
        tryVerify(() => list.contentWidth > list.width);
        list.positionViewAtIndex(40, ListView.Center);
        waitForPolish(testCase.Window.window);

        const startX = list.contentX;
        mouseWheel(list, list.width / 2, list.height / 2, 0, -wheelDeltaForNineLines());
        tryVerify(() => list.moving && Math.abs(list.contentX - startX) > 1,
                  2000, "vertical wheel input moves the horizontal list");
        tryVerify(() => !list.moving, 4000);
        fuzzyCompare(Math.abs(list.contentX - startX), 216, 2);
    }

    function test_zoomAreaPinchZoomsAndPans() {
        const area = load("ZoomArea", { width: 300, height: 100 }, testCase.Window.contentItem)
        let scale = 1
        let panned = 0
        area.zoomed.connect((x, y, factor) => scale *= factor)
        area.panned.connect((dx, dy) => panned += dx)

        const touch = touchEvent(area)
        touch.press(0, area, 60, 50).press(1, area, 100, 50).commit()
        for (let step = 1; step <= 8; ++step)
            touch.move(0, area, 60 + step * 10, 50).move(1, area, 100 + step * 10, 50).commit()
        touch.release(0, area, 140, 50).release(1, area, 180, 50).commit()
        verify(panned > 20, "panned " + panned)
        fuzzyCompare(scale, 1, 0.05)

        touch.press(0, area, 130, 50).press(1, area, 170, 50).commit()
        for (let step = 1; step <= 8; ++step)
            touch.move(0, area, 130 - step * 10, 50).move(1, area, 170 + step * 10, 50).commit()
        touch.release(0, area, 50, 50).release(1, area, 250, 50).commit()
        verify(scale > 2, "scale " + scale)
        area.destroy()
    }

    function test_discordButtonVariantsMeetWcagContrastInAllPalettes() {
        const savedMode = Theme.paletteMode
        const savedId = Theme.paletteId
        const savedAppearance = Theme.appearance
        const variants = ["primary", "neutral", "secondary", "danger"]
        const palettes = ["dark", "light", "amoled", "contrast"]

        try {
            Theme.appearance = { reducedMotion: true }
            for (let p = 0; p < palettes.length; ++p) {
                const pal = palettes[p]
                Theme.paletteMode = pal
                Theme.paletteId = pal

                const container = Qt.createQmlObject(
                    'import QtQuick; import driscord; Rectangle { width: 220; height: 220; color: Theme.bgCard }',
                    testCase.Window.contentItem
                )
                try {
                    for (let v = 0; v < variants.length; ++v) {
                        const variantName = variants[v]
                        const btn = load("DiscordButton", {
                            text: variantName,
                            variant: variantName,
                            width: 180,
                            height: Theme.controlHeight,
                            y: v * 48
                        }, container)
                        const violations = checkButtonContrast(btn, testCase.Window.contentItem)
                        compare(violations.length, 0,
                                "Contrast failure for " + variantName + " in " + pal + ": "
                                + violations.map(item => item.message).join("; "))

                        if (pal === "light" && (variantName === "neutral" || variantName === "danger")) {
                            verify(contrastLuminance(btn.background.color) >= 0.55,
                                   "Light " + variantName + " button must stay light, got "
                                   + contrastColorHex(btn.background.color))
                        }
                        if (variantName === "neutral")
                            verify(Qt.colorEqual(btn.contentItem.color, Theme.textStrong))
                        else if (variantName === "primary")
                            verify(Qt.colorEqual(btn.contentItem.color, Theme.textOnAccent))
                        else if (variantName === "danger")
                            verify(Qt.colorEqual(btn.contentItem.color, Theme.dangerText))
                        btn.destroy()
                    }
                } finally {
                    container.destroy()
                }
            }
        } finally {
            Theme.paletteMode = savedMode
            Theme.paletteId = savedId
            Theme.appearance = savedAppearance
        }
    }

    function test_iconBoxSourceSizeTracksDevicePixelRatio() {
        const box = load("IconBox", {
            source: "qrc:/icons/volume.svg",
            size: 16
        }, testCase.Window.contentItem)
        try {
            const expected = Math.max(1, Math.ceil(16 * (box.Screen.devicePixelRatio || 1)))
            compare(box.pixelSize, expected)
            compare(box.children[0].sourceSize, Qt.size(expected, expected))
        } finally {
            box.destroy()
        }
    }

    function test_avatarBoxAndServerIconMaskContracts() {
        const box = load("AvatarBox", {
            displayName: "Carol",
            avatarUrl: "qrc:/icons/volume.svg",
            circular: false
        }, testCase.Window.contentItem)
        try {
            compare(box.premaskedAvatar, false)
            compare(box.useMask, false)
            compare(box.needsEffectMask, false)
        } finally {
            box.destroy()
        }

        const icon = load("ServerIcon", {
            name: "Driscord Team",
            width: Theme.serverIconSize,
            height: Theme.serverIconSize
        }, testCase.Window.contentItem)
        try {
            const expectedShape = "rounded:" + (Theme.radiusSurface / Theme.serverIconSize).toFixed(4)
            compare(icon.maskShape, expectedShape)
            compare(icon.premasked, false)
        } finally {
            icon.destroy()
        }
    }

    function test_ornamentsFollowThemeWithoutChangingTheSelectedArtwork() {
        const saved = Theme.captureAppearanceState()
        const catalog = Theme.catalog
        const tile = uiTestHarness.makeImage(48, 48, "transparent").toString()
        const atlas = uiTestHarness.makeImage(120, 40, "teal").toString()
        const avatar = {id:"risograph", color:"#375bdd", asset:{url:tile}}
        const frame = {id:"risograph", style:"gradient", asset:{url:tile, slice:4}}
        const effect = {id:"risograph", style:"confetti", asset:{url:atlas, frames:3, fps:8}}
        Theme.catalog = Object.assign({}, catalog, {avatarFrames:[avatar]})
        const box = load("AvatarBox", {decoration:avatar.id, size:80}, testCase.Window.contentItem)
        const card = load("ProfileOrnament", {frame:frame, effect:effect, width:308, height:240}, testCase.Window.contentItem)
        try {
            for (const [theme, variant] of [["dark","default"], ["classic-98","pixel"],
                    ["classic-98-graphite","pixel"], ["classic-hl1","hud"], ["dark","default"]]) {
                Theme.applyAppearance({reducedMotion:true}, theme === "classic-98" ? "light" : "dark", theme)
                const original = variant === "default"
                tryCompare(box, "frameAssetReady", original)
                tryCompare(card, "frameAssetReady", original)
                tryCompare(card, "effectAssetReady", true)
                compare(box.artwork.variant, variant)
                compare(card.frameArtwork.variant, variant)
                compare(card.effectArtwork.variant, variant)
                compare(child(box, "avatarOrnament").visible, !original)
                compare(child(box, "classicAvatarFrame").visible, false)
                compare(child(card, "profileFrameArtwork").visible, !original)
                compare(child(card, "profileEffectArtwork").visible, !original)
                compare(card.playing, false)
                compare(card.effectFrame, 0)
                Theme.appearance = Object.assign({}, Theme.appearance, {reducedMotion:false})
                tryVerify(() => card.effectFrame > 0)
                const image = child(card, "profileEffectAtlas")
                compare(image.x, -card.effectFrame * card.width)
                compare(child(card, "profileEffectArtwork").opacity, 1)
                compare(box.decoration, avatar.id)
            }
            Theme.applyAppearance({simpleAppearance:true}, "dark", "classic-hl1")
            verify(!card.frameVisible && !card.effectVisible)
            verify(!child(box, "avatarOrnament").visible)
            verify(child(box, "classicAvatarFrame").visible)
        } finally {
            box.destroy()
            card.destroy()
            Theme.catalog = catalog
            Theme.restoreAppearanceState(saved)
        }
    }

    function test_classicThemesBevelAvatarAndContrastContracts() {
        const saved = Theme.captureAppearanceState()
        const cases = [
            { id: "classic-98", base: "light" },
            { id: "classic-98-graphite", base: "dark" },
            { id: "classic-hl1", base: "dark" }
        ]
        try {
            for (const entry of cases) {
                Theme.applyAppearance({ reducedMotion: true }, entry.base, entry.id)
                verify(Theme.classicChrome, "Expected classicChrome for " + entry.id)
                compare(Theme.cornerRadius(Theme.radiusControl), 0)
                compare(Theme.classicHalfLife, entry.id === "classic-hl1")

                verify(contrastRatio(Theme.textStrong, Theme.bgPrimary) >= 4.5,
                       entry.id + " textStrong/bgPrimary contrast")
                verify(contrastRatio(Theme.textNormal, Theme.bgSecondary) >= 4.5,
                       entry.id + " textNormal/bgSecondary contrast")
                verify(contrastRatio(Theme.textOnAccent, Theme.brand) >= 4.5,
                       entry.id + " textOnAccent/brand contrast")
                verify(contrastRatio(Theme.dangerText, Theme.neutralHover) >= 4.5,
                       entry.id + " dangerText/neutralHover contrast")
                verify(contrastRatio(Theme.classicTitleText, Theme.classicTitleStart) >= 4.5,
                       entry.id + " classicTitleText/classicTitleStart contrast")
                verify(contrastRatio(Theme.classicTitleText, Theme.classicTitleEnd) >= 4.5,
                       entry.id + " classicTitleText/classicTitleEnd contrast")
                verify(contrastRatio(Theme.linkText, Theme.bgPrimary) >= 4.5,
                       entry.id + " linkText/bgPrimary contrast")
                verify(contrastRatio(Theme.linkText, Theme.bgCard) >= 4.5,
                       entry.id + " linkText/bgCard contrast")
                verify(contrastRatio(Theme.classicCrtText, Theme.classicCrtBg) >= 4.5,
                       entry.id + " classicCrtText/classicCrtBg contrast")

                const box = load("AvatarBox", {
                    displayName: "Gordon",
                    status: "online",
                    size: 40
                }, testCase.Window.contentItem)
                try {
                    compare(box.effectiveCircular, false)
                    const frame = child(box, "classicAvatarFrame")
                    verify(frame !== null && frame.visible, "Expected sunken classic frame on AvatarBox")
                    const indicator = child(box, "avatarStatusIndicator")
                    verify(indicator !== null && indicator.visible && indicator.radius === 0,
                           "Expected square LED status indicator in " + entry.id)
                } finally {
                    box.destroy()
                }

                const icon = load("ServerIcon", {
                    name: "Black Mesa",
                    width: Theme.serverIconSize,
                    height: Theme.serverIconSize
                }, testCase.Window.contentItem)
                try {
                    compare(icon.radius, 0)
                    compare(icon.maskShape, "")
                } finally {
                    icon.destroy()
                }
            }
        } finally {
            Theme.restoreAppearanceState(saved)
        }
        compare(Theme.classicChrome, false)
    }
}
