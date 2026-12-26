const MAX_STREAMS_PER_TICK = 16;
const limits = {
    received_fps: 1000, decoded_fps: 1000, dropped_fps: 1000, sent_fps: 1000, encoded_fps: 1000,
    width: 65535, height: 65535, video_kbps: 1e6, audio_kbps: 1e5,
    audio_lost_ps: 1e6, video_lost_ps: 1e6, video_packets_ps: 1e6, audio_packets_ps: 1e6,
    concealed_ps: 1e7, freezes: 1e6, nack: 1e7, pli: 1e7, keyframes: 1e7,
    interval_ms: 86400000, startup_ms: 86400000, freeze_ms: 86400000,
};

function safeNumber(value, { min = 0, max = 60000 } = {}) {
    if (!Number.isFinite(value)) return undefined;
    return Math.round(Math.min(max, Math.max(min, value)));
}

function runtimeContext() {
    const agent = globalThis.navigator?.userAgent || "";
    const firefox = /Firefox\/(\d+)/.exec(agent);
    const chromium = /(?:Chrome|Chromium)\/(\d+)/.exec(agent);
    const safari = /Version\/(\d+).*Safari/.exec(agent);
    const browser = firefox ? ["firefox", firefox[1]] : chromium ? ["chromium", chromium[1]]
        : safari ? ["safari", safari[1]] : ["other", "0"];
    const platform = globalThis.navigator?.userAgentData?.platform || globalThis.navigator?.platform || "";
    const os = /Android/i.test(platform) ? "android" : /iPhone|iPad|iPod/i.test(platform) ? "ios"
        : /Win/i.test(platform) ? "windows" : /Mac/i.test(platform) ? "macos"
            : /Linux/i.test(platform) ? "linux" : "other";
    return { browser: browser[0], browser_major: Number(browser[1]), os };
}

