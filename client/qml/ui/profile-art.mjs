function roundedPath(painter, left, top, width, height, radius) {
    const right = left + width;
    const bottom = top + height;
    const r = Math.max(0, Math.min(radius, width / 2, height / 2));
    painter.beginPath();
    painter.moveTo(left + r, top);
    painter.lineTo(right - r, top);
    painter.quadraticCurveTo(right, top, right, top + r);
    painter.lineTo(right, bottom - r);
    painter.quadraticCurveTo(right, bottom, right - r, bottom);
    painter.lineTo(left + r, bottom);
    painter.quadraticCurveTo(left, bottom, left, bottom - r);
    painter.lineTo(left, top + r);
    painter.quadraticCurveTo(left, top, left + r, top);
    painter.closePath();
}

function aurora(painter, {ink, accent, tint}) {
    const ribbon = painter.createLinearGradient(0, 75, 880, 220);
    ribbon.addColorStop(0, tint(ink, 0.12));
    ribbon.addColorStop(0.42, tint(accent, 0.49));
    ribbon.addColorStop(0.77, tint(ink, 0.42));
    ribbon.addColorStop(1, tint(accent, 0));
    painter.fillStyle = ribbon;
    painter.beginPath();
    painter.moveTo(-40, 90);
    painter.bezierCurveTo(300, 260, 560, -85, 1040, 65);
    painter.bezierCurveTo(570, 0, 400, 332, -40, 162);
    painter.closePath();
    painter.fill();

    painter.beginPath();
    painter.strokeStyle = tint(accent, 0.45);
    painter.lineWidth = 4;
    painter.moveTo(-65, 198);
    painter.bezierCurveTo(305, 333, 559, 26, 1070, 115);
    painter.stroke();
}

function confetti(painter, {ink, accent, tint}) {
    for (let index = 0; index < 27; ++index) {
        const x = (index * 149 + 37) % 990;
        const y = (index * 79 + 15) % 250;
        const size = 9 + (index * 11) % 11;
        painter.save();
        painter.translate(x, y);
        painter.rotate(index * 0.73);
        painter.fillStyle = tint(index % 2 ? ink : accent, 0.72 - y / 650);
        painter.fillRect(-size / 2, -size / 2, size, size * (index % 3 ? 1.55 : 0.8));
        painter.restore();
    }
}

function stars(painter, {ink, accent, tint}) {
    const glow = painter.createLinearGradient(0, 0, 900, 300);
    glow.addColorStop(0, tint(ink, 0.23));
    glow.addColorStop(0.65, tint(ink, 0.05));
    glow.addColorStop(1, tint(ink, 0));
    painter.fillStyle = glow;
    painter.fillRect(0, 0, 1000, 340);

    for (let index = 0; index < 21; ++index) {
        const x = (index * 199 + 55) % 940 + 35;
        const y = (index * 69 + 23) % 223 + 17;
        const size = 8 + (index * 13) % 14;
        painter.fillStyle = tint(index % 3 ? accent : ink, 0.77 - y / 770);
        painter.beginPath();
        painter.moveTo(x, y - size * 1.45);
        painter.quadraticCurveTo(x + 2, y - 2, x + size, y);
        painter.quadraticCurveTo(x + 2, y + 2, x, y + size * 1.45);
        painter.quadraticCurveTo(x - 2, y + 2, x - size, y);
        painter.quadraticCurveTo(x - 2, y - 2, x, y - size * 1.45);
        painter.fill();
    }
}

function techCorner(painter, span, ink, accent, spaces) {
    const edge = spaces.space4;
    const chamfer = spaces.space12;
    painter.beginPath();
    painter.moveTo(edge, span);
    painter.lineTo(edge, chamfer + edge);
    painter.lineTo(chamfer + edge, edge);
    painter.lineTo(span, edge);
    painter.strokeStyle = ink;
    painter.lineWidth = spaces.space2;
    painter.stroke();
    painter.fillStyle = ink;
    painter.fillRect(span + spaces.space4, edge - spaces.space2 / 2, spaces.space8, spaces.space2);
}

function floralCorner(painter, span, ink, accent, spaces) {
    const edge = spaces.space4;
    painter.beginPath();
    painter.moveTo(edge, span);
    painter.quadraticCurveTo(edge, edge, span, edge);
    painter.strokeStyle = ink;
    painter.lineWidth = spaces.space2;
    painter.stroke();

    for (let index = 1; index <= 3; ++index) {
        const fraction = index / 4;
        const x = edge + (span - edge) * fraction * fraction;
        const y = edge + (span - edge) * (1 - fraction) * (1 - fraction);
        const size = spaces.space8 + spaces.space2 * (index % 2);
        painter.fillStyle = index % 2 ? accent : ink;
        painter.beginPath();
        painter.moveTo(x, y);
        painter.quadraticCurveTo(x + size * 0.25, y - size, x + size, y - size);
        painter.quadraticCurveTo(x + size, y - size * 0.25, x, y);
        painter.fill();
    }
}

