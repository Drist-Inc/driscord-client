type CallLayoutRect = { x: number; y: number; width: number; height: number };
type CallLayoutSlot = CallLayoutRect & {hidden: boolean};
type CallLayoutColumn = CallLayoutRect & {trackOffset: number; horizontal: boolean; columns: number};

export type CallLayout = {
    slots: CallLayoutSlot[];
    toggle: null | { x: number; y: number; size: number; rotation: number };
    first: number;
    last: number;
    side: CallLayoutRect | null;
    column: CallLayoutColumn | null;
};

const GAP = 8;
const DESKTOP_TOGGLE_SIZE = 32;
const MOBILE_TOGGLE_SIZE = 44;

// CallStage.qml. Detached tiles and the mobile side strip each use their
// own scrolling viewport. Other coordinates are relative to the stage.
export function callLayout(
    width: number,
    height: number,
    count: number,
    focusIndex: number,
    stripOpen: boolean,
    mobile: boolean,
    columnFirst: number | null,
    fullscreen = false,
    previous?: CallLayoutColumn,
): CallLayout {
    const stageWidth = Math.max(0, width);
    const stageHeight = Math.max(0, height);
    const tileCount = Math.max(0, Math.floor(count));
    const toggleSize = mobile ? MOBILE_TOGGLE_SIZE : DESKTOP_TOGGLE_SIZE;

    if (fullscreen) {
        const focused = Number.isInteger(focusIndex) && focusIndex >= 0 && focusIndex < tileCount;
        const inset = focused || mobile ? 0 : 16;
        const result = callLayout(stageWidth - 2 * inset, stageHeight - 2 * inset,
            tileCount, focusIndex, false, false, null);
        result.toggle = null;
        if (focused) result.slots[focusIndex] = {x: 0, y: 0, width: stageWidth, height: stageHeight, hidden: false};
        else for (const slot of result.slots) { slot.x += inset; slot.y += inset; }
        return result;
    }

    if (tileCount === 0) return {slots: [], toggle: null, first: 0, last: 0, side: null, column: null};

    if (columnFirst !== null) return detachedLayout(stageWidth, stageHeight, tileCount, columnFirst, previous);

    const focused = Number.isInteger(focusIndex) && focusIndex >= 0 && focusIndex < tileCount
        ? focusIndex : -1;
    const enlarged = focused >= 0;
    const stripCount = tileCount - (enlarged ? 1 : 0);
    const sideStrip = mobile && enlarged && stripCount > 0 && stageWidth > stageHeight;
    const stripShown = enlarged && stripOpen && stripCount > 0;
    const stripSize = Math.max(64, Math.min(126, stageHeight * 0.2));
    const sideStripWidth = stripShown
        ? Math.max(toggleSize, Math.min(126, stageWidth * 0.18)) : toggleSize;
    const sideTileHeight = Math.max(toggleSize, sideStripWidth * 9 / 16);
    const stripInset = mobile && !sideStrip && stripShown ? toggleSize + GAP : 0;
    const stripHeight = sideStrip ? 0 : stripShown ? stripSize
        : mobile && enlarged && stripCount > 0 ? toggleSize : 0;
    const focusArea = sideStrip
        ? { x: 0, y: 0, width: Math.max(0, stageWidth - sideStripWidth - GAP), height: stageHeight }
        : fitted(stageWidth, stageHeight - (stripHeight > 0 ? stripHeight + GAP : 0));
    const stripTileWidth = sideStrip ? sideStripWidth : Math.max(0, Math.min(stripSize * 16 / 9,
        (stageWidth - stripInset - (stripCount - 1) * GAP) / Math.max(1, stripCount)));
    const stripTileHeight = sideStrip ? sideTileHeight : stripTileWidth * 9 / 16;
    const stripLeft = stripInset + (stageWidth - stripInset - stripCount * stripTileWidth
        - (stripCount - 1) * GAP) / 2;
    const stripTop = stripShown ? stageHeight - (stripSize + stripTileHeight) / 2 : stageHeight + GAP;
    const side = sideStrip && stripShown
        ? { x: stageWidth - sideStripWidth, y: toggleSize + GAP, width: sideStripWidth,
            height: Math.max(0, stageHeight - toggleSize - GAP) }
        : null;

    const slots: CallLayoutSlot[] = [];
    if (!enlarged) {
        let bestColumns = 1;
        let bestWidth = 0;
        for (let columns = 1; columns <= tileCount; ++columns) {
            const rows = Math.ceil(tileCount / columns);
            const candidateWidth = Math.max(0, Math.min(
                (stageWidth - (columns - 1) * GAP) / columns,
                (stageHeight - (rows - 1) * GAP) / rows * 16 / 9,
            ));
            if (candidateWidth > bestWidth) {
                bestColumns = columns;
                bestWidth = candidateWidth;
            }
        }
        const tileWidth = Math.max(0, bestWidth);
        const tileHeight = tileWidth * 9 / 16;
        const rows = Math.ceil(tileCount / bestColumns);
        for (let index = 0; index < tileCount; ++index) {
            const row = Math.floor(index / bestColumns);
            const inRow = row === rows - 1 ? tileCount - row * bestColumns : bestColumns;
            const left = (stageWidth - inRow * tileWidth - (inRow - 1) * GAP) / 2;
            const top = (stageHeight - rows * tileHeight - (rows - 1) * GAP) / 2;
            slots.push({
                x: left + (index % bestColumns) * (tileWidth + GAP),
                y: top + row * (tileHeight + GAP),
                width: tileWidth,
                height: tileHeight,
                hidden: false,
            });
        }
        return { slots, toggle: null, first: 0, last: 0, side: null, column: null };
    }

    const toggle = stripCount > 0
        ? {
            x: sideStrip ? stageWidth - (sideStripWidth + toggleSize) / 2
                : mobile ? 0 : (stageWidth - toggleSize) / 2,
            y: sideStrip ? 0 : mobile ? stageHeight - stripHeight / 2 - toggleSize / 2
                : focusArea.y + focusArea.height - toggleSize - GAP,
            size: toggleSize,
            rotation: sideStrip ? stripOpen ? 270 : 90 : stripOpen ? 0 : 180,
        }
        : null;

    for (let index = 0; index < tileCount; ++index) {
        if (index === focused) {
            slots.push({ ...focusArea, hidden: false });
            continue;
        }
        const order = index - (index > focused ? 1 : 0);
        slots.push({
            x: sideStrip ? 0 : stripLeft + order * (stripTileWidth + GAP),
            y: sideStrip ? order * (sideTileHeight + GAP) : stripTop,
            width: stripTileWidth,
            height: stripTileHeight,
            hidden: !stripShown,
        });
    }
    return { slots, toggle, first: 0, last: 0, side, column: null };
}

