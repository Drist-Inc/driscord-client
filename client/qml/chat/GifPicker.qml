pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import QtMultimedia
import driscord
import driscord as App

// The GIF tab of the composer's panel, as in Telegram: three saved GIFs a
// row, each row as high as fills the width with every GIF at its own aspect,
// nothing cropped. Only the rows in sight exist; their GIFs fetch themselves
// and play while they are there. With a search key compiled in, typed text
// submitted with Enter or the search button shows KLIPY's GIFs instead,
// loaded straight from KLIPY in its order and sent as a link to the GIF.
FocusScope {
    id: root

    required property App.Messages messages

    readonly property bool windowVisible: Window.window === null
        || (Window.window.visible && Window.window.visibility !== Window.Minimized)
    readonly property bool playbackWanted: root.visible && root.windowVisible
    readonly property App.GifSearch search: root.messages.gifSearch
    readonly property bool searching: root.search.available && root.search.state !== App.GifSearch.State.Empty
    readonly property bool writable: root.messages.composer === App.Messages.Composer.Ready || root.messages.composer === App.Messages.Composer.Refused
    readonly property int perRow: 3
    readonly property real gap: Theme.space4
    readonly property bool idle: root.messages.sending === App.Messages.Sending.Idle
    readonly property bool choosingFile: filePicker.visible
    property int revision: 0
    property int foundRevision: 0
    readonly property int count: root.revision >= 0 ? root.messages.gifs.rowCount() : 0
    readonly property int foundCount: root.foundRevision >= 0 ? root.search.results.rowCount() : 0
    readonly property var blank: ({
            id: -1,
            kind: "",
            bytes: 0,
            width: 0,
            height: 0,
            preview: "",
            source: "",
            progress: -1,
            title: "",
            still: "",
            motion: ""
        })

    signal sent
    signal interacted

    objectName: "gifPicker"

    Component.onCompleted: {
        root.search.find("");
        root.messages.refreshGifs();
    }

    FileDialog {
        id: filePicker
        objectName: "gifFilePicker"
        title: qsTr("Upload a GIF or MP4")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("GIFs and MP4 videos (*.gif *.mp4)")]
        onAccepted: {
            if (!root.writable)
                return;
            searchField.text = "";
            root.messages.uploadGif(selectedFile);
        }
    }

    Connections {
        target: root.search.results
        function onDataChanged() {
            ++root.foundRevision;
        }
        function onRowsInserted() {
            ++root.foundRevision;
        }
        function onRowsRemoved() {
            ++root.foundRevision;
        }
        function onModelReset() {
            ++root.foundRevision;
        }
    }

    Item {
        id: searchBar
        anchors {
            left: parent.left
            right: parent.right
            top: parent.top
        }
        height: root.search.available ? searchField.implicitHeight + Theme.space8 : 0
        visible: root.search.available

        // KLIPY limits requests: a query is asked only on Enter or the button;
        // clearing the field returns to the saved GIFs at once.
        DiscordTextField {
            id: searchField
            objectName: "gifSearchField"
            anchors {
                left: parent.left
                right: searchButton.left
                rightMargin: Theme.space4
                top: parent.top
            }
            focus: root.search.available
            placeholderText: qsTr("Search KLIPY")
            onTextChanged: {
                if (searchField.text.trim() === "")
                    root.search.find("");
            }
            Keys.onReturnPressed: root.submit()
            Keys.onEnterPressed: root.submit()
            Keys.onDownPressed: (root.searching ? found : grid).forceActiveFocus()
        }
        IconButton {
            id: searchButton
            objectName: "gifSearchButton"
            anchors {
                right: parent.right
                verticalCenter: searchField.verticalCenter
            }
            implicitWidth: searchField.height
            implicitHeight: searchField.height
            enabled: searchField.text.trim() !== ""
            icon.source: "qrc:/icons/search.svg"
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Search GIFs")
            Accessible.name: ToolTip.text
            onClicked: root.submit()
        }
    }

    Connections {
        target: root.messages.gifs
        function onRowsInserted() {
            ++root.revision;
        }
        function onRowsRemoved() {
            ++root.revision;
        }
        function onRowsMoved() {
            ++root.revision;
        }
        function onModelReset() {
            ++root.revision;
        }
    }

    ListView {
        id: grid
        objectName: "gifGrid"
        anchors {
            fill: parent
            topMargin: searchBar.height
            bottomMargin: uploadBar.height + Theme.space8
        }
        visible: !root.searching
        focus: !root.search.available
        reuseItems: true
        clip: true
        spacing: root.gap
        boundsBehavior: Flickable.DragAndOvershootBounds
        model: Math.ceil(root.count / root.perRow)
        ScrollBar.vertical: DiscordScrollBar {
            id: gridBar
            thin: true
        }

        delegate: Row {
            id: line

            required property int index
            property bool pooled: false

            property int dataRevision: 0
            readonly property var gifs: root.revision >= 0 && line.dataRevision >= 0
                ? root.slice(root.messages.gifs, root.count, line.index) : []

            Connections {
                target: root.messages.gifs
                function onDataChanged(topLeft, bottomRight) {
                    const first = line.index * root.perRow;
                    if (topLeft.row < first + root.perRow && bottomRight.row >= first)
                        ++line.dataRevision;
                }
            }
            readonly property var fit: root.fit(line.gifs, grid.width - (gridBar.reservesSpace ? gridBar.width + Theme.space8 : 0))

            objectName: "gifRow"
            height: line.fit.height
            spacing: root.gap
            ListView.onPooled: line.pooled = true
            ListView.onReused: line.pooled = false

            Repeater {
                model: line.gifs.length

                delegate: Item {
                    id: tile

                    required property int index

                    readonly property var gif: line.gifs[tile.index] ?? root.blank
                    readonly property real gifId: tile.gif.id
                    readonly property bool ready: tile.gif.source !== ""
                    readonly property bool moving: ((stage.item as Still)?.shown ?? false) || ((stage.item as Movie)?.shown ?? false)
                    property real activeGifId: -1

                    objectName: "gifTile"
                    width: line.fit.widths[tile.index] ?? 0
                    height: line.height
                    activeFocusOnTab: true
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Send GIF")
                    Keys.onReturnPressed: tile.choose()
                    Keys.onSpacePressed: tile.choose()
                    Keys.onDeletePressed: root.messages.removeGif(tile.gifId)

                    function syncFetch(): void {
                        if (line.pooled) {
                            if (tile.activeGifId >= 0 && tile.gif.progress >= 0)
                                root.messages.cancelGif(tile.activeGifId, false);
                            tile.activeGifId = -1;
                            return;
                        }
                        if (tile.gifId === tile.activeGifId)
                            return;
                        if (tile.activeGifId >= 0 && tile.gif.progress >= 0)
                            root.messages.cancelGif(tile.activeGifId, false);
                        tile.activeGifId = tile.gifId;
                        if (tile.gifId < 0)
                            return;
                        if (tile.gif.preview === "")
                            root.messages.fetchGif(tile.gifId, true);
                        if (!tile.ready && tile.gif.progress < 0)
                            root.messages.fetchGif(tile.gifId, false);
                    }

                    Component.onCompleted: tile.syncFetch()
                    onGifIdChanged: tile.syncFetch()
                    Connections {
                        target: line
                        function onPooledChanged() { tile.syncFetch(); }
                    }
                    Component.onDestruction: {
                        if (tile.gif.progress >= 0)
                            root.messages.cancelGif(tile.gifId, false);
                    }

                    RoundedClip {
                        anchors.fill: parent
                        radius: Theme.radiusSmall

                        Rectangle {
                            anchors.fill: parent
                            color: Theme.bgSecondary
                        }
                        Image {
                            objectName: "gifPreview"
                            anchors.fill: parent
                            visible: !tile.moving
                            source: tile.gif.preview
                            sourceSize: Qt.size(2 * tile.width, 2 * tile.height)
                            fillMode: Image.PreserveAspectFit
                            autoTransform: true
                            asynchronous: true
                        }
                        Loader {
                            id: stage
                            anchors.fill: parent
                            active: grid.visible && !line.pooled && tile.ready
                            sourceComponent: tile.gif.kind === "gif" ? stillTile : movieTile
                        }
                        Component {
                            id: stillTile
                            Still {
                                source: tile.gif.source
                            }
                        }
                        Component {
                            id: movieTile
                            Movie {
                                source: tile.gif.source
                            }
                        }
                        Rectangle {
                            objectName: "gifTileProgress"
                            visible: tile.gif.progress >= 0
                            anchors {
                                left: parent.left
                                bottom: parent.bottom
                            }
                            width: parent.width * Math.max(0, Math.min(1, tile.gif.progress))
                            height: 3
                            color: Theme.brand
                        }
                    }

                    Rectangle {
                        anchors.fill: parent
                        visible: tile.activeFocus
                        radius: Theme.radiusSmall
                        color: "transparent"
                        border {
                            width: 2
                            color: Theme.focusRing
                        }
                    }

                    HoverHandler {
                        id: hover
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: tile.choose()
                    }

                    IconButton {
                        objectName: "gifRemoveButton"
                        visible: hover.hovered || tile.activeFocus
                        anchors {
                            top: parent.top
                            right: parent.right
                            margins: Theme.space4
                        }
                        implicitWidth: 24
                        implicitHeight: 24
                        surfaceRadius: height / 2
                        iconSize: 12
                        iconColor: Theme.textOnAccent
                        restColor: Theme.overlayPanel
                        hoverColor: Theme.scrim
                        pressedColor: Theme.scrim
                        icon.source: "qrc:/icons/x.svg"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("Remove from saved GIFs")
                        Accessible.name: ToolTip.text
                        onClicked: root.messages.removeGif(tile.gifId)
                    }

                    function choose() {
                        if (!root.writable || !root.idle)
                            return;
                        root.messages.sendGif(tile.gifId);
                        root.sent();
                    }
                }
            }
        }
    }

    ListView {
        id: found
        objectName: "gifFound"
        anchors {
            fill: parent
            topMargin: searchBar.height
            bottomMargin: uploadBar.height + Theme.space8 + (attribution.visible ? attribution.height : 0)
        }
        visible: root.searching
        reuseItems: true
        clip: true
        spacing: root.gap
        boundsBehavior: Flickable.DragAndOvershootBounds
        model: Math.ceil(root.foundCount / root.perRow)
        ScrollBar.vertical: DiscordScrollBar {
            id: foundBar
            thin: true
        }
        // Later, outside the layout pass that moved the view: a new page
        // changes the rows this pass is laying out.
        onContentYChanged: Qt.callLater(root.nearEnd)
        onContentHeightChanged: Qt.callLater(root.nearEnd)

        delegate: Row {
            id: foundLine

            required property int index
            property bool pooled: false

            readonly property var gifs: root.foundRevision >= 0 ? root.slice(root.search.results, root.foundCount, foundLine.index) : []
            readonly property var fit: root.fit(foundLine.gifs, found.width - (foundBar.reservesSpace ? foundBar.width + Theme.space8 : 0))

            objectName: "gifFoundRow"
            height: foundLine.fit.height
            spacing: root.gap
            ListView.onPooled: foundLine.pooled = true
            ListView.onReused: foundLine.pooled = false

            Repeater {
                model: foundLine.gifs.length

                delegate: Item {
                    id: hit

                    required property int index

                    readonly property var gif: foundLine.gifs[hit.index] ?? root.blank
                    readonly property int position: foundLine.index * root.perRow + hit.index
                    readonly property bool moving: (hitStage.item as Movie)?.shown ?? false

                    objectName: "gifFoundTile"
                    width: foundLine.fit.widths[hit.index] ?? 0
                    height: foundLine.height
                    activeFocusOnTab: true
                    Accessible.role: Accessible.Button
                    Accessible.name: hit.gif.title !== "" ? qsTr("Send GIF %1").arg(hit.gif.title) : qsTr("Send GIF")
                    Keys.onReturnPressed: hit.choose()
                    Keys.onSpacePressed: hit.choose()

                    RoundedClip {
                        anchors.fill: parent
                        radius: Theme.radiusSmall

                        Rectangle {
                            anchors.fill: parent
                            color: Theme.bgSecondary
                        }
                        Image {
                            objectName: "gifFoundStill"
                            anchors.fill: parent
                            visible: !hit.moving
                            source: hit.gif.still
                            sourceSize: Qt.size(2 * hit.width, 2 * hit.height)
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                        }
                        Loader {
                            id: hitStage
                            anchors.fill: parent
                            active: found.visible && !foundLine.pooled && hit.gif.motion !== ""
                            sourceComponent: Movie {
                                source: hit.gif.motion
                            }
                        }
                    }

                    Rectangle {
                        anchors.fill: parent
                        visible: hit.activeFocus
                        radius: Theme.radiusSmall
                        color: "transparent"
                        border {
                            width: 2
                            color: Theme.focusRing
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: hit.choose()
                    }

                    function choose() {
                        if (!root.writable || !root.idle)
                            return;
                        const link = root.search.link(hit.position);
                        if (link === "")
                            return;
                        root.messages.sendLink(link);
                        root.sent();
                    }
                }
            }
        }
    }

    Text {
        id: attribution
        objectName: "gifAttribution"
        visible: root.searching
        anchors {
            left: parent.left
            right: parent.right
            bottom: uploadBar.top
            bottomMargin: Theme.space8
        }
        topPadding: Theme.space4
        horizontalAlignment: Text.AlignRight
        text: qsTr("Powered by KLIPY")
        color: Theme.textMuted
        font.pixelSize: Theme.fontCaption
    }
    Text {
        objectName: "gifSearchStatus"
        textFormat: Text.PlainText
        visible: root.searching && text !== ""
        anchors {
            fill: found
            margins: Theme.space24
        }
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: root.foundCount > 0 ? Text.AlignBottom : Text.AlignVCenter
        wrapMode: Text.Wrap
        text: root.searchStatus()
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
    }

    Text {
        objectName: "gifEmpty"
        visible: !root.searching && root.count === 0 && root.messages.gifsLoaded
        anchors {
            fill: grid
            margins: Theme.space24
        }
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        wrapMode: Text.Wrap
        text: qsTr("Upload a GIF or MP4, star a GIF in the chat, or send one to the Telegram bot to save it here")
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
    }
    Text {
        objectName: "gifLoading"
        visible: !root.searching && root.count === 0 && !root.messages.gifsLoaded
        anchors.centerIn: grid
        text: qsTr("Loading…")
        color: Theme.textMuted
        font.pixelSize: Theme.fontBody
    }

    Column {
        id: uploadBar
        objectName: "gifUploadBar"
        anchors {
            left: parent.left
            right: parent.right
            bottom: parent.bottom
        }
        spacing: Theme.space4

        Rectangle {
            objectName: "gifUploadProgress"
            width: parent.width
            height: Theme.space4
            color: Theme.bgSecondary
            opacity: root.messages.gifUploading ? 1 : 0

            Rectangle {
                width: parent.width * Math.max(0, Math.min(1, root.messages.gifUploadProgress))
                height: parent.height
                color: Theme.brand
            }
        }
        RowLayout {
            width: parent.width
            spacing: Theme.space8

            DiscordButton {
                id: uploadButton
                objectName: "gifUploadButton"
                text: qsTr("Upload GIF")
                variant: "neutral"
                compact: true
                enabled: !root.messages.gifUploading
                    && root.writable
                Accessible.name: qsTr("Upload a GIF or MP4")
                onClicked: {
                    root.interacted();
                    filePicker.open();
                }

                Rectangle {
                    anchors.fill: parent
                    color: "transparent"
                    radius: Theme.radiusControl
                    border.width: uploadButton.visualFocus ? 2 : 0
                    border.color: Theme.focusRing
                }
            }
            DiscordButton {
                id: cancelUploadButton
                objectName: "gifUploadCancel"
                visible: root.messages.gifUploading
                text: qsTr("Cancel")
                variant: "neutral"
                compact: true
                onClicked: root.messages.cancelGifUpload()

                Rectangle {
                    anchors.fill: parent
                    color: "transparent"
                    radius: Theme.radiusControl
                    border.width: cancelUploadButton.visualFocus ? 2 : 0
                    border.color: Theme.focusRing
                }
            }
            Text {
                objectName: "gifUploadStatus"
                Layout.fillWidth: true
                Layout.minimumHeight: Theme.controlHeightCompact
                verticalAlignment: Text.AlignVCenter
                text: {
                    if (root.messages.gifUploadError !== "")
                        return root.messages.gifUploadError;
                    if (!root.messages.gifUploading)
                        return qsTr("GIF or MP4. MP4 plays as a GIF without sound.");
                    if (root.messages.gifUploadProgress >= 1)
                        return qsTr("Processing animation…");
                    return qsTr("Uploading… %1%").arg(Math.round(root.messages.gifUploadProgress * 100));
                }
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                color: root.messages.gifUploadError !== "" ? Theme.dangerText : Theme.textMuted
                font.pixelSize: Theme.fontCaption
            }
        }
    }

    component Still: AnimatedImage {
        id: still

        readonly property bool shown: still.status === AnimatedImage.Ready

        objectName: "gifAnimation"
        playing: root.playbackWanted
        fillMode: Image.PreserveAspectFit
        autoTransform: true
        cache: false
    }

    component Movie: Item {
        id: movie

        property alias source: player.source
        property bool shown: false

        MediaPlayer {
            id: player
            objectName: "gifPlayer"
            autoPlay: root.playbackWanted
            loops: MediaPlayer.Infinite
            videoOutput: output
            onMediaStatusChanged: player.sync()
            onPlaybackStateChanged: {
                if (player.playbackState === MediaPlayer.PlayingState)
                    movie.shown = true;
            }
            Component.onCompleted: player.sync()

            function sync() {
                if (!root.playbackWanted)
                    player.pause();
                else if (player.mediaStatus !== MediaPlayer.NoMedia && player.mediaStatus !== MediaPlayer.InvalidMedia)
                    player.play();
            }
        }
        Connections {
            target: root
            function onPlaybackWantedChanged() {
                player.sync();
            }
        }
        VideoOutput {
            id: output
            objectName: "gifOutput"
            anchors.fill: parent
            visible: movie.shown
            fillMode: VideoOutput.PreserveAspectFit
        }
    }

    function slice(model: var, count: int, row: int): var {
        const gifs = [];
        const end = Math.min(count, (row + 1) * root.perRow);
        for (let index = row * root.perRow; index < end; ++index)
            gifs.push(model.get(index));
        return gifs;
    }

    function submit() {
        root.search.find(searchField.text);
    }

    function searchStatus(): string {
        switch (root.search.state) {
        case App.GifSearch.State.Loading:
            return qsTr("Searching…");
        case App.GifSearch.State.Limited:
            return qsTr("GIF search is busy. Try again in a little while.");
        case App.GifSearch.State.Unavailable:
            return qsTr("GIF search is unavailable right now");
        case App.GifSearch.State.Shown:
            return root.foundCount === 0 ? qsTr("No GIFs found") : "";
        case App.GifSearch.State.Empty:
        case App.GifSearch.State.LoadingMore:
            return "";
        }
        return "";
    }

    // Asks for the next page once the last row comes into sight.
    function nearEnd() {
        if (root.searching && root.search.hasMore && found.contentY + found.height >= found.contentHeight - found.height / 2)
            root.search.more();
    }

    function ratio(gif: var): real {
        return gif.width > 0 && gif.height > 0 ? gif.width / gif.height : 1;
    }

    function fit(gifs: var, width: real): var {
        if (gifs.length === 0 || width <= 0)
            return {
                height: 0,
                widths: []
            };
        const ratios = gifs.map(gif => root.ratio(gif));
        const sum = ratios.reduce((total, each) => total + each, 0);
        const room = width - root.gap * (gifs.length - 1);
        const cap = (width - root.gap * (root.perRow - 1)) / root.perRow;
        const full = gifs.length === root.perRow;
        const height = full ? room / sum : Math.min(cap, room / sum);
        const widths = ratios.map(each => Math.floor(each * height));
        if (full)
            widths[widths.length - 1] = room - widths.slice(0, -1).reduce((total, each) => total + each, 0);
        return {
            height: Math.round(height),
            widths: widths
        };
    }
}
