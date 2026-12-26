type CallLayoutRect = { x: number; y: number; width: number; height: number };
type CallLayoutSlot = CallLayoutRect & {hidden: boolean};
type CallLayoutColumn = CallLayoutRect & {trackOffset: number};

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

// CallStage.qml. Grid, focus and column coordinates are relative to the stage.
// Landscape strip items are relative to its separate scrolling viewport.
export function callLayout(
    width: number,
    height: number,
    count: number,
    focusIndex: number,
    stripOpen: boolean,
    mobile: boolean,
    columnFirst: number | null,
    fullscreen = false,
): CallLayout {
    const stageWidth = Math.max(0, width);
    const stageHeight = Math.max(0, height);
    const tileCount = Math.max(0, Math.floor(count));
    const toggleSize = mobile ? MOBILE_TOGGLE_SIZE : DESKTOP_TOGGLE_SIZE;
    const emptyResult = (first = 0, last = 0): CallLayout => ({
        slots: [], toggle: null, first, last, side: null, column: null,
    });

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

    if (columnFirst !== null) {
        const pageSize = Math.min(tileCount, Math.max(1, Math.floor((stageHeight + GAP) / (96 + GAP))));
        const last = Math.max(0, tileCount - pageSize);
        const first = Math.max(0, Math.min(last, Math.floor(columnFirst)));
        if (tileCount === 0) return emptyResult(first, last);

        const tileHeight = Math.max(0, Math.min(stageWidth * 9 / 16,
            (stageHeight - Math.max(0, pageSize - 1) * GAP) / Math.max(1, pageSize)));
        const tileWidth = tileHeight * 16 / 9;
        const viewportX = (stageWidth - tileWidth) / 2;
        const viewportHeight = pageSize * tileHeight + Math.max(0, pageSize - 1) * GAP;
        const viewportY = (stageHeight - viewportHeight) / 2;
        const trackOffset = first * (tileHeight + GAP);
        const slots = Array.from({ length: tileCount }, (_, index) => {
            const y = index * (tileHeight + GAP);
            const visibleY = y - trackOffset;
            return {
                x: 0,
                y,
                width: tileWidth,
                height: tileHeight,
                hidden: visibleY >= viewportHeight || visibleY + tileHeight <= 0,
            };
        });
        return { slots, toggle: null, first, last, side: null,
            column: {x: viewportX, y: viewportY, width: tileWidth, height: viewportHeight, trackOffset} };
    }

    if (tileCount === 0) return emptyResult();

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

// In the detached window all tiles move as one clipped track. Keep outgoing
// video subscribed until the track settles, including a mid-scroll reversal.
export function columnMotion(stage: HTMLElement, refresh: () => void) {
    const viewport = stage.querySelector<HTMLElement>(".call-column-viewport")!;
    const track = stage.querySelector<HTMLElement>(".call-column-track")!;
    let target: number | undefined;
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
        if (target === column.trackOffset) return;
        const view = stage.ownerDocument.defaultView!;
        const transform = view.getComputedStyle(track).transform;
        from = transform === "none" ? 0 : -new view.DOMMatrixReadOnly(transform).m42;
        target = column.trackOffset;
        track.style.transform = "translateY(" + -target + "px)";
        const motion = track.getAnimations().find(animation =>
            "transitionProperty" in animation && animation.transitionProperty === "transform");
        transition = motion;
        if (motion) motion.finished.then(() => settled(motion), () => settled(motion));
    }
    function hidden(slot: CallLayoutSlot, column: CallLayoutColumn | null) {
        if (!column || !transition) return slot.hidden;
        return slot.y + slot.height <= Math.min(from, column.trackOffset) ||
            slot.y >= Math.max(from, column.trackOffset) + column.height;
    }
    return { position, hidden };
}