function smoothFrame(corner) {
    return (painter, {width, height, ink, accent, tint, spaces, curve}) => {
        const edge = spaces.space2;
        if (width <= 2 * edge || height <= 2 * edge) return;
        const bright = !corner;
        const border = painter.createLinearGradient(0, 0, width, height);
        border.addColorStop(0, tint(ink, bright ? 0.9 : 0.56));
        border.addColorStop(0.5, tint(accent, bright ? 0.76 : 0.25));
        border.addColorStop(1, tint(ink, bright ? 0.9 : 0.56));
        roundedPath(painter, edge, edge, width - 2 * edge, height - 2 * edge, curve - edge);
        painter.strokeStyle = border;
        painter.lineWidth = spaces.space2;
        painter.stroke();

        if (bright)
            return;
        roundedPath(painter, 0, 0, width, height, curve);
        painter.clip();
        const span = Math.min(width / 3, height / 3, spaces.space32 * 1.4);
        corner(painter, span, ink, accent, spaces);
        painter.translate(width, height);
        painter.rotate(Math.PI);
        corner(painter, span, accent, ink, spaces);
    };
}

// Relief edges and HUD brackets share the same small corner details. Draw
// inside the card so resizing never clips a stroke or shifts its contents.
function relief(p, {width, height, ink, accent, unit: u}) {
    p.fillStyle = accent;
    p.fillRect(0, 0, width, 3*u);
    p.fillRect(0, 0, 3*u, height);
    p.fillStyle = ink;
    p.fillRect(0, 0, width, u);
    p.fillRect(0, 0, u, height);
    p.fillRect(0, height-3*u, width, 2*u);
    p.fillRect(width-3*u, 0, 2*u, height);
    p.fillStyle = accent;
    p.fillRect(0, height-u, width, u);
    p.fillRect(width-u, 0, u, height);
}

function brackets(p, {width, height, ink, accent, unit: u, span}) {
    p.lineWidth = u;
    p.strokeStyle = accent;
    p.strokeRect(u/2, u/2, width-u, height-u);
    p.fillStyle = ink;
    for (const x of [0, width-span]) {
        p.fillRect(x, 0, span, 2*u);
        p.fillRect(x, height-2*u, span, 2*u);
    }
    for (const y of [0, height-span]) {
        p.fillRect(0, y, 2*u, span);
        p.fillRect(width-2*u, y, 2*u, span);
    }
}

function bars(p, {ink, accent, unit: u, span}) {
    for (let i = 0; i < 3; ++i) {
        p.fillStyle = i % 2 ? accent : ink;
        p.fillRect(span + (i*5 + 2)*u, 0, 3*u, 4*u);
    }
}

function bloom(p, {ink, accent, unit: u}) {
    p.fillStyle = ink;
    p.fillRect(5*u, 0, 3*u, 13*u);
    p.fillRect(0, 5*u, 13*u, 3*u);
    p.fillStyle = accent;
    p.fillRect(4*u, 4*u, 5*u, 5*u);
    p.fillRect(11*u, 2*u, 4*u, 2*u);
    p.fillRect(2*u, 11*u, 2*u, 4*u);
}

function prism(p, {ink, accent, unit: u, span}) {
    const gradient = p.createLinearGradient(0, 0, span * 2, 0);
    gradient.addColorStop(0, accent);
    gradient.addColorStop(1, ink);
    p.fillStyle = gradient;
    p.fillRect(0, 0, span*2, 3*u);
    p.fillRect(0, 0, 3*u, span);
}

function squareFrame(border, corner) {
    return (p, options) => {
        const {width, height, spaces} = options;
        const unit = Math.min(spaces.space2 / 2, width / 40, height / 40);
        const span = Math.min(width / 4, height / 4, spaces.space32);
        const dimensions = {width, height, ink: options.ink, accent: options.accent, unit, span};
        border(p, dimensions);
        corner(p, dimensions);
        p.translate(width, height);
        p.rotate(Math.PI);
        corner(p, dimensions);
    };
}

function frame(original, detail) {
    return {default: smoothFrame(original), pixel: squareFrame(relief, detail), hud: squareFrame(brackets, detail)};
}

export const frames = {
    gradient: frame(null, prism),
    tech: frame(techCorner, bars),
    floral: frame(floralCorner, bloom)
};

function effect(motif) {
    return (painter, options) => {
        const {width, height, curve} = options;
        roundedPath(painter, 0, 0, width, height, curve);
        painter.clip();
        painter.scale(width / 1000, height / 340);
        motif(painter, options);
    };
}

