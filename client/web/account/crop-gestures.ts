import type { AvatarCrop } from "./avatar-crop.js";

// ZoomArea.qml works in the logical 320 px preview, even when the browser
// scales the whole page or the available width is smaller than the stage.
export function cropGestures(stage: HTMLElement, current: () => AvatarCrop | undefined, render: () => void) {
    type Point = { x: number; y: number };
    const pointers = new Map<number, Point>();
    const point = (event: MouseEvent) => {
        const bounds = stage.getBoundingClientRect();
        return {
            x: (event.clientX - bounds.left) * 320 / bounds.width,
            y: (event.clientY - bounds.top) * 320 / bounds.height,
        };
    };
    stage.onpointerdown = event => {
        if (!current() || event.button !== 0 || pointers.size >= 2) return;
        stage.setPointerCapture(event.pointerId);
        pointers.set(event.pointerId, point(event));
    };
    stage.onpointermove = event => {
        const crop = current();
        const last = pointers.get(event.pointerId);
        if (!crop || !last) return;
        const next = point(event);
        const dx = next.x - last.x, dy = next.y - last.y;
        pointers.set(event.pointerId, next);
        if (pointers.size === 1) {
            crop.pan(dx, dy);
        } else {
            const other = [...pointers.values()].find(p => p !== next)!;
            const distance = (p: Point) => Math.hypot(p.x - other.x, p.y - other.y);
            const before = distance(last);
            if (before) crop.zoomAt((last.x + other.x) / 2, (last.y + other.y) / 2, distance(next) / before);
            crop.pan(dx / 2, dy / 2);
        }
        render();
    };
    stage.onlostpointercapture = event => { pointers.delete(event.pointerId); };
    stage.ondblclick = () => {
        current()?.reset();
        render();
    };
    stage.onwheel = event => {
        const crop = current();
        if (!crop) return;
        event.preventDefault();
        const step = Math.abs(event.deltaY);
        // As in the lightbox, treat continuous pixel deltas as trackpad panning.
        const pixels = event.deltaMode === WheelEvent.DOM_DELTA_PIXEL;
        if (pixels && !event.ctrlKey && !event.metaKey && (event.deltaX || (step % 100 && step % 120))) {
            const scale = 320 / stage.getBoundingClientRect().width;
            crop.pan(-event.deltaX * scale, -event.deltaY * scale);
        } else {
            const unit = pixels ? (step % 100 === 0 ? 100 : 120) : 3;
            const p = point(event);
            crop.zoomAt(p.x, p.y, Math.pow(1.0015, -event.deltaY / unit * 120));
        }
        render();
    };
    return () => pointers.clear();
}
