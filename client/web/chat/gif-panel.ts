import type { GifFileUpdate, GifUploadUpdate, SavedGif, SavedGifsUpdate } from "../driscord_web.js";

export type GifActions = {
    action(name: string, id?: string, value?: string): void;
    writable(): boolean;
    idle(): boolean;
    upload(file: File): void;
    saved(): SavedGifsUpdate | undefined;
    progress(): GifUploadUpdate | undefined;
};

function node<K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string, doc: Document = document): HTMLElementTagNameMap[K] {
    const result = doc.createElement(tag);
    if (cls) result.className = cls;
    return result;
}

export function fitGifs(items: readonly {width?:number;height?:number}[], width: number) {
    if (!items.length || width <= 0) return {height:0,widths:[] as number[]};
    const ratios = items.map(item => item.width && item.height ? item.width / item.height : 1);
    const sum = ratios.reduce((total, ratio) => total + ratio, 0);
    const room = width - 4 * (items.length - 1);
    const cap = (width - 8) / 3;
    const height = items.length === 3 ? room / sum : Math.min(cap, room / sum);
    const widths = ratios.map(ratio => Math.floor(ratio * height));
    if (items.length === 3) widths[widths.length - 1] = room - widths.slice(0, -1).reduce((total, value) => total + value, 0);
    return {height:Math.round(height),widths};
}

export function uploadStatus(update?: GifUploadUpdate) {
    switch (update?.state) {
        case "failed": return "Не удалось загрузить GIF. Попробуйте ещё раз.";
        case "quota": return "Дневной лимит загрузки исчерпан";
        case "full": return "У вас уже сохранено 1000 GIF";
        case "unsupported": return "Выберите файл GIF или MP4";
        case "tooLarge": return "Размер файлов не должен превышать %1".replace("%1", update.maxMiB + " " + "МБ");
        case "uploading": return update.progress >= 1 ? "Обработка анимации…" :
            update.progress > 0 ? "Загрузка… %1%".replace("%1", String(Math.round(update.progress * 100))) : "Загрузка…";
        default: return "GIF или MP4. MP4 воспроизводится как GIF без звука.";
    }
}

