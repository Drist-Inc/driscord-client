export type WallPainting = {
    width:number;height:number;
    transform:[number,number,number,number,number,number];
    face?:[number,number,number,number];
    hole?:[number,number,number,number];
    leaf?:[number,number,number,number];
    end:number[][];top:number[][];edges:number[][];
    crop?:[number,number,number,number];tip?:boolean;
};

type Color = [number, number, number, number];
type Texture = { tile: HTMLCanvasElement; color: Color };
type Material = { texture?: Texture; ready: Promise<void> };
const cacheLimit = 512;
const subcells=16;
const rasterScale=2;
const wallColor:[number,number,number,number]=[215,211,202,255];
const doorColor:[number,number,number,number]=[146,112,77,255];

function touch<T>(cache:Map<string,T>,key:string,value:T):T {
    cache.delete(key);
    cache.set(key,value);
    while(cache.size>cacheLimit) cache.delete(cache.keys().next().value!);
    return value;
}

function loadMaterial(source: string): Material {
    const image = new Image();
    image.src = source;
    const material: Material = {ready: image.decode().then(() => {
        const tile = document.createElement("canvas");
        tile.width = tile.height = subcells;
        const ctx = tile.getContext("2d", {willReadFrequently:true});
        if (!ctx) return;
        ctx.imageSmoothingEnabled = false;
        // The ends and cap use the original center pixel, before tile scaling.
        ctx.drawImage(image, Math.floor(image.naturalWidth / 2), Math.floor(image.naturalHeight / 2), 1, 1, 0, 0, 1, 1);
        const color = Array.from(ctx.getImageData(0, 0, 1, 1).data) as Color;
        ctx.clearRect(0, 0, 1, 1);
        ctx.drawImage(image, 0, 0, subcells, subcells);
        material.texture = {tile, color};
    }).catch(() => {})};
    return material;
}

function colorCss(color:[number,number,number,number]) {
    return `rgba(${color[0]},${color[1]},${color[2]},${color[3]/255})`;
}

// QColor adjusts HSV value at 16-bit precision and removes saturation on overflow.
function adjust([r, g, b, alpha]: Color, factor: number): Color {
    const max = Math.max(r, g, b);
    const range = max - Math.min(r, g, b);
    const value = Math.floor(max * 257 * factor);
    const overflow = Math.max(0, value - 65535);
    const saturation = range ? Math.max(0, Math.round(range * 65535 / max) - overflow) / 65535 : 0;
    const channel = (c: number) => {
        const scale = range ? 1 - (max - c) * saturation / range : 1;
        return Math.round(Math.round(Math.min(65535, value) * scale) / 257);
    };
    return [channel(r), channel(g), channel(b), alpha];
}

// QPainter fills these convex quads without antialiasing. Canvas smoothing
// only affects images, so snap both ends of each span to raster pixel centers.
function traceQuad(ctx: CanvasRenderingContext2D, points: number[]) {
    const ys = [points[1], points[3], points[5], points[7]];
    const start = Math.ceil(Math.min(...ys) * rasterScale - .5);
    const end = Math.ceil(Math.max(...ys) * rasterScale - .5);
    for (let row = start; row < end; row++) {
        const y = (row + .5) / rasterScale;
        let left = Infinity, right = -Infinity;
        for (let i = 0, j = 6; i < 8; j = i, i += 2) {
            const a = points[j + 1], b = points[i + 1];
            if ((a > y) === (b > y)) continue;
            const x = points[j] + (points[i] - points[j]) * (y - a) / (b - a);
            const edge = Math.ceil(x * rasterScale - .5);
            left = Math.min(left, edge);
            right = Math.max(right, edge);
        }
        if (right > left) ctx.rect(left / rasterScale, row / rasterScale, (right - left) / rasterScale, 1 / rasterScale);
    }
}

function polygons(ctx: CanvasRenderingContext2D, items: number[][], color: string) {
    ctx.fillStyle = color;
    for (const points of items) {
        ctx.beginPath();
        traceQuad(ctx, points);
        ctx.fill();
    }
}

