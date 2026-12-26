export type OverlayCorner = "topLeft" | "topRight" | "bottomLeft" | "bottomRight";

export interface OverlayPoint { x: number; y: number }
export interface OverlaySize { width: number; height: number }
export interface OverlayRect extends OverlayPoint, OverlaySize {}

export interface OverlayHudMetrics {
    width: number;
    height: number;
    rows: number;
    hiddenCount: number;
    naturalHeight: number;
    hudHeight: number;
    scale: number;
    rowHeight: number;
    spacing: number;
    overflowVisible: boolean;
    minimumHeight: number;
    padding: number;
    chromeHeight: number;
    contentTop: number;
}

export interface MeasureOverlayHudInput {
    viewportWidth: number;
    viewportHeight: number;
    areaHeight: number;
    boundsHeight: number;
    participantCount: number;
    disconnected: boolean;
    editing: boolean;
    handleAbove: boolean;
    membersPanelWidth?: number;
}

export interface RestoreOverlayInput {
    area: OverlayRect;
    corner: OverlayCorner;
    position?: OverlayPoint;
    viewportSize?: OverlaySize;
    participantCount: number;
    disconnected: boolean;
    editing: boolean;
    handleAbove?: boolean;
    membersPanelWidth?: number;
}

export interface RestoredOverlayGeometry extends OverlayRect {
    bounds: OverlayRect;
    hud: OverlayRect;
    viewportSize: OverlaySize;
    metrics: OverlayHudMetrics;
    minimumSize: OverlaySize;
    maximumSize: OverlaySize;
}

export interface OverlayResizeEdges {
    left?: boolean;
    right?: boolean;
    top?: boolean;
    bottom?: boolean;
}

export interface OverlayResizeLimits {
    minimum: OverlaySize;
    maximum: OverlaySize;
}

const SPACE_2 = 2;
const SPACE_4 = 4;
const SPACE_16 = 16;
const SPACE_24 = 24;
const CONTROL_HEIGHT_COMPACT = 32;
const DEFAULT_MEMBERS_PANEL_WIDTH = 240;

const clamp = (value: number, minimum: number, maximum: number) =>
    Math.max(minimum, Math.min(maximum, value));

function cornerPosition(corner: OverlayCorner): OverlayPoint {
    switch (corner) {
    case "topLeft": return {x: 0, y: 0};
    case "topRight": return {x: 1, y: 0};
    case "bottomLeft": return {x: 0, y: 1};
    case "bottomRight": return {x: 1, y: 1};
    }
}

function insetBounds(area: OverlayRect): OverlayRect {
    return {
        x: area.x + SPACE_16,
        y: area.y + SPACE_16,
        width: Math.max(0, area.width - 2 * SPACE_16),
        height: Math.max(0, area.height - 2 * SPACE_16),
    };
}

export function measureOverlayHud(input: MeasureOverlayHudInput): OverlayHudMetrics {
    const width = Math.max(1, input.viewportWidth);
    const scale = Math.max(1, Math.min(3, width / (input.membersPanelWidth ?? DEFAULT_MEMBERS_PANEL_WIDTH)));
    const rowHeight = Math.round(CONTROL_HEIGHT_COMPACT * scale);
    const spacing = Math.round(SPACE_4 * scale);
    const nameplateHeight = Math.round(SPACE_24 * scale);
    const status = input.disconnected ? nameplateHeight : 0;
    const padding = input.editing ? SPACE_4 : 0;
    const header = input.editing ? CONTROL_HEIGHT_COMPACT + SPACE_4 : 0;
    const chromeHeight = 2 * padding + header;
    const availableViewportHeight = Math.max(1, Math.min(input.boundsHeight, input.areaHeight - chromeHeight));
    const minimumHeight = rowHeight + (status > 0 ? status + spacing : 0);
    const height = Math.max(1, Math.min(availableViewportHeight, Math.max(minimumHeight, input.viewportHeight)));
    const preview = input.editing && input.participantCount === 0 ? rowHeight : 0;
    const availableHeight = height - (status > 0 ? status + spacing : 0);
    let rows = Math.max(0, Math.min(8, Math.floor((availableHeight + spacing) / (rowHeight + spacing))));
    const overflowVisible = input.participantCount > rows
        && availableHeight >= rowHeight + spacing + nameplateHeight;
    if (overflowVisible)
        rows = Math.max(1, Math.min(rows, Math.floor((availableHeight - nameplateHeight) / (rowHeight + spacing))));
    const visibleRows = Math.min(input.participantCount, rows);
    const list = visibleRows > 0 ? visibleRows * (rowHeight + spacing) - spacing : 0;
    const hiddenCount = Math.max(0, input.participantCount - rows);
    const more = overflowVisible ? nameplateHeight : 0;
    const sections = Number(status > 0) + Number(preview > 0) + Number(list > 0) + Number(more > 0);
    const naturalHeight = status + preview + list + more + Math.max(0, sections - 1) * spacing;
    const hudHeight = Math.max(1, Math.min(naturalHeight, height));
    const contentTop = padding + (input.editing && input.handleAbove
        ? header + Math.max(0, height - hudHeight) : 0);

    return {
        width, height, rows, hiddenCount, naturalHeight, hudHeight, scale, rowHeight, spacing,
        overflowVisible, minimumHeight, padding, chromeHeight, contentTop,
    };
}

