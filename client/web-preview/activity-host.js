/* Host isolated activities in the standalone browser client. */
(() => {
    "use strict";
    if (typeof document === "undefined")
        return;

    const frames = new Map();
    const documentPiP = window.documentPictureInPicture;
    const webHostSource = "driscord-web-activity-host";
    let floating = null;

    const boundedText = (value, limit) => typeof value === "string" && value.length <= limit &&
        !/[\u0000-\u001f\u007f-\u009f]/.test(value);
    const identifier = value => typeof value === "string" && /^[\x21-\x7e]{1,64}$/.test(value);

    function audioDescriptor(value) {
        if (value?.layout !== "audio" || !identifier(value.token) || !boundedText(value.mediaId, 128) || !value.mediaId ||
            !boundedText(value.title, 256) || !boundedText(value.artist, 256) ||
            !Array.isArray(value.actions) || value.actions.length > 4)
            return null;
        const actions = value.actions.filter(action => identifier(action?.id) && boundedText(action.label, 80) &&
            action.label && typeof action.enabled === "boolean").map(action => ({
            id: action.id, label: action.label, enabled: action.enabled,
            icon: boundedText(action.icon, 20) ? action.icon : "",
        }));
        if (new Set(actions.map(action => action.id)).size !== value.actions.length)
            return null;
        const timeline = value.timeline;
        const volume = value.volume;
        return {
            token: value.token, mediaId: value.mediaId, title: value.title, artist: value.artist, actions,
            background: typeof value.backgroundColor === "string" && /^#[0-9a-f]{6}$/i.test(value.backgroundColor)
                ? value.backgroundColor : "",
            timeline: Number.isFinite(timeline?.duration) && timeline.duration > 0 &&
                timeline.duration <= 365 * 24 * 60 * 60 && Number.isFinite(timeline.position)
                ? { duration: timeline.duration, position: Math.max(0, Math.min(timeline.duration, timeline.position)),
                    rate: Number.isFinite(timeline.rate) && timeline.rate >= 0 && timeline.rate <= 16 ? timeline.rate : 0,
                    receivedAt: performance.now(), seekable: timeline.seekable === true } : null,
            volume: [100, 200].includes(volume?.maximum) && Number.isFinite(volume.value) && typeof volume.muted === "boolean"
                ? { maximum: volume.maximum, value: Math.max(0, Math.min(volume.maximum, volume.value)), muted: volume.muted }
                : null,
        };
    }

    function createAudioControls(view, send, onReturn) {
        const doc = view.document;
        const russian = navigator.language.startsWith("ru");
        const theme = getComputedStyle(document.documentElement);
        const color = (name, fallback) => theme.getPropertyValue(name).trim() || fallback;
        const metric = (name, fallback) => {
            const value = Number.parseFloat(theme.getPropertyValue(name));
            return Number.isFinite(value) && value >= 0 ? `${value}px` : `${fallback}px`;
        };
        const make = (tag, id) => {
            const element = doc.createElement(tag);
            if (id) element.id = `driscord-pip-${id}`;
            return element;
        };
        const icon = name => {
            const svg = doc.createElementNS("http://www.w3.org/2000/svg", "svg");
            svg.setAttribute("aria-hidden", "true");
            const use = doc.createElementNS(svg.namespaceURI, "use");
            use.setAttribute("href", `#i-${name}`);
            svg.append(use);
            return svg;
        };
        const stylesheet = new view.CSSStyleSheet();
        stylesheet.replaceSync(`
            * { box-sizing:border-box; }
            html, body { width:100%; height:100%; margin:0; overflow:hidden; }
            body { background:transparent; }
            .pip-icons { position:absolute; width:0; height:0; overflow:hidden; }
            #driscord-pip-card { font:var(--pip-font-body); position:relative; width:100%; height:100%; overflow:hidden; color:var(--pip-foreground); background:var(--pip-card); }
            #driscord-pip-artwork { position:absolute; left:var(--pip-space-16); top:50%; transform:translateY(-50%); display:grid; place-items:center; width:104px; height:104px;
                margin:0; overflow:hidden; border-radius:var(--pip-radius); color:var(--pip-foreground); background:var(--pip-floating);
                transition:width var(--pip-anim) var(--pip-ease),height var(--pip-anim) var(--pip-ease),top var(--pip-anim) var(--pip-ease),transform var(--pip-anim) var(--pip-ease); }
            #driscord-pip-artwork > svg { width:32px; height:32px; fill:none; stroke:currentColor; stroke-width:1.8; stroke-linecap:round; stroke-linejoin:round; }
            canvas { position:absolute; inset:0; width:100%; height:100%; }
            #driscord-pip-playback { position:absolute; left:136px; top:50%; width:calc(100% - 152px); min-width:0;
                transform:translateY(-50%); transition:left var(--pip-anim) cubic-bezier(.33,1,.68,1),top var(--pip-anim) cubic-bezier(.33,1,.68,1),
                width var(--pip-anim) cubic-bezier(.33,1,.68,1),transform var(--pip-anim) cubic-bezier(.33,1,.68,1); }
            #driscord-pip-title,#driscord-pip-artist { display:block; width:100%; margin:0; overflow:hidden; text-overflow:ellipsis; text-align:center; }
            #driscord-pip-title { color:var(--pip-foreground); font-size:var(--pip-font-title); font-weight:700; display:-webkit-box;
                -webkit-box-orient:vertical; -webkit-line-clamp:2; white-space:normal; }
            #driscord-pip-artist { white-space:nowrap; }
            #driscord-pip-artist { margin-bottom:var(--pip-space-2); line-height:calc(1em + 4px); color:var(--pip-secondary); font-size:var(--pip-font-md); }
            #driscord-pip-actions { position:absolute; left:112px; bottom:36px; width:calc(100% - 208px); height:var(--pip-control-compact); opacity:0; pointer-events:none;
                transition:opacity var(--pip-anim) cubic-bezier(.33,1,.68,1); }
            #driscord-pip-card[data-expanded="true"] #driscord-pip-actions { pointer-events:auto; }
            .pip-action { position:absolute; top:50%; transform:translateY(-50%); left:calc(50% - var(--pip-button-width) / 2 + var(--pip-slot) * 36px); display:grid; place-items:center;
                width:var(--pip-button-width); height:var(--pip-button-width); padding:var(--pip-space-4); color:var(--pip-foreground);
                background:var(--pip-rest); border:0; border-radius:var(--pip-control-radius); cursor:pointer; }
            .pip-action:hover:not(:disabled),.pip-chrome:hover { background:var(--pip-hover); }
            .pip-action:active:not(:disabled),.pip-chrome:active { background:var(--pip-selected); }
            .pip-action:disabled { opacity:.48; cursor:default; }
            .pip-action svg,.pip-chrome svg { width:16px; height:16px; }
            .pip-action svg { width:calc(var(--pip-button-width) / 2); height:calc(var(--pip-button-width) / 2); }
            #driscord-pip-close { position:absolute; top:12px; right:12px; }
            #driscord-pip-card:not([data-expanded="true"]) :is(#driscord-pip-close,#driscord-pip-controls,#driscord-pip-seek,#driscord-pip-time) { opacity:0; pointer-events:none; }
            #driscord-pip-card :is(#driscord-pip-close,#driscord-pip-controls,#driscord-pip-seek,#driscord-pip-time) {
                transition:opacity var(--pip-anim) var(--pip-ease); }
            #driscord-pip-card[data-expanded="true"] #driscord-pip-close { pointer-events:auto; }
            #driscord-pip-controls { position:absolute; right:var(--pip-space-12); bottom:36px; display:flex; flex-direction:row-reverse;
                gap:var(--pip-space-4); align-items:center; height:var(--pip-control-compact); }
            .pip-chrome { display:grid; place-items:center; flex:none; width:var(--pip-control-compact); height:var(--pip-control-compact); padding:var(--pip-space-4);
                color:var(--pip-foreground); background:var(--pip-rest); border:0; border-radius:var(--pip-control-radius); cursor:pointer; }
            .pip-chrome:focus-visible,.pip-action:focus-visible,input:focus-visible { outline:2px solid var(--pip-focus); outline-offset:0; }
            #driscord-pip-seek { --pip-progress:var(--pip-foreground); --pip-track:color-mix(in srgb,var(--pip-foreground) 28%,transparent); position:absolute; left:var(--pip-space-16); right:var(--pip-space-16); bottom:0; width:calc(100% - 32px); height:16px; margin:0; accent-color:var(--pip-brand); }
            #driscord-pip-time { position:absolute; left:var(--pip-space-16); right:var(--pip-space-16); bottom:18px; display:flex; justify-content:space-between;
                color:var(--pip-foreground); font-size:var(--pip-font-caption); }
            #driscord-pip-volume-popup { position:absolute; z-index:2; right:48px; top:var(--pip-space-12); display:flex; align-items:center;
                gap:var(--pip-space-8); width:160px; height:var(--pip-control-compact); padding:var(--pip-space-4) var(--pip-space-8); border-radius:var(--pip-control-radius);
                color:var(--pip-strong); background:var(--pip-popup); --pip-foreground:var(--pip-strong); --pip-track:var(--pip-neutral); --pip-progress:var(--pip-brand); }
            #driscord-pip-volume-popup[hidden] { display:none; }
            #driscord-pip-volume-value { flex:0 0 32px; text-align:center; font-size:var(--pip-font-caption); }
            #driscord-pip-volume { flex:1; width:auto; min-width:0; margin:0; accent-color:var(--pip-brand); }
            #driscord-pip-volume-bridge { position:absolute; z-index:1; right:48px; top:44px; width:32px; height:calc(100% - 112px); }
            input[type="range"] { appearance:none; -webkit-appearance:none; height:16px; background:transparent; cursor:pointer; }
            input[type="range"]::-webkit-slider-runnable-track { height:2px; border-radius:2px; background:linear-gradient(to right,var(--pip-progress) 0%,var(--pip-progress) var(--pip-progress-position),var(--pip-track) var(--pip-progress-position),var(--pip-track) 100%); }
            input[type="range"]::-webkit-slider-thumb { -webkit-appearance:none; width:16px; height:16px; margin-top:-7px; border:0; border-radius:50%; background:var(--pip-foreground); }
            #driscord-pip-seek::-webkit-slider-thumb { width:8px; height:8px; margin-top:-3px; opacity:0; }
            #driscord-pip-seek:hover::-webkit-slider-thumb,#driscord-pip-seek:focus-visible::-webkit-slider-thumb,#driscord-pip-seek:active::-webkit-slider-thumb { opacity:1; }
            input[type="range"]::-moz-range-track { height:2px; border-radius:2px; background:var(--pip-track); }
            input[type="range"]::-moz-range-progress { height:2px; border-radius:2px; background:var(--pip-progress); }
            input[type="range"]::-moz-range-thumb { width:16px; height:16px; border:0; border-radius:50%; background:var(--pip-foreground); }
            #driscord-pip-seek::-moz-range-thumb { width:8px; height:8px; opacity:0; }
            #driscord-pip-seek:hover::-moz-range-thumb,#driscord-pip-seek:focus-visible::-moz-range-thumb { opacity:1; }
            #driscord-pip-card[data-expanded="true"] #driscord-pip-artwork { top:12px; transform:none; width:80px; height:80px; }
            #driscord-pip-card[data-expanded="true"] #driscord-pip-playback { left:112px; top:calc(100% - 70px); width:calc(100% - 208px); transform:translateY(-100%); }
            #driscord-pip-card[data-expanded="true"] #driscord-pip-title { font-size:var(--pip-font-md); }
            #driscord-pip-card[data-expanded="true"] #driscord-pip-artist { font-size:var(--pip-font-caption); }
            #driscord-pip-card[data-expanded="true"] #driscord-pip-actions { opacity:1; }
            #driscord-pip-card:has(#driscord-pip-volume-popup:not([hidden])) #driscord-pip-playback { opacity:0; }
            [hidden] { display:none !important; }
        `);
        const artwork = make("canvas", "cover-image");
        artwork.hidden = true;
        const cover = make("figure");
        cover.id = "driscord-pip-artwork";
        cover.setAttribute("aria-hidden", "true");
        cover.append(icon("music"), artwork);
        const title = make("h1", "title");
        const artist = make("p", "artist");
        const playback = make("section", "playback");
        playback.append(artist, title);
        const actions = make("div", "actions");
        const time = make("div", "time");
        const elapsed = make("span", "elapsed");
        const duration = make("span", "duration");
        time.append(elapsed, duration);

        const seek = make("input", "seek");
        seek.type = "range";
        seek.min = "0";
        seek.step = "any";
        seek.setAttribute("aria-label", russian ? "Позиция воспроизведения" : "Playback position");
        const volume = make("input", "volume");
        volume.type = "range";
        volume.min = "0";
        volume.step = "1";
        volume.setAttribute("aria-label", russian ? "Громкость" : "Volume");
        const mute = make("button", "mute");
        mute.type = "button";
        mute.className = "pip-chrome";
        const returnButton = make("button", "return");
        returnButton.type = "button";
        returnButton.className = "pip-chrome";
        returnButton.title = returnButton.ariaLabel = russian ? "Вернуться в Driscord" : "Return to Driscord";
        returnButton.append(icon("maximize"));
        const volumePopup = make("div", "volume-popup");
        volumePopup.hidden = true;
        const volumeValue = make("output", "volume-value");
        const volumeAnchor = make("div", "volume-anchor");
        const bridge = make("div", "volume-bridge");
        bridge.hidden = true;
        mute.append(icon("voice"));
        volumePopup.append(volumeValue, volume);
        volumeAnchor.append(mute);
        const controls = make("div");
        controls.className = "controls";
        controls.id = "driscord-pip-controls";
        controls.append(returnButton, volumeAnchor);
        const panel = make("main");
        panel.id = "driscord-pip-card";
        panel.tabIndex = -1;
        const close = make("button", "close");
        close.className = "pip-chrome";
        close.title = close.ariaLabel = russian ? "Закрыть" : "Close";
        close.append(icon("x"));
        close.onclick = () => view.close();
        panel.append(cover, playback, actions, time, seek, controls, bridge, volumePopup, close);
        const bodyStyle = getComputedStyle(document.body);
        panel.style.setProperty("--pip-card", color("--floating", "#202024"));
        panel.style.setProperty("--pip-floating", color("--deepest", "#101014"));
        panel.style.setProperty("--pip-foreground", color("--strong", "#fbfbfb"));
        panel.style.setProperty("--pip-secondary", color("--normal", "#d8d8dc"));
        panel.style.setProperty("--pip-hover", color("--hover", "#ffffff1a"));
        panel.style.setProperty("--pip-selected", color("--selected", "#ffffff26"));
        panel.style.setProperty("--pip-focus", color("--focus-ring", "#96a0ff"));
        panel.style.setProperty("--pip-brand", color("--brand", "#7681ff"));
        panel.style.setProperty("--pip-popup", color("--scrim", "#000000ad"));
        panel.style.setProperty("--pip-control-compact", metric("--control-compact", 32));
        panel.style.setProperty("--pip-control-radius", metric("--control-radius", 8));
        panel.style.setProperty("--pip-radius", metric("--surface-radius", 12));
        panel.style.setProperty("--pip-space-2", metric("--space-2", 2));
        panel.style.setProperty("--pip-space-4", metric("--space-4", 4));
        panel.style.setProperty("--pip-space-8", metric("--space-8", 8));
        panel.style.setProperty("--pip-space-12", metric("--space-12", 12));
        panel.style.setProperty("--pip-space-16", metric("--space-16", 16));
        panel.style.setProperty("--pip-font-md", metric("--font-md", 14));
        panel.style.setProperty("--pip-font-caption", metric("--font-caption", 12));
        panel.style.setProperty("--pip-font-title", metric("--font-title", 18));
        panel.style.setProperty("--pip-font-body", `${bodyStyle.fontSize} ${bodyStyle.fontFamily}`);
        const reduced = document.body.classList.contains("reduced-motion") || window.matchMedia("(prefers-reduced-motion: reduce)").matches;
        panel.style.setProperty("--pip-anim", reduced ? "0ms" : color("--anim-slow", "160ms"));
        panel.style.setProperty("--pip-strong", color("--strong", "#fbfbfb"));
        panel.style.setProperty("--pip-neutral", color("--neutral", "#38383d"));
        panel.style.setProperty("--pip-ease", "cubic-bezier(.33,1,.68,1)");
        const sprite = document.querySelector("svg.icons");
        if (sprite) {
            const copy = sprite.cloneNode(true);
            copy.classList.remove("icons");
            copy.classList.add("pip-icons");
            doc.body.append(copy);
        }
        doc.adoptedStyleSheets = [stylesheet];
        doc.body.append(panel);

        function setBackground(value) {
            const background = value || color("--floating", "#202024");
            const channels = background.match(/[\da-f]{2}/gi)?.map(channel => Number.parseInt(channel, 16) / 255);
            const linear = channels?.slice(-3).map(channel => channel <= 0.04045 ? channel / 12.92 : ((channel + 0.055) / 1.055) ** 2.4);
            const light = linear ? linear[0] * 0.2126 + linear[1] * 0.7152 + linear[2] * 0.0722 >= 0.18 : false;
            panel.style.colorScheme = light ? "light" : "dark";
            panel.style.setProperty("--pip-rest", light ? "rgb(0 0 0 / 10%)" : "rgb(0 0 0 / 45%)");
            panel.style.setProperty("--pip-card", background);
            panel.style.setProperty("--pip-foreground", color(light ? "--deepest" : "--strong", light ? "#101014" : "#fbfbfb"));
            panel.style.setProperty("--pip-secondary", color(light ? "--neutral" : "--normal", light ? "#38383d" : "#d8d8dc"));
            panel.style.setProperty("--pip-popup", color(light ? "--deepest" : "--scrim", light ? "#101014" : "#000000ad"));
        }

        let current;
        let previousActionIds;
        let lastAudibleVolume;
        let seekTarget;
        let volumeOpen = false;
        const actionIcons = new Map([["play", "play"], ["pause", "pause"], ["skip-forward", "skip-forward"], ["skip-back", "skip-back"],
            ["arrow-left", "arrow-left"], ["rotate-left", "rotate-left"], ["more-horizontal", "more-horizontal"]]);
        const actionSlots = descriptor => {
            const slots = new Map();
            const primary = descriptor.findIndex(action => action.icon === "play" || action.icon === "pause");
            if (primary >= 0) slots.set(primary, 0);
            for (const [name, slot] of [["skip-back", -1], ["skip-forward", 1]]) {
                const index = descriptor.findIndex((action, position) => action.icon === name && !slots.has(position));
                if (index >= 0) slots.set(index, slot);
            }
            const spare = [-1, 1, -2, 2].filter(slot => !Array.from(slots.values()).includes(slot));
            for (let index = 0; index < descriptor.length; ++index)
                if (!slots.has(index)) slots.set(index, spare.shift());
            return slots;
        };
        const command = (kind, fields, target = current) => {
            if (target) send({ type: "command", token: target.token, mediaId: target.mediaId, kind, ...fields });
        };
        const formatTime = seconds => {
            const hours = Math.floor(seconds / 3600);
            const minutes = Math.floor(seconds / 60) % 60;
            const rest = String(Math.floor(seconds % 60)).padStart(2, "0");
            return hours ? `${hours}:${String(minutes).padStart(2, "0")}:${rest}` : `${minutes}:${rest}`;
        };
        function paintPosition(position) {
            seek.style.setProperty("--pip-progress-position", `${position / Number(seek.max) * 100}%`);
            elapsed.textContent = formatTime(position);
        }
        // ActivitySession::presentationPosition uses elapsed time since the snapshot,
        // including time when the PiP window or its controls were hidden.
        let timelineTimer;
        function updateTimeline() {
            view.clearTimeout(timelineTimer);
            const timeline = current?.timeline;
            if (!timeline || doc.hidden || panel.dataset.expanded !== "true") return;
            const position = Math.min(timeline.duration,
                timeline.position + (performance.now() - timeline.receivedAt) * timeline.rate / 1000);
            if (!seek.matches(":active")) {
                seek.value = position;
                paintPosition(position);
            }
            if (timeline.rate > 0 && position < timeline.duration)
                timelineTimer = view.setTimeout(updateTimeline, 100);
        }
        doc.addEventListener("visibilitychange", updateTimeline);
        seek.addEventListener("input", () => paintPosition(Number(seek.value)));
        seek.addEventListener("pointerdown", () => { seekTarget = current; });
        seek.addEventListener("keydown", () => { seekTarget = current; });
        seek.addEventListener("blur", () => { seekTarget = null; });
        seek.addEventListener("change", () => {
            command("seek", { position: Number(seek.value) }, seekTarget ?? current);
            seekTarget = null;
        });
        volume.addEventListener("input", () => {
            volumeValue.textContent = `${Math.round(Number(volume.value))}%`;
            volume.style.setProperty("--pip-progress-position", `${Math.max(0, Math.min(100, Number(volume.value) / Number(volume.max) * 100))}%`);
            command("volume", { value: Number(volume.value), muted: Number(volume.value) === 0 });
        });
        mute.addEventListener("click", () => {
            const state = current?.volume;
            if (state) command("volume", { value: state.value || lastAudibleVolume || state.maximum / 2, muted: !state.muted });
        });
        returnButton.addEventListener("click", () => { window.focus(); onReturn?.(); });
        let closeVolumeTimer;
        const showVolume = () => {
            view.clearTimeout(closeVolumeTimer);
            volumeOpen = true;
            volumePopup.hidden = false;
            bridge.hidden = false;
        };
        const delayVolumeClose = () => {
            view.clearTimeout(closeVolumeTimer);
            closeVolumeTimer = view.setTimeout(() => {
                volumeOpen = false;
                volumePopup.hidden = true;
                bridge.hidden = true;
            }, 120);
        };
        for (const target of [volumeAnchor, volumePopup, bridge]) {
            target.addEventListener("pointerenter", showVolume);
            target.addEventListener("pointerleave", delayVolumeClose);
            target.addEventListener("focusin", showVolume);
            target.addEventListener("focusout", delayVolumeClose);
        }
        const setExpanded = expanded => {
            panel.dataset.expanded = String(expanded);
            updateTimeline();
            for (const [index, button] of [...actions.children].entries())
                button.disabled = !expanded || !current?.actions[index]?.enabled;
        };
        panel.addEventListener("pointerenter", () => setExpanded(true));
        doc.addEventListener("keydown", event => {
            if (event.key === "Escape") view.close();
            else if (event.key === "Tab") setExpanded(true);
        });
        panel.addEventListener("pointerleave", () => {
            if (!volumePopup.matches(":hover") && !volumePopup.contains(doc.activeElement)) setExpanded(false);
        });
        panel.addEventListener("focusin", () => setExpanded(true));
        panel.addEventListener("focusout", () => view.setTimeout(() => {
            if (!panel.contains(doc.activeElement) && !panel.matches(":hover")) setExpanded(false);
        }, 0));

        return {
            stop() {
                doc.removeEventListener("visibilitychange", updateTimeline);
                view.clearTimeout(timelineTimer);
                view.clearTimeout(closeVolumeTimer);
                current = null;
            },
            render(entry) {
                const descriptor = entry.descriptor;
                const newMedia = current?.token !== descriptor.token || current?.mediaId !== descriptor.mediaId;
                current = descriptor;
                lastAudibleVolume = entry.lastAudibleVolume;
                if (newMedia) artwork.hidden = true;
                title.textContent = descriptor.title || entry.frame.title;
                artist.textContent = descriptor.artist;
                artist.hidden = !descriptor.artist;
                setBackground(descriptor.background);
                seek.hidden = !descriptor.timeline;
                seek.disabled = !descriptor.timeline?.seekable;
                if (descriptor.timeline) {
                    seek.max = descriptor.timeline.duration;
                    duration.textContent = formatTime(descriptor.timeline.duration);
                }
                updateTimeline();
                time.hidden = !descriptor.timeline;
                mute.hidden = !descriptor.volume;
                volumePopup.hidden = !descriptor.volume || !volumeOpen;
                bridge.hidden = !descriptor.volume || !volumeOpen;
                if (descriptor.volume) {
                    volume.max = descriptor.volume.maximum;
                    if (!volume.matches(":active")) volume.value = descriptor.volume.value;
                    volume.style.setProperty("--pip-progress-position", `${Math.max(0, Math.min(100, descriptor.volume.value / descriptor.volume.maximum * 100))}%`);
                    const muted = descriptor.volume.muted;
                    const label = muted ? (russian ? "Включить звук" : "Unmute") : (russian ? "Выключить звук" : "Mute");
                    mute.title = mute.ariaLabel = label;
                    mute.setAttribute("aria-pressed", String(muted));
                    mute.replaceChildren(icon(muted ? "volume-x" : "voice"));
                    volumeValue.textContent = `${Math.round(Number(volume.value))}%`;
                }
                const ids = descriptor.actions.map(action => action.id).join(" ");
                if (ids !== previousActionIds) {
                    previousActionIds = ids;
                    actions.replaceChildren(...descriptor.actions.map(action => {
                        const button = make("button");
                        button.type = "button";
                        button.className = "pip-action";
                        button.dataset.actionId = action.id;
                        button.addEventListener("click", () => command("action", { actionId: action.id }));
                        return button;
                    }));
                }
                const slots = actionSlots(descriptor.actions);
                descriptor.actions.forEach((action, index) => {
                    const button = actions.children[index];
                    button.replaceChildren(icon(actionIcons.get(action.icon) ?? "more-horizontal"));
                    button.title = action.label;
                    button.setAttribute("aria-label", action.label);
                    button.disabled = !action.enabled || panel.dataset.expanded !== "true";
                    const slot = slots.get(index) ?? 0;
                    button.style.setProperty("--pip-slot", String(slot));
                    button.style.setProperty("--pip-button-width", `${slot === 0 ? 32 : 24}px`);
                });
            },
            draw(bitmap) {
                const context = artwork.getContext("2d");
                if (!context) return;
                artwork.width = bitmap.width;
                artwork.height = bitmap.height;
                context.drawImage(bitmap, 0, 0);
                artwork.hidden = false;
            },
        };
    }

    function closeFloating(view, fromPageHide = false) {
        if (!view || floating !== view) return;
        floating = null;
        if (!view.window) return;
        view.controls?.stop();
        view.entry.port?.postMessage({ type: "window", open: false });
        if (!fromPageHide) view.window.close();
    }

    async function toggleFloating(entry, requestId) {
        const port = entry.port;
        let ok = false;
        let attempt;
        try {
            if (entry.frame.hidden || document.activeElement !== entry.frame || !entry.frame.isConnected ||
                !entry.descriptor || !navigator.userActivation?.isActive)
                return;
            if (floating?.entry === entry && floating.window) {
                closeFloating(floating);
                ok = true;
                return;
            }
            if (floating && !floating.window) return;
            closeFloating(floating);
            attempt = { entry, window: null, controls: null };
            floating = attempt;
            const view = await documentPiP.requestWindow({ width: 384, height: 128 });
            if (floating !== attempt || entry.port !== port || !entry.frame.isConnected || !entry.descriptor || view.closed) {
                if (floating === attempt) floating = null;
                view.close();
                return;
            }
            attempt.window = view;
            view.addEventListener("pagehide", () => closeFloating(attempt, true), { once: true });
            view.document.title = entry.frame.title;
            attempt.controls = createAudioControls(view, message => {
                if (floating === attempt) port.postMessage(message);
            }, () => closeFloating(attempt));
            attempt.controls.render(entry);
            port.postMessage({ type: "window", open: true });
            ok = true;
        } catch {
            closeFloating(attempt);
        } finally {
            if (entry.port === port) port.postMessage({ type: "result", requestId, ok });
        }
    }

    function receivePresentation(entry, data) {
        if (data?.type === "presentation") {
            entry.descriptor = audioDescriptor(data.descriptor);
            const volume = entry.descriptor?.volume;
            if (volume?.value > 0 && !volume.muted) entry.lastAudibleVolume = volume.value;
            if (floating?.entry !== entry) return;
            if (entry.descriptor) floating.controls?.render(entry);
            else closeFloating(floating);
        } else if (data?.type === "toggle" && identifier(data.requestId)) {
            void toggleFloating(entry, data.requestId);
        } else if (data?.type === "artwork" && data.bitmap instanceof ImageBitmap) {
            const bitmap = data.bitmap;
            try {
                if (floating?.entry === entry && entry.descriptor && entry.descriptor.token === data.token && entry.descriptor.mediaId === data.mediaId &&
                    bitmap.width > 0 && bitmap.width <= 256 && bitmap.height > 0 && bitmap.height <= 256)
                    floating.controls?.draw(bitmap);
            } finally {
                bitmap.close();
            }
        }
    }

    function announceAudioPiP(entry) {
        entry.frame.contentWindow?.postMessage({ source: webHostSource, type: "audioPictureInPictureAvailable" }, entry.origin);
    }

    if (typeof documentPiP?.requestWindow === "function") {
        window.addEventListener("message", event => {
            const type = event.data?.type;
            if (event.data?.source !== "driscord-activity-app" ||
                (type !== "probeAudioPictureInPicture" && type !== "connectAudioPictureInPicture"))
                return;
            const entry = [...frames.values()].find(candidate => !candidate.passive && candidate.loaded && candidate.frame.isConnected &&
                candidate.origin === event.origin && candidate.frame.contentWindow === event.source);
            if (entry && type === "probeAudioPictureInPicture" && !event.ports.length) announceAudioPiP(entry);
            else if (entry && type === "connectAudioPictureInPicture" && !entry.port && event.ports.length === 1) {
                const [port] = event.ports;
                entry.port = port;
                port.onmessage = ({ data }) => {
                    if (entry.port === port) receivePresentation(entry, data);
                };
                port.postMessage({ type: "ready" });
            } else {
                for (const port of event.ports) port.close();
            }
        });
        window.addEventListener("pagehide", () => closeFloating(floating));
    }

    function launchUrl(value) {
        try {
            const url = new URL(value);
            const loopback = ["127.0.0.1", "localhost", "[::1]"].includes(url.hostname);
            if ((url.protocol === "https:" || (url.protocol === "http:" && loopback))
                && url.origin !== window.location.origin && !url.username && !url.password && !url.search && !url.hash)
                return url;
        } catch { }
        return null;
    }

    function sendAudioState(entry) {
        if (entry.loaded)
            entry.frame.contentWindow?.postMessage({
                source: webHostSource, type: "webAudioMuted", muted: entry.audioMuted,
            }, entry.origin);
    }

    function setAudioMuted(handle, muted) {
        const entry = frames.get(handle);
        if (!entry || entry.audioMuted === muted)
            return;
        entry.audioMuted = muted;
        sendAudioState(entry);
    }

    function open(handle, value, title, timeout, failed, fullscreen, audioMuted = false, expectedOrigin = "", passive = false) {
        const url = launchUrl(value);
        const screen = document.getElementById("activity-screen");
        if (!url || !screen || frames.has(handle) ||
            (expectedOrigin && url.origin !== expectedOrigin))
            return false;

        const frame = document.createElement("iframe");
        frame.title = title;
        frame.hidden = true;
        frame.setAttribute("sandbox", "allow-scripts allow-same-origin");
        frame.setAttribute("referrerpolicy", "no-referrer");
        // Changing the iframe's parent or reassigning src would consume its one-use ticket twice.
        frame.allow = "fullscreen 'src'; picture-in-picture 'src'; autoplay 'src'";
        frame.style.cssText = "position:absolute;inset:0;width:100%;height:100%;border:0;z-index:1";

        const controller = new AbortController();
        const options = { signal: controller.signal };
        const entry = { frame, controller, origin: url.origin, timeout: 0, loaded: false, audioMuted, passive };
        frames.set(handle, entry);
        setBackground(handle, passive);
        const fail = () => {
            if (frames.get(handle) !== entry)
                return;
            close(handle);
            failed();
        };
        entry.timeout = setTimeout(fail, timeout);

        frame.addEventListener("load", () => {
            if (entry.loaded || frame.contentDocument !== null) {
                fail();
                return;
            }
            entry.loaded = true;
            clearTimeout(entry.timeout);
            sendAudioState(entry);
            if (!entry.passive && typeof documentPiP?.requestWindow === "function") announceAudioPiP(entry);
        }, options);
        document.addEventListener("fullscreenchange", () => {
            fullscreen(document.fullscreenElement === frame);
        }, options);
        frame.src = url.href;
        screen.append(frame);
        return true;
    }

    function setBackground(handle, passive) {
        const entry = frames.get(handle);
        if (!entry) return;
        const wasPassive = entry.passive;
        entry.passive = passive;
        entry.frame.inert = passive;
        entry.frame.tabIndex = passive ? -1 : 0;
        if (passive) {
            entry.frame.setAttribute("aria-hidden", "true");
            resize(handle, 0, 0, 0, 0);
        } else {
            entry.frame.removeAttribute("aria-hidden");
            if (wasPassive && entry.loaded && typeof documentPiP?.requestWindow === "function") announceAudioPiP(entry);
        }
    }

    function exitFullscreen(handle) {
        const entry = frames.get(handle);
        if (entry && document.fullscreenElement === entry.frame)
            document.exitFullscreen().catch(() => {});
    }

    function close(handle) {
        const entry = frames.get(handle);
        if (!entry)
            return;
        exitFullscreen(handle);
        frames.delete(handle);
        clearTimeout(entry.timeout);
        entry.controller.abort();
        if (floating?.entry === entry) closeFloating(floating);
        entry.port?.close();
        entry.port = null;
        entry.frame.remove();
    }

    function resize(handle, x, y, width, height, clipX, clipY, clipWidth, clipHeight) {
        const entry = frames.get(handle);
        if (!entry)
            return;
        const frame = entry.frame;
        frame.hidden = width <= 0 || height <= 0;
        if (frame.hidden) {
            exitFullscreen(handle);
            if (document.activeElement === frame)
                frame.blur();
            return;
        }
        frame.style.left = `${x * 100}%`;
        frame.style.top = `${y * 100}%`;
        frame.style.width = `${width * 100}%`;
        frame.style.height = `${height * 100}%`;
        if (clipWidth > 0 && clipHeight > 0) {
            const left = clipX * 100, top = clipY * 100;
            const right = (clipX + clipWidth) * 100, bottom = (clipY + clipHeight) * 100;
            const hole = `${left}% ${top}%, ${right}% ${top}%, ${right}% ${bottom}%, ${left}% ${bottom}%, ${left}% ${top}%`;
            frame.style.clipPath = `polygon(evenodd, 0 0, 100% 0, 100% 100%, 0 100%, 0 0, ${hole}, 0 0)`;
        } else {
            frame.style.clipPath = "";
        }
    }

    function focus(handle) {
        const frame = frames.get(handle)?.frame;
        if (frame && !frame.hidden)
            frame.focus({ preventScroll: true });
    }

    window.addEventListener("pagehide", event => {
        if (event.persisted) return;
        for (const handle of frames.keys()) close(handle);
    });
    window.driscordActivityHost = { open, setBackground, close, resize, focus, exitFullscreen, setAudioMuted };
})();
