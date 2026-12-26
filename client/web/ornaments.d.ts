// Both renderers use the Canvas subset supported by Qt Quick and the browser.
declare module "driscord-ornaments" {
    type Surface = {width:number; height:number; ink:string};
    type Avatar = Surface & {highlight:string; shade:string; rings?:number; marker?:boolean};
    type Profile = Surface & {accent:string; curve:number; spaces:Record<string,number>;
        tint:(color:string,opacity:number)=>string};
    export type Asset = {url?:string; slice?:number; frames?:number; fps?:number};
    type Decoration = {id:string; shape?:string; style?:string; asset?:Asset};
    type Painter<T> = (painter:CanvasRenderingContext2D, options:T)=>void;
    type Artwork<T> = {variant:string; asset:Asset|null; paint:Painter<T>|null; overlay?:Painter<T>|null};
    export type ProfilePainter = NonNullable<Artwork<Profile>["paint"]>;
    export function resolveOrnament(theme:string|undefined, kind:"avatar", item?:Decoration):Artwork<Avatar>;
    export function resolveOrnament(theme:string|undefined, kind:"effect"|"frame", item?:Decoration):Artwork<Profile>;
}
