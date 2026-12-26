(() => {
    "use strict";
    const origin = __DRISCORD_ORIGIN__;
    const limit = __DRISCORD_MESSAGE_LIMIT__;
    if (window !== window.top || location.origin !== origin || typeof window.cefQuery !== "function")
        return null;
    let navigation = null;
    const reads = [];
    const post = data => window.postMessage(data, origin);
    const relay = message => window.cefQuery({request: JSON.stringify({kind: "request", navigation, message}),
                                            onSuccess() {}, onFailure() {}});
    window.addEventListener("message", event => {
        if (event.source !== window || event.origin !== origin)
            return;
        const data = event.data;
        if (!data || typeof data !== "object" || data.source !== "driscord-activity-app" ||
            !["getContext", "readState", "readSettings", "writeSettings", "sendCommand", "openAuthorization", "runtimeRequest", "publishPresentation", "publishAudio", "publishVideo", "requestPictureInPicture", "requestAudio"].includes(data.type) ||
            typeof data.requestId !== "string")
            return;
        let message;
        try {
            message = JSON.stringify(data);
            if (new TextEncoder().encode(message).byteLength > limit)
                return;
        } catch (_) { return; }
        if (navigation) {
            relay(message);
        } else if (["getContext", "readState", "readSettings"].includes(data.type) && reads.length < 3) {
            reads.push(message);
        } else {
            post({source: "driscord-activity-host", type: "error", requestId: data.requestId,
                  code: "not_ready", message: "The activity host is connecting."});
        }
    });
    return token => {
        if (navigation || typeof token !== "string" || !token)
            return;
        navigation = token;
        window.cefQuery({request: JSON.stringify({kind: "subscribe", navigation}), persistent: true,
            onSuccess(message) {
                try {
                    const data = JSON.parse(message);
                    if (data?.source === "driscord-activity-host")
                        post(data);
                } catch (_) {}
            }, onFailure() {}});
        reads.splice(0).forEach(relay);
    };
})();
