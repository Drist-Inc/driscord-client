export const previewImageTopic = "driscord.preview.image.v2";
export const previewAckTopic = "driscord.preview.ack.v2";
const previewChunkHeaderBytes = 16;
const previewChunkBytes = 12 * 1024;
const previewJpegMaxBytes = 512 * 1024;
const previewAssemblyTimeoutMs = 500;

export function* previewChunks(jpeg, frameId) {
    if (!frameId || !jpeg.length || jpeg.length > previewJpegMaxBytes) return;
    for (let offset = 0; offset < jpeg.length; offset += previewChunkBytes) {
        const part = jpeg.subarray(offset, offset + previewChunkBytes);
        const bytes = new Uint8Array(previewChunkHeaderBytes + part.length);
        const view = new DataView(bytes.buffer);
        view.setBigUint64(0, frameId, false);
        view.setUint32(8, jpeg.length, false);
        view.setUint32(12, offset, false);
        bytes.set(part, previewChunkHeaderBytes);
        yield bytes;
    }
}

export function acknowledgePreview(preview) {
    const bytes = new Uint8Array(8);
    new DataView(bytes.buffer).setBigUint64(0, preview.finishedFrameId, false);
    return preview.control.localParticipant.publishData(bytes, {
        topic: preview.activity ? `${previewAckTopic}:${preview.activity}` : previewAckTopic,
        reliable: true, destinationIdentities: [preview.identity],
    });
}

export function discardPreviewFrame(preview) {
    clearTimeout(preview.assemblyTimer);
    preview.assemblyTimer = null;
    preview.assembly = null;
}

export function receivePreviewChunk(preview, payload, acknowledge) {
    if (!payload || !Number.isSafeInteger(payload.byteLength) ||
        payload.byteLength <= previewChunkHeaderBytes || payload.byteLength > previewChunkHeaderBytes + previewChunkBytes)
        return;
    const bytes = payload instanceof Uint8Array ? payload : new Uint8Array(payload);
    const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const frameId = view.getBigUint64(0, false);
    const total = view.getUint32(8, false);
    const offset = view.getUint32(12, false);
    const payloadSize = bytes.byteLength - previewChunkHeaderBytes;
    if (!frameId || !total || total > previewJpegMaxBytes || offset >= total || payloadSize > total - offset)
        return;

    if (preview.assembly && Date.now() - preview.assembly.startedAt >= previewAssemblyTimeoutMs)
        discardPreviewFrame(preview);
    if (payloadSize === total - offset && frameId > preview.finishedFrameId) {
        preview.finishedFrameId = frameId;
        acknowledge(preview);
    }
    if (frameId < preview.newestFrameId) return;
    if (frameId > preview.newestFrameId) {
        discardPreviewFrame(preview);
        preview.newestFrameId = frameId;
        if (offset !== 0) return;
        preview.assembly = { frameId, total, received: 0, startedAt: Date.now(), bytes: new Uint8Array(total) };
        const assembly = preview.assembly;
        preview.assemblyTimer = setTimeout(() => {
            if (preview.assembly === assembly) discardPreviewFrame(preview);
        }, previewAssemblyTimeoutMs);
    } else if (!preview.assembly) {
        return;
    }

    const assembly = preview.assembly;
    if (assembly.frameId !== frameId || assembly.total !== total || offset > assembly.received) {
        discardPreviewFrame(preview);
        return;
    }
    if (offset < assembly.received) return;
    assembly.bytes.set(bytes.subarray(previewChunkHeaderBytes), offset);
    assembly.received += payloadSize;
    if (assembly.received !== assembly.total) return;

    const jpeg = assembly.bytes;
    discardPreviewFrame(preview);
    if (jpeg.length < 4 || jpeg[0] !== 0xff || jpeg[1] !== 0xd8 ||
        jpeg[jpeg.length - 2] !== 0xff || jpeg[jpeg.length - 1] !== 0xd9)
        return;
    return new Blob([jpeg], { type: "image/jpeg" });
}
