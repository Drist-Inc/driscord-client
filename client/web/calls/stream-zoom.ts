// ZoomArea.qml receives high resolution pixel deltas for touchpads, and
// angle deltas (120 per notch) for a wheel. DOM WheelEvent combines both.
export function streamWheel(deltaX: number, deltaY: number, mode: number, ctrl: boolean) {
    const notch = mode === 1 ? 3 : mode === 2 ? 1 : deltaY % 120 === 0 ? 120 : 100;
    if (!ctrl && (deltaX || (mode === 0 && deltaY % notch !== 0)))
        return { dx: -deltaX, dy: -deltaY, factor: 1 };
    const angle = mode === 0 && deltaY % notch !== 0 ? -deltaY : -120 * deltaY / notch;
    return { dx: 0, dy: 0, factor: Math.pow(1.0015, angle) };
}

export type TileSize = { width: number; height: number };

export function videoViewport(width: number, height: number, scale: number, view: Window, share: boolean) {
    const dpr = view.devicePixelRatio || 1;
    return {
        width: Math.ceil(Math.max(share ? view.screen.width : 0, width * scale) * dpr),
        height: Math.ceil(Math.max(share ? view.screen.height : 0, height * scale) * dpr),
    };
}

export function tileViewport(tile: HTMLElement, visible: boolean, scale: number, share: boolean, computed?: TileSize) {
    if (!visible) return { width: 0, height: 0 };
    const width = computed ? computed.width : tile.clientWidth;
    const height = computed ? computed.height : tile.clientHeight;
    return videoViewport(width, height, scale, tile.ownerDocument.defaultView!, share);
}

// Keep letterboxed content centred on each axis until it fills the tile.
export function clampPan(pan: number, view: number, size: number, scale: number) {
    const start = (view - size) / 2;
    return size * scale <= view ? view * (1 - scale) / 2
        : Math.max(view - (start + size) * scale, Math.min(-start * scale, pan));
}

type Point = { x: number; y: number };

export function streamZoom(card: HTMLElement, video: HTMLVideoElement, onScale: () => void) {
    const pointers = new Map<number, Point>();
    let scale = 1, x = 0, y = 0;
    let drag: (Point & { id: number }) | undefined;
    let pinch: (Point & { distance: number }) | undefined;
    let moved = false;
    const pill = card.ownerDocument.createElement("button");
    pill.type = "button";
    pill.className = "media-zoom-pill";
    pill.hidden = true;
    pill.onclick = event => { event.stopPropagation(); reset(); };
    card.append(pill);

    function paint(width?: number, height?: number) {
        const w = width ?? card.clientWidth, h = height ?? card.clientHeight;
        if (!w || !h || !video.videoWidth || !video.videoHeight) return;
        const aspect = video.videoWidth / video.videoHeight;
        x = clampPan(x, w, Math.min(w, h * aspect), scale);
        y = clampPan(y, h, Math.min(h, w / aspect), scale);
        const transform = scale > 1 ? `translate3d(${x}px,${y}px,0) scale(${scale})` : "";
        if (video.style.transform !== transform) {
            video.style.transformOrigin = "0 0";
            video.style.transform = transform;
        }
    }
    function zoomAt(point: Point, next: number, previous = point) {
        const z = Math.max(1, Math.min(4, next));
        x = point.x - (previous.x - x) * z / scale;
        y = point.y - (previous.y - y) * z / scale;
        const changed = scale !== z;
        scale = z;
        paint();
        if (!changed) return;
        card.classList.toggle("zoomed", scale > 1);
        pill.hidden = scale <= 1;
        pill.textContent = "%1% - сброс".replace("%1", String(Math.round(scale * 100)));
        onScale();
    }
    function reset() {
        pointers.clear();
        moved = false;
        drag = pinch = undefined;
        if (scale !== 1) zoomAt({x:0, y:0}, 1);
    }
    function point(event: MouseEvent) {
        const rect = card.getBoundingClientRect();
        // The page can have a separate UI zoom from the browser's page scale.
        return {x:(event.clientX - rect.left) * card.clientWidth / rect.width,
            y:(event.clientY - rect.top) * card.clientHeight / rect.height};
    }
    function center() {
        const [a, b] = pointers.values();
        return { x:(a.x + b.x) / 2, y:(a.y + b.y) / 2, distance:Math.hypot(b.x - a.x, b.y - a.y) };
    }
    function accepts(event: MouseEvent) {
        return card.classList.contains("expanded") && video.videoWidth > 0 &&
            !(event.target as Element).closest("button,.media-stream-stats,.media-stream-viewers-popup");
    }
    card.addEventListener("wheel", event => {
        if (!accepts(event)) return;
        const {dx, dy, factor} = streamWheel(event.deltaX, event.deltaY, event.deltaMode, event.ctrlKey);
        if (factor === 1 && scale === 1) return;
        event.preventDefault();
        if (factor !== 1) zoomAt(point(event), scale * factor);
        else { x += dx; y += dy; paint(); }
    }, { passive: false });
    card.addEventListener("pointerdown", event => {
        if (event.button !== 0 || !accepts(event) || pointers.size >= 2) return;
        if (!pointers.size) moved = false;
        if (event.pointerType !== "touch" && scale === 1) return;
        const p = point(event);
        pointers.set(event.pointerId, p);
        card.setPointerCapture(event.pointerId);
        if (pointers.size === 2) {
            moved = true;
            drag = undefined;
            pinch = center();
        } else if (scale > 1) drag = { id:event.pointerId, ...p };
        if (drag || pinch) event.preventDefault();
    });
    card.addEventListener("pointermove", event => {
        if (!pointers.has(event.pointerId)) return;
        const p = point(event);
        pointers.set(event.pointerId, p);
        if (pinch) {
            const next = center();
            if (pinch.distance > 0) zoomAt(next, scale * next.distance / pinch.distance, pinch);
            pinch = next;
        } else if (drag?.id === event.pointerId) {
            const dx = p.x - drag.x, dy = p.y - drag.y;
            if (!moved && Math.hypot(dx, dy) < 4) return;
            moved = true;
            drag = {id:event.pointerId, ...p};
            x += dx;
            y += dy;
            paint();
        } else return;
        event.preventDefault();
    });
    function release(event: PointerEvent) {
        if (!pointers.delete(event.pointerId)) return;
        drag = pinch = undefined;
        if (pointers.size && scale > 1) {
            const [id, p] = pointers.entries().next().value!;
            drag = {id, ...p};
        }
    }
    card.addEventListener("pointerup", release);
    card.addEventListener("pointercancel", release);
    card.addEventListener("lostpointercapture", release);
    video.addEventListener("resize", () => paint());
    video.addEventListener("emptied", reset);
    return { reset, paint, get scale() { return scale; }, get moved() { return moved; } };
}
