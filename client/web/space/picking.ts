type Point = {x:number; y:number};
type Frame = {floor:number; revision:number};
type Location = Point & Frame;
export type Occlusion = {blocked:boolean; checkSprites:boolean; pixels:[string, number, number][]};
export type Pick = {
    // null delegates to the sprite while masks load. undefined rejects a stale frame.
    (request:Location & {kind:"object"}):number | null | undefined;
    (request:Location & {kind:"tile" | "brushTarget"}):[number,number] | undefined;
    (request:Frame & {kind:"extension"}):number[] | undefined;
    (request:Frame & {kind:"brush"; column:number; row:number; size:number; extend:boolean}):number[] | undefined;
    (request:Location & {kind:"vertex"; corners:readonly Point[]}):
        Point & {floor:number; action:"append" | "close" | "ignore"} | undefined;
    (request:Location & {kind:"wallStroke"; edge:[number,number,number]}):[number,number,number] | undefined;
    (request:Location & {kind:"mount"; wall:number; asset:number}):number | undefined;
    (request:Location & {kind:"occlusion"; z:number}):Occlusion | undefined;
};

// Each DOM floor is centered on its own map. The shared projection uses the
// absolute grid origin, even for cropped maps and floors in transition.
export function scenePoint(event:MouseEvent, layer:HTMLElement, origin:Point, scale:number) {
    const rect = layer.getBoundingClientRect();
    return {x:(event.clientX - rect.left) / scale - origin.x,
            y:(event.clientY - rect.top) / scale - origin.y};
}

export async function occluded(hit:Occlusion | undefined,
                               opaque:(source:string,x:number,y:number)=>Promise<boolean>,
                               fallback:()=>Promise<boolean>) {
    if (!hit || hit.blocked) return true;
    for (const [source,x,y] of hit.pixels)
        if (await opaque(source,x,y)) return true;
    return hit.checkSprites && fallback();
}