export function createMediaDiagnostics(session, stats, { intervalMs = 15000, timers = globalThis } = {}) {
    let call = 0;
    let nextStream = 0;
    let timer;
    let sampledRoom;
    let sampling = false;
    let sampleAgain = false;
    const streams = new Map();
    const streamStartedAt = new Map();
    const firstFrames = new WeakMap();
    const runtime = runtimeContext();

    function currentCallback() {
        const callback = globalThis.driscordMediaTelemetry;
        return typeof callback === "function" ? callback : undefined;
    }

    function active(selected, callback) {
        return selected === sampledRoom && selected === session.room && selected?.state === "connected" &&
            callback === globalThis.driscordMediaTelemetry;
    }

    function emit(event, source, direction, key = "room", values = {}, callback = currentCallback()) {
        if (!callback || callback !== globalThis.driscordMediaTelemetry) return;
        const streamKey = key;
        if (!streams.has(streamKey)) {
            if (streams.size >= 128) {
                const oldest = streams.keys().next().value;
                streams.delete(oldest);
                streamStartedAt.delete(oldest);
            }
            streams.set(streamKey, ++nextStream);
        }
        const sample = { ...runtime, event, source, direction, call: Math.max(1, call), stream: streams.get(streamKey) };
        for (const [name, value] of Object.entries(values)) {
            if (name === "codec" && typeof value === "string") {
                sample.codec = ["av1", "h264", "vp8", "vp9", "h265"].includes(value) ? value : "other";
                continue;
            }
            if ((name === "audio_present" || name === "video_present") && typeof value === "boolean") {
                sample[name] = value;
                continue;
            }
            if (["acceleration", "state", "limitation"].includes(name) && typeof value === "string") {
                sample[name] = value;
                continue;
            }
            const safe = safeNumber(value, { min: name === "av_buffer_gap_ms" ? -60000 : 0,
                max: limits[name] });
            if (safe !== undefined) sample[name] = safe;
        }
        try { callback(sample); } catch { /* Diagnostics must not affect media. */ }
    }

    function identityKey(identity, source, direction) {
        if (source === "room") return "room";
        if (direction === "out") return `${source}:out`;
        return `${source}:${direction}:${identity || "room"}`;
    }

    function clearTimer() {
        if (timer !== undefined) timers.clearInterval(timer);
        timer = undefined;
        sampleAgain = false;
        stats.reset?.();
        streams.clear();
        streamStartedAt.clear();
    }

    function enable() {
        const selected = sampledRoom;
        if (!selected || selected !== session.room || selected.state !== "connected" || timer !== undefined || !currentCallback()) return;
        emit("join", "room", "both", "room");
        timer = timers.setInterval(() => { void sample(selected); }, intervalMs);
        timer?.unref?.();
    }

    function changed() {
        if (!currentCallback()) {
            clearTimer();
            return;
        }
        enable();
    }

    globalThis.addEventListener?.("driscord-media-telemetry-changed", changed);

    function begin(selected) {
        if (sampledRoom === selected) return;
        stop();
        sampledRoom = selected;
        call++;
        nextStream = 0;
    }

    function start(selected) {
        begin(selected);
        enable();
    }

    function stop(event = "leave") {
        const selected = sampledRoom;
        sampledRoom = undefined;
        if (selected && currentCallback() && (timer !== undefined || event === "join_failed"))
            emit(event, "room", "both", "room");
        clearTimer();
    }

    async function sample(selected) {
        const callback = currentCallback();
        if (!callback || !active(selected, callback)) return;
        if (sampling) {
            sampleAgain = true;
            return;
        }
        sampling = true;
        try {
            const voicePromise = stats.voiceConnectionStats();
            const mediaRequests = [];
            const localIdentity = selected.localParticipant?.identity;
            for (const [source, publicationSource] of [["screen", "screen_share"], ["camera", "camera"]]) {
                if (selected.localParticipant?.getTrackPublication?.(publicationSource)?.track)
                    mediaRequests.push([localIdentity, source]);
            }
            for (const identity of [...(session.watching || [])].slice(0, MAX_STREAMS_PER_TICK)) {
                const participant = selected.remoteParticipants.get(identity);
                const screen = participant?.getTrackPublication?.("screen_share");
                const key = identityKey(identity, "screen", "in");
                if (screen?.track) mediaRequests.push([identity, "screen"]);
                if (!screen?.track || (streamStartedAt.has(key) && firstFrames.get(screen.track) !== selected))
                    emit("waiting", "screen", "in", key, { state: "waiting", video_present: !!screen?.track }, callback);
                if (participant?.getTrackPublication?.("camera")?.track) mediaRequests.push([identity, "camera"]);
                if (mediaRequests.length >= MAX_STREAMS_PER_TICK) break;
            }
            mediaRequests.length = Math.min(mediaRequests.length, MAX_STREAMS_PER_TICK);
            const media = mediaRequests.map(([identity, source]) => {
                const direction = identity === selected.localParticipant?.identity ? "out" : "in";
                const key = identityKey(identity, source, direction);
                return stats.screenStreamStats(streams.get(key) ?? nextStream + 1,
                    identity, source).then(result => ({ ...result, diagnosticKey: key }))
                    .catch(() => ({ failed: true, source, direction, diagnosticKey: key }));
            });
            const [voice, ...mediaResults] = await Promise.all([voicePromise, ...media]);
            if (!active(selected, callback)) return;
            if (voice?.valid) {
                emit("sample", "voice", "in", identityKey(null, "voice", "in"), {
                    rtt_ms: voice.rttMs, state: "active", audio_present: voice.remoteVoiceTracks > 0,
                }, callback);
                for (const track of (voice.voiceTracks || []).slice(0, MAX_STREAMS_PER_TICK)) {
                    emit("sample", "voice", "in", identityKey(track.identity, "voice", "in"), {
                        audio_kbps: track.kbps, audio_packets_ps: track.packetsPerSecond,
                        audio_lost_ps: track.packetsLostPerSecond, concealed_ps: track.concealedSamplesPerSecond,
                        audio_buffer_ms: track.actualDelayMs, audio_target_ms: track.targetDelayMs,
                        audio_jitter_ms: track.jitterMs, state: "active",
                    }, callback);
                }
                if (voice.localVoiceTrack) {
                    emit("sample", "voice", "out", identityKey(null, "voice", "out"), {
                        audio_kbps: voice.localVoiceTrack.kbps,
                        audio_packets_ps: voice.localVoiceTrack.packetsPerSecond,
                        state: "active",
                    }, callback);
                }
            }
            for (const result of mediaResults) {
                if (result.failed)
                    emit("stats_failed", result.source, result.direction, result.diagnosticKey, {}, callback);
                if (!result?.valid || !active(selected, callback)) continue;
                const video = result.video || {};
                const audio = result.audio || {};
                const source = result.source === "camera" ? "camera" : "screen";
                emit("sample", source, result.outgoing ? "out" : "in", result.diagnosticKey, {
                    video_kbps: result.videoKbps, audio_kbps: result.audioKbps, rtt_ms: voice?.rttMs,
                    codec: video.codec, acceleration: video.acceleration,
                    interval_ms: video.intervalMs, encoded_fps: video.framesEncodedPerSecond,
                    limitation: video.limitation, video_present: true, audio_present: result.audioPresent,
                    received_fps: video.framesReceivedPerSecond, decoded_fps: video.framesDecodedPerSecond,
                    dropped_fps: video.framesDroppedPerSecond, sent_fps: video.framesSentPerSecond,
                    keyframes: video.keyframes, freezes: video.freezes, freeze_ms: video.freezeMs,
                    nack: video.nack, pli: video.pli,
                    width: video.width, height: video.height, decode_ms: video.decodeMs, encode_ms: video.encodeMs,
                    video_buffer_ms: video.actualDelayMs, video_target_ms: video.targetDelayMs,
                    video_lost_ps: video.packetsLostPerSecond, video_packets_ps: video.packetsPerSecond,
                    video_jitter_ms: video.jitterMs, audio_buffer_ms: audio.actualDelayMs,
                    audio_target_ms: audio.targetDelayMs, audio_lost_ps: audio.packetsLostPerSecond,
                    audio_packets_ps: audio.packetsPerSecond, audio_jitter_ms: audio.jitterMs,
                    concealed_ps: audio.concealedSamplesPerSecond,
                    av_buffer_gap_ms: Number.isFinite(video.actualDelayMs) && Number.isFinite(audio.actualDelayMs)
                        ? video.actualDelayMs - audio.actualDelayMs : undefined,
                    state: result.state || "active", startup_ms: result.startupMs,
                }, callback);
            }
        } catch {
            if (active(selected, callback)) emit("stats_failed", "room", "both", "room", {}, callback);
        } finally {
            sampling = false;
            if (sampleAgain && active(selected, callback)) {
                sampleAgain = false;
                void sample(selected);
            }
        }
    }

    function lifecycle(event, source, direction, identity, selected = session.room, values = {}) {
        const callback = currentCallback();
        if (!callback || !selected || selected !== session.room ||
            (selected.state === "disconnected" && event !== "join_failed")) return;
        const key = identityKey(identity, source, direction);
        const playing = event === "watch" && firstFrames.get(selected.remoteParticipants?.get(identity)
            ?.getTrackPublication?.("screen_share")?.track) === selected;
        if (source !== "voice" && !playing && (event === "watch" || (event === "publish" && direction === "out") ||
            (event === "subscribed" && !streamStartedAt.has(key)))) streamStartedAt.set(key, Date.now());
        if (["unwatch", "unsubscribed", "unpublish", "first_frame"].includes(event)) streamStartedAt.delete(key);
        emit(event, source, direction, key, values, callback);
    }

    function firstFrame(track, identity, source = "screen", selected = session.room, direction = "in") {
        if (!track || selected !== session.room || selected?.state !== "connected" || firstFrames.get(track) === selected) return;
        firstFrames.set(track, selected);
        const key = identityKey(identity, source, direction);
        const startedAt = streamStartedAt.get(key);
        lifecycle("first_frame", source, direction, identity, selected,
            Number.isFinite(startedAt) ? { startup_ms: Date.now() - startedAt } : {});
    }

    return { begin, start, stop, sample, lifecycle, firstFrame };
}
