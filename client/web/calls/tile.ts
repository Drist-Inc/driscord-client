// MediaTile.playing requires a live sink. An invitation to watch a share has none.
export function focusedStream(tile: HTMLElement | undefined, tracks: readonly {sid:string; identity:string; source:string}[]) {
    if (tile?.dataset.source !== "screen_share") return;
    const sid = tile.querySelector("video")?.dataset.trackSid;
    return sid && tracks.some(track => track.source === "screen_share" && track.sid === sid &&
        track.identity === tile.dataset.identity) ? tile.dataset.identity : undefined;
}

// Active live video (screen share or camera) on the focused tile pauses backdrop animation.
export function focusedVideo(tile: HTMLElement | undefined, tracks: readonly {sid:string; identity:string; source:string}[]) {
    const source = tile?.dataset.source;
    if (source !== "screen_share" && source !== "camera") return false;
    const sid = tile?.querySelector("video")?.dataset.trackSid;
    return !!sid && tracks.some(track => track.source === source && track.sid === sid &&
        track.identity === tile!.dataset.identity);
}

export function syncBackdropVideo(backdrop: HTMLElement | null, activeVideo: boolean, fullscreen: boolean, detached: boolean) {
    if (!backdrop) return;
    backdrop.classList.toggle("stream-focused", !detached && (fullscreen || activeVideo));
    backdrop.classList.toggle("stage-fullscreen", !detached && fullscreen);
}

// AvatarTintProvider uses a smooth downscale to a single pixel. Sample the
// existing, same-origin image once per change, including late lazy loads.
export function setTileTint(avatar: HTMLElement, fallback: string) {
    const tile = avatar.closest<HTMLElement>(".media-participant-tile, .media-stream-tile");
    if (!tile) return;
    tile.style.setProperty("--tile-tint", fallback);
    const image = avatar.querySelector("img");
    if (!image) return;
    const update = () => {
        if (!avatar.contains(image) || !image.naturalWidth) return;
        const canvas = document.createElement("canvas");
        canvas.width = canvas.height = 1;
        const ctx = canvas.getContext("2d");
        if (!ctx) return;
        try {
            ctx.imageSmoothingQuality = "high";
            ctx.drawImage(image, 0, 0, 1, 1);
            const [r, g, b] = ctx.getImageData(0, 0, 1, 1).data;
            tile.style.setProperty("--tile-tint", "rgb(" + [r, g, b].join(",") + ")");
        } catch { /* Keep the same name-based fallback as AvatarBox. */ }
    };
    if (image.complete) update();
    else image.addEventListener("load", update, {once: true});
}

const tileText = (value: string) =>
    (window as Window & {driscordText?: (value: string) => string}).driscordText?.(value) ?? value;

type TileTooltip = {update(tile: HTMLElement): void};
const tileTooltips = new WeakMap<Document, TileTooltip>();
let tooltipId = 0;

// MediaTile.qml uses a 300 ms hover tooltip only for minimal tiles. The stage
// can move between documents, and fullscreen content needs its own tooltip host.
function tileTooltip(doc: Document): TileTooltip {
    const existing = tileTooltips.get(doc);
    if (existing) return existing;
    const view = doc.defaultView!;
    let anchor: HTMLElement | undefined;
    let popup: HTMLElement | undefined;
    let timer = 0;
    const bounds = new view.ResizeObserver(() => position());
    const hide = () => {
        view.clearTimeout(timer);
        bounds.disconnect();
        timer = 0;
        if (anchor && popup) {
            const ids = (anchor.getAttribute("aria-describedby") ?? "").split(/\s+/).filter(id => id && id !== popup!.id);
            if (ids.length) anchor.setAttribute("aria-describedby", ids.join(" "));
            else anchor.removeAttribute("aria-describedby");
        }
        popup?.remove();
        popup = anchor = undefined;
    };
    const valid = () => anchor?.isConnected && anchor.ownerDocument === doc &&
        anchor.classList.contains("minimal") && !!anchor.dataset.minimalTooltip;
    const position = () => {
        if (!valid() || !anchor!.getClientRects().length) return hide();
        if (!popup) return;
        const fullscreen = doc.fullscreenElement;
        const host = fullscreen?.contains(anchor!) ? fullscreen : doc.body;
        if (popup.parentElement !== host) host.append(popup);
        if (popup.textContent !== anchor!.dataset.minimalTooltip) popup.textContent = anchor!.dataset.minimalTooltip!;
        const rect = anchor!.getBoundingClientRect();
        const zoom = Number(doc.documentElement.style.zoom) || 1;
        const width = view.innerWidth / zoom;
        const height = view.innerHeight / zoom;
        const top = rect.top / zoom - popup.offsetHeight - 4;
        popup.style.left = Math.max(8, Math.min(width - popup.offsetWidth - 8,
            (rect.left + rect.width / 2) / zoom - popup.offsetWidth / 2)) + "px";
        popup.style.top = Math.max(8, Math.min(height - popup.offsetHeight - 8,
            top >= 8 ? top : rect.bottom / zoom + 4)) + "px";
    };
    doc.addEventListener("pointerover", event => {
        if (event.pointerType === "touch") return;
        const tile = (event.target as Element).closest?.<HTMLElement>(".minimal[data-minimal-tooltip]");
        if (!tile || tile === anchor) return;
        hide();
        anchor = tile;
        timer = view.setTimeout(() => {
            timer = 0;
            if (!valid()) return hide();
            popup = doc.createElement("span");
            popup.className = "media-tile-tooltip";
            popup.id = "media-tile-tooltip-" + ++tooltipId;
            popup.setAttribute("role", "tooltip");
            anchor!.setAttribute("aria-describedby", [anchor!.getAttribute("aria-describedby"), popup.id].filter(Boolean).join(" "));
            position();
            if (anchor) bounds.observe(anchor);
        }, 300);
    });
    doc.addEventListener("pointerout", event => {
        if (anchor && !anchor.contains(event.relatedTarget as Node | null)) hide();
    });
    doc.addEventListener("scroll", hide, true);
    doc.addEventListener("pointerdown", hide, true);
    doc.addEventListener("pointercancel", hide, true);
    doc.addEventListener("keydown", hide, true);
    view.addEventListener("blur", hide);
    view.addEventListener("pagehide", hide);
    const tooltip = {update(tile: HTMLElement) { if (anchor === tile) position(); }};
    tileTooltips.set(doc, tooltip);
    return tooltip;
}

