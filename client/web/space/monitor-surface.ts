import type {VisibilityMask} from "../space.js";

type Media = HTMLVideoElement | HTMLImageElement;
export type MonitorQuad = { x:number; y:number }[];

// SpaceMonitor.qml keeps the preview moving until this surface can paint
// its first live frame. A replacement publisher must start with an empty sink.
export function monitorVideos(schedule: () => void) {
    const live = new Map<number, HTMLVideoElement>();
    const previews = new Map<number, HTMLVideoElement>();
    const retained = new Set<HTMLVideoElement>();

    function release(video: HTMLVideoElement) {
        video.removeEventListener("loadeddata", schedule);
        video.pause();
        video.srcObject = null;
    }
    function use(pool: Map<number, HTMLVideoElement>, id: number, stream?: MediaProvider | null) {
        if (!stream) return;
        let video = pool.get(id);
        if (!video || video.srcObject !== stream) {
            if (video) release(video);
            video = document.createElement("video");
            video.autoplay = video.muted = video.playsInline = true;
            if (pool === live) video.addEventListener("loadeddata", schedule, {once:true});
            video.srcObject = stream;
            pool.set(id, video);
        }
        retained.add(video);
        if (video.paused) void video.play().catch(() => undefined);
        return video;
    }
    function select(id: number, stream: MediaProvider | null | undefined, preview: () => MediaProvider | null | undefined) {
        const video = use(live, id, stream);
        if (video && video.readyState >= 2 && video.videoWidth > 0) return video;
        return use(previews, id, preview());
    }
    function finish() {
        for (const pool of [live, previews]) {
            for (const [id, video] of pool) {
                if (retained.has(video)) continue;
                release(video);
                pool.delete(id);
            }
        }
        retained.clear();
    }
    return {select, finish};
}

export function normalizedQuad(quad:MonitorQuad,width:number,height:number):MonitorQuad {
    return quad.map(point=>({x:point.x/width,y:point.y/height}));
}

// SpaceMonitor.qml uses a common 640 x 360 plane, including letterboxing.
export function screenMatrix(quad:MonitorQuad, width:number, height:number) {
    const [tl,tr,,bl] = quad;
    return [(tr.x-tl.x)*width/640, (tr.y-tl.y)*height/640,
        (bl.x-tl.x)*width/360, (bl.y-tl.y)*height/360, tl.x*width, tl.y*height] as const;
}

// SpaceMonitor uses the map zoom and the device pixel ratio. Composite
// the casing and video at one resolution so the screen edges stay aligned.
export function screenRaster(width: number, height: number, renderScale: number) {
    const scale = Math.min(2, Math.max(1, renderScale), 1280 / width, 720 / height);
    return {width:Math.ceil(width * scale), height:Math.ceil(height * scale)};
}

// The casing and stand pass clicks through to the map.
export function monitorTargets(mark:HTMLElement, surfaces:MonitorQuad[],
                               activate:(event:MouseEvent,target:HTMLElement)=>void, masks?: (VisibilityMask|undefined)[]) {
    const targets: HTMLElement[] = [];
    for (const [index,quad] of surfaces.entries()) {
        if (quad.length !== 4) continue;
        const target = document.createElement("span");
        target.className = "space-screen-target interactive";
        Object.assign(target.style, {
            left:mark.style.left, top:mark.style.top, width:mark.style.width, height:mark.style.height,
            zIndex:String(Number(mark.style.zIndex)+1),
            clipPath:"polygon(" + quad.map(p => (p.x*100)+"% "+(p.y*100)+"%").join(",") + ")",
        });
        target.title = mark.title;
        target.onclick = event => {
            event.stopPropagation();
            const mask = masks?.[index];
            if (mask) {
                const b = mark.getBoundingClientRect();
                if (!mask.contains((event.clientX-b.left)/b.width,(event.clientY-b.top)/b.height)) return;
            }
            activate(event,target);
        };
        mark.parentElement!.append(target);
        targets.push(target);
    }
    return () => targets.forEach(target => target.remove());
}

