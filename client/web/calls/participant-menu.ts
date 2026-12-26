import { styleSlider, svg } from "../settings.js";

type Toggle = { checked(): boolean; toggle(): void; enabled?(): boolean };
type Action = () => void;
type Controls = {
    id: string;
    stream: boolean;
    profile?: Action;
    watch?: Action;
    alongside?: Action;
    poke?: Action;
    canPoke?(): boolean;
    volume?: { read(): number; set(value: number): void };
    mute?: Toggle;
    soundboard?: Toggle;
    video?: Toggle;
    microphone?: Toggle;
    headphones?: Toggle;
    stats?: Toggle;
    kick?: Action;
    canKick?(): boolean;
    leave?: Action;
    stop?: Action;
};

// ParticipantMenu.qml. Keep the same slider and buttons while the media
// snapshot changes, including while a pointer is dragging the volume thumb.
export function participantMenu() {
    const popup = document.createElement("dialog");
    popup.className = "media-context-menu";
    const column = document.createElement("div");
    column.tabIndex = -1;
    column.autofocus = true;
    popup.append(column);
    let controls: Controls | undefined;
    let sync: Array<() => void> = [];
    let left = 0, top = 0;
    function position() {
        if (!popup.open) return;
        const doc = popup.ownerDocument;
        const zoom = Number(doc.documentElement.style.zoom) || 1;
        const view = doc.defaultView!;
        // offsetWidth and offsetHeight exclude SurfaceEnterTransition's scale.
        popup.style.left = Math.max(8, Math.min(left / zoom, view.innerWidth / zoom - popup.offsetWidth - 8)) + "px";
        popup.style.top = Math.max(8, Math.min(top / zoom, view.innerHeight / zoom - popup.offsetHeight - 8)) + "px";
    }
    const observer = new ResizeObserver(position);
    function close() {
        observer.disconnect();
        popup.ownerDocument.defaultView?.removeEventListener("resize", position);
        column.removeAttribute("role");
        controls = undefined;
        sync = [];
        popup.close();
    }
    popup.oncancel = event => { event.preventDefault(); close(); };
    popup.onpointerdown = event => {
        if (event.target !== popup) return;
        const bounds = popup.getBoundingClientRect();
        if (event.clientX < bounds.left || event.clientX >= bounds.right ||
            event.clientY < bounds.top || event.clientY >= bounds.bottom) {
            event.preventDefault();
            close();
        }
    };
    popup.oncontextmenu = event => event.preventDefault();

    function divider() {
        const rule = document.createElement("div");
        rule.className = "media-menu-divider";
        rule.setAttribute("role", "separator");
        column.append(rule);
        return rule;
    }
    function row(label: string, icon: string, action: Action | Toggle, danger = false) {
        const button = document.createElement("button");
        button.className = "media-menu-action";
        button.type = "button";
        button.classList.toggle("danger", danger);
        const title = document.createElement("span");
        title.textContent = label;
        button.append(svg(icon), title);
        if (typeof action === "function") {
            button.setAttribute("role", "menuitem");
            button.onclick = () => { close(); action(); };
        } else {
            button.setAttribute("role", "menuitemcheckbox");
            const check = document.createElement("span");
            check.className = "media-menu-check";
            check.setAttribute("aria-hidden", "true");
            check.append(svg("check"));
            button.append(check);
            sync.push(() => {
                const checked = String(action.checked());
                if (button.getAttribute("aria-checked") !== checked) button.setAttribute("aria-checked", checked);
                const disabled = action.enabled?.() === false;
                if (button.disabled !== disabled) button.disabled = disabled;
            });
            button.onclick = () => { action.toggle(); refresh(); };
        }
        column.append(button);
        return button;
    }
    function volume(label: string, control: NonNullable<Controls["volume"]>) {
        const group = document.createElement("label");
        group.className = "media-menu-volume";
        const title = document.createElement("span");
        title.textContent = label;
        const value = document.createElement("output");
        const slider = document.createElement("input");
        slider.type = "range";
        slider.min = "0";
        slider.max = "200";
        slider.step = "1";
        slider.setAttribute("aria-label", label);
        const paint = styleSlider(slider);
        slider.oninput = () => {
            value.textContent = slider.value + "%";
            control.set(slider.valueAsNumber / 100);
        };
        sync.push(() => {
            const next = Math.round(control.read() * 100);
            if (value.textContent === next + "%") return;
            slider.valueAsNumber = next;
            value.textContent = slider.value + "%";
            paint();
        });
        group.append(title, value, slider);
        column.append(group);
    }
    function refresh(people?: readonly { identity: string; screenSharing: boolean }[]) {
        const current = controls;
        if (!current) return;
        if (people && !people.some(person => person.identity === current.id && (!current.stream || person.screenSharing)))
            return close();
        for (const update of sync) update();
    }
    function open(event: MouseEvent, host: Document, c: Controls) {
        if (popup.open) close();
        if (popup.parentElement !== host.body) host.body.append(popup);
        controls = c;
        column.setAttribute("role", "menu");
        column.replaceChildren();
        if (c.profile) {
            row("Профиль", "user", c.profile);
            divider();
        }
        if (c.watch && c.alongside) {
            row("Смотреть трансляцию", "screen", c.watch);
            row("Смотреть вместе", "eye", c.alongside);
            divider();
        }
        if (c.poke) {
            const poke = row("Подтолкнуть пользователя…", "bell", c.poke);
            sync.push(() => { poke.hidden = !c.canPoke?.(); });
        }
        if (c.volume) volume(c.stream ? "Громкость трансляции" : "Громкость пользователя", c.volume);
        if (c.mute) row(c.stream ? "Выключить звук трансляции" : "Заглушить", "volume-x", c.mute);
        if (c.soundboard) row("Заглушить звуковую панель", "music", c.soundboard);
        if (c.video) row("Отключить видео", "video-off", c.video);
        if (c.microphone) row("Выключить микрофон", "mic-off", c.microphone);
        if (c.headphones) row("Отключить звук собеседников", "headphones-off", c.headphones);
        if (c.stats) row("Показать статистику трансляции", "signal", c.stats);
        if (c.kick) {
            const rule = divider();
            const kick = row("Исключить с сервера", "user-minus", c.kick, true);
            sync.push(() => { rule.hidden = kick.hidden = !c.canKick?.(); });
        }
        if (c.leave) {
            divider();
            row("Покинуть трансляцию", "monitor-off", c.leave, true);
        }
        if (c.stop) row("Остановить трансляцию", "monitor-off", c.stop, true);
        refresh();
        left = event.clientX;
        top = event.clientY;
        popup.showModal();
        popup.scrollTop = 0;
        position();
        observer.observe(popup);
        host.defaultView?.addEventListener("resize", position);
    }
    return { open, close, refresh };
}
