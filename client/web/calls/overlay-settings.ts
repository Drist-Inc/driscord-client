import type {OverlayCorner} from "./overlay-geometry.js";
type OverlaySettings = {
    enabled:boolean;
    onlySpeaking:boolean;
    editing:boolean;
    corner:OverlayCorner;
    position?:{x:number; y:number};
    viewportSize?:{width:number; height:number};
};

const storageKey = "driscord-voice-overlay";
function readOverlay(): OverlaySettings {
    const settings:OverlaySettings = {enabled:false, onlySpeaking:false, editing:false, corner:"topLeft"};
    try {
        const saved = JSON.parse(localStorage.getItem(storageKey) ?? "{}");
        settings.enabled = saved.enabled === true;
        settings.onlySpeaking = saved.onlySpeaking === true;
        if (["topLeft", "topRight", "bottomLeft", "bottomRight"].includes(saved.corner))
            settings.corner = saved.corner;
        const {x,y} = saved.position ?? {};
        if ([x,y].every(n => Number.isFinite(n) && n >= 0 && n <= 1)) settings.position = {x,y};
        const {width,height} = saved.viewportSize ?? {};
        if ([width,height].every(n => Number.isSafeInteger(n) && n > 0)) settings.viewportSize = {width,height};
    } catch { /* The in-memory settings still work when storage is blocked. */ }
    return settings;
}

let current = readOverlay();
export function overlaySettings(): Readonly<OverlaySettings> { return current; }

export function setOverlaySettings(patch:Partial<OverlaySettings>) {
    current = {...current, ...patch};
    // Selecting even the same corner resets a manually dragged position.
    if (patch.corner) delete current.position;
    const {editing, ...saved} = current;
    if (Object.keys(patch).some(key => key !== "editing")) {
        try { localStorage.setItem(storageKey, JSON.stringify(saved)); } catch { /* Session only. */ }
    }
    window.dispatchEvent(new Event("driscord-overlay-settings"));
}
