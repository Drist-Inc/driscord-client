pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

// Telegram's panel of the composer: emoji, and the viewer's saved GIFs where
// files may be sent. A reaction picks from the emoji alone. An emoji is
// picked by name or from its Unicode group; the viewer's recent ones come
// first. The grids build only the cells in sight.
Popup {
    id: root
    enter: SurfaceEnterTransition {}
    exit: SurfaceExitTransition {}

    enum Tab {
        Emoji,
        Gifs
    }

    required property App.Messages messages
    required property App.Emoji emoji

    property bool mobile: Platform.isMobile
    property bool gifs: false
    property int tab: EmojiPicker.Tab.Emoji
    readonly property bool showingGifs: root.gifs && root.tab === EmojiPicker.Tab.Gifs
    readonly property bool choosingGif: (gifTab.item as GifPicker)?.choosingFile ?? false

    readonly property int cell: root.mobile ? Theme.touchTarget : 40
    readonly property real scrollBarGutter: Math.max(emojiBar.width, emojiBar.implicitWidth) + Theme.space8
    readonly property real mobileGridGutter: root.mobile && parent
                                            ? Math.min(root.scrollBarGutter,
                                                       Math.max(0, root.mobileBounds.width - 2 * padding - cell))
                                            : 0
    readonly property real gridGutter: root.mobile ? root.mobileGridGutter : root.scrollBarGutter
    readonly property int columns: root.mobile && parent
                                  ? Math.max(1, Math.min(9, Math.floor((root.mobileBounds.width - 2 * padding - root.mobileGridGutter) / cell)))
                                  : 9
    readonly property int groupsHeight: root.mobile ? Theme.touchTarget : 32
    property point clickPoint
    property bool above: false
    property bool gridActive: false
    property string query: ""
    readonly property bool searching: root.query.trim() !== ""
    readonly property rect mobileBounds: root.availableBounds()

    signal picked(string emoji)

    objectName: "emojiPicker"
    parent: Overlay.overlay
    width: root.mobile && parent ? Math.min(implicitWidth, root.mobileBounds.width) : implicitWidth
    height: root.mobile && parent ? Math.min(implicitHeight, root.mobileBounds.height) : implicitHeight
    x: !parent ? 0 : root.mobile ? Math.round(root.mobileBounds.x + (root.mobileBounds.width - width) / 2)
                                     : Math.max(8, Math.min(root.above ? root.clickPoint.x - width : root.clickPoint.x, parent.width - width - 8))
    y: !parent ? 0 : root.mobile ? Math.max(root.mobileBounds.y, Math.min(root.above ? root.clickPoint.y - height : root.clickPoint.y, root.mobileBounds.y + root.mobileBounds.height - height))
                                     : Math.max(8, Math.min(root.above ? root.clickPoint.y - height : root.clickPoint.y, parent.height - height - 8))
    margins: root.mobile ? 0 : -1
    padding: Theme.space8
    modal: true
    dim: false
    focus: true
    closePolicy: root.choosingGif ? Popup.NoAutoClose : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    onQueryChanged: root.emoji.model.query = root.query
    onVisibleChanged: {
        if (visible)
            root.gridActive = true;
    }
    onAboutToShow: {
        search.syncQueued = false;
        search.text = "";
        root.query = "";
        root.emoji.model.query = "";
        root.gridActive = true;
        grid.positionViewAtBeginning();
    }
    onAboutToHide: {
        search.syncQueued = false;
        grid.hoveredChoice = null;
        grid.hoveredName = "";
    }
    onClosed: {
        search.syncQueued = false;
        grid.hoveredChoice = null;
        grid.hoveredName = "";
        root.gridActive = false;
    }
    onOpened: {
        root.focusTab();
        if (root.mobile)
            Qt.callLater(root.settleMobileFocus);
    }
    onTabChanged: if (root.opened)
        root.focusTab()

    Connections {
        target: InputMethod
        enabled: root.mobile && root.opened
        function onVisibleChanged() {
            if (InputMethod.visible)
                root.settleMobileFocus();
        }
    }

    background: Rectangle {
        color: Theme.popup
        border.color: Theme.popupBorder
        border.width: Theme.popupOutlineWidth
        radius: Theme.radiusSurface
    }

    contentItem: ColumnLayout {
        spacing: Theme.space8

        Row {
            objectName: "panelTabs"
            visible: root.gifs
            spacing: Theme.space4
            Layout.alignment: Qt.AlignHCenter

            PanelTab {
                objectName: "panelEmojiTab"
                text: qsTr("Emoji")
                current: root.tab === EmojiPicker.Tab.Emoji
                onClicked: root.tab = EmojiPicker.Tab.Emoji
            }
            PanelTab {
                objectName: "panelGifTab"
                text: qsTr("GIFs")
                current: root.tab === EmojiPicker.Tab.Gifs
                onClicked: root.tab = EmojiPicker.Tab.Gifs
            }
        }

        Item {
            objectName: "emojiPanelBody"
            Layout.preferredWidth: root.columns * root.cell + (root.mobile || emojiBar.overflowing ? root.gridGutter : 0)
            Layout.preferredHeight: (root.mobile ? Theme.touchTarget : search.implicitHeight) + 7 * root.cell + root.groupsHeight + 2 * Theme.space8
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            Layout.minimumHeight: 0
            clip: root.mobile

            ColumnLayout {
                anchors.fill: parent
                visible: !root.showingGifs
                spacing: Theme.space8

                DiscordTextField {
                    id: search
                    objectName: "emojiSearch"
                    placeholderText: qsTr("Find an emoji")
                    Layout.fillWidth: true
                    Layout.minimumHeight: root.mobile ? Theme.touchTarget : 0
                    property bool syncQueued: false
                    function flushQuery() {
                        syncQueued = false;
                        if (!root.gridActive)
                            return;
                        root.query = search.text;
                    }
                    onTextChanged: {
                        if (search.text === "") {
                            syncQueued = false;
                            root.query = "";
                        } else if (!syncQueued) {
                            syncQueued = true;
                            Qt.callLater(search.flushQuery);
                        }
                    }
                    Keys.onReturnPressed: {
                        search.flushQuery();
                        const first = root.emoji.model.firstEmoji();
                        if (first !== "")
                            root.choose(first);
                    }
                }

                GridView {
                    id: grid

                    property Item hoveredChoice: null
                    property string hoveredName: ""
                    readonly property int iconSize: root.mobile ? Theme.dp(28) : 28
                    readonly property size iconSourceSize: Qt.size(
                        Math.max(1, Math.ceil(grid.iconSize * (Screen.devicePixelRatio || 1))),
                        Math.max(1, Math.ceil(grid.iconSize * (Screen.devicePixelRatio || 1))))

                    objectName: "emojiGrid"
                    reuseItems: true
                    clip: true
                    cellWidth: root.cell
                    cellHeight: root.cell
                    snapMode: root.mobile ? GridView.SnapToRow : GridView.NoSnap
                    boundsBehavior: Flickable.DragAndOvershootBounds
                    model: root.gridActive ? root.emoji.model : null
                    ScrollBar.vertical: DiscordScrollBar {
                        id: emojiBar
                        thin: true
                    }
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: root.mobile ? root.gridGutter / 2 : 0
                    Layout.rightMargin: root.mobile ? root.gridGutter / 2 : emojiBar.overflowing ? root.gridGutter : 0

                    PlainToolTip {
                        id: choiceTip
                        objectName: "emojiChoiceTip"
                        parent: grid.hoveredChoice ?? grid
                        delay: 600
                        visible: !root.mobile && root.visible && !root.showingGifs
                                 && grid.hoveredChoice !== null && grid.hoveredName !== ""
                        text: grid.hoveredName
                    }

                    delegate: AbstractButton {
                        id: choice

                        required property string emoji
                        required property string graphic
                        required property string name

                        objectName: "emojiChoice"
                        width: root.cell
                        height: root.cell
                        hoverEnabled: true
                        Accessible.name: choice.name
                        onHoveredChanged: {
                            if (choice.hovered) {
                                grid.hoveredChoice = choice;
                                grid.hoveredName = choice.name;
                            } else if (grid.hoveredChoice === choice) {
                                grid.hoveredChoice = null;
                                grid.hoveredName = "";
                            }
                        }
                        onNameChanged: {
                            if (grid.hoveredChoice === choice)
                                grid.hoveredName = choice.name;
                        }
                        GridView.onPooled: {
                            if (grid.hoveredChoice === choice) {
                                grid.hoveredChoice = null;
                                grid.hoveredName = "";
                            }
                        }
                        Component.onDestruction: {
                            if (grid.hoveredChoice === choice) {
                                grid.hoveredChoice = null;
                                grid.hoveredName = "";
                            }
                        }
                        onClicked: root.choose(choice.emoji)

                        background: Rectangle {
                            anchors.margins: Theme.space2
                            radius: Theme.radiusControl
                            color: choice.hovered ? Theme.bgHover : "transparent"
                        }
                        contentItem: Item {
                            Image {
                                anchors.centerIn: parent
                                width: grid.iconSize
                                height: width
                                sourceSize: grid.iconSourceSize
                                asynchronous: true
                                source: choice.graphic
                            }
                        }
                    }

                    Text {
                        objectName: "emojiNothingFound"
                        visible: root.gridActive && grid.count === 0
                        anchors.centerIn: parent
                        text: qsTr("No emoji match")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontBody
                    }
                }

                Flickable {
                    objectName: "emojiGroupStrip"
                    Layout.fillWidth: true
                    Layout.maximumWidth: root.mobile ? root.columns * root.cell : Number.POSITIVE_INFINITY
                    Layout.leftMargin: root.mobile ? root.gridGutter / 2 : 0
                    Layout.rightMargin: root.mobile ? root.gridGutter / 2 : 0
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredHeight: root.groupsHeight
                    contentWidth: Math.max(width, groups.width)
                    contentHeight: root.groupsHeight
                    clip: root.mobile
                    interactive: root.mobile
                    boundsBehavior: Flickable.StopAtBounds
                    flickableDirection: Flickable.HorizontalFlick
                    onMovementEnded: if (root.mobile)
                        contentX = Math.max(0, Math.min(contentWidth - width, Math.round(contentX / root.cell) * root.cell))
                    ScrollBar.horizontal: DiscordScrollBar { policy: ScrollBar.AlwaysOff }

                    Row {
                        id: groups

                        readonly property int iconSize: root.mobile ? Theme.dp(20) : 20
                        readonly property size iconSourceSize: Qt.size(
                            Math.max(1, Math.ceil(groups.iconSize * (Screen.devicePixelRatio || 1))),
                            Math.max(1, Math.ceil(groups.iconSize * (Screen.devicePixelRatio || 1))))

                        objectName: "emojiGroups"
                        visible: !root.searching
                        x: Math.max(0, (parent.width - width) / 2)

                        Repeater {
                            model: root.gridActive ? root.emoji.groups : []

                            delegate: AbstractButton {
                                id: group

                                required property var modelData

                                objectName: "emojiGroupTab"
                                width: root.cell
                                height: root.groupsHeight
                                hoverEnabled: true
                                Accessible.name: group.modelData.name
                                onClicked: grid.positionViewAtIndex(group.modelData.first, GridView.Beginning)
                                Loader {
                                    active: group.hovered && group.modelData.name !== ""
                                    sourceComponent: PlainToolTip {
                                        parent: group
                                        visible: true
                                        text: group.modelData.name
                                    }
                                }

                                background: Rectangle {
                                    radius: Theme.radiusControl
                                    color: group.hovered ? Theme.bgHover : "transparent"
                                }
                                contentItem: Item {
                                    Image {
                                        anchors.centerIn: parent
                                        width: groups.iconSize
                                        height: width
                                        sourceSize: groups.iconSourceSize
                                        asynchronous: true
                                        source: group.modelData.graphic
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Loader {
                id: gifTab
                objectName: "panelGifs"
                anchors.fill: parent
                active: root.visible && root.showingGifs
                asynchronous: true
                onLoaded: {
                    if (root.opened && root.showingGifs)
                        gifTab.forceActiveFocus();
                }
                sourceComponent: GifPicker {
                    messages: root.messages
                    onSent: root.close()
                    onInteracted: {
                        root.forceActiveFocus();
                    }
                }
            }
        }
    }

    component PanelTab: AbstractButton {
        id: panelTab

        property bool current: false

        implicitWidth: panelTab.implicitContentWidth + panelTab.leftPadding + panelTab.rightPadding
        implicitHeight: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
        leftPadding: Theme.space16
        rightPadding: Theme.space16
        hoverEnabled: true
        Accessible.role: Accessible.PageTab
        Accessible.name: panelTab.text
        Accessible.selected: panelTab.current

        HoverHandler {
            cursorShape: Qt.PointingHandCursor
        }

        background: Rectangle {
            radius: height / 2
            color: panelTab.current ? Theme.bgSelected : panelTab.hovered ? Theme.bgHover : "transparent"
            border {
                width: panelTab.visualFocus ? 2 : 0
                color: Theme.focusRing
            }
        }
        contentItem: Text {
            textFormat: Text.PlainText
            text: panelTab.text
            color: panelTab.current ? Theme.textStrong : Theme.textMuted
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            font {
                pixelSize: Theme.fontMd
                weight: Font.DemiBold
            }
        }
    }

    function availableBounds(): rect {
        if (!root.mobile || !root.parent)
            return Qt.rect(0, 0, root.implicitWidth, root.implicitHeight);
        const overlay = root.parent;
        const safe = overlay.SafeArea.margins;
        const window = overlay.Window.window;
        const origin = overlay.mapToItem(null, 0, 0);
        const left = Math.max(safe.left, window ? window.SafeArea.margins.left - origin.x : 0);
        const top = Math.max(safe.top, window ? window.SafeArea.margins.top - origin.y : 0);
        const right = Math.max(safe.right, window ? origin.x + overlay.width - window.width + window.SafeArea.margins.right : 0);
        const bottom = Math.max(safe.bottom, window ? origin.y + overlay.height - window.height + window.SafeArea.margins.bottom : 0,
                                Keyboard.bottomInset(overlay));
        return Qt.rect(left + Theme.space8, top + Theme.space8,
                       Math.max(1, overlay.width - left - right - Theme.space16),
                       Math.max(1, overlay.height - top - bottom - Theme.space16));
    }

    function openAt(anchorItem: Item, x: real, y: real) {
        root.clickPoint = anchorItem.mapToItem(root.parent, x, y);
        root.above = false;
        root.open();
    }

    function openAbove(anchorItem: Item) {
        if (root.opened) {
            root.close();
            return;
        }
        root.clickPoint = anchorItem.mapToItem(root.parent, anchorItem.width, -Theme.space8);
        root.above = true;
        root.open();
    }

    function focusTab() {
        if (root.showingGifs)
            gifTab.forceActiveFocus();
        else if (root.mobile)
            grid.forceActiveFocus(Qt.PopupFocusReason);
        else
            search.forceActiveFocus();
        if (root.mobile)
            InputMethod.hide();
    }

    function settleMobileFocus() {
        // A closing menu may restore its previous input after onOpened.
        // Keep that input's delayed native show request out of the picker.
        if (root.mobile && root.opened && !search.activeFocus)
            root.focusTab();
    }

    function choose(chosen: string) {
        root.emoji.use(chosen);
        root.close();
        root.picked(chosen);
    }
}
