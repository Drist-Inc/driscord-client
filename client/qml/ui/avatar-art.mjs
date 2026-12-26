// Both clients draw in the same logical coordinates. A square avatar spans
// the middle 32 units of the 40-unit grid, leaving room for ornaments.
function roundFrame(motif) {
    return (painter, colors) => {
        painter.scale(colors.width / 100, colors.height / 100);
        painter.lineCap = "round";
        painter.lineJoin = "round";
        motif(painter, colors);
    };
}

function squareFrame(edge, motif) {
    return (painter, colors) => {
        painter.scale(colors.width / 40, colors.height / 40);
        painter.lineCap = "butt";
        painter.lineJoin = "miter";
        painter.strokeStyle = colors.shade;
        painter.lineWidth = 2;
        painter.strokeRect(4, 4, 32, 32);
        edge(painter, colors);
        motif(painter, colors);
    };
}

function bevel(painter, {ink, highlight}) {
    trace(painter, [[3.5, 36], [3.5, 3.5], [36, 3.5]], highlight, 1);
    trace(painter, [[4, 35.5], [35.5, 35.5], [35.5, 4]], ink, 1);
    trace(painter, [[4.5, 35], [4.5, 4.5], [35, 4.5]], ink, 1);
}

function brackets(painter, {ink}) {
    painter.strokeStyle = ink;
    painter.lineWidth = 1;
    painter.strokeRect(4.5, 4.5, 31, 31);
    for (let i = 0; i < 4; ++i) {
        trace(painter, [[2, 11], [2, 2], [11, 2]], ink, 2);
        painter.translate(40, 0);
        painter.rotate(Math.PI / 2);
    }
}

function arc(painter, radius, start, end, ink, stroke) {
    painter.beginPath();
    painter.strokeStyle = ink;
    painter.lineWidth = stroke;
    painter.arc(50, 50, radius, start * Math.PI / 180, end * Math.PI / 180);
    painter.stroke();
}

function trace(painter, points, ink, stroke) {
    painter.beginPath();
    painter.strokeStyle = ink;
    painter.lineWidth = stroke;
    painter.moveTo(points[0][0], points[0][1]);
    for (let index = 1; index < points.length; ++index)
        painter.lineTo(points[index][0], points[index][1]);
    painter.stroke();
}

function fill(painter, points, ink) {
    painter.beginPath();
    painter.fillStyle = ink;
    painter.moveTo(points[0][0], points[0][1]);
    for (let index = 1; index < points.length; ++index)
        painter.lineTo(points[index][0], points[index][1]);
    painter.closePath();
    painter.fill();
}

function gem(painter, x, y, size, ink) {
    fill(painter, [[x, y - size], [x + size, y], [x, y + size], [x - size, y]], ink);
}

function orbit(painter, {ink, highlight, shade}) {
    arc(painter, 41, 5, 140, shade, 6);
    arc(painter, 41, 177, 315, shade, 6);
    arc(painter, 41, 5, 140, ink, 3);
    arc(painter, 41, 177, 315, ink, 3);
    arc(painter, 46, 202, 269, highlight, 2);
    gem(painter, 84, 16, 8, shade);
    gem(painter, 84, 16, 5.5, highlight);
    gem(painter, 15, 77, 5.5, ink);
    gem(painter, 72, 91, 3.2, highlight);
}

function circuit(painter, {ink, highlight, shade}) {
    const northwest = [[7, 46], [7, 26], [27, 7], [43, 7]];
    const southeast = [[93, 54], [93, 74], [73, 93], [57, 93]];
    trace(painter, northwest, shade, 8);
    trace(painter, southeast, shade, 8);
    trace(painter, northwest, ink, 4);
    trace(painter, southeast, ink, 4);
    trace(painter, [[14, 25], [14, 16], [21, 9]], highlight, 3);
    trace(painter, [[86, 75], [86, 84], [79, 91]], highlight, 3);
    arc(painter, 42, -80, -4, ink, 2.8);
    arc(painter, 42, 100, 176, ink, 2.8);
    gem(painter, 43, 7, 4, highlight);
    gem(painter, 57, 93, 4, highlight);
}

