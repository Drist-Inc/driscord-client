import { appearanceCells } from "./account/appearance-grid.js";
import type { mountAccount } from "./account.js";
import { failureText } from "./ui/notices.js";
import { nameFont, paintProfile, refreshProfileColors } from "./ui/profile-decoration.js";
export { paintProfile };
export { withContrast } from "./ui/color-selection.js";
import { fromHex, toHex, withContrast } from "./ui/color-selection.js";
export { failureText };
import { playAlert, refreshAlerts } from "./sounds.js";
import { rankSettings } from "./settings/matcher.js";
import { preferences, setTelemetryChoice, telemetryChoice } from "./settings/preferences.js";
import { loadVoice } from "./settings/voice-loader.js";
export { preferences, loadVoice };
import { mobileSettingsHome, settingsBackTarget, settingsSlide } from "./settings/mobile-home.js";
import { mountOrnament, refreshOrnaments, type OrnamentMotion } from "./ui/profile-ornament.js";
export { clearOrnament } from "./ui/profile-ornament.js";
import { mediaFields, mediaHints, mediaSearchPreferences } from "./settings/media-fields.js";
export { audioProcessingPreferences } from "./settings/media-fields.js";
export { rankSettings, mediaFields, mediaHints };
export { regionLabel } from "./ui/region.js";
export { ChannelDraft, mediaPayload, voiceRegionReason, type ChannelMedia, type VoiceRegions } from "./settings/channel-draft.js";
export { ChannelPermissions, targetKey, type OverwriteTarget, type OverrideMode } from "./settings/channel-permissions.js";
export type { MediaSetting } from "./settings/media-fields.js";
import { mountKeybinds } from "./keybinds.js";
import type { Voice } from "./driscord_web.js";
import { attachAvatarReel, clearAvatarReel, parseAvatarReel, setAvatarReelMotion } from "./ui/avatar-reel.js";
import { overlaySettings, setOverlaySettings } from "./calls/overlay-settings.js";
export { overlaySettings, setOverlaySettings };

const get = (id: string) => document.getElementById(id)!;

import { styleSlider } from "./ui/slider.js";
export { styleSlider };
const preference = (key: string) => preferences.getItem("driscord-" + key);
Object.assign(window, {driscordTelemetryChoice: telemetryChoice});
function set(key: string, value: string) { preferences.setItem("driscord-" + key, value); }

const wallpaperDatabaseName = "driscord-settings";
const wallpaperStoreName = "wallpapers";
const wallpaperRecordId = "appearance";
const wallpaperReference = "indexeddb:appearance";
type WallpaperRecord = { id: string; blob: Blob };
let wallpaperDatabase: Promise<IDBDatabase> | undefined;
let wallpaperObjectUrl = "";
let wallpaperStorageError = "";

function openWallpaperDatabase(): Promise<IDBDatabase> {
    if (!("indexedDB" in window))
        return Promise.reject(new Error("В этом браузере недоступно хранилище обоев."));
    wallpaperDatabase ??= new Promise<IDBDatabase>((resolve, reject) => {
        const request = indexedDB.open(wallpaperDatabaseName, 1);
        let settled = false;
        request.onupgradeneeded = () => {
            if (!request.result.objectStoreNames.contains(wallpaperStoreName))
                request.result.createObjectStore(wallpaperStoreName, { keyPath: "id" });
        };
        request.onsuccess = () => {
            const database = request.result;
            if (settled) {
                database.close();
                return;
            }
            settled = true;
            database.onversionchange = () => database.close();
            resolve(database);
        };
        request.onerror = () => {
            if (settled) return;
            settled = true;
            reject(request.error ?? new Error("Не удалось открыть хранилище обоев."));
        };
        request.onblocked = () => {
            if (settled) return;
            settled = true;
            reject(new Error("Хранилище обоев занято другой вкладкой."));
        };
    }).catch(error => {
        wallpaperDatabase = undefined;
        throw error;
    });
    return wallpaperDatabase;
}

async function readWallpaper(): Promise<Blob | undefined> {
    const database = await openWallpaperDatabase();
    return new Promise((resolve, reject) => {
        const transaction = database.transaction(wallpaperStoreName, "readonly");
        const request = transaction.objectStore(wallpaperStoreName).get(wallpaperRecordId);
        request.onsuccess = () => resolve((request.result as WallpaperRecord | undefined)?.blob);
        request.onerror = () => reject(request.error ?? new Error("Не удалось прочитать обои."));
        transaction.onabort = () => reject(transaction.error ?? new Error("Не удалось прочитать обои."));
    });
}

async function writeWallpaper(blob: Blob | undefined): Promise<void> {
    const database = await openWallpaperDatabase();
    await new Promise<void>((resolve, reject) => {
        const transaction = database.transaction(wallpaperStoreName, "readwrite");
        const store = transaction.objectStore(wallpaperStoreName);
        if (blob)
            store.put({ id: wallpaperRecordId, blob } satisfies WallpaperRecord);
        else
            store.delete(wallpaperRecordId);
        transaction.oncomplete = () => resolve();
        transaction.onerror = () => reject(transaction.error ?? new Error("Не удалось сохранить обои."));
        transaction.onabort = () => reject(transaction.error ?? new Error("Не удалось сохранить обои."));
    });
}

const wallpaperLoad = (async () => {
    const savedWallpaper=preference("appearance-wallpaper")??"";
    if(savedWallpaper!==wallpaperReference&&wallpaperUrl(savedWallpaper)!=="none"){
        try{
            const response=await fetch(savedWallpaper);
            const blob=await response.blob();
            if(blob.size<=0||blob.size>32*1024*1024)
                throw new Error("Сохранённые обои превышают допустимый размер.");
            await writeWallpaper(blob);
            localStorage.setItem("driscord-appearance-wallpaper",wallpaperReference);
            wallpaperObjectUrl=URL.createObjectURL(blob);
        }catch(error){
            wallpaperStorageError=error instanceof Error?error.message:"Не удалось перенести обои в браузерное хранилище.";
        }
        return;
    }
    if(savedWallpaper!==wallpaperReference)return;
    try {
        const blob = await readWallpaper();
        if (!blob)
            throw new Error("Сохранённые обои не найдены.");
        wallpaperObjectUrl = URL.createObjectURL(blob);
    } catch (error) {
        wallpaperStorageError = error instanceof Error ? error.message : "Не удалось загрузить обои.";
    }
})();

function element<T extends keyof HTMLElementTagNameMap>(tag:T, text="") {
    const node = document.createElement(tag);
    node.textContent = text;
    return node;
}

// ServerIcon.qml uses up to three initials and scales the glyph with the tile.
export function setServerIcon(host:HTMLElement, name:string, url?:string, size=40) {
    const initials=name.trim().split(/\s+/).slice(0,3).map(word=>[...word][0]).join("").toUpperCase();
    const length=[...initials].length;
    host.textContent=initials;
    host.style.fontSize=Math.round((length>2?14:length>1?15:18)*size/40)+"px";
    setAvatar(host,url);
}

// SettingsSearchAnchor.qml highlights the complete setting, even if its control is disabled.
export function revealSetting(target:HTMLElement) {
    for (let group=target.closest("details");group;group=group.parentElement?.closest("details") ?? null)
        group.open=true;
    target.scrollIntoView({block:"nearest"});
    const controls="input:enabled,textarea:enabled,button:enabled,select:enabled";
    // Only the server tag selector has a focusItem among the account connection cards.
    const control=target.matches(".account-value-row, .account-connection:not(.account-tag), .diagnostic-report-card") ? undefined :
        target.matches(controls) ? target : [...target.querySelectorAll<HTMLElement>(controls)]
        .find(item=>item.getClientRects().length && item.getAttribute("aria-hidden")!=="true");
    if (!control && !target.hasAttribute("tabindex")) target.tabIndex=-1;
    if (target.dataset.setting !== "user.account.avatar") (control ?? target).focus({preventScroll:true});
    const style=getComputedStyle(target);
    const ring="1px solid "+style.getPropertyValue("--focus-ring");
    target.animate([{outline:ring,outlineOffset:"-1px"},{outline:ring,outlineOffset:"-1px"}],
        {duration:parseFloat(style.getPropertyValue("--attention-time"))});
}

// Keep ephemeral dialogs in the top layer through SurfaceExitTransition.
export function removeAfterExit(dialog:HTMLDialogElement) {
    const transitions=dialog.getAnimations().filter(animation=>"transitionProperty" in animation);
    if (!transitions.length) return dialog.remove();
    return Promise.allSettled(transitions.map(animation=>animation.finished)).then(()=>{
        if (!dialog.open) dialog.remove();
    });
}

export const svg = (name:string) => {
    const node = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    const use = document.createElementNS(node.namespaceURI!, "use");
    use.setAttribute("href", "#i-" + name);
    node.append(use);
    return node;
};

// SettingsSearchField.qml uses the same caption and back action in every settings dialog.
export function settingsSearch() {
    const panel=element("div");
    panel.className="settings-search";
    const title="Поиск настроек";
    const field=element("input");
    field.type="search";
    field.ariaLabel=title;
    field.placeholder="Поиск по названию или описанию";
    const back=element("button");
    back.type="button";
    back.ariaLabel=back.title="К результатам";
    back.append(svg("arrow-left"),element("span",back.title));
    back.hidden=true;
    const caption=element("span",title);
    caption.onclick=()=>field.focus();
    panel.append(caption,field,back);
    return {panel,field,back};
}

type Artwork = {revision:string; url?:string; slice?:number; frames?:number; fps?:number};
type Choice = {id:string; name:string; name_ru:string; nameRu:string; asset?:Artwork; style?:string;
    color?:string; accent?:string; font?:string; rings?:number; marker?:boolean; shape?:string;
    base?:string; colors?: {token:string; value:string}[]};
type Catalog = {themes:Choice[]; avatarFrames:Choice[]; profileFrames:Choice[]; profileEffects:Choice[]; displayNameStyles:Choice[]};
let catalog: Catalog | undefined;
const systemLight = matchMedia("(prefers-color-scheme: light)");
const themeName = (choice:Choice) => document.documentElement.lang === "en" ? choice.name : choice.nameRu || choice.name;
const defaultTheme = "dark";
const palette = (base:string) => base === "system" ? (systemLight.matches ? "light" : "dark") : base === "classic-98" ? "light" : base;

export function appearanceCatalog() { return catalog; }

export async function loadCatalog() {
    window.dispatchEvent(new Event("driscord-catalog-loading"));
    try {
        const response = await fetch("/users/customization-catalog");
        if (!response.ok) throw new Error();
        const data = await response.json();
        const choices = (items:Choice[] = []) => items.map(item => {
            const asset = item.asset;
            const artwork = asset && /^[0-9a-f]{64}$/.test(asset.revision)
                ? {...asset, url:"/users/customization-assets/png/" + asset.revision} : undefined;
            return {...item, nameRu:item.name_ru, asset:artwork};
        });
        catalog = {themes:choices(data.themes),avatarFrames:choices(data.avatar_frames),
            profileFrames:choices(data.profile_frames),profileEffects:choices(data.profile_effects),
            displayNameStyles:choices(data.display_name_styles)};
        Object.assign(window, {driscordDecorations:catalog});
        applyAppearance();
        window.dispatchEvent(new Event("driscord-decorations"));
    } catch { window.dispatchEvent(new Event("driscord-catalog-error")); }
}

const reducedMotion=matchMedia("(prefers-reduced-motion: reduce)");
document.addEventListener("visibilitychange",refreshOrnaments);
reducedMotion.addEventListener("change",refreshOrnaments);

export function paintOrnament(card:HTMLElement, cover:HTMLElement,
                              profile:{profileEffect?:string;profileFrame?:string}, mode:OrnamentMotion="always") {
    const effect=catalog?.profileEffects.find(item=>item.id===profile.profileEffect);
    const frame=catalog?.profileFrames.find(item=>item.id===profile.profileFrame);
    mountOrnament(card,cover,effect,frame,mode,reducedMotion);
}

// AvatarTintProvider passes UTF-16 code units to directory::avatar_color_index.
export function avatarTint(name:string, foreground?:string) {
    if (!name) return "var(--brand)";
    let hash = 0;
    for (let i=0; i<name.length; ++i) hash = (hash * 31 + name.charCodeAt(i)) & 0xffff;
    const token = "--avatar-" + (hash % 6);
    if (foreground) return withContrast(getComputedStyle(document.documentElement).getPropertyValue(token).trim(), foreground);
    return "var(" + token + ")";
}

