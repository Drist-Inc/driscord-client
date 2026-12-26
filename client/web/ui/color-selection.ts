// HSV components are in [0,1], just like QColor and Theme.hsvColor.
export type Hsv = { hue: number; saturation: number; value: number };

export function fromHex(hex: string, previousHue = 0): Hsv {
    const [r, g, b] = [1, 3, 5].map(i => parseInt(hex.slice(i, i + 2), 16) / 255);
    const value = Math.max(r, g, b);
    const delta = value - Math.min(r, g, b);
    // Achromatic colours have no hue. Keep the slider where the user left it.
    if (!delta) return {hue:previousHue, saturation:0, value};
    const sector = value === r ? (g - b) / delta
        : value === g ? 2 + (b - r) / delta : 4 + (r - g) / delta;
    return {hue:((sector + 6) % 6) / 6, saturation:delta / value, value};
}

export function toHex({hue, saturation, value}: Hsv): string {
    return "#" + [5, 3, 1].map(n => {
        const k = (n + hue * 6) % 6;
        const channel = value * (1 - saturation * Math.max(0, Math.min(k, 4 - k, 1)));
        return Math.round(channel * 255).toString(16).padStart(2, "0");
    }).join("").toUpperCase();
}

// Theme.withContrast moves each channel towards the same endpoint in ten steps.
export function withContrast(ink: string, surface: string): string {
    const channels = (hex: string) => [1, 3, 5].map(i => parseInt(hex.slice(i, i + 2), 16) / 255);
    function luminance(rgb: number[]) {
        const [r, g, b] = rgb.map(v => v <= .04045 ? v / 12.92 : ((v + .055) / 1.055) ** 2.4);
        return .2126 * r + .7152 * g + .0722 * b;
    }
    if (!/^#[\da-f]{6}$/i.test(ink)) return "";
    if (!/^#[\da-f]{6}$/i.test(surface)) return ink;
    const base = luminance(channels(surface));
    const limit = base > .179 ? 0 : 1;
    const color = channels(ink);
    for (let step = 0; step < 10; ++step) {
        const part = step / 10;
        const rgb = color.map(v => v * (1 - part) + limit * part);
        const light = luminance(rgb);
        if ((Math.max(base, light) + .05) / (Math.min(base, light) + .05) >= 4.5)
            return "#" + rgb.map(c => Math.round(c * 255).toString(16).padStart(2, "0")).join("").toUpperCase();
    }
    return limit ? "#FFFFFF" : "#000000";
}

// AvatarOrnament.qml uses QColor.lighter(152) and darker(235). A value
// above the HSV maximum consumes saturation before clipping to white.
export function ornamentColors(tint: string, surface: string) {
    const hsv = fromHex(tint);
    const value = hsv.value * 1.52;
    const highlight = toHex({hue:hsv.hue, value:Math.min(value, 1),
        saturation:Math.max(0, hsv.saturation - Math.max(0, value - 1))});
    return {highlight:withContrast(highlight, surface), shade:toHex({...hsv, value:hsv.value / 2.35})};
}