// GifPicker.qml is loaded only while its tab is active. The upload belongs
// to Messages and continues even if the user dismisses the picker.
export function mountGifs(gifPanel: HTMLElement, dialog: HTMLDialogElement, actions: GifActions) {
    const {action} = actions;
    const doc = gifPanel.ownerDocument;
    const windowRef = doc.defaultView!;
    const createNode = <K extends keyof HTMLElementTagNameMap>(tag: K, cls?: string) => node(tag, cls, doc);
    const gifUrls = new Map<string, { preview?: string; source?: string }>();
    const gifRequests = new Map<string, Set<string>>();
    let gifGridResizeObserver: ResizeObserver | undefined;
    let rows: HTMLElement | undefined;
    let spacer: HTMLElement | undefined;
    let savedItems: SavedGif[] = [];
    let savedLoaded: boolean | undefined;
    let rowMetrics: {top:number;height:number;widths:number[]}[] = [];
    let focusedGifId: string | undefined;
    let focusedControl: "send" | "remove" = "send";
    const gifProgress = new Map<string, number>();
    const renderedRows = new Map<number, HTMLElement>();
    let disposed = false;

    const picker = createNode("input");
    picker.type = "file";
    picker.accept = ".gif,.mp4";
    picker.hidden = true;
    const bar = createNode("div", "gif-upload");
    const track = createNode("div", "gif-upload-track");
    track.setAttribute("role", "progressbar");
    track.ariaLabel = "Загрузить GIF";
    const fill = createNode("span");
    track.append(fill);
    const upload = createNode("button");
    upload.type = "button";
    upload.textContent = "Загрузить GIF";
    upload.ariaLabel = "Загрузить GIF или MP4";
    const cancel = createNode("button");
    cancel.type = "button";
    cancel.textContent = "Отмена";
    cancel.onclick = () => action("cancelGifUpload");
    const status = createNode("span", "gif-upload-status");
    status.setAttribute("role", "status");
    bar.append(track, upload, cancel, status, picker);
    const grid = createNode("div", "gif-grid");
    grid.tabIndex = -1;
    grid.style.position = "relative";
    const virtualSpacer = createNode("div", "gif-virtual-spacer");
    virtualSpacer.ariaHidden = "true";
    grid.append(virtualSpacer);
    virtualSpacer.style.flex = "none";
    virtualSpacer.style.pointerEvents = "none";
    rows = grid;
    spacer = virtualSpacer;
    grid.addEventListener("scroll", () => renderVisibleGifRows(grid), {passive:true});
    grid.addEventListener("focusin", event => {
        const target = event.target instanceof windowRef.Element ? event.target : undefined;
        const tile = target?.closest<HTMLElement>(".gif-tile");
        if (tile?.dataset.gifId) {
            focusedGifId = tile.dataset.gifId;
            focusedControl = target?.closest(".gif-remove") ? "remove" : "send";
        }
    });
    grid.addEventListener("keydown", event => {
        if (event.key !== "Tab") return;
        const target = event.target instanceof windowRef.Element ? event.target : undefined;
        const control = target?.closest<HTMLElement>(".gif-send,.gif-remove");
        const tile = control?.closest<HTMLElement>(".gif-tile");
        const index = tile?.dataset.gifIndex ? Number(tile.dataset.gifIndex) : savedItems.findIndex(item => item.id === focusedGifId);
        let nextIndex = index;
        let nextControl: "send" | "remove" = event.shiftKey ? "remove" : "send";
        if (control?.classList.contains("gif-remove") && !event.shiftKey) nextIndex = index + 1;
        else if (control?.classList.contains("gif-send") && event.shiftKey) nextIndex = index - 1;
        else if (!control && event.target === grid) nextIndex = index + (event.shiftKey ? -1 : 1);
        else return;
        if (nextIndex < 0 || nextIndex >= savedItems.length) return;
        event.preventDefault();
        focusGif(nextIndex,nextControl);
    });
    gifPanel.replaceChildren(grid,bar);
    upload.onclick = () => {
        if (!actions.writable()) return;
        grid.focus({preventScroll:true});
        picker.click();
    };
    picker.onchange = () => {
        const file = picker.files?.[0];
        picker.value = "";
        if (!disposed && file && actions.writable() && dialog.open) actions.upload(file);
    };
    function updateUpload() {
        const data = actions.progress();
        const busy = data?.state === "uploading";
        const percent = Math.round(100 * Math.max(0, Math.min(1, data?.progress ?? 0)));
        upload.disabled = busy || !actions.writable();
        cancel.hidden = !busy;
        track.style.visibility = busy ? "visible" : "hidden";
        if (percent > 0) track.setAttribute("aria-valuenow", String(percent));
        else track.removeAttribute("aria-valuenow");
        fill.style.width = percent + "%";
        status.classList.toggle("failed", !!data && !busy && data.state !== "idle");
        status.textContent = uploadStatus(data);
    }
    function releaseGif(id: string) {
        const urls = gifUrls.get(id);
        if (urls?.preview) windowRef.URL.revokeObjectURL(urls.preview);
        if (urls?.source) windowRef.URL.revokeObjectURL(urls.source);
        gifUrls.delete(id);
    }

    function releaseGifs() {
        for (const id of gifUrls.keys()) releaseGif(id);
        gifRequests.clear();
        gifProgress.clear();
    }

    function detachGifMedia(tile: HTMLElement) {
        const movie = tile.querySelector<HTMLVideoElement>(".gif-movie");
        movie?.pause();
        for (const media of tile.querySelectorAll<HTMLImageElement | HTMLVideoElement>(".gif-preview,.gif-source,.gif-movie")) {
            media.removeAttribute("src");
            if (media instanceof HTMLVideoElement) media.load();
        }
        delete tile.dataset.moving;
    }

    function leaveGif(tile: HTMLElement) {
        const id = tile.dataset.gifId;
        if (!id) return;
        cancelGif(tile, "preview");
        cancelGif(tile, "source");
        detachGifMedia(tile);
        releaseGif(id);
    }

    function applyGifMedia(tile: HTMLElement, item: SavedGif) {
        const media = gifUrls.get(item.id);
        const preview = tile.querySelector<HTMLImageElement>(".gif-preview");
        const still = tile.querySelector<HTMLImageElement>(".gif-source");
        const movie = tile.querySelector<HTMLVideoElement>(".gif-movie");
        if (preview && media?.preview) preview.src = media.preview;
        if (item.kind === "gif" && still && media?.source) {
            still.src = media.source;
            still.onload = () => { tile.dataset.moving = "true"; };
            still.onerror = () => { delete tile.dataset.moving; };
        } else if (item.kind === "animation" && movie && media?.source) {
            if (movie.src !== media.source) {
                movie.src = media.source;
                void movie.play().catch(() => {});
            }
        }
    }

    function requestGif(tile: HTMLElement, part: "preview" | "source") {
        const id = tile.dataset.gifId;
        if (!id) return;
        const requests = gifRequests.get(id) ?? new Set<string>();
        if (requests.has(part) || (part === "preview" ? gifUrls.get(id)?.preview : gifUrls.get(id)?.source)) return;
        requests.add(part);
        gifRequests.set(id, requests);
        action("fetchGif", id, part);
    }

    function cancelGif(tile: HTMLElement, part: "preview" | "source") {
        const id = tile.dataset.gifId;
        const requests = id ? gifRequests.get(id) : undefined;
        if (!id || !requests?.delete(part)) return;
        if (!requests.size) gifRequests.delete(id);
        action("cancelGif", id, part);
    }

    function updateGifFile(update: GifFileUpdate) {
        if (!update.preview) gifProgress.set(update.id, update.ready ? -1 : update.progress);
        const tile = gifPanel?.querySelector<HTMLElement>(`.gif-tile[data-gif-id="${windowRef.CSS.escape(update.id)}"]`);
        if (!tile) return;
        const part = update.preview ? "preview" : "source";
        if (update.ready || update.progress < 0) {
            const requests = gifRequests.get(update.id);
            requests?.delete(part);
            if (!requests?.size) gifRequests.delete(update.id);
        }
        const progress = tile.querySelector<HTMLElement>(".gif-progress");
        const value = update.ready ? -1 : update.progress;
        tile.dataset[update.preview ? "previewProgress" : "sourceProgress"] = String(value);
        if (progress && !update.preview) {
            progress.hidden = value < 0;
            progress.style.width = `${Math.max(0, Math.min(1, value)) * 100}%`;
        }
    }

    function updateGifMedia(id: string, preview: boolean, blob: Blob) {
        if (disposed || !dialog.open || !gifPanel.isConnected) return;
        const tile = gifPanel.querySelector<HTMLElement>(`.gif-tile[data-gif-id="${windowRef.CSS.escape(id)}"]`);
        if (!tile) return;
        const urls = gifUrls.get(id) ?? {};
        const previous = preview ? urls.preview : urls.source;
        if (previous) windowRef.URL.revokeObjectURL(previous);
        const url = windowRef.URL.createObjectURL(blob);
        if (preview) urls.preview = url;
        else urls.source = url;
        gifUrls.set(id, urls);
        const item = savedItems[Number(tile.dataset.gifIndex)];
        if (item?.id === id) applyGifMedia(tile, item);
        const requests = gifRequests.get(id);
        requests?.delete(preview ? "preview" : "source");
        if (!requests?.size) gifRequests.delete(id);
    }

    function makeGifTile(item: SavedGif, index: number, height: number, width: number) {
        const {id} = item;
        const tile = createNode("div", "gif-tile");
        tile.dataset.gifId = id;
        tile.dataset.gifIndex = String(index);
        tile.style.width = `${width}px`;
        tile.style.height = `${height}px`;
        const send = createNode("button", "gif-send");
        send.type = "button";
        send.dataset.gif = "gif-" + id;
        send.ariaLabel = "Отправить GIF";
        send.title = send.ariaLabel;
        send.onclick = () => {
            if (!actions.writable() || !actions.idle()) return;
            action("sendGif", id);
            dialog.close();
        };
        send.onkeydown = event => {
            if (event.key !== "Delete") return;
            event.preventDefault();
            event.stopPropagation();
            action("removeGif", id);
        };
        const preview = createNode("img", "gif-preview");
        preview.alt = "GIF";
        preview.addEventListener("load", () => { if (rows) layoutVirtualGrid(rows); });
        const source = createNode("img", "gif-source");
        source.alt = "";
        const movie = createNode("video", "gif-movie");
        movie.muted = true;
        movie.loop = true;
        movie.autoplay = true;
        movie.playsInline = true;
        movie.onplaying = () => { tile.dataset.moving = "true"; };
        movie.onerror = () => { delete tile.dataset.moving; };
        send.append(preview, source, movie);
        const progress = createNode("span", "gif-progress");
        const value = gifProgress.get(id) ?? -1;
        progress.hidden = value < 0;
        progress.style.width = `${Math.max(0, Math.min(1, value)) * 100}%`;
        const remove = createNode("button", "gif-remove");
        remove.type = "button";
        remove.title = remove.ariaLabel = "Удалить из сохранённых GIF";
        const close = doc.createElementNS("http://www.w3.org/2000/svg", "svg");
        close.setAttribute("aria-hidden", "true");
        const use = doc.createElementNS(close.namespaceURI, "use");
        use.setAttribute("href", "#i-close");
        close.append(use);
        remove.append(close);
        remove.onclick = event => {
            event.stopPropagation();
            action("removeGif", id);
        };
        tile.append(send, progress, remove);
        applyGifMedia(tile, item);
        requestGif(tile, "preview");
        requestGif(tile, "source");
        return tile;
    }

    function renderVisibleGifRows(grid: HTMLElement) {
        if (disposed || rows !== grid || !spacer) return;
        const viewportHeight = grid.clientHeight;
        if (!viewportHeight || !rowMetrics.length) {
            for (const [index, row] of renderedRows) {
                for (const tile of row.querySelectorAll<HTMLElement>(".gif-tile")) leaveGif(tile);
                row.remove();
                renderedRows.delete(index);
            }
            return;
        }
        const startY = grid.scrollTop, endY = startY + viewportHeight;
        let low = 0, high = rowMetrics.length;
        while (low < high) {
            const middle = (low + high) >>> 1;
            if (rowMetrics[middle].top + rowMetrics[middle].height <= startY) low = middle + 1;
            else high = middle;
        }
        const visible = new Set<number>();
        for (let index = low; index < rowMetrics.length && rowMetrics[index].top < endY; ++index) visible.add(index);
        for (const [index, row] of renderedRows) {
            if (visible.has(index)) continue;
            if (row.contains(doc.activeElement)) grid.focus({preventScroll:true});
            for (const tile of row.querySelectorAll<HTMLElement>(".gif-tile")) leaveGif(tile);
            row.remove();
            renderedRows.delete(index);
        }
        for (const index of visible) {
            const metric = rowMetrics[index], start = index * 3;
            const existing = renderedRows.get(index);
            const row = existing ?? createNode("div", "gif-row");
            // Resize visible media in place, keeping playback, focus and requests intact.
            if (existing && row.dataset.metric === `${metric.top}:${metric.height}:${metric.widths}`) continue;
            row.dataset.metric = `${metric.top}:${metric.height}:${metric.widths}`;
            row.style.position = "absolute";
            row.style.left = "0";
            row.style.top = `${metric.top}px`;
            row.style.width = `${metric.widths.reduce((sum, width) => sum + width, 0) + 4 * (metric.widths.length - 1)}px`;
            row.style.height = `${metric.height}px`;
            if (existing) {
                for (let offset = 0; offset < metric.widths.length; ++offset) {
                    const tile = row.children[offset] as HTMLElement;
                    tile.style.width = `${metric.widths[offset]}px`;
                    tile.style.height = `${metric.height}px`;
                }
                continue;
            }
            for (let offset = 0; offset < metric.widths.length; ++offset)
                row.append(makeGifTile(savedItems[start + offset], start + offset, metric.height, metric.widths[offset]));
            grid.append(row);
            renderedRows.set(index, row);
        }
        if (doc.activeElement === grid && focusedGifId) {
            const tile = grid.querySelector<HTMLElement>(`.gif-tile[data-gif-id="${windowRef.CSS.escape(focusedGifId)}"]`);
            tile?.querySelector<HTMLButtonElement>(focusedControl === "remove" ? ".gif-remove" : ".gif-send")?.focus({preventScroll:true});
        }
    }

    function layoutVirtualGrid(grid: HTMLElement, requestedScrollTop = grid.scrollTop) {
        if (rows !== grid || !spacer) return;
        const width = grid.clientWidth;
        if (!width) {
            for (const [index,row] of renderedRows) {
                for (const tile of row.querySelectorAll<HTMLElement>(".gif-tile")) leaveGif(tile);
                row.remove();
                renderedRows.delete(index);
            }
            return;
        }
        const measure = (contentWidth: number) => {
            const metrics: {top:number;height:number;widths:number[]}[] = [];
            let top = 0;
            for (let start = 0; start < savedItems.length; start += 3) {
                const fit = fitGifs(savedItems.slice(start, start + 3), contentWidth);
                metrics.push({top,height:fit.height,widths:fit.widths});
                top += fit.height + 4;
            }
            return {metrics,totalHeight:Math.max(0,top - (metrics.length ? 4 : 0))};
        };
        let measured = measure(width);
        if (measured.totalHeight > grid.clientHeight) measured = measure(Math.max(0,width - 8));
        rowMetrics = measured.metrics;
        spacer.style.height = `${measured.totalHeight}px`;
        spacer.style.width = "1px";
        grid.scrollTop = Math.min(requestedScrollTop, Math.max(0,measured.totalHeight - grid.clientHeight));
        renderVisibleGifRows(grid);
    }

    function focusGif(index: number, control: "send" | "remove") {
        const grid = rows;
        if (!grid || index < 0 || index >= savedItems.length) return;
        focusedGifId = savedItems[index].id;
        focusedControl = control;
        const metric = rowMetrics[Math.floor(index / 3)];
        if (metric) grid.scrollTop = metric.top;
        renderVisibleGifRows(grid);
        windowRef.requestAnimationFrame(() => {
            const tile = grid.querySelector<HTMLElement>(`.gif-tile[data-gif-id="${windowRef.CSS.escape(focusedGifId ?? "")}"]`);
            tile?.querySelector<HTMLButtonElement>(control === "remove" ? ".gif-remove" : ".gif-send")?.focus({preventScroll:true});
        });
    }

    function updateGifs(update: SavedGifsUpdate) {
        if (disposed || !rows || !spacer) return;
        const grid = rows;
        const scrollTop = grid.scrollTop;
        const active = doc.activeElement instanceof windowRef.HTMLElement ? doc.activeElement : undefined;
        const activeTile = active?.closest<HTMLElement>(".gif-tile");
        const hadFocus = grid === active || (active !== undefined && grid.contains(active));
        const sameItems = savedItems.length === update.items.length && savedItems.every((item,index) => {
            const next = update.items[index];
            return item.id === next.id && item.kind === next.kind && item.size === next.size && item.width === next.width && item.height === next.height;
        });
        if (savedLoaded === update.loaded && sameItems) return;
        savedLoaded = update.loaded;
        if (activeTile?.dataset.gifId) {
            focusedGifId = activeTile.dataset.gifId;
            focusedControl = active?.classList.contains("gif-remove") ? "remove" : "send";
        }
        const oldFocusIndex = focusedGifId ? savedItems.findIndex(item => item.id === focusedGifId) : -1;
        const activeIds = new Set(update.items.map(item => item.id));
        for (const id of new Set([...gifUrls.keys(), ...gifRequests.keys(), ...gifProgress.keys()])) {
            if (activeIds.has(id)) continue;
            const tile = grid.querySelector<HTMLElement>(`.gif-tile[data-gif-id="${windowRef.CSS.escape(id)}"]`);
            if (tile) detachGifMedia(tile);
            for (const part of gifRequests.get(id) ?? []) action("cancelGif", id, part);
            gifRequests.delete(id);
            gifProgress.delete(id);
            releaseGif(id);
        }
        savedItems = update.items.slice();
        if (focusedGifId && !activeIds.has(focusedGifId))
            focusedGifId = savedItems.length ? savedItems[Math.min(Math.max(0,oldFocusIndex),savedItems.length-1)].id : undefined;
        for (const [index, row] of renderedRows) {
            for (const movie of row.querySelectorAll<HTMLVideoElement>("video")) movie.pause();
            row.remove();
            renderedRows.delete(index);
        }
        grid.querySelector(".gif-empty")?.remove();
        spacer.hidden = !savedItems.length;
        if (!savedItems.length) {
            const empty = createNode("p", "gif-empty");
            empty.textContent = update.loaded
                ? "Загрузите GIF или MP4, добавьте GIF в избранное в чате или отправьте его боту в Telegram, чтобы сохранить здесь"
                : "Загрузка…";
            grid.append(empty);
        }
        if (hadFocus) grid.focus({preventScroll:true});
        layoutVirtualGrid(grid,scrollTop);
        gifGridResizeObserver?.disconnect();
        if ("ResizeObserver" in windowRef) {
            gifGridResizeObserver = new windowRef.ResizeObserver(() => layoutVirtualGrid(grid));
            gifGridResizeObserver.observe(grid);
        }
    }

    updateUpload();
    updateGifs(actions.saved() ?? {items:[],loaded:false});
    return {
        updateUpload, updateGifs, updateGifFile, updateGifMedia,
        focusGrid: () => grid.focus({preventScroll:true}),
        dispose() {
            if (disposed) return;
            disposed = true;
            gifGridResizeObserver?.disconnect();
            for (const tile of gifPanel.querySelectorAll<HTMLElement>(".gif-tile")) leaveGif(tile);
            for (const [id, requests] of gifRequests)
                for (const part of requests) action("cancelGif", id, part);
            releaseGifs();
            gifPanel.replaceChildren();
        },
    };
}
