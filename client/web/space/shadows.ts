// SpaceCanvas::shadowLayers combines overlapping shadows by maximum alpha.
// Keep only the 64 x 32 tile regions which intersect a sprite. In particular,
// two objects far apart never allocate a canvas spanning the entire map.
type Tile = { index: number; x: number; y: number };
type Stamp = { source: string; x: number; y: number; width: number; height: number };
type Layer = Map<number, HTMLCanvasElement>;

async function rasterize(tiles: Tile[], stamps: Stamp[], alive: () => boolean) {
    const buffers = new Map<number, ImageData>();
    const scratch = document.createElement("canvas");
    const context = scratch.getContext("2d", {willReadFrequently: true});
    if (!context) return new Map<number, HTMLCanvasElement>();
    const sources = new Map<string, HTMLImageElement>();
    for (const stamp of stamps) {
        const {source, x, y, width, height} = stamp;
        if (!alive()) break;
        if (!source.startsWith("blob:") || width * height > 4 * 1024 * 1024 || width < 1 || height < 1) continue;
        const covered = tiles.filter(tile => tile.x < x + width && tile.x + 64 > x && tile.y < y + height && tile.y + 32 > y);
        if (!covered.length) continue;
        let image = sources.get(source);
        if (!image) {
            image = new Image();
            image.src = source;
            try { await image.decode(); } catch { continue; }
            sources.set(source, image);
            if (!alive()) break;
        }
        scratch.width = width;
        scratch.height = height;
        context.drawImage(image, 0, 0, width, height);
        const pixels = context.getImageData(0, 0, width, height).data;
        for (const tile of covered) {
            const dx = tile.x - x, dy = tile.y - y;
            let buffer = buffers.get(tile.index);
            for (let row = Math.max(0, -dy); row < Math.min(32, height - dy); row++) {
                const end = Math.min(64, width - dx);
                for (let col = Math.max(0, -dx); col < end; col++) {
                    const alpha = pixels[((row + dy) * width + col + dx) * 4 + 3];
                    if (!alpha) continue;
                    if (!buffer) {
                        buffer = context.createImageData(64, 32);
                        buffers.set(tile.index, buffer);
                    }
                    const offset = (row * 64 + col) * 4 + 3;
                    buffer.data[offset] = Math.max(buffer.data[offset], alpha);
                }
            }
        }
    }
    scratch.width = scratch.height = 0;
    const result: Layer = new Map();
    if (alive()) for (const [index, buffer] of buffers) {
        const canvas = document.createElement("canvas");
        canvas.className = "space-shadow-layer";
        canvas.width = 64;
        canvas.height = 32;
        canvas.getContext("2d")?.putImageData(buffer, 0, 0);
        result.set(index, canvas);
    }
    return result;
}

export function groundShadows() {
    const floors = new Map<number, {key: string; ready: Promise<Layer>}>();
    return {
        reset() { floors.clear(); },
        attach(layer: HTMLElement, floor: number, tiles: Tile[], stamps: Stamp[], cells: HTMLElement[]) {
            if (!stamps.length) {
                floors.delete(floor);
                return;
            }
            const key = JSON.stringify([tiles, stamps]);
            let current = floors.get(floor);
            if (current?.key !== key) {
                if (!current && floors.size >= 3) floors.delete(floors.keys().next().value!);
                const ready: Promise<Layer> = Promise.resolve().then(() =>
                    rasterize(tiles, stamps, () => floors.get(floor)?.ready === ready)
                ).catch(() => new Map<number, HTMLCanvasElement>());
                current = {key, ready};
                floors.set(floor, current);
            }
            void current.ready.then(canvases => {
                if (!layer.isConnected || floors.get(floor) !== current) return;
                for (const [index, canvas] of canvases) cells[index]?.prepend(canvas);
            });
        },
    };
}
