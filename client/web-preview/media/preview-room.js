export const previewRequestTopic = "driscord.preview.request.v2";
export const previewLeaseRenewMs = 1000;
export const previewStopTimeoutMs = 250;

export function createPreviewRoom(sdk) {
    return new sdk.Room({
        singlePeerConnection: false, reconnectPolicy: { nextRetryDelayInMs: () => null },
    });
}
