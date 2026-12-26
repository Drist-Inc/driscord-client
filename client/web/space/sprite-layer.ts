import type {SpaceEditorState, SpaceMap, SpaceObject} from "../space.js";
import type {MemberHitCandidate} from "./member-hit.js";
import {normalizedQuad} from "./monitor-surface.js";

type Project = (map:SpaceMap,x:number,y:number) => {x:number;y:number;depth:number};
type Asset = SpaceEditorState["assets"][number];
export function spriteLayer(map:SpaceMap, layer:HTMLElement, state:SpaceEditorState, assets:Map<number,Asset>,
                            orientation:number, project:Project, texture:(url:string)=>string) {
    const objects = state.objects.filter(o => o.floor === map.floor && o.bounds);
    const origin = project(map,0,0);
    const marks = new Map<number,HTMLElement>();
    const byId = new Map(objects.map(o => {
        const [left,top,width,height] = o.bounds!;
        const asset = assets.get(o.asset);
        const facing = (orientation + o.facing) % 4;
        const reflected = o.mirrored && asset?.mirroredViews?.[facing];
        const source = o.casing ? "" : o.styledImage?.source || reflected || asset?.views[facing] || "";
        const mirrored = !o.casing && !o.styledImage && o.mirrored && !reflected;
        return [o.id,{x:origin.x+left,y:origin.y+top,width,height,source,mirrored}];
    }));
    function paint(mark:HTMLElement, object:SpaceObject) {
        const sprite = byId.get(object.id);
        if (!sprite) return;
        marks.set(object.id,mark);
        if (object.wallId) {
            mark.dataset.wall = String(object.wallId);
            if (layer.querySelector('.space-wall[data-wall="' + object.wallId + '"][data-short="true"]'))
                mark.style.opacity = ".2";
        }
        Object.assign(mark.style, {width:sprite.width+"px", height:sprite.height+"px",
            left:sprite.x+"px", top:sprite.y+"px", zIndex:String(object.z),
            clipPath:object.mask?.clip(sprite.width,sprite.height) ?? "",
            backgroundImage:texture(sprite.source),
            transform:sprite.mirrored ? "scaleX(-1)" : ""});
        mark.title = assets.get(object.asset)?.name || object.name || "Неизвестный объект";
        mark.dataset.id = String(object.id);
    }
    function* hits(x:number,y:number):Generator<MemberHitCandidate> {
        for (const object of objects) {
            const sprite = byId.get(object.id)!;
            const mark = marks.get(object.id);
            if (!mark?.isConnected) continue;
            const bounds = mark.getBoundingClientRect();
            if (x < bounds.left || y < bounds.top || x >= bounds.right || y >= bounds.bottom) continue;
            if (object.mask && !object.mask.contains((x-bounds.left)/bounds.width,(y-bounds.top)/bounds.height)) continue;
            yield {element:mark, floor:map.floor, spriteBounds:bounds, mirrored:sprite.mirrored,
                monitorQuad:object.casing ? normalizedQuad(object.casing.quad, sprite.width, sprite.height)
                    : sprite.source ? undefined : object.monitorSurfaces?.[0], imageSource:object.hitSource || sprite.source};
        }
    }
    return {paint,hits};
}
