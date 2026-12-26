export type MemberHitCandidate = {
    element: HTMLElement;
    floor: number;
    spriteBounds?: DOMRect;
    imageSource?: string;
    monitorQuad?: readonly {x:number; y:number}[];
    mirrored: boolean;
};

type Point = {x:number; y:number};

const decoded = new Map<string, Promise<HTMLImageElement | undefined>>();
const pixel = document.createElement("canvas");
pixel.width = pixel.height = 1;
const context = pixel.getContext("2d", {willReadFrequently:true});

function blobUrl(element: HTMLElement, explicit?: string) {
    let source = explicit || getComputedStyle(element).backgroundImage;
    const url = /^url\(["']?(.*?)["']?\)$/.exec(source.trim());
    if (url) source = url[1];
    return source.startsWith("blob:") ? source : "";
}

function image(source: string): Promise<HTMLImageElement | undefined> {
    const cached = decoded.get(source);
    if (cached) return cached;

    const pending = new Promise<HTMLImageElement | undefined>(resolve => {
        const value = new Image();
        value.onload = () => resolve(value);
        value.onerror = () => resolve(undefined);
        value.src = source;
        if (typeof value.decode === "function")
            void value.decode().then(() => resolve(value), () => resolve(undefined));
    });
    decoded.set(source, pending);
    if (decoded.size > 24) decoded.delete(decoded.keys().next().value!);
    return pending;
}

function inside(point: Point, bounds: DOMRect) {
    return point.x >= bounds.left && point.x < bounds.right && point.y >= bounds.top && point.y < bounds.bottom;
}

function pointInQuad(point: Point, bounds: DOMRect, quad: readonly {x:number; y:number}[], mirrored: boolean) {
    if (quad.length !== 4 || !inside(point, bounds)) return false;
    const u = (point.x - bounds.left) / bounds.width;
    const v = (point.y - bounds.top) / bounds.height;
    const x = mirrored ? 1 - u : u;
    let odd = false;
    for (let i = 0, j = quad.length - 1; i < quad.length; j = i++) {
        const a = quad[i], b = quad[j];
        if ((a.y > v) !== (b.y > v) && x < (b.x - a.x) * (v - a.y) / (b.y - a.y) + a.x) odd = !odd;
    }
    return odd;
}

function paintOrder(element: HTMLElement) {
    let result = 0;
    for (let current: HTMLElement | null = element; current; current = current.parentElement) {
        const value = Number.parseFloat(getComputedStyle(current).zIndex);
        if (Number.isFinite(value)) result += value;
        if (current.classList.contains("space-canvas")) break;
    }
    return result;
}

function opaquePixel(img: HTMLImageElement, point: Point, bounds: DOMRect, mirrored: boolean) {
    if (!context || !img.naturalWidth || !img.naturalHeight || !inside(point, bounds) || !bounds.width || !bounds.height)
        return false;

    const scale = Math.min(bounds.width / img.naturalWidth, bounds.height / img.naturalHeight);
    const width = img.naturalWidth * scale, height = img.naturalHeight * scale;
    const left = bounds.left, top = bounds.top;
    let x = Math.floor((point.x - left) * img.naturalWidth / width);
    const y = Math.floor((point.y - top) * img.naturalHeight / height);
    if (mirrored) x = img.naturalWidth - 1 - x;
    if (x < 0 || y < 0 || x >= img.naturalWidth || y >= img.naturalHeight) return false;

    return sampleAlpha(img, x, y) > 0;
}

function sampleAlpha(img: HTMLImageElement, x: number, y: number) {
    if (!context) return 0;
    try {
        context.clearRect(0, 0, 1, 1);
        context.drawImage(img, x, y, 1, 1, 0, 0, 1, 1);
        return context.getImageData(0, 0, 1, 1).data[3];
    } catch {
        return 0;
    }
}

export async function isAvatarOccludedAt(x: number, y: number, avatar: HTMLElement, floor: number,
                                         candidates: Iterable<MemberHitCandidate>): Promise<boolean> {
    const point = {x, y};
    const avatarBounds = avatar.getBoundingClientRect();
    const radius = avatarBounds.width / 2;
    const center = {x: avatarBounds.left + radius, y: avatarBounds.top + radius};
    if ((point.x - center.x) ** 2 + (point.y - center.y) ** 2 > radius ** 2) return false;

    return spritesOcclude(x,y,avatar,floor,candidates);
}

export async function spritesOcclude(x:number, y:number, target:HTMLElement, floor:number,
                                     candidates:Iterable<MemberHitCandidate>) {
    const point = {x,y};
    const depth = paintOrder(target);
    for (const candidate of candidates) {
        const {element} = candidate;
        if (!element.isConnected || candidate.floor !== floor || getComputedStyle(element).visibility === "hidden") continue;
        if (Number.parseFloat(getComputedStyle(element).opacity) < 0.5 || paintOrder(element) <= depth) continue;

        const clip = element.getBoundingClientRect();
        if (!inside(point, clip)) continue;
        const bounds = candidate.spriteBounds ?? clip;
        if (!inside(point, bounds)) continue;
        if (candidate.monitorQuad && pointInQuad(point, bounds, candidate.monitorQuad, candidate.mirrored)) return true;

        const source = blobUrl(element, candidate.imageSource);
        if (!source) continue;
        const decodedImage = await image(source);
        if (decodedImage && element.isConnected && opaquePixel(decodedImage, point, bounds, candidate.mirrored)) return true;
    }
    return false;
}

export async function opaqueGroundPixel(source:string, x:number, y:number) {
    if (!source.startsWith("blob:")) return true;
    const texture = await image(source);
    return !texture || sampleAlpha(texture,x,y) === 255;
}
