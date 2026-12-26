pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import driscord
import driscord as App

ColumnLayout {
    id: root
    required property App.SpaceEditSession editSession
    property string category: ""
    property bool browsing: false
    readonly property var entries: editSession.objectCatalog.filter(item =>
        item.tool !== App.SpaceEditSession.InvalidTool
        && item.name.toLocaleLowerCase().includes(query.text.trim().toLocaleLowerCase()))
    function groupName(item: var): string {
        switch (item.group) {
        case "openings": return qsTr("Doors and windows")
        case "wall-decor": return qsTr("Wall decor")
        case "furniture": return qsTr("Furniture")
        case "decoration": return qsTr("Decor")
        case "electronics": return qsTr("Electronics")
        }
        return item.categoryName
    }
    readonly property var categories: {
        const rows = [{id: "", name: qsTr("All objects"), items: entries, child: false}]
        const groups = new Map()
        for (const item of entries) {
            const id = item.group ?? item.category
            if (!groups.has(id)) groups.set(id, [])
            groups.get(id).push(item)
        }
        groups.forEach((items, id) => {
            const name = groupName(items[0])
            rows.push({id, name, items, child: false})
            const children = new Set()
            for (const item of items) {
                if (id === "wall-decor" || id === "openings" || item.category === id || children.has(item.category)) continue
                children.add(item.category)
                rows.push({id: id + "/" + item.category, name: item.categoryName, parent: name,
                           items: items.filter(entry => entry.category === item.category), child: true})
            }
        })
        return rows
    }
    readonly property var selected: categories.find(row => row.id === category) ?? categories[0]
    spacing: Theme.space8
    TextField {
        id: query
        objectName: "spaceObjectSearch"
        Layout.fillWidth: true
        placeholderText: qsTr("Find an object")
        Accessible.name: placeholderText
        color: Theme.textNormal
        placeholderTextColor: Theme.textMuted
        font.pixelSize: Theme.fontBody
        background: Rectangle { radius: Theme.radiusControl; color: Theme.bgTertiary; border.color: query.activeFocus ? Theme.brand : Theme.divider }
        onTextEdited: root.category = ""
    }
    DiscordButton {
        objectName: "spaceObjectCategory"
        Accessible.name: qsTr("Object category")
        Layout.fillWidth: true
        variant: "neutral"
        compact: true
        text: (root.selected.child ? root.selected.parent + " > " : "") + root.selected.name + "  >"
        onClicked: root.browsing = !root.browsing
    }
    ColumnLayout {
        visible: root.browsing
        Layout.fillWidth: true
        spacing: Theme.space4
        Repeater {
            model: root.browsing ? root.categories : []
            DiscordButton {
                id: branch
                objectName: "spaceObjectBranch_" + modelData.id
                required property var modelData
                Layout.fillWidth: true
                Layout.leftMargin: modelData.child ? Theme.space16 : 0
                variant: root.selected.id === modelData.id ? "neutral" : "secondary"
                Accessible.name: modelData.name + " " + modelData.items.length
                contentItem: RowLayout {
                    spacing: Theme.space4
                    Repeater {
                        model: branch.modelData.items.slice(0, 2)
                        Image {
                            required property var modelData
                            source: modelData.preview
                            Layout.preferredWidth: 26
                            Layout.preferredHeight: 26
                            sourceSize: Qt.size(Math.ceil(26 * Screen.devicePixelRatio), Math.ceil(26 * Screen.devicePixelRatio))
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            smooth: false
                        }
                    }
                    Label { text: branch.modelData.name; textFormat: Text.PlainText; color: Theme.textNormal; Layout.fillWidth: true; elide: Text.ElideRight }
                    Label { text: branch.modelData.items.length; color: Theme.textMuted; textFormat: Text.PlainText }
                }
                onClicked: { root.category = modelData.id; root.browsing = false }
            }
        }
    }
    Label {
        visible: !root.browsing && !root.entries.length
        text: qsTr("No objects found")
        color: Theme.textMuted
    }
    ScrollView {
        visible: !root.browsing
        objectName: "spaceObjectPaletteScroll"
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(292, paletteGrid.implicitHeight)
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical: DiscordScrollBar {}
        GridLayout {
            id: paletteGrid
            columns: 3
            columnSpacing: Theme.space8
            rowSpacing: Theme.space8
            Layout.alignment: Qt.AlignLeft
            Repeater {
                model: root.browsing ? [] : root.selected.items
                Button {
                    id: swatch
                    required property var modelData
                    objectName: "spaceObjectSwatch"
                    Layout.fillWidth: false
                    Layout.preferredWidth: 80
                    Layout.minimumWidth: 80
                    Layout.maximumWidth: 80
                    implicitWidth: 80
                    implicitHeight: 92
                    Accessible.name: modelData.name
                    hoverEnabled: true
                    Loader {
                        active: (swatch.hovered || swatch.visualFocus) && swatch.modelData.name !== ""
                        sourceComponent: PlainToolTip {
                            parent: swatch
                            visible: true
                            text: swatch.modelData.name
                        }
                    }
                    background: Rectangle {
                        color: swatch.hovered ? Theme.bgHover : Theme.bgTertiary
                        radius: Theme.radiusControl
                        border { width: 2; color: root.editSession.tool === swatch.modelData.tool && (![App.SpaceEditSession.PlaceCatalogItem, App.SpaceEditSession.MountWallObject].includes(swatch.modelData.tool) || root.editSession.placementAsset === swatch.modelData.asset) ? Theme.brand : Theme.divider }
                    }
                    contentItem: ColumnLayout {
                        spacing: Theme.space4
                        Image {
                            source: swatch.modelData.preview
                            Layout.fillWidth: true
                            Layout.preferredHeight: 56
                            sourceSize: Qt.size(Math.ceil(80 * Screen.devicePixelRatio), Math.ceil(56 * Screen.devicePixelRatio))
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            smooth: false
                        }
                        Label {
                            text: swatch.modelData.name
                            textFormat: Text.PlainText
                            color: Theme.textNormal
                            font.pixelSize: Theme.fontCaption
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                        }
                    }
                    onClicked: root.editSession.chooseAsset(modelData.asset)
                }
            }
        }
    }
}
