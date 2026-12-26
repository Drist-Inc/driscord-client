import { styleSlider } from "./ui/slider.js";
export { AttachmentPlayer } from "./chat/attachment-player.js";

const icon = (name: string) => {
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    const use = document.createElementNS(svg.namespaceURI, "use");
    use.setAttribute("href", `#i-${name}`);
    svg.append(use);
    return svg;
};
export { mediaStreams } from "./chat/media-streams.js";

const button = (symbol: string, label: string) => {
    const control = document.createElement("button");
    control.type = "button";
    control.className = "web-playback-button";
    control.title = label;
    control.setAttribute("aria-label", label);
    control.append(icon(symbol));
    return control;
};

function clock(seconds: number): string {
    const total = Math.floor(Math.max(0, Number.isFinite(seconds) ? seconds : 0));
    const minutes = Math.floor(total / 60);
    const tail = String(total % 60).padStart(2, "0");
    if (minutes < 60) return `${minutes}:${tail}`;
    return `${Math.floor(minutes / 60)}:${String(minutes % 60).padStart(2, "0")}:${tail}`;
}

export function playback(media: HTMLMediaElement, name: string, artwork?: HTMLElement | null, detail?: string,
    takeControl?: () => void): HTMLElement {
    const video = media instanceof HTMLVideoElement;
    const english = () => media.ownerDocument.documentElement.lang === "en";
    const root = document.createElement("div");
    root.className = `web-playback ${video ? "web-playback-video" : "web-playback-audio"}`;
    root.setAttribute("role", "group");
    root.setAttribute("aria-label", name);
    media.controls = false;
    media.setAttribute("aria-label", name);
    media.draggable = false;
    if (video) media.playsInline = true;

    const title = document.createElement("div");
    title.className = "web-playback-title";
    title.textContent = name;
    const info = document.createElement("div");
    info.className = "web-playback-info";
    info.append(title);
    if (detail) {
        const subtitle = document.createElement("div");
        subtitle.className = "web-playback-detail";
        subtitle.textContent = detail;
        info.append(subtitle);
    }

    const cover = artwork ?? document.createElement("div");
    cover.classList.add("web-playback-cover");
    cover.setAttribute("aria-hidden", "true");
    if (!artwork) cover.append(icon("music"));
    const heading = document.createElement("div");
    heading.className = "web-playback-heading";
    heading.append(info);

    const controls = document.createElement("div");
    controls.className = "web-playback-controls";

    const play = button("play", "Воспроизвести");
    const elapsed = document.createElement("span");
    elapsed.className = "web-playback-time";
    elapsed.textContent = video ? "0:00 / 0:00" : "0:00";
    const seek = document.createElement("input");
    seek.className = "web-playback-range web-playback-seek";
    seek.type = "range";
    seek.min = "0";
    seek.step = "0.01";
    seek.value = "0";
    seek.setAttribute("aria-label", english() ? "Seek" : "Перемотка");
    const paintSeek = styleSlider(seek);
    const duration = document.createElement("span");
    duration.className = "web-playback-time web-playback-duration";
    duration.textContent = "0:00";

    const muted = button("voice", "Выключить звук");
    muted.classList.add("web-playback-mute");
    const volume = document.createElement("input");
    volume.className = "web-playback-range web-playback-volume";
    volume.type = "range";
    volume.min = "0";
    volume.max = "1";
    volume.step = "0.01";
    volume.value = String(media.muted ? 0 : media.volume);
    volume.setAttribute("aria-label", english() ? "Volume" : "Громкость");
    const paintVolume = styleSlider(volume);

    const fullscreen = button("maximize", "На весь экран");
    fullscreen.classList.add("web-playback-fullscreen");
    const updateAvailability = () => {
        fullscreen.hidden = !video || !root.ownerDocument.fullscreenEnabled || typeof root.requestFullscreen !== "function";
    };
    updateAvailability();

    media.preload = media.preload || "metadata";
    root.append(media);
    if (!video) {
        heading.prepend(cover);
        if (detail) heading.append(play);
        root.append(heading);
    }
    play.classList.add("web-playback-play");
    if (!detail || video) controls.append(play);
    controls.append(elapsed, seek);
    if (video) {
        elapsed.classList.add("web-playback-combined-time");
    } else {
        controls.append(duration);
    }
    controls.append(muted, volume);
    if (video) controls.append(fullscreen);
    root.append(controls);

    let seeking = false;
    const updateTime = () => {
        const total = Number.isFinite(media.duration) ? media.duration : 0;
        seek.max = String(Math.max(total, 0.01));
        seek.disabled = total <= 0 || (!video && media.seekable.length === 0);
        if (!seeking) seek.value = String(Math.min(media.currentTime || 0, total));
        paintSeek();
        const position = clock(seeking ? seek.valueAsNumber : media.currentTime);
        const limit = clock(total);
        elapsed.textContent = video ? `${position} / ${limit}` : position;
        elapsed.dataset.longest = video ? `${limit} / ${limit}` : limit;
        duration.textContent = limit;
    };
    const updatePlay = () => {
        const playing = !media.paused && !media.ended;
        play.replaceChildren(icon(playing ? "pause" : "play"));
        const label = english() ? (playing ? "Pause" : "Play") : (playing ? "Пауза" : "Воспроизвести");
        play.title = label;
        play.setAttribute("aria-label", label);
        play.setAttribute("aria-pressed", String(playing));
    };
    const updateMute = () => {
        const isMuted = media.muted;
        muted.replaceChildren(icon(isMuted ? "volume-x" : "voice"));
        const label = english() ? (isMuted ? "Unmute" : "Mute") :
            (isMuted ? "Включить звук" : "Выключить звук");
        muted.title = label;
        muted.setAttribute("aria-label", label);
        muted.setAttribute("aria-pressed", String(isMuted));
        volume.value = String(isMuted ? 0 : media.volume);
        paintVolume();
    };
    const updateFullscreen = () => {
        updateAvailability();
        const active = root.ownerDocument.fullscreenElement === root;
        if (active) takeControl?.();
        fullscreen.replaceChildren(icon(active ? "minimize" : "maximize"));
        const label = english() ? (active ? "Exit full screen" : "Full screen") :
            (active ? "Выйти из полноэкранного режима" : "На весь экран");
        fullscreen.title = label;
        fullscreen.setAttribute("aria-label", label);
        fullscreen.setAttribute("aria-pressed", String(active));
    };

    play.onclick = () => {
        takeControl?.();
        if (media.paused || media.ended) void media.play().catch(() => {});
        else media.pause();
    };
    seek.addEventListener("pointerdown", () => { seeking = true; });
    seek.addEventListener("input", updateTime);
    seek.addEventListener("change", () => {
        if (!seek.disabled) {
            takeControl?.();
            media.currentTime = seek.valueAsNumber;
        }
        seeking = false;
        updateTime();
    });
    seek.addEventListener("keydown", event => {
        if (event.key !== "ArrowLeft" && event.key !== "ArrowRight") return;
        event.preventDefault();
        event.stopPropagation();
        takeControl?.();
        const forward = (event.key === "ArrowRight") !== (getComputedStyle(seek).direction === "rtl");
        media.currentTime = Math.max(0, Math.min(media.duration, media.currentTime + (forward ? 1 : -1)));
        updateTime();
    });
    // A drag may end outside the control. Let the native change event commit
    // the final position first, even for pointerup on the thumb itself.
    const endScrub = () => {
        seeking = false;
        updateTime();
    };
    seek.addEventListener("pointercancel", endScrub);
    seek.addEventListener("pointerup", () => requestAnimationFrame(endScrub));
    muted.onclick = () => {
        takeControl?.();
        media.muted = !media.muted;
        updateMute();
    };
    volume.addEventListener("input", () => {
        takeControl?.();
        media.volume = volume.valueAsNumber;
        media.muted = false;
        updateMute();
    });
    fullscreen.onclick = () => {
        const owner = root.ownerDocument;
        if (owner.fullscreenElement === root) void owner.exitFullscreen().catch(() => {});
        else if (typeof root.requestFullscreen === "function") void root.requestFullscreen().catch(() => {});
    };
    root.addEventListener("pointerenter", updateAvailability);
    root.addEventListener("fullscreenchange", updateFullscreen);
    root.addEventListener("keydown", event => {
        if (event.code !== "Space" || (event.target as Element).matches("button,input"))
            return;
        event.preventDefault();
        event.stopPropagation();
        play.click();
    });
    for (const event of ["durationchange", "loadedmetadata", "timeupdate", "progress", "seeked"])
        media.addEventListener(event, updateTime);
    for (const event of ["play", "pause", "ended"])
        media.addEventListener(event, updatePlay);
    for (const event of ["volumechange", "loadedmetadata"])
        media.addEventListener(event, updateMute);
    updateTime();
    updatePlay();
    updateMute();
    updateFullscreen();
    return root;
}
