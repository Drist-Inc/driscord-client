#include "activities/cef/ActivityVideoFrame.h"

std::string_view activity_video::capture_script() {
    return R"JS((function(config, submit) {
    let stopped = false, busy = false, sequence = 0, video = null, callback = 0;
    let nextCapture = -Infinity, lastTime = NaN, lastWidth = 0;
    let reader = null, resumeReader = null, stream = null, generation = 0, snapshotNeeded = false, available = false;
    let outputBuffer = null, selection = null, sourceKey = '', pendingCapture = 0;
    const visualKey = Symbol.for('driscord.activity.visual-source');
    const canvas = config.pixels ? new OffscreenCanvas(1, 1) : null;
    const pixels = canvas?.getContext('2d', {alpha: false});
    function isVideo(source) { return source instanceof HTMLVideoElement; }
    function dimensions(source) {
        return isVideo(source) ? [source.videoWidth, source.videoHeight]
            : source instanceof HTMLImageElement ? [source.naturalWidth, source.naturalHeight]
            : [source?.width || 0, source?.height || 0];
    }
    function ready(source) {
        if (!source) return false;
        const [width, height] = dimensions(source);
        return width > 0 && height > 0 && (isVideo(source) ? source.readyState >= 2 && !source.seeking
            : source instanceof HTMLImageElement ? source.complete : true);
    }
    function stamp(source) {
        return isVideo(source) ? source.currentTime
            : String(selection?.revision || 0) + ':' + (source instanceof HTMLImageElement ? source.src : '');
    }
    function select() {
        const published = window[visualKey];
        if (published !== undefined || config.visualId) {
            if (!published || (config.visualId && (published.id !== config.visualId ||
                published.token !== config.token || published.mediaId !== config.mediaId))) return {element: null, key: 'unbound'};
            const candidate = published.element;
            const valid = candidate instanceof HTMLVideoElement || candidate instanceof HTMLImageElement ||
                candidate instanceof HTMLCanvasElement || (typeof OffscreenCanvas === 'function' && candidate instanceof OffscreenCanvas);
            return {element: valid ? candidate : null,
                key: JSON.stringify([published.token, published.mediaId, published.id,
                    candidate instanceof HTMLImageElement ? candidate.src : '']), revision: published.revision};
        }
        for (const candidate of document.querySelectorAll('video')) {
            if (candidate.readyState < 2 || candidate.seeking || !candidate.videoWidth || !candidate.videoHeight) continue;
            if (typeof candidate.checkVisibility === 'function' && !candidate.checkVisibility({
                opacityProperty: true, visibilityProperty: true, contentVisibilityAuto: true})) continue;
            const rect = candidate.getBoundingClientRect(), style = getComputedStyle(candidate);
            if (rect.width > 0 && rect.height > 0 && rect.x + rect.width > 0 && rect.y + rect.height > 0 &&
                rect.x < innerWidth && rect.y < innerHeight && style.display !== 'none' &&
                style.visibility !== 'hidden' && style.visibility !== 'collapse' && Number(style.opacity) > 0)
                return {element: candidate, key: 'video'};
        }
        return {element: null, key: 'empty'};
    }
    function geometry() {
        if (!video || !isVideo(video)) return [0, 0, 0, 0];
        const bounds = video.getBoundingClientRect(), style = getComputedStyle(video);
        let w = bounds.width, h = bounds.height;
        if (style.objectFit === 'contain' || style.objectFit === 'scale-down') {
            const scale = Math.min(style.objectFit === 'scale-down' ? 1 : Infinity,
                                   w / video.videoWidth, h / video.videoHeight);
            w = video.videoWidth * scale; h = video.videoHeight * scale;
        }
        return [bounds.x + (bounds.width - w) / 2, bounds.y + (bounds.height - h) / 2, w, h];
    }
    function wakeReader() {
        resumeReader?.();
        resumeReader = null;
    }
    function idle() {
        busy = false;
        wakeReader();
    }
    function send(buffer, width, height) {
        if (stopped) return;
        const id = ++sequence;
        busy = true;
        const present = available && ready(video);
        const accepted = submit(buffer, width, height, id, geometry(), [innerWidth, innerHeight],
            !video || !isVideo(video) || video.paused, present && (reader !== null || !isVideo(video)), generation, present);
        if (!accepted) idle();
    }
    async function capture(force, input = null) {
        if (!config.pixels || stopped || busy || !ready(video) || video.dataset?.driscordPreview === 'unavailable') return;
        if (force) snapshotNeeded = false;
        const source = video, sourceTime = stamp(source), epoch = generation;
        const now = performance.now();
        const interval = 1000 / (config.fps || config.maxFps);
        if (!force && !input && sourceTime === lastTime) return;
        if (!force && now + (config.jitterMs || 0) < nextCapture) {
            if (!pendingCapture) pendingCapture = setTimeout(() => { pendingCapture = 0; capture(false); }, nextCapture - now);
            return;
        }
        busy = true;
        let frame = null;
        try {
            const size = dimensions(video);
            const sourceWidth = input?.displayWidth || size[0], sourceHeight = input?.displayHeight || size[1];
            const scale = Math.min(1, config.width / sourceWidth, config.height / sourceHeight);
            const width = Math.max(1, Math.floor(sourceWidth * scale));
            const height = Math.max(1, Math.floor(sourceHeight * scale));
            if (scale === 1 && isVideo(video)) {
                frame = input ? input.clone() : new VideoFrame(video, {timestamp: Math.round(now * 1000)});
                if (frame.visibleRect.width !== width || frame.visibleRect.height !== height ||
                    frame.rotation || frame.flip) {
                    frame.close(); frame = null;
                }
            }
            if (!frame) {
                if (canvas.width !== width || canvas.height !== height) { canvas.width = width; canvas.height = height; }
                if (!isVideo(video)) pixels.clearRect(0, 0, width, height);
                pixels.drawImage(input || video, 0, 0, width, height);
                frame = new VideoFrame(canvas, {timestamp: Math.round(now * 1000)});
            }
            const options = {format: 'BGRA', layout: [{offset: 0, stride: width * 4}]};
            const bytes = frame.allocationSize(options);
            if (!outputBuffer || outputBuffer.byteLength !== bytes) outputBuffer = new ArrayBuffer(bytes);
            await frame.copyTo(outputBuffer, options);
            if (stopped || source !== video || epoch !== generation || !ready(source) ||
                video.dataset?.driscordPreview === 'unavailable') { idle(); return; }
            lastTime = sourceTime; lastWidth = width;
            nextCapture = force || now - nextCapture > interval ? now + interval : nextCapture + interval;
            send(outputBuffer, width, height);
        } catch (_) {
            idle();
        } finally {
            frame?.close();
            if (epoch !== generation) refresh();
        }
    }
    function next() {
        if (stopped || !video || !isVideo(video) || typeof video.requestVideoFrameCallback !== 'function') return;
        callback = video.requestVideoFrameCallback(() => { next(); capture(false); });
    }
    function release() {
        ++generation;
        wakeReader();
        clearTimeout(pendingCapture); pendingCapture = 0;
        if (reader) { reader.cancel().catch(() => {}); reader = null; }
        if (stream) { for (const track of stream.getTracks()) track.stop(); stream = null; }
        if (video && isVideo(video) && callback) video.cancelVideoFrameCallback(callback);
        if (video && isVideo(video)) {
            video.removeEventListener('pause', snapshot);
            video.removeEventListener('seeked', snapshot);
            video.removeEventListener('loadeddata', snapshot);
            video.removeEventListener('emptied', reset);
            video.removeEventListener('loadedmetadata', reset);
        }
    }
    function snapshot() { snapshotNeeded = true; capture(true); }
    function reset() {
        release(); video = null; lastTime = NaN; lastWidth = 0;
        refresh();
    }
    async function readFrames(current, epoch) {
        try {
            while (!stopped && generation === epoch) {
                // Let the processor keep its newest frame until the previous IPC is acknowledged.
                if (busy) {
                    await new Promise(resolve => { resumeReader = resolve; });
                    continue;
                }
                const {value, done} = await current.read();
                if (done) break;
                try { if (generation === epoch) await capture(false, value); }
                finally { value.close(); }
            }
        } catch (_) {}
        if (!stopped && generation === epoch) {
            reader = null;
            next();
            if (!busy) send(null, 0, 0);
        }
    }
    function start() {
        if (!config.pixels) { if (!busy) send(null, 0, 0); return; }
        if (!isVideo(video)) { capture(true); return; }
        video.addEventListener('pause', snapshot);
        video.addEventListener('seeked', snapshot);
        video.addEventListener('loadeddata', snapshot);
        video.addEventListener('emptied', reset);
        video.addEventListener('loadedmetadata', reset);
        try {
            if (typeof MediaStreamTrackProcessor === 'function' && typeof video.captureStream === 'function') {
                stream = video.captureStream();
                for (const track of stream.getAudioTracks()) track.stop();
                const track = stream.getVideoTracks()[0];
                if (track) {
                    reader = new MediaStreamTrackProcessor({track, maxBufferSize: 1}).readable.getReader();
                }
            }
        } catch (_) { reader = null; }
        if (!reader) next();
        capture(true);
        if (reader) readFrames(reader, generation);
    }
    function refresh() {
        if (stopped) return;
        const nextSource = select();
        selection = nextSource;
        const selected = nextSource.element;
        const usable = ready(selected) && (!config.pixels || selected.dataset?.driscordPreview !== 'unavailable');
        if (selected !== video || nextSource.key !== sourceKey || usable !== available) {
            release();
            nextCapture = -Infinity;
            video = selected; sourceKey = nextSource.key; available = usable; lastTime = NaN; lastWidth = 0;
            if (video && available) start();
            else if (!busy) send(null, 0, 0);
        } else if (video && available && (snapshotNeeded || !lastWidth || (!reader && stamp(video) !== lastTime))) {
            capture(snapshotNeeded);
        }
    }
    // Metadata is a liveness heartbeat even when a paused video has no new frames.
    const heartbeat = setInterval(() => {
        refresh();
        if (!busy) send(null, 0, 0);
    }, 1000);
    const fallback = config.pixels ? setInterval(refresh, typeof HTMLVideoElement.prototype.requestVideoFrameCallback === 'function' ? 250 : 1000 / (config.fps || config.maxFps)) : 0;
    window.addEventListener('driscord-activity-visual-change', refresh);
    refresh();
    return {
        ack(id) { if (id === sequence) { idle(); if (snapshotNeeded) capture(true); else refresh(); } },
        stop() {
            stopped = true; clearInterval(heartbeat); clearInterval(fallback);
            window.removeEventListener('driscord-activity-visual-change', refresh);
            release();
            video = null;
        }
    };
}))JS";
}
