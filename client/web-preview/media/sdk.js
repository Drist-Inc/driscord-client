export const sdkVersion = "2.26.0";
let sdkPromise = null;

function configureSdk(sdk) {
    if (typeof sdk?.setLogLevel === "function" && typeof sdk.LogLevel?.silent === "number")
        sdk.setLogLevel(sdk.LogLevel.silent);
    return sdk;
}

export function loadSdk() {
    if (window.LivekitClient)
        return Promise.resolve(configureSdk(window.LivekitClient));
    if (!sdkPromise) {
        sdkPromise = new Promise((resolve, reject) => {
            const script = document.createElement("script");
            script.src = `/livekit-client.umd.js?v=${sdkVersion}-screen-l1t1`;
            const fail = () => {
                clearTimeout(timer);
                script.onload = script.onerror = null;
                sdkPromise = null;
                script.remove();
                reject(new Error("The local LiveKit browser SDK could not be loaded"));
            };
            const timer = setTimeout(fail, 15000);
            script.onerror = fail;
            script.onload = () => {
                if (!window.LivekitClient) return fail();
                clearTimeout(timer);
                resolve(configureSdk(window.LivekitClient));
            };
            document.head.append(script);
        });
    }
    return sdkPromise;
}

export function liveKitSignalUrl(path = "") {
    const url = new URL(`/gateway/livekit${path}`, location.href);
    url.protocol = location.protocol === "https:" ? "wss:" : "ws:";
    return url.href;
}