function ribbon(p, {ink, accent, tint}) {
    for (let x = 0; x < 1000; x += 25) {
        const y = Math.round(5 + 3 * Math.sin(x / 133)) * 20;
        p.fillStyle = tint(ink, 0.32);
        p.fillRect(x, y, 25, 60);
        p.fillStyle = tint(accent, 0.6);
        p.fillRect(x, y + 60, 25, 12);
    }
}

function waveform(p, {ink, accent, tint}) {
    for (let x = 0; x < 1000; x += 16) {
        const length = 28 + 66 * Math.abs(Math.sin(x / 82) * Math.sin(x / 179));
        p.fillStyle = tint(ink, 0.35);
        p.fillRect(x, 145 - length, 6, 2 * length);
        p.fillStyle = tint(accent, 0.74);
        p.fillRect(x, 134 - length, 6, 6);
    }
}

function scatter(symbol) {
    return (p, {ink, accent, tint}) => {
        for (let i = 0; i < 24; ++i) {
            const x = 30 + (i * 197) % 941, y = 24 + (i * 67) % 249;
            p.fillStyle = tint(i % 3 ? ink : accent, 0.78 - y / 630);
            symbol(p, x, y, 4 + i % 5);
        }
    };
}

function spark(p, x, y, u) {
    p.fillRect(x-u/2, y-2*u, u, 4*u);
    p.fillRect(x-2*u, y-u/2, 4*u, u);
}

function target(p, x, y, u) {
    p.fillRect(x-u/2, y-u/2, u, u);
    for (const offset of [-3, 1]) {
        p.fillRect(x+offset*u, y-1.5, 2*u, 3);
        p.fillRect(x-1.5, y+offset*u, 3, 2*u);
    }
}

function pixels(p, x, y, u) {
    p.fillRect(x, y, u * 2, u * 2);
    p.fillRect(x + 2*u, y - u, u, u);
}

function chevrons(p, x, y, u) {
    for (let i = 0; i < 3; ++i)
        p.fillRect(x + i*u, y + i*u, u*2, u);
}

export const effects = {
    aurora: {default: effect(aurora), pixel: effect(ribbon), hud: effect(waveform)},
    confetti: {default: effect(confetti), pixel: effect(scatter(pixels)), hud: effect(scatter(chevrons))},
    stars: {default: effect(stars), pixel: effect(scatter(spark)), hud: effect(scatter(target))}
};

// Draw once above the moving atlas. The artwork owns the composition and timing.
function overlayUnit(width, height) {
    // Keep fractional units when scaling the 300 x 100 banner to a miniature.
    return Math.max(0.25, Math.min(width / 300, height / 100));
}

function pixelOverlay(p, {width, height, ink, accent, tint}) {
    const u = 2 * overlayUnit(width, height);
    p.fillStyle = "rgba(255,255,255,0.36)";
    p.fillRect(0, 0, width, u);
    p.fillRect(0, u, u, height - u);
    p.fillStyle = "rgba(0,0,0,0.42)";
    p.fillRect(0, height - u, width, u);
    p.fillRect(width - u, 0, u, height - u);

    // Leave the top-left and bottom-right corners free for the printed dots.
    for (const color of [accent, ink]) {
        for (let row = 0; row < 8; ++row) {
            p.fillStyle = tint(color, 0.66 - row * 0.07);
            for (let x = row % 2; x < 26 - row * 3; x += 2)
                p.fillRect(width - (x + 2) * u, (row + 1) * u, u, u);
        }
        p.translate(width, height);
        p.rotate(Math.PI);
    }
}

function hudOverlay(p, {width, height, ink, tint}) {
    const u = overlayUnit(width, height);
    p.fillStyle = "rgba(0,0,0,0.16)";
    for (let y = 2*u; y < height; y += 3*u)
        p.fillRect(0, y, width, u);
    for (let side = 0; side < 2; ++side) {
        p.fillStyle = tint(ink, 0.85);
        for (let tick = -4; tick <= 4; ++tick)
            p.fillRect(5*u, height / 2 + tick*5*u, (tick === 0 ? 8 : 3)*u, u);
        p.fillStyle = "rgba(255,190,69,0.86)";
        p.fillRect(5*u, 5*u, 14*u, u);
        p.fillRect(5*u, 5*u, u, 8*u);
        p.fillRect(5*u, height - 6*u, 14*u, u);
        p.fillRect(5*u, height - 13*u, u, 8*u);
        p.translate(width, height);
        p.rotate(Math.PI);
    }
}

export const atlasOverlays = {pixel: pixelOverlay, hud: hudOverlay};
