const closeLabel = "Закрыть";
const returnLabel = "Вернуться в Driscord";
const muteLabel = "Выключить звук трансляции";
const unmuteLabel = "Включить звук трансляции";
const stopLabel = "Остановить просмотр";
const volumeLabel = "Громкость звука трансляции";

const text = value => window.driscordText?.(value) ?? value;

function icon(document, name) {
    const svg = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    svg.setAttribute("aria-hidden", "true");
    const use = document.createElementNS(svg.namespaceURI, "use");
    use.setAttribute("href", `#i-${name}`);
    svg.append(use);
    return svg;
}

function button(document, name, label, click) {
    const element = document.createElement("button");
    element.type = "button";
    element.className = "screen-pip-button";
    element.title = element.ariaLabel = text(label);
    element.append(icon(document, name));
    element.addEventListener("click", click);
    return element;
}

export function toggleScreenMute(sound) {
    const muted = sound.muted || sound.volume <= 0;
    const volume = !muted ? sound.volume : Math.max(0.01, sound.lastAudibleVolume || 1);
    return {volume, muted: !muted, lastAudibleVolume: volume};
}

export function createScreenPictureInPicture() {
    let active;

    function supported() {
        return typeof window.documentPictureInPicture?.requestWindow === "function";
    }

    function isActive(entry) {
        return !!active && active.entry === entry;
    }

    function close(entry) {
        if (!active || (entry && !isActive(entry))) return;
        const state = active;
        active = undefined;
        state.closed = true;
        if (state.window && !state.window.closed) state.window.close();
        finish(state);
    }

    function finish(state) {
        if (state.finished) return;
        state.finished = true;
        state.window?.removeEventListener("pagehide", state.onPageHide);
        if (state.video) {
            state.detachVideo(state.video);
            state.video.remove();
            state.video = undefined;
        }
        state.onClosed?.();
    }

    function updateSound(identity, volume, muted) {
        if (!active || active.identity !== identity) return;
        active.sound = {...active.sound, volume, muted, lastAudibleVolume: volume > 0 ? volume : active.sound.lastAudibleVolume};
        active.renderSound?.();
    }

    function open(entry, options) {
        if (!supported()) return false;
        if (active && isActive(entry)) {
            close(entry);
            return true;
        }
        if (active) close();

        const state = {
            entry,
            identity: entry.participant.identity,
            label: options.label,
            sound: {...options.sound, lastAudibleVolume: options.sound.volume > 0 ? options.sound.volume : 1},
            attachVideo: options.attachVideo,
            detachVideo: options.detachVideo,
            setSound: options.setSound,
            onStop: options.onStop,
            onReturn: options.onReturn,
            onClosed: options.onClosed,
            onFallback: options.onFallback,
            closed: false,
            finished: false,
        };
        active = state;
        let request;
        try {
            request = window.documentPictureInPicture.requestWindow({width: 480, height: 270});
        } catch (error) {
            active = undefined;
            state.onFallback?.(error);
            return true;
        }
        Promise.resolve(request).then(view => {
            state.window = view;
            if (state.closed || active !== state) {
                view.close();
                finish(state);
                return;
            }
            mount(state, view);
        }).catch(error => {
            const shouldFallback = active === state && !state.closed;
            if (active === state) active = undefined;
            if (state.window && !state.window.closed) state.window.close();
            finish(state);
            if (shouldFallback) state.onFallback?.(error);
        });
        return true;
    }

    function mount(state, view) {
        const pipDocument = view.document;
        const pageStyle = getComputedStyle(document.documentElement);
        const bodyStyle = getComputedStyle(document.body);
        const color = (name, fallback) => pageStyle.getPropertyValue(name).trim() || fallback;
        const metric = (name, fallback) => {
            const value = Number.parseFloat(pageStyle.getPropertyValue(name));
            return Number.isFinite(value) && value > 0 ? `${value}px` : `${fallback}px`;
        };
        pipDocument.documentElement.style.cssText = "height:100%;color-scheme:dark";
        pipDocument.body.replaceChildren();
        pipDocument.body.style.cssText = "height:100%;margin:0;overflow:hidden";
        const sprites = document.querySelector("svg.icons");
        if (sprites) {
            const copy = sprites.cloneNode(true);
            copy.style.cssText = "position:absolute;width:0;height:0;overflow:hidden";
            pipDocument.body.append(copy);
        }
        const style = pipDocument.createElement("style");
        style.textContent = `
            * { box-sizing:border-box; }
            #screen-pip { position:relative; display:grid; width:100%; height:100%; overflow:hidden; border-radius:var(--pip-radius); background:var(--pip-deepest); color:var(--pip-strong); font:var(--pip-font); }
            #screen-pip video { width:100%; height:100%; max-height:none; object-fit:contain; background:var(--pip-deepest); }
            #screen-pip header { position:absolute; inset:0 0 auto; display:flex; align-items:flex-start; gap:var(--pip-space-8); height:72px; padding:12px; background:linear-gradient(var(--pip-scrim),var(--pip-scrim) 50%,transparent); pointer-events:none; opacity:0; }
            #screen-pip header .screen-pip-button { pointer-events:auto; }
            #screen-pip footer { position:absolute; inset:auto 0 0; display:flex; align-items:center; justify-content:flex-end; gap:var(--pip-space-4); padding:0 12px 16px; opacity:0; }
            #screen-pip:hover :is(header,footer), #screen-pip:has(:focus-visible) :is(header,footer) { opacity:1; }
            #screen-pip-title { flex:1; min-width:0; overflow:hidden; color:var(--pip-strong); font-size:var(--pip-font-md); font-weight:700; white-space:nowrap; text-overflow:ellipsis; }
            .screen-pip-button { display:grid; place-items:center; flex:none; width:var(--pip-control); height:var(--pip-control); padding:var(--pip-space-8); border:0; border-radius:var(--pip-button-radius); color:var(--pip-strong); background:color-mix(in srgb,var(--pip-deepest) 45%,transparent); cursor:pointer; }
            .screen-pip-button:hover { background:var(--pip-hover); }
            .screen-pip-button:active { background:var(--pip-selected); }
            .screen-pip-button:focus-visible { outline:2px solid var(--pip-focus); outline-offset:-2px; }
            .screen-pip-button svg { width:16px; height:16px; fill:none; stroke:currentColor; stroke-width:2; stroke-linecap:round; stroke-linejoin:round; }
            #screen-pip-volume { position:relative; display:flex; align-items:center; }
            #screen-pip-volume-popup { position:absolute; bottom:100%; left:50%; display:flex; flex-direction:column; align-items:center; gap:var(--pip-space-4); width:var(--pip-control-height); height:min(calc(var(--pip-control-height) * 3),max(32px,calc(100vh - var(--pip-control) - 20px))); padding:4px 4px 8px; border-radius:var(--pip-button-radius); color:var(--pip-strong); background:var(--pip-scrim); transform:translateX(-50%); }
            #screen-pip-volume-popup[hidden] { display:none; }
            #screen-pip-volume-value { font-size:var(--pip-font-caption); line-height:16px; }
            #screen-pip-volume-range {
                width:24px; min-height:0; flex:1; margin:0; padding:0; border:0; cursor:pointer;
                appearance:none; writing-mode:vertical-lr; direction:rtl;
                background:linear-gradient(to top,var(--pip-brand) var(--fill),var(--pip-track) var(--fill)) center / 2px calc(100% - 16px) no-repeat;
            }
            #screen-pip-volume-range::-webkit-slider-thumb { appearance:none; width:16px; height:16px; background:var(--pip-strong); border-radius:50%; }
            #screen-pip-volume-range::-moz-range-thumb { width:16px; height:16px; border:none; background:var(--pip-strong); border-radius:50%; }
        `;
        pipDocument.head.append(style);

        const card = pipDocument.createElement("main");
        card.id = "screen-pip";
        card.style.setProperty("--pip-radius", metric("--surface-radius", 12));
        card.style.setProperty("--pip-deepest", color("--deepest", "#090a0d"));
        card.style.setProperty("--pip-strong", color("--strong", "#fff"));
        card.style.setProperty("--pip-hover", color("--hover", "#ffffff30"));
        card.style.setProperty("--pip-focus", color("--focus-ring", "#fff"));
        card.style.setProperty("--pip-brand", color("--brand", "#5865f2"));
        card.style.setProperty("--pip-scrim", color("--scrim", "rgba(0,0,0,.68)"));
        card.style.setProperty("--pip-button-radius", metric("--control-radius", 8));
        card.style.setProperty("--pip-track", color("--overlay-border", "#ffffff22"));
        card.style.setProperty("--pip-selected", color("--selected", "#2c2c30"));
        card.style.setProperty("--pip-control", metric("--control-compact", 32));
        card.style.setProperty("--pip-control-height", metric("--control-height", 40));
        card.style.setProperty("--pip-space-4", metric("--space-4", 4));
        card.style.setProperty("--pip-space-8", metric("--space-8", 8));
        card.style.setProperty("--pip-font-md", metric("--font-md", 14));
        card.style.setProperty("--pip-font-caption", metric("--font-caption", 12));
        card.style.setProperty("--pip-font", `${bodyStyle.fontSize} ${bodyStyle.fontFamily}`);
        const video = pipDocument.createElement("video");
        video.autoplay = true;
        video.playsInline = true;
        video.muted = true;
        state.video = video;
        state.attachVideo(video);
        const title = pipDocument.createElement("header");
        const name = pipDocument.createElement("span");
        name.id = "screen-pip-title";
        name.textContent = state.label;
        title.append(name, button(pipDocument, "close", closeLabel, () => close(state.entry)));
        const controls = pipDocument.createElement("footer");
        controls.append(button(pipDocument, "maximize", returnLabel, () => {
            state.onReturn?.();
            close(state.entry);
            window.focus();
        }));
        const volume = pipDocument.createElement("div");
        volume.id = "screen-pip-volume";
        const mute = button(pipDocument, "voice", muteLabel, () => {
            const next = toggleScreenMute(state.sound);
            state.setSound(next.volume, next.muted);
            state.sound = next;
            state.renderSound();
        });
        const popup = pipDocument.createElement("div");
        popup.id = "screen-pip-volume-popup";
        popup.hidden = true;
        const output = pipDocument.createElement("output");
        output.id = "screen-pip-volume-value";
        const range = pipDocument.createElement("input");
        range.id = "screen-pip-volume-range";
        range.type = "range";
        range.min = "0";
        range.max = "200";
        range.step = "1";
        range.setAttribute("aria-label", text(volumeLabel));
        range.addEventListener("input", () => {
            const value = Number(range.value) / 100;
            // Moving the slider also unmutes, as in PictureInPicture.qml.
            state.setSound(value, false);
            state.sound = {...state.sound, muted:false, volume:value, lastAudibleVolume:value > 0 ? value : state.sound.lastAudibleVolume};
            state.renderSound();
        });
        popup.append(output, range);
        volume.append(mute, popup);
        let closeVolumeTimer;
        const showVolume = () => {
            view.clearTimeout(closeVolumeTimer);
            popup.hidden = false;
        };
        const delayVolumeClose = () => {
            view.clearTimeout(closeVolumeTimer);
            closeVolumeTimer = view.setTimeout(() => {
                if (!volume.matches(":hover, :has(:focus-visible), :has(:active)")) popup.hidden = true;
            }, 120);
        };
        volume.addEventListener("pointerenter", showVolume);
        volume.addEventListener("pointerleave", delayVolumeClose);
        volume.addEventListener("focusin", showVolume);
        volume.addEventListener("focusout", delayVolumeClose);
        controls.append(volume, button(pipDocument, "monitor-off", stopLabel, () => {
            state.onStop?.();
            close(state.entry);
        }));
        card.append(video, title, controls);
        pipDocument.body.append(card);
        state.window = view;
        state.renderSound = () => {
            if (!state.video) return;
            const effectivelyMuted = state.sound.muted || state.sound.volume <= 0;
            mute.title = mute.ariaLabel = text(effectivelyMuted ? unmuteLabel : muteLabel);
            mute.setAttribute("aria-pressed", String(effectivelyMuted));
            mute.replaceChildren(icon(pipDocument, effectivelyMuted ? "volume-x" : "voice"));
            range.value = String(Math.round(state.sound.volume * 100));
            range.style.setProperty("--fill", `${Number(range.value) / 2}%`);
            output.textContent = `${range.value}%`;
        };
        state.onPageHide = () => {
            if (active === state) active = undefined;
            finish(state);
        };
        pipDocument.addEventListener("keydown", event => {
            if (event.key !== "Escape") return;
            event.preventDefault();
            pipDocument.activeElement?.blur();
            if (!volume.matches(":hover")) popup.hidden = true;
        });
        view.addEventListener("pagehide", state.onPageHide, {once:true});
        state.renderSound();
        state.video.play().catch(() => {});
    }

    return {supported, isActive, open, close, updateSound};
}