function detachedLayout(width: number, height: number, count: number, requestedFirst: number,
                        previous?: CallLayoutColumn): CallLayout {
    // Use a grid once the stage can fit four 256 x 144 tiles.
    const grid = width >= 2 * 256 + GAP && height >= 2 * 144 + GAP;
    const horizontal = !grid && width * 9 > height * 16;
    const maxColumns = grid || horizontal ? Math.max(1, Math.floor((width + GAP) / (96 * 16 / 9 + GAP))) : 1;
    const maxRows = horizontal ? 1 : Math.max(1, Math.floor((height + GAP) / (96 + GAP)));
    const visible = Math.min(count, maxColumns * maxRows);
    // Start at the fewest columns that fit. On overflow only the full grid fits.
    let columns = Math.ceil(visible / maxRows);
    let tileWidth = 0;
    for (let c = columns; c <= Math.min(maxColumns, visible); ++c) {
        const rows = Math.ceil(visible / c);
        const candidate = Math.min((width + GAP) / c - GAP, ((height + GAP) / rows - GAP) * 16 / 9);
        if (candidate > tileWidth) {
            columns = c;
            tileWidth = candidate;
        }
    }
    const rows = Math.ceil(visible / columns);
    const tileHeight = tileWidth * 9 / 16;
    const stepX = tileWidth + GAP;
    const stepY = tileHeight + GAP;
    const viewportWidth = columns * stepX - GAP;
    const viewportHeight = rows * stepY - GAP;
    const last = horizontal ? count - columns : Math.ceil(count / columns) - rows;
    const reset = previous && (previous.horizontal !== horizontal || (!horizontal && previous.columns !== columns));
    const first = reset ? 0 : Math.max(0, Math.min(last, Math.floor(requestedFirst)));
    const slots = Array.from({length: count}, (_, index) => {
        const row = horizontal ? 0 : Math.floor(index / columns);
        const inRow = Math.min(columns, count - row * columns);
        const x = horizontal ? index : index % columns + (columns - inRow) / 2;
        const position = horizontal ? index : row;
        return {
            x: x * stepX, y: row * stepY, width: tileWidth, height: tileHeight,
            hidden: tileWidth === 0 || position < first || position >= first + (horizontal ? columns : rows),
        };
    });
    return {slots, toggle: null, first, last, side: null,
        column: {x: (width - viewportWidth) / 2, y: (height - viewportHeight) / 2,
            width: viewportWidth, height: viewportHeight, trackOffset: first * (horizontal ? stepX : stepY),
            horizontal, columns}};
}

