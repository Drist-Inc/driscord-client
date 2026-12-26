pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord

ColumnLayout {
    id: root
    objectName: "appearancePreview"

    required property string paletteId
    required property var values
    readonly property string base: Theme.paletteBaseFor(root.paletteId)
    readonly property bool classicPreview: Theme.isClassicTheme(root.paletteId)
    readonly property bool simplified: root.base === "contrast" || (root.values.simpleAppearance ?? false)
    readonly property bool entireWindow: root.values.wallpaperScope === "client"
    readonly property color surface: root.token("bgPrimary")
    readonly property color textColor: root.token("textNormal")
    readonly property color mutedColor: root.token("textMuted")
    readonly property color accent: Theme.accentFor(root.paletteId, root.simplified ? "" : (root.values.accent ?? ""))
    readonly property int chatFont: Math.round(Theme.fontMd * (root.values.chatTextScale ?? 1))
    readonly property int chatSpacing: root.values.compactLayout ? Theme.space4 : Theme.space8
    property bool dialogExample: false

    spacing: Theme.space8

    function token(name: string): color {
        return Theme.paletteColor(root.paletteId, name);
    }

    function panel(surface: color): color {
        return wallpaper.ready && root.entireWindow
            ? Theme.wallpaperTint(surface, root.values.wallpaperTint ?? 0.88,
                                  root.values.brightness ?? 1, root.textColor, root.mutedColor)
            : surface;
    }

    SettingCaption { text: qsTr("Theme preview") }

    RowLayout {
        spacing: Theme.space8
        DiscordButton {
            text: qsTr("Chat")
            compact: true
            checkable: true
            autoExclusive: true
            checked: !root.dialogExample
            variant: checked ? "secondary" : "neutral"
            onClicked: root.dialogExample = false
        }
        DiscordButton {
            objectName: "appearancePreviewDialogTab"
            text: qsTr("Dialog")
            compact: true
            checkable: true
            autoExclusive: true
            checked: root.dialogExample
            variant: checked ? "secondary" : "neutral"
            onClicked: root.dialogExample = true
        }
    }

    Rectangle {
        id: sample
        objectName: "appearanceThemeSample"
        Layout.fillWidth: true
        implicitHeight: Theme.dp(218)
        radius: root.classicPreview ? 0 : Theme.radiusSurface
        color: root.surface
        clip: true
        Accessible.ignored: true

        AppearanceWallpaper {
            id: wallpaper
            objectName: "appearanceWallpaperPreview"
            anchors {
                fill: parent
                leftMargin: root.entireWindow ? 0 : channels.width
            }
            sourceUrl: root.simplified ? "" : (root.values.wallpaper ?? "")
            // Match the active wallpaper's cache key. For drafts, bucket physical
            // pixels so dragging a window edge does not decode on every resize.
            sourceExtent: {
                if (sourceUrl.toString() === Theme.wallpaperSource.toString())
                    return 1920;
                const pixels = Math.max(width, height) * Screen.devicePixelRatio;
                return Math.min(1920, Math.max(256, Math.ceil(pixels / 256) * 256));
            }
            surface: root.surface
            brightness: root.values.brightness ?? 1
            blurAmount: root.values.blur ?? 0
            tintOpacity: root.entireWindow ? 0 : 0.86
        }

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Rectangle {
                visible: root.classicPreview
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.space24
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0.0; color: Theme.classicToken(root.paletteId, "titleStart") }
                    GradientStop { position: 1.0; color: Theme.classicToken(root.paletteId, "titleEnd") }
                }

                RowLayout {
                    anchors { fill: parent; leftMargin: Theme.space8; rightMargin: Theme.space8 }
                    spacing: Theme.space4
                    ClassicLed {
                        visible: root.paletteId !== "classic-hl1"
                        paletteId: root.paletteId
                        size: 7
                        lit: true
                    }
                    Text {
                        textFormat: Text.PlainText
                        text: root.paletteId === "classic-hl1" ? "Driscord" : "Driscord 98"
                        color: Theme.classicToken(root.paletteId, "titleText")
                        font { pixelSize: Theme.fontXs; bold: true }
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }
                }
            }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Rectangle {
                id: channels
                Layout.preferredWidth: sample.width >= Theme.dp(300) ? Theme.dp(112) : Theme.space32 + Theme.space16
                Layout.fillHeight: true
                color: root.panel(root.token("bgSecondary"))
                radius: root.classicPreview ? 0 : Theme.radiusSurface
                topRightRadius: 0
                bottomRightRadius: 0

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.space8
                    spacing: root.chatSpacing
                    Rectangle {
                        Layout.preferredWidth: Theme.space32
                        Layout.preferredHeight: width
                        Layout.topMargin: Theme.space4
                        radius: root.classicPreview ? 0 : Theme.radiusControl
                        color: root.accent
                        ClassicBevel {
                            anchors.fill: parent
                            visible: root.classicPreview
                            paletteId: root.paletteId
                            raised: true
                        }
                        IconBox {
                            anchors.centerIn: parent
                            source: "qrc:/icons/hash.svg"
                            color: root.token("textOnAccent")
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.controlHeightCompact
                        radius: root.classicPreview ? 0 : Theme.radiusSmall
                        color: root.token("bgSelected")
                        ClassicBevel {
                            anchors.fill: parent
                            visible: root.classicPreview
                            paletteId: root.paletteId
                            raised: false
                            singleLine: true
                        }
                        Text {
                            anchors.centerIn: parent
                            text: channels.width > Theme.space32 * 2 ? "# general" : "#"
                            color: root.textColor
                            font.pixelSize: Theme.fontCaption
                        }
                    }
                    IconBox {
                        Layout.leftMargin: Theme.space4
                        source: "qrc:/icons/volume.svg"
                        color: Theme.greenForPalette(root.paletteId)
                    }
                    Item { Layout.fillHeight: true }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: root.entireWindow ? root.panel(root.surface) : "transparent"

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.space12
                    spacing: root.chatSpacing

                    Text {
                        Layout.fillWidth: true
                        text: "# general"
                        color: root.token("textStrong")
                        font { pixelSize: Theme.fontMd; bold: true }
                        elide: Text.ElideRight
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: root.token("divider")
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: Theme.space4
                        spacing: Theme.space8
                        Rectangle {
                            Layout.preferredWidth: Theme.space24
                            Layout.preferredHeight: width
                            Layout.alignment: Qt.AlignTop
                            radius: root.classicPreview ? 0 : width / 2
                            color: root.accent
                            ClassicBevel {
                                anchors.fill: parent
                                visible: root.classicPreview
                                paletteId: root.paletteId
                                raised: false
                                singleLine: true
                            }
                            Text {
                                anchors.centerIn: parent
                                text: "A"
                                color: root.token("textOnAccent")
                                font.pixelSize: Theme.fontCaption
                            }
                            ClassicLed {
                                visible: root.classicPreview
                                paletteId: root.paletteId
                                size: 7
                                lit: true
                                anchors { right: parent.right; bottom: parent.bottom; rightMargin: -1; bottomMargin: -1 }
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: Theme.space2
                            Text {
                                text: "Alex"
                                color: root.token("textStrong")
                                font { pixelSize: root.chatFont; bold: true }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: qsTr("See you in the voice channel!")
                                color: root.textColor
                                font.pixelSize: root.chatFont
                                elide: Text.ElideRight
                            }
                        }
                    }
                    Item { Layout.fillHeight: true }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.controlHeightCompact
                        radius: root.classicPreview ? 0 : Theme.radiusControl
                        color: root.classicPreview
                            ? Theme.classicToken(root.paletteId, "fieldBg")
                            : root.token("bgTertiary")
                        border.width: root.classicPreview ? 0 : 1
                        border.color: root.token("focusRing")
                        ClassicBevel {
                            anchors.fill: parent
                            visible: root.classicPreview
                            paletteId: root.paletteId
                            raised: false
                        }
                        Text {
                            anchors {
                                left: parent.left
                                right: sendIcon.left
                                verticalCenter: parent.verticalCenter
                                leftMargin: Theme.space8
                                rightMargin: Theme.space4
                            }
                            text: qsTr("Write a message…")
                            color: root.mutedColor
                            font.pixelSize: Theme.fontCaption
                            elide: Text.ElideRight
                        }
                        IconBox {
                            id: sendIcon
                            anchors { right: parent.right; verticalCenter: parent.verticalCenter; rightMargin: Theme.space8 }
                            source: "qrc:/icons/send.svg"
                            color: root.accent
                        }
                    }
                }
            }
        }
        }

        ClassicBevel {
            anchors.fill: parent
            visible: root.classicPreview
            paletteId: root.paletteId
            raised: true
        }

        Rectangle {
            objectName: "appearanceThemeDialog"
            visible: root.dialogExample
            anchors.fill: parent
            radius: sample.radius
            color: root.token("modalScrim")

            Rectangle {
                readonly property int outlineWidth: Theme.popupOutlineWidthFor(root.base)
                anchors.centerIn: parent
                width: Math.min(Theme.dp(260), parent.width - Theme.space24)
                height: dialogColumn.implicitHeight + Theme.space24
                radius: root.classicPreview ? 0 : Theme.radiusSurface
                color: root.classicPreview ? root.token("bgSecondary")
                    : root.token(outlineWidth === 0 ? "popup" : "bgPrimary")
                border.width: root.classicPreview ? 0 : outlineWidth
                border.color: root.token("popupBorder")

                ClassicBevel {
                    anchors.fill: parent
                    visible: root.classicPreview
                    paletteId: root.paletteId
                    raised: true
                }

                ColumnLayout {
                    id: dialogColumn
                    anchors { fill: parent; margins: Theme.space12 }
                    spacing: Theme.space8
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: root.classicPreview ? Theme.space24 : titleText.implicitHeight
                        color: "transparent"
                        gradient: root.classicPreview ? classicDialogTitleGrad : null
                        Gradient {
                            id: classicDialogTitleGrad
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0.0; color: Theme.classicToken(root.paletteId, "titleStart") }
                            GradientStop { position: 1.0; color: Theme.classicToken(root.paletteId, "titleEnd") }
                        }
                        Text {
                            id: titleText
                            anchors {
                                left: parent.left
                                right: parent.right
                                verticalCenter: parent.verticalCenter
                                leftMargin: root.classicPreview ? Theme.space8 : 0
                                rightMargin: root.classicPreview ? Theme.space8 : 0
                            }
                            text: qsTranslate("CreateChannelDialog", "Create Channel")
                            color: root.classicPreview
                                ? Theme.classicToken(root.paletteId, "titleText")
                                : root.token("textStrong")
                            font { pixelSize: Theme.fontMd; bold: true }
                            elide: Text.ElideRight
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.controlHeightCompact
                        radius: root.classicPreview ? 0 : Theme.radiusControl
                        color: root.classicPreview
                            ? Theme.classicToken(root.paletteId, "fieldBg")
                            : root.token("bgTertiary")
                        ClassicBevel {
                            anchors.fill: parent
                            visible: root.classicPreview
                            paletteId: root.paletteId
                            raised: false
                        }
                        Text {
                            anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: Theme.space8 }
                            text: qsTranslate("CreateChannelDialog", "Channel name")
                            color: root.mutedColor
                            font.pixelSize: Theme.fontCaption
                            elide: Text.ElideRight
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.controlHeightCompact
                        radius: root.classicPreview ? 0 : Theme.radiusControl
                        color: root.accent
                        ClassicBevel {
                            anchors.fill: parent
                            visible: root.classicPreview
                            paletteId: root.paletteId
                            raised: true
                        }
                        Text {
                            anchors.centerIn: parent
                            text: qsTranslate("CreateChannelDialog", "Create")
                            color: root.token("textOnAccent")
                            font.pixelSize: Theme.fontCaption
                        }
                    }
                }
            }
        }
    }
}
