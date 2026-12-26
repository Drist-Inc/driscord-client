import { iconButton } from "./popout.js";

type FullscreenVideo = HTMLVideoElement & { webkitEnterFullscreen?: () => void };
type TileActions = {
    activate(): void;
    suppressed?(): boolean;
    settings?(): void;
    stop?(): void;
    picture?(): void;
};

// Fullscreen belongs to the stage, so the grid, a replacement camera and
// the returning stream stay in the same fullscreen session.
export function stageActions(stage: HTMLElement, restore: () => void, layout: () => void,
                             error: (message: string) => void) {
    const fullscreen = () => document.fullscreenElement === stage;
    let activeTile: HTMLElement | undefined;
    let collapse: number | undefined;
    function cancelCollapse() {
        clearTimeout(collapse);
        collapse = undefined;
    }
    function exit() {
        cancelCollapse();
        if (fullscreen()) void document.exitFullscreen().catch(() => error("Не удалось выйти из полноэкранного режима."));
    }
    const leave = iconButton("minimize", "Выйти из полноэкранного режима", exit);
    leave.className = "grid-fullscreen-exit";
    leave.hidden = true;
    stage.append(leave);
    stage.onfullscreenchange = () => {
        cancelCollapse();
        stage.classList.toggle("hide-overlays", fullscreen() && stage.classList.contains("touch-layout"));
        activeTile?.classList.remove("hide-controls");
        layout();
    };

    function sync(focused: HTMLElement | undefined, mobile: boolean) {
        if (activeTile !== focused) {
            cancelCollapse();
            focused?.classList.remove("hide-controls");
            activeTile = focused;
        }
        stage.classList.toggle("touch-layout", mobile);
        leave.hidden = !fullscreen() || !!focused;
        if (!focused || !mobile) stage.classList.remove("hide-overlays");
        const button = focused?.querySelector<HTMLButtonElement>(".tile-controls .fullscreen");
        if (button && focused) {
            button.disabled = !fullscreen() && focused.classList.contains("ended");
            const icon = fullscreen() ? "#i-minimize" : "#i-maximize";
            const use = button.querySelector("use")!;
            if (use.getAttribute("href") !== icon) {
                use.setAttribute("href", icon);
                button.title = button.ariaLabel = fullscreen() ? "Выйти из полноэкранного режима" : "На весь экран";
            }
        }
    }

    function bind(card: HTMLElement, actions: TileActions, video?: FullscreenVideo) {
        const mobile = () => stage.classList.contains("touch-layout");
        function toggle() {
            if (fullscreen()) return exit();
            if (!card.classList.contains("expanded")) return;
            restore();
            if (document.fullscreenEnabled)
                void stage.requestFullscreen().catch(() => error("Полноэкранный режим недоступен."));
            else video?.webkitEnterFullscreen?.();
        }
        const controls = document.createElement("div");
        controls.className = "tile-controls";
        controls.onclick = event => event.stopPropagation();
        const back = iconButton("chevron-down", "Вернуться к звонку", actions.activate);
        back.className = "back";
        controls.append(back);
        if (actions.settings) controls.append(iconButton("settings", "Настройки трансляции", actions.settings));
        if (actions.stop) {
            const stop = iconButton("monitor-off", actions.settings ? "Остановить трансляцию" : "Остановить просмотр", actions.stop);
            stop.className = "stop";
            controls.append(stop);
        }
        if (actions.picture) {
            const picture = iconButton("picture-in-picture", "Картинка в картинке", actions.picture);
            const update = () => { picture.disabled = !video?.videoWidth || !video.videoHeight; };
            update();
            video?.addEventListener("resize", update);
            controls.append(picture);
        }
        if (document.fullscreenEnabled || video?.webkitEnterFullscreen) {
            const full = iconButton("maximize", "На весь экран", toggle);
            full.className = "fullscreen";
            controls.append(full);
        }
        // Fullscreen touch controls omit both the back and fullscreen buttons.
        const touchWidth = (count: number) => Math.max(0, count * 44 + (count - 1) * 8) + "px";
        card.style.setProperty("--action-width", touchWidth(controls.childElementCount));
        card.style.setProperty("--fullscreen-action-width", touchWidth(controls.querySelectorAll("button:not(.back,.fullscreen)").length));
        card.append(controls);

        // MediaTile.qml activates the first click immediately, except in
        // fullscreen where a second click takes precedence over collapse.
        let collapsedByClick = false;
        // A double click on the picture can select the name underneath it.
        // Keep text selection confined to an intentional drag on a label.
        card.addEventListener("mousedown", event => {
            if (event.detail > 1 && !(event.target as Element).closest("button,.media-participant-name,.media-stream-stats,.media-stream-viewers-popup"))
                event.preventDefault();
        });
        card.onclick = event => {
            if (actions.suppressed?.() || (!mobile() && event.detail === 2)) return;
            const selection = card.ownerDocument.getSelection();
            if (selection && !selection.isCollapsed && card.contains(selection.anchorNode) && selection.toString()) return;
            const expanded = card.classList.contains("expanded");
            collapsedByClick = false;
            cancelCollapse();
            if (mobile() && expanded) {
                if (fullscreen()) stage.classList.toggle("hide-overlays");
                else card.classList.toggle("hide-controls");
            } else if (expanded && fullscreen()) {
                // Browsers do not expose the OS double-click interval.
                collapse = window.setTimeout(() => {
                    if (fullscreen() && stage.contains(card) && card.classList.contains("expanded")) actions.activate();
                }, 500);
            } else {
                collapsedByClick = expanded;
                actions.activate();
            }
        };
        card.ondblclick = event => {
            if (event.button !== 0 || mobile() || collapsedByClick || actions.suppressed?.() ||
                (event.target as Element).closest("button,.media-stream-stats,.media-stream-viewers-popup")) return;
            cancelCollapse();
            toggle();
        };
    }
    return { bind, sync, exit, fullscreen };
}
