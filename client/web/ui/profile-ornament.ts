import { resolveOrnament, type Asset, type ProfilePainter } from "driscord-ornaments";

type Decoration = {id:string; style?:string; color?:string; accent?:string; asset?:Asset};
type Size = {naturalWidth:number; naturalHeight:number};
export type OrnamentMotion = "always" | "hover" | "still";

export function effectAtlas(art?:Asset|null, image?:Size) {
    const {url,frames,fps} = art ?? {};
    if (!url || !frames || !fps || !Number.isInteger(frames) || frames<2 || frames>60 ||
        !Number.isInteger(fps) || fps<1 || fps>30) return;
    const columns=Math.min(8,frames), rows=Math.ceil(frames/8);
    if (image && (image.naturalWidth<=0 || image.naturalHeight<=0 ||
        image.naturalWidth%columns || image.naturalHeight%rows)) return;
    return {url,frames,fps,columns,rows};
}

export function validFrameSlice(art?:Asset|null, image?:Size) {
    const slice=art?.slice;
    if (!art?.url || !slice || !Number.isInteger(slice) || slice<1) return 0;
    return !image || (image.naturalWidth>2*slice && image.naturalHeight>2*slice) ? slice : 0;
}

// The two 2600 ms legs in QML use InOutSine. Sample once, then let the compositor interpolate.
const pulse = Array.from({length:65},(_,i)=>({opacity:0.88-0.12*Math.cos(Math.PI*i/64)}));

function atlasAnimation(layer:HTMLElement, atlas:NonNullable<ReturnType<typeof effectAtlas>>) {
    const {url,frames,fps,columns,rows}=atlas;
    layer.style.backgroundImage="url("+url+")";
    layer.style.backgroundSize=columns*100+"% "+rows*100+"%";
    const cells=Array.from({length:frames},(_,i)=>({
        backgroundPosition:(i%columns)*100/(columns-1)+"% "+Math.floor(i/columns)*100/Math.max(1,rows-1)+"%",
        offset:i/frames,easing:"steps(1,end)"
    }));
    return layer.animate([...cells,{...cells[0],offset:1}],{duration:1000*frames/fps,iterations:Infinity});
}

export function syncAnimation(animation:Animation, atlas:boolean, active:boolean, reduced:boolean) {
    if (!active || reduced) {
        animation.pause();
        // An inactive atlas retains its cell. A stopped Canvas has full opacity.
        if (!atlas || reduced) animation.currentTime = atlas ? 0 : 2600;
    } else if (animation.playState==="paused") {
        if (!atlas) animation.currentTime=0;
        animation.play();
    }
}

type Ornament = {
    matches:(cover:HTMLElement,effect?:Decoration,frame?:Decoration,mode?:OrnamentMotion)=>boolean;
    refresh:()=>void;
    dispose:()=>void;
    elapsed:()=>CSSNumberish|null;
};
const ornaments = new WeakMap<HTMLElement,Ornament>();

export function refreshOrnaments() {
    document.querySelectorAll<HTMLElement>("[data-profile-ornament]").forEach(card=>ornaments.get(card)?.refresh());
}

export function clearOrnament(card:HTMLElement) {
    ornaments.get(card)?.dispose();
    ornaments.delete(card);
    delete card.dataset.profileOrnament;
}

function tint(color:string, opacity:number) {
    const rgb = parseInt(color.slice(1),16);
    return "rgba("+(rgb>>16)+","+((rgb>>8)&255)+","+(rgb&255)+","+opacity+")";
}

function vectorLayer(layer:HTMLElement, decoration:Decoration, paint:ProfilePainter) {
    const canvas=document.createElement("canvas");
    layer.append(canvas);
    let lastPaint="";
    return (radius:number,scale:number,theme:CSSStyleDeclaration)=>{
        const bounds=canvas.getBoundingClientRect();
        if (bounds.width<=0 || bounds.height<=0) return;
        const ratio=window.devicePixelRatio || 1;
        const width=Math.max(1,Math.round(bounds.width*ratio)), height=Math.max(1,Math.round(bounds.height*ratio));
        const ink=decoration.color || theme.getPropertyValue("--brand").trim(), accent=decoration.accent || ink;
        const spaces=Object.fromEntries([2,4,8,12,32].map(n=>["space"+n,(parseFloat(theme.getPropertyValue("--space-"+n))||n)*scale]));
        const signature=[width,height,canvas.clientWidth,canvas.clientHeight,radius,ink,accent,...Object.values(spaces)].join(",");
        if (signature===lastPaint) return;
        canvas.width=width;
        canvas.height=height;
        const painter=canvas.getContext("2d");
        const w=canvas.clientWidth, h=canvas.clientHeight;
        if (!painter || !w || !h) return;
        painter.setTransform(width/w,0,0,height/h,0,0);
        paint(painter,{width:w,height:h,ink,accent,curve:radius,spaces,tint});
        lastPaint=signature;
    };
}

