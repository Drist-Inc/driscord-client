import {normalizedQuad, screenMatrix, screenRaster, type MonitorQuad} from "./monitor-surface.js";
import type {SpaceObject} from "../space.js";

type Point = {x:number;y:number};

function roundedRect(ctx:CanvasRenderingContext2D,x:number,y:number,width:number,height:number,radius:number) {
    const r=Math.min(radius,width/2,height/2);
    ctx.beginPath();
    ctx.moveTo(x+r,y);
    ctx.lineTo(x+width-r,y);
    ctx.quadraticCurveTo(x+width,y,x+width,y+r);
    ctx.lineTo(x+width,y+height-r);
    ctx.quadraticCurveTo(x+width,y+height,x+width-r,y+height);
    ctx.lineTo(x+r,y+height);
    ctx.quadraticCurveTo(x,y+height,x,y+height-r);
    ctx.lineTo(x,y+r);
    ctx.quadraticCurveTo(x,y,x+r,y);
    ctx.closePath();
}

function paintStand(ctx:CanvasRenderingContext2D,quad:MonitorQuad,base:Point,outline:string,stand:string) {
    if (quad.length!==4) return;
    const a=quad[2],b=quad[3];
    const x=(a.x+b.x)/2,y=(a.y+b.y)/2;
    const end=base;
    ctx.strokeStyle=outline;ctx.lineWidth=9;
    ctx.beginPath();ctx.moveTo(x,y);ctx.lineTo(end.x,end.y);ctx.stroke();
    ctx.strokeStyle=stand;ctx.lineWidth=5;
    ctx.beginPath();ctx.moveTo(x-1,y);ctx.lineTo(end.x-1,end.y);ctx.stroke();
    ctx.fillStyle=outline;
    ctx.beginPath();ctx.moveTo(end.x-13,end.y);ctx.lineTo(end.x-7,end.y-3);
    ctx.lineTo(end.x+7,end.y-3);ctx.lineTo(end.x+13,end.y);
    ctx.lineTo(end.x+13,end.y+3);ctx.lineTo(end.x-13,end.y+3);ctx.closePath();ctx.fill();
}

function paintPlane(ctx:CanvasRenderingContext2D,quad:MonitorQuad,width:number,height:number,draw:(ctx:CanvasRenderingContext2D)=>void) {
    if (quad.length!==4) return;
    ctx.save();
    ctx.transform(...screenMatrix(quad,width,height));
    draw(ctx);
    ctx.restore();
}

// Catalog objects bring their own housing. Their screens use the same
// 640 x 360 plane as a standalone monitor, including the idle background.
export function paintMonitorCasing(mark:HTMLElement,monitor:SpaceObject,surfaces:MonitorQuad[],
                                   playback:boolean,renderScale:number) {
    const {casing:geometry, selected} = monitor;
    const width=parseFloat(mark.style.width),height=parseFloat(mark.style.height);
    if (!(width>0&&height>0) || !mark.parentElement) return;
    const front=geometry?.front ?? true;
    const planes=geometry && !front ? [normalizedQuad(geometry.quad,width,height)] : surfaces;
    if (!planes.some(quad=>quad.length===4)) return;
    const raster=screenRaster(width,height,renderScale);
    const backing=document.createElement("canvas"),overlay=document.createElement("canvas");
    for (const canvas of [backing,overlay]) {
        canvas.width=raster.width;
        canvas.height=raster.height;
    }
    const bg=backing.getContext("2d"),fg=overlay.getContext("2d");
    if (!bg||!fg) return;
    for (const ctx of [bg,fg]) ctx.scale(backing.width/width,backing.height/height);
    const style = getComputedStyle(mark);
    const color = (key:string) => style.getPropertyValue("--"+key).trim();
    const casing=color("monitor-casing"), outline=color("monitor-outline"), stand=color("monitor-stand");
    if (geometry) paintStand(bg,geometry.quad,geometry.standBase,outline,stand);
    for (const quad of planes) paintPlane(bg,quad,width,height,ctx=>{
        if (geometry) {
            ctx.fillStyle=casing;
            roundedRect(ctx,-6,-6,652,372,5);ctx.fill();
            ctx.lineWidth=selected?3:2;
            ctx.strokeStyle=selected?color("brand"):outline;
            const inset=ctx.lineWidth/2;
            roundedRect(ctx,-6+inset,-6+inset,652-ctx.lineWidth,372-ctx.lineWidth,5-inset);ctx.stroke();
        }
        ctx.fillStyle=!front ? color("monitor-back") : playback ? color("deepest") : "white";
        ctx.fillRect(0,0,640,360);
    });
    for (const quad of planes) paintPlane(fg,quad,width,height,ctx=>{
        if (front) {
            ctx.fillStyle=casing;ctx.fillRect(0,350,640,10);
            ctx.fillStyle=color("monitor-indicator");roundedRect(ctx,604,353,12,3,1);ctx.fill();
            return;
        }
        ctx.fillStyle=casing;
        roundedRect(ctx,270,136,100,88,8);ctx.fill();
        ctx.lineWidth=2;ctx.strokeStyle=outline;roundedRect(ctx,271,137,98,86,7);ctx.stroke();
        ctx.fillStyle=stand;roundedRect(ctx,303,156,34,48,4);ctx.fill();
        ctx.fillStyle=casing;
        for(let i=0;i<9;++i) { roundedRect(ctx,240+i*18,44,8,34,3);ctx.fill(); }
        ctx.fillStyle=stand;ctx.font=color("font-title")+" "+style.fontFamily;ctx.textAlign="left";ctx.textBaseline="bottom";
        const letters=[...(document.documentElement.lang === "en" ? "REAR" : "СЗАДИ")],spacing=4;
        const textWidth=letters.reduce((total,letter)=>total+ctx.measureText(letter).width,0)+spacing*letters.length;
        let textX=320-textWidth/2;
        for(const letter of letters) {
            ctx.fillText(letter,textX,331);
            textX+=ctx.measureText(letter).width+spacing;
        }
    });
    // Keep both layers inside the sprite so the idle fill sits above
    // its artwork and below the video, even for mirrored sprites.
    for (const canvas of [backing,overlay]) {
        canvas.className="space-monitor-casing-part";
        Object.assign(canvas.style,{position:"absolute",inset:"0",width:"100%",height:"100%",
            pointerEvents:"none",zIndex:canvas===backing?"-1":"1"});
        mark.append(canvas);
    }
    return ()=>{ backing.remove(); overlay.remove(); };
}