function ears(painter, {ink, highlight, shade}) {
    arc(painter, 40, 0, 360, shade, 5);
    arc(painter, 40, 31, 151, ink, 2.75);
    fill(painter, [[10, 32], [10, 7], [14, 4], [39, 17], [31, 24], [21, 28]], shade);
    fill(painter, [[90, 32], [90, 7], [86, 4], [61, 17], [69, 24], [79, 28]], shade);
    fill(painter, [[13, 27], [14, 8], [33, 18], [24, 23]], ink);
    fill(painter, [[87, 27], [86, 8], [67, 18], [76, 23]], ink);
    fill(painter, [[16, 23], [17, 12], [29, 19]], highlight);
    fill(painter, [[84, 23], [83, 12], [71, 19]], highlight);
    trace(painter, [[5, 54], [13, 56]], highlight, 2.8);
    trace(painter, [[6, 62], [14, 61]], highlight, 2.8);
    trace(painter, [[95, 54], [87, 56]], highlight, 2.8);
    trace(painter, [[94, 62], [86, 61]], highlight, 2.8);
}

function leaf(painter, angle, length, ink) {
    painter.save();
    painter.translate(50, 50);
    painter.rotate(angle * Math.PI / 180);
    painter.translate(42.5, 0);
    painter.rotate(Math.PI / 7);
    painter.beginPath();
    painter.moveTo(-1, 3);
    painter.quadraticCurveTo(-5, -4, 2, -length);
    painter.quadraticCurveTo(9, -5, -1, 3);
    painter.fillStyle = ink;
    painter.fill();
    painter.restore();
}

function wreath(painter, {ink, highlight, shade}) {
    arc(painter, 41, 33, 172, shade, 5.5);
    arc(painter, 41, 213, 352, shade, 5.5);
    arc(painter, 41, 33, 172, ink, 2.8);
    arc(painter, 41, 213, 352, ink, 2.8);
    for (let index = 0; index < 5; ++index) {
        const length = index % 2 ? 9 : 11;
        const color = index % 2 ? highlight : ink;
        leaf(painter, 53 + index * 24, length, color);
        leaf(painter, 233 + index * 24, length, color);
    }
    gem(painter, 15, 29, 4.5, highlight);
    gem(painter, 85, 71, 4.5, highlight);
}

function crown(painter, {ink, highlight, shade}) {
    arc(painter, 40.5, 3, 177, shade, 5);
    arc(painter, 40.5, 3, 177, ink, 2.8);
    fill(painter, [[19, 15], [34, 19], [40, 7], [49, 13], [58, 4], [66, 17], [81, 13], [75, 29], [63, 24], [51, 22], [37, 24], [25, 29]], shade);
    fill(painter, [[22, 17], [35, 22], [40, 10], [49, 16], [58, 7], [65, 20], [78, 16], [73, 25], [61, 21], [50, 20], [37, 22], [27, 25]], ink);
    gem(painter, 57, 16, 4, highlight);
    gem(painter, 50, 91, 7, shade);
    gem(painter, 50, 91, 4.7, highlight);
    gem(painter, 16, 63, 3.3, ink);
    gem(painter, 84, 63, 3.3, ink);
}

function pixelEar(painter, {shade, ink, highlight}) {
    fill(painter, [[3, 12], [3, 0], [7, 0], [7, 2], [11, 2], [11, 4],
                   [15, 4], [15, 6], [11, 6], [11, 8], [7, 8], [7, 12]], shade);
    fill(painter, [[4, 10], [4, 1], [6, 1], [6, 3], [10, 3], [10, 5],
                   [12, 5], [12, 6], [8, 6], [8, 8], [6, 8], [6, 10]], ink);
    painter.fillStyle = highlight;
    painter.fillRect(5, 3, 2, 3);
}

function angledEar(painter, {shade, ink, highlight}) {
    fill(painter, [[3, 12], [3, 1], [6, 1], [15, 5]], shade);
    trace(painter, [[4, 11], [4, 1], [14, 5]], ink, 2);
    trace(painter, [[6, 7], [6, 4], [9, 5]], highlight, 1);
}

function cat(ear) {
    return (painter, colors) => {
        for (let i = 0; i < 2; ++i) {
            ear(painter, colors);
            trace(painter, [[0, 19], [6, 20]], colors.shade, 2);
            trace(painter, [[0, 18.5], [6, 19.5]], colors.highlight, 1);
            trace(painter, [[0, 23], [6, 22]], colors.shade, 2);
            trace(painter, [[0, 22.5], [6, 21.5]], colors.highlight, 1);
            painter.translate(40, 0);
            painter.scale(-1, 1);
        }
    };
}

function squareCrown(painter, {ink, highlight, shade}) {
    fill(painter, [[8, 1], [15, 4], [20, 0], [25, 4], [32, 1], [30, 8], [10, 8]], shade);
    fill(painter, [[10, 3], [15, 5], [20, 1], [25, 5], [30, 3], [29, 7], [11, 7]], ink);
    gem(painter, 20, 5, 2, highlight);
    gem(painter, 20, 36, 3.5, shade);
    gem(painter, 20, 36, 2, ink);
}