export function overlayResizeLimits(area: OverlayRect, metrics: OverlayHudMetrics, editing: boolean): OverlayResizeLimits {
    const padding = editing ? SPACE_4 : 0;
    const chromeHeight = editing ? 2 * SPACE_4 + CONTROL_HEIGHT_COMPACT + SPACE_4 : 0;
    const bounds = insetBounds(area);
    const maxViewportHeight = Math.max(1, Math.min(bounds.height, area.height - chromeHeight));
    const maximum = {
        width: Math.max(1, Math.min(area.width, bounds.width + 2 * padding)),
        height: Math.max(1, Math.min(area.height, maxViewportHeight + chromeHeight)),
    };
    const minimum = editing ? {
        width: Math.min(maximum.width, 5 * CONTROL_HEIGHT_COMPACT + 2 * padding),
        height: Math.min(maximum.height, metrics.minimumHeight + chromeHeight),
    } : {width: 1, height: 1};
    return {minimum, maximum};
}

export function restoreOverlayGeometry(input: RestoreOverlayInput): RestoredOverlayGeometry {
    const area = input.area;
    const bounds = insetBounds(area);
    const padding = input.editing ? SPACE_4 : 0;
    const header = input.editing ? CONTROL_HEIGHT_COMPACT + SPACE_4 : 0;
    const chromeHeight = 2 * padding + header;
    const availableWidth = Math.max(1, Math.min(bounds.width, area.width - 2 * padding));
    const availableHeight = Math.max(1, Math.min(bounds.height, area.height - chromeHeight));
    const savedSize = input.viewportSize ?? {width: 0, height: 0};
    const preferredWidth = savedSize.width > 0 ? savedSize.width : (input.membersPanelWidth ?? DEFAULT_MEMBERS_PANEL_WIDTH);
    const width = Math.min(availableWidth, Math.max(5 * CONTROL_HEIGHT_COMPACT, preferredWidth));
    const preferredHeight = savedSize.height > 0 ? savedSize.height
        : measureOverlayHud({
            viewportWidth: width, viewportHeight: availableHeight, areaHeight: area.height,
            boundsHeight: bounds.height, participantCount: input.participantCount,
            disconnected: input.disconnected, editing: input.editing,
            handleAbove: input.handleAbove ?? (input.position ?? cornerPosition(input.corner)).y >= 0.5,
            membersPanelWidth: input.membersPanelWidth,
        }).hudHeight;
    const position = input.position ?? cornerPosition(input.corner);
    const handleAbove = input.handleAbove ?? position.y >= 0.5;
    const metrics = measureOverlayHud({
        viewportWidth: width, viewportHeight: preferredHeight, areaHeight: area.height,
        boundsHeight: bounds.height, participantCount: input.participantCount,
        disconnected: input.disconnected, editing: input.editing, handleAbove,
        membersPanelWidth: input.membersPanelWidth,
    });
    const windowWidth = width + 2 * padding;
    const windowHeight = (input.editing ? metrics.height : metrics.hudHeight) + chromeHeight;
    const anchorX = bounds.x + Math.round(position.x * Math.max(0, bounds.width - width));
    const anchorY = bounds.y + Math.round(position.y * Math.max(0, bounds.height - metrics.hudHeight));
    const x = clamp(anchorX - padding, area.x, area.x + Math.max(0, area.width - windowWidth));
    const y = clamp(anchorY - metrics.contentTop, area.y, area.y + Math.max(0, area.height - windowHeight));
    const limits = overlayResizeLimits(area, metrics, input.editing);

    return {
        x, y, width: windowWidth, height: windowHeight, bounds,
        hud: {x: padding, y: metrics.contentTop, width: metrics.width, height: metrics.hudHeight},
        viewportSize: {width: metrics.width, height: metrics.height}, metrics,
        minimumSize: limits.minimum, maximumSize: limits.maximum,
    };
}

