import type { Attachment, Client } from "../driscord_web.js";

const audioTypes: Record<string,string> = {
    m4a:"audio/mp4", mp4:"audio/mp4", wav:"audio/wav", flac:"audio/flac", webm:"audio/webm",
    ogg:"audio/ogg", opus:"audio/ogg", oga:"audio/ogg", aac:"audio/aac",
};
function mediaType(item: Attachment) {
    const extension = item.name.toLowerCase().split(".").pop() ?? "";
    if (item.kind === "audio") return Object.hasOwn(audioTypes, extension) ? audioTypes[extension] : "audio/mpeg";
    if (extension === "webm") return "video/webm";
    if (extension === "ogv") return "video/ogg";
    return "video/mp4";
}

const prefix = "/_driscord-media/";
const workerScript = "/media-worker.js";
let installation: Promise<boolean> | undefined;

// Install only when a playable attachment needs the native media element.
async function enableRanges() {
    if (!navigator.serviceWorker || !globalThis.crypto?.randomUUID) return false;
    const container = navigator.serviceWorker;
    const script = new URL(workerScript, location.origin).href;
    if (container.controller) return container.controller.scriptURL === script;
    if (!installation) {
        installation = new Promise<boolean>(resolve => {
            const finish = (available: boolean) => {
                container.removeEventListener("controllerchange", check);
                window.clearTimeout(timer);
                resolve(available);
            };
            const check = () => {
                if (container.controller) finish(container.controller.scriptURL === script);
            };
            const timer = window.setTimeout(() => finish(false), 5000);
            container.addEventListener("controllerchange", check);
            container.register(script, {type:"module", updateViaCache:"none"}).then(check, () => finish(false));
        }).finally(() => { installation = undefined; });
    }
    return installation;
}

type Lease = {
    attachment: Attachment;
    ports: Set<MessagePort>;
    media?: HTMLMediaElement;
    resume: Set<() => void>;
    events: AbortController;
};

// Native media elements may eagerly drain a streamed response. Let the decoder
// request metadata and seek independently, then pace sequential reads by playback.
function hasBuffer(media?: HTMLMediaElement) {
    if (!media || media.seeking || media.readyState < HTMLMediaElement.HAVE_FUTURE_DATA) return false;
    if (media.paused) return true;
    const buffered = media.buffered;
    for (let i = 0; i < buffered.length; ++i)
        if (buffered.start(i) <= media.currentTime && buffered.end(i) >= media.currentTime + 5)
            return true;
    return false;
}

export function mediaStreams(client: Client) {
    const active = new Map<string, Lease>();
    const container = navigator.serviceWorker;
    let generation = 0;
    container?.addEventListener("message", event => {
        if (event.source !== container.controller || event.data?.type !== "driscord-media") return;
        const port = event.ports[0];
        if (!port) return;
        const lease = active.get(event.data.key);
        if (!lease) {
            port.postMessage(null);
            port.close();
            return;
        }
        const { attachment, ports } = lease;
        ports.add(port);
        let busy = false;
        let sequential = false;
        let resume: (() => void) | undefined;
        function close() {
            if (resume) lease?.resume.delete(resume);
            ports.delete(port);
            port.close();
        }
        port.onmessageerror = close;
        port.onmessage = ({ data }) => {
            if (!data) return close();
            const { start, end } = data;
            if (busy || !Number.isSafeInteger(start) || !Number.isSafeInteger(end) ||
                start < 0 || end < start || end >= attachment.size || end - start >= 512 * 1024) {
                port.postMessage(null);
                return close();
            }
            busy = true;
            const fetchBlock = () => client.mediaRange(attachment.id, start, end, bytes => {
                busy = false;
                if (!ports.has(port)) return;
                if (!bytes || bytes.byteLength !== end - start + 1) {
                    port.postMessage(null);
                    return close();
                }
                // The bridge returns a standalone copy, never a view onto the WASM heap.
                port.postMessage(bytes, [bytes.buffer]);
            });
            if (sequential && hasBuffer(lease.media)) {
                port.postMessage("buffered");
                resume = fetchBlock;
                lease.resume.add(fetchBlock);
            } else fetchBlock();
            sequential = true;
        };
        port.postMessage({ size:attachment.size, mime:mediaType(attachment) });
    });

    function release(lease: Lease) {
        for (const port of lease.ports) {
            port.postMessage(null);
            port.close();
        }
        lease.ports.clear();
        lease.resume.clear();
        lease.events.abort();
    }
    return {
        async open(attachment: Attachment) {
            const before = generation;
            if (!attachment.size || !await enableRanges() || before !== generation) return;
            const key = crypto.randomUUID();
            active.set(key, { attachment, ports:new Set(), resume:new Set(), events:new AbortController() });
            return prefix + key;
        },
        bind(url: string, media: HTMLMediaElement) {
            const lease = active.get(url.slice(prefix.length));
            if (!lease) return;
            lease.media = media;
            const readMore = () => {
                if (!lease.resume.size || hasBuffer(media)) return;
                const resumes = [...lease.resume];
                lease.resume.clear();
                for (const resume of resumes) resume();
            };
            for (const name of ["play", "timeupdate", "seeking", "waiting"])
                media.addEventListener(name, readMore, {signal:lease.events.signal});
        },
        revoke(url: string) {
            if (!url.startsWith(prefix)) return URL.revokeObjectURL(url);
            const key = url.slice(prefix.length);
            const lease = active.get(key);
            if (lease) release(lease);
            active.delete(key);
        },
        clear() {
            generation++;
            for (const lease of active.values()) release(lease);
            active.clear();
        },
    };
}
