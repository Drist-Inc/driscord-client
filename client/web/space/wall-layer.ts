import type {SpaceEditorState, SpaceMap, VisibilityMask} from "../space.js";
import type {wallPainter, WallPainting} from "./wall-painter.js";

export type Wall = {
    parts: {x:number; y:number; z:number; side:number; faceSource?:string; doorSource?:string; short:boolean; kind:string; shape:WallPainting; mask?:VisibilityMask}[];
    id: number; x: number; y: number; floor: number; axis: number; finishA: string; finishB: string;
};

const masks = new WeakMap<HTMLCanvasElement, (u:number,v:number)=>boolean>();

type Edit = (canvas: HTMLCanvasElement) => void;

export function wallLayer(map: SpaceMap, layer: HTMLElement, state: SpaceEditorState,
                          origin: {x:number; y:number}, paint: ReturnType<typeof wallPainter>, edit?: Edit) {
    const finishes = new Map(state.wallFinishes.map(f => [f.id, f.source]));
    const group = document.createElement("div");
    group.className = "space-wall-layer";
    for (const wall of state.walls) {
        if (wall.floor !== map.floor) continue;
        for (const part of wall.parts) {
            const canvas = document.createElement("canvas");
            canvas.className = "space-wall";
            canvas.dataset.wall = String(wall.id);
            canvas.dataset.part = part.kind;
            canvas.dataset.side = String(part.side);
            canvas.dataset.short = String(part.short);
            canvas.style.left = origin.x + part.x + "px";
            canvas.style.top = origin.y + part.y + "px";
            canvas.style.width = part.shape.width + "px";
            canvas.style.height = part.shape.height + "px";
            canvas.style.zIndex = String(part.z);
            const mask = part.mask;
            if (mask) {
                const [x,y,w,h] = part.shape.tip && part.shape.crop ? part.shape.crop :
                    [0,0,part.shape.width,part.shape.height];
                canvas.style.clipPath = mask.clip(w,h,x,y);
                masks.set(canvas,(u,v)=>mask.contains((u*part.shape.width-x)/w,(v*part.shape.height-y)/h));
            }
            if (part.kind === "leaf") canvas.style.opacity = ".2";
            const face = part.faceSource ?? finishes.get(part.side ? wall.finishB : wall.finishA) ?? "";
            paint(canvas, part.shape, face, part.doorSource ?? finishes.get("wall-planks") ?? "");
            if (edit) {
                canvas.classList.add("editable");
                canvas.dataset.x = String(wall.x);
                canvas.dataset.y = String(wall.y);
                canvas.dataset.axis = String(wall.axis);
                edit(canvas);
            }
            group.append(canvas);
        }
    }
    if (group.childElementCount) layer.append(group);
}

function wallPixelContains(target: HTMLCanvasElement, event: MouseEvent) {
    const rect = target.getBoundingClientRect();
    const contains = masks.get(target);
    if (contains && !contains((event.clientX-rect.left)/rect.width,(event.clientY-rect.top)/rect.height)) return false;
    const x = Math.round((event.clientX - rect.left) * target.width / rect.width);
    const y = Math.round((event.clientY - rect.top) * target.height / rect.height);
    return x >= 0 && y >= 0 && x < target.width && y < target.height &&
        (target.getContext("2d")?.getImageData(x,y,1,1).data[3] ?? 0) > 32;
}

// Walls have pointer-events:none outside the editor. Look through door and
// window openings, ignoring the translucent leaf on a cutaway wall.
export function wallOccludes(event: MouseEvent, layer: HTMLElement, depth: number) {
    for (const wall of layer.querySelectorAll<HTMLCanvasElement>("canvas.space-wall")) {
        if (Number(wall.style.zIndex) > depth && Number(wall.style.opacity || 1) >= .5 &&
            wallPixelContains(wall, event)) return true;
    }
    return false;
}

// SpaceWallRenderer::frontmostWallHit accepts painted pixels only. Canvas
// bounding boxes overlap even on a straight wall, particularly at openings.
export function wallHit(event: MouseEvent, layer: HTMLElement) {
    for (const target of document.elementsFromPoint(event.clientX, event.clientY)) {
        if (!(target instanceof HTMLCanvasElement) || !target.matches(".space-wall.editable") ||
            !layer.contains(target)) continue;
        if (wallPixelContains(target, event)) return target;
    }
}