function plane(ctx: CanvasRenderingContext2D, shape: WallPainting, kind: "face" | "leaf", texture?: Texture) {
    const rect = shape[kind];
    if (!rect) return;
    const [left, top, width, height] = rect;
    const [a, b, c, d, x, y] = shape.transform;
    const at = (u: number, v: number) => [a * u + c * v + x, b * u + d * v + y];
    const trace = (l: number, t: number, r: number, bottom: number) => {
        if (r > l && bottom > t)
            traceQuad(ctx, [...at(l, t), ...at(r, t), ...at(r, bottom), ...at(l, bottom)]);
    };
    ctx.beginPath();
    trace(left, top, left + width, top + height);
    if (kind === "face" && shape.hole) {
        // The opening can extend above a shortened wall.
        const [u, v, w, h] = shape.hole;
        trace(Math.max(left, u), Math.max(top, v), Math.min(left + width, u + w), Math.min(top + height, v + h));
    }
    const pattern = texture && ctx.createPattern(texture.tile, "repeat");
    if (pattern) {
        // Faces share u=0. A door leaf starts its texture at the jamb.
        pattern.setTransform(new DOMMatrix(shape.transform).translate(kind === "leaf" ? left : 0, top));
    }
    ctx.fillStyle = pattern ?? colorCss(kind === "face" ? wallColor : doorColor);
    ctx.fill("evenodd");
}

function clipCrop(ctx:CanvasRenderingContext2D,canvas:HTMLCanvasElement,shape:WallPainting) {
    if(!shape.crop) return;
    const [x,y,width,height]=shape.crop;
    const left=Math.max(0,Math.round(x*rasterScale));
    const top=Math.max(0,Math.round(y*rasterScale));
    const right=Math.min(canvas.width,Math.round((x+width)*rasterScale));
    const bottom=Math.min(canvas.height,Math.round((y+height)*rasterScale));
    if(right<=left||bottom<=top) return;
    if(shape.tip) {
        const data=ctx.getImageData(left,top,right-left,bottom-top);
        ctx.clearRect(0,0,canvas.width/rasterScale,canvas.height/rasterScale);
        ctx.putImageData(data,left,top);
    } else {
        ctx.clearRect(x,y,width,height);
    }
}

function makeRaster(shape:WallPainting,faceTexture?:Texture,doorTexture?:Texture) {
    const width=Math.max(1,Math.round(shape.width*rasterScale));
    const height=Math.max(1,Math.round(shape.height*rasterScale));
    const raster=document.createElement("canvas");
    raster.width=width;raster.height=height;
    const ctx=raster.getContext("2d");
    if(!ctx) return raster;
    ctx.imageSmoothingEnabled=false;
    ctx.scale(rasterScale,rasterScale);
    const faceColor=faceTexture?.color ?? wallColor;
    const endColor=colorCss(adjust(faceColor,100/125));
    const topColor=colorCss(adjust(faceColor,1.1));
    plane(ctx, shape, "face", faceTexture);
    polygons(ctx,shape.end,endColor);
    polygons(ctx,shape.top,topColor);
    polygons(ctx,shape.edges,endColor);
    plane(ctx, shape, "leaf", doorTexture);
    clipCrop(ctx,raster,shape);
    return raster;
}

export function wallPainter() {
    const textures = new Map<string, Material>();
    const rasters = new Map<string, HTMLCanvasElement>();
    function material(url: string) {
        if (!url.startsWith("blob:")) return;
        return touch(textures, url, textures.get(url) ?? loadMaterial(url));
    }
    return (canvas: HTMLCanvasElement, shape: WallPainting, face: string, door: string) => {
        const wall = shape.face ? material(face) : undefined;
        const leaf = shape.leaf ? material(door) : undefined;
        canvas.width = shape.width * rasterScale;
        canvas.height = shape.height * rasterScale;
        const paint = () => {
            const key = JSON.stringify([shape, face, door, !!wall?.texture, !!leaf?.texture]);
            const raster = touch(rasters, key, rasters.get(key) ?? makeRaster(shape, wall?.texture, leaf?.texture));
            const ctx = canvas.getContext("2d");
            if (!ctx) return;
            ctx.clearRect(0, 0, canvas.width, canvas.height);
            ctx.drawImage(raster, 0, 0);
        };
        paint();
        if ((wall && !wall.texture) || (leaf && !leaf.texture))
            void Promise.all([wall?.ready, leaf?.ready]).then(() => {
                if (canvas.isConnected) paint();
            });
    };
}
