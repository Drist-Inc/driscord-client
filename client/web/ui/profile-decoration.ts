import { ornamentColors, withContrast } from "./color-selection.js";
import { resolveOrnament } from "driscord-ornaments";

type Frame = {id:string; shape?:string; color?:string; rings?:number; marker?:boolean; asset?:{url?:string}};
type NameStyle = {id:string; style?:string; font?:string; color?:string; accent?:string};
type Catalog = {avatarFrames:Frame[]; displayNameStyles:NameStyle[]};
type Profile = {avatarFrame?:string; displayNameStyle?:string; displayNameFont?:string; displayNameColor?:string;
    color?:string; roleColor?:string};
type Context = {surface?: "bgPrimary"|"bgSecondary"|"bgTertiary"|"bgCard"|"bgFloating"|"popup"|"brand"|"neutral";
    compact?:boolean; appearancePreview?:boolean; hover?:boolean};

export function nameFont(font:string | undefined) {
    if (!font || font === "default") return "";
    const platform = navigator.platform;
    const windows = platform.startsWith("Win"), mac = platform.startsWith("Mac");
    switch (font) {
        case "monospace": return windows ? "Consolas" : mac ? "Menlo" : "monospace";
        case "serif": return windows || mac ? "Georgia" : "serif";
        case "rounded": return windows ? "Trebuchet MS" : mac ? "Arial Rounded MT Bold" : "DejaVu Sans";
        default: return "";
    }
}

let palette:Record<string,string> = {};
let catalog:Catalog | undefined;
let themeId:string | undefined;
let simple = false;
// Keep only decoration inputs, never a message or the full member record.
const labels = new WeakMap<HTMLElement, {profile:Profile; context:Context}>();

export function refreshProfileColors(colors:Record<string,string>, choices:Catalog | undefined, simplified:boolean) {
    const theme = document.documentElement.dataset.themeId;
    if (themeId === theme && catalog === choices && simple === simplified && Object.keys(colors).every(k => colors[k] === palette[k])) return;
    themeId = theme;
    palette = colors;
    catalog = choices;
    simple = simplified;
    for (const label of document.querySelectorAll<HTMLElement>("[data-name-style]")) {
        const input = labels.get(label);
        if (input) paintName(label, input.profile, input.context);
    }
    for (const ring of document.querySelectorAll<HTMLElement>(".avatar-decoration[data-frame]"))
        renderFrame(ring);
}

function renderFrame(ring:HTMLElement) {
    const frame = !simple && catalog?.avatarFrames.find(item => item.id === ring.dataset.frame);
    ring.replaceChildren();
    ring.className = "avatar-decoration";
    if (!frame) return;
    const ink = frame.color || palette.brand;
    const artwork = resolveOrnament(themeId, "avatar", frame);
    if (artwork.paint) {
        const canvas = document.createElement("canvas");
        canvas.width = canvas.height = 144;
        const {highlight, shade} = ornamentColors(ink, palette.bgFloating);
        const painter = canvas.getContext("2d");
        if (painter) artwork.paint(painter, {width:canvas.width, height:canvas.height,
            ink, highlight, shade, rings:frame.rings, marker:frame.marker});
        ring.classList.add("artwork");
        ring.append(canvas);
    } else {
        ring.style.color = ink;
        ring.classList.add("ring");
        if ((frame.rings ?? 0) > 1) ring.classList.add("inner-ring");
        if (frame.marker) ring.classList.add("marker");
    }
    // AvatarBox keeps the ring until the image is ready, including on decode failure.
    if (artwork.asset?.url) {
        const overlay = document.createElement("span");
        const image = new Image();
        image.onload = () => {
            if (overlay.parentElement !== ring) return;
            overlay.style.backgroundImage = "url(" + image.src + ")";
            ring.className = "avatar-decoration artwork";
            ring.replaceChildren(overlay);
        };
        ring.append(overlay);
        image.src = artwork.asset.url;
    }
}

function paintName(label:HTMLElement, profile:Profile, context:Context) {
    const enabled = !simple || context.appearancePreview;
    const style = enabled && profile.displayNameStyle
        ? catalog?.displayNameStyles.find(item => item.id === profile.displayNameStyle) : undefined;
    const ink = enabled && (profile.displayNameColor || profile.color || style?.color);
    const font = enabled ? profile.displayNameFont || style?.font : undefined;
    const surface = palette[context.surface ?? "bgPrimary"];
    const role = profile.roleColor || "";
    const main = ink ? withContrast(ink, surface) : "";
    const accent = !context.compact && style?.accent;
    const secondary = accent ? withContrast(accent, surface) : "";
    if (context.hover) {
        label.style.setProperty("--hover-ink", ink ? withContrast(ink, palette.bgHover) : "");
        label.style.setProperty("--hover-secondary", accent ? withContrast(accent, palette.bgHover) : "");
    }
    label.style.color = main && context.hover ? "var(--name-ink," + main + ")" : main || (/^#[\da-f]{6}$/i.test(role) ? role : "");
    label.style.fontFamily = nameFont(font);
    label.style.letterSpacing = font === "rounded" ? ".55px" : "";
    label.dataset.nameStyle = context.compact ? "" : style?.style || "";
    label.style.setProperty("--name-accent", secondary && context.hover ? "var(--name-secondary," + secondary + ")" : secondary);
}

export function paintProfile(avatar:HTMLElement | null, label:HTMLElement, profile:Profile, context:Context = {}) {
    if (avatar) {
        avatar.querySelector(".avatar-decoration")?.remove();
        if (profile.avatarFrame) {
            const ring = document.createElement("span");
            ring.dataset.frame = profile.avatarFrame;
            renderFrame(ring);
            avatar.append(ring);
        }
    }
    const {displayNameStyle, displayNameColor, displayNameFont, color, roleColor} = profile;
    if (displayNameStyle || displayNameColor || displayNameFont || color) {
        paintName(label, profile, context);
        labels.set(label, {profile:{displayNameStyle,displayNameColor,displayNameFont,color,roleColor}, context});
    } else if (label.hasAttribute("data-name-style")) {
        labels.delete(label);
        paintName(label, profile, context);
        delete label.dataset.nameStyle;
    } else label.style.color = roleColor && /^#[\da-f]{6}$/i.test(roleColor) ? roleColor : "";
}
