import type {SpaceAction} from "../space.js";

// Capture on the view: the cell and wall elements are replaced as the draft changes.
export function trackStroke(view: HTMLElement, viewport: HTMLElement, action: SpaceAction,
                            tool: () => string | undefined,
                            sample: (target: HTMLElement, event: PointerEvent, first: boolean) => string | undefined,
                            wallAt?: (event: PointerEvent, viewport: HTMLElement) => HTMLElement | undefined) {
    let active: {pointer: number; tool: string; last?: string} | undefined;
    function finish() {
        if (!active) return;
        const {pointer, last} = active;
        active = undefined;
        if (view.hasPointerCapture(pointer)) view.releasePointerCapture(pointer);
        if (last !== undefined) action("space.edit.stroke.end");
    }
    function move(event: PointerEvent) {
        if (!active || active.pointer !== event.pointerId) return;
        if (!(event.buttons & 1) || active.tool !== tool()) return finish();
        let hit = document.elementFromPoint(event.clientX, event.clientY)
            ?.closest<HTMLElement>(".space-cell[data-floor], .space-wall[data-axis]");
        if (wallAt && hit?.matches(".space-wall")) {
            hit = wallAt(event, viewport) ?? document.elementsFromPoint(event.clientX, event.clientY)
                .find(e => e.matches(".space-cell[data-floor]")) as HTMLElement | undefined;
        }
        const first = active.last === undefined;
        // A straight wall follows the initial edge even outside the floor.
        if ((!hit || !viewport.contains(hit)) && active.tool !== "paint" && (first || active.tool !== "draw")) return;
        const point = sample(hit ?? viewport, event, first);
        if (point === undefined || point === active.last) return;
        active.last = point;
        action(first ? "space.edit.stroke.begin" : "space.edit.stroke.sample", active.tool, point);
    }
    viewport.addEventListener("pointerdown", event => {
        if (!event.isPrimary || event.button !== 0 || active) return;
        const brush = tool();
        if (!brush) return;
        event.preventDefault();
        event.stopPropagation();
        view.focus({preventScroll: true});
        view.setPointerCapture(event.pointerId);
        active = {pointer: event.pointerId, tool: brush};
        move(event);
    }, true);
    view.addEventListener("pointermove", move);
    for (const type of ["pointerup", "pointercancel", "lostpointercapture"] as const) {
        view.addEventListener(type, event => {
            if (active?.pointer === event.pointerId) finish();
        });
    }
    view.addEventListener("blur", finish);
    window.addEventListener("blur", finish);
    return finish;
}