function satellite(painter, {ink, highlight, shade}) {
    trace(painter, [[0, 27], [2, 30], [8, 30]], ink, 1.5);
    trace(painter, [[32, 10], [38, 10], [40, 13]], ink, 1.5);
    gem(painter, 33, 7, 5, shade);
    gem(painter, 33, 7, 3, highlight);
    gem(painter, 5, 31, 3, highlight);
}

function traces(painter, {ink, highlight}) {
    for (let i = 0; i < 2; ++i) {
        trace(painter, [[1, 21], [1, 10], [10, 1], [21, 1]], ink, 2);
        painter.fillStyle = highlight;
        painter.fillRect(19, 0, 4, 3);
        painter.fillRect(0, 19, 3, 4);
        painter.translate(40, 40);
        painter.rotate(Math.PI);
    }
}

function leaves(painter, {ink, highlight}) {
    for (let i = 0; i < 2; ++i) {
        for (let y = 9; y <= 33; y += 6) {
            fill(painter, [[4, y], [0, y - 3], [0, y - 6], [4, y - 3]], ink);
            fill(painter, [[4, y + 2], [4, y - 1], [8, y - 4], [8, y - 1]], highlight);
        }
        painter.translate(40, 0);
        painter.scale(-1, 1);
    }
}

function kintsugi(painter, {ink, highlight}) {
    trace(painter, [[1, 17], [7, 14], [5, 10], [12, 6], [10, 1]], ink, 2);
    trace(painter, [[6, 11], [12, 12], [15, 9]], highlight, 1);
    trace(painter, [[22, 39], [25, 33], [31, 35], [38, 27]], ink, 2);
}

function risograph(painter, {ink, highlight}) {
    trace(painter, [[1, 27], [1, 1], [27, 1]], ink, 2);
    trace(painter, [[13, 39], [39, 39], [39, 13]], highlight, 2);
    for (let i = 0; i < 4; ++i) {
        painter.fillStyle = highlight;
        painter.fillRect(7 + i * 4, 6, 2, 2);
    }
}

function postage(painter, {ink, highlight}) {
    for (let x = 6; x <= 30; x += 6) {
        trace(painter, [[x, 6], [x + 3, 2]], highlight, 2);
        trace(painter, [[x, 38], [x + 3, 34]], ink, 2);
    }
}

function film(painter, {ink, shade}) {
    for (const x of [2, 33]) {
        painter.fillStyle = shade;
        painter.fillRect(x, 3, 5, 34);
        painter.fillStyle = ink;
        for (let y = 5; y < 36; y += 5)
            painter.fillRect(x + 1, y, 3, 2);
    }
}

function fourSides(detail) {
    return (painter, colors) => {
        for (let i = 0; i < 4; ++i) {
            detail(painter, colors);
            painter.translate(40, 0);
            painter.rotate(Math.PI / 2);
        }
    };
}

function glass(painter, {ink, shade, highlight}) {
    gem(painter, 5, 5, 5, shade);
    gem(painter, 5, 5, 3, highlight);
    gem(painter, 20, 4, 3, ink);
}

function rivets(painter, {shade, highlight}) {
    for (const x of [4, 15, 25]) {
        painter.fillStyle = shade;
        painter.fillRect(x - 2, 2, 4, 4);
        painter.fillStyle = highlight;
        painter.fillRect(x - 1, 3, 2, 2);
    }
}

function rings(painter, {rings, marker, shade, ink, highlight}) {
    if (rings > 1) {
        painter.strokeStyle = ink;
        painter.lineWidth = 1;
        painter.strokeRect(6.5, 6.5, 27, 27);
    }
    if (marker) {
        gem(painter, 5, 5, 5, shade);
        gem(painter, 5, 5, 3, highlight);
    }
}

function variants(original, pixel, hud = pixel) {
    return {
        default: original && roundFrame(original),
        pixel: squareFrame(bevel, pixel),
        hud: squareFrame(brackets, hud)
    };
}

// A null default preserves the catalog's PNG and native ring fallback.
export const avatars = {
    "cat-ears": variants(ears, cat(pixelEar), cat(angledEar)),
    orbit: variants(orbit, satellite),
    circuit: variants(circuit, traces),
    wreath: variants(wreath, leaves),
    crown: variants(crown, squareCrown),
    kintsugi: variants(null, kintsugi),
    bathyscaphe: variants(null, fourSides(rivets)),
    risograph: variants(null, risograph),
    film: variants(null, film),
    postage: variants(null, postage),
    glass: variants(null, fourSides(glass)),
    ring: variants(null, rings)
};
