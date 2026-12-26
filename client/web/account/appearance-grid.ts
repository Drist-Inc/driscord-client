// ProfileAppearanceDialog.qml and AppearanceControls.qml reserve the scrollbar inside each cell's trailing gap.
// Measure before the browser subtracts its scrollbar so the column count stays stable.
export function appearanceCells(width: number, minimum: number) {
    const gap = 14 + 4;
    const columns = Math.max(1, Math.floor(width / (minimum + gap)));
    const tileWidth = Math.max(1, Math.floor(width / columns) - gap);
    return { columns, gap, tileWidth };
}

export function appearanceGrid(width: number, cards: boolean) {
    const { columns, gap, tileWidth } = appearanceCells(width, cards ? 144 : 100);
    const tileHeight = cards ? Math.max(64, Math.ceil(tileWidth * 204 / 300)) : 102;
    return { columns, gap, tileWidth, tileHeight };
}
