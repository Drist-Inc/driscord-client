import QtQuick
import QtQuick.Layouts
import driscord

GridLayout {
    id: root

    property alias title: description.title
    property alias hint: description.hint
    property alias hintName: description.hintName
    property alias descriptionOpacity: description.opacity
    property real primaryControlHeight: 0
    readonly property bool alignToPrimaryControl: columns > 1 && primaryControlHeight > 0

    columns: width < Theme.dp(480) ? 1 : 2
    columnSpacing: Theme.space16
    rowSpacing: Theme.space8
    Layout.fillWidth: true

    SettingText {
        id: description
        Layout.alignment: root.alignToPrimaryControl ? Qt.AlignTop : Qt.AlignVCenter
        Layout.topMargin: root.alignToPrimaryControl ? Math.max(0, (root.primaryControlHeight - description.titleHeight) / 2) : 0
    }
}
