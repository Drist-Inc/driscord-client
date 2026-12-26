// ChatView.qml defers new automatic playback until 120 ms after a mobile flick.
// A resize or following the newest message can scroll without any user gesture.
export function mountMediaMotion(view:HTMLElement, mobileQuery:string, settled:()=>void) {
    let timer:number | undefined;
    let touch:Touch | undefined;
    const mobile = () => view.ownerDocument.defaultView!.matchMedia(mobileQuery).matches;

    function reset() {
        globalThis.clearTimeout(timer);
        timer = undefined;
    }
    function move() {
        if (!mobile()) return;
        reset();
        timer = globalThis.setTimeout(()=>{
            timer = undefined;
            settled();
        },120);
    }
    function extend() {
        if (timer !== undefined) move();
    }

    view.addEventListener("touchstart",event=>{
        touch = event.touches.length===1 ? event.touches[0] : undefined;
    },{passive:true});
    view.addEventListener("touchmove",event=>{
        if (!touch || event.touches.length!==1) return;
        const dx = event.touches[0].clientX-touch.clientX;
        const dy = event.touches[0].clientY-touch.clientY;
        if (Math.abs(dy)>4 && Math.abs(dy)>=Math.abs(dx)) move();
    },{passive:true});
    view.addEventListener("touchend",()=>{ touch = undefined; extend(); },{passive:true});
    view.addEventListener("touchcancel",()=>{ touch = undefined; },{passive:true});
    view.addEventListener("wheel",move,{passive:true});
    view.addEventListener("scroll",extend,{passive:true});
    view.addEventListener("keydown",event=>{
        if (event.defaultPrevented || event.altKey || event.ctrlKey || event.metaKey) return;
        if ((event.target as Element).closest("input,textarea,select,button,a,[contenteditable=true],[role=button],video")) return;
        if (["ArrowDown","ArrowUp","PageDown","PageUp","Home","End"," "].includes(event.key)) move();
    });
    return {get active(){return timer !== undefined && mobile();},reset};
}
