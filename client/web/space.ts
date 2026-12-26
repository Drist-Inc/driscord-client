export {cachedSpaceImages, storeSpaceImages} from "./space/image-cache.js";
import {groundShadows} from "./space/shadows.js";
import type {Wall} from "./space/wall-layer.js";
import {wallHit, wallLayer, wallOccludes} from "./space/wall-layer.js";
import {wallPainter} from "./space/wall-painter.js";
import {avatarFrame, avatarPopups, AvatarPositions, FloorPosition} from "./space/avatars.js";
import {spaceViewport} from "./space/viewport.js";
import {trackStroke} from "./space/strokes.js";
import {previewBrush} from "./space/brush-preview.js";
import {monitorLabel, monitorName} from "./space/monitor-label.js";
import {monitorTargets, monitorVideos, normalizedQuad, paintMonitor, type MonitorQuad} from "./space/monitor-surface.js";
import {paintMonitorCasing} from "./space/monitor-casing.js";
import {comboBox, confirmDialog, loadVoice, preferences } from "./settings.js";
import {fromHex, toHex, type Hsv} from "./ui/color-selection.js";
import {roomColorAt, roomTriangle} from "./space/room-color.js";
import {roomPanel as mountRoomPanel, spaceRoster, type RoomMedia, type RoomPanelSource} from "./space/voice-rooms.js";
import {spaceAvatar} from "./space/avatar-marker.js";
import {spriteLayer} from "./space/sprite-layer.js";
import {isAvatarOccludedAt, opaqueGroundPixel, spritesOcclude} from "./space/member-hit.js";
import {occluded, scenePoint, type Pick} from "./space/picking.js";
import {objectInspector} from "./space/object-inspector.js";
import {editorControls, roomEditStatus, roomFieldsChanged, toolSpin} from "./space/editor-controls.js";
import {renderConnections} from "./space/room-connections.js";
// SpaceEditSession::room_colors in palette order.
const roomColors = ["#5865f2","#23a559","#faa61a","#eb459e","#00a8fc","#ed4245","#9b59b6","#2dd4bf"];

export type RoomGrid = {outline:string; cells:number[]; edges:number[]};
export type VisibilityMask = {clip:(width:number,height:number,left?:number,top?:number)=>string; contains:(u:number,v:number)=>boolean};
export type SpaceTile = {
    z:number; avatarZ:number; mask?:VisibilityMask; maskHeight?:number;
    terrain: number; active: boolean; elevation: number; texture?: string; thickness?: number; emissive?: boolean;
    faces?: { east: { offset: number; height: number }[]; south: { offset: number; height: number }[] }[];
    roomEdges?: { side: number; roomIds: number[] }[];
    roomTintId?: number; roomTint?: number; roomOpacity?: number;
};
type SpaceCatalogItem = { name: string; category: string; categoryName: string; preview: string; pack: string };
type SpaceAsset = SpaceCatalogItem & {
    group: string;
    asset: number; placement: string; wallKind?: string; views: string[];
    pivots: { x: number; y: number; width: number; height: number }[];
    mirroredViews?: string[];
    mirroredPivots?: { x: number; y: number; width: number; height: number }[];
    shadows?: (SpaceShadow | null)[];
    mirroredShadows?: (SpaceShadow | null)[];
    wallMinHeight?: number; wallMaxHeight?: number;
};
type SpaceShadow = { source: string; x: number; y: number; width: number; height: number };
export type SpaceMap = {
    floor: number; offset: number; width: number; height: number; originX: number; originY: number; tiles: (SpaceTile | null)[];
};
export type SpaceOccupant = { id: string; x: number; y: number; floor: number; room: number; voice?: "active" | "muted" | "deafened" };
export type SpaceMotion = {
    sample:(movement:SpaceMotion,from:number,to:number,t:number,startZ:number,targetZ:number)=>
        {x:number; y:number; floor:number; depth:number; lift:number; finished:boolean};
    id: string; fromX: number; fromY: number; fromFloor: number; toX: number; toY: number; toFloor: number;
    kind: "walk" | "jump" | "teleport"; duration: number;
};
export type MonitorCasing = {
    width:number; height:number; front:boolean;
    quad:MonitorQuad; standBase:{x:number;y:number};
};
export type SpaceObject = {
    z:number; bounds?:[number,number,number,number]; mask?:VisibilityMask; screenMasks?:(VisibilityMask|undefined)[];
    id: number; asset: number; name: string; floor: number; x?: number; y?: number; monitor: boolean;
    offsetX?: number; offsetY?: number;
    castsShadow?: boolean; wallId?: number; aperture?: [number, number, number, number];
    facing: number; mirrored: boolean; height: number; blocksAvatars: boolean; drawPriority: number; style?: string; styledImage?: SpaceShadow; styledShadow?: SpaceShadow; wallMounted: boolean;
    selected?: boolean; mirrorable?: boolean; frames?: number; door?: boolean; doorOpen?: boolean;
    wallHeight?: number; wallMinHeight?: number; wallMaxHeight?: number;
    monitorWidth?: number; monitorDiagonal?: boolean; hitSource?: string;
    monitorSurfaces?: MonitorQuad[]; casing?: MonitorCasing;
    canDecorate?: boolean; slots?: SpaceSlot[];
};
export type SpaceSlot = {
    index: number; name: string; objectId: number; asset: number; itemName: string; preview: string;
    item?: SpaceObjectInfo;
    choices: { asset: number; name: string; preview: string }[];
};
export type SpaceObjectInfo = Omit<SpaceObject,"floor"|"height"|"facing"> & {
    ground: boolean; inspectedId?: number; supportId: number; preview: string; slots: SpaceSlot[]; canDecorate: boolean;
};
export type SpaceRoom = {
    id: number; name: string; floor: number; voice?: boolean; color?: number; fillOpacity?: number;
    allowSubrooms?: number; building?: number; global: boolean; voiceChannel: string;
};
export type SpaceConnection = {
    id: number; room: number; source: "any" | "activity" | "user"; userId: string; monitors: number[];
};
export type SpaceEditorState = {
    enabled: boolean; editingDuringSave?: boolean; canEdit: boolean; canManageRooms: boolean; dirty: boolean; canUndo: boolean; canRedo: boolean;
    selectedRoom: number; selectedObjectId: number; selectedObject: SpaceObjectInfo | null;
    tool: string; floors: number[]; maps: SpaceMap[]; objects: SpaceObject[];
    connections: SpaceConnection[]; monitors: number[]; monitorDetails: { id: number; desktop: boolean; floor: number }[];
    selectedRoomSubrooms: number; pendingRoomDeletions: number; cameraOrientation: number;
    walls: Wall[];
    basis:[number,number,number,number];
    pick:Pick;
    wallSides:[number,number];
    roomSegment:(x:number,y:number,endX:number,endY:number)=>number[];
    wallEdge:(x:number,y:number,camera:number,dx:number,dy:number)=>[number,number,number];
    resourcesBusy: boolean; resourcesFailed: boolean; checkingCache: boolean;
    resourcesCompleted: number; resourcesTotal: number;
    scale: number; selectedPack: string; styles: string[]; style: string; canEditStyles?: boolean;
    packs: { id: string; name: string; available: boolean }[];
    assets: SpaceAsset[];
    materials: (SpaceCatalogItem & { id: number; texture: string })[];
    wallFinishes: { id: string; name: string; source: string }[];
};
export type SpaceState = {
    phase: "closed" | "loading" | "entering" | "ready" | "saving" | "failed" | "ended" | string;
    server: string; channel: string; error: string; moving: boolean; revision: number; selfRoom: number; selfPresent?: boolean;
    floor?: number; occupants: SpaceOccupant[]; motion?: SpaceMotion | null; rooms: SpaceRoom[];
    renderRevision?: number; editor?: SpaceEditorState;
};

export type SpaceAction = (name: string, id?: string, text?: string, room?: number) => void;
type SpaceMediaSnapshot = { connected:boolean; tracks: { sid: string; identity: string; source: string; readyState?:number }[]; participants: { identity: string; screenSharing: boolean }[] };
export type MonitorSource = { monitor:number; room:number; channel:string; floor:number; user:string; activity?:string; producers?:string[] };
type SpaceBrowserMedia = {
    startActivityPreview(handle:string,source:{identity:string;activity:string;token?:string},frame:(jpeg:Blob)=>void):Promise<void>;
    stopActivityPreview(handle:string):void;
    startDetachedScreenPreview(handle:string, access:{identity:string;peer:string;token:string}):Promise<void>;
    stopDetachedScreenPreview(handle:string):void;
    screenPreviewElement(identity:string,handle?:string):HTMLVideoElement|null;
    snapshot(): SpaceMediaSnapshot;
    setMonitorScreens(identities: ReadonlySet<string>): void;
    monitorStream(identity: string): MediaProvider | null;
};

function texture(url?: string) {
    return url?.startsWith("blob:") ? 'url("' + url + '")' : "none";
}

const make = <K extends keyof HTMLElementTagNameMap>(tag: K, className = "") => {
    const element = document.createElement(tag);
    element.className = className;
    return element;
};
const button = (label: string, title = label) => {
    const element = make("button", "space-button");
    element.type = "button";
    element.textContent = label;
    element.title = title;
    return element;
};

function spaceCombo(title: string, className: string, changed: (value: string) => void, placeholder?: string) {
    const combo = comboBox(title, "", [], changed, placeholder);
    combo.element.classList.add(...className.split(" ").filter(Boolean));
    const trigger = combo.element.querySelector<HTMLButtonElement>(".media-select-trigger")!;
    let signature = "";
    return {
        element: combo.element,
        get value() { return combo.value(); },
        setOptions(options: { id: string; name: string; disabled?: boolean }[], selected?: string) {
            const nextSignature = JSON.stringify(options);
            const current = combo.value();
            const ids = new Set(options.map(option => option.id));
            const nextValue = selected && ids.has(selected) ? selected : ids.has(current) ? current : undefined;
            if (nextSignature === signature && (nextValue === undefined || nextValue === current)) return;
            signature = nextSignature;
            combo.setOptions(options, nextValue);
        },
        set hidden(value: boolean) { combo.element.hidden = value; },
        set disabled(value: boolean) { trigger.disabled = value; },
    };
}

