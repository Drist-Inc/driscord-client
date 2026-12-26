pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

DiscordDialog {
    id: root

    required property App.Activities activities
    property string selectedAppName: ""
    property string selectedCategory: "all"
    readonly property var apps: root.activities.apps
    readonly property bool hasGames: root.apps.some(app => app.category === "games")
    readonly property bool hasMedia: root.apps.some(app => app.category === "media")
    readonly property bool hasOther: root.apps.some(app => root.categoryOf(app) === "other")
    readonly property var filteredApps: {
        if (root.selectedCategory === "favorites")
            return root.apps.filter(app => app.favorite);
        if (root.selectedCategory === "all")
            return root.apps.filter(app => app.favorite).concat(root.apps.filter(app => !app.favorite));
        return root.apps.filter(app => root.categoryOf(app) === root.selectedCategory);
    }

    function categoryOf(app: var): string {
        return app.category === "games" || app.category === "media" ? app.category : "other";
    }

    component CategoryTab: DiscordButton {
        required property string category
        readonly property bool active: root.selectedCategory === category

        objectName: "activityTab-" + category
        compact: true
        variant: active ? "neutral" : "secondary"
        textColor: active || hovered ? Theme.textStrong : Theme.textMuted
        Accessible.role: Accessible.PageTab
        Accessible.selected: active
        onClicked: root.selectedCategory = category
    }

    objectName: "activityPicker"
    title: qsTr("Activities")
    preferredWidth: Overlay.overlay ? Math.min(Theme.dp(460), Overlay.overlay.width - Theme.space16) : Theme.dp(460)
    constrainHeightToOverlay: true
    acceptText: qsTr("Close")
    acceptVariant: "neutral"
    visible: root.activities.view === App.Activities.Picker
    onAccepted: root.activities.minimize()
    onRejected: root.activities.minimize()
    onVisibleChanged: {
        if (!visible) {
            selectedAppName = "";
            selectedCategory = "all";
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.space12

        Flow {
            Layout.fillWidth: true
            spacing: Theme.space4
            visible: root.apps.length > 0

            CategoryTab { category: "favorites"; text: qsTr("Favorites") }
            CategoryTab { category: "all"; text: qsTr("All") }
            CategoryTab { category: "games"; text: qsTr("Games"); visible: root.hasGames }
            CategoryTab { category: "media"; text: qsTr("Media"); visible: root.hasMedia }
            CategoryTab { category: "other"; text: qsTr("Other"); visible: root.hasOther && (root.hasGames || root.hasMedia) }
        }
        RowLayout {
            visible: root.activities.pending
            Layout.fillWidth: true
            spacing: Theme.space8

            BusyIndicator {
                running: parent.visible
                Layout.preferredWidth: Theme.space24
                Layout.preferredHeight: Theme.space24
            }
            Text {
                objectName: "activityTransitionStatus"
                text: root.selectedAppName
                    ? qsTr("Opening %1…").arg(root.selectedAppName)
                    : qsTr("Loading activities…")
                textFormat: Text.PlainText
                color: Theme.textMuted
                font.pixelSize: Theme.fontBody
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
                Accessible.role: Accessible.StaticText
            }
        }
        Text {
            visible: root.activities.error !== ""
            text: root.activities.error
            textFormat: Text.PlainText
            color: Theme.red
            font.pixelSize: Theme.fontBody
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }
        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            visible: !root.activities.pending && root.apps.length === 0
            text: qsTr("No activities are available.")
            color: Theme.textMuted
            font.pixelSize: Theme.fontBody
        }
        ScrollView {
            id: activityList
            Layout.fillWidth: true
            Layout.fillHeight: true
            // Keep the tabs in place when switching between short lists.
            readonly property int baselineRows: Math.min(3, root.apps.length)
            Layout.preferredHeight: Math.max(activityEntries.implicitHeight,
                baselineRows * Theme.headerHeight + Math.max(0, baselineRows - 1) * Theme.space4)
            Layout.minimumHeight: 0
            visible: root.apps.length > 0
            clip: true
            contentWidth: availableWidth
            contentHeight: activityEntries.implicitHeight
            rightPadding: activityScroll.reservesSpace ? activityScroll.width + Theme.space8 : 0
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ScrollBar.vertical: DiscordScrollBar {
                id: activityScroll
                objectName: "activityPickerScrollBar"
                x: activityList.width - width
                y: 0
                height: activityList.height
            }

            ColumnLayout {
                id: activityEntries
                width: activityList.availableWidth
                spacing: Theme.space4

                Text {
                    objectName: "emptyFavoriteActivities"
                    visible: root.selectedCategory === "favorites" && root.filteredApps.length === 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: activityList.availableHeight
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.WordWrap
                    text: qsTr("Select a star in All to add an activity here.")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontBody
                }
                Repeater {
                    model: root.filteredApps
                    delegate: RowLayout {
                        id: entry
                        required property var modelData
                        readonly property bool favorite: modelData.favorite === true
                        Layout.fillWidth: true
                        Layout.minimumHeight: Theme.headerHeight
                        spacing: Theme.space8

                        IconButton {
                            objectName: "favoriteActivityButton"
                            icon.source: entry.favorite ? "qrc:/icons/star-filled.svg" : "qrc:/icons/star.svg"
                            iconColor: entry.favorite ? Theme.yellow : Theme.textMuted
                            ToolTip.visible: hovered
                            ToolTip.text: entry.favorite ? qsTr("Remove from favorites") : qsTr("Add to favorites")
                            Accessible.name: ToolTip.text + " " + entry.modelData.name
                            onClicked: root.activities.toggleFavorite(entry.modelData.appId)
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            spacing: Theme.space2
                            Text {
                                objectName: "activityAppName"
                                text: entry.modelData.name
                                textFormat: Text.PlainText
                                color: Theme.textStrong
                                font.pixelSize: Theme.fontMd
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }
                            Text {
                                textFormat: Text.PlainText
                                visible: entry.modelData.running
                                text: qsTr("Running - %1 joined").arg(entry.modelData.participantCount)
                                color: Theme.textMuted
                                font.pixelSize: Theme.fontCaption
                                wrapMode: Text.WordWrap
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }
                        }
                        DiscordButton {
                            objectName: "joinActivityButton"
                            text: entry.modelData.running ? qsTr("Open") : qsTr("Start")
                            compact: true
                            enabled: root.activities.available && !root.activities.pending
                            onClicked: {
                                root.selectedAppName = entry.modelData.name;
                                root.activities.choose(entry.modelData.appId);
                            }
                        }
                    }
                }
            }
        }
    }
}
