// MainScreen.qml uses a single MobileSlide on the row below the call banners.
export function navigationDepth(mode: "home" | "server" | "content", serverId: string,
                                voiceChat: boolean, privateCall: boolean) {
    if (mode === "home") return 0;
    if (mode === "server") return 1;
    if (voiceChat) return 3;
    return !serverId || privateCall ? 1 : 2;
}

export function mountMobileNavigation(app: HTMLElement, row: HTMLElement) {
    const reduced = matchMedia("(prefers-reduced-motion: reduce)");
    let depth = -1;
    let slide: Animation | undefined;
    function stop() {
        slide?.cancel();
        slide = undefined;
    }
    function syncMotion() {
        if (reduced.matches || document.body.classList.contains("reduced-motion")) stop();
    }
    const observer = new MutationObserver(syncMotion);
    observer.observe(document.body, { attributes:true, attributeFilter:["class"] });
    reduced.addEventListener("change", syncMotion);
    return {
        update(next: number) {
            if (next === depth) return;
            const previous = depth;
            depth = next;
            stop();
            if (previous < 0 || depth < 0 || reduced.matches || document.body.classList.contains("reduced-motion")) return;
            const style = getComputedStyle(app);
            const duration = parseFloat(style.getPropertyValue("--anim-normal"));
            if (duration > 0) slide = row.animate(
                [{ transform: "translateX(" + (depth > previous ? 12 : -12) + "px)" }, { transform: "translateX(0)" }],
                { duration, easing: style.getPropertyValue("--ease-standard").trim() });
        },
        destroy() {
            stop();
            observer.disconnect();
            reduced.removeEventListener("change", syncMotion);
        }
    };
}
