import QtQuick
import QtQuick.Layouts
import driscord

Rectangle {
    id: root

    property alias spacing: column.spacing
    default property alias content: column.data

    implicitHeight: column.implicitHeight + 2 * Theme.space16
    radius: Theme.cornerRadius(Theme.radiusSurface)
    color: Theme.bgCard

    Layout.fillWidth: true

    ClassicBevel {
        anchors.fill: parent
        visible: Theme.classicChrome
        raised: true
    }

    ColumnLayout {
        id: column
        spacing: Theme.space16
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: Theme.space16 }
    }
}
