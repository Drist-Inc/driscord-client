export type AvatarReelDescriptor = {posterUrl:string;url:string;frames:number;fps:number};

type AvatarReel = AvatarReelDescriptor & {
    host:HTMLElement;
    atlas:HTMLElement;
    playing:boolean;
    loaded:boolean;
    failed:boolean;
    loading:HTMLImageElement|null;
    animation:Animation|null;
};

const reels = new WeakMap<HTMLElement,AvatarReel>();
let reducedMotion:MediaQueryList|undefined;
let observing=false;

function observeMotionChanges() {
    if(observing) return;
    observing=true;
    reducedMotion=matchMedia("(prefers-reduced-motion: reduce)");
    reducedMotion.addEventListener("change",syncConnectedReels);
    document.addEventListener("visibilitychange",syncConnectedReels);
    new MutationObserver(syncConnectedReels).observe(document.body,{attributes:true,attributeFilter:["class"]});
}

export function parseAvatarReel(url:string):AvatarReelDescriptor|undefined {
    const marker=url.indexOf("#reel=");
    if(marker<0) return;
    const parts=url.slice(marker+6).split(",");
    const frames=Number(parts[0]),fps=Number(parts[1]),atlas=parts.slice(2).join(",");
    if(parts.length<3||!Number.isInteger(frames)||frames<2||frames>64||
        !Number.isInteger(fps)||fps<1||fps>30||!/^\/users\/\d+\/avatar-animation\/[a-f\d]{64}$/i.test(atlas)) return;
    return {posterUrl:url.slice(0,marker),url:atlas,frames,fps};
}

function canPlay(host:HTMLElement) {
    observeMotionChanges();
    return !reducedMotion!.matches&&!document.body.classList.contains("reduced-motion")&&
        host.ownerDocument.visibilityState==="visible";
}

function keyframes(reel:AvatarReel):Keyframe[] {
    const columns=Math.min(8,reel.frames),rows=Math.ceil(reel.frames/8);
    const frame=(index:number,offset:number):Keyframe=>({
        backgroundPosition:(index%columns)*100/Math.max(1,columns-1)+"% "+
            Math.floor(index/columns)*100/Math.max(1,rows-1)+"%",
        offset,easing:"steps(1,end)",
    });
    return [...Array.from({length:reel.frames},(_,index)=>frame(index,index/reel.frames)),frame(0,1)];
}

function sync(reel:AvatarReel) {
    if(!reel.playing||!canPlay(reel.host)) {
        reel.animation?.pause();
        return;
    }
    if(reel.failed) return;
    if(!reel.loaded) {
        if(reel.loading) return;
        const image=new Image();
        reel.loading=image;
        image.onload=()=>{
            if(reels.get(reel.host)!==reel) return;
            reel.loading=null;
            reel.loaded=true;
            const columns=Math.min(8,reel.frames),rows=Math.ceil(reel.frames/8);
            reel.atlas.style.backgroundImage="url(\""+reel.url+"\")";
            reel.atlas.style.backgroundSize=columns*100+"% "+rows*100+"%";
            reel.atlas.dataset.ready="true";
            reel.animation=reel.atlas.animate(keyframes(reel),{
                duration:1000*reel.frames/reel.fps,iterations:Infinity,
            });
            reel.animation.pause();
            reel.animation.currentTime=0;
            sync(reel);
        };
        image.onerror=()=>{
            if(reels.get(reel.host)!==reel) return;
            reel.loading=null;
            reel.failed=true;
        };
        image.src=reel.url;
        return;
    }
    reel.animation?.play();
}

function syncConnectedReels() {
    for(const host of document.querySelectorAll<HTMLElement>(".has-avatar-reel")) {
        const reel=reels.get(host);
        if(reel) sync(reel);
    }
}

export function attachAvatarReel(host:HTMLElement,reel:AvatarReelDescriptor) {
    const atlas=document.createElement("span");
    atlas.className="avatar-reel";
    atlas.setAttribute("aria-hidden","true");
    host.append(atlas);
    reels.set(host,{...reel,host,atlas,playing:false,loaded:false,failed:false,loading:null,animation:null});
    host.classList.add("has-avatar-reel");
}

export function clearAvatarReel(host:HTMLElement) {
    const reel=reels.get(host);
    if(!reel) return;
    reel.animation?.cancel();
    if(reel.loading) {
        reel.loading.onload=null;
        reel.loading.onerror=null;
        reel.loading.removeAttribute("src");
    }
    reels.delete(host);
}

export function setAvatarReelMotion(host:HTMLElement,playing:boolean) {
    const reel=reels.get(host);
    if(!reel) return;
    reel.playing=playing;
    sync(reel);
}
