// Ask about the RTP profiles we will actually negotiate. A generic video/H264
// probe can report software even when packetization-mode=1 is accelerated.
function contentType(codec) {
    return codec.sdpFmtpLine ? codec.mimeType + ";" + codec.sdpFmtpLine : codec.mimeType;
}

function screenProfiles(sdk) {
    const codecs = globalThis.RTCRtpSender?.getCapabilities?.("video")?.codecs ?? [];
    const h264 = codecs.filter(codec => codec.mimeType.toLowerCase() === "video/h264");
    const baseline = h264.find(codec => {
        const parameters = codec.sdpFmtpLine?.toLowerCase().split(";").map(value => value.trim());
        return parameters?.includes("profile-level-id=42001f") && parameters.includes("packetization-mode=1");
    });
    const av1 = codecs.find(codec => codec.mimeType.toLowerCase() === "video/av1");
    return { h264: baseline ?? h264[0], av1: sdk && !sdk.supportsAV1?.() ? undefined : av1, baseline };
}

async function probe(codec, profile) {
    if (!codec) return;
    let timeout;
    try {
        const query = contentType => navigator.mediaCapabilities?.encodingInfo?.({
            type: "webrtc", video: { contentType, ...profile },
        });
        const check = async () => {
            try {
                const exact = await query(contentType(codec));
                if (exact?.supported || !codec.sdpFmtpLine) return exact;
            } catch {
                if (!codec.sdpFmtpLine) return;
            }
            // Some browsers only accept the bare type here.
            return query(codec.mimeType);
        };
        return await Promise.race([
            check(),
            new Promise(resolve => { timeout = setTimeout(resolve, 400); }),
        ]);
    } catch {
        return undefined;
    } finally {
        clearTimeout(timeout);
    }
}

async function inspect(profiles, settings, encoding) {
    const profile = {
        width: settings.width || 1920,
        height: settings.height || 1080,
        bitrate: encoding.maxBitrate,
        framerate: Math.min(settings.frameRate || encoding.maxFramerate, encoding.maxFramerate),
    };
    const [a, h] = await Promise.all([probe(profiles.av1, profile), probe(profiles.h264, profile)]);
    const av1 = !!profiles.av1 && a?.supported !== false;
    const h264 = !!profiles.h264 && h?.supported !== false;
    // Match HardwareEncoding::screen_codec. With no usable probe keep the
    // established H.264 path. Only prefer software AV1 after probing both.
    const automatic = av1 && (!h264 || a?.powerEfficient ||
        (a?.powerEfficient === false && h?.powerEfficient === false)) ? "av1" : "h264";
    return { av1, h264, automatic, acceleration: { av1: a?.powerEfficient, h264: h?.powerEfficient } };
}

export function screenEncoderOptions(settings) {
    return inspect(screenProfiles(window.LivekitClient), settings, {
        maxBitrate: settings.bitrate, maxFramerate: settings.fps,
    });
}

export async function screenCodecs(sdk, settings, encoding, preference) {
    const profiles = screenProfiles(sdk);
    const info = await inspect(profiles, settings, encoding);
    const selected = (preference === "h264" && info.h264) || (preference === "av1" && info.av1)
        ? preference : info.automatic;
    if (selected === "h264") {
        return { baseline: profiles.baseline, publish: { videoCodec: "h264", backupCodec: false } };
    }
    return { publish: {
        videoCodec: "av1",
        backupCodec: info.h264 ? { codec: "h264", encoding } : false,
        backupCodecPolicy: sdk.BackupCodecPolicy.SIMULCAST,
    } };
}

// LiveKit 2.26 creates the backup sender only on demand. A channel's screen
// bitrate is shared by the active encoders, even though each has its own RTP sender.
export async function applyScreenEncoding(track, encoding) {
    const unlock = await track.senderLock?.lock();
    try {
        const senders = [track.sender, track.simulcastCodecs?.get("h264")?.sender]
            .filter(sender => sender?.track && sender.transport?.state !== "closed");
        const active = senders.filter(sender => sender.getParameters().encodings?.[0]?.active !== false);
        const maxBitrate = Math.floor(encoding.maxBitrate / Math.max(1, active.length));
        const updated = [];
        try {
            for (const sender of active) {
                const parameters = sender.getParameters();
                if (parameters.encodings?.length !== 1)
                    throw new Error("The shared screen encoder is unavailable");
                const [layer] = parameters.encodings;
                if (layer.maxBitrate === maxBitrate && layer.maxFramerate === encoding.maxFramerate) continue;
                const previous = { maxBitrate: layer.maxBitrate, maxFramerate: layer.maxFramerate };
                layer.maxBitrate = maxBitrate;
                layer.maxFramerate = encoding.maxFramerate;
                await sender.setParameters(parameters);
                updated.push({ sender, previous });
            }
        } catch (error) {
            for (const { sender, previous } of updated.reverse()) {
                try {
                    const parameters = sender.getParameters();
                    if (parameters.encodings?.length !== 1) continue;
                    const [layer] = parameters.encodings;
                    layer.maxBitrate = previous.maxBitrate;
                    layer.maxFramerate = previous.maxFramerate;
                    await sender.setParameters(parameters);
                } catch {
                    // Best-effort rollback; rethrow the original update failure.
                }
            }
            throw error;
        }
    } finally {
        unlock?.();
    }
}

export function shareScreenBudget(track, encoding) {
    // These are the per-track SDK hooks for dynacast changes and new senders.
    // Keep the original result: it tells LiveKit which codec to publish next.
    for (const method of ["setPublishingCodecs", "setSimulcastTrackSender"]) {
        const change = track[method];
        if (!change) continue;
        track[method] = async function (...args) {
            const result = await change.apply(this, args);
            if (this.simulcastCodecs?.get("h264")?.sender && this.mediaStreamTrack.readyState === "live") {
                try {
                    await applyScreenEncoding(this, encoding);
                } catch {
                    console.warn("Could not share the screen bitrate between codecs");
                }
            }
            return result;
        };
    }
}
