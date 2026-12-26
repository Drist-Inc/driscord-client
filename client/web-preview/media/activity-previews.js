import { loadSdk, liveKitSignalUrl } from "./sdk.js";
import { createPreviewRoom, previewRequestTopic, previewLeaseRenewMs, previewStopTimeoutMs } from "./preview-room.js";

export function createActivityPreviews(session) {
    const previewImageTopic = "driscord.preview.image.v2";
    const previewAckTopic = "driscord.preview.ack.v2";
    const previewChunkHeaderBytes = 16;
    const previewChunkBytes = 12 * 1024;
    const previewJpegMaxBytes = 512 * 1024;
    const previewAssemblyTimeoutMs = 500;
    const previewIdleTimeoutMs = 10000;
    const previewConnectTimeoutMs = 8000;
    const activityPreviewMaxReceivers = 4;
    const activityPreviewReceivers = new Map();

    function discardActivityFrame(preview) {
        clearTimeout(preview.assemblyTimer);
        preview.assemblyTimer = null;
        preview.assembly = null;
    }

    function activityPreviewCurrent(preview) {
        const selected = preview.control;
        return activityPreviewReceivers.get(preview.handle) === preview && selected?.state === "connected" &&
            selected.remoteParticipants.get(preview.identity) === preview.participant &&
            preview.participant?.sid === preview.participantSid;
    }

    function publishActivityPreview(preview, enabled) {
        const selected = preview.control;
        if (!activityPreviewCurrent(preview)) return Promise.reject(new Error("Activity preview is no longer active"));
        return selected.localParticipant.publishData(Uint8Array.of(enabled ? 1 : 0), {
            topic: `${previewRequestTopic}:${preview.activity}`, reliable: true,
            destinationIdentities: [preview.identity],
        });
    }

    function sendActivityPreviewAck(preview) {
        if (!activityPreviewCurrent(preview) || preview.ackPromise ||
            preview.finishedFrameId <= preview.acknowledgedFrameId) return;
        const frameId = preview.finishedFrameId;
        const bytes = new Uint8Array(8);
        new DataView(bytes.buffer).setBigUint64(0, frameId, false);
        preview.ackPromise = Promise.resolve(preview.control.localParticipant.publishData(bytes, {
            topic: `${previewAckTopic}:${preview.activity}`, reliable: true,
            destinationIdentities: [preview.identity],
        })).then(() => {
            if (activityPreviewCurrent(preview)) preview.acknowledgedFrameId = frameId;
        }).catch(() => {}).finally(() => {
            preview.ackPromise = null;
            // Retry a failed ACK on renewal, never in a tight promise loop.
            if (activityPreviewCurrent(preview) && preview.finishedFrameId > frameId)
                sendActivityPreviewAck(preview);
        });
    }

    function touchActivityPreview(preview) {
        clearTimeout(preview.idleTimer);
        preview.idleTimer = setTimeout(() => stopActivityPreview(preview.handle, preview), previewIdleTimeoutMs);
    }

    function receiveActivityPreviewChunk(preview, payload) {
        if (!activityPreviewCurrent(preview) || !payload || !Number.isSafeInteger(payload.byteLength) ||
            payload.byteLength <= previewChunkHeaderBytes || payload.byteLength > previewChunkHeaderBytes + previewChunkBytes)
            return;
        const bytes = new Uint8Array(payload);
        const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
        const frameId = view.getBigUint64(0, false);
        const total = view.getUint32(8, false);
        const offset = view.getUint32(12, false);
        const payloadSize = bytes.byteLength - previewChunkHeaderBytes;
        if (!frameId || !total || total > previewJpegMaxBytes || offset >= total || payloadSize > total - offset)
            return;

        if (preview.assembly && Date.now() - preview.assembly.startedAt >= previewAssemblyTimeoutMs)
            discardActivityFrame(preview);
        if (payloadSize === total - offset && frameId > preview.finishedFrameId) {
            preview.finishedFrameId = frameId;
            sendActivityPreviewAck(preview);
        }
        if (frameId < preview.newestFrameId) return;
        if (frameId > preview.newestFrameId) {
            discardActivityFrame(preview);
            preview.newestFrameId = frameId;
            if (offset !== 0) return;
            preview.assembly = { frameId, total, received: 0, startedAt: Date.now(), bytes: new Uint8Array(total) };
            const assembly = preview.assembly;
            preview.assemblyTimer = setTimeout(() => {
                if (preview.assembly === assembly) discardActivityFrame(preview);
            }, previewAssemblyTimeoutMs);
        } else if (!preview.assembly) {
            return;
        }

        const assembly = preview.assembly;
        if (assembly.frameId !== frameId || assembly.total !== total || offset > assembly.received) {
            discardActivityFrame(preview);
            return;
        }
        if (offset < assembly.received) return;
        assembly.bytes.set(bytes.subarray(previewChunkHeaderBytes), offset);
        assembly.received += payloadSize;
        if (assembly.received !== assembly.total) return;

        const jpeg = assembly.bytes;
        discardActivityFrame(preview);
        if (jpeg.length < 4 || jpeg[0] !== 0xff || jpeg[1] !== 0xd8 ||
            jpeg[jpeg.length - 2] !== 0xff || jpeg[jpeg.length - 1] !== 0xd9)
            return;
        touchActivityPreview(preview);
        try { preview.onJpeg(new Blob([jpeg], { type: "image/jpeg" })); }
        catch { /* The consumer owns its callback. */ }
    }

    function stopActivityPreview(handle, preview = activityPreviewReceivers.get(handle)) {
        if (!preview || activityPreviewReceivers.get(handle) !== preview) return;
        activityPreviewReceivers.delete(handle);
        clearInterval(preview.renewal);
        clearTimeout(preview.connectTimer);
        clearTimeout(preview.idleTimer);
        discardActivityFrame(preview);
        if (preview.onData) {
            preview.control.off(preview.dataEvent, preview.onData);
            preview.control.off(preview.disconnectedEvent, preview.onDisconnected);
            preview.control.off(preview.participantDisconnectedEvent, preview.onParticipantDisconnected);
        }
        const canDisable = preview.control?.state === "connected" &&
            preview.control.remoteParticipants.get(preview.identity) === preview.participant &&
            preview.participant?.sid === preview.participantSid;
        const control = preview.control;
        void (async () => {
            if (canDisable) {
                let deadline;
                try {
                    await Promise.race([control.localParticipant.publishData(Uint8Array.of(0), {
                        topic: `${previewRequestTopic}:${preview.activity}`, reliable: true,
                        destinationIdentities: [preview.identity],
                    }), new Promise(resolve => { deadline = setTimeout(resolve, previewStopTimeoutMs); })]);
                } catch {} finally { clearTimeout(deadline); }
            }
            if (preview.ownsControl) await control?.dispose().catch(() => {});
        })();
    }

    function stopActivityPreviewsForRoom(selected) {
        if (!selected) return;
        for (const preview of activityPreviewReceivers.values())
            if (preview.control === selected) stopActivityPreview(preview.handle, preview);
    }

    async function startActivityPreview(handle, { identity, activity, token } = {}, onJpeg) {
        stopActivityPreview(handle);
        if (typeof handle !== "string" || !handle || handle.length > 256 ||
            typeof identity !== "string" || !identity || identity.length > 128 ||
            typeof activity !== "string" || !/^[A-Za-z0-9_-]{1,64}$/.test(activity) ||
            typeof onJpeg !== "function" || (token !== undefined && (typeof token !== "string" || !token)) ||
            activityPreviewReceivers.size >= activityPreviewMaxReceivers)
            return;

        const preview = {
            handle, identity, activity, onJpeg, control: null, ownsControl: token !== undefined,
            participant: null, participantSid: "", renewal: null, connectTimer: null, idleTimer: null,
            assemblyTimer: null, assembly: null, newestFrameId: 0n, finishedFrameId: 0n,
            acknowledgedFrameId: 0n, ackPromise: null, requesting: false,
        };
        activityPreviewReceivers.set(handle, preview);
        const current = () => activityPreviewReceivers.get(handle) === preview;
        try {
            const sdk = await loadSdk();
            if (!current()) return;
            let selected;
            if (token === undefined) {
                selected = session.room;
                if (selected?.state !== "connected") { stopActivityPreview(handle, preview); return; }
            } else {
                selected = preview.control = createPreviewRoom(sdk);
                const events = sdk.RoomEvent;
                preview.disconnectedEvent = events.Disconnected;
                preview.participantDisconnectedEvent = events.ParticipantDisconnected;
                preview.onDisconnected = () => stopActivityPreview(handle, preview);
                preview.onParticipantDisconnected = participant => {
                    if (participant?.identity === identity) stopActivityPreview(handle, preview);
                };
                let deadline;
                try {
                    await Promise.race([selected.connect(liveKitSignalUrl(), token, { autoSubscribe: false, maxRetries: 0 }),
                        new Promise((_, reject) => {
                            deadline = setTimeout(() => reject(new Error("Activity preview connection timed out")), previewConnectTimeoutMs);
                            preview.connectTimer = deadline;
                        })]);
                } finally { clearTimeout(deadline); preview.connectTimer = null; }
                if (!current()) {
                    if (selected.state === "connected") await selected.dispose();
                    return;
                }
            }
            if (!current() || selected !== session.room && !preview.ownsControl || selected.state !== "connected") {
                stopActivityPreview(handle, preview);
                return;
            }
            preview.control = selected;
            const participant = selected.remoteParticipants.get(identity);
            if (!participant?.sid || participant.identity !== identity) { stopActivityPreview(handle, preview); return; }
            preview.participant = participant;
            preview.participantSid = participant.sid;

            const events = sdk.RoomEvent;
            const reliableKind = sdk.DataPacket_Kind?.RELIABLE ?? 0;
            preview.dataEvent = events.DataReceived;
            preview.disconnectedEvent ??= events.Disconnected;
            preview.participantDisconnectedEvent ??= events.ParticipantDisconnected;
            preview.onData = (payload, sender, kind, topic, _encryption, senderIdentity) => {
                if (!activityPreviewCurrent(preview) || topic !== `${previewImageTopic}:${activity}` ||
                    kind !== reliableKind || (senderIdentity && senderIdentity !== identity) || sender !== preview.participant ||
                    sender?.identity !== identity || sender.sid !== preview.participantSid)
                    return;
                receiveActivityPreviewChunk(preview, payload);
            };
            preview.onDisconnected ??= () => stopActivityPreview(handle, preview);
            preview.onParticipantDisconnected ??= sender => {
                if (sender === preview.participant && sender.sid === preview.participantSid)
                    stopActivityPreview(handle, preview);
            };
            selected.on(preview.dataEvent, preview.onData);
            selected.on(preview.disconnectedEvent, preview.onDisconnected);
            selected.on(preview.participantDisconnectedEvent, preview.onParticipantDisconnected);

            const renew = async () => {
                if (!current() || preview.requesting) return;
                preview.requesting = true;
                try {
                    await publishActivityPreview(preview, true);
                    sendActivityPreviewAck(preview);
                } catch { stopActivityPreview(handle, preview); }
                finally { preview.requesting = false; }
            };
            preview.renewal = setInterval(renew, previewLeaseRenewMs);
            touchActivityPreview(preview);
            await renew();
        } catch { stopActivityPreview(handle, preview); }
    }

    return { startActivityPreview, stopActivityPreview, stopActivityPreviewsForRoom };
}
