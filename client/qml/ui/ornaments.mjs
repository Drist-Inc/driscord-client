import { avatars } from "./avatar-art.mjs";
import { frames, effects, atlasOverlays } from "./profile-art.mjs";

// A new theme can reuse a family and override individual painters via
// options.themes[themeId]. Theme IDs and family names are separate namespaces.
const families = new Map([
    ["classic-98", "pixel"],
    ["classic-98-graphite", "pixel"],
    ["classic-hl1", "hud"]
]);

const styles = {avatar: avatars, frame: frames, effect: effects};
const collections = new Map([
    ["kintsugi", {avatar: avatars.kintsugi, frame: frames.tech, effect: effects.stars}],
    ["bathyscaphe", {avatar: avatars.bathyscaphe, frame: frames.tech, effect: effects.aurora}],
    ["risograph", {avatar: avatars.risograph, frame: frames.gradient, effect: effects.confetti}],
    ["film-reel", {avatar: avatars.film, frame: frames.tech, effect: effects.stars}],
    ["mars-post", {avatar: avatars.postage, frame: frames.gradient, effect: effects.aurora}],
    ["stained-glass", {avatar: avatars.glass, frame: frames.gradient, effect: effects.aurora}]
]);

const original = {variant: "default", paint: null, asset: null};

function lookup(table, key) {
    return table && key && Object.prototype.hasOwnProperty.call(table, key) ? table[key] : undefined;
}

export function selectVariant(options, themeId, asset = null) {
    const exact = lookup(options?.themes, themeId);
    if (exact) return {variant: "theme", paint: exact, asset: null};
    const family = families.get(themeId);
    const paint = lookup(options, family);
    if (paint) return {variant: family, paint, asset: null};
    return {variant: "default", paint: options?.default || null, asset};
}

export function resolveOrnament(themeId, kind, item) {
    if (!item) return original;
    const table = styles[kind];
    const fallback = lookup(table, item.shape || item.style) || table.ring;
    const custom = collections.get(item.id)?.[kind];
    // Unregistered downloads keep their PNG, with the original vector style
    // while it loads or if it fails. Never replace them with a generic motif.
    if (item.asset?.url && !custom)
        return {variant: "default", paint: fallback?.default || null, asset: item.asset};
    const artwork = selectVariant(custom || fallback, themeId, item.asset);
    if (kind === "effect" && item.asset?.url) {
        // The themed painter is a fallback until the original animation is ready.
        artwork.asset = item.asset;
        artwork.overlay = selectVariant(atlasOverlays, themeId).paint;
    }
    return artwork;
}
