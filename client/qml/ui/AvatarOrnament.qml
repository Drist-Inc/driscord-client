import QtQuick
import driscord

Canvas {
    id: root

    required property var artwork
    required property color tint
    property int rings: 1
    property bool marker: false
    readonly property color highlight: Theme.withContrast(Qt.lighter(root.tint, 1.52), Theme.bgFloating)
    readonly property color shade: Qt.darker(root.tint, 2.35)

    onAvailableChanged: if (available) requestPaint()
    onWidthChanged: requestPaint()
    onHeightChanged: requestPaint()
    onArtworkChanged: requestPaint()
    onTintChanged: requestPaint()
    onHighlightChanged: requestPaint()
    onRingsChanged: requestPaint()
    onMarkerChanged: requestPaint()

    onPaint: {
        const painter = root.getContext("2d");
        painter.reset();
        painter.clearRect(0, 0, root.width, root.height);
        if (root.artwork.paint)
            root.artwork.paint(painter, {width: root.width, height: root.height, ink: root.tint,
                highlight: root.highlight, shade: root.shade, rings: root.rings, marker: root.marker});
    }
}