function updateTileTooltip(tile: HTMLElement) {
    const label = tile.querySelector<HTMLElement>(".media-participant-name");
    const name = label?.dataset.name;
    if (tile.classList.contains("minimal") && name) {
        const template = tile.dataset.source !== "screen_share" ? "%1" : label.dataset.ended === "true"
            ? tile.ownerDocument.documentElement.lang === "en" ? "%1 - Stream ended" : "%1 - трансляция завершена"
            : tileText("%1 ведёт трансляцию");
        tile.dataset.minimalTooltip = template.replace("%1", () => name);
    } else delete tile.dataset.minimalTooltip;
    tileTooltip(tile.ownerDocument).update(tile);
}

export function tileLabel(label: HTMLElement, name: string, local: boolean, voice?: string, stream = false, ended = false) {
    const text = name + (local ? " (вы)" : "");
    const state = stream ? ended ? "screen-ended" : "screen" : voice || "active";
    if (label.dataset.text === text && label.dataset.state === state) return;
    label.dataset.text = text;
    label.dataset.state = state;
    label.dataset.name = name;
    label.dataset.ended = String(ended);
    label.classList.add("media-participant-name");
    const doc = label.ownerDocument;
    const icons = doc.createElement("span");
    icons.className = "media-participant-indicators";
    const add = (icon: string, hint: string) => {
        const svg = doc.createElementNS("http://www.w3.org/2000/svg", "svg");
        svg.setAttribute("aria-label", hint);
        const use = doc.createElementNS(svg.namespaceURI!, "use");
        use.setAttribute("href", "#i-" + icon);
        svg.append(use);
        icons.append(svg);
    };
    if (stream) add("screen", "Трансляция экрана");
    else if (voice === "muted" || voice === "deafened") {
        add("mic-off", "Микрофон отключён");
        if (voice === "deafened") add("headphones-off", "Наушники отключены");
    }
    const title = doc.createElement("span");
    title.className = "tile-title";
    title.textContent = text;
    label.replaceChildren(icons, title);
    if (stream && !ended) {
        const live = doc.createElement("span");
        live.className = "live-badge";
        live.textContent = tileText("В ЭФИРЕ");
        label.append(live);
    }
    const tile = label.closest<HTMLElement>(".media-participant-tile, .media-stream-tile");
    if (tile) updateTileTooltip(tile);
}

// Tiles.cpp places each stream immediately after its owner, independently of
// the order in which the video tracks arrived. Keep playing nodes in place.
export function orderTiles(tiles: HTMLElement[], participants: readonly {identity: string}[]) {
    const order = new Map(participants.map((person, i) => [person.identity, i]));
    const rank = (tile: HTMLElement) => 2 * (order.get(tile.dataset.identity!) ?? order.size)
        + Number(tile.dataset.source === "screen_share");
    tiles.sort((a, b) => rank(a) - rank(b));
}

// Measure the rendered, localized button only when it or its container
// changes size. Reading scrollWidth for every tile forces a layout per tile.
export function fitWatchActions(row: HTMLElement, watch: HTMLButtonElement, alongside: HTMLButtonElement) {
    const observer = new ResizeObserver(() => {
        if (row.clientWidth) alongside.hidden = row.clientWidth < watch.scrollWidth + 8 + watch.offsetHeight;
    });
    observer.observe(row);
    observer.observe(watch);
}

export function sizeTile(tile: HTMLElement, width: number, height: number) {
    const minimal = height < 72 || width < 120;
    const stream = tile.dataset.source === "screen_share";
    tile.classList.toggle("minimal", minimal);
    tile.classList.toggle("compact", height < 144);
    tile.classList.toggle("tiny", height < 36);
    if (stream) {
        tile.classList.toggle("short", height < 80);

    }
    const size = !stream ? Math.min(width, height) * (minimal ? .5 : .4)
        : minimal ? Math.max(16, Math.min(height * .45, 28))
        : Math.max(24, Math.min(88, height * (height < 144 ? .32 : .26)));
    tile.style.setProperty("--tile-avatar", Math.round(size) + "px");
    updateTileTooltip(tile);
}
