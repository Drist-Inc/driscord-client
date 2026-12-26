import {setOverlaySettings} from "../settings.js";
import {
    constrainOverlayMove, constrainOverlayResize, measureOverlayHud, overlayResizeLimits, saveOverlayPlacement,
    type OverlayHudMetrics, type OverlayPoint, type OverlayRect, type RestoredOverlayGeometry,
} from "./overlay-geometry.js";

type Drag = {
    pointerId:number;
    edge:string;
    start:OverlayPoint;
    startRect:OverlayRect;
    rect:OverlayRect;
    area:OverlayRect;
    zoom:number;
    metrics:OverlayHudMetrics;
};

// The window survives toggling the editor. Save only once, on release, so a
// moving pointer never feeds stored coordinates back into the current drag.
export function overlayDrag(frame:HTMLElement, refresh:()=>void) {
    let active:Drag|undefined;
    let last:{area:OverlayRect; geometry:RestoredOverlayGeometry; zoom:number}|undefined;

    function clear(commit:boolean) {
        const drag = active;
        if (!drag) return;
        active = undefined;
        frame.classList.remove("dragging");
        if (frame.hasPointerCapture(drag.pointerId)) frame.releasePointerCapture(drag.pointerId);
        if (!commit) return;
        const placement = saveOverlayPlacement(drag.rect, drag.area, drag.metrics, !!drag.edge);
        if (placement) setOverlaySettings(placement);
        else refresh();
    }
    frame.addEventListener("pointerdown", event => {
        if (!last || !last.geometry.metrics.padding || event.button !== 0 || active ||
            !(event.target instanceof Element) || event.target.closest("button")) return;
        const edge = event.target.closest<HTMLElement>("[data-edge]")?.dataset.edge ?? "";
        const {area, geometry, zoom} = last;
        const {x, y, width, height, metrics} = geometry;
        const rect = {x, y, width, height};
        frame.setPointerCapture(event.pointerId);
        active = {pointerId:event.pointerId, edge, start:{x:event.clientX, y:event.clientY},
            startRect:rect, rect, area, zoom, metrics};
        frame.classList.toggle("dragging", !edge);
        event.preventDefault();
    });
    frame.addEventListener("pointermove", event => {
        if (!active || active.pointerId !== event.pointerId) return;
        const {start, startRect, zoom, edge, area, metrics} = active;
        const delta = {x:(event.clientX - start.x) / zoom, y:(event.clientY - start.y) / zoom};
        active.rect = edge ? constrainOverlayResize(startRect, delta, {
            left:edge.includes("w"), right:edge.includes("e"), top:edge.includes("n"), bottom:edge.includes("s"),
        }, area, overlayResizeLimits(area, metrics, true)) : constrainOverlayMove(startRect, delta, area);
        refresh();
    });
    function finish(event:PointerEvent) {
        if (active?.pointerId === event.pointerId) clear(true);
    }
    frame.addEventListener("pointerup", finish);
    frame.addEventListener("pointercancel", finish);
    frame.addEventListener("lostpointercapture", finish);
    window.addEventListener("blur", () => clear(true));

    function layout(area:OverlayRect, geometry:RestoredOverlayGeometry, zoom:number,
                    options:{participantCount:number; disconnected:boolean; handleAbove:boolean}) {
        last = {area, geometry, zoom};
        if (!active) return {rect:geometry, metrics:geometry.metrics};
        const {rect} = active;
        const {padding, chromeHeight} = geometry.metrics;
        const metrics = measureOverlayHud({...options, editing:true,
            viewportWidth:rect.width - 2 * padding, viewportHeight:rect.height - chromeHeight,
            areaHeight:area.height, boundsHeight:geometry.bounds.height,
        });
        rect.height = metrics.height + chromeHeight;
        rect.y = Math.min(rect.y, area.y + area.height - rect.height);
        active.metrics = metrics;
        return {rect, metrics};
    }
    return {layout, finish:() => clear(true)};
}
