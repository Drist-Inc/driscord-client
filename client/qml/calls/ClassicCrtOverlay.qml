pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import driscord

// Optional CRT scanline and Capture98 / HEV broadcast OSD overlay for expanded streams.
// Purely cosmetic, strictly off in Clean mode, painted once per resize with zero frame cost.
Item {
    id: root

    property bool showOsd: false
    property real zoom: 1
    property bool playing: false

    anchors.fill: parent
    clip: true

    Connections {
        target: Theme
        function onPaletteRevisionChanged() { scanlines.requestPaint(); }
    }

    Canvas {
        id: scanlines
        anchors.fill: parent
        renderStrategy: Canvas.Cooperative
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()
        onVisibleChanged: if (visible) requestPaint()

        onPaint: {
            const ctx = getContext("2d");
            ctx.clearRect(0, 0, width, height);
            ctx.fillStyle = Theme.classicCrtScanline;
            for (let y = 0; y < height; y += 3)
                ctx.fillRect(0, y, width, 1);
        }
    }

    // Crisp recessed CRT bezel edge
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        border.width: 2
        border.color: Theme.classicCrtGrid
    }

    // Corner phosphor OSD readout
    Rectangle {
        objectName: "classicCrtOsdBadge"
        visible: root.showOsd
        anchors {
            top: parent.top
            left: parent.left
            margins: Theme.space12
        }
        color: Theme.classicCrtBg
        width: osdRow.implicitWidth + Theme.space16
        height: osdRow.implicitHeight + Theme.space8

        ClassicBevel {
            anchors.fill: parent
            raised: false
            singleLine: true
        }

        RowLayout {
            id: osdRow
            anchors.centerIn: parent
            spacing: Theme.space8

            ClassicLed {
                visible: !Theme.classicHalfLife
                lit: root.playing
                size: 8
                onColor: Theme.classicLedOn
            }

            Text {
                textFormat: Text.PlainText
                text: (Theme.classicHalfLife ? "" : "CRT-MON ")
                    + (root.playing ? qsTr("SIGNAL LOCK") : qsTr("STANDBY"))
                    + (root.zoom > 1.01 ? "  " + Math.round(root.zoom * 100) + "%" : "")
                color: Theme.classicHalfLife ? Theme.textNormal : Theme.classicCrtPrimary
                font {
                    family: Theme.classicHalfLife ? "" : Theme.displayNameFontFamily("monospace")
                    pixelSize: Theme.fontXs
                    bold: true
                }
            }
        }
    }
}