export function mountSpace(container: HTMLElement, action: SpaceAction, source: RoomPanelSource) {
    const stylesheet = make("link");
    stylesheet.rel = "stylesheet";
    stylesheet.href = new URL("space.css",import.meta.url).href;
    document.head.append(stylesheet);
    const definitions = new Map<number, SpaceAsset>();
    const ground = new Map<number, SpaceEditorState["materials"][number]>();
    const avatarMarkers = new Map<string, ReturnType<typeof spaceAvatar> & {hitFloor: number}>();
    const avatars = new AvatarPositions();
    const avatarMedia = new Map<string, RoomMedia>();
    let sceneFrame = 0;
    const cameraFloor = new FloorPosition();
    const avatarFloor = new FloorPosition();
    const floorChanging = () => cameraFloor.blocksInput || avatarFloor.blocksInput;
    window.addEventListener("driscord-media-state", event => {
        const detail = (event as CustomEvent<{connection?:string;tracks?:SpaceMediaSnapshot["tracks"];participants?:{identity:string;speaking?:boolean;screenSharing?:boolean;camera?:boolean;voice?:string}[]}>).detail;
        const participants = detail.participants ?? [];
        const monitorState = JSON.stringify([detail.connection,
            detail.tracks?.filter(track => track.source === "screen_share")
                .map(track => [track.identity, track.sid, (track.readyState ?? 0) >= 2]),
            participants.filter(participant => participant.screenSharing).map(participant => participant.identity).sort()]);
        if (monitorState !== monitorMediaState) {
            monitorMediaState = monitorState;
            scheduleMonitors();
        }
        // Audio-level events should only repaint the rings, never rebuild the room list.
        let changed = participants.length !== avatarMedia.size;
        for (const participant of participants) {
            const previous = avatarMedia.get(participant.identity);
            const screenSharing = participant.screenSharing === true;
            if (!previous || previous.screenSharing !== screenSharing ||
                previous.camera !== participant.camera || previous.voice !== participant.voice) changed = true;
        }
        avatarMedia.clear();
        for (const participant of participants)
            avatarMedia.set(participant.identity, { speaking: participant.speaking === true,
                screenSharing: participant.screenSharing === true, camera: participant.camera, voice: participant.voice });
        if (data && voiceChannel) {
            if (changed) renderConversations(data);
            else {
                conversationsUI.speaking(avatarMedia);
                for (const [id, marker] of avatarMarkers) marker.speaking(!!avatarMedia.get(id)?.speaking);
            }
        }
    });
    container.classList.add("rooms-space");
    const header = make("header", "space-header");
    const heading = make("h2");
    heading.textContent = "Пространство";
    const status = make("span", "space-status");
    function symbol(name: string) {
        const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
        const use = document.createElementNS(svg.namespaceURI!, "use");
        use.setAttribute("href", "#i-" + name);
        svg.append(use);
        return svg;
    }
    function iconButton(name: string, label: string) {
        const control = button("", label);
        control.setAttribute("aria-label", label);
        control.append(symbol(name));
        return control;
    }
    const turnLeft = iconButton("rotate-left", "Повернуть вид влево");
    const turnRight = iconButton("rotate-right", "Повернуть вид вправо");
    const wallLabels = ["Показывать все стены", "Показывать задние стены", "Показывать только нижнюю часть стен"];
    const wallToggle = iconButton("space", wallLabels[0]);
    const savedWallMode = Number(preferences.getItem("driscord-space-wall-mode") ?? 1);
    let wallMode = Number.isInteger(savedWallMode) && savedWallMode >= 0 && savedWallMode < wallLabels.length
        ? savedWallMode : 1;
    wallToggle.title = wallLabels[wallMode];
    wallToggle.setAttribute("aria-label", wallToggle.title);
    wallToggle.onclick = () => {
        wallMode = (wallMode + 1) % wallLabels.length;
        preferences.setItem("driscord-space-wall-mode", String(wallMode));
        wallToggle.title = wallLabels[wallMode];
        wallToggle.setAttribute("aria-label", wallToggle.title);
        action("space.wallMode", String(wallMode));
    };
    const compass = make("span", "space-direction");
    const direction = symbol("view-direction");
    compass.append(direction);
    const stop = button("Остановить");
    stop.onclick = () => action("space.stop");
    const cameraControls = make("div", "space-inline space-camera");
    cameraControls.append(turnLeft, compass, turnRight);
    const topFloor = make("div", "space-inline space-top-floor");
    const topSelect = spaceCombo("Этаж", "space-field", value => {
        viewedFloor = Number(value);
        action("space.edit.viewFloor", value);
        render();
    });
    const topDown = button("↓", "Предыдущий этаж");
    const topUp = button("↑", "Следующий этаж");
    topFloor.append("Этаж", topDown, topSelect.element, topUp);
    const edit = button("Изменить Пространство");
    const roomsToggle = button("Комнаты");
    const zoomOut = button("−", "Уменьшить масштаб");
    const zoomValue = button("100%", "Сбросить масштаб");
    zoomValue.onclick = () => setZoom(1);
    const zoomIn = button("+", "Увеличить масштаб");
    const refresh = button("Обновить");
    const scale = make("div", "space-inline space-zoom");
    scale.append(zoomOut, zoomValue, zoomIn);
    const title = make("div", "space-inline space-title");
    const back = iconButton("arrow-left", "Назад");
    back.classList.add("space-back");
    back.onclick = () => action("space.back");
    title.append(back, heading, status, refresh);
    const actions = make("div", "space-inline space-actions");
    actions.append(stop, edit, roomsToggle);
    topFloor.append(wallToggle);
    header.append(title, actions);

    let requestedPack = "";
    const pack = spaceCombo("Набор ресурсов", "space-field space-pack", value => {
        requestedPack = value;
        categories.fill(0);
        sectionTools.clear();
        catalogCategory = "";
        action("space.edit.pack", value);
    }, "Не выбрано");
    const styleSelect = spaceCombo("Стиль пространства", "space-field", value => action("space.edit.style", value));
    const toolbar = make("nav", "space-sections");
    const tabs = ["Объекты", "Пол", "Инструменты", "Карта", "Стены"] as const;
    const tabButtons = tabs.map((label, index) => {
        const element = iconButton(["space-objects", "space", "space-effects", "maximize", "space-walls"][index], label);
        const text = make("span");
        text.textContent = label;
        element.append(text);
        if (index === 2) {
            const short = make("span", "space-tools-short");
            short.textContent = "Кисти";
            text.className = "space-tools-full";
            element.append(short);
        }
        element.setAttribute("aria-pressed", String(index === 0));
        return element;
    });
    toolbar.append(tabButtons[0], tabButtons[1], tabButtons[4], tabButtons[2], tabButtons[3]);
    const history = make("div", "space-history");
    const undo = button("Отменить", "Отменить (Ctrl+Z)");
    const redo = button("Повторить", "Повторить (Ctrl+Y)");
    const save = button("Сохранить");
    const discard = button("Перезагрузить", "Отменить несохранённые изменения и перезагрузить планировку");
    const commit = make("div", "space-inline space-save");
    commit.append(save, discard);
    const labelToggle = make("label", "space-check");
    const labels = make("input");
    labels.type = "checkbox";
    labels.onchange = () => renderMonitorVideos();
    labelToggle.append(labels, symbol("check"), "Показывать подписи мониторов");
    const editStatus = make("span", "space-status");
    history.append(undo, redo, labelToggle, editStatus);

    const floorControls = make("div", "space-floor-controls");
    const floorLabel = make("span");
    floorLabel.textContent = "Этаж";
    const floorPrev = button("↓", "Предыдущий этаж");
    const floorSelect = spaceCombo("Этаж", "space-field", value => {
        viewedFloor = Number(value);
        action("space.edit.viewFloor", value);
        render();
    });
    const floorNext = button("↑", "Следующий этаж");
    const addAbove = button("Добавить выше");
    const addBelow = button("Добавить ниже");
    const removeFloor = button("Удалить этаж");
    floorControls.append(floorLabel, floorPrev, floorSelect.element, floorNext, addAbove, addBelow, removeFloor);

    const workspace = make("div", "space-workspace");
    const palette = make("aside", "space-palette");
    const paletteHeading = make("h3");
    const paletteItems = make("div", "space-palette-items");
    const styleHolder = make("div", "space-palette-items");
    const styleHeading = make("strong");
    styleHeading.textContent = "Стиль пространства";
    styleHolder.append(styleHeading, styleSelect.element);
    styleHolder.hidden = true;
    palette.append(paletteHeading, styleHolder, paletteItems);

    const view = make("div", "space-view");
    view.tabIndex = 0;
    view.setAttribute("role", "grid");
    view.setAttribute("aria-label", "Карта пространства");
    view.setAttribute("aria-description", "Перемещайте карту стрелками или перетаскивайте её средней кнопкой мыши.");
    const roomsHeading = make("div", "space-rooms-title");
    roomsHeading.textContent = "Комнаты";
    const roomPanel = make("aside", "space-room-panel");
    const roomTitle = make("h3");

    const roomSelect = spaceCombo("Комната", "space-field", value => action("space.edit.selectRoom", value));
    const roomName = make("input", "space-field");
    roomName.placeholder = "Название комнаты";
    roomName.maxLength = 128;
    const roomColor = make("div","space-room-colors");
    const colorPicker = make("div","server-color-palette space-color-picker");
    colorPicker.popover = "auto";
    const colorButtons = roomColors.map(color => {
        const swatch = button("", "Цвет комнаты %1".replace("%1",color));
        swatch.ariaLabel = swatch.title;
        swatch.style.backgroundColor = color;
        swatch.onclick = () => {
            roomDraftColor = color;
            trackRoomForm();
            renderRoomAppearance();
        };
        return swatch;
    });
    const extraColor = button("+","Задать цвет и непрозрачность комнаты");
    extraColor.ariaLabel = extraColor.title;
    extraColor.onclick = () => {
        if (colorPicker.matches(":popover-open")) return colorPicker.hidePopover();
        const original = { color:roomDraftColor, opacity:roomDraftOpacity, id:roomDraftId, tool:currentTool };
        let accepted = false;
        const alpha = make("input");
        alpha.type = "range";
        alpha.min = "0";
        alpha.max = "100";
        alpha.value = String(original.opacity);
        alpha.ariaLabel = "Непрозрачность заливки комнаты";
        const alphaRow = make("label","media-audio-range");
        const percent = make("span");
        alphaRow.append("Непрозрачность заливки", alpha, percent);
        const preview = (value:string) => {
            roomDraftColor = value;
            roomDraftOpacity = Number(alpha.value);
            trackRoomForm();
            alpha.style.setProperty("--media-range-progress",alpha.value+"%");
            percent.textContent = alpha.value+"%";
            renderRoomAppearance();
        };
        colorPicker.dataset.tool = original.tool;
        let picked:Hsv = fromHex(original.color);
        const title = make("div", "space-color-title");
        title.textContent = "Цвет комнаты";
        const controls = make("div", "space-color-controls");
        const triangle = roomTriangle((x, y, width, height) => {
            picked = roomColorAt(picked.hue, x, y, width, height);
            updatePicker();
        });
        const hue = make("input", "space-hue");
        hue.type = "range";
        hue.min = "0";
        hue.max = "1";
        hue.step = "0.001";
        hue.value = String(picked.hue);
        hue.ariaLabel = "Тон";
        controls.append(triangle.element, hue);
        const previewRect = make("div", "space-color-preview");
        const previewTint = make("div", "space-color-preview-tint");
        const previewText = make("span");
        previewRect.append(previewTint, previewText);
        const toolbar = make("div", "palette-actions");
        const save = button("Применить");
        const back = button("Отмена");
        save.classList.add("primary");
        toolbar.append(save, back);
        const updatePicker = () => {
            const color = toHex(picked);
            triangle.update(picked, color, toHex({hue:picked.hue, saturation:1, value:1}));
            hue.value = String(picked.hue);
            hue.style.setProperty("--hue", String(picked.hue * 360));
            previewTint.style.backgroundColor = color;
            previewTint.style.opacity = String(Number(alpha.value) / 100);
            previewText.textContent = color;
            preview(color);
        };
        triangle.element.onkeydown = event => {
            const step = 0.01;
            if (!["ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown"].includes(event.key)) return;
            event.preventDefault();
            if (event.key === "ArrowLeft") picked.saturation = Math.max(0, picked.saturation - step);
            if (event.key === "ArrowRight") picked.saturation = Math.min(1, picked.saturation + step);
            if (event.key === "ArrowDown") picked.value = Math.max(0, picked.value - step);
            if (event.key === "ArrowUp") picked.value = Math.min(1, picked.value + step);
            updatePicker();
        };
        hue.oninput = () => {
            picked.hue = Number(hue.value);
            updatePicker();
        };
        alpha.oninput = () => updatePicker();
        save.onclick = () => {
            accepted = true;
            colorPicker.hidePopover();
        };
        back.onclick = () => colorPicker.hidePopover();
        const position = () => {
            const scale = Number(document.documentElement.style.zoom) || 1;
            const rect = extraColor.getBoundingClientRect();
            const x = rect.left / scale - colorPicker.offsetWidth - 8;
            colorPicker.style.left = Math.max(8, Math.min(x, innerWidth / scale - colorPicker.offsetWidth - 8)) + "px";
            colorPicker.style.top = Math.max(8, Math.min(rect.bottom / scale, innerHeight / scale - colorPicker.offsetHeight - 8)) + "px";
        };
        const observer = new ResizeObserver(position);
        colorPicker.onbeforetoggle = event => {
            if ((event as ToggleEvent).newState !== "closed") return;
            triangle.disconnect();
            observer.disconnect();
            window.removeEventListener("resize", position);
            if (accepted || original.id !== roomDraftId) return;
            roomDraftColor = original.color;
            roomDraftOpacity = original.opacity;
            trackRoomForm();
            renderRoomAppearance();
        };
        colorPicker.replaceChildren(title, controls, alphaRow, previewRect, toolbar);
        colorPicker.tabIndex = -1;
        colorPicker.showPopover();
        updatePicker();
        position();
        observer.observe(colorPicker);
        observer.observe(document.documentElement);
        window.addEventListener("resize", position);
        colorPicker.focus({preventScroll:true});
    };
    roomColor.append(...colorButtons,extraColor,colorPicker);
    const roomVoiceLabel = make("label", "space-check");
    const roomVoice = make("input");
    roomVoice.type = "checkbox";
    roomVoiceLabel.append(roomVoice, symbol("check"), "Есть голосовой чат");
    const roomAdd = button("Добавить комнату");
    const roomRedraw = button("Изменить контур");
    const draftActions = make("div", "space-draft-actions");
    const roomUndo = button("Отменить последний угол");
    draftActions.append(roomUndo);
    draftActions.hidden = true;
    const roomFinish = button("Сохранить");
    const roomCancel = button("Отмена");
    const roomApply = button("Применить изменения");
    roomName.addEventListener("input", () => {
        roomDraftName = roomName.value;
        trackRoomForm();
        roomFinish.disabled = roomPoints.length < 3 || !roomDraftName.trim() || !canRooms();
    });
    roomVoice.addEventListener("change", () => { roomDraftVoice = roomVoice.checked; trackRoomForm(); });
    const roomDelete = button("Удалить комнату");
    const roomDeletionsSave = button("Подтвердить удаление");
    roomDelete.classList.add("danger");
    roomDeletionsSave.classList.add("danger");
    const outlineHelp = make("p", "space-help");
    outlineHelp.textContent = "Нажимайте на углы сетки на карте, чтобы очертить комнату, затем нажмите «Сохранить». Используйте «Отменить угол», чтобы скорректировать контур.";
    const roomHelp = make("p", "space-help");
    const roomMonitorLabels = make("label", "space-check");
    const roomLabels = make("input");
    roomLabels.type = "checkbox";
    roomLabels.onchange = () => {
        labels.checked = roomLabels.checked;
        renderMonitorVideos();
    };
    roomMonitorLabels.append(roomLabels, symbol("check"), "Показывать метки мониторов");
    const connectionsHeading = make("h4");
    connectionsHeading.textContent = "Подключения";
    const connectionsHelp = make("p", "space-help");
    connectionsHelp.textContent = "Направляйте активность или трансляции этой комнаты на мониторы в любом месте Пространства. При назначении монитора его прежнее подключение заменяется.";
    const connectionList = make("div", "space-connections");
    const connectionLabel = make("span", "space-help");
    connectionLabel.textContent = "Новое подключение";
    const connectionSource = spaceCombo("Источник нового подключения", "space-field", () => updateConnectionUsers());
    connectionSource.setOptions([
        {id: "any", name: "Любое видео"}, {id: "activity", name: "Активность"},
        {id: "user", name: "Трансляция пользователя"},
    ]);
    const connectionUser = spaceCombo("Трансляция пользователя", "space-field", () => updateConnectionUsers());
    const connectionAdd = button("Добавить подключение");
    connectionAdd.classList.add("primary", "compact");
    const connectionRow = make("div", "space-inline");
    connectionRow.append(connectionSource.element, connectionAdd);
    const connections = make("div", "space-room-connections");
    connections.append(connectionsHeading, roomMonitorLabels, connectionsHelp, connectionList,
        connectionLabel, connectionRow, connectionUser.element);
    const pendingDeletions = make("div", "space-pending-deletions");
    const outlineActions = make("div","space-inline space-outline-actions");
    outlineActions.append(roomFinish,roomCancel);
    roomAdd.classList.add("primary");
    roomFinish.classList.add("primary");
    roomApply.classList.add("primary");
    roomPanel.append(roomSelect.element, roomAdd, roomTitle, outlineHelp, roomName, roomColor, roomVoiceLabel,
        outlineActions, connections, roomApply, roomRedraw, roomDelete, roomHelp, pendingDeletions, roomDeletionsSave);
    const inspector=make("div","space-inspector");
    const canvas=make("div","space-canvas");
    const popupLayer = make("div", "space-avatar-popups");
    const popups = avatarPopups(popupLayer);
    const conversations=make("div","space-voice-rooms");
    const scroll = make("div", "space-inspector-scroll");
    scroll.append(floorControls, palette, roomPanel);
    inspector.append(pack.element, roomsHeading, scroll, commit);
    const togglePanel = iconButton("space-objects", "Свернуть или открыть инструменты");
    const hand = iconButton("move-object", "Перемещать карту");
    let panTool = false;
    function setPan(value: boolean) {
        panTool = value;
        hand.setAttribute("aria-pressed", String(value));
        view.classList.toggle("pan-tool", value);
    }
    hand.onclick = () => { finishStroke(); setPan(!panTool); renderPalette(); };
    togglePanel.onclick = () => {
        container.classList.toggle("tools-collapsed");
        togglePanel.setAttribute("aria-expanded", String(!container.classList.contains("tools-collapsed")));
    };
    history.append(hand, togglePanel);
    const resources = make("div", "space-resources");
    resources.hidden = true;
    const resourceMessage = make("span");
    const resourceErrors = new Map([
        ["Invalid Space resource stream.", "Некорректный поток ресурсов пространства."],
        ["Incomplete Space resource stream.", "Поток ресурсов пространства получен не полностью."],
        ["The Space resource batch is incomplete.", "Набор ресурсов пространства получен не полностью."],
        ["Unsupported Space resource format.", "Формат ресурсов пространства не поддерживается."],
        ["The server returned a different or unavailable Space resource pack.", "Сервер вернул другой или недоступный набор ресурсов пространства."],
    ]);
    resourceMessage.setAttribute("role", "status");
    const resourceSpinner = make("span", "space-resource-spinner");
    resourceSpinner.setAttribute("aria-hidden", "true");
    const retry = button("Повторить загрузку");
    retry.onclick = () => {
        if (editable() && canEdit() && !roomMode && (requestedPack || pack.value))
            action("space.edit.pack", requestedPack || pack.value);
        else action("space.refresh");
    };
    resources.append(resourceSpinner, resourceMessage, retry);
    resources.onpointerdown = event => event.stopPropagation();
    resources.onkeydown = event => event.stopPropagation();
    const mapViewport = spaceViewport(canvas, scheduleMonitors);
    view.append(mapViewport.element, topFloor, scale, cameraControls, conversations, draftActions, resources);
    const editorStatus = make("div", "space-edit-status");
    editorStatus.hidden = true;
    editorStatus.role = "status";
    function showEditorStatus(message: string) {
        editorStatus.hidden = !message;
        if (editorStatus.textContent !== message) editorStatus.textContent = message;
    }
    workspace.append(header, history, view, editorStatus);
    container.replaceChildren(toolbar, inspector, workspace);
    const tip = make("span", "space-tool-tip");
    tip.role = "tooltip";
    tip.hidden = true;
    container.append(tip);
    const hideTip = () => { tip.hidden = true; };
    inspector.addEventListener("focusin", event => {
        const tool = event.target as HTMLElement;
        if (!tool.matches(":is(.space-swatch,.space-sections button):focus-visible")) return;
        // The native title only appears on hover. Keep keyboard tips outside both scroll areas.
        tip.textContent = tool.title;
        tip.hidden = false;
        const rect = tool.getBoundingClientRect();
        const host = container.getBoundingClientRect();
        const factor = clientScale();
        const left = (rect.left + rect.width / 2 - host.left) / factor - tip.offsetWidth / 2;
        tip.style.left = Math.max(0, Math.min(container.clientWidth - tip.offsetWidth, left)) + "px";
        tip.style.top = Math.max(0, (rect.top - host.top) / factor - tip.offsetHeight - 4) + "px";
    });
    inspector.addEventListener("focusout", hideTip);
    inspector.addEventListener("scroll", hideTip, true);
    inspector.addEventListener("pointerdown", hideTip);

    let orientation=0,panX=0,panY=0;
    let drag:{x:number;y:number}|undefined;
    const moveCamera=()=>{
        canvas.style.transform="translate("+panX+"px,"+panY+"px) scale("+zoom+")";
        popupLayer.style.setProperty("--popup-scale", String(1 / zoom));
        scheduleMonitors();
    };
    const clientScale = () => Number(document.documentElement.style.zoom) || 1;
    view.onpointerdown=e=>{
        if(e.button!==1 && !(panTool && e.button===0 && mapViewport.element.contains(e.target as Node)))return;
        finishStroke();
        e.preventDefault();
        view.focus({preventScroll:true});
        view.setPointerCapture(e.pointerId);
        drag={x:e.clientX / clientScale()-panX,y:e.clientY / clientScale()-panY};
        view.classList.add("panning");
    };
    view.onpointermove = event => {
        if (drag) {
            panX=event.clientX / clientScale()-drag.x;
            panY=event.clientY / clientScale()-drag.y;
            moveCamera();
        }
        if (strokeTool() && activeTab !== 4 && !floorChanging()) {
            const map = editor()?.maps.find(entry => entry.floor === viewedFloor);
            const target = map && brushTarget(map,event);
            if (map && target) {
                const key = target.join(",");
                if (key !== brushCell) {
                    const cells = editor()?.pick({floor:map.floor, revision:data?.renderRevision ?? 0, kind:"brush",
                        column:target[0], row:target[1], size:brushSize, extend:currentTool === "paint"});
                    if (cells) previewBrush(canvas,map,cells,project);
                    brushCell = key;
                }
            } else clearBrush();
        }
        if (currentTool !== "drawRoom" || !roomMode) return;
        const map = editor()?.maps.find(entry => entry.floor === viewedFloor);
        if (!map) return;
        const target = roomVertex(map,event);
        if (target?.x === roomCursor?.x && target?.y === roomCursor?.y) return;
        roomCursor = target;
        drawCursor(map);
    };
    let brushCell: string | undefined;
    function clearBrush() {
        if (brushCell) canvas.querySelector(".space-brush-preview")?.remove();
        brushCell = undefined;
    }
    view.onpointerleave = () => {
        clearBrush();
        roomCursor = undefined;
        cursorLayer.replaceChildren();
    };
    view.onpointerup=view.onpointercancel=view.onlostpointercapture=()=>{
        drag=undefined;
        view.classList.remove("panning");
    };
    // SpaceEditor.historyFocusAllowed covers the palette and header as well as the map.
    container.addEventListener("keydown", event => {
        if (event.defaultPrevented || !(event.ctrlKey || event.metaKey) || event.altKey ||
            !data || !editorControls(data).history ||
            (event.target as Element).closest("input:not([type=checkbox]),textarea,select,[contenteditable=true]")) return;
        const key = event.key.toLowerCase();
        const z = key === "z" || event.code === "KeyZ";
        const y = key === "y" || event.code === "KeyY";
        if (!z && !y) return;
        event.preventDefault();
        finishStroke();
        action(y || event.shiftKey ? "space.edit.redo" : "space.edit.undo");
    });
    view.onkeydown=e=>{
        if (!e.key.startsWith("Arrow") ||
            (e.target as Element).closest("input,textarea,select,[contenteditable=true]")) return;
        finishStroke();
        e.preventDefault();
        const step = e.shiftKey ? 96 : 32;
        panX += e.key === "ArrowLeft" ? step : e.key === "ArrowRight" ? -step : 0;
        panY += e.key === "ArrowUp" ? step : e.key === "ArrowDown" ? -step : 0;
        moveCamera();
    };

    let data: SpaceState | undefined;
    let activeTab = 0;
    let viewedFloor = 0;
    const floorLayers = new Map<number, {
        layer: HTMLElement; map: SpaceMap; sprites: ReturnType<typeof spriteLayer>;
    }>();
    let heartbeat: number | undefined, movement: number | undefined;
    let voiceChannel = "";
    let joinTarget: number | undefined;
    let lastRoom: number | undefined;
    let followDefault = false;
    let zoom = 1;
    let currentTool = "select";
    let heightTool = "raise";
    let selectedAsset = 0;
    let selectedObjectId = 0;
    const sectionTools = new Map<number, {tool: string; asset: number}>();
    let brushSize = 1, level = 0, touchObjects = false;
    let brushStyle = "~", styleFloor = true, styleWalls = true, styleObjects = true;
    const styleOptions = (inherit = true) => {
        const names: Record<string, string> = { clay: "Глина", paper: "Бумага", mosaic: "Мозаика", voxel: "Воксели", neon: "Неон" };
        if (inherit && !editor()?.canEditStyles) return [];
        const options = (editor()?.styles ?? []).map(id => ({id, name: names[id] ?? id}));
        if (inherit && options.length) options.unshift({id: "~", name: "Как в пространстве"});
        return options;
    };
    const categories = [0, 0, 0];
    let wallFinish = "wall-plaster", paintBoth = true;
    type Vertex = {x:number; y:number; floor:number};
    let roomPoints: Vertex[] = [];
    let roomCursor: Vertex | undefined;
    const svgNS = "http://www.w3.org/2000/svg";
    const cursorLayer = document.createElementNS(svgNS,"g");
    let roomGrid:RoomGrid|undefined;
    const outline=()=>roomPoints.length ? [roomPoints[0].floor,...roomPoints.map(p=>p.x+","+p.y)].join(";") : "";
    let roomMode = false;
    let pendingRoomSelection = 0;
    let redrawingRoom = 0;
    let roomDraftId = -1;
    let roomDraftName = "";
    let roomDraftColor = "#5865F2";
    let roomDraftVoice = false;
    let roomDraftOpacity = 20;
    let monitorMediaState = "";
    let pendingMonitor: MonitorSource | undefined;
    let activityChannel = "";

    const editor = () => data?.editor;
    const canEdit = () => editor()?.canEdit === true;
    const canRooms = () => editor()?.canManageRooms === true;
    const editable = () => editor()?.enabled === true;
    const sendCell = (name: string, cell: { x: number; y: number; floor: number }) =>
        action(name, "", `${cell.x},${cell.y},${cell.floor}`);

    function cancelMonitor() {
        if (pendingMonitor && joinTarget === pendingMonitor.room) joinTarget = undefined;
        pendingMonitor = undefined;
    }

    // Session::openPendingMonitor waits for the selected room and its publisher.
    // The local avatar can be in a different room while using the global call.
    function showPendingMonitor(live?: SpaceMediaSnapshot) {
        const monitor = pendingMonitor;
        if (!monitor || monitor.channel !== voiceChannel) return;
        if (monitor.activity) {
            if (activityChannel !== monitor.channel) return;
            pendingMonitor = undefined;
            action("space.monitor.open", String(monitor.monitor));
        } else if (live?.connected && live.participants.some(person => person.identity === monitor.user && person.screenSharing)) {
            pendingMonitor = undefined;
            source.broadcast(monitor.user);
        }
    }

    function openSpaceMonitor(monitor: MonitorSource) {
        const room = data?.rooms.find(item => item.id === monitor.room && item.voiceChannel === monitor.channel);
        if (!room) return;
        cancelMonitor();
        pendingMonitor = monitor;
        if (voiceChannel !== monitor.channel) requestRoom(room, true);
        else showPendingMonitor((window as Window & { driscordMedia?: SpaceBrowserMedia }).driscordMedia?.snapshot());
    }

    // SpaceMonitor.qml shares one preview per source across monitor surfaces. A
    // detached preview never joins voice or changes the participant's watch state.
    let assignments:MonitorSource[]=[];
    let nextPreview=0;
    type Lease={request:string; identity:string; deadline:number; stream?:MediaProvider|null; media?:SpaceBrowserMedia;
        activity?:string; frame?:string; producer:number};
    const producerTimeout = 5000;
    const leases=new Map<string,Lease>();
    let poll:number|undefined;
    function dropLease(key:string,lease:Lease) {
        if (lease.activity) {
            lease.media?.stopActivityPreview(lease.request);
            if (lease.frame) URL.revokeObjectURL(lease.frame);
        } else lease.media?.stopDetachedScreenPreview(lease.request);
        leases.delete(key);
    }
    function checkStreams() {
        let changed=false;
        for (const [key,lease] of leases) {
            const stream=lease.activity ? undefined : lease.media?.screenPreviewElement(lease.identity,lease.request)?.srcObject;
            if (stream!==lease.stream) {
                lease.stream=stream;
                changed=true;
            }
            if (!stream && performance.now()>lease.deadline) {
                // Keep the expired activity lease until the visible monitor selects the next producer.
                if (!lease.activity) dropLease(key,lease);
                changed=true;
            }
        }
        if(changed) renderMonitorVideos();
        if (!leases.size) {clearInterval(poll);poll=undefined;}
    }
    function previewLease(source:MonitorSource,key:string) {
        const lease=leases.get(key);
        if (lease && (!lease.activity || performance.now() < lease.deadline)) return lease;
        const producers = source.producers?.length ? source.producers : [source.user];
        const producer = lease ? (lease.producer + 1) % producers.length : 0;
        if (lease) dropLease(key,lease);
        const identity = producers[producer];
        const request=identity+":monitor:"+(++nextPreview);
        const fresh:Lease={request,identity,producer,activity:source.activity,
            deadline:performance.now()+(source.activity ? producerTimeout : 30000)};
        leases.set(key,fresh);
        poll??=window.setInterval(checkStreams,350);
        if(source.activity && source.channel===voiceChannel) void monitorAccess({request,peer:""});
        else action("space.monitor.preview",String(source.monitor),request);
        return fresh;
    }
    async function monitorAccess(access:{request:string;peer:string;token?:string}) {
        if(access.token==="") return;
        const entry=[...leases.entries()].find(([,lease])=>lease.request===access.request);
        if(!entry) return;
        const [key,lease]=entry;
        try {
            const ui=await loadVoice();
            await ui.prepareVoice();
            if(leases.get(key)!==lease) return;
            lease.media=(window as Window & {driscordMedia?:SpaceBrowserMedia}).driscordMedia;
            if (lease.activity) {
                await lease.media?.startActivityPreview(lease.request,
                    {identity:lease.identity,activity:lease.activity,token:access.token},jpeg=>{
                        if(leases.get(key)!==lease) return;
                        if(lease.frame) URL.revokeObjectURL(lease.frame);
                        lease.frame=URL.createObjectURL(jpeg);
                        lease.deadline=performance.now()+producerTimeout;
                        for(const target of view.querySelectorAll<HTMLImageElement>(".space-monitor-mark img"))
                            if(target.dataset.preview===lease.request)target.src=lease.frame;
                    });
            } else if (access.token) {
                await lease.media?.startDetachedScreenPreview(lease.request,{identity:lease.identity, peer:access.peer,token:access.token});
                if (leases.get(key) === lease) checkStreams();
            }
        } catch { /* Retry only if the monitor is still visible at the next deadline. */ }
    }
    let pendingFrame=0;
    function scheduleMonitors() {
        if (!pendingFrame && data && assignments.length)
            pendingFrame=requestAnimationFrame(()=>{pendingFrame=0;renderMonitorVideos();});
    }
    new ResizeObserver(scheduleMonitors).observe(view);
    document.addEventListener("visibilitychange",scheduleMonitors);
    view.addEventListener("scroll",scheduleMonitors);
    const videos = monitorVideos(scheduleMonitors);
    function stopMonitors() {
        videos.finish();
        (window as Window & {driscordMedia?:SpaceBrowserMedia}).driscordMedia?.setMonitorScreens(new Set());
        for (const [key, lease] of leases) dropLease(key, lease);
        clearInterval(poll);
        poll = undefined;
    }
    const monitorPaints: (() => void)[] = [];
    function clearMonitorPaints() {
        for (const dispose of monitorPaints) dispose();
        monitorPaints.length = 0;
    }
    const renderMonitorVideos = () => {
        clearMonitorPaints();
        const playback = preferences.getItem("driscord-space-monitor") !== "false";
        view.querySelectorAll(".space-monitor-mark").forEach(element => element.remove());
        const editorState = editor();
        const viewport=view.getBoundingClientRect();
        const previews=new Set<string>();
        const media = (window as Window & { driscordMedia?: SpaceBrowserMedia }).driscordMedia;
        const live = media?.snapshot();
        showPendingMonitor(live);
        const wanted = new Set<string>();

        for (const monitor of editorState?.objects.filter(object => object.monitor && floorLayers.has(object.floor)) ?? []) {
            if (monitor.x === undefined || monitor.y === undefined) continue;
            const floor = floorLayers.get(monitor.floor);
            if (!floor) continue;
            const {layer,sprites} = floor;
            const casing = monitor.casing;
            const surfaces = casing ? (casing.front ? [normalizedQuad(casing.quad,casing.width,casing.height)] : [])
                : (monitor.monitorSurfaces ?? []).filter(quad => quad.length === 4);
            const front = surfaces.length > 0;
            const route=assignments.find(s=>s.monitor===monitor.id && s.floor===monitor.floor);
            const joined=route && voiceChannel===route.channel && live?.connected && live.participants.some(p=>p.identity===route.user && p.screenSharing);
            const identity=route?.user;
            const mark = make("span", "space-object-mark space-monitor-mark");
            mark.style.setProperty("--lift",String((monitor.height||0)*2)+"px");
            sprites.paint(mark, monitor);
            const renderScale = zoom * devicePixelRatio;
            const present = (media:HTMLVideoElement|HTMLImageElement) => {
                const dispose = paintMonitor(mark, media, surfaces, renderScale, monitor.screenMasks);
                if (dispose) monitorPaints.push(dispose);
            };
            mark.style.backgroundColor = "transparent";
            if (monitor.floor === viewedFloor) bindObject(mark, monitor);
            const activity = route?.activity;
            layer.append(mark);
            const removeCasing = paintMonitorCasing(mark, monitor, surfaces, playback, renderScale);
            if (removeCasing) monitorPaints.push(removeCasing);
            const bounds=mark.getBoundingClientRect();
            const visible=!document.hidden && !container.hidden && !editable() && viewport.width>0 && viewport.height>0 &&
                bounds.right>=viewport.left && bounds.left<=viewport.right && bounds.bottom>=viewport.top && bounds.top<=viewport.bottom;
            let activate: (() => void) | undefined;
            if (front && monitor.floor === viewedFloor && !editable() && route && (activity || identity)) {
                const open = () => openSpaceMonitor(route);
                if (activity) mark.title += ". Открыть активность";
                mark.setAttribute("role", "button");
                mark.tabIndex = 0;
                activate = open;
                mark.onkeydown = event => {
                    if (event.key === "Enter" || event.key === " ") {
                        event.preventDefault();
                        event.stopPropagation();
                        open();
                    }
                };
            }
            if (visible && activate) {
                monitorPaints.push(monitorTargets(mark, surfaces,
                    async (event, target) => {
                        const {clientX:x, clientY:y} = event;
                        if (wallOccludes(event, layer, Number(target.style.zIndex))) return;
                        const hit = editor()?.pick({...locationAt(floor.map, event), kind:"occlusion", z:Number(target.style.zIndex)});
                        if (await occluded(hit, opaqueGroundPixel, () => spritesOcclude(x,y,target,monitor.floor,sprites.hits(x,y)))) return;
                        if (target.isConnected && !floorChanging() && !editable()) activate?.();
                    }, monitor.screenMasks));
            }
            if (front && route && activity && visible && playback) {
                const key=JSON.stringify([route.channel,route.room,identity,activity,route.producers,voiceChannel===route.channel]);
                previews.add(key);
                const lease=previewLease(route,key);
                const image=make("img");
                image.alt="";
                image.dataset.preview=lease.request;
                if(lease.frame)image.src=lease.frame;
                present(image);
            } else if (!activity && identity && route && !editable() && front && playback && visible) {
                const local = identity === source.selfId();
                if (joined && !local) wanted.add(identity);
                const video = videos.select(monitor.id, joined ? media?.monitorStream(identity) : null, () => {
                    if (local) return;
                    const key = [route.channel,route.room,identity].join(":");
                    previews.add(key);
                    return previewLease(route,key).stream;
                });
                if (video) present(video);
                else if (joined) mark.setAttribute("aria-label", "Подключение…");
            }
            if (labels.checked && editable() && bounds.right > viewport.left &&
                bounds.left < viewport.right && bounds.bottom > viewport.top && bounds.top < viewport.bottom) {
                const detail = editorState?.monitorDetails.find(item => item.id === monitor.id);
                const connection = editorState?.connections.find(item => item.monitors.includes(monitor.id));
                const room = connection ? data?.rooms.find(item => item.id === connection.room) : undefined;
                const user = connection?.source === "user" ? source.member(connection.userId) : undefined;
                const userName = user?.name || user?.username || "Пользователь №%1".replace("%1", connection?.userId ?? "");
                const sourceName = connection?.source === "user" ? "Трансляция пользователя %1".replace("%1", () => userName)
                    : connection?.source === "activity" ? "Активность" : "Любое видео";
                const assignedToSelection = editorState?.connections.some(item =>
                    item.room === editorState.selectedRoom && item.monitors.includes(monitor.id));
                monitorLabel(mark, bounds, viewport, zoom * clientScale(), {
                    monitorId: monitor.id,
                    name: monitorName(monitor.id, detail?.desktop),
                    room: room?.name ?? "",
                    assignment: connection ? "%1 - подключение №%2".replace("%2", String(connection.id))
                        .replace("%1", () => sourceName) : "",
                    opacity: editorState?.selectedRoom && !assignedToSelection ? .4 : 1,
                    selected: monitor.selected === true,
                });
            }
        }

        videos.finish();
        for (const [key,lease] of leases) if (!previews.has(key)) dropLease(key,lease);
        media?.setMonitorScreens(wanted);
    };

    const chooseTool = (tool: string) => {
        finishStroke();
        setPan(false);
        currentTool = tool;
        action("space.edit.tool", "", tool);
        renderPalette();
    };
    function help(message: string) {
        const label = make("p", "space-help");
        label.textContent = message;
        paletteItems.append(label);
    }
    function checkField(label: string, value: boolean, update: (value: boolean) => void) {
        const field = make("label", "space-option");
        const check = make("input");
        check.type = "checkbox";
        check.checked = value;
        check.onchange = () => update(check.checked);
        field.classList.add("space-check");
        if (activeTab === 3 || activeTab === 4) {
            field.classList.remove("space-option");
            field.append(check, symbol("check"), label);
        } else field.append(label, check, symbol("check"));
        paletteItems.append(field);
    }
    function spinField(label: string, value: number, min: number, max: number, update: (value: number) => void) {
        const field = make("div", "space-option");
        field.append(label, toolSpin(label, value, min, max, update));
        paletteItems.append(field);
    }
    function category(label: string, names: string[], selectTool?: (index: number) => string) {
        if (categories[activeTab] >= names.length) categories[activeTab] = 0;
        const index = categories[activeTab];
        const select = comboBox(label, String(index), names.map((name, id) => ({id: String(id), name})), value => {
            categories[activeTab] = Number(value);
            if (selectTool && Number(value)) chooseTool(selectTool(Number(value)));
            else renderPalette();
            paletteItems.querySelector<HTMLButtonElement>(".space-category .media-select-trigger")?.focus({preventScroll: true});
        });
        select.element.classList.add("space-category");
        paletteItems.append(select.element);
        return index;
    }
    function entries<T extends SpaceCatalogItem>(items: T[], label: string, all: string) {
        const choices = items.filter(item => !pack.value || item.pack === pack.value);
        const kinds = new Map(choices.map(item => [item.category, item.categoryName]));
        const index = category(label, [all, ...kinds.values()]);
        const selected = [...kinds.keys()][index - 1];
        return index === 0 ? choices : choices.filter(item => item.category === selected);
    }
    let catalogQuery = "", catalogCategory = "", catalogOpen = false;
    const searchObjects = make("input", "space-catalog-search");
    searchObjects.type = "search";
    searchObjects.placeholder = "Найти предмет";
    searchObjects.ariaLabel = searchObjects.placeholder;
    searchObjects.oninput = () => {
        catalogCategory = "";
        catalogQuery = searchObjects.value.trim().toLocaleLowerCase();
        renderPalette();
        searchObjects.focus({preventScroll:true});
    };
    function catalogItems() {
        const choices = [...definitions.values()].filter(item =>
            (item.placement === "floor" || item.placement === "wall") &&
            (!pack.value || item.pack === pack.value) && item.name.toLocaleLowerCase().includes(catalogQuery));
        const rows = [{id:"", name:"Все объекты", parent:"", items:choices}];
        const names:Record<string,string> = {openings:"Двери и окна", "wall-decor":"Настенный декор", furniture:"Мебель", decoration:"Декор", electronics:"Техника"};
        const groups = new Map<string,SpaceAsset[]>();
        for (const item of choices) {
            const id = item.group ?? item.category;
            if (!groups.has(id)) groups.set(id, []);
            groups.get(id)!.push(item);
        }
        for (const [id,items] of groups) {
            const name = names[id] ?? items[0].categoryName;
            rows.push({id,name,parent:"",items});
            if (id === "wall-decor" || id === "openings") continue;
            const children = new Map(items.map(item => [item.category,item.categoryName]));
            for (const [key,label] of children) if (key !== id) {
                rows.push({id:id + "/" + key,name:label,parent:name,items:items.filter(i => i.category === key)});
            }
        }
        const selected = rows.find(row => row.id === catalogCategory) ?? rows[0];
        const path = button([selected.parent,selected.name].filter(Boolean).join(" > ") + "  >");
        path.classList.add("space-category-path");
        path.setAttribute("aria-expanded",String(catalogOpen));
        path.onclick = () => { catalogOpen = !catalogOpen; renderPalette(); };
        paletteItems.append(searchObjects,path);
        if (!catalogOpen) {
            if (!choices.length) help("Предметы не найдены");
            return selected.items;
        }
        for (const row of rows) {
            const branch = button("");
            branch.classList.add("space-catalog-branch");
            branch.classList.toggle("child", !!row.parent);
            branch.setAttribute("aria-pressed",String(row === selected));
            const title = make("span");
            title.textContent = row.name;
            const count = make("small");
            count.textContent = String(row.items.length);
            branch.append(...row.items.slice(0,2).map(item => objectPreview(item.asset)),title,count);
            branch.onclick = () => { catalogCategory = row.id; catalogOpen = false; renderPalette(); };
            paletteItems.append(branch);
        }
    }

    function objectPreview(asset: number) {
        const preview = make("span", "space-preview");
        preview.style.backgroundImage = texture(definitions.get(asset)?.preview);
        return preview;
    }
    function swatch(grid: HTMLElement, name: string, preview: Element, selected: boolean, activate: () => void) {
        const item = button("", name);
        item.classList.add("space-swatch");
        item.setAttribute("aria-label", name);
        item.setAttribute("aria-pressed", String(selected));
        const text = make("span");
        text.textContent = name;
        item.append(preview, text);
        item.disabled = !canEdit() || !editable();
        item.onclick = activate;
        grid.append(item);
    }
    const cards = objectInspector(container, action, id => {
        if (id !== selectedObjectId) action("space.edit.selectObject", String(id));
        selectedObjectId = id;
        chooseTool("moveObject");
    }, iconButton, texture, symbol, styleOptions);
    const renderObjectTools = () => {
        const selected = editor()?.selectedObject ?? null;
        const tools = make("div", "space-object-tools");
        const select = iconButton("select-object", "Выбрать объект");
        const remove = iconButton("trash", "Удалить объекты");
        select.setAttribute("aria-pressed", String(currentTool === "selectObject" || currentTool === "select"));
        remove.setAttribute("aria-pressed", String(currentTool === "deleteObject"));
        select.onclick = () => chooseTool("selectObject");
        remove.onclick = () => {
            selectedObjectId = 0;
            chooseTool("deleteObject");
        };
        tools.append(select, remove);
        paletteItems.append(tools);
        cards.render(paletteItems, selected, currentTool);
        if (!selected) {
            help(currentTool === "deleteObject" ? "Нажмите на объект, чтобы удалить его."
                : "Выберите или разместите объект, чтобы изменить его свойства.");
        }
    };
    function renderFloorTools(grid: HTMLElement) {
        const map = editor()?.maps.find(entry => entry.floor === viewedFloor);
        paletteHeading.textContent = map ? `Пол   ${map.width} × ${map.height}` : "Пол";
        const modes = make("div", "space-inline space-floor-modes");
        for (const [label,tool] of [["Материал","paint"],["Стереть","erase"]]) {
            const mode = button(label);
            mode.setAttribute("aria-pressed", String(currentTool === tool));
            mode.onclick = () => chooseTool(tool);
            modes.append(mode);
        }
        paletteItems.append(modes);
        const materials = entries([...ground.values()], "Категория земли", "Все материалы");
        materials.forEach(({name, id, preview: image}) => {
            const preview = make("span", "space-preview");
            preview.style.backgroundImage = texture(image);
            swatch(grid, name, preview, currentTool === "paint" && selectedAsset === id, () => {
                selectedAsset = id;
                chooseTool("paint");
            });
        });
        paletteItems.append(grid);
    }
    function renderBrushTools(grid: HTMLElement) {
        paletteHeading.textContent = "Инструменты";
        const style = currentTool === "style";
        if (!style) heightTool = currentTool;
        const stylesAvailable = editor()?.canEditStyles;
        if (categories[2]) categories[2] = style ? 2 : 1;
        const filter = stylesAvailable ? category("Категория инструментов", ["Все инструменты", "Высота", "Стиль"],
            index => index === 1 ? heightTool : "style") : 1;
        if (filter !== 2) {
            const brushes = [["raise", "Поднять", "↑"], ["lower", "Опустить", "↓"], ["level", "Задать уровень", "="]];
            if (filter === 0) {
                brushes.push(["style", "Стиль", "✦"]);
                grid.classList.add("space-all-tools");
            }
            for (const [tool, label, glyph] of brushes) {
                const preview = make("span", "space-preview");
                preview.textContent = glyph;
                swatch(grid, label, preview, currentTool === tool, () => chooseTool(tool));
            }
            paletteItems.append(grid);
        }
        if (style) {
            const picker = spaceCombo("Стиль отрисовки", "space-field", value => brushStyle = value);
            picker.setOptions(styleOptions(), brushStyle);
            paletteItems.append(picker.element);
        }
    }
    function renderGroundTools(grid: HTMLElement) {
        paletteHeading.hidden = false;
        if (activeTab === 1) renderFloorTools(grid);
        else renderBrushTools(grid);
        spinField("Размер кисти", brushSize, 1, 8, n => brushSize = n);
        if (currentTool === "style") {
            checkField("Пол", styleFloor, checked => styleFloor = checked);
            checkField("Стены", styleWalls, checked => styleWalls = checked);
            checkField("Объекты", styleObjects, checked => styleObjects = checked);
            return;
        }
        checkField("Редактировать под мебелью", touchObjects, checked => touchObjects = checked);
        if (activeTab === 1) help("Рисуйте за краем, чтобы продолжить пол. Пустые края убираются после стирания.");
        else help("Кисть высоты меняет всю опору затронутой мебели целиком. Недопустимые изменения пропускаются.");
        if (currentTool === "level") spinField("Целевой уровень", level, -4, 4, n => level = n);
    }
    function project(map:SpaceMap,x:number,y:number) {
        const dx=x-map.originX-map.width/2, dy=y-map.originY-map.height/2;
        const [xx,xy,yx,yy] = editor()!.basis;
        const top = dx*xy + dy*yy;
        return {x:dx*xx + dy*yx, y:top, depth:100000+Math.round(top/16*1000)};
    }
    function locationAt(map:SpaceMap,event:MouseEvent) {
        const layer = floorLayers.get(map.floor)?.layer ?? canvas;
        const point = scenePoint(event, layer, project(map,0,0), zoom * clientScale());
        return {...point, floor:map.floor, revision:data?.renderRevision ?? 0};
    }
    function roomVertex(map:SpaceMap,event:MouseEvent) {
        return editor()?.pick({...locationAt(map,event), kind:"vertex", corners:roomPoints});
    }

    function gridSegment(map:SpaceMap,first:Vertex,last:Vertex) {
        const a = project(map,first.x,first.y), b = project(map,last.x,last.y);
        const points = editor()!.roomSegment(a.x,a.y,b.x,b.y);
        let path = "";
        for (let i=0; i<points.length; i+=2) path += (i ? "L" : "M") + points[i] + "," + points[i+1];
        return path;
    }

    function outlinePath(parent:SVGElement, d:string, opacity=1, filled=false) {
        if (!d) return;
        const path = document.createElementNS(svgNS,"path");
        path.setAttribute("d",d);
        path.setAttribute("opacity",String(opacity));
        path.setAttribute("stroke",filled ? "none" : roomDraftColor);
        path.setAttribute("stroke-width","2");
        path.setAttribute("stroke-linecap","square");
        path.setAttribute("fill",filled ? roomDraftColor : "none");
        parent.append(path);
    }

    function outlineDot(parent:SVGElement,map:SpaceMap,vertex:Vertex,radius:number,ring=false) {
        const p = project(map,vertex.x,vertex.y);
        const circle = document.createElementNS(svgNS,"circle");
        circle.setAttribute("cx",String(p.x));
        circle.setAttribute("cy",String(p.y));
        circle.setAttribute("r",String(radius));
        circle.setAttribute("fill",ring ? "none" : roomDraftColor);
        if (ring) {
            circle.setAttribute("stroke",roomDraftColor);
            circle.setAttribute("stroke-width","2");
        }
        parent.append(circle);
    }

    function drawCursor(map:SpaceMap) {
        cursorLayer.replaceChildren();
        if (!roomCursor || roomCursor.floor !== viewedFloor) return;
        const previous = roomPoints.at(-1);
        if (previous) outlinePath(cursorLayer,gridSegment(map,previous,roomCursor),.6);
        outlineDot(cursorLayer,map,roomCursor,7,true);
    }

    function drawOutline() {
        canvas.querySelector(".space-outline")?.remove();
        if (currentTool !== "drawRoom" || !roomMode || !editable()) {
            roomCursor = undefined;
            return;
        }
        const map = editor()?.maps.find(entry => entry.floor === viewedFloor);
        if (!map) return;
        const svg = document.createElementNS(svgNS,"svg");
        svg.classList.add("space-outline");
        if (roomGrid && roomGrid.outline === outline()) {
            const {cells, edges} = roomGrid;
            const elevation = (x:number,y:number) =>
                (map.tiles[(y-map.originY)*map.width+x-map.originX]?.elevation ?? 0)*8;
            const point = (x:number,y:number,h:number) => {
                const p = project(map,x,y);
                return p.x + "," + (p.y-h);
            };
            let tiles = "", border = "";
            for (let i=0; i<cells.length; i+=2) {
                const x = cells[i], y = cells[i+1], h = elevation(x,y);
                tiles += "M"+point(x,y,h)+"L"+point(x+1,y,h)+"L"+point(x+1,y+1,h)+"L"+point(x,y+1,h)+"Z";
            }
            for (let i=0; i<edges.length; i+=4) {
                const ax=edges[i], ay=edges[i+1], bx=edges[i+2], by=edges[i+3];
                // Edges wind clockwise. Sample the tile on the inside of the edge.
                const h=elevation(Math.min(ax,bx)-Number(ay<by),Math.min(ay,by)-Number(ax>bx));
                border += "M"+point(ax,ay,h)+"L"+point(bx,by,h);
            }
            outlinePath(svg,tiles,roomDraftOpacity/100,true);
            outlinePath(svg,border);
        } else if (roomPoints.length === 2) {
            outlinePath(svg,gridSegment(map,roomPoints[0],roomPoints[1]));
        }
        roomPoints.forEach((point,index) => outlineDot(svg,map,point,index ? 4 : 6));
        drawCursor(map);
        svg.append(cursorLayer);
        canvas.append(svg);
    }

    // A vertex belongs to the projected grid, including the outer edge
    // and inactive ground. It does not have to hit a visible tile.
    mapViewport.element.addEventListener("click", event => {
        if (!roomMode || currentTool !== "drawRoom" || floorChanging() || !editable() || !canRooms() ||
            !resources.hidden || data?.phase !== "ready") return;
        const map = editor()?.maps.find(entry => entry.floor === viewedFloor);
        if (!map) return;
        const vertex = roomVertex(map, event);
        if (!vertex) return showEditorStatus("Выберите клетку внутри пространства.");
        const next = vertex.action;
        if (next === "close") return showEditorStatus("Контур комнаты готов. Нажмите «Сохранить» в форме комнаты.");
        if (next === "append") {
            roomPoints.push(vertex);
            updateOutline();
        }
    });

    function updateOutline() {
        roomGrid = undefined;
        showEditorStatus(`Углов: ${roomPoints.length} - нажмите «Сохранить» или «Отмена» в форме комнаты.`);
        renderRooms();
        if (roomPoints.length >= 3) action("space.edit.roomGrid","",outline());
    }

    function renderLayoutTools() {
        const map = editor()?.maps.find(entry => entry.floor === viewedFloor);
        if (!map) return;
        const state = editor()!;
        if (state.styles?.length) {
            styleHeading.textContent = "Стиль пространства";
            styleSelect.setOptions(styleOptions(false), state.style);
            styleHolder.hidden = false;
            help("При сохранении ресурсы выбранного стиля загрузятся перед показом нового плана.");
        }
        const spawn = button("Установить точку появления");
        spawn.classList.add("space-spawn");
        spawn.setAttribute("aria-pressed", String(currentTool === "spawn"));
        spawn.onclick = () => chooseTool("spawn");
        const heading = make("strong");
        heading.textContent = `Размер этажа  ${map.width} × ${map.height}`;
        const paint = button("Рисовать пол");
        paint.onclick = () => tabButtons[1].click();
        paletteItems.append(spawn, heading, paint);
    }
    const renderPalette = () => {
        mapViewport.element.classList.toggle("painting", panTool || !!strokeTool());
        mapViewport.element.classList.toggle("crosshair", editable() &&
            (!!strokeTool() || currentTool === "mount" || currentTool === "drawRoom"));
        palette.dataset.section = ["objects", "blocks", "effects", "layout", "walls"][activeTab];
        if (!roomMode) showEditorStatus("");
        canvas.inert = !resources.hidden;
        const oldScroll = paletteItems.querySelector(".space-swatches")?.scrollTop ?? 0;
        const focused = document.activeElement;
        const restoreFocus = focused instanceof HTMLElement && paletteItems.contains(focused);
        paletteItems.replaceChildren();
        if (!editable() || !canEdit() || roomMode || editor()?.resourcesBusy ||
            activeTab !== 0) cards.close();
        styleHolder.hidden = activeTab !== 3 || !(editor()?.styles?.length);
        paletteHeading.hidden = activeTab !== 0 && activeTab !== 4;
        floorControls.hidden = activeTab !== 3 || roomMode;
        if (!editable() || roomMode || editor()?.resourcesBusy) return;
        const grid = make("div", "space-swatches");
        if (activeTab === 0) {
            paletteHeading.textContent = "Каталог";
            const objects = catalogItems();
            if (!objects) return;
            objects.forEach(({name, asset: id, placement}) => {
                const tool = placement === "wall" ? "mount" : "place";
                swatch(grid, name, objectPreview(id), currentTool === tool && selectedAsset === id, () => {
                    selectedObjectId = 0;
                    selectedAsset = id;
                    chooseTool(tool);
                });
            });
            grid.classList.add("space-object-grid");
            paletteItems.append(grid);
            renderObjectTools();
        } else if (activeTab === 1 || activeTab === 2) {
            renderGroundTools(grid);
        } else if (activeTab === 3) {
            renderLayoutTools();
        } else {
            renderWallTools();
        }
        grid.scrollTop = oldScroll;
        if (restoreFocus && !container.contains(document.activeElement)) {
            const label = focused.ariaLabel ?? focused.title;
            const replacement = label && Array.from(paletteItems.querySelectorAll("button"))
                .find(button => (button.ariaLabel ?? button.title) === label);
            (replacement || tabButtons[activeTab]).focus({preventScroll: true});
        }
    };

    function renderWallTools() {
        paletteHeading.textContent = "Стены";
        const buttons = make("div", "space-inline");
        const finishes = editor()?.wallFinishes ?? [];
        if (finishes.length && !finishes.some(finish => finish.id === wallFinish)) wallFinish = finishes[0].id;
        for (const [tool, label] of [["draw", "Рисовать"], ["eraseWall", "Удалять"], ["paintWall", "Красить"]]) {
            const item = button(label);
            item.setAttribute("aria-pressed", String(currentTool === tool));
            item.disabled = tool !== "eraseWall" && !finishes.length;
            item.onclick = () => chooseTool(tool);
            buttons.append(item);
        }
        paletteItems.append(buttons);
        help("Нажимайте на границы клеток, чтобы построить стены. Поверните вид, чтобы покрасить другую сторону.");
        const grid = make("div", "space-swatches");
        grid.classList.add("space-wall-finishes");
        for (const finish of finishes) {
            const preview = make("span", "space-preview wall-preview");
            preview.style.backgroundImage = texture(finish.source);
            swatch(grid, finish.name, preview, wallFinish === finish.id, () => {
                wallFinish = finish.id;
                renderPalette();
            });
        }
        paletteItems.append(grid);
        checkField("Красить обе стороны", paintBoth, value => paintBoth = value);
    }
    function wallEdge(cell: HTMLElement, event: MouseEvent): [number, number, number] {
        const x = Number(cell.dataset.x), y = Number(cell.dataset.y);
        if (cell.dataset.axis !== undefined) return [x, y, Number(cell.dataset.axis)];
        const rect = cell.getBoundingClientRect();
        const factor = zoom * clientScale();
        const px = (event.clientX - rect.left - rect.width / 2) / factor;
        const py = (event.clientY - rect.top - rect.height / 2) / factor + parseFloat(cell.style.getPropertyValue("--elevation"));
        return editor()!.wallEdge(x, y, orientation, px, py);
    }
    function wallSample(x: number, y: number, axis: number) {
        return [x, y, viewedFloor, axis, editor()!.wallSides[axis], Number(paintBoth), wallFinish].join(",");
    }
    function strokeTool() {
        if (panTool || !editable() || !canEdit() || roomMode || drag || !resources.hidden) return;
        return ["paint", "erase", "style", "raise", "lower", "level", "draw", "eraseWall", "paintWall"].includes(currentTool)
            ? currentTool : undefined;
    }
    let firstEdge: [number, number, number] | undefined;
    function brushTarget(map: SpaceMap, event: MouseEvent) {
        return editor()?.pick({...locationAt(map,event), kind:"brushTarget"});
    }
    function samplePoint(cell: HTMLElement, event: MouseEvent, first = true, keyboard = false) {
        if (currentTool === "draw") {
            if (first || !firstEdge) {
                firstEdge = wallEdge(cell, event);
                return wallSample(...firstEdge);
            }
            const state = editor(), map = state?.maps.find(entry => entry.floor === viewedFloor);
            if (!state || !map) return;
            const edge = state.pick({...locationAt(map,event), kind:"wallStroke", edge:firstEdge});
            return edge && wallSample(...edge);
        }
        if (activeTab === 4) return wallSample(...wallEdge(cell, event));
        const map = editor()?.maps.find(entry => entry.floor === viewedFloor);
        const point = keyboard ? [cell.dataset.x, cell.dataset.y]
            : map && brushTarget(map,event);
        if (!point) return;
        if (currentTool === "style")
            return [...point, viewedFloor, 0, brushSize, Number(styleFloor), Number(styleWalls), Number(styleObjects), brushStyle].join(",");
        return [...point, viewedFloor, level, brushSize, Number(touchObjects),
                currentTool === "paint" ? selectedAsset : 0].join(",");
    }
    const finishStroke = trackStroke(view, mapViewport.element, action, () => floorChanging() ? undefined : strokeTool(), samplePoint, wallHit);
    // A keyboard or accessibility click is a one-point stroke.
    function stamp(cell: HTMLElement, event: MouseEvent) {
        const tool = strokeTool();
        if (!tool || event.detail !== 0 || floorChanging()) return;
        const point = samplePoint(cell, event, true, true);
        if (point === undefined) return;
        action("space.edit.stroke.begin", tool, point);
        action("space.edit.stroke.end");
    }
    let paintWall = wallPainter();
    function mountAt(event: MouseEvent) {
        const state = editor(), map = state?.maps.find(entry => entry.floor === viewedFloor);
        if (!state || !map || floorChanging() || !canEdit() || !editable() || roomMode) return;
        const hit = wallHit(event, view);
        let wall = hit && state.walls.find(w => w.id === Number(hit.dataset.wall));
        // SpaceCanvas::wallAt also accepts the tile edge just below the face,
        // including a transparent pixel of a door or window.
        if (!wall) {
            const cell = document.elementsFromPoint(event.clientX, event.clientY).find((element): element is HTMLElement =>
                element instanceof HTMLElement && element.matches(".space-cell") && canvas.contains(element));
            if (!cell) return;
            const [x, y, axis] = wallEdge(cell, event);
            wall = state.walls.find(w => w.floor === viewedFloor && w.x === x && w.y === y && w.axis === axis);
        }
        if (!wall || wall.floor !== viewedFloor) return;
        const height = state.pick({...locationAt(map,event),kind:"mount",wall:wall.id,asset:selectedAsset});
        if (height === undefined) return;
        action("space.edit.mount", String(selectedAsset), [wall.id, state.wallSides[wall.axis], height].join(","));
    }
    function editWall(element: HTMLCanvasElement) {
        element.onclick = event => currentTool === "mount" ? mountAt(event) : stamp(element, event);
    }
    function selectObjectAt(map: SpaceMap, event: MouseEvent, sprite?: {mark: HTMLElement; object: SpaceObject}) {
        if (floorChanging()) return;
        const hit = event.detail === 0 ? null : editor()?.pick({...locationAt(map,event), kind:"object"});
        if (hit === undefined) return;
        if (hit === null && sprite?.object.mask && event.detail !== 0) {
            const b = sprite.mark.getBoundingClientRect();
            if (!sprite.object.mask.contains((event.clientX-b.left)/b.width,(event.clientY-b.top)/b.height)) return;
        }
        event.stopPropagation();
        const id = hit ?? sprite?.object.id ?? 0;
        if (activeTab !== 0) return;
        if (currentTool === "deleteObject") {
            if (id) action("space.edit.removeObject", String(id));
            return;
        }
        selectedObjectId = id;
        action("space.edit.selectObject", String(id));
        renderPalette();
        renderObjects();
    }
    function bindObject(mark: HTMLElement, object: SpaceObject) {
        if (!editable() || roomMode || activeTab !== 0 ||
            (activeTab === 0 && !["select", "selectObject", "deleteObject"].includes(currentTool))) return;
        mark.classList.add("editable");
        mark.classList.toggle("selected", object.id === selectedObjectId);
        mark.onclick = event => {
            const level = floorLayers.get(object.floor);
            if (level) selectObjectAt(level.map, event, {mark, object});
        };
    }

    const renderObjects = () => {
        view.querySelectorAll(".space-object-mark").forEach(element => element.remove());
        for (const object of editor()?.objects ?? []) {
            if (object.monitor || object.x === undefined || object.y === undefined)
                continue;
            const layer = floorLayers.get(object.floor)?.layer;
            if (!layer) continue;
            const mark = make("span", "space-object-mark");
            floorLayers.get(object.floor)!.sprites.paint(mark, object);
            if (object.floor === viewedFloor) bindObject(mark, object);
            layer.append(mark);
        }
        renderMonitorVideos();
    };

    // SpaceView.planeOffset interpolates between the same projected planes as Qt.
    function floorOffsetAt(maps: SpaceMap[], floor: number) {
        const upper = maps.findIndex(map => map.floor >= floor);
        const high = maps[upper < 0 ? maps.length - 1 : upper];
        if (!high) return 0;
        const low = upper > 0 ? maps[upper - 1] : high;
        const amount = high === low ? 1 : (floor - low.floor) / (high.floor - low.floor);
        return low.offset + (high.offset - low.offset) * amount;
    }
    function layerOrigin(map: SpaceMap, maps: SpaceMap[]) {
        const target = maps.find(entry => entry.floor === viewedFloor);
        if (!target) return {x: 0, y: 0};
        const center = project(target, map.originX + map.width / 2, map.originY + map.height / 2);
        return {x: center.x, y: maps.length === 1 ? 0 : center.y + floorOffsetAt(maps, cameraFloor.value) - map.offset};
    }
    // SpaceView uses an independent flying layer during a floor crossing.
    function positionAvatars(now: number) {
        const self = source.selfId();
        const maps = editor()?.maps ?? [];
        for (const [id, entry] of avatarMarkers) {
            const marker = entry.element;
            const target = avatars.cells.get(id);
            if (!target) continue;
            const destination = floorLayers.get(target.floor);
            const track = avatars.motions.get(id);
            const map = destination?.map ?? maps.find(entry => entry.floor === target.floor);
            if (!map) {
                marker.remove();
                avatarMarkers.delete(id);
                continue;
            }
            const avatarZ = (x:number,y:number) => map.tiles[(y-map.originY)*map.width+x-map.originX]?.avatarZ;
            const targetZ = avatarZ(target.x,target.y) ?? project(map,target.x+.5,target.y+.5).depth + 900;
            const startZ = track && track.movement.fromFloor === target.floor ?
                avatarZ(track.movement.fromX,track.movement.fromY) ?? targetZ : targetZ;
            const frame = track ? avatarFrame(track, now, startZ, targetZ) : {
                ...target, floor: id === self ? avatarFloor.value : target.floor, lift: target.elevation * 8, finished: true, depth:targetZ,
            };
            if (frame.finished) avatars.motions.delete(id);
            const flying = Math.abs(frame.floor - target.floor) >= .0001;
            const parent = flying ? canvas : destination?.layer;
            if (!parent) {
                marker.remove();
                popups.position(id, 0, 0, 0, 0);
                if (frame.finished) avatarMarkers.delete(id);
                continue;
            }
            const foot = project(map, frame.x + .5, frame.y + .5);
            const depth = Math.round(frame.depth);
            if (marker.parentElement !== parent) parent.append(marker);
            const origin = layerOrigin(map, maps);
            const top = foot.y - 54 - frame.lift + (flying ? map.offset - floorOffsetAt(maps, frame.floor) : 0);
            marker.style.left = (foot.x - 22 + (flying ? origin.x : 0)) + "px";
            marker.style.top = (top + (flying ? origin.y : 0)) + "px";
            const floorDepth = Math.round((track ? frame.floor : target.floor) * 10000000);
            marker.style.zIndex = String(depth + (flying ? floorDepth : 0));
            const opacity = Math.max(0, 1 - Math.abs(frame.floor - cameraFloor.value) / 2);
            popups.position(id, foot.x + origin.x, top + origin.y, depth + floorDepth, opacity);
            marker.style.opacity = flying ? String(opacity) : "";
            entry.hitFloor = Math.round(frame.floor);
            marker.classList.toggle("interactive", !editable() && opacity > 0);
            marker.classList.toggle("broadcast-hit", !editable() && opacity > .5);
        }
    }

    function positionFloors() {
        const maps = editor()?.maps ?? [];
        if (!maps.some(map => map.floor === viewedFloor)) return;
        for (const { layer, map } of floorLayers.values()) {
            const origin = layerOrigin(map, maps);
            layer.style.transform = "translate(" + origin.x + "px," + origin.y + "px)";
            layer.style.opacity = String(Math.max(0, 1 - Math.abs(map.floor - cameraFloor.value) / 2));
            layer.inert = floorChanging() || Math.abs(map.floor - cameraFloor.value) >= 2;
        }
    }

    function advanceScene() {
        // A queued frame can predate an intervening network update. Sample both
        // planes and all jumps together, including on an interrupted transfer.
        const now = performance.now();
        const movingFloors = cameraFloor.running || avatarFloor.running;
        cameraFloor.advance(now);
        avatarFloor.advance(now);
        if (movingFloors) positionFloors();
        positionAvatars(now);
        if (!cameraFloor.running && !avatarFloor.running && !avatars.motions.size) {
            for (const [level, {layer}] of floorLayers) {
                if (Math.abs(level - viewedFloor) < 2) continue;
                layer.remove();
                layer.replaceChildren();
                floorLayers.delete(level);
            }
            scheduleMonitors();
            sceneFrame = 0;
            return;
        }
        sceneFrame = requestAnimationFrame(advanceScene);
    }

    const shadows = groundShadows();
    function attachShadowLayer(map: SpaceMap, layer: HTMLElement, cells: HTMLElement[]) {
        const state = editor();
        const scale = state?.scale || 2;
        const stamps = (state?.objects ?? []).flatMap(object => {
            if (object.floor !== map.floor || object.wallMounted || object.castsShadow === false ||
                object.x === undefined || object.y === undefined) return [];
            const facing = (orientation + object.facing) % 4;
            const asset = definitions.get(object.asset);
            const shadow = object.styledImage ? object.styledShadow : (object.mirrored ? asset?.mirroredShadows : asset?.shadows)?.[facing];
            if (!shadow?.source) return [];
            const center = project(map, object.x + .5, object.y + .5);
            return [{
                source: shadow.source,
                x: Math.floor(center.x + (object.offsetX ?? 0) - shadow.x / scale),
                y: Math.floor(center.y + (object.offsetY ?? 0) - object.height * 2 - shadow.y / scale),
                width: Math.floor(shadow.width / scale), height: Math.floor(shadow.height / scale),
            }];
        });
        const tiles = stamps.length ? map.tiles.flatMap((tile, index) => {
            if (!tile?.active) return [];
            const point = project(map, map.originX + index % map.width + .5,
                map.originY + Math.floor(index / map.width) + .5);
            return [{index, x: point.x - 32, y: point.y - tile.elevation * 8 - 16}];
        }) : [];
        shadows.attach(layer, map.floor, tiles, stamps, cells);
    }

    function renderFloor(map: SpaceMap, layer: HTMLElement) {
        const {width, height} = map;
        const cells: HTMLElement[] = [];
        const showInactive = editable() && !roomMode &&
            ["paint", "erase", "style", "raise", "lower", "level", "spawn"].includes(currentTool);
        for (let index = 0; index < width * height; index++) {
            const x = map.originX + index % width;
            const y = map.originY + Math.floor(index / width);
            const tile = map.tiles[index];
            if (!tile || (!tile.active && !showInactive)) continue;
            const cell = make("button", "space-cell");
            cells[index] = cell;
            cell.type = "button";
            cell.inert = map.floor !== viewedFloor;
            cell.setAttribute("role", "gridcell");
            cell.dataset.x = String(x);
            cell.dataset.y = String(y);
            cell.dataset.floor = String(map.floor);
            cell.dataset.terrain = String(tile?.terrain ?? 0);
            const point=project(map,x+.5,y+.5);
            cell.style.left=(point.x-16)+"px";
            cell.style.top=(point.y-16)+"px";
            cell.style.setProperty("--depth",String(tile?.z ?? point.depth));
            if (tile?.mask) {
                // Clip the projected top and both vertical sides together.
                cell.style.zIndex = String(tile.z);
                cell.style.clipPath = tile.mask.clip(64, tile.maskHeight!, -16, -tile.elevation*8);
            }
            cell.style.setProperty("--elevation",String((tile?.elevation||0)*8)+"px");
            cell.style.setProperty("--tile", texture(tile?.texture || ground.get(tile?.terrain)?.texture));
            const faces = tile?.faces?.[orientation];
            if (faces) {
                cell.classList.add("has-faces");
                for (const [side, list] of [["east", faces.east], ["south", faces.south]] as const)
                    for (const face of list) {
                        const wall = make("span", `space-ground-face ${side}`);
                        wall.style.setProperty("--face-offset", `${face.offset}px`);
                        wall.style.setProperty("--face-height", `${face.height}px`);
                        wall.style.setProperty("--face-shade", side === "east" ? ".28" : ".45");
                        if (tile?.emissive) wall.classList.add("space-emissive");
                        cell.append(wall);
                        const shade = make("span", "space-ground-shade");
                        wall.append(shade);
                    }
            }
            if (tile?.roomTintId && typeof tile.roomTint === "number") {
                const tint = make("span", "space-room-tint");
                tint.dataset.roomId = String(tile.roomTintId);
                tint.dataset.color = `#${Math.trunc(tile.roomTint).toString(16).padStart(6, "0")}`;
                tint.dataset.opacity = String((tile.roomOpacity ?? 20) / 100);
                tint.style.backgroundColor = tint.dataset.color;
                tint.style.opacity = tint.dataset.opacity;
                cell.append(tint);
            }
            const edges = (tile?.roomEdges ?? []).map(edge => ({
                facing: (edge.side + orientation) % 4,
                roomIds: edge.roomIds,
            }));
            if (edges.length) {
                const lines = document.createElementNS("http://www.w3.org/2000/svg", "svg");
                lines.classList.add("space-room-edges");
                lines.setAttribute("viewBox", "0 0 32 32");
                lines.setAttribute("aria-hidden", "true");
                for (const edge of edges) {
                    const endpoints: [number, number, number, number][] = [
                        [0, 0, 32, 0], [32, 0, 32, 32], [32, 32, 0, 32], [0, 32, 0, 0],
                    ];
                    const [x1, y1, x2, y2] = endpoints[edge.facing];
                    for (let index = 0; index < edge.roomIds.length; index++) {
                        const start = index / edge.roomIds.length, end = (index + 1) / edge.roomIds.length;
                        const roomEdge = document.createElementNS(lines.namespaceURI!, "line");
                        roomEdge.setAttribute("x1", String(x1 + (x2 - x1) * start));
                        roomEdge.setAttribute("y1", String(y1 + (y2 - y1) * start));
                        roomEdge.setAttribute("x2", String(x1 + (x2 - x1) * end));
                        roomEdge.setAttribute("y2", String(y1 + (y2 - y1) * end));
                        roomEdge.setAttribute("data-room-id", String(edge.roomIds[index]));
                        const appearance = data?.rooms.find(room => room.id === edge.roomIds[index]);
                        roomEdge.setAttribute("stroke", `#${(appearance?.color ?? 0x5865f2).toString(16).padStart(6, "0")}`);
                        roomEdge.setAttribute("stroke-width", String(roomMode && edge.roomIds[index] === editor()?.selectedRoom ? 3 : 2));
                        roomEdge.setAttribute("vector-effect", "non-scaling-stroke");
                        lines.append(roomEdge);
                    }
                }
                cell.append(lines);
            }
            cell.classList.toggle("is-inactive", !tile?.active);
            if (!tile?.active && showInactive) cell.classList.add("paintable");
            cell.setAttribute("aria-label", `${x}, ${y}, ${ground.get(tile?.terrain ?? 0)?.name ?? "Земля"}`);
            if (map.floor === viewedFloor) cell.addEventListener("click", event => {
                if (floorChanging()) return;
                const point = { x, y, floor: viewedFloor };
                if (!editable()) {
                    const target = event.detail === 0 ? [x,y] : editor()?.pick({...locationAt(map,event), kind:"tile"});
                    if (target) {
                        joinTarget = undefined;
                        sendCell("space.move", {x:target[0], y:target[1], floor:viewedFloor});
                    }
                } else if (roomMode) {
                    if (currentTool === "drawRoom") return;
                    const target = tile?.roomTintId ?? data?.rooms.find(room => room.global)?.id;
                    if (target) action("space.edit.selectRoom",String(target));
                } else if (strokeTool()) {
                    stamp(cell, event);
                } else if (currentTool === "mount") {
                    mountAt(event);
                } else if (currentTool === "place") {
                    action("space.edit.place", String(selectedAsset), [x, y, viewedFloor].join(","));
                } else if (currentTool === "moveObject" && selectedObjectId) {
                    currentTool = "selectObject";
                    action("space.edit.moveObject", String(selectedObjectId), [x, y, viewedFloor].join(","));
                } else if (currentTool === "spawn") {
                    currentTool = "select";
                    sendCell("space.edit.setSpawn", point);
                } else if (activeTab === 0 && !roomMode) {
                    // Closed doors are painted into the wall and have no independent DOM target.
                    selectObjectAt(map, event);
                }
            });
            layer.append(cell);
        }
        attachShadowLayer(map, layer, cells);
    }

    function prepareAvatar(id: string, floor: number) {
        let entry = avatarMarkers.get(id);
        if (!entry) {
            entry = {...spaceAvatar(id, symbol), hitFloor: floor};
            const marker = entry.element;
            const member = async (event: MouseEvent) => {
                if (floorChanging() || editable()) return;
                event.preventDefault();
                event.stopPropagation();
                const avatar = event.currentTarget as HTMLElement;
                const floor = avatarMarkers.get(id)?.hitFloor;
                if (floor === undefined || !avatar.classList.contains("interactive")) return;
                const {clientX: x, clientY: y} = event;
                const level = floorLayers.get(floor);
                const flying = avatar.parentElement === canvas;
                const depth = Number(avatar.style.zIndex) - (flying ? floor * 10000000 : 0);
                const broadcast = event.type === "click" && (event.target as Element).closest(".space-avatar-broadcast");
                if (level && !(broadcast && flying) && wallOccludes(event, level.layer, depth)) return;
                if (broadcast) {
                    if (avatar.classList.contains("broadcast-hit")) source.broadcast(id);
                    return;
                }
                if (level) {
                    const hit = editor()?.pick({...locationAt(level.map,event), kind:"occlusion", z:depth});
                    if (await occluded(hit, opaqueGroundPixel, () => isAvatarOccludedAt(x,y,avatar,floor,level.sprites.hits(x,y)))) return;
                }
                if (avatar.isConnected && !floorChanging() && !editable() && avatarMarkers.get(id)?.element === avatar &&
                    floorLayers.get(floor) === level)
                    source.showMember(id, avatar, event.type === "contextmenu" ? event : undefined);
            };
            marker.onclick = marker.oncontextmenu = member;
            avatarMarkers.set(id, entry);
        }
    }

    let priorMap: SpaceMap | undefined;
    function layoutViewport(map: SpaceMap, maps: SpaceMap[]) {
        const scale = editor()?.scale || 2;
        let padding = 0;
        for (const object of editor()?.objects ?? []) {
            const asset = definitions.get(object.asset);
            const facing = (orientation + object.facing) % 4;
            const pivot = object.styledImage ?? (object.mirrored ? asset?.mirroredPivots : asset?.pivots)?.[facing];
            if (pivot) padding = Math.max(padding, pivot.y / scale - 96 + 8);
        }
        const previous = priorMap;
        priorMap = map;
        const resized = previous && previous.floor === map.floor && editable() &&
            (map.originX !== previous.originX || map.originY !== previous.originY ||
             map.width !== previous.width || map.height !== previous.height);
        const before = resized ? canvas.getBoundingClientRect() : undefined;
        mapViewport.layout(maps, map, project, zoom, padding, panTool || !!strokeTool());
        if (before && previous) {
            const after = canvas.getBoundingClientRect();
            const oldPoint = project(previous,0,0), newPoint = project(map,0,0);
            panX += (before.left-after.left)/clientScale() + (oldPoint.x-newPoint.x)*zoom;
            panY += (before.top-after.top)/clientScale() + (oldPoint.y-newPoint.y)*zoom;
        }
    }

    const renderGrid = (reuse = false) => {
        clearBrush();
        const maps = editor()?.maps ?? [];
        const map = maps.find(entry => entry.floor === viewedFloor);
        const now = performance.now();
        cancelAnimationFrame(sceneFrame);
        sceneFrame = 0;
        const initial = !floorLayers.size;
        if (!reuse || !map) {
            clearMonitorPaints();
            canvas.replaceChildren(popupLayer);
            floorLayers.clear();
        }
        if (!map) {
            stopMonitors();
            popups.clear();
            avatars.clear();
            avatarMarkers.clear();
            return;
        }
        cameraFloor.advance(now);
        avatarFloor.advance(now);
        const duration = initial ? 0 : parseFloat(getComputedStyle(container).getPropertyValue("--anim-scene-floor"));
        cameraFloor.move(viewedFloor, now, maps.some(entry => entry.floor === cameraFloor.target) ? duration : 0);
        direction.style.transform = "rotate(" + orientation * 90 + "deg)";
        compass.title = ["Вид на Пространство с северо-востока", "Вид на Пространство с юго-востока",
            "Вид на Пространство с юго-запада", "Вид на Пространство с северо-запада"][orientation];
        if (!reuse) {
            layoutViewport(map, maps);
            moveCamera();
        }
        const people = data?.occupants ?? [];
        const selfId = source.selfId();
        const self = people.find(person => person.id === selfId);
        const firstAppearance = !self || !avatars.cells.has(self.id);
        avatars.update(people, maps, data?.motion, now);
        popups.retain(avatars.cells);
        const lower = Math.min(cameraFloor.value, viewedFloor), upper = Math.max(cameraFloor.value, viewedFloor);
        if (!reuse) for (const level of maps) {
            if (level.floor <= lower - 2 || level.floor >= upper + 2) continue;
            const layer = make("div", "space-floor-layer");
            layer.dataset.level = String(level.floor);
            layer.style.setProperty("--tile-angle", orientation * 90 + "deg");
            const edit = level.floor === viewedFloor && editable() && !roomMode && (activeTab === 4 || currentTool === "mount") &&
                currentTool !== "draw" ? editWall : undefined;
            layer.style.zIndex = String(level.floor * 10000000);
            wallLayer(level, layer, editor()!, project(level,0,0), paintWall, edit);
            const sprites = spriteLayer(level,layer,editor()!,definitions,orientation,project,texture);
            floorLayers.set(level.floor, { layer, map: level, sprites });
            renderFloor(level, layer);
            canvas.append(layer);
        }
        const moving = self && avatars.motions.has(self.id);
        avatarFloor.move(self?.floor ?? viewedFloor, now, firstAppearance || moving ? 0 : duration);
        positionFloors();
        for (const [id, position] of avatars.cells) {
            if (floorLayers.has(position.floor) || avatars.motions.has(id) || (id === selfId && avatarFloor.running))
                prepareAvatar(id, position.floor);
        }
        for (const id of avatarMarkers.keys()) {
            if (!avatars.cells.has(id)) {
                avatarMarkers.get(id)?.element.remove();
                avatarMarkers.delete(id);
            }
        }
        if (!reuse) renderObjects();
        positionAvatars(now);
        if (cameraFloor.running || avatarFloor.running || avatars.motions.size)
            sceneFrame = requestAnimationFrame(advanceScene);
        drawOutline();
        if (currentTool === "paint" && editable()) {
            const rim = editor()?.pick({floor:map.floor, revision:data?.renderRevision ?? 0, kind:"extension"});
            if (rim) previewBrush(canvas,map,rim,project,true);
        } else canvas.querySelector(".space-extension")?.remove();
    };

    function updateConnectionUsers() {
        if (!data || !roomMode || connections.hidden) return;
        const userSource = connectionSource.value === "user";
        connectionUser.hidden = !userSource;
        if (userSource) {
            connectionUser.setOptions(source.members(data.server).map(({id, name}) => ({id, name})));
        }
        connectionAdd.disabled = !canRooms() || !!editor()?.resourcesBusy || data.phase !== "ready" ||
            (userSource && !connectionUser.value);
    }

    let deletionsDialog: HTMLDialogElement | undefined;
    const renderRooms = () => {
        const state = data;
        const allowed = editable() && canRooms() && !editor()?.resourcesBusy && state?.phase !== "saving";
        roomsHeading.hidden = roomPanel.hidden = !roomMode;
        draftActions.hidden = !roomMode || !editable() || currentTool !== "drawRoom";
        palette.hidden = roomMode || !editable();
        if (!roomMode) {
            deletionsDialog?.close();
            return;
        }
        roomTitle.hidden = outlineHelp.hidden = currentTool !== "drawRoom";
        roomTitle.textContent = redrawingRoom ? "Изменить контур комнаты" : "Новая комната";
        roomSelect.setOptions((state?.rooms ?? []).map(room => ({
            id: String(room.id), name: room.name,
        })), String(editor()?.selectedRoom ?? 0));

        const selectedRoomId = editor()?.selectedRoom ?? 0;
        if (selectedRoomId) pendingRoomSelection = 0;
        if (roomMode && currentTool!=="drawRoom" && !selectedRoomId && state?.rooms.length) {
            const firstRoom = state.rooms[0].id;
            if (pendingRoomSelection !== firstRoom) {
                pendingRoomSelection = firstRoom;
                action("space.edit.selectRoom", String(firstRoom));
            }
        }
        const creatingRoom = currentTool === "drawRoom" && !redrawingRoom;
        const room = creatingRoom ? undefined : state?.rooms.find(item => item.id === Number(roomSelect.value));
        const draftId = creatingRoom ? 0 : room?.id ?? -1;
        if (colorPicker.matches(":popover-open") && (!allowed || roomDraftId!==draftId ||
            colorPicker.dataset.tool!==currentTool || !roomMode)) colorPicker.hidePopover();
        if (roomDraftId !== draftId) {
            roomDraftId = draftId;
            roomDraftName = room?.name ?? (creatingRoom ? "Комната %1".replace("%1", String((state?.rooms.length ?? 0)+1)) : "");
            roomDraftColor = room ? "#" + (room.color ?? 0x5865f2).toString(16).padStart(6,"0")
                : roomColors[Math.floor(Math.random()*roomColors.length)];
            roomDraftVoice = room?.voice ?? false;
            roomDraftOpacity = room?.fillOpacity ?? 20;
        }
        trackRoomForm();
        roomSelect.hidden = currentTool === "drawRoom";
        roomName.hidden = !room && !creatingRoom;
        roomColor.hidden = (!room && !creatingRoom) || !!room?.global;
        roomVoiceLabel.hidden = !room && !creatingRoom;
        roomAdd.hidden = !roomMode || currentTool === "drawRoom";
        roomRedraw.hidden = !room || !!room.global || currentTool === "drawRoom";
        roomUndo.disabled = !allowed || roomPoints.length === 0;
        roomApply.hidden = !room || currentTool === "drawRoom";
        roomDelete.hidden = !room || !!room.global || currentTool === "drawRoom";
        roomFinish.hidden = !editable() || currentTool !== "drawRoom";
        roomCancel.hidden = !editable() || currentTool !== "drawRoom";
        outlineActions.hidden=roomFinish.hidden;
        const pending = editor()?.pendingRoomDeletions ?? 0;
        pendingDeletions.hidden = roomDeletionsSave.hidden = !pending || currentTool === "drawRoom";
        pendingDeletions.textContent = `Ожидают удаления комнаты: ${pending}. Требуется подтверждение.`;
        roomDeletionsSave.title = roomDeletionsSave.textContent = `Подтвердить удаление (${pending})`;
        if (!pending || !roomMode || !allowed) deletionsDialog?.close();
        roomMonitorLabels.hidden = !room || currentTool === "drawRoom" || !editor()?.monitors.length;
        roomLabels.checked = labels.checked;
        roomName.value = roomDraftName;
        roomVoice.checked = roomDraftVoice;
        for (const control of [roomSelect, roomName, roomVoice, roomAdd, roomRedraw, roomFinish, roomCancel,
                roomApply, roomDelete, ...colorButtons, extraColor, roomDeletionsSave, roomLabels, connectionSource, connectionUser])
            control.disabled = !allowed;
        roomFinish.disabled ||= roomPoints.length<3 || !roomDraftName.trim();
        renderRoomAppearance();
        connections.hidden = !room || currentTool === "drawRoom";
        if (!connections.hidden && room && state) {
            updateConnectionUsers();
            renderConnections(connectionList, state, room.id, allowed,
                id => source.member(id)?.name || `Пользователь ${id}`, iconButton, action);
        } else connectionList.replaceChildren();
        roomHelp.hidden = currentTool === "drawRoom" || (!!room && !room.global);
        roomHelp.textContent = room?.global
            ? "Этот голосовой чат доступен из любой точки пространства. У него нет области на карте."
            : "Комнат пока нет. Добавьте комнату, чтобы начать.";
    };

    function renderRoomAppearance() {
        const index = roomColors.indexOf(roomDraftColor.toLowerCase());
        colorButtons.forEach((swatch,i) => swatch.ariaPressed = String(i === index));
        extraColor.ariaPressed = String(index < 0);
        extraColor.style.backgroundColor = index < 0 ? roomDraftColor : "";
        const [r,g,b] = [1,3,5].map(i => Number.parseInt(roomDraftColor.slice(i,i+2),16));
        extraColor.style.color = index < 0 && (.299*r+.587*g+.114*b) > 255*.65 ? "var(--base)" : "var(--strong)";
        drawOutline();
        const selectedRoom = roomMode && (currentTool!=="drawRoom" || redrawingRoom) ? Number(roomSelect.value) : 0;
        for (const tint of view.querySelectorAll<HTMLElement>(".space-room-tint")) {
            if (Number(tint.dataset.roomId) === selectedRoom) {
                tint.style.backgroundColor = roomDraftColor;
                tint.style.opacity = String(roomDraftOpacity / 100);
            } else {
                tint.style.backgroundColor = tint.dataset.color ?? "";
                tint.style.opacity = tint.dataset.opacity ?? "";
            }
        }
        for (const edge of view.querySelectorAll<SVGLineElement>(".space-room-edges line")) {
            const roomId = Number(edge.getAttribute("data-room-id"));
            const room = data?.rooms.find(item => item.id === roomId);
            const color = roomId === selectedRoom ? roomDraftColor
                : `#${(room?.color ?? 0x5865f2).toString(16).padStart(6, "0")}`;
            edge.setAttribute("stroke", color);
            edge.setAttribute("stroke-width", String(roomMode && roomId === editor()?.selectedRoom ? 3 : 2));
        }
    }

    const conversationsUI = mountRoomPanel(conversations, source, symbol, (room, phone) => {
        cancelMonitor();
        requestRoom(room, phone);
    });

    function requestRoom(room: SpaceRoom, phone: boolean) {
        if (!data) return;
        const joined = room.voiceChannel === voiceChannel;
        if (phone && joined) {
            joinTarget = undefined;
            return action("space.leaveVoice");
        }
        if (room.global || room.id === data.selfRoom) {
            if (!joined) {
                followDefault = room.global;
                joinTarget = undefined;
                action("space.joinVoice", room.voiceChannel, room.name, room.id);
            }
            return;
        }
        // The header moves to the room. Only its phone button requests an explicit join.
        joinTarget = phone ? room.id : undefined;
        if (phone) followDefault = false;
        action(pendingMonitor ? "space.room" : "space.moveToRoom", String(room.id), String(room.floor));
    }

    function renderConversations(state: SpaceState) {
        const roster = spaceRoster(state, voiceChannel, source.presence(), avatarMedia, source.selfId());
        conversationsUI.update(state, roster, avatarMedia);
        for (const entry of roster.people) {
            const id = entry.person.id;
            const marker = avatarMarkers.get(id);
            if (!marker) continue;
            marker.update(entry, source.member(id));
            popups.streaming(id, entry.screen);
            marker.speaking(!!avatarMedia.get(id)?.speaking);
        }
    }

    function updateControls() {
        if (!data) return;
        const controls = editorControls(data);
        undo.disabled = !controls.history || !data.editor?.canUndo;
        redo.disabled = !controls.history || !data.editor?.canRedo;
        save.disabled = !controls.save || roomMode;
        discard.disabled = controls.busy || data.phase === "saving";
        edit.disabled = roomsToggle.disabled = data.phase === "saving";
        tabButtons.forEach(tab => { tab.disabled = !controls.section; });
    }

    const render = (reuse = false) => {
        const state = data;
        if (!state) return;
        heading.textContent=document.querySelector<HTMLElement>("#channels button[data-id='"+CSS.escape(state.channel)+"'] span")?.textContent || "Пространство";
        inspector.hidden=history.hidden=!editable();
        status.hidden=state.phase==="ready";
        status.textContent=state.phase==="failed"?state.error:state.phase==="saving"?"Сохранение Пространства…":"Подключение…";
        refresh.hidden=state.phase!=="failed";
        const info = state.editor;
        const {busy} = editorControls(state);
        pack.hidden = roomMode || !info?.packs?.length;
        pack.disabled = busy || state.phase === "saving";
        pack.setOptions((info?.packs ?? []).map(entry => ({
            id: entry.id, name: entry.id === "preview-version" ? "Предварительная версия" : entry.name,
            disabled: !entry.available,
        })), info?.selectedPack);
        toolbar.hidden = roomMode || !editable();
        hand.hidden = togglePanel.hidden = !editable();
        if (!editable()) { setPan(false); container.classList.remove("tools-collapsed"); }
        palette.inert = busy;
        const fetching = !!info?.resourcesBusy;
        const failed = !fetching && !!info?.resourcesFailed;
        resources.hidden = !fetching && !failed;
        canvas.inert = conversations.inert = !resources.hidden;
        resourceSpinner.hidden = !fetching;
        retry.hidden = !failed;
        if (fetching || failed) {
            status.hidden = refresh.hidden = true;
            const text = failed ? (resourceErrors.get(state.error) ?? state.error) : info?.checkingCache ? "Проверка кеша ресурсов пространства…"
                : info?.resourcesTotal ? "Загрузка ресурсов пространства: %1 / %2"
                    .replace("%1", String(info.resourcesCompleted)).replace("%2", String(info.resourcesTotal))
                : "Загрузка манифеста пространства…";
            if (resourceMessage.textContent !== text) resourceMessage.textContent = text;
        } else {
            requestedPack = "";
        }
        stop.hidden = !state.moving;
        labelToggle.hidden = roomMode || !state.editor?.monitors.length;
        edit.hidden = !state.editor?.canEdit && !state.editor?.enabled;
        edit.textContent = container.clientWidth < 760 ? (state.editor?.enabled ? "Выйти" : "Изменить") :
            state.editor?.enabled ? "Выйти из редактора" : "Изменить Пространство";
        roomsToggle.hidden = !state.editor?.canManageRooms || (editable() && !roomMode);
        edit.hidden ||= roomMode;
        roomsToggle.textContent = roomMode ? "Выйти из комнат" : "Комнаты";
        undo.hidden = redo.hidden = !editable();
        save.hidden = discard.hidden = !editable() || roomMode;

        commit.hidden = currentTool === "drawRoom" || roomMode;
        editStatus.textContent = currentTool === "drawRoom" ?
            "Обведите комнату на карте, затем нажмите «Сохранить» или «Отмена» в форме комнаты - перемещайте карту средней кнопкой мыши или стрелками" :
            strokeTool() && activeTab !== 4 ?
            "Рисуйте перетаскиванием - один штрих отменяется за раз - перемещайте карту средней кнопкой мыши или стрелками" :
            "Нажмите, чтобы использовать инструмент - перемещайте карту средней кнопкой мыши или стрелками";
        const floorOptions = (editor()?.floors ?? []).map(floor => ({id: String(floor), name: String(floor)}));
        if (editor()?.floors.includes(viewedFloor) !== true)
            viewedFloor = state.floor ?? editor()?.floors[0] ?? 0;
        floorSelect.setOptions(floorOptions, String(viewedFloor));
        topSelect.setOptions(floorOptions, String(viewedFloor));
        const drawing = currentTool === "drawRoom";
        topSelect.disabled = floorSelect.disabled = drawing;
        topDown.disabled = floorPrev.disabled = drawing || !editor()?.floors.includes(viewedFloor - 1);
        topUp.disabled = floorNext.disabled = drawing || !editor()?.floors.includes(viewedFloor + 1);
        addAbove.disabled = !canEdit() || !editable() || viewedFloor >= 4 || (editor()?.floors.includes(viewedFloor + 1) ?? true);
        addBelow.disabled = !canEdit() || !editable() || viewedFloor <= -4 || (editor()?.floors.includes(viewedFloor - 1) ?? true);
        removeFloor.disabled = !canEdit() || !editable() || viewedFloor === 0;
        zoomValue.textContent = `${Math.round(zoom * 100)}%`;
        renderGrid(reuse);
        renderConversations(state);
        renderPalette();
        renderRooms();
        updateControls();
        tabButtons.forEach((tab, index) => tab.setAttribute("aria-pressed", String(index === activeTab)));
    };

    tabButtons.forEach((tab, index) => tab.addEventListener("click", () => {
        container.classList.remove("tools-collapsed");
        setPan(false);
        if (roomMode || (index === activeTab && index !== 4)) return;
        finishStroke();
        if (activeTab < 3) sectionTools.set(activeTab, {tool: currentTool, asset: selectedAsset});
        activeTab = index;
        const saved = sectionTools.get(index);
        selectedAsset = saved?.asset ?? (index === 1 ?
            [...ground.values()].find(item => !pack.value || item.pack === pack.value)?.id ?? -1 : 0);
        let tool = saved?.tool;
        if (tool === "moveObject" && !selectedObjectId) tool = "selectObject";
        if (tool === "style" && !editor()?.canEditStyles) tool = heightTool;
        currentTool = tool ?? ["selectObject", selectedAsset < 0 ? "select" : "paint", "raise", "teleport", "draw"][index];
        action("space.edit.tool", "", currentTool);
        render();
    }));
    topDown.onclick = () => floorPrev.click();
    topUp.onclick = () => floorNext.click();
    floorPrev.addEventListener("click", () => {
        const previous = [...(editor()?.floors ?? [])].filter(floor => floor < viewedFloor).at(-1);
        if (previous !== undefined) { viewedFloor = previous; action("space.edit.viewFloor", String(viewedFloor)); render(); }
    });
    floorNext.addEventListener("click", () => {
        const next = (editor()?.floors ?? []).find(floor => floor > viewedFloor);
        if (next !== undefined) { viewedFloor = next; action("space.edit.viewFloor", String(viewedFloor)); render(); }
    });
    addAbove.addEventListener("click", () => action("space.edit.addFloor", String(viewedFloor + 1)));
    addBelow.addEventListener("click", () => action("space.edit.addFloor", String(viewedFloor - 1)));
    removeFloor.addEventListener("click", () => action("space.edit.removeFloor", String(viewedFloor)));
    function setZoom(value: number) {
        const next = Math.max(.5, Math.min(2, value));
        if (next === zoom) return;
        zoom = next;
        const maps = editor()?.maps ?? [];
        const map = maps.find(item => item.floor === viewedFloor);
        if (map) layoutViewport(map, maps);
        moveCamera();
        zoomValue.textContent = Math.round(zoom * 100) + "%";
    }
    zoomOut.addEventListener("click", () => setZoom(zoom - .25));
    zoomIn.addEventListener("click", () => setZoom(zoom + .25));
    container.addEventListener("wheel", event => {
        if (!event.ctrlKey || !resources.hidden) return;
        event.preventDefault();
        const step = event.deltaMode === WheelEvent.DOM_DELTA_LINE ? 3 : event.deltaMode === WheelEvent.DOM_DELTA_PAGE ? 1 : 100;
        setZoom(zoom * Math.pow(1.1, -event.deltaY / step));
    }, { passive: false });
    turnLeft.onclick=()=>{
        orientation=(orientation+3)%4;
        action("space.edit.camera", String(orientation));
    };
    turnRight.onclick=()=>{
        orientation=(orientation+1)%4;
        action("space.edit.camera", String(orientation));
    };
    let roomFormDirty = false;
    function trackRoomForm() {
        const room = data?.rooms.find(item => item.id === roomDraftId);
        const dirty = roomMode && roomFieldsChanged(room, roomDraftName, roomDraftVoice,
            Number.parseInt(roomDraftColor.slice(1),16), roomDraftOpacity);
        if (dirty !== roomFormDirty) {
            roomFormDirty = dirty;
            action("space.edit.roomForm", dirty ? "dirty" : "");
        }
    }
    function unsavedChanges() {
        if (editor()?.dirty) return true;
        if (!roomMode) return false;
        const room = data?.rooms.find(item => item.id === roomDraftId);
        return roomPoints.length > 0 || roomFieldsChanged(room, roomDraftName, roomDraftVoice,
            Number.parseInt(roomDraftColor.slice(1), 16), roomDraftOpacity);
    }
    let discardDialog: HTMLDialogElement | undefined;
    function exitEditor() {
        const discardDraft = () => action("space.edit.discard");
        if (!unsavedChanges()) return discardDraft();
        if (discardDialog?.open) return;
        discardDialog = confirmDialog("Отменить изменения?", "Несохранённые изменения Пространства будут потеряны.",
            {accept: "Отменить изменения", reject: "Продолжить редактирование"}, discardDraft);
        discardDialog.classList.add("space-confirm");
    }
    edit.addEventListener("click", () => {
        if (editable()) exitEditor();
        else action("space.edit.start");
    });
    roomsToggle.addEventListener("click", () => {
        if (roomMode) return exitEditor();
        roomMode = true;
        roomDraftId = -1;
        if (!editable()) action("space.edit.start", "rooms");
        currentTool = "selectRoom";
        render();
    });
    refresh.addEventListener("click", () => action("space.refresh"));
    undo.addEventListener("click", () => action("space.edit.undo"));
    redo.addEventListener("click", () => action("space.edit.redo"));
    save.addEventListener("click", () => action("space.edit.save"));
    discard.addEventListener("click", () => {
        if (!unsavedChanges())
            action("space.reload");
        else confirmDialog("Перезагрузить пространство?", "Несохранённые изменения пространства будут потеряны.", "Перезагрузить",
            () => action("space.reload"));
    });
    roomAdd.addEventListener("click", () => {
        roomPoints = [];
        redrawingRoom = 0;
        roomDraftId = -1;
        roomName.value = "";
        roomVoice.checked = false;
        showEditorStatus("Нажимайте на углы сетки, чтобы нарисовать новую комнату.");
        currentTool = "drawRoom";
        action("space.edit.tool", "", currentTool);
        renderRooms();
        renderGrid();
    });
    roomRedraw.addEventListener("click", () => {
        redrawingRoom = Number(roomSelect.value);
        roomPoints = [];
        currentTool = "drawRoom";
        showEditorStatus("Нарисуйте новый контур. Существующая комната останется, пока вы не закончите.");
        action("space.edit.roomRedraw", String(redrawingRoom));
        renderRooms();
        renderGrid();
    });
    roomUndo.addEventListener("click", () => {
        roomPoints.pop();
        updateOutline();
    });
    roomFinish.addEventListener("click", () => {
        if (roomPoints.length<3 || !roomName.value.trim()) return;
        const color=Number.parseInt(roomDraftColor.slice(1),16);
        action(redrawingRoom?"space.edit.roomRedrawFinish":"space.edit.roomAdd",roomName.value.trim(),
            [outline(),color,roomDraftOpacity,Number(roomVoice.checked)].join("|"));
    });
    roomCancel.addEventListener("click", () => {
        showEditorStatus("");
        roomPoints = [];
        if (redrawingRoom) action("space.edit.roomRedrawCancel");
        redrawingRoom = 0;
        roomDraftId = -1;
        currentTool = "selectRoom";
        action("space.edit.tool", "", currentTool);
        render();
    });
    roomApply.addEventListener("click", () => {
        const color = Number.parseInt(roomDraftColor.slice(1), 16);
        action("space.edit.roomUpdate",roomName.value.trim(),
            [roomSelect.value,Number(roomVoice.checked),color,roomDraftOpacity].join("|"));
    });
    // This edit is undoable. Only the confirmation below commits removals to the server.
    roomDelete.addEventListener("click", () => action("space.edit.roomRemove", String(roomSelect.value)));
    connectionAdd.addEventListener("click", () => {
        const roomId = Number(roomSelect.value);
        if (!roomId) return;
        const source = connectionSource.value;
        action("space.edit.connectionAdd", String(roomId), source === "user"
            ? `user:${connectionUser.value}` : source);
    });
    roomDeletionsSave.addEventListener("click", () => {
        if (deletionsDialog?.open || !editor()?.pendingRoomDeletions) return;
        deletionsDialog = confirmDialog("Удалить комнаты?",
            "Подтвердите удаление выбранных комнат. Связанные голосовые чаты также будут удалены.",
            {accept: "Удалить комнаты", reject: "Отмена"}, () => action("space.edit.roomDeletionsSave"));
        deletionsDialog.classList.add("space-confirm", "space-delete-rooms");
    });

    return {
        refreshMonitors: renderMonitorVideos,monitorAccess,
        activityPopup(event: import("./driscord_web.js").ActivityPopup) {
            if (!avatars.cells.has(event.user) || data?.server !== event.server ||
                !data.rooms.some(room => room.voice && room.voiceChannel === event.channel)) return;
            const badge = make("div", "space-activity-popup");
            const tokens = make("div", "tokens"), captions = make("div", "captions");
            for (const mark of event.marks) {
                const item = make("span", "");
                item.textContent = mark.label;
                item.style.backgroundColor = mark.color;
                if (!mark.sides) {
                    captions.append(item);
                    continue;
                }
                const points = Array.from({length: mark.sides}, (_, i) => {
                    const angle = 2 * Math.PI * i / mark.sides;
                    return (50 + 50 * Math.sin(angle)) + "% " + (50 - 50 * Math.cos(angle)) + "%";
                });
                item.style.clipPath = "polygon(" + points.join(",") + ")";
                item.style.animationDelay = tokens.childElementCount * 24 + "ms";
                if (mark.dimmed) item.style.opacity = "0.48";
                if (mark.sides === 3) item.style.paddingTop = "4px";
                tokens.append(item);
            }
            badge.append(tokens, captions);
            popups.show(event.user, "activity:" + event.activity, badge, event.durationMs);
            popups.streaming(event.user, !!avatarMarkers.get(event.user)?.element.classList.contains("space-avatar-streaming"));
            positionAvatars(performance.now());
        },
        soundPlayed(user: string, durationMs: number) {
            if (!avatars.cells.has(user) || !voiceChannel ||
                !data?.rooms.some(room => room.voiceChannel === voiceChannel)) return;
            const badge = make("span", "space-soundboard-popup");
            badge.append(symbol("voice"), symbol("music"));
            popups.show(user, "soundboard", badge, durationMs);
            popups.streaming(user, !!avatarMarkers.get(user)?.element.classList.contains("space-avatar-streaming"));
            positionAvatars(performance.now());
        },
        monitors(sources:MonitorSource[]) {
            if(JSON.stringify(sources)===JSON.stringify(assignments)) return;
            assignments=sources;
            const wanted = pendingMonitor;
            if (wanted && !sources.some(source => source.monitor === wanted.monitor &&
                source.user === wanted.user && source.channel === wanted.channel && source.room === wanted.room &&
                source.activity === wanted.activity)) cancelMonitor();
            renderMonitorVideos();
        },
        roomGrid(grid:RoomGrid) {
            if(currentTool!=="drawRoom" || grid.outline!==outline()) return;
            roomGrid=grid;
            drawOutline();
        },
        refreshPeople() {
            if (data) renderConversations(data);
            updateConnectionUsers();
        },
        activityVoice(id: string) {
            if (activityChannel === id) return;
            activityChannel = id;
            if (data) renderConversations(data);
            if (pendingMonitor?.activity) scheduleMonitors();
        },
        voice(id: string) {
            if (voiceChannel !== id) {
                avatarMedia.clear();
                popups.clear();
            }
            // The core emits off and joining in the same turn during a transfer.
            const wanted = pendingMonitor;
            if (wanted && id !== wanted.channel && voiceChannel !== id) queueMicrotask(() => {
                if (pendingMonitor === wanted && voiceChannel !== wanted.channel) cancelMonitor();
            });
            voiceChannel = id;
            if (data) { renderConversations(data); renderMonitorVideos(); }
        },
        update(value: SpaceState) {
            if (data && (value.channel !== data.channel || value.server !== data.server)) popups.clear();
            if (value.phase === "failed" || value.error || data && (value.channel !== data.channel || value.server !== data.server))
                cancelMonitor();
            if (value.editor && Number.isInteger(value.editor.cameraOrientation))
                orientation = value.editor.cameraOrientation!;
            if (value.editor && Number.isInteger(value.editor.selectedObjectId))
                selectedObjectId = value.editor.selectedObjectId;
            if (heartbeat === undefined)
                heartbeat = window.setInterval(() => action("space.heartbeat"), 10000);
            if (value.moving && movement === undefined)
                movement = window.setInterval(() => action("space.advance"), 25);
            else if (!value.moving && movement !== undefined) {
                window.clearInterval(movement);
                movement = undefined;
            }
            const tool = value.editor?.tool;
            if (tool!=="drawRoom") {roomPoints=[];roomGrid=undefined;redrawingRoom=0;}
            if (tool) {
                currentTool = tool;
                if (["paint", "erase"].includes(tool)) activeTab = 1;
                else if (["raise", "lower", "level", "style"].includes(tool)) activeTab = 2;
                else if (tool === "mount") activeTab = 0;
                else if (["draw", "eraseWall", "paintWall"].includes(tool)) activeTab = 4;
                else if (["spawn", "teleport"].includes(tool)) activeTab = 3;
                else if (["selectObject", "place", "moveObject", "deleteObject"].includes(tool)) activeTab = 0;
            }
            if (value.phase === "failed" || value.error || (value.selfPresent !== false && !value.moving && !pendingMonitor && value.selfRoom !== joinTarget))
                joinTarget = undefined;
            if (value.phase === "ready" && value.selfPresent !== false && value.selfRoom !== lastRoom) {
                lastRoom = value.selfRoom;
                const target = value.rooms.find(room => room.id === lastRoom);
                const manual = joinTarget !== undefined && lastRoom === joinTarget;
                if (manual) joinTarget = undefined;
                const follow = !followDefault && joinTarget === undefined && preferences.getItem("driscord-space-voice") !== "false";
                if (target?.voice && target.voiceChannel && (manual || follow)) {
                    action(manual ? "space.joinVoice" : "space.followVoice", target.voiceChannel, target.name, target.id);
                } else if (!followDefault && voiceChannel && voiceChannel !== target?.voiceChannel) {
                    action("space.leaveVoice");
                }
            }
            if (roomMode && data) {
                if (roomFormDirty && data.editor?.selectedRoom === roomDraftId && value.editor?.selectedRoom &&
                    value.editor.selectedRoom !== roomDraftId && !data.rooms.some(room => room.id === value.editor?.selectedRoom))
                    roomDraftId = value.editor.selectedRoom;
                const before = data.rooms.find(room => room.id === roomDraftId);
                const after = value.rooms.find(room => room.id === roomDraftId);
                if (before && after && !roomFieldsChanged(before, roomDraftName, roomDraftVoice,
                    Number.parseInt(roomDraftColor.slice(1),16), roomDraftOpacity) &&
                    roomFieldsChanged(after, before.name, !!before.voice, before.color ?? 0x5865f2, before.fillOpacity ?? 20))
                    roomDraftId = -1;
                const message = roomEditStatus(data, value);
                if (message !== undefined) showEditorStatus(message);
            }
            if (editable() && !value.editor?.enabled) {
                discardDialog?.close();
                roomMode = false;
                roomDraftId = -1;
            }
            if (!editable() && value.editor?.enabled) {
                selectedObjectId = activeTab = 0;
                currentTool = roomMode ? "selectRoom" : "selectObject";
            }
            if (!value.editor?.enabled && value.floor !== undefined &&
                    (!data?.editor || data.floor !== value.floor)) viewedFloor = value.floor;
            const reuse = !!value.editor && !value.editor.enabled && !data?.editor?.enabled &&
                value.editor.maps === data?.editor?.maps && value.renderRevision === data?.renderRevision &&
                value.channel === data?.channel && value.server === data.server &&
                floorLayers.has(viewedFloor) && cameraFloor.target === viewedFloor;
            data = value;
            definitions.clear();
            ground.clear();
            for (const item of value.editor?.assets ?? []) definitions.set(item.asset, item);
            for (const material of value.editor?.materials ?? []) ground.set(material.id, material);
            if (value.phase === "closed") roomMode = false;
            if (currentTool === "style" && !value.editor?.canEditStyles && value.editor?.canEdit &&
                editorControls(value).section && !roomMode) {
                currentTool = heightTool;
                action("space.edit.tool", "", currentTool);
            }
            render(reuse);
        },
        reset() {
            finishStroke();
            cards.close();
            discardDialog?.close();
            deletionsDialog?.close();
            showEditorStatus("");
            sectionTools.clear();
            heightTool = "raise";
            categories.fill(0);
            window.clearInterval(heartbeat);
            window.clearInterval(movement);
            heartbeat = movement = joinTarget = lastRoom = undefined;
            followDefault = false;
            voiceChannel = "";
            popups.clear();
            pendingMonitor = undefined;
            activityChannel = "";
            avatarMedia.clear();
            conversationsUI.clear();
            data = undefined;
            definitions.clear();
            ground.clear();
            roomPoints = [];
            roomGrid = undefined;
            roomCursor = undefined;
            roomMode = false;
            roomDraftId = -1;
            if (colorPicker.matches(":popover-open")) colorPicker.hidePopover();
            hideTip();
            assignments=[];
            cancelAnimationFrame(pendingFrame);pendingFrame=0;
            cancelAnimationFrame(sceneFrame);
            sceneFrame = 0;
            clearMonitorPaints();
            stopMonitors();
            floorLayers.clear();
            clearBrush();
            shadows.reset();
            paintWall = wallPainter();
            mapViewport.reset();
            avatarMarkers.clear();
            avatars.clear();
            canvas.replaceChildren();
            priorMap = undefined;
            catalogCategory = catalogQuery = searchObjects.value = "";
            catalogOpen = false;
            orientation=panX=panY=viewedFloor=0;
            zoom=1;
        },
    };
}
