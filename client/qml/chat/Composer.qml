pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import driscord
import driscord as App

// Telegram's input panel: the paperclip, a round field that grows with its
// text, the smile that opens the emoji and GIF panel, and a round send button
// once there is something to send. A reply or an edit shows its bar above the
// text; uploads wait above both. Where nothing can be written a bar says why.
Item {
    id: root

    required property App.Messages messages
    required property App.AvatarTint avatarTint

    property string text: ""
    property bool mobile: Platform.isMobile
    property bool voiceChannelChat: false
    readonly property bool stackedControls: root.mobile && root.width < 5 * Theme.touchTarget

    readonly property int remaining: root.messages.remaining(input.serializedText)
    readonly property bool over: root.remaining < 0
    readonly property bool writable: root.messages.composer === App.Messages.Composer.Ready || root.messages.composer === App.Messages.Composer.Refused
    readonly property bool inputAvailable: root.writable || root.messages.composer === App.Messages.Composer.Pending
    readonly property bool cooling: root.messages.sending === App.Messages.Sending.Cooling
    readonly property bool editing: root.messages.composing === App.Messages.Composing.Edit
    readonly property bool aiming: root.messages.composing !== App.Messages.Composing.New
    readonly property bool filled: root.editing || input.text.trim() !== "" || root.readyUploads > 0
    readonly property string aimKey: root.messages.composing + ":" + root.messages.aimed.id
    property int readyUploads: 0
    // A send the cooldown refused: the hint stays until the cooldown ends.
    property bool held: false
    property string stash: ""
    property string pendingDraft: ""
    property int shownComposing: App.Messages.Composing.New

    signal emojiRequested(Item anchor)
    signal jumpRequested(real messageId)

    objectName: "composer"
    implicitHeight: column.implicitHeight

    onCoolingChanged: if (!root.cooling)
        root.held = false
    onAimKeyChanged: root.follow()
    onTextChanged: if (input && root.text !== input.serializedText)
        input.setSerializedText(root.text)
    Component.onCompleted: {
        input.setSerializedText(root.text);
        root.follow();
        root.countReady();
    }

    Connections {
        target: root.messages
        function onSent() {
            root.pendingDraft = "";
        }
        function onSendFailed() {
            if (root.pendingDraft !== "") {
                input.setSerializedText(root.pendingDraft + (input.serializedText !== "" ? "\n" + input.serializedText : ""));
                root.pendingDraft = "";
            }
        }
    }
    Connections {
        target: root.messages.uploads
        function onRowsInserted() {
            root.countReady();
        }
        function onRowsRemoved() {
            root.countReady();
        }
        function onDataChanged() {
            root.countReady();
        }
        function onModelReset() {
            root.countReady();
        }
    }

    FileDialog {
        id: picker
        objectName: "composerFilePicker"
        fileMode: FileDialog.OpenFiles
        onAccepted: root.attachFiles(selectedFiles)
    }

    ColumnLayout {
        id: column
        anchors {
            left: parent.left
            right: parent.right
        }
        spacing: Theme.space8

        Bar {
            objectName: "composerRefusedBar"
            visible: root.messages.composer === App.Messages.Composer.Refused
            text: qsTr("You can't message this user.")
        }
        Bar {
            objectName: "composerReadOnlyBar"
            visible: root.messages.composer === App.Messages.Composer.ReadOnly
            text: qsTr("You do not have permission to send messages in this channel.")
        }
        Bar {
            objectName: "composerBlockedBar"
            visible: root.messages.composer === App.Messages.Composer.Blocked
            text: qsTr("You blocked %1. Neither of you can send messages here.").arg(root.messages.title)
            action: qsTr("Unblock")
            onTriggered: root.messages.unblock(root.messages.peerId)
        }

        RowLayout {
            id: inputRow
            visible: root.inputAvailable
            spacing: root.mobile ? Theme.space4 : Theme.space8
            Layout.fillWidth: true

            Rectangle {
                id: field
                objectName: "composerField"
                implicitHeight: fieldColumn.implicitHeight
                radius: Theme.cornerRadius(Theme.radiusComposer)
                color: Theme.classicChrome ? Theme.classicFieldBg : Theme.bgCard
                border {
                    width: root.over ? 1 : 0
                    color: Theme.danger
                }
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignBottom

                ClassicBevel {
                    anchors.fill: parent
                    visible: Theme.classicChrome && !root.over
                    raised: false
                }

                ColumnLayout {
                    id: fieldColumn
                    anchors {
                        left: parent.left
                        right: parent.right
                    }
                    spacing: 0

                    ListView {
                        id: chips
                        objectName: "composerUploads"
                        visible: count > 0
                        implicitHeight: 144
                        orientation: ListView.Horizontal
                        spacing: Theme.space8
                        leftMargin: 14
                        rightMargin: 14
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.horizontal: DiscordScrollBar { policy: ScrollBar.AlwaysOff }
                        model: root.messages.uploads
                        Layout.fillWidth: true
                        Layout.topMargin: Theme.space4

                        delegate: Item {
                            id: chip

                            required property var model

                            readonly property bool uploading: chip.model.state === App.Messages.UploadState.Uploading
                            readonly property bool failed: chip.model.state === App.Messages.UploadState.Failed

                            objectName: "uploadChip"
                            width: 150
                            height: chips.height

                            Rectangle {
                                objectName: "uploadChipFrame"
                                anchors {
                                    fill: parent
                                    topMargin: 10
                                    bottomMargin: Theme.space8
                                }
                                radius: Theme.radiusControl
                                color: Theme.bgPrimary
                                border {
                                    width: chip.failed ? 1 : 0
                                    color: Theme.danger
                                }

                                RoundedClip {
                                    id: thumb
                                    anchors {
                                        left: parent.left
                                        right: parent.right
                                        top: parent.top
                                        margins: Theme.space8
                                    }
                                    height: 72
                                    radius: Theme.radiusSmall

                                    Rectangle {
                                        anchors.fill: parent
                                        color: Theme.bgSecondary
                                    }
                                    IconBox {
                                        visible: chip.model.thumbnail === "" && !chip.uploading
                                        anchors.centerIn: parent
                                        source: "qrc:/icons/file.svg"
                                        color: Theme.textMuted
                                        size: 26
                                    }
                                    Image {
                                        objectName: "uploadChipThumbnail"
                                        anchors.fill: parent
                                        source: chip.model.thumbnail
                                        sourceSize: Qt.size(268, 144)
                                        fillMode: Image.PreserveAspectCrop
                                        autoTransform: true
                                        asynchronous: true
                                    }
                                    Text {
                                        objectName: "uploadChipPercent"
                                        textFormat: Text.PlainText
                                        visible: chip.uploading
                                        anchors.centerIn: parent
                                        text: qsTr("%1%").arg(Math.round(chip.model.progress * 100))
                                        color: Theme.textNormal
                                        style: Text.Outline
                                        styleColor: Theme.bgSecondary
                                        font.pixelSize: Theme.fontCaption
                                    }
                                }
                                Text {
                                    id: chipName
                                    objectName: "uploadChipName"
                                    anchors {
                                        left: parent.left
                                        right: parent.right
                                        top: thumb.bottom
                                        leftMargin: Theme.space8
                                        rightMargin: Theme.space8
                                        topMargin: 6
                                    }
                                    text: chip.model.name
                                    textFormat: Text.PlainText
                                    color: Theme.textNormal
                                    elide: Text.ElideMiddle
                                    font.pixelSize: Theme.fontCaption
                                }
                                Item {
                                    anchors {
                                        left: parent.left
                                        right: parent.right
                                        top: chipName.bottom
                                        bottom: parent.bottom
                                        leftMargin: Theme.space8
                                        rightMargin: Theme.space8
                                    }

                                    Text {
                                        objectName: "uploadChipDetail"
                                        visible: !chip.uploading
                                        anchors {
                                            left: parent.left
                                            right: parent.right
                                            verticalCenter: parent.verticalCenter
                                        }
                                        text: chip.failed ? chip.model.problem : chip.model.sizeText
                                        textFormat: Text.PlainText
                                        color: chip.failed ? Theme.dangerText : Theme.textMuted
                                        elide: Text.ElideRight
                                        font.pixelSize: Theme.fontSm
                                    }
                                    Rectangle {
                                        objectName: "uploadChipProgress"
                                        visible: chip.uploading
                                        anchors {
                                            left: parent.left
                                            right: parent.right
                                            verticalCenter: parent.verticalCenter
                                        }
                                        height: 4
                                        radius: height / 2
                                        color: Theme.neutral

                                        Rectangle {
                                            objectName: "uploadChipProgressFill"
                                            width: parent.width * Math.max(0, Math.min(1, chip.model.progress))
                                            height: parent.height
                                            radius: height / 2
                                            color: Theme.brand
                                        }
                                    }
                                }
                                IconButton {
                                    objectName: "uploadChipRemove"
                                    anchors {
                                        top: parent.top
                                        right: parent.right
                                        margins: Theme.space4
                                    }
                                    implicitWidth: root.mobile ? Theme.touchTarget : 24
                                    implicitHeight: implicitWidth
                                    iconSize: 14
                                    iconColor: Theme.red
                                    restColor: Theme.popup
                                    icon.source: "qrc:/icons/x.svg"
                                    ToolTip.visible: hovered
                                    ToolTip.text: chip.uploading ? qsTr("Cancel upload") : qsTr("Remove attachment")
                                    Accessible.name: ToolTip.text
                                    onClicked: root.messages.detach(chip.model.id)
                                }
                            }
                        }
                    }
                    DiscordButton {
                        objectName: "sendTextOnly"
                        text: qsTr("Send text only")
                        visible: chips.visible && !root.editing && input.text.trim() !== ""
                        enabled: root.writable && !root.over && root.messages.sending === App.Messages.Sending.Idle
                        variant: "neutral"
                        compact: true
                        Layout.alignment: Qt.AlignRight
                        Layout.rightMargin: 14
                        onClicked: root.submit(false)
                    }
                    Rectangle {
                        visible: chips.visible
                        color: Theme.divider
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        Layout.leftMargin: 14
                        Layout.rightMargin: 14
                    }

                    Item {
                        id: aimBar
                        objectName: "composerAimBar"
                        visible: root.aiming
                        implicitHeight: Math.max(root.mobile ? Math.max(46, Theme.touchTarget + Theme.space8) : Theme.dp(46),
                            aimRow.implicitHeight + 6)
                        Layout.fillWidth: true

                        RowLayout {
                            id: aimRow
                            anchors {
                                fill: parent
                                leftMargin: 14
                                rightMargin: 6
                                topMargin: 6
                            }
                            spacing: 10

                            IconBox {
                                objectName: "composerAimIcon"
                                source: root.editing ? "qrc:/icons/pencil.svg" : "qrc:/icons/reply.svg"
                                color: Theme.linkText
                                size: 20
                            }
                            Rectangle {
                                color: Theme.brand
                                radius: 1
                                Layout.preferredWidth: 2
                                Layout.fillHeight: true
                                Layout.topMargin: Theme.space4
                                Layout.bottomMargin: Theme.space4
                            }
                            Column {
                                spacing: 0
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter

                                Text {
                                    objectName: "composerAimTitle"
                                    width: parent.width
                                    text: root.editing ? qsTr("Edit message") : qsTr("Reply to %1").arg(root.messages.aimed.displayName)
                                    textFormat: Text.PlainText
                                    color: Theme.linkText
                                    elide: Text.ElideRight
                                    font {
                                        pixelSize: Theme.fontMd
                                        weight: Font.DemiBold
                                    }
                                }
                                Text {
                                    objectName: "composerAimExcerpt"
                                    width: parent.width
                                    text: root.messages.aimed.excerpt
                                    textFormat: Text.PlainText
                                    color: Theme.textMuted
                                    elide: Text.ElideRight
                                    maximumLineCount: 1
                                    font.pixelSize: Theme.fontBody
                                }

                                TapHandler {
                                    objectName: "composerAimJump"
                                    onTapped: root.jumpRequested(root.messages.aimed.id)
                                }
                                HoverHandler {
                                    cursorShape: Qt.PointingHandCursor
                                }
                            }
                            IconButton {
                                objectName: "composerAimClose"
                                implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                                implicitHeight: implicitWidth
                                surfaceRadius: height / 2
                                iconSize: 18
                                iconColor: Theme.textMuted
                                icon.source: "qrc:/icons/x.svg"
                                ToolTip.visible: hovered
                                ToolTip.text: root.editing ? qsTr("Cancel editing") : qsTr("Cancel reply")
                                Accessible.name: ToolTip.text
                                onClicked: root.messages.composeNew()
                            }
                        }
                    }

                    GridLayout {
                        id: fieldControls
                        columns: 4
                        columnSpacing: Theme.space2
                        rowSpacing: 0
                        Layout.fillWidth: true
                        Layout.leftMargin: root.stackedControls ? Theme.space12 : attachButton.visible ? Theme.space4 : 18
                        Layout.rightMargin: Theme.space4

                        IconButton {
                            id: attachButton
                            objectName: "composerAttachButton"
                            parent: root.stackedControls ? compactActions : fieldControls
                            implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                            implicitHeight: implicitWidth
                            visible: root.messages.canAttach && !root.editing
                            enabled: root.writable && chips.count < root.messages.maxUploads
                            surfaceRadius: height / 2
                            iconSize: 22
                            iconColor: Theme.textMuted
                            icon.source: "qrc:/icons/paperclip.svg"
                            Accessible.name: qsTr("Attach files")
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: root.mobile ? 0 : Theme.space4
                            Layout.row: 0
                            Layout.column: 0
                            onClicked: Platform.isWeb ? root.messages.pickBrowserAttachments() : picker.open()
                            Loader {
                                active: attachButton.hovered
                                sourceComponent: PlainToolTip {
                                    parent: attachButton
                                    visible: true
                                    text: attachButton.enabled ? qsTr("Attach files")
                                        : qsTr("No more than %1 files in a message").arg(root.messages.maxUploads)
                                }
                            }
                        }
                        ChatInput {
                            avatarTint: root.avatarTint
                            id: input
                            objectName: "composerInput"
                            mentionAnchor: root.mobile ? inputRow : input
                            messages: root.messages
                            cancellable: root.aiming
                            placeholderText: root.messages.place === App.Messages.Place.Direct ? qsTr("Message @%1").arg(root.messages.title)
                                : root.voiceChannelChat || root.messages.place === App.Messages.Place.Group
                                    ? qsTr("Message %1").arg(root.messages.title) : qsTr("Message #%1").arg(root.messages.title)
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.alignment: Qt.AlignVCenter
                            Layout.row: 0
                            Layout.column: 1
                            onSubmitted: root.submit()
                            onCancelled: root.messages.composeNew()
                            onUpAtEmpty: root.messages.editLast()
                            onSerializedTextChanged: if (!input.settingSerializedText)
                                root.text = input.serializedText
                            onSerializedTextLoaded: root.text = input.serializedText
                        }
                        Text {
                            objectName: "composerCounter"
                            textFormat: Text.PlainText
                            visible: !root.mobile && root.remaining <= 200
                            text: root.remaining
                            color: root.over ? Theme.dangerText : Theme.textMuted
                            verticalAlignment: Text.AlignVCenter
                            font {
                                pixelSize: Theme.fontCaption
                                bold: root.over
                            }
                            Layout.alignment: Qt.AlignBottom
                            Layout.preferredHeight: Theme.controlHeight
                            Layout.leftMargin: Theme.space4
                            Layout.rightMargin: Theme.space4
                            Layout.row: 0
                            Layout.column: 2
                        }
                        IconButton {
                            id: emojiButton
                            objectName: "composerEmojiButton"
                            parent: root.stackedControls ? compactActions : fieldControls
                            implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeightCompact
                            implicitHeight: implicitWidth
                            surfaceRadius: height / 2
                            iconSize: 22
                            iconColor: Theme.textMuted
                            icon.source: "qrc:/icons/smile.svg"
                            hoverEnabled: !root.mobile
                            Accessible.name: root.writable && root.messages.canAttach && !root.editing ? qsTr("Emoji and GIFs") : qsTr("Emoji")
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: root.mobile ? 0 : Theme.space4
                            Layout.row: 0
                            Layout.column: root.stackedControls ? 2 : 3
                            onClicked: root.emojiRequested(emojiButton)
                        }
                    }
                    GridLayout {
                        id: compactActions
                        objectName: "composerCompactActions"
                        visible: root.stackedControls
                        columns: 4
                        columnSpacing: Theme.space4
                        rowSpacing: 0
                        Layout.fillWidth: true
                        Layout.leftMargin: Theme.space4
                        Layout.rightMargin: Theme.space4
                        Layout.bottomMargin: Theme.space4

                        Item {
                            Layout.row: 0
                            Layout.column: 1
                            Layout.fillWidth: true
                        }
                    }
                }
            }

            AbstractButton {
                id: sendButton
                objectName: "composerSendButton"
                parent: root.stackedControls ? compactActions : inputRow
                visible: root.filled
                enabled: root.writable
                implicitWidth: root.mobile ? Theme.touchTarget : Theme.controlHeight
                implicitHeight: implicitWidth
                hoverEnabled: true
                ToolTip.visible: sendButton.hovered
                ToolTip.text: root.editing ? qsTr("Save") : qsTr("Send message")
                Accessible.name: ToolTip.text
                Layout.alignment: Qt.AlignBottom
                Layout.row: 0
                Layout.column: 3
                onClicked: root.submit()
                onVisibleChanged: if (sendButton.visible)
                    popIn.restart()

                ScaleAnimator {
                    id: popIn
                    target: sendButton
                    from: Theme.surfaceStartScale
                    to: 1
                    duration: Theme.animNormal
                    easing.type: Theme.easeStandard
                }
                HoverHandler {
                    cursorShape: Qt.PointingHandCursor
                }

                background: Rectangle {
                    radius: width / 2
                    color: !sendButton.enabled ? Theme.bgTertiary
                         : sendButton.down ? Theme.brandActive : sendButton.hovered ? Theme.brandHover : Theme.brand
                    border {
                        width: sendButton.visualFocus ? 2 : 0
                        color: Theme.focusRing
                    }
                }
                contentItem: Item {
                    IconBox {
                        anchors.centerIn: parent
                        source: root.editing ? "qrc:/icons/check.svg" : "qrc:/icons/send.svg"
                        color: sendButton.enabled ? Theme.textOnAccent : Theme.textMuted
                        size: 20
                    }
                }
            }
        }

        Text {
            objectName: "composerMobileCounter"
            textFormat: Text.PlainText
            visible: root.mobile && root.inputAvailable && root.remaining <= 200
            text: root.remaining
            color: root.over ? Theme.dangerText : Theme.textMuted
            font { pixelSize: Theme.fontCaption; bold: root.over }
            Layout.alignment: Qt.AlignRight
        }

        Text {
            objectName: "composerOverLimit"
            textFormat: Text.PlainText
            visible: root.inputAvailable && root.over
            text: qsTr("Message is %1 characters over the %2 limit.").arg(-root.remaining).arg(root.messages.maxLength)
            color: Theme.dangerText
            wrapMode: Text.Wrap
            font.pixelSize: Theme.fontCaption
            Layout.fillWidth: true
        }
        Text {
            objectName: "composerCoolingHint"
            visible: root.writable && root.held && root.cooling
            text: qsTr("Slow down: you can send again in a moment.")
            color: Theme.textMuted
            wrapMode: Text.Wrap
            font.pixelSize: Theme.fontCaption
            Layout.fillWidth: true
        }
    }

    component Bar: Rectangle {
        id: bar

        property string text: ""
        property string action: ""

        signal triggered

        implicitHeight: Math.max(44, barText.implicitHeight + 2 * Theme.space12)
        radius: Theme.radiusComposer
        color: Theme.bgCard
        Layout.fillWidth: true

        RowLayout {
            anchors {
                fill: parent
                leftMargin: 18
                rightMargin: bar.action !== "" ? 6 : 18
            }
            spacing: Theme.space12

            Text {
                id: barText
                objectName: bar.objectName + "Text"
                text: bar.text
                textFormat: Text.PlainText
                color: Theme.textMuted
                wrapMode: Text.Wrap
                font.pixelSize: Theme.fontMd
                Layout.fillWidth: true
            }
            DiscordButton {
                objectName: bar.objectName + "Button"
                visible: bar.action !== ""
                text: bar.action
                variant: "neutral"
                compact: true
                onClicked: bar.triggered()
            }
        }
    }

    function attachFiles(files) {
        if (!root.writable)
            return;
        for (const file of files)
            root.messages.attach(file);
    }

    function resetScope() {
        input.setSerializedText("");
        root.pendingDraft = "";
        root.stash = "";
        root.held = false;
        root.shownComposing = root.messages.composing;
    }

    function submit(withFiles = true) {
        if (!root.writable)
            return;
        if (root.editing) {
            if (!root.over)
                root.messages.edit(root.messages.aimed.id, input.serializedText);
            return;
        }
        if (root.messages.canSend(input.serializedText, withFiles)) {
            const text = input.serializedText;
            root.pendingDraft = text;
            input.setSerializedText("");
            root.messages.send(text, withFiles);
            return;
        }
        root.held = root.cooling;
    }

    function follow() {
        const composing = root.messages.composing;
        const wasEditing = root.shownComposing === App.Messages.Composing.Edit;
        if (composing === App.Messages.Composing.Edit) {
            if (!wasEditing)
                root.stash = input.serializedText;
            input.setSerializedText(root.messages.aimed.text);
        } else if (wasEditing) {
            input.setSerializedText(root.stash);
            root.stash = "";
        }
        root.shownComposing = composing;
        if (composing !== App.Messages.Composing.New)
            input.focusInput();
    }

    function countReady() {
        const uploads = root.messages.uploads;
        let ready = 0;
        for (let row = 0; row < uploads.rowCount(); ++row)
            if (uploads.get(row).state === App.Messages.UploadState.Ready)
                ++ready;
        root.readyUploads = ready;
    }

    function isPaste(event): bool {
        return input.isPaste(event);
    }

    function focusInput() {
        input.focusInput();
    }

    function insertText(text: string) {
        input.insertText(text);
    }
}
