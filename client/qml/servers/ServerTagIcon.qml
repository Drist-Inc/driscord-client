import QtQuick
import driscord

IconBox {
    id: root

    property string icon: "shield"

    source: root.icon.length > 0 ? "qrc:/icons/server-tag-" + root.icon + ".svg" : ""
}
