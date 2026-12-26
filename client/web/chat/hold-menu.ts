// Some touch browsers never send contextmenu for a button. Cancel as soon as the user scrolls.
export function holdMenu(root:HTMLElement, accepts:(target:Element)=>boolean, open:(event:MouseEvent,touch:boolean)=>void,
                         mouseHold = false) {
    let timer:number | undefined;
    let held = false;
    function cancel() {
        globalThis.clearTimeout(timer);
        timer = undefined;
        root.onpointermove = root.onpointerup = root.onpointercancel = root.onpointerleave = null;
    }
    function show(event:MouseEvent) {
        const longPress = timer !== undefined;
        const touch = "pointerType" in event && event.pointerType==="touch";
        cancel();
        const target = event.target as Element;
        if (!root.isConnected || !root.contains(target) || !accepts(target)) return;
        event.preventDefault();
        event.stopPropagation();
        if (!held) open(event,touch);
        held = longPress || touch;
    }
    root.oncontextmenu = event => {
        // Some browsers send a native menu before Qt's press-and-hold interval.
        if (timer !== undefined) {
            event.preventDefault();
            event.stopPropagation();
        } else show(event);
    };
    root.onkeydown = () => { held = false; };
    root.onpointerdown = event => {
        cancel();
        held = false;
        if (event.pointerType !== "touch" && !(mouseHold && event.button === 0)) return;
        if (!event.isPrimary || !accepts(event.target as Element)) return;
        const {clientX,clientY} = event;
        timer = globalThis.setTimeout(()=>show(event),800);
        root.onpointerup = root.onpointercancel = cancel;
        if (mouseHold) root.onpointerleave = cancel;
        root.onpointermove = e => {
            if (Math.hypot(e.clientX-clientX,e.clientY-clientY)>10) cancel();
        };
    };
    // Touchend still targets the original element, but the generated click
    // can hit a control in the new popup underneath the finger.
    root.addEventListener("touchend",event=>{
        if (held && event.cancelable) event.preventDefault();
    },{passive:false});
    root.addEventListener("click",event=>{
        if (held && event.detail) {
            event.preventDefault();
            event.stopImmediatePropagation();
        }
    },true);
}

export function reactionMenu(strip:HTMLElement, open:(emoji:string,x:number,y:number)=>void) {
    const emoji = (target:Element)=>target.closest<HTMLElement>(".reaction")?.dataset.emoji;
    holdMenu(strip,target=>!!emoji(target),event=>open(emoji(event.target as Element)!,event.clientX,event.clientY));
}
