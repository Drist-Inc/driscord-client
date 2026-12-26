// The browser requests ranges for native seeking. Only the originating tab can
// resolve a playback handle. Credentials, chat paths and media never enter CacheStorage.
interface WorkerFetch extends Event {
    clientId: string;
    request: Request;
    respondWith(result: Promise<Response>): void;
}
interface WorkerScope {
    clients: {
        claim(): Promise<void>;
        get(id: string): Promise<{ postMessage(message: unknown, transfer: Transferable[]): void } | undefined>;
    };
    skipWaiting(): Promise<void>;
    location: Location;
    addEventListener(type: "install" | "activate", handler: (event: { waitUntil(task: Promise<void>): void }) => void): void;
    addEventListener(type: "fetch", handler: (event: WorkerFetch) => void): void;
}

const worker = self as unknown as WorkerScope;
const block = 256 * 1024;

function requestedBytes(range: string | null, size: number) {
    if (!range) return { start: 0, end: size - 1 };
    const match = /^bytes=(\d*)-(\d*)$/i.exec(range);
    if (!match || (!match[1] && !match[2])) return;
    const start = match[1] ? Number(match[1]) : Math.max(0, size - Number(match[2]));
    const end = match[1] && match[2] ? Math.min(Number(match[2]), size - 1) : size - 1;
    if (Number.isSafeInteger(start) && start <= end) return { start, end };
}

async function serveMedia(event: WorkerFetch, key: string) {
    const { request } = event;
    const tab = event.clientId && await worker.clients.get(event.clientId);
    if (!tab || request.method !== "GET" || !["audio", "video"].includes(request.destination))
        return new Response(null, { status: 404 });

    const { port1, port2 } = new MessageChannel();
    let pending: ((data: unknown) => void) | undefined;
    let timer: ReturnType<typeof setTimeout>;
    let closed = false;
    function close() {
        if (closed) return;
        closed = true;
        request.signal.removeEventListener("abort", close);
        pending?.(null);
        port1.postMessage(null);
        port1.close();
    }
    const next = () => new Promise<unknown>(resolve => {
        if (closed) return resolve(null);
        timer = setTimeout(close, 30000);
        pending = data => {
            clearTimeout(timer);
            pending = undefined;
            resolve(data);
        };
    });
    port1.onmessage = event => {
        // Paused media may intentionally wait longer than a network request.
        if (event.data === "buffered") clearTimeout(timer);
        else pending?.(event.data);
    };
    port1.onmessageerror = close;
    request.signal.addEventListener("abort", close, { once: true });
    try {
        tab.postMessage({ type: "driscord-media", key }, [port2]);
        const info = await next() as { size:number; mime:string } | null;
        if (!info || !Number.isSafeInteger(info.size) || info.size < 1 ||
            !/^(?:video|audio)\/[a-z0-9.+-]+$/i.test(info.mime)) {
            close();
            return new Response(null, { status: 404 });
        }
        const { size, mime } = info;
        const range = request.headers.get("Range");
        const bounds = requestedBytes(range, size);
        const headers = new Headers({
            "Accept-Ranges": "bytes", "Content-Type": mime,
            "Cache-Control": "no-store", "X-Content-Type-Options": "nosniff",
        });
        if (!bounds) {
            close();
            headers.set("Content-Range", "bytes */" + size);
            return new Response(null, { status: 416, headers });
        }

        const { start, end } = bounds;
        if (range) headers.set("Content-Range", "bytes " + start + "-" + end + "/" + size);
        headers.set("Content-Length", String(end - start + 1));
        let offset = start;
        const stream = new ReadableStream<Uint8Array>({
            async pull(controller) {
                const last = Math.min(end, offset + block - 1);
                port1.postMessage({ start: offset, end: last });
                const data = await next();
                if (closed) return controller.error(new Error("Playback ended"));
                if (!(data instanceof Uint8Array) || data.length !== last - offset + 1) {
                    close();
                    return controller.error(new Error("Missing media bytes"));
                }
                controller.enqueue(data);
                offset = last + 1;
                if (offset > end) {
                    close();
                    controller.close();
                }
            },
            cancel: close,
        }, { highWaterMark: 0 });
        return new Response(stream, { status: range ? 206 : 200, headers });
    } catch {
        close();
        return new Response(null, { status: 502 });
    }
}

worker.addEventListener("install", event => event.waitUntil(worker.skipWaiting()));
worker.addEventListener("activate", event => event.waitUntil(worker.clients.claim()));
worker.addEventListener("fetch", event => {
    const url = new URL(event.request.url);
    if (url.origin !== worker.location.origin || url.search) return;
    const match = /^\/_driscord-media\/([0-9a-f-]{36})$/.exec(url.pathname);
    if (match) event.respondWith(serveMedia(event, match[1]));
});

export {};