function qtRound(value: number): number {
    return value < 0 ? Math.ceil(value - 0.5) : Math.floor(value + 0.5);
}

export function constrainOverlayMove(rect: OverlayRect, pointerDelta: OverlayPoint, bounds: OverlayRect): OverlayRect {
    const right = bounds.x + bounds.width;
    const bottom = bounds.y + bounds.height;
    return {
        ...rect,
        x: clamp(rect.x + qtRound(pointerDelta.x), bounds.x, Math.max(bounds.x, right - rect.width)),
        y: clamp(rect.y + qtRound(pointerDelta.y), bounds.y, Math.max(bounds.y, bottom - rect.height)),
    };
}

export function constrainOverlayResize(
    rect: OverlayRect,
    pointerDelta: OverlayPoint,
    edges: OverlayResizeEdges,
    bounds: OverlayRect,
    limits: OverlayResizeLimits,
): OverlayRect {
    if ((!edges.left && !edges.right && !edges.top && !edges.bottom)
        || (edges.left && edges.right) || (edges.top && edges.bottom))
        return {...rect};

    const delta = {x: qtRound(pointerDelta.x), y: qtRound(pointerDelta.y)};
    const right = bounds.x + bounds.width;
    const bottom = bounds.y + bounds.height;
    let {x, y, width, height} = rect;
    if (edges.left) {
        const fixedRight = x + width;
        x = clamp(x + delta.x, Math.max(bounds.x, fixedRight - limits.maximum.width), fixedRight - limits.minimum.width);
        width = fixedRight - x;
    } else if (edges.right) {
        width = clamp(width + delta.x, limits.minimum.width,
            Math.max(limits.minimum.width, Math.min(limits.maximum.width, right - x)));
    }
    if (edges.top) {
        const fixedBottom = y + height;
        y = clamp(y + delta.y, Math.max(bounds.y, fixedBottom - limits.maximum.height), fixedBottom - limits.minimum.height);
        height = fixedBottom - y;
    } else if (edges.bottom) {
        height = clamp(height + delta.y, limits.minimum.height,
            Math.max(limits.minimum.height, Math.min(limits.maximum.height, bottom - y)));
    }
    return {x, y, width, height};
}

export function saveOverlayPosition(topLeft: OverlayPoint, bounds: OverlayRect, hudSize: OverlaySize): OverlayPoint | null {
    if (![topLeft.x, topLeft.y, bounds.x, bounds.y, bounds.width, bounds.height, hudSize.width, hudSize.height]
        .every(Number.isFinite) || bounds.width < 0 || bounds.height < 0 || hudSize.width < 0 || hudSize.height < 0)
        return null;
    const width = Math.max(0, bounds.width - hudSize.width);
    const height = Math.max(0, bounds.height - hudSize.height);
    return {
        x: width > 0 ? clamp((topLeft.x - bounds.x) / width, 0, 1) : 0,
        y: height > 0 ? clamp((topLeft.y - bounds.y) / height, 0, 1) : 0,
    };
}

export function saveOverlayPlacement(
    window: OverlayRect,
    area: OverlayRect,
    metrics: OverlayHudMetrics,
    saveSize: boolean,
): {position: OverlayPoint; viewportSize?: OverlaySize} | null {
    const anchor = {x: window.x + SPACE_4, y: window.y + metrics.contentTop};
    const position = saveOverlayPosition(anchor, insetBounds(area), {width: metrics.width, height: metrics.hudHeight});
    if (!position)
        return null;
    return {
        position,
        ...(saveSize ? {viewportSize: {width: metrics.width, height: metrics.height}} : {}),
    };
}

export {cornerPosition};