function fitted(width: number, height: number): CallLayoutRect {
    const fittedWidth = Math.max(0, Math.min(width, height * 16 / 9));
    const fittedHeight = fittedWidth * 9 / 16;
    return {
        x: (width - fittedWidth) / 2,
        y: (height - fittedHeight) / 2,
        width: fittedWidth,
        height: fittedHeight,
    };
}

// A touchpad sends many small pixel deltas for a single swipe.
export function detachedWheel() {
    let pending = 0, lastEvent = -Infinity, lastStep = -Infinity;
    return (event: WheelEvent, horizontal: boolean) => {
        if (event.defaultPrevented || event.ctrlKey || event.metaKey) return 0;
        const delta = horizontal && Math.abs(event.deltaX) > Math.abs(event.deltaY) ? event.deltaX : event.deltaY;
        if (!delta) return 0;
        event.preventDefault();
        if (event.deltaMode !== 0) {
            pending = 0;
            return Math.sign(delta);
        }
        const now = event.timeStamp;
        if (now - lastEvent > 160 || pending * delta < 0) pending = 0;
        lastEvent = now;
        if (now - lastStep < 100) return 0;
        pending += delta;
        if (Math.abs(pending) < 40) return 0;
        pending = 0;
        lastStep = now;
        return Math.sign(delta);
    };
}

// In the detached window all tiles move as one clipped track. Keep outgoing
// video subscribed until the track settles, including a mid-scroll reversal.
export function columnMotion(stage: HTMLElement, refresh: () => void) {
    const viewport = stage.querySelector<HTMLElement>(".call-column-viewport")!;
    const track = stage.querySelector<HTMLElement>(".call-column-track")!;
    let target: CallLayoutColumn | undefined;
    let from = 0;
    let transition: Animation | undefined;
    function settled(animation: Animation) {
        if (transition !== animation) return;
        transition = undefined;
        refresh();
    }
    function position(column: CallLayoutColumn | null) {
        if (!column) {
            if (target !== undefined) {
                transition = target = undefined;
                track.removeAttribute("style");
                viewport.removeAttribute("style");
            }
            return;
        }
        Object.assign(viewport.style, {
            left: column.x + "px", top: column.y + "px", width: column.width + "px", height: column.height + "px",
        });
        track.style.width = column.width + "px";
        const horizontal = column.horizontal;
        const resized = target && (target.horizontal !== horizontal || target.columns !== column.columns ||
            target.width !== column.width || target.height !== column.height || target.x !== column.x || target.y !== column.y);
        if (!resized && target?.trackOffset === column.trackOffset) return;
        const view = stage.ownerDocument.defaultView!;
        const transform = view.getComputedStyle(track).transform;
        from = transform === "none" ? 0 : -new view.DOMMatrixReadOnly(transform)[horizontal ? "m41" : "m42"];
        target = column;
        track.style.transform = (horizontal ? "translateX(" : "translateY(") + -column.trackOffset + "px)";
        const motion = track.getAnimations().find(animation =>
            "transitionProperty" in animation && animation.transitionProperty === "transform");
        if (resized) {
            // Only page changes animate. Snap to the new slots when resizing, even mid-scroll.
            transition = undefined;
            motion?.cancel();
            return;
        }
        transition = motion;
        if (motion) motion.finished.then(() => settled(motion), () => settled(motion));
    }
    function hidden(slot: CallLayoutSlot, column: CallLayoutColumn | null) {
        if (!column || !transition) return slot.hidden;
        const start = column.horizontal ? slot.x : slot.y;
        const size = column.horizontal ? slot.width : slot.height;
        const length = column.horizontal ? column.width : column.height;
        return start + size <= Math.min(from, column.trackOffset) ||
            start >= Math.max(from, column.trackOffset) + length;
    }
    return { position, hidden, get current() { return target; } };
}
