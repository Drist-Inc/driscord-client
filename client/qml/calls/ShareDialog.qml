pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Media media
    property bool publicationAllowed: true
    property int maxHeight: 0
    property int maxFps: 0
    property bool requestedEditMode: false
    property bool editMode: false
    readonly property bool browserChooser: Platform.isWeb && !root.editMode
    readonly property bool browserEdit: Platform.isWeb && root.editMode
    property size draftResolution: Qt.size(-1, -1)
    property int draftFps: 0
    property bool listedEditTarget: false
    property bool listedEditAudio: false
    property Item defaultParent: null

    readonly property CaptureTargets targets: root.media.captureTargets
    readonly property CaptureTargets audioTargets: root.media.audioTargets
    property int selectedIndex: -1
    property bool starting: false
    readonly property int thumbnailWidth: 240
    readonly property int thumbnailHeight: 150
    readonly property real actionButtonWidth: Math.max(
        cancelButton.implicitContentWidth + cancelButton.leftPadding + cancelButton.rightPadding,
        goLiveButton.implicitContentWidth + goLiveButton.leftPadding + goLiveButton.rightPadding)

    readonly property var qualityPresets: root.media.screenQualities
    readonly property int browserScreenFpsLimit: Platform.isWeb ? 60 : 0
    readonly property var fpsPresets: {
        const rates = root.qualityPresets[qualityCombo.currentIndex]?.frameRates ?? []
        return root.browserScreenFpsLimit > 0 ? rates.filter(fps => fps <= root.browserScreenFpsLimit) : rates
    }
    readonly property var qualityItems: root.qualityPresets.map(preset => ({
                label: preset.label,
                enabled: root.maxHeight <= 0 || preset.h <= root.maxHeight
            }))
    readonly property var fpsItems: root.fpsPresets.map(fps => ({
                label: String(fps),
                enabled: root.maxFps <= 0 || fps <= root.maxFps
            }))
    readonly property string limitHint: {
        const parts = []
        if (root.maxHeight > 0)
            parts.push(qsTr("%1p").arg(root.maxHeight))
        if (root.maxFps > 0)
            parts.push(qsTr("%1 FPS").arg(root.maxFps))
        return parts.length === 0 ? "" : qsTr("This channel limits streams to %1.").arg(parts.join(", "))
    }

    objectName: "shareDialog"
    title: root.editMode ? qsTr("Stream Settings") : qsTr("Share Screen")
    constrainHeightToOverlay: true
    preferredWidth: Platform.isWeb
        ? Math.max(root.browserEdit ? 400 : 680, footerFlow.implicitWidth + Theme.space24 * 2)
        : Math.max(680, Theme.dp(680))
    preferredHeight: Platform.isWeb
        ? Math.max(root.browserEdit ? 144 : 240,
            root.header.implicitHeight + root.contentItem.implicitHeight + root.footer.height + root.spacing * 2)
        : Math.max(480, root.header.implicitHeight + shareTargetGrid.cellHeight + Theme.space24 * 2
            + (root.limitHint !== "" ? shareLimitHint.implicitHeight + Theme.space16 : 0)
            + root.footer.implicitHeight + Theme.space16)
    padding: 0
    topPadding: 0
    bottomPadding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    Component.onCompleted: defaultParent = parent
    onClosed: if (root.defaultParent) root.parent = root.defaultParent

    contentItem: ColumnLayout {
        spacing: Theme.space8
        clip: true

        Text {
            objectName: "shareBrowserHint"
            visible: root.browserChooser
            text: qsTr("Your browser will ask you to choose a tab, window, or entire screen.")
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
            wrapMode: Text.Wrap
            verticalAlignment: Text.AlignVCenter
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.fontBody * 3
            Layout.leftMargin: Theme.space24
            Layout.rightMargin: Theme.space24
            Layout.topMargin: Theme.space16
            Layout.bottomMargin: Theme.space16
        }

        GridView {
            id: shareTargetGrid
            objectName: "shareTargetGrid"
            visible: !Platform.isWeb
            model: root.targets
            readonly property bool contentOverflows: root.targets.count > 0
                && Math.ceil(root.targets.count / 3) * cellHeight > height
            cellWidth: Math.max(1, Math.floor((width - (!Platform.isMobile && contentOverflows
                ? shareTargetScrollBar.width + Theme.space8 : 0)) / 3)); cellHeight: Math.max(130, Theme.dp(104))
            clip: true
            boundsBehavior: Flickable.DragAndOvershootBounds
            ScrollBar.vertical: DiscordScrollBar {
                id: shareTargetScrollBar
                objectName: "shareTargetScrollBar"
                x: shareTargetGrid.width - width
                y: 0
                height: shareTargetGrid.height
            }

            delegate: Item {
                id: targetTile
                required property int index
                required property string name
                required property string thumbnail
                required property bool portal
                width: Math.max(1, shareTargetGrid.cellWidth - Theme.space4); height: shareTargetGrid.cellHeight - Theme.space8

                Rectangle {
                    readonly property bool selected: root.selectedIndex === targetTile.index
                    anchors.fill: parent
                    radius: Theme.radiusControl
                    color: selected ? Theme.bgSelected : (targetArea.containsMouse ? Theme.bgHover : Theme.bgTertiary)
                    border {
                        color: selected ? Theme.brand
                                        : (targetArea.containsMouse ? Theme.bgSelected : "transparent")
                        width: selected ? 2 : 1
                    }

                    ColumnLayout {
                        spacing: Theme.space4
                        anchors { fill: parent; margins: Theme.space8 }

                        Image {
                            objectName: "shareTargetThumbnail"
                            visible: !targetTile.portal
                            source: targetTile.thumbnail
                            sourceSize: Qt.size(root.thumbnailWidth, root.thumbnailHeight)
                            fillMode: Image.PreserveAspectFit
                            cache: false
                            asynchronous: true
                            smooth: true
                            Layout.fillWidth: true; Layout.fillHeight: true
                        }
                        Item {
                            visible: targetTile.portal
                            Layout.fillWidth: true; Layout.fillHeight: true
                            IconBox {
                                anchors.centerIn: parent
                                source: targetTile.portal ? "qrc:/icons/monitor.svg" : ""
                                color: Theme.textMuted
                                size: 40
                            }
                        }

                        Text {
                            text: targetTile.name
                            textFormat: Text.PlainText
                            color: Theme.textNormal; font.pixelSize: Theme.fontSm
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                        Text {
                            visible: targetTile.portal
                            text: qsTr("Chosen in the system dialog")
                            color: Theme.textDim; font.pixelSize: Theme.fontXs
                            elide: Text.ElideRight
                            horizontalAlignment: Text.AlignHCenter
                            Layout.fillWidth: true
                        }
                    }

                    MouseArea {
                        id: targetArea
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.selectedIndex = targetTile.index
                        enabled: !root.starting
                        onDoubleClicked: {
                            root.selectedIndex = targetTile.index
                            root.goLive()
                        }
                    }
                }
            }
            Layout.fillWidth: true; Layout.fillHeight: true
            Layout.minimumHeight: Math.min(shareTargetGrid.cellHeight,
                Math.max(Theme.dp(84), root.availableHeight
                    - (root.limitHint !== "" ? shareLimitHint.implicitHeight + Theme.space16 : 0)
                    - (root.browserScreenFpsLimit > 0 ? shareBrowserLimitHint.implicitHeight + Theme.space16 : 0)
                    - Theme.space24))
            Layout.leftMargin: root.width < Theme.dp(560) ? Theme.space12 : Theme.space24
            Layout.rightMargin: root.width < Theme.dp(560) ? Theme.space12 : Theme.space24
            Layout.topMargin: root.width < Theme.dp(560) ? Theme.space12 : Theme.space24
            Layout.bottomMargin: (root.limitHint !== "" || root.browserScreenFpsLimit > 0)
                ? Theme.space4 : (root.width < Theme.dp(560) ? Theme.space12 : Theme.space24)
        }

        Text {
            id: shareLimitHint
            objectName: "shareLimitHint"
            textFormat: Text.PlainText
            visible: root.limitHint !== ""
            text: root.limitHint
            color: Theme.textMuted
            font.pixelSize: Theme.fontSm
            wrapMode: Text.Wrap
            Layout.fillWidth: true
            Layout.leftMargin: root.width < Theme.dp(560) ? Theme.space12 : Theme.space24
            Layout.rightMargin: root.width < Theme.dp(560) ? Theme.space12 : Theme.space24
            Layout.bottomMargin: Theme.space8
        }

        Rectangle {
            id: shareBrowserLimitHint
            objectName: "shareBrowserLimitHint"
            visible: root.browserScreenFpsLimit > 0
            implicitHeight: browserLimitText.implicitHeight + Theme.space16
            color: Theme.yellowSoft
            radius: Theme.radiusControl
            Layout.fillWidth: true
            Layout.leftMargin: Theme.space24
            Layout.rightMargin: Theme.space24

            Text {
                id: browserLimitText
                textFormat: Text.PlainText
                anchors.centerIn: parent
                width: parent.width - Theme.space24
                text: qsTr("Browser streams are limited to %1 FPS.")
                    .arg(root.browserScreenFpsLimit)
                color: Theme.yellow
                font.pixelSize: Theme.fontBody
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
        }
    }

    footer: Rectangle {
        readonly property bool narrowFooter: root.width < Theme.dp(560)
        color: Theme.bgSecondary
        implicitHeight: narrowFooter ? footerFlow.implicitHeight + Theme.space16 : Math.max(64, footerFlow.implicitHeight + Theme.space16)
        height: implicitHeight
        radius: Theme.radiusSurface

        GridLayout {
            id: footerFlow
            objectName: "shareDialogFooter"
            columns: parent.narrowFooter ? 1 : 2
            columnSpacing: Theme.space12
            rowSpacing: Theme.space8
            anchors {
                fill: parent
                leftMargin: parent.narrowFooter ? Theme.space16 : Theme.space24
                rightMargin: parent.narrowFooter ? Theme.space16 : Theme.space24
                topMargin: Theme.space8
                bottomMargin: Theme.space8
            }

            GridLayout {
                id: footerRow
                columns: footerFlow.columns === 1 ? 2 : 3
                columnSpacing: footerFlow.columns === 1 ? Theme.space8 : Theme.space12
                rowSpacing: Theme.space8
                Layout.fillWidth: true
                Layout.minimumWidth: 0

                LabeledCombo {
                    id: qualityCombo
                    objectName: "shareQuality"
                    label: qsTr("Quality")
                    boxWidth: Theme.dp(88)
                    model: root.qualityItems
                    textRole: "label"
                    enabledRole: "enabled"
                    currentIndex: 0
                    enabled: !root.starting
                    Layout.fillWidth: footerFlow.columns === 1
                    onActivated: index => {
                        const preset = root.qualityPresets[index]
                        root.draftResolution = Qt.size(preset.w, preset.h)
                        if (!root.editMode)
                            root.media.screenResolution = root.draftResolution
                        root.restoreFrameRateSelection()
                    }
                }
                LabeledCombo {
                    id: fpsCombo
                    objectName: "shareFps"
                    label: qsTr("FPS")
                    boxWidth: Theme.dp(68)
                    model: root.fpsItems
                    textRole: "label"
                    enabledRole: "enabled"
                    currentIndex: Math.max(0, root.fpsPresets.indexOf(root.media.screenFps))
                    enabled: !root.starting
                    Layout.fillWidth: footerFlow.columns === 1
                    onActivated: index => {
                        const preset = root.qualityPresets[qualityCombo.currentIndex]
                        const fps = root.fpsPresets[index]
                        root.draftResolution = Qt.size(preset.w, preset.h)
                        root.draftFps = fps
                        if (!root.editMode) {
                            root.media.screenResolution = root.draftResolution
                            root.media.screenFps = fps
                        }
                    }
                }

                LabeledCombo {
                    id: audioTargetCombo
                    objectName: "shareAudioSource"
                    visible: !root.browserEdit
                    label: qsTr("Audio")
                    boxWidth: footerFlow.columns === 1 ? Theme.dp(120) : Theme.dp(160)
                    model: root.audioTargets
                    textRole: "name"
                    enabled: !root.starting
                    Layout.columnSpan: footerFlow.columns === 1 ? 2 : 1
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                }
            }

            RowLayout {
                spacing: Theme.space8
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                Layout.topMargin: footerFlow.columns === 2 ? Theme.space16 : 0

                DiscordButton {
                    id: cancelButton
                    objectName: "shareCancelButton"
                    implicitHeight: Theme.controlHeightCompact
                    font.pixelSize: Theme.fontBody
                    text: qsTr("Cancel")
                    variant: "neutral"
                    Layout.preferredWidth: root.actionButtonWidth
                    Layout.minimumWidth: root.actionButtonWidth
                    onClicked: root.reject()
                    enabled: !root.starting
                }
                DiscordButton {
                    id: goLiveButton
                    objectName: "shareGoLiveButton"
                    variant: "primary"
                    implicitHeight: Theme.controlHeightCompact
                    font.pixelSize: Theme.fontBody
                    text: root.editMode ? qsTr("Apply") : root.browserChooser ? qsTr("Choose source") : qsTr("Start")
                    enabled: root.publicationAllowed && !root.starting
                        && (root.browserEdit ? root.media.sharing : root.selectedIndex >= 0)
                    Layout.preferredWidth: root.actionButtonWidth
                    Layout.minimumWidth: root.actionButtonWidth
                    onClicked: root.goLive()
                }
            }
        }
    }

    onAboutToShow: {
        editMode = requestedEditMode
        requestedEditMode = false
        starting = false
        listedEditTarget = false
        listedEditAudio = false
        selectedIndex = -1
        draftResolution = editMode && !root.browserEdit ? root.media.sharingResolution : root.media.screenResolution
        draftFps = editMode && !root.browserEdit ? root.media.sharingFps : root.media.screenFps
        restoreQualitySelection()
        if (!root.browserEdit) {
            audioTargetCombo.currentIndex = editMode ? root.media.sharingAudioTarget() : 0
            root.media.refreshCaptureTargets(thumbnailWidth, thumbnailHeight)
        }
    }

    onQualityItemsChanged: {
        if (root.opened)
            qualityRestore.restart()
    }

    onFpsItemsChanged: {
        if (root.opened)
            root.restoreFrameRateSelection()
    }

    Timer {
        id: qualityRestore
        interval: 0
        onTriggered: root.restoreQualitySelection()
    }

    Connections {
        target: root.targets
        function onListed() {
            if (!root.editMode) {
                root.selectedIndex = root.targets.preselected
            } else if (!root.listedEditTarget) {
                root.selectedIndex = root.media.sharingTarget()
                root.listedEditTarget = true
            }
        }
    }

    Connections {
        target: root.audioTargets
        function onListed() {
            if (!root.editMode) {
                audioTargetCombo.currentIndex = 0
            } else if (!root.listedEditAudio) {
                audioTargetCombo.currentIndex = root.media.sharingAudioTarget()
                root.listedEditAudio = true
            }
        }
    }

    Connections {
        target: root.media
        function onScreenFpsChanged() {
            if (root.opened)
                root.restoreFrameRateSelection()
        }
        function onSharingStartFinished(started) {
            if (!root.starting)
                return
            root.starting = false
            if (started) {
                root.close()
            }
        }
        function onSharingChanged() {
            if (root.visible && root.editMode && !root.media.sharing) {
                root.starting = false
                root.close()
            }
        }
    }

    component LabeledCombo: ColumnLayout {
        id: labeledCombo
        signal activated(int index)
        property alias label: caption.text
        property alias model: box.model
        property alias textRole: box.textRole
        property alias enabledRole: box.enabledRole
        property alias currentIndex: box.currentIndex
        property int boxWidth: Theme.dp(80)
        spacing: Theme.space2
        Layout.preferredWidth: boxWidth
        Layout.minimumWidth: Math.min(boxWidth, Theme.dp(60))
        Text {
            id: caption
            textFormat: Text.PlainText
            color: Theme.textMuted
            font.pixelSize: Theme.fontXs
            Layout.fillWidth: true
        }
        DiscordComboBox {
            id: box
            compact: true
            onActivated: index => labeledCombo.activated(index)
            Layout.fillWidth: true
        }
    }

    function savedQualityIndex(): int {
        const size = root.draftResolution.width > 0 ? root.draftResolution : root.media.screenResolution
        const index = root.qualityPresets.findIndex(preset => preset.w === size.width && preset.h === size.height)
        return Math.max(0, index)
    }

    function restoreQualitySelection() {
        qualityCombo.currentIndex = root.savedQualityIndex()
        if (!root.qualityItems[qualityCombo.currentIndex]?.enabled)
            qualityCombo.currentIndex = Math.max(0, root.qualityItems.findIndex(item => item.enabled))
        const preset = root.qualityPresets[qualityCombo.currentIndex]
        if (preset)
            root.draftResolution = Qt.size(preset.w, preset.h)
        root.restoreFrameRateSelection()
    }

    function restoreFrameRateSelection() {
        const savedFps = root.draftFps > 0 ? root.draftFps : root.media.screenFps
        const index = root.fpsPresets.findIndex((fps, i) => fps <= savedFps && root.fpsItems[i].enabled)
        fpsCombo.currentIndex = index >= 0 ? index : root.fpsItems.findIndex(item => item.enabled)
        if (root.draftFps <= 0 && root.fpsPresets[fpsCombo.currentIndex])
            root.draftFps = root.fpsPresets[fpsCombo.currentIndex]
    }

    function openForEditing(anchor) {
        if (!root.media.sharing)
            return
        requestedEditMode = true
        if (anchor)
            root.parent = anchor
        open()
    }

    function goLive() {
        if (!root.publicationAllowed)
            return
        if (root.starting || (!root.browserEdit && (root.selectedIndex < 0 || root.selectedIndex >= root.targets.count))) return
        if (!root.qualityItems[qualityCombo.currentIndex]?.enabled)
            root.restoreQualitySelection()
        if (!root.fpsItems[fpsCombo.currentIndex]?.enabled)
            root.restoreFrameRateSelection()
        const q = root.qualityPresets[qualityCombo.currentIndex]
        const fps = root.fpsPresets[fpsCombo.currentIndex]
        if (!q || !fps) return
        root.starting = true
        if (root.editMode)
            root.media.updateSharing(root.selectedIndex, q.w, q.h, fps, audioTargetCombo.currentIndex)
        else
            root.media.startSharing(root.selectedIndex, q.w, q.h, fps, audioTargetCombo.currentIndex)
    }
}