export function screenFit(width:number, height:number) {
    const scale = Math.min(640 / width, 360 / height);
    return [(640 - width*scale)/2, (360 - height*scale)/2, width*scale, height*scale] as const;
}

// One decoder per monitor. Additional screen planes share its video frames.
export function paintMonitor(mark:HTMLElement, media:Media, surfaces:MonitorQuad[], renderScale:number, masks?: (VisibilityMask|undefined)[]) {
    const width = parseFloat(mark.style.width), height = parseFloat(mark.style.height);
    const valid = surfaces.filter(quad => quad.length === 4);
    if (!valid.length || !(width > 0 && height > 0)) return;
    const matrices = valid.map(quad => screenMatrix(quad,width,height));
    Object.assign(media.style, {width:"640px", height:"360px", opacity:"", transformOrigin:"0 0",
        transform:"matrix(" + matrices[0].join(",") + ")"});
    if (matrices.length === 1 && masks?.[0]) {
        const plane = document.createElement("span");
        Object.assign(plane.style, {position:"absolute", inset:"0", clipPath:masks[0].clip(width,height)});
        plane.append(media);
        mark.append(plane);
        return () => plane.remove();
    }
    mark.append(media);
    if (matrices.length === 1) return;

    const raster = screenRaster(width,height,renderScale);
    const paints = matrices.map((matrix,index) => {
        const canvas = document.createElement("canvas");
        canvas.className = "space-screen-part";
        canvas.width = raster.width;
        canvas.height = raster.height;
        Object.assign(canvas.style,{inset:"0",width:"100%",height:"100%",
            clipPath:masks?.[index]?.clip(width,height) ?? ""});
        mark.append(canvas);
        const ctx = canvas.getContext("2d");
        ctx?.scale(canvas.width/width,canvas.height/height);
        ctx?.transform(...matrix);
        return {canvas,ctx};
    });
    const background = getComputedStyle(mark).getPropertyValue("--deepest").trim();
    const video = media instanceof HTMLVideoElement;
    const draw = () => {
        if (!mark.isConnected) return;
        const w = video ? media.videoWidth : media.naturalWidth;
        const h = video ? media.videoHeight : media.naturalHeight;
        if (!w || !h || (video && media.readyState < 2)) return;
        for (const {ctx} of paints) {
            if (!ctx) continue;
            ctx.fillStyle = background;
            ctx.fillRect(0,0,640,360);
            ctx.drawImage(media,...screenFit(w,h));
        }
        media.style.opacity = "0";
    };
    const dispose = video ? observeMonitorVideo(media, mark, draw) : undefined;
    if (!video) {
        media.addEventListener("load",draw);
        draw();
    }
    return () => {
        dispose?.();
        if (!video) media.removeEventListener("load",draw);
        for (const {canvas} of paints) canvas.remove();
    };
}

export function observeMonitorVideo(media:HTMLVideoElement, mark:HTMLElement, draw:()=>void) {
    if (typeof media.requestVideoFrameCallback === "function") {
        let handle:number;
        const next = () => {
            if (!mark.isConnected) return;
            draw();
            handle = media.requestVideoFrameCallback(next);
        };
        next();
        return () => media.cancelVideoFrameCallback(handle);
    }

    // timeupdate is too infrequent for smooth motion on browsers without video frame callbacks.
    let frame = 0;
    const next = () => {
        frame = 0;
        if (!mark.isConnected) return;
        draw();
        if (!media.paused && !media.ended) frame = requestAnimationFrame(next);
    };
    const sync = () => {
        if (media.paused || media.ended) {
            if (frame) cancelAnimationFrame(frame);
            frame = 0;
        } else if (!frame) {
            frame = requestAnimationFrame(next);
        }
    };
    const stateEvents = ["play","playing","pause","ended"];
    for (const event of stateEvents) media.addEventListener(event,sync);
    media.addEventListener("loadeddata",draw);
    media.addEventListener("seeked",draw);
    draw();
    sync();
    return () => {
        if (frame) cancelAnimationFrame(frame);
        for (const event of stateEvents) media.removeEventListener(event,sync);
        media.removeEventListener("loadeddata",draw);
        media.removeEventListener("seeked",draw);
    };
}