export function mountOrnament(card:HTMLElement, cover:HTMLElement, effect:Decoration|undefined, frame:Decoration|undefined,
                              mode:OrnamentMotion, reducedMotion:MediaQueryList) {
    const mounted=ornaments.get(card);
    const themeId=document.documentElement.dataset.themeId;
    // Presence and draft updates can repaint a card without changing its artwork.
    if (mounted?.matches(cover,effect,frame,mode)) return;
    const previous=card.dataset.profileOrnament===effect?.id ? mounted?.elapsed() : null;
    clearOrnament(card);
    if (!effect && !frame) return;

    const miniature=card.classList.contains("decoration-miniature");
    const preview=miniature || card.classList.contains("server-invite-thumbnail");
    const motion=document.createElement("span"), ring=document.createElement("span");
    motion.className="profile-motion";
    ring.className="profile-ornament";
    const effectArt=resolveOrnament(themeId,"effect",effect);
    const frameArt=resolveOrnament(themeId,"frame",frame);
    const atlas=effectAtlas(effectArt.asset);
    const slice=validFrameSlice(frameArt.asset);
    let animation:Animation|undefined, loadedAtlas=false, loadedFrame=false, requested=false;
    const images=new Set<HTMLImageElement>();
    let drawEffect:ReturnType<typeof vectorLayer>|undefined, drawFrame:typeof drawEffect;
    if (effect && effectArt.paint) {
        drawEffect=vectorLayer(motion,effect,effectArt.paint);
        animation=motion.animate(pulse,{duration:2600,direction:"alternate",iterations:Infinity});
        if (!atlas && previous!=null) animation.currentTime=previous;
    }
    if (effect && (animation || atlas)) {
        motion.dataset.effectId=effect.id;
        motion.dataset.effect=effect.style;
        cover.append(motion);
    }
    if (frame && frameArt.paint)
        drawFrame=vectorLayer(ring,frame,frameArt.paint);
    if (frame && (ring.firstChild || slice)) {
        ring.dataset.frame=frame.style;
        card.append(ring);
    }

    function syncMotion() {
        if (!animation) return;
        const reduced=reducedMotion.matches || document.body.classList.contains("reduced-motion");
        const active=mode!=="still" && !document.hidden && !document.body.classList.contains("simple-appearance")
            && (mode!=="hover" || card.matches(":hover")) && motion.offsetHeight>0;
        syncAnimation(animation,loadedAtlas,active,reduced);
    }

    function load(url:string, ready:(image:HTMLImageElement)=>void) {
        const image=new Image();
        images.add(image);
        image.onload=()=>{ images.delete(image); ready(image); refresh(); };
        image.onerror=()=>images.delete(image);
        image.src=url;
    }

    function refresh() {
        const enabled=preview || !document.body.classList.contains("simple-appearance");
        if (enabled && !requested) {
            requested=true;
            if (atlas) load(atlas.url,image=>{
                if (!effectAtlas(effectArt.asset,image)) return;
                animation?.cancel();
                motion.replaceChildren();
                drawEffect=effect && effectArt.overlay ? vectorLayer(motion,effect,effectArt.overlay) : undefined;
                motion.classList.add("has-atlas");
                loadedAtlas=true;
                animation=atlasAnimation(motion,atlas);
                if (previous!=null) animation.currentTime=previous;
            });
            if (slice && frameArt.asset?.url) {
                const url=frameArt.asset.url;
                load(url,image=>{
                    if (!validFrameSlice(frameArt.asset,image)) return;
                    drawFrame=undefined;
                    ring.replaceChildren();
                    loadedFrame=true;
                    ring.style.border=slice+"px solid transparent";
                    ring.style.borderImage="url("+url+") "+slice+" / "+slice+"px";
                });
            }
        }
        syncMotion();
        if (!enabled || !card.clientWidth || !card.clientHeight) return;
        // ProfileAppearanceDialog scales the entire 300 x 204 reference card.
        const scale=miniature ? card.clientWidth/300 : 1;
        if (loadedFrame) {
            const fit=Math.min(scale,card.clientWidth/(2*slice+1),card.clientHeight/(2*slice+1));
            ring.style.borderImageWidth=slice*fit+"px";
        }
        const radius=miniature && !document.body.classList.contains("classic-chrome")
            ? 12*scale : parseFloat(getComputedStyle(card).borderTopLeftRadius);
        if (loadedAtlas) motion.style.borderRadius=radius+"px";
        if (drawEffect || drawFrame) {
            const theme=getComputedStyle(document.documentElement);
            drawEffect?.(radius,scale,theme);
            drawFrame?.(radius,scale,theme);
        }
    }

    const observer=new ResizeObserver(refresh);
    observer.observe(card);
    observer.observe(cover);
    if (mode==="hover") {
        card.addEventListener("mouseenter",syncMotion);
        card.addEventListener("mouseleave",syncMotion);
    }
    card.dataset.profileOrnament=effect?.id ?? "";
    ornaments.set(card,{
        matches:(target,nextEffect,nextFrame,nextMode)=>themeId===document.documentElement.dataset.themeId &&
            target===cover && nextEffect===effect && nextFrame===frame &&
            nextMode===mode && (!effect || motion.parentElement===cover) && (!frame || ring.parentElement===card),
        refresh() {
            if (themeId!==document.documentElement.dataset.themeId)
                mountOrnament(card,cover,effect,frame,mode,reducedMotion);
            else refresh();
        },
        elapsed:()=>loadedAtlas || !atlas ? animation?.currentTime ?? null : null,
        dispose() {
            observer.disconnect();
            for (const image of images) image.onload=image.onerror=null;
            animation?.cancel();
            motion.remove();
            ring.remove();
            card.removeEventListener("mouseenter",syncMotion);
            card.removeEventListener("mouseleave",syncMotion);
        }
    });
    // ResizeObserver paints on first layout. Avoid forcing layout while building the picker grid.
    if (animation && (!previous || atlas)) syncAnimation(animation,false,false,false);
}
