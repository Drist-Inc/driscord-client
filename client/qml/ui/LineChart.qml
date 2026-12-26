import QtQuick
import driscord

Canvas {
    id: root

    property var samples: []
    property var series: []
    property real minimumMax: 50
    property real scaleStep: 20
    property int capacity: 0
    property bool skipNegative: true
    property color backgroundColor: "transparent"
    property color gridColor: Theme.chartGrid
    property color labelColor: Theme.textDim
    property string labelStyle: "scale"
    property string unit: ""

    antialiasing: true

    onSamplesChanged: if (visible) requestPaint()
    onVisibleChanged: if (visible) requestPaint()

    onPaint: {
        const ctx = getContext("2d")
        ctx.reset()
        const W = width
        const H = height
        const hist = root.samples

        if (root.backgroundColor.a > 0) {
            ctx.fillStyle = root.backgroundColor
            ctx.fillRect(0, 0, W, H)
        }

        let maxValue = root.minimumMax
        for (const sample of hist) {
            for (const line of root.series)
                maxValue = Math.max(maxValue, sample[line.key])
        }
        maxValue = Math.ceil(maxValue / root.scaleStep) * root.scaleStep

        ctx.strokeStyle = root.gridColor
        ctx.fillStyle = root.labelColor
        ctx.font = Theme.fontXxs + "px sans-serif"
        ctx.lineWidth = 1
        for (let g = 0; g <= 2; g++) {
            const y = H - (g / 2) * H
            ctx.beginPath()
            ctx.moveTo(0, y)
            ctx.lineTo(W, y)
            ctx.stroke()
            if (root.labelStyle === "scale")
                ctx.fillText(Math.round((g / 2) * maxValue), W - 22, y + 8)
        }

        const slots = root.capacity > 0 ? root.capacity : hist.length
        if (hist.length >= 2) {
            for (const line of root.series) {
                ctx.strokeStyle = line.color
                ctx.lineWidth = 2
                ctx.beginPath()
                let started = false
                for (let k = 0; k < hist.length; k++) {
                    let v = hist[k][line.key]
                    if (v < 0) {
                        if (root.skipNegative)
                            continue
                        v = 0
                    }
                    const x = (k / (slots - 1)) * W
                    const y = H - Math.min(1, v / maxValue) * H
                    if (started) {
                        ctx.lineTo(x, y)
                    } else {
                        ctx.moveTo(x, y)
                        started = true
                    }
                }
                if (started)
                    ctx.stroke()
            }
        }

        if (root.labelStyle === "max") {
            ctx.fillStyle = root.labelColor
            ctx.fillText(maxValue + " " + root.unit, 4, 10)
        }
    }
}
