// Only catalog PNGs belong here. The server still authorizes each manifest
// and supplies the exact hashes and byte counts needed for the current layout.
const maxBytes = 256 * 1024 * 1024;
const maxEntries = 4096;
const maxImageBytes = 1024 * 1024;
type Images = Record<string, Blob>;
type Metadata = { hash: string; size: number; used: number };
let database: Promise<IDBDatabase> | undefined;

function openCache(): Promise<IDBDatabase> {
    return database ??= new Promise<IDBDatabase>((resolve, reject) => {
        const request = indexedDB.open("driscord-space-images", 1);
        request.onupgradeneeded = () => {
            request.result.createObjectStore("images");
            request.result.createObjectStore("metadata", {keyPath: "hash"});
        };
        request.onerror = () => reject(request.error);
        request.onsuccess = () => {
            const db = request.result;
            db.onversionchange = db.onclose = () => { db.close(); database = undefined; };
            resolve(db);
        };
    }).catch(error => { database = undefined; throw error; });
}

function finished(transaction: IDBTransaction) {
    return new Promise<void>((resolve, reject) => {
        transaction.oncomplete = () => resolve();
        transaction.onabort = () => reject(transaction.error);
    });
}

export async function validSpaceImage(blob: Blob, hash: string, size: number) {
    if (!(blob instanceof Blob) || blob.type !== "image/png" || blob.size !== size ||
        size < 33 || size > maxImageBytes || !/^[a-f0-9]{64}$/.test(hash)) return false;
    const bytes = await blob.arrayBuffer();
    const header = new DataView(bytes);
    if (header.getUint32(0) !== 0x89504e47 || header.getUint32(4) !== 0x0d0a1a0a ||
        header.getUint32(12) !== 0x49484452) return false;
    const width = header.getUint32(16), height = header.getUint32(20);
    if (!width || !height || width > 2048 || height > 2048) return false;
    const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", bytes));
    return Array.from(digest, byte => byte.toString(16).padStart(2, "0")).join("") === hash;
}

// Bound outstanding Blob reads and digest buffers for large editor packs.
async function verified(images: Images, sizes: Record<string, number>, result: Images, signal?: AbortSignal) {
    const hashes = Object.keys(images);
    for (let i = 0; i < hashes.length && !signal?.aborted; i += 8) {
        await Promise.all(hashes.slice(i, i + 8).map(async hash => {
            const blob = images[hash];
            if (await validSpaceImage(blob, hash, sizes[hash]).catch(() => false) && !signal?.aborted)
                result[hash] = blob;
        }));
    }
}

export async function cachedSpaceImages(requested: Record<string, number>): Promise<Images> {
    const found: Images = {};
    const controller = new AbortController();
    const {signal} = controller;
    async function read() {
        const db = await openCache();
        if (signal.aborted) return;
        const tx = db.transaction("images");
        const store = tx.objectStore("images");
        const images: Images = {};
        for (const hash of Object.keys(requested).slice(0, maxEntries)) {
            const request = store.get(hash);
            request.onsuccess = () => { if (request.result) images[hash] = request.result; };
        }
        await finished(tx);
        await verified(images, requested, found, signal);
    }
    // A blocked IDB upgrade or slow disk must not stall entry. Keep partial hits.
    let timer = 0;
    try {
        await Promise.race([read(), new Promise<void>(resolve => {
            timer = globalThis.setTimeout(() => { controller.abort(); resolve(); }, 500);
        })]);
    } catch { /* Storage is optional, fetch cache misses from the API. */ }
    finally { globalThis.clearTimeout(timer); }
    return found;
}

export async function storeSpaceImages(images: Images): Promise<void> {
    try {
        const valid: Images = {};
        await verified(images, Object.fromEntries(Object.entries(images).map(([hash, blob]) => [hash, blob.size])), valid);
        if (!Object.keys(valid).length) return;
        const db = await openCache();
        const tx = db.transaction(["images", "metadata"], "readwrite");
        const files = tx.objectStore("images"), metadata = tx.objectStore("metadata");
        const used = Date.now();
        for (const [hash, blob] of Object.entries(valid)) {
            files.put(blob, hash);
            metadata.put({hash, size: blob.size, used} satisfies Metadata);
        }
        // Keep payloads out of the eviction scan and update both stores atomically.
        const scan = metadata.getAll();
        scan.onsuccess = () => {
            const rows: Metadata[] = scan.result;
            let size = rows.reduce((sum, row) => sum + row.size, 0);
            if (size <= maxBytes && rows.length <= maxEntries) return;
            rows.sort((a, b) => a.used - b.used);
            for (let i = 0; size > maxBytes || rows.length - i > maxEntries; ++i) {
                const {hash, size: removed} = rows[i];
                files.delete(hash);
                metadata.delete(hash);
                size -= removed;
            }
        };
        await finished(tx);
    } catch { /* A denied write or full quota leaves the in-memory URLs usable. */ }
}