export function setAvatar(host: HTMLElement, url?: string) {
    clearAvatarReel(host);
    host.querySelector("img")?.remove();
    host.querySelector(".avatar-reel")?.remove();
    host.classList.remove("has-avatar-reel");
    if (!url) return;
    let address: URL;
    try { address = new URL(url, location.origin); } catch { return; }
    if (address.origin !== location.origin || !/^\/(users|servers)\//.test(address.pathname)) return;
    const reel=parseAvatarReel(address.href);
    if(reel) address.href=reel.posterUrl;
    const fallback = host.textContent || "";
    const image = new Image();
    image.loading = "lazy";
    image.alt = "";
    image.onerror = () => image.replaceWith(fallback);
    image.src = address.href;
    host.replaceChildren(image);
    if(reel) attachAvatarReel(host,reel);
}

// Call when an avatar begins or stops speaking. The atlas is fetched only on first playback.
export function setAvatarMotion(host:HTMLElement, speaking:boolean) {
    setAvatarReelMotion(host,speaking);
}

const themeProperties:Record<string,string> = {
    bgPrimary:"--base",bgSecondary:"--panel",bgTertiary:"--tertiary",bgCard:"--card",bgFloating:"--floating",
    bgHover:"--hover",bgSelected:"--selected",divider:"--line",textStrong:"--strong",textNormal:"--normal",
    textMuted:"--muted",textFaint:"--faint",brand:"--brand",green:"--green",red:"--red",yellow:"--yellow",
    scrollTrack:"--scroll-track",scrollThumb:"--scroll-thumb",
    neutral:"--neutral",neutralHover:"--neutral-hover",railIcon:"--rail",popup:"--popup",
    focusRing:"--focus-ring",popupBorder:"--popup-border",brandSoft:"--brand-soft",
    brandHover:"--brand-hover",brandActive:"--brand-active"
};
// Read the generated Theme.qml variables once per base, including catalog thumbnails.
const defaultColors = new Map<string,Record<string,string>>();
function paletteColors(theme:Choice|undefined,base:string) {
    if (!["light","dark","contrast","amoled"].includes(base)) base=defaultTheme;
    let defaults = defaultColors.get(base);
    if (!defaults) {
        const sample = element("span");
        sample.hidden = true;
        sample.dataset.theme=base;
        document.body.append(sample);
        const style = getComputedStyle(sample);
        defaults = Object.fromEntries(Object.entries(themeProperties).map(([name,key]) => [name,style.getPropertyValue(key).trim()]));
        sample.remove();
        defaultColors.set(base,defaults);
    }
    const result = {...defaults};
    for (const {token,value} of theme?.colors ?? [])
        if (Object.hasOwn(themeProperties,token) && /^#[\da-f]{6}$/i.test(value)) result[token]=value;
    return result;
}
const activePalette=(theme:Choice|undefined,read=preference)=>{
    const base=palette(theme?.base||read("theme")||defaultTheme);
    if(read("appearance-scheduled")!=="true"||base==="contrast")return base;
    const lightAt=Number(read("appearance-light-at")??420),darkAt=Number(read("appearance-dark-at")??1140);
    if(lightAt===darkAt)return base;
    const now=new Date(),minute=now.getHours()*60+now.getMinutes();
    const inLight=lightAt<darkAt?minute>=lightAt&&minute<darkAt:minute>=lightAt||minute<darkAt;
    return inLight?"light":"dark";
};
let activeColors:Record<string,string>;
export function paintRoleColor(label:HTMLElement, color?:string) {
    // Selected rows are the least contrasting surface shared by chat and the roster.
    const ink = color && withContrast(color,activeColors.bgSelected);
    if (ink) {
        label.dataset.roleColor = color;
        label.style.setProperty("--role-color",ink);
    } else {
        delete label.dataset.roleColor;
        label.style.removeProperty("--role-color");
    }
}

export function paintTagColor(tag:HTMLElement, color?:string) {
    const tint = color && /^#[\da-f]{6}$/i.test(color) ? color : "";
    tag.dataset.tagColor = tint;
    const ink = tint || activeColors.brand;
    tag.style.setProperty("--tag-color",ink);
    // ServerTagBadge blends the original tint into the panel before drawing text.
    const surface = "#" + [1,3,5].map(i => {
        const base = parseInt(activeColors.bgSecondary.slice(i,i+2),16);
        const channel = parseInt(ink.slice(i,i+2),16);
        return Math.round(base * .84 + channel * .16).toString(16).padStart(2,"0");
    }).join("");
    tag.style.color = withContrast(ink,surface);
}

function applyThemeColors(theme:Choice|undefined) {
    const base=palette(theme?.base||preference("theme")||defaultTheme);
    const selected=activePalette(theme);
    const root=document.documentElement;
    root.dataset.theme=selected;
    const custom=base===selected ? theme : catalog?.themes.find(item=>item.id===selected);
    const themeId=custom?.id || selected;
    const isClassic=themeId==="classic-98" || themeId==="classic-98-graphite" || themeId==="classic-hl1";
    root.dataset.themeId=themeId;
    document.body.classList.toggle("classic-chrome", isClassic);
    root.style.colorScheme=selected==="light" ? "light":"dark";
    for(const key of Object.values(themeProperties)) root.style.removeProperty(key);
    root.style.removeProperty("--brand-hover");
    root.style.removeProperty("--brand-active");
    for(const {token,value} of custom?.colors ?? []) {
        if (Object.hasOwn(themeProperties,token) && /^#[\da-f]{6}$/i.test(value))
            root.style.setProperty(themeProperties[token],value);
    }
    const colors=paletteColors(custom,selected);
    const accent=preference("accent");
    if (selected!=="contrast" && preference("simple")!=="true" && accent && /^#[\da-f]{6}$/i.test(accent)) {
        colors.brand=accent;
        root.style.setProperty("--brand",accent);
        root.style.setProperty("--brand-hover","color-mix(in srgb, var(--brand) calc(100% / 1.22), black)");
        root.style.setProperty("--brand-active","color-mix(in srgb, var(--brand) calc(100% / 1.45), black)");
        root.style.removeProperty("--brand-soft");
    } else if (isClassic) {
        root.style.setProperty("--brand-hover","color-mix(in srgb, var(--brand) 90%, white)");
        root.style.setProperty("--brand-active","color-mix(in srgb, var(--brand) 80%, black)");
    }
    activeColors = colors;
    root.style.setProperty("--timer-text",withContrast(colors.green,colors.bgSelected));
    for (const label of document.querySelectorAll<HTMLElement>("[data-role-color]"))
        paintRoleColor(label,label.dataset.roleColor);
    for (const tag of document.querySelectorAll<HTMLElement>("[data-tag-color]"))
        paintTagColor(tag,tag.dataset.tagColor);
    const simple = selected === "contrast" || preference("simple") === "true";
    document.body.classList.toggle("simple-appearance", simple);
    refreshProfileColors(colors, catalog, simple);
}
function applyAppearance() {
    const selected = preference("theme") || defaultTheme;
    const theme = catalog?.themes.find(item => item.id === selected);
    const root = document.documentElement;
    applyThemeColors(theme);
    root.style.setProperty("--chat-scale", String(Math.max(.8,Math.min(1.5, Number(preference("chat-scale")) || 1))));
    document.body.classList.toggle("reduced-motion",preference("reduce-motion")==="true");
    document.documentElement.style.zoom = String(Math.max(.75, Math.min(1.5, Number(preference("scale")) || 1)));
    document.body.classList.toggle("dense",preference("dense")==="true");
    refreshOrnaments();
}
function wallpaperUrl(data:string) {
    return /^data:image\/(?:png|jpeg|webp);base64,[A-Za-z0-9+/]+=*$/.test(data) || data.startsWith("blob:")
        ? 'url("'+data+'")' : "none";
}
function applyWallpaper() {
    const app=get("app");
    const savedWallpaper=preference("appearance-wallpaper")??"";
    const url=savedWallpaper===wallpaperReference?wallpaperObjectUrl:savedWallpaper;
    const image=document.body.classList.contains("simple-appearance")?"none":wallpaperUrl(url);
    const scope=preference("appearance-wallpaper-scope")==="client"?"client":"chat";
    if (image==="none") delete app.dataset.wallpaper;
    else app.dataset.wallpaper=scope;
    app.style.setProperty("--wallpaper-url",image);
    app.style.setProperty("--wallpaper-tint",Math.round(100*Number(preference("appearance-wallpaper-tint")??.88))+"%");
    app.style.setProperty("--wallpaper-brightness",preference("appearance-brightness")??"1");
    app.style.setProperty("--wallpaper-blur",Number(preference("appearance-blur")??0)*24+"px");
}
applyAppearance();
if (get("app")) {
    applyWallpaper();
    void wallpaperLoad.then(() => applyWallpaper());
}
systemLight.addEventListener("change",applyAppearance);

const pages = [
    ["account","Учётная запись","пароль код восстановления вход имя статус"],
    ["profile","Оформление профиля","профиль аватар баннер цвет"],
    ["general","Общие","уведомления звонки звук язык English"],
    ["audio","Аудио","аудио микрофон динамики шум эхо громкость автопрослушивание активностей"],
    ["camera","Видео","камера фон видео размытие показ экрана качество трансляция битрейт кадры"],
    ["keys","Горячие клавиши","сочетания поиск навигация"],
    ["advanced","Дополнительно","диагностика журнал версия"],
    ["spaces","Пространства","space monitor video playback preview avatar movement cells room voice auto join"],
    ["appearance","Внешний вид клиента","тема масштаб размер"],
] as const;
type Page = typeof pages[number][0];
export type SettingsPage = Page;

export function confirmDialog(title: string, message: string, action: string | {accept: string; reject: string}, accept: () => void, preview?: HTMLElement, host = document) {
    const dialog = element("dialog");
    dialog.className = "web-panel confirm-dialog";
    dialog.ariaLabel = title;
    const header = element("header");
    header.append(element("h2", title));
    dialog.append(header, element("p", message));
    if (preview) dialog.append(preview);
    const footer = element("footer");
    const cancel = element("button", typeof action === "string" ? "Отмена" : action.reject);
    cancel.onclick = () => dialog.close();
    const commit = element("button", typeof action === "string" ? action : action.accept);
    commit.className = "danger";
    commit.onclick = () => { dialog.close(); accept(); };
    if (typeof action === "string") footer.append(cancel, commit);
    else footer.append(commit, cancel);
    dialog.append(footer);
    dialog.onclose = () => removeAfterExit(dialog);
    host.body.append(dialog);
    dialog.showModal();
    cancel.focus();
    return dialog;
}

type ColorControl = HTMLDivElement & {
    input: HTMLInputElement; trigger: HTMLButtonElement; value: string; disabled: boolean;
    preview?: (color?: string) => void;
    previewTarget?: HTMLElement;
    fallbackColor?: string;
};

export function colorControl(value: string, label: string, defaultValue = "", fallback = "var(--brand)") {
    const root = element("div") as ColorControl;
    root.className = "server-color-field";
    const trigger = root.trigger = element("button");
    trigger.className = "server-color-trigger";
    trigger.title = "Выбрать цвет";
    trigger.ariaLabel = label;
    trigger.ariaExpanded = "false";
    const field = root.input = element("input");
    field.className = "server-color-input";
    field.autocomplete = "off";
    field.spellcheck = false;
    field.maxLength = 7;
    field.pattern = "(?:#[a-fA-F0-9]{6})?";
    field.placeholder = "Цвет по умолчанию";
    field.ariaLabel = label;
    field.setAttribute("aria-description", "Введите #RRGGBB или оставьте поле пустым, чтобы использовать цвет по умолчанию.");
    field.value = value;
    const reset = element("button", "По умолчанию");
    reset.className = "color-reset";
    reset.onclick = () => choose(defaultValue);
    trigger.type = reset.type = "button";
    const swatches = element("div");
    swatches.className = "server-color-palette";
    swatches.popover = "auto";
    const presets = element("div");
    presets.className = "color-presets";
    const update = () => {
        trigger.style.setProperty("--color", /^#[\da-f]{6}$/i.test(field.value) ? field.value : defaultValue || root.fallbackColor || fallback);
        trigger.setAttribute("aria-description", field.value || field.placeholder);
        reset.disabled = field.disabled || field.value.toLowerCase() === defaultValue.toLowerCase();
        for (const swatch of presets.querySelectorAll("button")) {
            const selected = swatch.title.toLowerCase() === field.value.toLowerCase();
            swatch.ariaPressed = String(selected);
            if (selected) swatch.setAttribute("aria-description", "Выбранный цвет");
            else swatch.removeAttribute("aria-description");
        }
    };
    function close() {
        swatches.hidePopover();
        trigger.focus({preventScroll:true});
    }
    function choose(color: string) {
        if (field.disabled) return;
        field.value = color.toUpperCase();
        close();
        field.dispatchEvent(new Event("input", {bubbles:true}));
        field.dispatchEvent(new Event("change", {bubbles:true}));
    }
    function position() {
        if (!swatches.matches(":popover-open")) return;
        if (!root.offsetWidth) return swatches.hidePopover();
        const rect = root.getBoundingClientRect();
        const scale = Number(document.documentElement.style.zoom) || 1;
        const left = Math.max(8, Math.min(rect.left / scale, innerWidth / scale - swatches.offsetWidth - 8));
        const preview = root.previewTarget?.getBoundingClientRect();
        // ProfileAppearanceDialog pins the preview only in its single-column layout.
        const pinned = preview && rect.top >= preview.bottom && rect.left < preview.right;
        const top = pinned ? preview.bottom / scale + 8 : 8;
        const room = Math.max(1, innerHeight / scale - top - 8);
        swatches.style.maxHeight = room + "px";
        swatches.style.setProperty("--plane-height", (pinned ? room - 224 : (room - 32) / 2) + "px");
        swatches.style.left = left + "px";
        swatches.style.top = Math.max(top, Math.min(rect.bottom / scale + 4, innerHeight / scale - swatches.offsetHeight - 8)) + "px";
    }
    const resize = new ResizeObserver(position);
    function action(name: string, run: () => void) {
        const button = element("button", name);
        button.type = "button";
        button.onclick = run;
        return button;
    }
    function showCustom() {
        const initial = field.value;
        const color = getComputedStyle(trigger).getPropertyValue("--color").trim();
        swatches.classList.add("custom");
        customColor(swatches, color, value => {
            if (root.offsetWidth && !field.disabled && field.value === initial) choose(value);
            else close();
        }, close, root.preview);
        position();
    }
    function focusSwatch(index: number) {
        const tiles = presets.querySelectorAll("button");
        const swatch = tiles[(index + tiles.length) % tiles.length];
        swatch.focus({preventScroll:true});
        swatch.scrollIntoView({block:"nearest"});
    }
    trigger.onclick = () => {
        if (swatches.matches(":popover-open")) return swatches.hidePopover();
        const colors = getComputedStyle(document.documentElement);
        presets.replaceChildren();
        for (let i=0; i<6; i++) {
            const color = colors.getPropertyValue("--avatar-" + i).trim().toUpperCase();
            const preset = action("", () => choose(color));
            preset.title = color;
            preset.ariaLabel = "Выбрать %1".replace("%1",color);
            preset.className = "server-color-option";
            preset.style.setProperty("--color",color);
            preset.append(svg("check"));
            preset.onkeydown = event => {
                if (event.key !== "ArrowLeft" && event.key !== "ArrowRight") return;
                event.preventDefault();
                focusSwatch(i + (event.key === "ArrowLeft" ? -1 : 1));
            };
            presets.append(preset);
        }
        update();
        swatches.classList.remove("custom");
        const actions = element("div");
        actions.className = "palette-actions";
        actions.append(action("Свой цвет",showCustom), action("По умолчанию",() => choose(defaultValue)));
        swatches.replaceChildren(element("strong","Выбрать цвет"),presets,actions);
        swatches.showPopover();
        position();
        const selected = [...presets.querySelectorAll("button")].findIndex(tile => tile.ariaPressed === "true");
        focusSwatch(Math.max(0,selected));
    };
    swatches.addEventListener("beforetoggle", event => {
        if (event.newState === "closed") root.preview?.();
    });
    swatches.ontoggle = () => {
        const open = swatches.matches(":popover-open");
        trigger.ariaExpanded = String(open);
        if (open) {
            resize.observe(root);
            resize.observe(swatches);
            resize.observe(document.documentElement);
            if (root.previewTarget) resize.observe(root.previewTarget);
            window.addEventListener("resize", position);
            document.addEventListener("scroll",position,true);
        } else {
            resize.disconnect();
            window.removeEventListener("resize", position);
            document.removeEventListener("scroll",position,true);
        }
    };
    swatches.onkeydown = event => {
        if (event.key === "Escape") { event.preventDefault(); event.stopPropagation(); close(); }
    };
    field.addEventListener("input", update);
    root.append(trigger, field, reset, swatches);
    let fallbackColor: string | undefined;
    Object.defineProperty(root, "fallbackColor", {get: () => fallbackColor, set: (v:string) => { fallbackColor=v; update(); }});
    Object.defineProperty(root, "value", {get: () => field.value, set: (v:string) => { field.value=v; update(); }});
    Object.defineProperty(root, "disabled", {
        get: () => field.disabled,
        set: (disabled: boolean) => {
            field.disabled = trigger.disabled = disabled;
            if (disabled && swatches.matches(":popover-open")) swatches.hidePopover();
            update();
        }
    });
    update();
    return root;
}

// ColorSelectionPanel.qml keeps a draft until Apply or Enter.
function customColor(palette: HTMLElement, initial: string, accept: (color:string) => void,
    cancel: () => void, preview?: (color:string) => void) {
    const rgb = /^#[\da-f]{6}$/i.test(initial) ? initial : "#5865F2";
    let color = fromHex(rgb);
    const hue = element("input");
    hue.type = "range"; hue.min = "0"; hue.max = "360";
    hue.ariaLabel = "Тон";
    const hex = element("input");
    hex.className = "color-hex";
    hex.maxLength = 7;
    hex.pattern = "#[a-fA-F0-9]{6}";
    hex.required = true;
    hex.autocomplete = "off";
    hex.spellcheck = false;
    hex.ariaLabel = "Цвет в шестнадцатеричном формате";
    hex.setAttribute("aria-description","Введите #RRGGBB.");
    const invalid = element("span", "Используйте #RRGGBB.");
    invalid.className = "color-invalid";
    invalid.hidden = true;
    const plane = element("div");
    plane.className = "color-plane";
    plane.tabIndex = 0;
    plane.role = "slider";
    plane.ariaLabel = "Насыщенность и яркость";
    plane.setAttribute("aria-description","Меняйте насыщенность стрелками влево и вправо, а яркость - стрелками вверх и вниз.");
    const output = element("output");
    const toolbar = element("div");
    toolbar.className = "palette-actions";
    const save = element("button","Применить");
    const back = element("button","Отмена");
    save.type = back.type = "button";
    toolbar.append(back,save);
    function paint() {
        hue.value = String(color.hue * 360);
        palette.style.setProperty("--hue",String(color.hue * 360));
        plane.style.setProperty("--x",String(color.saturation));
        plane.style.setProperty("--y",String(1 - color.value));
        const value = toHex(color);
        output.value = hex.value = value;
        output.style.setProperty("--color",value);
        plane.setAttribute("aria-valuenow",String(Math.round(color.saturation * 100)));
        plane.setAttribute("aria-valuetext",value);
        save.disabled = false;
        invalid.hidden = true;
        preview?.(value);
    }
    const clamp = (v:number) => Math.min(1,Math.max(0,v));
    function point(event: PointerEvent) {
        if (!plane.hasPointerCapture(event.pointerId)) return;
        const rect = plane.getBoundingClientRect();
        color.saturation = clamp((event.clientX - rect.x) * plane.offsetWidth / rect.width / Math.max(1,plane.offsetWidth - 1));
        color.value = 1 - clamp((event.clientY - rect.y) * plane.offsetHeight / rect.height / Math.max(1,plane.offsetHeight - 1));
        paint();
    }
    plane.onpointerdown = event => {
        if (event.button !== 0) return;
        plane.focus({preventScroll:true});
        plane.setPointerCapture(event.pointerId);
        point(event);
    };
    plane.onpointermove = point;
    function enter(event: KeyboardEvent) {
        if (event.key !== "Enter") return;
        event.preventDefault();
        if (!save.disabled) save.click();
    }
    plane.onkeydown = event => {
        switch (event.key) {
            case "ArrowLeft": color.saturation = clamp(color.saturation - .01); break;
            case "ArrowRight": color.saturation = clamp(color.saturation + .01); break;
            case "ArrowUp": color.value = clamp(color.value + .01); break;
            case "ArrowDown": color.value = clamp(color.value - .01); break;
            default: return enter(event);
        }
        event.preventDefault();
        paint();
    };
    hue.oninput = () => { color.hue = Number(hue.value) / 360; paint(); };
    back.onclick = cancel;
    save.onclick = () => accept(output.value);
    const label = (name:string, control:HTMLElement) => {
        const row = element("label");
        row.append(element("span",name), control);
        return row;
    };
    const before = element("span");
    before.className = "color-initial";
    before.style.backgroundColor = rgb;
    const samples = element("div");
    samples.className = "color-samples";
    samples.append(label("Текущий", before), label("Новый", output), label("Шестнадцатеричный формат", hex));
    hex.oninput = () => {
        save.disabled = !hex.validity.valid;
        invalid.hidden = !save.disabled;
        if (!save.disabled) {
            color = fromHex(hex.value,color.hue);
            paint();
        }
    };
    hex.onkeydown = enter;
    palette.replaceChildren(plane, label("Тон",hue), samples, invalid, toolbar);
    paint();
    hex.focus({preventScroll:true});
    hex.select();
}

export type SettingsOption = { id: string; name: string; disabled?: boolean; previewFont?: string; tooltip?: string };
export function displayNameFonts(inherited: string): SettingsOption[] {
    const names:Record<string,string> = {default:"Шрифт интерфейса", rounded:"Скруглённый",
        serif:"С засечками", monospace:"Моноширинный"};
    const fonts = new Set(catalog?.displayNameStyles.map(item => item.font).filter((id): id is string => !!id));
    return [{id:"", name:inherited}, ...[...fonts].map(id => ({id, name:names[id] || id, previewFont:id}))];
}

let nextComboId = 0;

// The same popup serves settings, device pickers and server administration.
export function comboBox(title: string, initial: string, options: SettingsOption[], changed: (value: string) => void,
                         placeholder?: string) {
    const root = element("div");
    root.className = "media-select";
    const trigger = element("button");
    trigger.type = "button";
    trigger.className = "media-select-trigger";
    const menu = element("div");
    menu.id = "combo-" + ++nextComboId;
    menu.className = "media-select-menu";
    menu.popover = "manual";
    menu.setAttribute("role", "listbox");
    menu.setAttribute("aria-label", title);
    menu.hidden = true;
    trigger.setAttribute("role", "combobox");
    trigger.setAttribute("aria-label", title);
    trigger.setAttribute("aria-haspopup", "listbox");
    trigger.setAttribute("aria-expanded", "false");
    trigger.setAttribute("aria-controls", menu.id);
    let value = initial;
    const indicator = svg("chevron-down");
    indicator.setAttribute("aria-hidden", "true");
    let closeGeneration = 0;

    function close() {
        trigger.setAttribute("aria-expanded", "false");
        if (!menu.matches(":popover-open")) return;
        menu.hidePopover();
        const generation = ++closeGeneration;
        const transitions = menu.getAnimations().filter(animation => "transitionProperty" in animation);
        if (!transitions.length) {
            menu.hidden = true;
            return;
        }
        void Promise.allSettled(transitions.map(animation => animation.finished)).then(() => {
            if (generation === closeGeneration && !menu.matches(":popover-open")) menu.hidden = true;
        });
    }
    // DiscordComboBox.qml handles the wheel on the closed control only.
    trigger.addEventListener("wheel", event => {
        if (trigger.disabled || !menu.hidden || !options.length || event.ctrlKey || event.shiftKey ||
            event.altKey || event.metaKey || !event.deltaY) return;
        event.preventDefault();
        const step=Math.sign(event.deltaY);
        let index=options.findIndex(option=>option.id===value)+step;
        while (options[index]?.disabled) index+=step;
        if (options[index]) {
            value=options[index].id;
            renderOptions();
            changed(value);
        }
    }, {passive:false});
    function optionLabel(button:HTMLButtonElement, option?:SettingsOption) {
        const font = option?.previewFont;
        button.textContent = font ? (document.documentElement.lang === "en" ? "Aa Bb 123" : "Аа Бб 123")
            : option?.name ?? placeholder ?? "";
        button.style.fontFamily = nameFont(font);
        button.style.letterSpacing = font === "rounded" ? ".55px" : "";
    }
    function renderOptions() {
        const selected = options.find(option => option.id === value) ?? (placeholder ? undefined : options[0]);
        value = selected?.id ?? "";
        optionLabel(trigger, selected);
        trigger.classList.toggle("placeholder", !selected && !!placeholder);
        trigger.title = selected?.name ?? placeholder ?? "";
        if (selected?.previewFont) trigger.setAttribute("aria-description", selected.name);
        else trigger.removeAttribute("aria-description");
        trigger.append(indicator);
        menu.replaceChildren();
        for (const option of options) {
            const item = element("button");
            item.type = "button";
            item.className = "media-select-option";
            optionLabel(item, option);
            if (option.previewFont) item.ariaLabel = option.name;
            if (option.tooltip) item.title = option.tooltip;
            item.setAttribute("role", "option");
            item.setAttribute("aria-selected", String(option.id === value));
            item.disabled = option.disabled ?? false;
            item.tabIndex = -1;
            item.onclick = () => {
                value = option.id;
                close();
                trigger.focus({ preventScroll: true });
                renderOptions();
                changed(value);
            };
            menu.append(item);
        }
    }
    function position() {
        const bounds = trigger.getBoundingClientRect();
        const zoom = Number(document.documentElement.style.zoom) || 1;
        const below = (innerHeight - bounds.bottom) / zoom;
        const above = bounds.top / zoom;
        const flip = below < Math.min(320, menu.scrollHeight + 10) && above > below;
        const width = Math.min(innerWidth / zoom - 16, Math.max(bounds.width / zoom, root.classList.contains("compact") ? 0 : 128));
        menu.style.width = width + "px";
        menu.style.left = Math.max(8, Math.min(bounds.left / zoom, innerWidth / zoom - width - 8)) + "px";
        menu.style.maxHeight = Math.min(320, Math.max(56, (flip ? above : below) - 12)) + "px";
        menu.style.top = (flip ? above - menu.offsetHeight - 4 : bounds.bottom / zoom + 4) + "px";
    }
    function onScroll(event:Event) {
        if (event.target !== menu) close();
    }
    menu.ontoggle = () => {
        if (menu.matches(":popover-open")) {
            window.addEventListener("resize", position);
            document.addEventListener("scroll", onScroll, true);
            document.addEventListener("pointerdown", onOutsidePointer, true);
        } else {
            window.removeEventListener("resize", position);
            document.removeEventListener("scroll", onScroll, true);
            document.removeEventListener("pointerdown", onOutsidePointer, true);
        }
    };
    function onOutsidePointer(event: PointerEvent) {
        if (!root.contains(event.target as Node | null)) close();
    }
    function open() {
        if (menu.matches(":popover-open") || !options.length) return;
        ++closeGeneration;
        menu.hidden = false;
        menu.showPopover();
        position();
        trigger.setAttribute("aria-expanded", "true");
        const selected = menu.querySelector<HTMLButtonElement>('[aria-selected=true]:enabled') ??
            menu.querySelector<HTMLButtonElement>("button:enabled");
        selected?.focus({ preventScroll: true });
        if (selected) menu.scrollTop = selected.offsetTop - (menu.clientHeight - selected.offsetHeight) / 2;
    }
    trigger.onclick = () => menu.matches(":popover-open") ? close() : open();
    root.addEventListener("focusout", event => {
        if (!root.contains(event.relatedTarget as Node | null)) close();
    });
    root.onkeydown = event => {
        if (event.key === "Escape" && menu.matches(":popover-open")) {
            event.preventDefault();
            event.stopPropagation();
            close();
            trigger.focus();
        } else if (["ArrowDown", "ArrowUp", "Home", "End"].includes(event.key)) {
            event.preventDefault();
            if (!menu.matches(":popover-open")) return open();
            const items = [...menu.querySelectorAll<HTMLButtonElement>("button:enabled")];
            const index = items.indexOf(document.activeElement as HTMLButtonElement);
            const offset = event.key === "ArrowDown" ? 1 : -1;
            const target = event.key === "Home" ? 0 : event.key === "End" ? items.length - 1 :
                (index + offset + items.length) % items.length;
            items[target]?.focus();
        }
    };
    root.append(trigger, menu);
    renderOptions();
    return {
        element: root, trigger,
        value: () => value,
        setOptions(next: SettingsOption[], selected?: string) {
            // Media updates may report the same list while the user is navigating it.
            const nextValue = selected !== undefined && (placeholder || next.some(option => option.id === selected)) ? selected : value;
            if (nextValue === value && options.length === next.length && options.every((option, i) =>
                option.id === next[i].id && option.name === next[i].name && option.disabled === next[i].disabled &&
                option.previewFont === next[i].previewFont && option.tooltip === next[i].tooltip)) return;
            options = next;
            value = nextValue;
            close();
            renderOptions();
        },
    };
}

const log: string[] = [];
function record(event: string) {
    log.push(new Date().toISOString()+" "+event);
    if(log.length>240) log.shift();
}

export function mountSettings(account:ReturnType<typeof mountAccount>,error:(message:string)=>void,client:import("./driscord_web.js").Client) {
    const {dialog,profile,logout}=account;
    let spacesAvailable = false;
    let currentPage: Page | undefined = "account";
    dialog.id="preferences";
    const header=dialog.querySelector("header")!;
    header.tabIndex=-1;
    header.autofocus=true;
    const title=header.querySelector("h2")!;
    title.textContent="Настройки";
    const close=dialog.querySelector<HTMLButtonElement>(".account-close")!;
    close.title=close.ariaLabel="Закрыть";
    close.textContent="×";
    const {panel:searchPanel,field:search,back}=settingsSearch();
    const nav=element("nav");
    nav.ariaLabel="Разделы настроек";
    nav.append(element("strong","Мой профиль"));
    const main=element("div");
    main.className="preferences-content";
    const footer=element("div");
    footer.className="preferences-footer";
    const done=element("button","Закрыть");
    done.onclick=()=>dialog.close();
    done.className="primary";
    logout.textContent="Выйти";
    footer.append(logout,done);
    const panels=new Map<Page,HTMLElement>();
    const buttons=new Map<Page,HTMLButtonElement>();
    for(const [id,label] of pages){
        const button=element("button",label);
        button.type="button";
        button.dataset.page=id;
        button.onclick=()=>void show(id);
        nav.append(button);
        buttons.set(id,button);
        const panel=element("section");
        panel.hidden=true;
        panel.dataset.page=id;
        if(id!=="account" && id!=="profile")panel.append(element("h2",id==="audio"?"Настройки голоса":id==="camera"?"Настройки видео":label));
        main.append(panel);
        panels.set(id,panel);
        if(id==="spaces"){
            button.hidden=true;
            const makeCard=(caption:string,title:string,hintText:string,control:HTMLElement,key:string,aliases:string)=>{
                const card=element("div");card.className="settings-block space-settings-card";
                const heading=element("strong",caption);
                const row=element("div");row.className="preference-row space-setting-row";
                row.dataset.setting=key;
                row.dataset.aliases=aliases;
                const copy=element("span");copy.className="space-setting-copy";
                copy.append(element("span",title),element("small",hintText));
                row.append(copy,control);card.append(heading,row);panel.append(card);
            };
            const monitor=element("input");monitor.type="checkbox";monitor.setAttribute("role","switch");
            monitor.setAttribute("aria-label","Воспроизводить видео на мониторах");
            monitor.checked=preference("space-monitor")!=="false";
            monitor.onchange=()=>{set("space-monitor",String(monitor.checked));window.dispatchEvent(new Event("driscord-space-settings"));};
            makeCard("Мониторы","Воспроизводить видео на мониторах","Показывать анимированные превью и видео на мониторах Пространства. Если отключить, экраны останутся белыми, но по-прежнему будут открывать просмотр при нажатии.",monitor,"user.spaces.monitor-playback","space monitor video playback preview");

            const movement = comboBox("Перемещение аватара", preference("space-movement") ?? "1", [
                {id:"0",name:"Телепорт"}, {id:"1",name:"Прыжок"}, {id:"2",name:"Поиск пути"}
            ], value => {
                set("space-movement", value);
                window.dispatchEvent(new Event("driscord-space-settings"));
            });
            makeCard("Перемещение","Перемещение аватара","Выберите, как перемещаться между ячейками Пространства.",movement.element,"user.spaces.movement","space avatar movement cells");

            const indicator=element("label");indicator.className="space-voice-control";
            const voice=element("input");voice.type="checkbox";
            const check=document.createElementNS("http://www.w3.org/2000/svg","svg");
            const use=document.createElementNS(check.namespaceURI!,"use");
            use.setAttribute("href","#i-check");
            check.setAttribute("aria-hidden","true");check.append(use);
            indicator.append(voice,check);
            voice.setAttribute("aria-label","Автоматически входить в голосовые чаты комнат");
            voice.checked=preference("space-voice")!=="false";
            voice.onchange=()=>{set("space-voice",String(voice.checked));window.dispatchEvent(new Event("driscord-space-settings"));};
            makeCard("Голосовой","Автоматически входить в голосовые чаты комнат","Входить в голосовой чат при входе в комнату. Вы всегда можете войти или выйти вручную.",indicator,"user.spaces.auto-join-voice","space room voice auto join");
        }
    }
    const profileView=element("div");
    profileView.className="profile-layout";
    const card=element("div");card.className="profile-card";
    const artwork=element("div");artwork.className="settings-block";
    profileView.append(card,artwork);
    panels.get("profile")!.append(profileView);
    const heading=element("div");heading.className="identity-heading";
    const avatarButton=element("button");avatarButton.type="button";avatarButton.title="Изменить аватар";
    const fallback=element("span");avatarButton.append(account.avatar,fallback);
    const userName=element("strong");
    const handle=element("small");
    const names=element("div");names.append(userName,handle);
    heading.append(avatarButton,names);
    avatarButton.onclick=account.openAvatar;
    avatarButton.dataset.setting="user.account.avatar";
    avatarButton.dataset.searchTitle="Аватар";
    avatarButton.dataset.aliases="profile avatar image photo crop профиль аватар фотография картинка изображение кадрирование";
    const bannerText=element("p","Баннер кадрируется по центру. Поддерживаются PNG, JPEG, WebP и GIF с одним кадром размером до 5 МБ.");
    account.bannerControl.dataset.setting="user.account.profile-banner";
    account.bannerControl.dataset.searchTitle="Баннер профиля";
    account.bannerControl.dataset.aliases="profile banner cover image обложка фото фон";
    artwork.classList.add("profile-artwork");
    artwork.append(element("strong","Баннер профиля"),bannerText,account.bannerControl,
        element("strong","Акцент оформления"),account.appearance);
    const sample=element("div");sample.className="profile-sample";
    const cover=element("div");cover.className="profile-cover";cover.append(account.banner);
    card.append(cover,sample);
    const accountPage=panels.get("account")!;
    const summary=element("div");summary.className="account-summary";
    summary.append(heading,profile);
    accountPage.append(account.switcher.row,summary,account.security.card,account.details,...account.connections.cards);
    function syncIdentity(){
        home.update(account.state());
        syncStatus();
        const user=account.state();
        const label=user?.displayName||user?.name||"";
        fallback.textContent=[...label][0]?.toUpperCase()??"";
        userName.textContent=label;
        handle.textContent="@"+(user?.name||"");
        handle.hidden=!user?.displayName || user.displayName===user.name;
        const preview=avatarButton.cloneNode(true) as HTMLButtonElement;
        delete preview.dataset.searchTitle;
        delete preview.dataset.setting;
        paintProfile(avatarButton,userName,user??{},{surface:"bgTertiary"});
        preview.onclick=account.openAvatar;
        preview.style.backgroundColor = avatarButton.style.backgroundColor = avatarTint(label);
        const shownName=userName.cloneNode(true) as HTMLElement;
        paintProfile(preview,shownName,user??{},{surface:"bgCard"});
        paintOrnament(card,cover,user??{});
        sample.replaceChildren(preview,shownName);
        updateAccentPreview();
    }
    function updateAccentPreview(color = account.accent.value) {
        const custom = !document.body.classList.contains("simple-appearance") && /^#[0-9a-f]{6}$/i.test(color);
        cover.style.setProperty("--cover-tint", custom ? color : "var(--brand)");
    }
    account.accent.preview = updateAccentPreview;
    account.accent.addEventListener("input", () => updateAccentPreview());
    window.addEventListener("driscord-account",()=>queueMicrotask(syncIdentity));
    window.addEventListener("driscord-decorations",()=>queueMicrotask(syncIdentity));
    // SettingsDialog.qml keeps keyboard shortcuts on a compact desktop window.
    const touchOnly = matchMedia("(pointer: coarse) and (hover: none)");
    const mobileBack = element("button");
    mobileBack.className = "mobile-settings-back";
    mobileBack.type = "button";
    mobileBack.hidden = true;
    mobileBack.append(svg("arrow-left"));
    header.prepend(mobileBack);

    const mobileViewport = matchMedia("(max-width: 820px)");
    let mobile = false;
    const visibility = [
        {id:"online",name:"В сети"},
        {id:"invisible",name:"Невидимка"},
        {id:"do_not_disturb",name:"Не беспокоить"},
    ] as const;
    const presence = comboBox("Статус", "online", [...visibility], id => {
        const user = account.state();
        const option = visibility.find(item => item.id === id);
        if (!user || !option || id === user.visibility || presence.trigger.disabled) return;
        client.updateProfile(user.displayName || "", option.id);
    });
    let savingStatus = false;
    function syncStatus() {
        const user = account.state();
        presence.trigger.disabled = savingStatus || !user?.visibility;
        if (!savingStatus && user?.visibility !== presence.value())
            presence.setOptions([...visibility], user?.visibility ?? "online");
    }
    window.addEventListener("driscord-account-action", event => {
        const {action, state} = (event as CustomEvent<import("./driscord_web.js").AccountAction>).detail;
        if (action !== "updateProfile") return;
        savingStatus = state === "pending";
        syncStatus();
    });
    const pageTitle = (id: Page) => pages.find(([page]) => page === id)![1];
    const home = mobileSettingsHome({
        icon: svg, avatarTint, setAvatar, status: presence.element, label: pageTitle, open: id => void show(id),
    }, client);
    main.prepend(home.root);
    main.addEventListener("animationend", event => {
        if (event.target === main) delete main.dataset.direction;
    });
    const availablePage = (page:Page) => (page !== "spaces" || spacesAvailable) && (page !== "keys" || (!touchOnly.matches && !(dialog.open && mobile)));
    const sections = () => pages.filter(([id]) => availablePage(id))
        .map(([id, name]) => ({id, name}));
    const navigation = comboBox("Разделы настроек", currentPage, sections(), id => void show(id as Page));
    navigation.element.classList.add("settings-navigation");
    const results = element("div");
    results.className = "settings-results";
    results.hidden = true;
    let selectedSearchKey = "";
    function syncSearchSelection(scroll = false) {
        const items = [...results.querySelectorAll<HTMLButtonElement>(":scope > button[data-search-key]")];
        if (!items.some(item => item.dataset.searchKey === selectedSearchKey))
            selectedSearchKey = items[0]?.dataset.searchKey ?? "";
        let selected: HTMLButtonElement | undefined;
        for (const item of items) {
            const active = item.dataset.searchKey === selectedSearchKey;
            item.dataset.selected = String(active);
            if (active) selected = item;
        }
        if (scroll && !results.hidden) selected?.scrollIntoView({block:"nearest"});
    }
    function moveSearchSelection(delta: number) {
        const items = [...results.querySelectorAll<HTMLButtonElement>(":scope > button[data-search-key]")];
        if (!items.length) return;
        const current = items.findIndex(item => item.dataset.searchKey === selectedSearchKey);
        const index = Math.max(0, Math.min(items.length - 1, (current < 0 ? 0 : current) + delta));
        selectedSearchKey = items[index].dataset.searchKey ?? "";
        syncSearchSelection(true);
    }
    back.onclick = searchResults;
    dialog.replaceChildren(header, searchPanel, navigation.element, nav, main, results, footer);
    // SettingsPage.qml reserves a 14px DiscordScrollBar and an 8px gap only on overflow.
    // Native scrollbar widths vary by browser, UI scale and OS settings.
    const pageSize = new ResizeObserver(() => {
        if (!main.clientHeight) return;
        const gutter = !mobile && main.scrollHeight > main.clientHeight ? Math.max(0,22 - (main.offsetWidth-main.clientWidth)) : 0;
        main.style.paddingRight = (16 + gutter) + "px";
    });
    pageSize.observe(main);
    for (const panel of panels.values()) pageSize.observe(panel);
    // clientWidth is in CSS pixels, so root zoom already accounts for Theme.dp().
    function revealTab(button: HTMLElement) {
        if (!nav.clientHeight || nav.scrollHeight <= nav.clientHeight) return;
        const {top, bottom} = button.getBoundingClientRect();
        const bounds = nav.getBoundingClientRect();
        const scale = nav.clientHeight / bounds.height;
        if (top < bounds.top) nav.scrollTop += (top - bounds.top) * scale - 4;
        else if (bottom > bounds.bottom) nav.scrollTop += (bottom - bounds.bottom) * scale + 4;
    }
    nav.addEventListener("focusin", event => {
        if (event.target instanceof HTMLButtonElement) revealTab(event.target);
    });
    function syncCompactLayout() {
        const compact = dialog.clientWidth < 700;
        dialog.classList.toggle("compact", compact);
        logout.style.width = compact && !mobile ? "max-content" : "";
        if (!mobile && !compact && currentPage) revealTab(buttons.get(currentPage)!);
    }
    const compactLayout = new ResizeObserver(syncCompactLayout);
    compactLayout.observe(dialog);
    const searchCaption = searchPanel.querySelector("span")!;
    const captionWidth = element("span", searchCaption.textContent!);
    searchCaption.replaceChildren(captionWidth);
    // SettingsSearchField.qml reserves 240dp for the input beside its caption.
    function fitSearchField() {
        const required = captionWidth.offsetWidth + 8 + 240 + (back.hidden ? 0 : back.offsetWidth + 8);
        searchPanel.classList.toggle("stacked", mobile && searchPanel.clientWidth - 24 < required);
    }
    const searchLayout = new ResizeObserver(fitSearchField);
    searchLayout.observe(searchPanel);
    searchLayout.observe(captionWidth);
    searchLayout.observe(back);
    syncCompactLayout();
    type SearchTarget = {
        key:string; title:string; hint:string; aliases:string[]; path:string; page:Page;
        locate:()=>HTMLElement | undefined;
    };
    function settingsIndex() {
        const entries: SearchTarget[] = [];
        const media = mediaSearchPreferences();
        for (const [page,path] of pages) {
            if (!availablePage(page)) continue;
            const panel = panels.get(page)!;
            if (page==="audio" || page==="camera") {
                // Voice controls are created only after navigation, then recreated on every visit.
                const section = page==="audio" ? "Настройки голоса" : "Настройки видео";
                for (const field of Object.keys(mediaFields) as (keyof typeof mediaFields)[]) {
                    const {key,title,aliases} = mediaFields[field];
                    if (key.startsWith("user.audio.") !== (page==="audio")) continue;
                    const locate = () => panel.querySelector<HTMLElement>(`[data-setting="${key}"]`) ?? undefined;
                    const row = locate();
                    if (row ? row.hidden : !media.included(field)) continue;
                    const path = field==="background" || field==="backgroundImage" ? mediaFields.background.title : section;
                    entries.push({key,title,hint:media.hint(field),path,aliases:[aliases],page,locate});
                }
                continue;
            }
            for (const row of panel.querySelectorAll<HTMLElement>("[data-setting]")) {
                // SettingsDialog.qml exposes the theme editor as one search destination.
                if (page==="appearance" && row.dataset.setting!=="user.appearance.theme") continue;
                const hidden = row.closest("[hidden]");
                if (hidden && hidden !== panel && panel.contains(hidden)) continue;
                const title = (row.dataset.searchTitle || row.querySelector(
                    ".keybind-name, .setting-title, .space-setting-copy > span, .appearance-setting-copy > span, .account-field > span"
                )?.textContent || row.querySelector(":scope > span:first-child")?.textContent || "").trim();
                if (!title) continue;
                const hint = row.dataset.searchHint ?? row.querySelector("small")?.textContent ?? "";
                const key = row.dataset.setting!;
                entries.push({key,title,hint,path,page,aliases:[row.dataset.aliases || ""],locate:()=>row});
            }
        }
        return entries;
    }
    function searchResults() {
        const query = search.value.trim();
        back.hidden = true;
        results.hidden = !query;
        results.replaceChildren();
        dialog.classList.toggle("searching", !!query);
        if (!query) {
            selectedSearchKey = "";
            return;
        }
        const matches = rankSettings(settingsIndex(),query);
        const found = new Set(matches.map(item=>item.page));
        const sections: SearchTarget[] = [];
        for (const [page,title,aliases] of pages) {
            if (found.has(page) || !availablePage(page)) continue;
            sections.push({key:page,title,hint:"",aliases:[aliases,page],path:title,page,locate:()=>undefined});
        }
        matches.push(...rankSettings(sections,query));
        results.append(element("strong","Результатов: %1".replace("%1",String(matches.length))));
        if (!matches.length) results.append(element("p","Настройки не найдены. Попробуйте другое название или описание."));
        for (const {key,title,hint,path,page,locate} of matches) {
            const result = element("button");
            result.type = "button";
            result.dataset.searchKey = key;
            result.append(element("strong", title));
            if (key !== page) result.append(element("span", path));
            if (hint) result.append(element("small", hint));
            result.onclick = async () => {
                selectedSearchKey = key;
                syncSearchSelection();
                // Hiding the focused result would send Ctrl+F to the browser on highlight-only targets.
                if (results.contains(document.activeElement)) header.focus({preventScroll:true});
                dialog.classList.remove("searching");
                results.hidden = true;
                back.hidden = false;
                await show(page);
                if (currentPage !== page || !dialog.open || !results.hidden || key!==selectedSearchKey) return;
                const target = locate();
                if (target && !target.hidden) revealSetting(target);
            };
            results.append(result);
        }
        results.scrollTop = 0;
        syncSearchSelection();
    }
    search.oninput = searchResults;
    search.onkeydown = event => {
        if (event.key === "Enter") {
            event.preventDefault();
            [...results.querySelectorAll<HTMLButtonElement>(":scope > button[data-search-key]")]
                .find(item => item.dataset.searchKey === selectedSearchKey)?.click();
        } else if (event.key === "ArrowDown" || event.key === "ArrowUp") {
            event.preventDefault();
            moveSearchSelection(event.key === "ArrowDown" ? 1 : -1);
        }
    };
    results.onkeydown = event => {
        if (!(event.target instanceof HTMLButtonElement)) return;
        if (event.key === "ArrowDown" || event.key === "ArrowUp") {
            event.preventDefault();
            moveSearchSelection(event.key === "ArrowDown" ? 1 : -1);
        }
    };
    dialog.addEventListener("keydown", event => {
        if (!dialog.open || event.defaultPrevented || event.isComposing || event.repeat || event.altKey
            || !(event.ctrlKey || event.metaKey) || event.code !== "KeyF"
            || !(event.target instanceof Element) || event.target.closest("dialog") !== dialog)
            return;
        event.preventDefault();
        search.focus();
    });
    dialog.addEventListener("pointerdown", event => {
        if (!dialog.open || event.target !== dialog) return;
        const bounds = dialog.getBoundingClientRect();
        if (event.clientX >= bounds.left && event.clientX <= bounds.right
            && event.clientY >= bounds.top && event.clientY <= bounds.bottom)
            return;
        dialog.close();
    });
    function handleBack() {
        switch (settingsBackTarget(search.value, !results.hidden, mobile && !!currentPage)) {
            case "results":
                back.click();
                break;
            case "clear":
                search.value = "";
                searchResults();
                break;
            case "home":
                header.focus({preventScroll:true});
                void show();
                break;
            case "close":
                return false;
        }
        return true;
    }
    mobileBack.onclick = () => { if (!handleBack()) dialog.close(); };
    dialog.addEventListener("cancel", event => {
        if (handleBack()) event.preventDefault();
    });
    function preferenceLine(label:string,hint:string | undefined,control:HTMLElement,tag:"label" | "div") {
        const line=element(tag);
        const title = element("span",label);
        title.className = "setting-title";
        const copy = element("span");
        copy.className = "setting-copy";
        copy.append(title);
        if (hint) copy.append(element("small",hint));
        line.append(copy,control);
        line.className="preference-row";
        return line;
    }
    function row(page: Page,key:string,label:string,control:HTMLElement){
        const hints: Record<string,string> = {
            "Масштаб интерфейса": "Меняет размер текста и элементов на этом устройстве. Применяется сразу.",
            "Язык интерфейса": "Изменения применяются сразу.",
            "Автоматически воспроизводить GIF и видео": "Загружать GIF размером до 8 МБ и воспроизводить одно видео за раз без звука, пока они видны в активном окне.",
            "Уведомления о сообщениях": "Выберите, для каких сообщений показывать всплывающее уведомление и воспроизводить звук.",
            "Положение уведомлений": "Угол экрана, в котором появляются уведомления.",
            "Не выключать экран во время звонка": "Экран остается включенным во время звонка, пока эта вкладка видна.",
        };
        const aliases:Record<string,string>={
            "Масштаб интерфейса":"interface scale zoom appearance size размер",
            "Язык интерфейса":"interface language translation English Russian locale язык",
            "Уведомления о сообщениях":"message notifications alerts sound",
            "Положение уведомлений":"notification position corner",
            "Системные уведомления":"system desktop notifications",
            "Автоматически воспроизводить GIF и видео":"video gif autoplay animation chat media",
            "Не выключать экран во время звонка":"keep device awake screen wake lock display sleep power"
        };
        const title=key==="notification-corner" ? "Положение" : label;
        const line=preferenceLine(title,hints[label],control,control instanceof HTMLInputElement ? "label" : "div");
        line.dataset.setting="user."+page+"."+(key==="awake" ? "keep-displays-on" : key);
        line.dataset.aliases=aliases[label] || "";
        const container=panels.get(page)!;
        if(page==="general"){
            const block=element("div");block.className="settings-block";
            const titles:Record<string,string>={"Масштаб интерфейса":"Внешний вид","Язык интерфейса":"Язык","Автоматически воспроизводить GIF и видео":"Медиа в чате","Не выключать экран во время звонка":"Во время звонка"};
            const title=titles[label];
            if(title){
                block.append(element("strong",title),line);
                container.insertBefore(block,container.querySelector(".alert-options"));
            }
            else {
                let alerts=container.querySelector(".alert-options");
                if(!alerts){block.classList.add("alert-options");block.append(element("strong","Уведомления"));container.append(block);alerts=block;}
                alerts.append(line);
            }
        }else container.append(line);
        return line;
    }
    function selector(page:Page,key:string,label:string,options:string[][],change:()=>void){
        const picker = comboBox(label, preference(key) ?? (key === "scale" ? "1" : options[0][0]),
            options.map(([id, name]) => ({id, name})), value => {
                set(key, value);
                change();
                if (page === "general" && key === "scale") syncCompactLayout();
            });
        row(page, key, label, picker.element);
    }
    function toggle(page:Page,key:string,title:string,change?:()=>void){
        const input=element("input");
        input.type="checkbox";
        if (key !== "awake") input.setAttribute("role","switch");
        input.checked=key==="message"||key==="ring" ? preference(key)!=="false" : preference(key)==="true";
        input.onchange=()=>{set(key,String(input.checked));change?.();};
        const line = row(page,key,title,input);
        if (key === "awake") {
            const checkbox = element("span");
            checkbox.className = "keep-displays-on";
            checkbox.append(input, svg("check"));
            line.append(checkbox);
        }
    }
    selector("general","scale","Масштаб интерфейса",[80,90,100,110,125,150].map(n=>[String(n/100),n+"%"]),applyAppearance);
    selector("general","language","Язык интерфейса",[["ru","Русский"],["en","English"]],()=>{
        if(!get("call").hidden)error("Язык изменится при следующем открытии страницы.");
        else location.reload();
    });
    const appearancePage=panels.get("appearance")!;
    const appearanceSettings=element("div");
    appearanceSettings.className="settings-block appearance-settings";
    appearancePage.append(appearanceSettings);
    // AppearanceControls.qml keeps edits in the preview until Apply.
    const edits = new Map<string,string>();
    const draft = (key:string) => edits.get(key) ?? preference(key);
    function change(key:string, value:string) {
        edits.set(key,value);
        validateDraft();
    }
    const browse = element("button","Выбрать тему");
    const currentTheme = element("span");
    const themePanel = element("div");
    themePanel.className = "appearance-theme-editor";
    themePanel.dataset.setting="user.appearance.theme";
    themePanel.dataset.searchTitle="Редактор тем";
    themePanel.dataset.aliases="theme editor appearance wallpaper palette accent high contrast compact layout reduce motion оформление тема обои палитра акцент контрастность анимации";
    const currentRow = element("div");
    currentRow.className = "appearance-theme-row";
    currentRow.append(currentTheme, browse);
    const status=element("p");status.className="appearance-catalog-status";status.hidden=true;
    const retry=element("button","Повторить");retry.type="button";retry.hidden=true;
    themePanel.append(element("strong","Редактор тем"),status,retry,currentRow);
    appearanceSettings.append(themePanel);
    let themeCatalogLoading=false;
    let repaintPreview=()=>{};
    let refreshAccent=()=>{};
    let refreshSchedule=()=>{};
    const syncTheme = () => {
        const saved = draft("theme") || defaultTheme;
        const selected = catalog?.themes.find(theme=>theme.id===saved);
        const catalogAvailable = Boolean(catalog?.themes.length);
        currentTheme.textContent = selected ? themeName(selected) : saved;
        browse.disabled = !catalogAvailable;
        status.hidden=!!selected;
        status.textContent=catalogAvailable?"Сохранённая тема недоступна":themeCatalogLoading
            ? "Загрузка вариантов оформления…":"Варианты оформления недоступны";
        retry.hidden=catalogAvailable||themeCatalogLoading;
        currentRow.hidden=!catalogAvailable;
        refreshAccent();
        refreshSchedule();
        repaintPreview();
        browse.textContent = catalog ? "Выбрать тему" : "Повторить";
    };
    window.addEventListener("driscord-catalog-loading",()=>{themeCatalogLoading=true;syncTheme();});
    window.addEventListener("driscord-decorations",()=>{themeCatalogLoading=false;syncTheme();});
    window.addEventListener("driscord-catalog-error",()=>{themeCatalogLoading=false;syncTheme();});
    syncTheme();
    retry.onclick=()=>{retry.disabled=true;void loadCatalog().finally(()=>{retry.disabled=false;syncTheme();});};
    browse.onclick=()=>{
        if(!catalog?.themes.length) { browse.disabled=true;void loadCatalog();return; }
        const picker = element("dialog");
        picker.className = "web-panel theme-catalog";
        picker.ariaLabel = "Каталог тем";
        const header = element("header");
        header.append(element("h2",picker.ariaLabel));
        const query = element("input");
        query.type = "search";
        query.placeholder = query.ariaLabel = "Поиск тем";
        const grid = element("div");
        grid.className = "theme-catalog-grid";
        grid.setAttribute("role","listbox");
        grid.ariaLabel = picker.ariaLabel;
        const close = element("button","Закрыть");
        const footer = element("footer");
        footer.append(close);
        picker.append(header,query,grid,footer);

        let columns = 1;
        function layout() {
            const cells = appearanceCells(grid.offsetWidth,92);
            columns = cells.columns;
            grid.style.gridTemplateColumns = `repeat(${columns}, ${cells.tileWidth}px)`;
            grid.style.columnGap = cells.gap + "px";
        }
        const observer = new ResizeObserver(layout);
        const selected = draft("theme") || defaultTheme;
        let current:HTMLButtonElement | undefined;
        function highlight(card?:HTMLButtonElement) {
            if (current) current.tabIndex = -1;
            current = card;
            if (card) card.tabIndex = 0;
        }
        function filter(opening = false) {
            const keyword = query.value.trim().toLowerCase();
            const rows = document.createDocumentFragment();
            for (const theme of catalog!.themes) {
                if (keyword && ![theme.id,theme.name,theme.nameRu].some(s=>s?.toLowerCase().includes(keyword))) continue;
                const card = element("button");
                card.type = "button";
                card.className = "theme-catalog-card";
                card.setAttribute("role","option");
                card.ariaSelected = String(selected === theme.id);
                card.tabIndex = -1;
                // Only the thumbnail uses the candidate palette. ThemeCard
                // itself is a neutral or primary button in the current theme.
                const colors = paletteColors(theme,palette(theme.base || theme.id));
                const thumbnail = element("span");
                thumbnail.className = "theme-catalog-thumbnail";
                thumbnail.ariaHidden = "true";
                for (const token of ["bgPrimary","bgSecondary","bgSelected","bgTertiary","brand","textStrong","textMuted"])
                    thumbnail.style.setProperty("--"+token,colors[token]);
                const rail = element("span");
                rail.className = "theme-catalog-thumbnail-rail";
                const lines = element("span");
                lines.className = "theme-catalog-thumbnail-lines";
                const composer = element("span");
                composer.className = "theme-catalog-thumbnail-composer";
                lines.append(element("i"),element("i"),composer);
                thumbnail.append(rail,lines);
                const label = element("span");
                label.className = "theme-catalog-label";
                label.append(element("span",themeName(theme)));
                if (selected === theme.id) {
                    const check = svg("check");
                    check.classList.add("theme-catalog-check");
                    check.setAttribute("aria-hidden","true");
                    label.append(check);
                }
                card.append(thumbnail,label);
                card.onfocus = () => highlight(card);
                card.onclick = () => {
                    if (selected !== theme.id) {
                        change("theme",theme.id);
                        syncTheme();
                    }
                    picker.close();
                };
                rows.append(card);
            }
            if (!rows.childElementCount) rows.append(element("p","Подходящих тем нет"));
            grid.replaceChildren(rows);
            grid.scrollTop = 0;
            const checked = opening ? grid.querySelector<HTMLButtonElement>('[aria-selected="true"]') : null;
            highlight(checked ?? grid.querySelector("button") ?? undefined);
        }
        query.oninput = () => filter();
        query.onkeydown = event => {
            if (event.isComposing || !current) return;
            if (event.key === "Enter") current.click();
            else if (event.key === "ArrowDown") current.focus();
            else return;
            event.preventDefault();
        };
        grid.onkeydown = event => {
            if (!current || !event.key.startsWith("Arrow")) return;
            const cards = [...grid.querySelectorAll("button")];
            const index = cards.indexOf(current);
            const offset = event.key === "ArrowRight" ? 1 : event.key === "ArrowLeft" ? -1 :
                event.key === "ArrowDown" ? columns : -columns;
            event.preventDefault();
            cards[index + offset]?.focus();
        };
        close.onclick = () => picker.close();
        picker.onclose = () => {
            observer.disconnect();
            removeAfterExit(picker);
            if (browse.offsetWidth) browse.focus({preventScroll:true});
        };
        filter(true);
        document.body.append(picker);
        picker.showModal();
        layout();
        observer.observe(grid);
        current?.scrollIntoView({block:"nearest"});
        query.focus({preventScroll:true});
    };
    status.textContent="Загрузка вариантов оформления…";retry.disabled=true;
    void loadCatalog().finally(()=>{retry.disabled=false;syncTheme();});
    const preview=element("div");preview.className="appearance-preview";
    appearanceSettings.append(preview);
    preview.append(element("strong","Предпросмотр темы"));
    const previewTabs=element("div");previewTabs.className="appearance-preview-tabs";
    const chatTab=element("button","Чат");
    const dialogTab=element("button","Диалог");
    chatTab.type=dialogTab.type="button";chatTab.setAttribute("aria-pressed","true");dialogTab.setAttribute("aria-pressed","false");previewTabs.append(chatTab,dialogTab);
    const previewSample=element("div");previewSample.className="appearance-preview-sample";
    previewSample.setAttribute("aria-hidden","true");
    const channels=element("aside");channels.className="appearance-preview-channels";
    const server=element("span");server.className="appearance-preview-server";server.append(svg("hash"));
    const activeChannel=element("span","#");activeChannel.className="appearance-preview-channel";
    activeChannel.append(element("span"," general"));
    const voice=element("span");voice.className="appearance-preview-voice";voice.append(svg("voice"));
    channels.append(server,activeChannel,voice);
    const chat=element("div");chat.className="appearance-preview-chat";
    const previewHeading=element("strong","# general");previewHeading.className="appearance-preview-heading";
    const divider=element("i");divider.className="appearance-preview-divider";
    const message=element("div");message.className="appearance-preview-message";
    const avatar=element("span","A");avatar.className="appearance-preview-avatar";
    const copy=element("div");copy.className="appearance-preview-copy";
    copy.append(element("b","Alex"),element("span","Увидимся в голосовом канале!"));
    message.append(avatar,copy);
    const composer=element("span");composer.className="appearance-preview-composer";
    composer.append(element("span","Написать сообщение…"),svg("send"));
    chat.append(previewHeading,divider,message,composer);previewSample.append(channels,chat);
    const dialogExample=element("div");dialogExample.className="appearance-preview-dialog-example";
    const dialogCard=element("div");dialogCard.className="appearance-preview-dialog-card";
    dialogCard.append(element("b","Создать канал"),element("span","Название канала"),
        element("i","Создать"));
    dialogExample.append(dialogCard);previewSample.append(dialogExample);preview.append(previewTabs,previewSample);
    const paintPreview=()=>{
        const theme=catalog?.themes.find(item=>item.id===(draft("theme")||defaultTheme));
        const base=palette(theme?.base||draft("theme")||defaultTheme),activeBase=activePalette(theme,draft);
        const colors=paletteColors(activeBase===base?theme:catalog?.themes.find(item=>item.id===activeBase),activeBase);
        const variables:Record<string,string>={bgPrimary:"--preview-base",bgSecondary:"--preview-rail",bgTertiary:"--preview-panel",bgCard:"--preview-card",
            bgSelected:"--preview-selected",divider:"--preview-line",textStrong:"--preview-strong",textNormal:"--preview-normal",textMuted:"--preview-muted",brand:"--preview-brand",
            green:"--preview-green",popupBorder:"--preview-border",popup:"--preview-popup",focusRing:"--preview-focus"};
        for(const [token,name] of Object.entries(variables))preview.style.setProperty(name,colors[token]);
        preview.style.setProperty("--preview-brand",activeBase!=="contrast" && draft("simple")!=="true" && /^#[\da-f]{6}$/i.test(draft("accent")??"")?draft("accent")!:colors.brand);
        preview.style.setProperty("--preview-chat-scale",String(Number(draft("chat-scale"))||1));
        preview.style.setProperty("--preview-spacing", draft("dense")==="true" ? "4px" : "8px");
        preview.classList.toggle("flat-popup", activeBase==="amoled" || activeBase==="contrast");
        const wallpaperScope=draft("appearance-wallpaper-scope")==="client"?"client":"chat";
        const opacity=wallpaperScope==="chat" ? .86 : Number(draft("appearance-wallpaper-tint")??.88);
        const brightness=draft("appearance-brightness")??"1";
        const blur=Number(draft("appearance-blur")??0);
        previewSample.style.setProperty("--preview-wallpaper-tint",Math.round(opacity*100)+"%");
        previewSample.style.setProperty("--preview-wallpaper-brightness",brightness);
        previewSample.style.setProperty("--preview-wallpaper-blur",blur*8+"px");
        previewSample.dataset.wallpaperScope=wallpaperScope;
        preview.classList.toggle("dialog-example",dialogTab.getAttribute("aria-pressed")==="true");
    };
    repaintPreview=paintPreview;
    chatTab.onclick=()=>{chatTab.setAttribute("aria-pressed","true");dialogTab.setAttribute("aria-pressed","false");paintPreview();};
    dialogTab.onclick=()=>{chatTab.setAttribute("aria-pressed","false");dialogTab.setAttribute("aria-pressed","true");paintPreview();};
    paintPreview();
    systemLight.addEventListener("change",paintPreview);
    window.setInterval(()=>{
        if (preference("appearance-scheduled")==="true") applyAppearance();
        if (draft("appearance-scheduled")==="true") paintPreview();
    },60_000);
    const accentPicker=colorControl(draft("accent")||"","Цвет акцента","");
    const accent=accentPicker.input;
    refreshAccent=()=>{
        const theme=catalog?.themes.find(item=>item.id===(draft("theme")||defaultTheme));
        const base=palette(theme?.base||draft("theme")||defaultTheme);
        const accentEditable=base!=="contrast"&&draft("simple")!=="true";
        accentPicker.disabled=!accentEditable;
    };
    refreshAccent();
    accent.oninput=()=>{change("accent",accent.value);paintPreview();};
    const colors=element("div");colors.className="item-actions appearance-accent-control";colors.append(accentPicker);
    const appearanceRow=(title:string,control:HTMLElement,hint="")=>{
        const line=element("div");line.className="preference-row appearance-setting-row";
        const copy=element("span");copy.className="appearance-setting-copy";copy.append(element("span",title));
        if(hint)copy.append(element("small",hint));line.append(copy,control);appearanceSettings.append(line);return line;
    };
    appearanceRow("Цвет акцента",colors,"Укажите HEX-цвет или оставьте поле пустым, чтобы использовать акцент темы.");
    const appearanceSwitch=(title:string,key:string,changed:()=>void,disabled=false)=>{
        const input=element("input");input.type="checkbox";input.setAttribute("role","switch");input.setAttribute("aria-label",title);
        input.checked=draft("appearance-"+key)==="true";input.disabled=disabled;
        input.onchange=()=>{change("appearance-"+key,String(input.checked));changed();};
        return input;
    };
    const appearanceSlider=(title:string,key:string,min:number,max:number,step:number,fallback:number,changed:()=>void)=>{
        const input=element("input");input.type="range";input.min=String(min);input.max=String(max);input.step=String(step);
        input.value=draft("appearance-"+key)??String(fallback);input.setAttribute("aria-label",title);
        styleSlider(input);
        input.oninput=()=>{change("appearance-"+key,input.value);changed();};return input;
    };
    const schedule=appearanceSwitch("Смена темы по расписанию","scheduled",()=>{refreshSchedule();paintPreview();});
    refreshSchedule=()=>{
        const theme=catalog?.themes.find(item=>item.id===(draft("theme")||defaultTheme));
        scheduleRow.hidden=schedule.disabled=palette(theme?.base||draft("theme")||defaultTheme)==="contrast";
        lightRow.hidden=darkRow.hidden=!schedule.checked || schedule.disabled;
        validateDraft();
    };
    const scheduleRow=appearanceRow("Смена темы по расписанию",schedule);
    const timeValue=(key:string,fallback:string)=>{
        const value=Number(draft("appearance-"+key)??fallback);
        return `${String(Math.floor(value/60)).padStart(2,"0")}:${String(value%60).padStart(2,"0")}`;
    };
    const timeControl=(title:string,key:string,fallback:string)=>{
        const input=element("input");input.type="text";input.value=timeValue(key,fallback);input.placeholder=fallback==="420"?"07:00":"19:00";
        input.pattern="(?:[01][0-9]|2[0-3]):[0-5][0-9]";input.maxLength=5;input.setAttribute("aria-label",title);
        input.oninput=()=>{
            if(!input.value || !input.validity.valid) { validateDraft(); return; }
            const [hour,minute]=input.value.split(":").map(Number);change("appearance-"+key,String(hour*60+minute));
            paintPreview();
        };return input;
    };
    const lightTime=timeControl("Светлая тема с","light-at","420");
    const darkTime=timeControl("Тёмная тема с","dark-at","1140");
    const lightRow=appearanceRow("Светлая тема с",lightTime);lightRow.hidden=!schedule.checked||schedule.disabled;
    const darkRow=appearanceRow("Тёмная тема с",darkTime);darkRow.hidden=!schedule.checked||schedule.disabled;
    const wallpaperInput=element("input");wallpaperInput.type="file";wallpaperInput.accept="image/png,image/jpeg,image/webp";wallpaperInput.hidden=true;
    const wallpaperStatus=element("small");wallpaperStatus.className="appearance-wallpaper-status";
    let pendingWallpaperBlob:Blob|undefined;
    let pendingWallpaperUrl="";
    let wallpaperActionError="";
    const clearPendingWallpaper=()=>{
        if(pendingWallpaperUrl)URL.revokeObjectURL(pendingWallpaperUrl);
        pendingWallpaperUrl="";pendingWallpaperBlob=undefined;
    };
    const wallpaperDraftUrl=(value:string)=>value===wallpaperReference
        ? pendingWallpaperUrl || wallpaperObjectUrl : value;
    const wallpaperChoose=element("button","Выбрать изображение");wallpaperChoose.type="button";wallpaperChoose.onclick=()=>wallpaperInput.click();
    const wallpaperRemove=element("button","Удалить");wallpaperRemove.type="button";
    const wallpaperActions=element("div");wallpaperActions.className="appearance-wallpaper-actions";wallpaperActions.append(wallpaperChoose,wallpaperRemove,wallpaperInput,wallpaperStatus);
    const updateWallpaper=()=>{
        const data=draft("appearance-wallpaper")||"";
        const url=wallpaperUrl(wallpaperDraftUrl(data));
        wallpaperRemove.disabled=url==="none";
        previewSample.style.setProperty("--preview-wallpaper-url",draft("simple")==="true"?"none":url);
        previewSample.classList.toggle("has-wallpaper",url!=="none" && draft("simple")!=="true");
        wallpaperStatus.textContent=wallpaperActionError || (wallpaperStorageError && data===wallpaperReference && !wallpaperDraftUrl(data)
            ? "Не удалось загрузить сохранённые обои:"+" "+wallpaperStorageError
            : data?"Изображение выбрано":"");
        scopeRow.hidden=!data;brightnessRow.hidden=blurRow.hidden=!data;tintRow.hidden=!data||draft("appearance-wallpaper-scope")!=="client";
    };
    void wallpaperLoad.then(()=>{updateWallpaper();paintPreview();});
    const imageDimensions=(file:Blob)=>new Promise<{width:number;height:number}>((resolve,reject)=>{
        const image=new Image();
        const url=URL.createObjectURL(file);
        image.onload=()=>{URL.revokeObjectURL(url);resolve({width:image.naturalWidth,height:image.naturalHeight});};
        image.onerror=()=>{URL.revokeObjectURL(url);reject(new Error("Не удалось прочитать это изображение."));};
        image.src=url;
    });
    wallpaperInput.onchange=async()=>{
        const file=wallpaperInput.files?.[0];if(!file)return;
        wallpaperActionError="";
        wallpaperStatus.textContent="";wallpaperStorageError="";
        if(!["image/png","image/jpeg","image/webp"].includes(file.type)||file.size<=0||file.size>32*1024*1024){
            wallpaperStatus.textContent="Выберите PNG, JPEG или WebP размером до 32 МиБ.";wallpaperInput.value="";return;
        }
        const previewUrl=URL.createObjectURL(file);
        try{
            const {width,height}=await imageDimensions(file);
            if(!dialog.open){URL.revokeObjectURL(previewUrl);return;}
            if(width<=0||height<=0||width>8192||height>8192||width*height>32*1024*1024)
                throw new Error("Размер изображения превышает допустимый.");
            clearPendingWallpaper();
            pendingWallpaperBlob=file;
            pendingWallpaperUrl=previewUrl;
            change("appearance-wallpaper",wallpaperReference);updateWallpaper();paintPreview();
        }catch(error){
            URL.revokeObjectURL(previewUrl);
            wallpaperStatus.textContent=error instanceof Error?error.message:"Не удалось прочитать это изображение.";
        }finally{wallpaperInput.value="";}
    };
    wallpaperRemove.onclick=()=>{wallpaperActionError="";clearPendingWallpaper();change("appearance-wallpaper","");updateWallpaper();paintPreview();};
    appearanceRow("Фон",wallpaperActions,"");
    const scopePicker=comboBox("Область фона",draft("appearance-wallpaper-scope")??"chat",[
        {id:"chat",name:"Только чат"},{id:"client",name:"Всё окно"}],value=>{change("appearance-wallpaper-scope",value);updateWallpaper();paintPreview();});
    const scopeRow=appearanceRow("Область фона",scopePicker.element);scopeRow.hidden=true;
    const brightness=appearanceSlider("Яркость фона","brightness",0.3,1,0.05,1,paintPreview);
    const brightnessRow=appearanceRow("Яркость фона",brightness);brightnessRow.hidden=true;
    const blur=appearanceSlider("Размытие фона","blur",0,1,0.05,0,paintPreview);
    const blurRow=appearanceRow("Размытие фона",blur);blurRow.hidden=true;
    const tint=appearanceSlider("Непрозрачность панелей","wallpaper-tint",0.78,1,0.02,0.88,paintPreview);
    const tintRow=appearanceRow("Непрозрачность панелей",tint,"При необходимости клиент увеличит непрозрачность панелей для читаемости текста.");tintRow.hidden=true;
    updateWallpaper();
    toggle("general","autoplay","Автоматически воспроизводить GIF и видео",
        () => window.dispatchEvent(new Event("driscord-autoplay")));
    const voiceOverlayBlock=element("div");
    voiceOverlayBlock.className="settings-block voice-overlay-settings";
    voiceOverlayBlock.hidden=mobile;
    voiceOverlayBlock.append(element("strong","Оверлей голоса"));
    const overlayEntry=(key:string,title:string,hint:string,aliases:string,control:HTMLElement,tag:"label"|"div"="div")=>{
        const line=preferenceLine(title,hint,control,tag);
        line.dataset.setting=key;
        line.dataset.aliases=aliases;
        voiceOverlayBlock.append(line);
        return line;
    };
    const overlayEnabled=element("input");
    overlayEnabled.type="checkbox";
    overlayEnabled.setAttribute("role","switch");
    overlayEnabled.ariaLabel="Включить оверлей голоса";
    overlayEnabled.onchange=()=>setOverlaySettings({enabled:overlayEnabled.checked});
    overlayEntry("user.general.overlay-enabled","Включить оверлей голоса",
        "documentPictureInPicture" in window
            ? "Показывать участников звонка, когда Driscord работает в фоне. При смене вкладки браузер может открыть отдельное окно, если разрешён режим «Картинка в картинке»."
            : "Показывать участников звонка, когда окно Driscord видно, но оно не в фокусе. Этот браузер не поддерживает отдельное окно оверлея.",
        "voice participants overlay оверлей голоса участники звонка",overlayEnabled,"label");

    const overlayEdit=element("button");
    overlayEdit.type="button";
    overlayEdit.className="voice-overlay-edit";
    overlayEdit.onclick=()=>setOverlaySettings({editing:!overlaySettings().editing});
    overlayEntry("user.general.overlay-move","Переместить оверлей",
        "Перетаскивайте оверлей за любую область или меняйте его размер за края, затем нажмите Esc или «Готово». Сочетание Ctrl+Shift+O по умолчанию можно изменить в разделе «Клавиши».",
        "overlay edit resize переместить оверлей изменить размер",overlayEdit);

    const overlayCornerOptions=[
        {id:"topLeft",name:"Слева сверху"},
        {id:"topRight",name:"Справа сверху"},
        {id:"bottomLeft",name:"Слева снизу"},
        {id:"bottomRight",name:"Справа снизу"},
    ];
    const overlayCorner=comboBox("Положение оверлея",overlaySettings().corner,overlayCornerOptions,
        corner=>setOverlaySettings({corner:corner as "topLeft"|"topRight"|"bottomLeft"|"bottomRight"}));
    const overlayCornerGroup=element("div");
    overlayCornerGroup.className="voice-overlay-dependent";
    const overlayCornerRow=preferenceLine("Положение",
        "Оверлей отображается на экране Driscord. Выбор угла сбрасывает перемещённое положение.",
        overlayCorner.element,"div");
    overlayCornerRow.dataset.setting="user.general.overlay-corner";
    overlayCornerRow.dataset.aliases="overlay position corner положение угол оверлея";
    const overlayCornerReason=element("small","Сначала включите голосовой оверлей.");
    overlayCornerReason.className="voice-overlay-disabled-reason";
    overlayCornerGroup.append(overlayCornerRow,overlayCornerReason);
    voiceOverlayBlock.append(overlayCornerGroup);

    const overlayOnlySpeaking=element("input");
    overlayOnlySpeaking.type="checkbox";
    overlayOnlySpeaking.setAttribute("role","switch");
    overlayOnlySpeaking.ariaLabel="Показывать только говорящих";
    overlayOnlySpeaking.onchange=()=>setOverlaySettings({onlySpeaking:overlayOnlySpeaking.checked});
    const overlaySpeakersGroup=element("div");
    overlaySpeakersGroup.className="voice-overlay-dependent";
    const overlaySpeakersRow=preferenceLine("Показывать только говорящих",
        "Скрывать молчащих участников и показывать оверлей, только когда кто-нибудь говорит.",
        overlayOnlySpeaking,"label");
    overlaySpeakersRow.dataset.setting="user.general.overlay-only-speakers";
    overlaySpeakersRow.dataset.aliases="overlay participants speaking only speakers говорящие участники";
    const overlaySpeakersReason=element("small","Сначала включите голосовой оверлей.");
    overlaySpeakersReason.className="voice-overlay-disabled-reason";
    overlaySpeakersGroup.append(overlaySpeakersRow,overlaySpeakersReason);
    voiceOverlayBlock.append(overlaySpeakersGroup);
    const syncVoiceOverlay=()=>{
        const state=overlaySettings();
        overlayEnabled.checked=state.enabled;
        overlayEdit.textContent=state.editing?"Готово":"Изменить оверлей";
        overlayEdit.ariaLabel=overlayEdit.title=state.editing?"Готово":"Изменить оверлей";
        overlayCorner.setOptions(overlayCornerOptions,state.corner);
        overlayCorner.trigger.disabled=!state.enabled;
        overlayCornerRow.setAttribute("aria-disabled",String(!state.enabled));
        overlayCornerReason.hidden=state.enabled;
        overlayOnlySpeaking.checked=state.onlySpeaking;
        overlayOnlySpeaking.disabled=!state.enabled;
        overlaySpeakersRow.setAttribute("aria-disabled",String(!state.enabled));
        overlaySpeakersReason.hidden=state.enabled;
    };
    syncVoiceOverlay();
    window.addEventListener("driscord-overlay-settings",syncVoiceOverlay);
    panels.get("general")!.insertBefore(voiceOverlayBlock,panels.get("general")!.querySelector(".alert-options"));
    panels.get("appearance")!.append(element("strong","Доступность"));
    const chatSizes=[80,90,100,110,125,150].map(n=>({id:String(n/100),name:n+"%"}));
    const chatSize=comboBox("Размер текста чата",draft("chat-scale")??"1",chatSizes,value=>{
        change("chat-scale",value);paintPreview();
    });
    appearanceSettings.append(element("strong","Доступность"));
    appearanceRow("Размер текста чата",chatSize.element);
    const switches=new Map<string,HTMLInputElement>();
    for (const [key,label,hint] of [
        ["dense","Компактный режим",""],
        ["reduce-motion","Уменьшить анимацию","Сокращает анимацию переходов, показывает статичные аватары и отключает автозапуск GIF и видео."],
        ["simple","Упрощённое оформление","Скрывает обои, баннеры профилей, рамки аватаров и декоративные акценты в профилях, комнатах и приглашениях."]
    ]) {
        const input=element("input");
        input.type="checkbox";
        input.setAttribute("role","switch");
        input.ariaLabel=label;
        input.checked=draft(key)==="true";
        input.onchange=()=>{
            change(key,String(input.checked));
            if (key==="simple") {refreshAccent();updateWallpaper();validateDraft();}
            paintPreview();
        };
        switches.set(key,input);
        appearanceRow(label,input,hint);
    }
    const presetNotice=element("p");presetNotice.className="appearance-preset-notice";presetNotice.hidden=true;
    const presetInput=element("input");presetInput.type="file";presetInput.accept="application/json,.json";presetInput.hidden=true;
    const presetActions=element("div");presetActions.className="appearance-preset-actions";
    const importPreset=element("button","Импортировать пресет");importPreset.type="button";importPreset.onclick=()=>presetInput.click();
    const exportPreset=element("button","Экспортировать пресет");exportPreset.type="button";
    exportPreset.onclick=()=>{
        const scope=draft("appearance-wallpaper-scope")??"chat";
        const tintValue=Number(draft("appearance-wallpaper-tint")??0.88);
        const extended=scope==="client"||tintValue!==0.88;
        const payload={version:extended?2:1,mode:draft("theme")||"dark",accent:draft("accent")||"",
            brightness:Number(draft("appearance-brightness")??1),blur:Number(draft("appearance-blur")??0),
            ...(extended?{wallpaperScope:scope,wallpaperTint:tintValue}:{})};
        const link=element("a");link.href=URL.createObjectURL(new Blob([JSON.stringify(payload,null,2)],{type:"application/json"}));
        link.download="driscord-theme.json";link.click();setTimeout(()=>URL.revokeObjectURL(link.href),30000);
    };
    const resetAppearance=element("button","Сбросить тему");resetAppearance.type="button";
    const apply=element("button","Применить");
    apply.type="button";apply.className="primary";
    function validateDraft() {
        const invalidTime=schedule.checked && !schedule.disabled &&
            (!lightTime.value || !darkTime.value || !lightTime.validity.valid || !darkTime.validity.valid || lightTime.value===darkTime.value);
        const invalid=invalidTime || !accent.validity.valid;
        exportPreset.disabled=invalid;
        apply.disabled=!edits.size || invalid;
        presetNotice.hidden=!invalidTime;
        presetNotice.textContent=invalidTime?"Укажите два разных времени в 24-часовом формате.":"";
    }
    function syncDraft(){
        accentPicker.value=draft("accent")??"";
        schedule.checked=draft("appearance-scheduled")==="true";
        lightTime.value=timeValue("light-at","420");
        darkTime.value=timeValue("dark-at","1140");
        brightness.value=draft("appearance-brightness")??"1";
        blur.value=draft("appearance-blur")??"0";
        tint.value=draft("appearance-wallpaper-tint")??"0.88";
        scopePicker.setOptions([{id:"chat",name:"Только чат"},{id:"client",name:"Всё окно"}],draft("appearance-wallpaper-scope")??"chat");
        chatSize.setOptions(chatSizes,draft("chat-scale")??"1");
        for (const [key,input] of switches) input.checked=draft(key)==="true";
        updateWallpaper();
        syncTheme();
    }
    resetAppearance.onclick=()=>{
        clearPendingWallpaper();
        edits.clear();
        for (const [key,value] of Object.entries({
            theme:"dark",accent:"","chat-scale":"1",dense:false,"reduce-motion":false,simple:false,
            "appearance-scheduled":false,"appearance-light-at":420,"appearance-dark-at":1140,
            "appearance-wallpaper":"","appearance-wallpaper-scope":"chat",
            "appearance-brightness":1,"appearance-blur":0,"appearance-wallpaper-tint":0.88
        })) edits.set(key,String(value));
        syncDraft();
    };
    apply.onclick=async()=>{
        apply.disabled=true;
        const saved=new Map<string,string|null>();
        const wallpaperChanged=edits.has("appearance-wallpaper");
        const previousWallpaperReference=preference("appearance-wallpaper");
        let previousWallpaper:Blob|undefined;
        let wallpaperWritten=false;
        try {
            if(wallpaperChanged){
                if(previousWallpaperReference===wallpaperReference)
                    previousWallpaper=await readWallpaper();
                const nextReference=edits.get("appearance-wallpaper");
                const nextWallpaper=nextReference===wallpaperReference?pendingWallpaperBlob:undefined;
                if(nextReference===wallpaperReference&&!nextWallpaper)
                    throw new Error("Выбранные обои недоступны. Выберите изображение ещё раз.");
                await writeWallpaper(nextWallpaper);
                wallpaperWritten=true;
            }
            for (const [key,value] of edits) {
                saved.set(key,preference(key));
                localStorage.setItem("driscord-"+key,value);
            }
        } catch (error) {
            try{
                for(const [key,value] of [...saved].reverse()) {
                    if(value===null) localStorage.removeItem("driscord-"+key);
                    else localStorage.setItem("driscord-"+key,value);
                }
            }catch{}
            if(wallpaperWritten){
                try{await writeWallpaper(previousWallpaper);}catch{wallpaperStorageError="Не удалось восстановить прежние обои.";}
            }
            wallpaperActionError=error instanceof Error?"Не удалось сохранить обои:"+" "+error.message:"Не удалось сохранить обои в этом браузере.";
            wallpaperStatus.textContent=wallpaperActionError;
            presetNotice.hidden=false;
            presetNotice.textContent="Не удалось сохранить настройки темы в этом браузере.";
            validateDraft();
            return;
        }
        if(wallpaperChanged){
            const oldUrl=wallpaperObjectUrl;
            wallpaperObjectUrl=edits.get("appearance-wallpaper")===wallpaperReference?pendingWallpaperUrl:"";
            if(wallpaperObjectUrl===pendingWallpaperUrl)pendingWallpaperUrl="";
            pendingWallpaperBlob=undefined;
            if(oldUrl&&oldUrl!==wallpaperObjectUrl)URL.revokeObjectURL(oldUrl);
            wallpaperStorageError="";
        }
        edits.clear();
        wallpaperActionError="";
        wallpaperStatus.textContent=preference("appearance-wallpaper")?"Изображение выбрано":"";
        applyAppearance();
        applyWallpaper();
        validateDraft();
        window.dispatchEvent(new Event("driscord-autoplay"));
        window.dispatchEvent(new Event("driscord-decorations"));
    };
    presetActions.append(importPreset,exportPreset,resetAppearance,apply,presetInput);
    appearanceSettings.append(presetActions,presetNotice);
    refreshSchedule();
    dialog.addEventListener("close",()=>{ clearPendingWallpaper();edits.clear();syncDraft(); });
    presetInput.onchange=async()=>{
        const file=presetInput.files?.[0];if(!file)return;
        presetNotice.hidden=false;presetNotice.textContent="";
        try{
            if(file.size>4096)throw new Error();
            const data=JSON.parse(await file.text()) as Record<string,unknown>;
            if (!dialog.open) return;
            const version=data.version,keys=Object.keys(data);
            if((version!==1&&version!==2)||keys.length!==(version===2?7:5)||typeof data.mode!=="string"||!/^[a-z][a-z0-9-]{0,31}$/.test(data.mode)||
                typeof data.accent!=="string"||!!data.accent&&!/^#[\da-f]{6}$/i.test(data.accent)||typeof data.brightness!=="number"||data.brightness<0.3||data.brightness>1||
                typeof data.blur!=="number"||data.blur<0||data.blur>1)throw new Error();
            if(version===2&&((data.wallpaperScope!=="chat"&&data.wallpaperScope!=="client")||typeof data.wallpaperTint!=="number"||data.wallpaperTint<0.78||data.wallpaperTint>1))throw new Error();
            change("theme",data.mode);change("accent",data.accent);
            change("appearance-brightness",String(data.brightness));change("appearance-blur",String(data.blur));
            if(version===2){
                change("appearance-wallpaper-scope",String(data.wallpaperScope));change("appearance-wallpaper-tint",String(data.wallpaperTint));
            }
            syncDraft();
        }catch{presetNotice.textContent="Этот пресет темы повреждён или не поддерживается.";}
        presetInput.value="";
    };
    const updateNotifications = () => window.dispatchEvent(new Event("driscord-message-settings"));
    selector("general","notification-mode","Уведомления о сообщениях",
        [["all","Все сообщения"],["mentions","Только упоминания"],["none","Ничего"]],updateNotifications);
    selector("general","notification-corner","Положение уведомлений",
        [["bottom-right","Справа снизу"],["bottom-left","Слева снизу"],["top-right","Справа сверху"],["top-left","Слева сверху"]],updateNotifications);
    toggle("general","message","Звук нового сообщения",()=>void playAlert("message"));
    toggle("general","ring","Звук входящего звонка",()=>{refreshAlerts();void playAlert("ring");});
    const alerts=element("button","Настроить");
    alerts.id="system-notifications";
    alerts.onclick=()=>window.dispatchEvent(new Event("driscord-system-notifications"));
    row("general","system-notifications","Системные уведомления",alerts);
    mountKeybinds(panels.get("keys")!, () => setOverlaySettings({editing:!overlaySettings().editing}));
    const resetKeys = panels.get("keys")!.querySelector<HTMLButtonElement>(".keybinds-reset-all")!;
    footer.insertBefore(resetKeys,done);
    document.addEventListener("keydown",event=>{
        if(event.isComposing||event.repeat||document.querySelector("dialog[open]"))return;
        if(event.altKey&&["ArrowUp","ArrowDown"].includes(event.code)){
            const channels=[...document.querySelectorAll<HTMLButtonElement>('#channels button[data-id]:not([hidden]):not([data-kind="voice"])')];
            if(!channels.length)return;
            event.preventDefault();
            const index=channels.findIndex(b=>b.ariaCurrent==="true");
            channels[(index+(event.code==="ArrowDown"?1:-1)+channels.length)%channels.length].click();
        }
        if(!event.ctrlKey&&!event.metaKey)return;
        if(event.code==="Comma"){event.preventDefault();get("settings").click();}
    });
    let wake:WakeLockSentinel|undefined;
    let connected=false;
    const syncWake=async()=>{
        if(!connected || preference("awake")!=="true" || document.hidden){
            await wake?.release();wake=undefined;
        }else if(!wake||wake.released){
            try {wake=await navigator.wakeLock.request("screen");}
            catch {error("Браузер не разрешил удерживать экран включённым.");}
        }
    };
    if("wakeLock" in navigator)toggle("general","awake","Не выключать экран во время звонка",()=>void syncWake());
    document.addEventListener("visibilitychange",()=>void syncWake());
    const diagnosticText=(value:string)=>
        (window as Window & {driscordText?:(text:string)=>string}).driscordText?.(value) ?? value;
    const sanitizeDiagnosticText=(value:string)=>value
        .replace(/\bBearer\s+[A-Za-z0-9._~+\/-]+=*/gi,"Bearer [redacted]")
        .replace(/(["']?\b(authorization|token|password|secret|email|cookie|api[_-]?key)\b["']?\s*[:=]\s*)["']?[^"'\s,;}]+["']?/gi,"$1[redacted]")
        .replace(/\b[A-Z0-9._%+-]+@[A-Z0-9.-]+\.[A-Z]{2,}\b/gi,"[redacted email]")
        .replace(/https?:\/\/[^\s"'<>]+/gi,"[redacted URL]");
    const save=element("button",diagnosticText("Экспортировать журналы…"));
    function diagnosticSwitch(title: string, hint: string, helpLabel: string, details: string, media = false) {
        const input = element("input");
        input.type = "checkbox";
        input.setAttribute("role", "switch");
        input.ariaLabel = title;
        input.setAttribute("aria-description", hint);
        input.onchange = () => {
            const id = account.state()?.id;
            if (!id) return;
            const choice = setTelemetryChoice(id, input.checked, media);
            input.checked = choice === true;
            window.dispatchEvent(new Event("driscord-telemetry-changed"));
            if (choice === undefined) error("Не удалось сохранить выбор. Отправка диагностики отключена в этой вкладке.");
        };
        const controls = element("span");
        controls.className = "diagnostic-controls";
        const info = element("button");
        info.type = "button";
        info.ariaLabel = helpLabel;
        info.append(element("span", "i"));
        const tip = element("span", details);
        tip.id = media ? "media-diagnostics-info" : "api-diagnostics-info";
        tip.setAttribute("role", "tooltip");
        tip.popover = "auto";
        info.setAttribute("aria-describedby", tip.id);
        info.popoverTargetElement = tip;
        const show = () => {
            if (tip.matches(":popover-open")) return;
            const r = info.getBoundingClientRect();
            const scale = Number(document.documentElement.style.zoom) || 1;
            tip.style.maxWidth = (innerWidth - 16) / scale + "px";
            tip.style.maxHeight = (innerHeight - 16) / scale + "px";
            tip.showPopover();
            // Measure the final size, independent of the popover's entrance animation.
            const width = tip.offsetWidth * scale;
            const height = tip.offsetHeight * scale;
            const left = r.left + (r.width - width) / 2;
            const top = r.top >= height + 12 ? r.top - height - 4 : r.bottom + 4;
            tip.style.left = Math.max(8, Math.min(left, innerWidth - width - 8)) / scale + "px";
            tip.style.top = Math.max(8, Math.min(top, innerHeight - height - 8)) / scale + "px";
        };
        info.onpointerenter = event => { if (event.pointerType !== "touch") show(); };
        info.onpointerleave = event => {
            if (event.pointerType !== "touch" && !info.matches(":focus-visible")) tip.hidePopover();
        };
        info.onfocus = () => { if (info.matches(":focus-visible")) show(); };
        info.onblur = () => tip.hidePopover();
        info.onclick = event => {
            event.preventDefault();
            const mouse = "pointerType" in event && event.pointerType === "mouse";
            if (!mouse && tip.matches(":popover-open")) tip.hidePopover();
            else show();
        };
        controls.append(info, tip, input);
        const row = preferenceLine(title, hint, controls, "div");
        return { row, title, refresh(user?: string) {
            const choice = telemetryChoice(user, media);
            row.hidden = choice === undefined;
            input.checked = choice === true;
        } };
    }
    const telemetry = diagnosticSwitch(diagnosticText("Отправлять диагностику API"),
        diagnosticText("Время запросов и ошибки этого аккаунта. Хранение до 90 дней."),
        diagnosticText("Какие данные API собираются?"),
        diagnosticText("Название операции, время и длительность запроса, число попыток, код ответа и тип ошибки. Также отправляем платформу, версию клиента и случайные идентификаторы запуска и запросов. Без паролей и текстов сообщений."));
    const mediaTelemetry = diagnosticSwitch(diagnosticText("Отправлять диагностику медиа"),
        diagnosticText("Качество звука и видео этого аккаунта. Хранение до 90 дней."),
        diagnosticText("Какие данные о медиа собираются?"),
        diagnosticText("События звонков и трансляций, задержка, потери пакетов, битрейт, кодек, разрешение и частота кадров. Также отправляем платформу, версию клиента, ОС, браузер и его основную версию, идентификаторы сеанса и потоков. Без записи звука, видео и экрана."), true);
    function report(){
        return ["Driscord Web diagnostics",...log.map(sanitizeDiagnosticText)].join("\n");
    }
    save.onclick=()=>{
        const file=new Blob([diagnosticArchive()],{type:"application/zip"});
        const link=element("a");
        link.href=URL.createObjectURL(file);
        link.download="driscord-logs.zip";
        link.click();
        setTimeout(()=>URL.revokeObjectURL(link.href),30000);
    };
    function diagnosticArchive():Uint8Array<ArrayBuffer> {
        const name=new TextEncoder().encode("driscord.log");
        const data=new TextEncoder().encode(report());
        const table=new Uint32Array(256);
        for(let n=0;n<256;n++){
            let value=n;
            for(let bit=0;bit<8;bit++)value=(value&1)?0xedb88320^(value>>>1):value>>>1;
            table[n]=value>>>0;
        }
        let crc=0xffffffff;
        for(const byte of data)crc=table[(crc^byte)&0xff]^(crc>>>8);
        crc=(crc^0xffffffff)>>>0;
        const local=new Uint8Array(30+name.length+data.length);
        const lv=new DataView(local.buffer);
        lv.setUint32(0,0x04034b50,true);lv.setUint16(4,20,true);lv.setUint16(6,0,true);
        lv.setUint16(8,0,true);lv.setUint16(10,0,true);lv.setUint16(12,0x21,true);
        lv.setUint32(14,crc,true);lv.setUint32(18,data.length,true);lv.setUint32(22,data.length,true);
        lv.setUint16(26,name.length,true);lv.setUint16(28,0,true);local.set(name,30);local.set(data,30+name.length);
        const central=new Uint8Array(46+name.length);const cv=new DataView(central.buffer);
        cv.setUint32(0,0x02014b50,true);cv.setUint16(4,20,true);cv.setUint16(6,20,true);
        cv.setUint16(8,0,true);cv.setUint16(10,0,true);cv.setUint16(12,0,true);cv.setUint16(14,0x21,true);
        cv.setUint32(16,crc,true);cv.setUint32(20,data.length,true);cv.setUint32(24,data.length,true);
        cv.setUint16(28,name.length,true);cv.setUint16(30,0,true);cv.setUint16(32,0,true);
        cv.setUint16(34,0,true);cv.setUint16(36,0,true);cv.setUint32(38,0,true);cv.setUint32(42,0,true);
        central.set(name,46);
        const end=new Uint8Array(22);const ev=new DataView(end.buffer);
        ev.setUint32(0,0x06054b50,true);ev.setUint16(4,0,true);ev.setUint16(6,0,true);
        ev.setUint16(8,1,true);ev.setUint16(10,1,true);ev.setUint32(12,central.length,true);
        ev.setUint32(16,local.length,true);ev.setUint16(20,0,true);
        const archive=new Uint8Array(local.length+central.length+end.length);
        archive.set(local);archive.set(central,local.length);archive.set(end,local.length+central.length);
        return archive;
    }
    const problemLabel=element("label");
    const caption=element("span",diagnosticText("Описание проблемы"));
    caption.append(element("span",diagnosticText("необязательно")));
    problemLabel.append(caption);
    problemLabel.className="diagnostic-report-label";
    const problemDescription=element("textarea");
    problemDescription.maxLength=2000;
    problemDescription.rows=4;
    problemDescription.placeholder=diagnosticText("Опишите проблему: что произошло и как это повторить…");
    problemDescription.ariaLabel=diagnosticText("Описание проблемы (необязательно)");
    problemLabel.append(problemDescription);
    const reportStatus=element("p");
    reportStatus.className="diagnostic-report-status";
    reportStatus.id="log-export-status";
    reportStatus.setAttribute("role","status");
    reportStatus.hidden=true;
    const sendReport=element("button",diagnosticText("Отправить admin"));
    sendReport.type="button";
    sendReport.className="primary";
    const actions=element("div");
    actions.className="diagnostic-actions";
    save.className="neutral";
    actions.append(sendReport,save);
    const sectionTitle=element("strong",diagnosticText("Журналы клиента"));
    const sectionHint=element("p",diagnosticText("Отправьте логи admin, чтобы помочь разобраться с проблемой, или сохраните ZIP-архив на устройство."));
    const sendNote=element("p",diagnosticText("Архив логов и описание будут отправлены в личные сообщения admin."));
    const reportCard=element("section");
    reportCard.className="settings-block diagnostic-report-card";
    reportCard.dataset.setting="user.advanced.client-logs";
    reportCard.dataset.searchTitle=sectionTitle.textContent!;
    reportCard.dataset.searchHint=sectionHint.textContent!;
    sendNote.className="diagnostic-report-note";
    const logAliases="client logs export archive problem send журнал диагностика архив";
    reportCard.append(telemetry.row,mediaTelemetry.row,sectionTitle,sectionHint,problemLabel,sendNote,reportStatus,actions);
    panels.get("advanced")!.append(reportCard);

    let reportPending=false;
    let preparationFrame=0;
    function reportState(pending:boolean, message:string, failed=false){
        reportPending=pending;
        sendReport.disabled=save.disabled=problemDescription.disabled=pending;
        reportStatus.hidden=!message;
        reportStatus.classList.toggle("failed",failed);
        reportStatus.textContent=message;
        if(failed)problemDescription.setAttribute("aria-describedby",reportStatus.id);
        else problemDescription.removeAttribute("aria-describedby");
    }
    function reportResult(success:boolean,code="",message="",status=0,fault=""){
        if(!reportPending)return;
        reportState(false,success?diagnosticText("Логи отправлены admin."):failureText(code,message,status,fault,"sendReport"),!success);
        if(success)problemDescription.value="";
    }
    (window as Window & {driscordDiagnosticResult?:typeof reportResult}).driscordDiagnosticResult=reportResult;
    function prepareReport(){
        preparationFrame=0;
        try{
            const bytes=diagnosticArchive();
            if(bytes.length>1024*1024)return reportResult(false,"log_report_too_large");
            let binary="";
            for(let offset=0;offset<bytes.length;offset+=0x8000)
                binary+=String.fromCharCode(...bytes.subarray(offset,offset+0x8000));
            reportState(true,diagnosticText("Отправка логов admin…"));
            client.action("diagnosticReport",problemDescription.value.trim(),btoa(binary));
        }catch{
            reportState(false,diagnosticText("Не удалось прочитать журналы клиента. Попробуйте ещё раз."),true);
        }
    }
    sendReport.onclick=()=>{
        if(reportPending)return;
        reportState(true,diagnosticText("Подготовка журналов…"));
        // Paint the busy state before encoding the ZIP on the browser thread.
        preparationFrame=requestAnimationFrame(()=>{preparationFrame=requestAnimationFrame(prepareReport);});
    };
    let release:(()=>void)|undefined;
    let serial=0;
    const pageScroll = new Map<Page | undefined, number>();
    async function show(id?: Page, opening = false) {
        const current = ++serial;
        if (!opening && !dialog.classList.contains("searching"))
            pageScroll.set(currentPage, main.scrollTop);
        const slide = settingsSlide(mobile && !opening && dialog.open, currentPage, id);
        if (slide) main.dataset.direction = slide;
        else delete main.dataset.direction;
        currentPage = id;
        title.textContent = mobile && id ? pageTitle(id) : "Настройки";
        mobileBack.title = mobileBack.ariaLabel = id ? "Назад к настройкам" : "Назад к чатам";
        home.root.hidden = !!id;
        resetKeys.hidden = id !== "keys";
        navigation.setOptions(sections(), id);
        if (id !== "profile") account.clearBannerDraft();
        else { account.resetAccent(); updateAccentPreview(); }
        if (opening || id === "advanced") {
            const user = account.state()?.id;
            telemetry.refresh(user);
            mediaTelemetry.refresh(user);
            reportCard.dataset.aliases = telemetry.row.hidden && mediaTelemetry.row.hidden ? logAliases
                : logAliases + " telemetry телеметрия " + telemetry.title + " медиа " + mediaTelemetry.title;
        }
        release?.(); release = undefined;
        for (const [name,node] of panels) node.hidden = name !== id;
        for (const [name,button] of buttons) button.setAttribute("aria-current",String(name === id));
        if (id) revealTab(buttons.get(id)!);
        main.scrollTop = pageScroll.get(id) ?? 0;
        if(id==="account"){
            void account.switcher.refresh();
            release=account.connections.show();
        }
        if(id!=="camera"&&id!=="audio")return;
        const panel=panels.get(id)!;
        const body=element("div","Загрузка…");
        panel.replaceChildren(panel.firstElementChild!,body);
        try{
            const ui=await loadVoice();
            await ui.prepareVoice();
            if(current!==serial||!dialog.open)return;
            ui.mount(error);
            body.replaceChildren();
            const clear=ui.renderMediaSettings(body,id,error);
            if(id==="camera"){
                const share=element("div");panel.append(share);
                const clearShare=ui.renderMediaSettings(share,"share",error);
                release=()=>{clear();clearShare();};
            }else release=clear;
            // The loading placeholder clamps scrollTop while the panel has no controls.
            main.scrollTop=pageScroll.get(id) ?? 0;
        }catch{
            body.textContent="Не удалось загрузить настройки звонка.";
        }
    }
    function syncKeyboardPage() {
        buttons.get("keys")!.hidden = mobile || touchOnly.matches;
        if (currentPage === "keys" && !availablePage("keys")) void show(mobile ? undefined : "account");
        else navigation.setOptions(sections(), currentPage);
        if (search.value && !results.hidden) searchResults();
    }
    function setMobile(enabled: boolean) {
        if (mobile === enabled) return;
        mobile = enabled;
        voiceOverlayBlock.hidden = mobile;
        dialog.classList.toggle("mobile-settings", mobile);
        mobileBack.hidden = !mobile;
        if (mobile) home.root.append(logout);
        else footer.prepend(logout);
        title.textContent = mobile && currentPage ? pageTitle(currentPage) : "Настройки";
        delete main.dataset.direction;
        syncCompactLayout();
    }
    function refreshLayout() {
        if (dialog.open) {
            setMobile(touchOnly.matches || (mobile && mobileViewport.matches));
            if (!mobile && !currentPage) void show("account");
        }
        syncKeyboardPage();
    }
    syncKeyboardPage();
    touchOnly.addEventListener("change", refreshLayout);
    mobileViewport.addEventListener("change", refreshLayout);
    dialog.addEventListener("close",()=>{
        ++serial;
        delete main.dataset.direction;
        account.security.close();
        release?.();release=undefined;search.value="";search.dispatchEvent(new Event("input"));
    });
    function openSettings(id?: Page, fromMobileTab = false) {
        const opening = !dialog.open;
        if (opening) {
            setMobile(fromMobileTab || touchOnly.matches);
            dialog.showModal();
            syncKeyboardPage();
            syncCompactLayout();
        }
        void show(id ?? (mobile ? undefined : currentPage ?? "account"), opening);
    }
    get("settings").onclick = () => openSettings();
    window.addEventListener("driscord-settings",event=>{
        const id = (event as CustomEvent<Page | "home">).detail;
        if (id === "home") openSettings(undefined, true);
        else if (panels.has(id) && availablePage(id)) openSettings(id);
    });
    return {
        spacesEnabled(enabled:boolean){
            spacesAvailable=enabled;
            home.spaces.hidden = !enabled;
            if (!enabled && currentPage === "spaces") void show(mobile ? undefined : "account");
            const button=buttons.get("spaces")!;
            button.hidden=!enabled;
            panels.get("spaces")!.hidden=!enabled||currentPage!=="spaces";
            navigation.setOptions(sections(), currentPage);
            if (search.value) searchResults();
        },
        gateway(online:boolean){record(online?"Gateway online":"Gateway reconnecting");},
        voice(state:Voice){record("Call "+state.state);connected=state.state!=="off";void syncWake();},
        connections: account.connections,
        reset(){
            connected=false;
            void syncWake();
            log.length=0;
            account.connections.clear();
            cancelAnimationFrame(preparationFrame);
            preparationFrame=0;
            reportState(false,"");
            problemDescription.value="";
        },
    };
}
