(() => {
    "use strict";

    if (typeof document === "undefined")
        return;

    const imageSideLimit = 8192;
    const imagePixelLimit = 24 * 1024 * 1024;
    function supported() {
        return isSecureContext && typeof Worker === "function" && typeof OffscreenCanvas === "function" &&
            typeof MediaStreamTrackProcessor === "function" && typeof MediaStreamTrackGenerator === "function" &&
            typeof VideoFrame === "function";
    }

    // Keep the selected file on this browser origin. Only the composed video is published.
    async function imageStorage(mode, operation) {
        const database = await new Promise((resolve, reject) => {
            const open = indexedDB.open("driscord-camera", 1);
            open.onupgradeneeded = () => open.result.createObjectStore("background");
            open.onsuccess = () => resolve(open.result);
            open.onerror = () => reject(open.error);
        });
        try {
            return await new Promise((resolve, reject) => {
                const transaction = database.transaction("background", mode);
                const request = operation(transaction.objectStore("background"));
                transaction.oncomplete = () => resolve(request.result);
                transaction.onabort = () => reject(transaction.error);
            });
        } finally {
            database.close();
        }
    }

    function loadImage() {
        return imageStorage("readonly", store => store.get("selected"));
    }

    async function saveImage(name, bytes) {
        const image = new Blob([bytes]);
        const decoded = await createImageBitmap(image);
        const valid = decoded.width <= imageSideLimit && decoded.height <= imageSideLimit &&
            decoded.width * decoded.height <= imagePixelLimit;
        decoded.close();
        if (!valid) throw new RangeError("Camera background image dimensions exceed the supported limits");
        const selection = { name, image };
        await imageStorage("readwrite", store => store.put(selection, "selected"));
        return selection;
    }

    class CameraEffects {
        name = "driscord-camera-effects";
        processedTrack;
        #image;
        #worker;
        #source;
        #revision = 0;
        #pending;
        #active = false;
        #onFailure;

        constructor(image, onFailure) {
            this.#image = image;
            this.#onFailure = onFailure;
        }

        async init({ track }) {
            try {
                const source = new MediaStreamTrackProcessor({ track, maxBufferSize: 1 });
                this.processedTrack = new MediaStreamTrackGenerator({ kind: "video" });
                const worker = new Worker("/camera-effects-worker.mjs", { type: "module" });
                this.#worker = worker;
                this.#source = track;
                track.addEventListener("ended", this.#sourceEnded, { once: true });
                worker.onmessage = ({ data }) => {
                    if (data.error) this.#fail(data.error);
                    else if (this.#pending && data.revision === this.#pending.revision) this.#pending.complete();
                };
                worker.onerror = () => this.#fail("runtime");
                worker.onmessageerror = () => this.#fail("runtime");
                await this.#apply({ readable: source.readable, writable: this.processedTrack.writable },
                    [source.readable, this.processedTrack.writable]);
                this.#active = true;
            } catch (error) {
                await this.destroy();
                throw error;
            }
        }

        async restart(options) {
            await this.destroy();
            await this.init(options);
        }

        async update(image) {
            if (this.#image === image) return;
            this.#image = image;
            await this.#apply({}, []);
        }

        async destroy() {
            this.#active = false;
            this.#source?.removeEventListener("ended", this.#sourceEnded);
            this.#source = undefined;
            this.#pending?.complete(new DOMException("Camera effect stopped", "AbortError"));
            const worker = this.#worker;
            this.#worker = undefined;
            this.processedTrack?.stop();
            this.processedTrack = undefined;
            if (worker) {
                await new Promise(resolve => {
                    const timer = setTimeout(resolve, 250);
                    worker.onmessage = ({ data }) => {
                        if (!data.stopped) return;
                        clearTimeout(timer);
                        resolve();
                    };
                    worker.postMessage({ stop: true });
                });
                worker.terminate();
            }
        }

        #sourceEnded = () => this.#fail("capture");

        #fail(code) {
            const active = this.#active;
            this.#active = false;
            this.processedTrack?.stop();
            this.#pending?.complete(new Error(code));
            if (active) this.#onFailure(code);
        }

        #apply(streams, transfer) {
            return new Promise((resolve, reject) => {
                const revision = ++this.#revision;
                const timer = setTimeout(() => this.#fail("runtime"), 15000);
                const complete = error => {
                    this.#pending = undefined;
                    clearTimeout(timer);
                    if (error) reject(error);
                    else resolve();
                };
                this.#pending = { revision, complete };
                try {
                    this.#worker.postMessage({
                        revision, image: this.#image, imageSideLimit, imagePixelLimit, ...streams,
                    }, transfer);
                } catch (error) {
                    complete(error);
                }
            });
        }
    }

    window.driscordCameraEffects = { supported, loadImage, saveImage, CameraEffects };
})();
