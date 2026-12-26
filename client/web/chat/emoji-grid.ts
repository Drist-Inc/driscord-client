// Desktop EmojiPicker.qml uses 40 px cells. Its mobile layout uses 48 px cells
// and keeps a separate scrollbar gutter so the last column remains complete.
export const cell = 40;
export const mobileCell = 48;
const gutter = 14 + 8;
const padding = 8;
const margin = 8;

export function pickerGeometry(width: number, height: number, count: number,
    tabs: boolean, point: {x:number; y:number}, above: boolean, mobile = false,
    safe = {left:0, top:0, right:0, bottom:0}) {
    const size = mobile ? mobileCell : cell;
    const control = mobile ? mobileCell : 32;
    const left = margin + safe.left, top = margin + safe.top;
    const right = margin + safe.right, bottom = margin + safe.bottom;
    const room = Math.max(1, width - left - right);
    const inner = Math.max(1, room - 2 * padding);
    const gap = Math.min(gutter, Math.max(0, inner - size));
    const columns = Math.max(1, Math.min(9, Math.floor((inner - gap) / size)));
    const chrome = 2 * padding + (tabs ? control + 8 : 0) + size + control + 2 * 8;
    const h = Math.min(chrome + 7 * size, Math.max(1, height - top - bottom));
    const rows = Math.ceil(count / columns);
    const overflowing = rows * size > h - chrome;
    const w = Math.min(room, 2 * padding + columns * size + (mobile || overflowing ? gap : 0));
    const x = mobile ? left + Math.round((room - w) / 2)
        : Math.max(left, Math.min(point.x - (above ? w : 0), width - w - right));
    const y = Math.max(top, Math.min(above ? point.y - h : point.y, height - h - bottom));
    return {width:w, height:h, x, y, columns, rows};
}

export function visibleCells(scroll: number, height: number, columns: number, count: number, cellSize = cell) {
    const first = Math.max(0, Math.floor(scroll / cellSize) - 1) * columns;
    const end = Math.min(count, (Math.ceil((scroll + height) / cellSize) + 1) * columns);
    return {first, end};
}
