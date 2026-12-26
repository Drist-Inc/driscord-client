import type {SpaceMap} from "../space.js";

// Center the union of all floors relative to the selected floor.
export function spaceViewport(canvas: HTMLElement, onScroll: () => void) {
    const viewport = document.createElement("div");
    viewport.className = "space-viewport";
    const content = document.createElement("div");
    content.className = "space-extent";
    content.append(canvas);
    viewport.append(content);
    viewport.onscroll = onScroll;
    const center = () => {
        viewport.scrollLeft = (viewport.scrollWidth - viewport.clientWidth) / 2;
        viewport.scrollTop = (viewport.scrollHeight - viewport.clientHeight) / 2;
    };
    new ResizeObserver(center).observe(viewport);
    let extentWidth = 0, extentHeight = 0;
    let start: {x:number; y:number; left:number; top:number; id:number} | undefined;
    let dragged = false;
    viewport.addEventListener("click", event => {
        // A captured pan can end on the viewport, where a room click adds
        // a vertex even when there is no active tile under the pointer.
        if (dragged && event.detail) event.stopImmediatePropagation();
    }, true);
    viewport.onpointerdown = event => {
        dragged = false;
        if (event.button !== 0 || event.pointerType !== "mouse" || viewport.classList.contains("painting")) return;
        if (viewport.scrollWidth <= viewport.clientWidth && viewport.scrollHeight <= viewport.clientHeight) return;
        start = {id:event.pointerId, x:event.clientX, y:event.clientY, left:viewport.scrollLeft, top:viewport.scrollTop};
    };
    viewport.onpointermove = event => {
        if (start?.id !== event.pointerId) return;
        if (!(event.buttons & 1)) { start = undefined; return; }
        const dx = event.clientX - start.x, dy = event.clientY - start.y;
        if (!viewport.hasPointerCapture(event.pointerId)) {
            if (Math.hypot(dx, dy) < 8) return;
            viewport.setPointerCapture(event.pointerId);
            dragged = true;
        }
        const scale = Number(document.documentElement.style.zoom) || 1;
        viewport.scrollTo(start.left - dx / scale, start.top - dy / scale);
    };
    viewport.onpointerup = viewport.onpointercancel = viewport.onlostpointercapture = () => { start = undefined; };
    return {
        element: viewport,
        layout(maps: SpaceMap[], target: SpaceMap,
               project: (map:SpaceMap, x:number, y:number)=>{x:number; y:number},
               zoom: number, monitorPadding: number, painting: boolean) {
            let left = target.originX, top = target.originY;
            let right = left + target.width, bottom = top + target.height;
            let floorPadding = 0;
            for (const map of maps) {
                left = Math.min(left, map.originX);
                top = Math.min(top, map.originY);
                right = Math.max(right, map.originX + map.width);
                bottom = Math.max(bottom, map.originY + map.height);
                floorPadding = Math.max(floorPadding, Math.abs(map.offset - target.offset));
            }
            const span = right - left + bottom - top;
            const width = Math.ceil((span * 32 + 128) * zoom);
            const height = Math.ceil((span * 16 + 224 + floorPadding * 2 + monitorPadding) * zoom);
            const projected = project(target, (left + right) / 2, (top + bottom) / 2);
            canvas.style.left = `calc(50% - ${projected.x * zoom}px)`;
            canvas.style.top = `calc(50% + ${(monitorPadding / 2 - projected.y) * zoom}px)`;
            viewport.classList.toggle("painting", painting);
            if (width === extentWidth && height === extentHeight) return;
            content.style.width = width + "px";
            content.style.height = height + "px";
            if (width !== extentWidth) viewport.scrollLeft = (viewport.scrollWidth - viewport.clientWidth) / 2;
            if (height !== extentHeight) viewport.scrollTop = (viewport.scrollHeight - viewport.clientHeight) / 2;
            extentWidth = width;
            extentHeight = height;
        },
        reset() { extentWidth = extentHeight = 0; start = undefined; },
    };
}
