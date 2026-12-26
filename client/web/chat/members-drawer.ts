// MainScreen.qml uses a modal Qt Quick Basic Drawer on the right edge.
export function withinMembersEdge(x: number, width: number, scale: number) {
    return x >= width - Math.min(width / 3, 64 * scale) && x <= width;
}

export function settleMembersDrag(position: number, velocity: number, opened: boolean) {
    if (Math.abs(velocity) > 0.3) return velocity < 0;
    if (position > 0.7) return true;
    if (position < 0.3) return false;
    return !opened;
}

export function mountMembersDrawer(app: HTMLElement, panel: HTMLElement,
                                   available: () => boolean, change: (open: boolean) => void) {
    const drawer = document.createElement("dialog");
    drawer.id = "mobile-members-drawer";
    drawer.setAttribute("aria-label", panel.getAttribute("aria-label")!);
    app.append(drawer);
    const parent = panel.parentElement!;
    const heading = panel.querySelector("header")!;
    heading.tabIndex = -1;
    const reduced = matchMedia("(prefers-reduced-motion: reduce)");
    let position = 0, frame = 0;
    let drag: { id: number; x: number; y: number; last: number; time: number;
                velocity: number; opened: boolean; moving: boolean } | undefined;

    function paint(value: number) {
        position = Math.max(0, Math.min(1, value));
        drawer.style.setProperty("--drawer-position", String(position));
    }
    function present() {
        if (drawer.open) return;
        const active = document.activeElement;
        if (active instanceof HTMLElement && active.matches("textarea, input, [contenteditable=true]")) active.blur();
        drawer.append(panel);
        drawer.showModal();
        heading.focus({preventScroll:true});
    }
    function hide() {
        if (!drawer.open) return;
        drawer.close();
        parent.append(panel);
    }
    function setOpen(open: boolean, immediate = false) {
        cancelAnimationFrame(frame);
        drag = undefined;
        if (open) present();
        if (!drawer.open) return;
        const from = position, to = Number(open);
        // Basic/Drawer.qml animates the remaining fraction at five widths per second.
        const duration = immediate || reduced.matches || document.body.classList.contains("reduced-motion")
            ? 0 : Math.abs(to - from) * 200;
        const start = performance.now();
        function step(time: number) {
            const t = duration ? Math.min(1, Math.max(0, (time - start) / duration)) : 1;
            const eased = t < 0.5 ? 2 * t * t : 1 - 2 * (1 - t) ** 2;
            paint(from + (to - from) * eased);
            if (t < 1) frame = requestAnimationFrame(step);
            else if (!open) hide();
        }
        step(start);
    }
    drawer.oncancel = event => {
        event.preventDefault();
        change(false);
    };
    // A captured swipe ends with a click targeted at the dialog, even if it began outside.
    let pressedBackdrop = false;
    drawer.onpointerdown = event => { pressedBackdrop = event.target === drawer; };
    drawer.onclick = event => {
        if (pressedBackdrop && event.target === drawer) change(false);
        pressedBackdrop = false;
    };

    function begin(event: TouchEvent | PointerEvent) {
        if ("touches" in event && event.touches.length !== 1) {
            cancel();
            return;
        }
        if (!available() || !(event.target instanceof Element) || !app.contains(event.target) ||
            event.target.closest("dialog") !== (drawer.open ? drawer : null) ||
            document.querySelector(":popover-open, dialog[open]:not(#mobile-members-drawer)") ||
            document.fullscreenElement) return;
        const finger = "touches" in event ? event.touches[0] : event;
        if (!drawer.open && !withinMembersEdge(finger.clientX, window.innerWidth, Number(document.documentElement.style.zoom) || 1)) return;
        drag = {id:"identifier" in finger ? finger.identifier : finger.pointerId, x:finger.clientX, y:finger.clientY, last:finger.clientX,
                time:event.timeStamp, velocity:0, opened:drawer.open, moving:false};
        // Only the edge candidate needs a non-passive listener. Leave normal scrolling alone.
        if ("touches" in event) document.addEventListener("touchmove", move, {capture:true, passive:false});
    }
    function move(event: TouchEvent | PointerEvent) {
        if (!drag) return;
        const finger = "touches" in event ? event.touches[0] : event;
        if ("touches" in event && (event.touches.length !== 1 || event.touches[0].identifier !== drag.id)) return cancel();
        if (!available() || !event.cancelable) return cancel();
        const dx = finger.clientX - drag.x, dy = finger.clientY - drag.y;
        if (!drag.moving) {
            if (Math.abs(dx) < 8 && Math.abs(dy) < 8) return;
            if (Math.abs(dx) <= Math.abs(dy) || (drag.opened ? dx < 0 : dx > 0)) return cancel();
            drag.moving = true;
            pressedBackdrop = false;
            cancelAnimationFrame(frame);
            present();
            if ("pointerId" in event) drawer.setPointerCapture(event.pointerId);
        }
        event.preventDefault();
        const elapsed = event.timeStamp - drag.time;
        if (elapsed > 0) drag.velocity = (finger.clientX - drag.last) / elapsed;
        drag.last = finger.clientX;
        drag.time = event.timeStamp;
        paint(Number(drag.opened) - dx / panel.getBoundingClientRect().width);
    }
    function end(event?: TouchEvent | PointerEvent) {
        document.removeEventListener("touchmove", move, true);
        const current = drag;
        drag = undefined;
        if (!current?.moving) return;
        const velocity = event && event.timeStamp - current.time < 100 ? current.velocity : 0;
        change(available() && (event ? settleMembersDrag(position, velocity, current.opened) : current.opened));
    }
    function cancel() { end(); }
    // Touch needs a cancellable move listener so the entire list can still scroll vertically.
    document.addEventListener("pointerdown", event => {
        if (event.isPrimary && event.pointerType !== "touch" && event.button === 0) begin(event);
    }, true);
    document.addEventListener("pointermove", event => {
        if (event.pointerType !== "touch" && drag?.id === event.pointerId) move(event);
    }, true);
    document.addEventListener("pointerup", event => {
        if (event.pointerType !== "touch" && drag?.id === event.pointerId) end(event);
    }, true);
    document.addEventListener("pointercancel", event => {
        if (event.pointerType !== "touch" && drag?.id === event.pointerId) cancel();
    }, true);
    document.addEventListener("touchstart", begin, {capture:true, passive:true});
    document.addEventListener("touchend", end, {capture:true, passive:true});
    document.addEventListener("touchcancel", cancel, {capture:true, passive:true});
    return {setOpen};
}
