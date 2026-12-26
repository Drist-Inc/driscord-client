export function participantKey(identity) {
    return /^\d+$/.test(identity) ? `u:${identity}` : `p:${identity}`;
}

export function createVideoTargets() {
    const videoHost = document.createElement("div");
    videoHost.setAttribute("aria-hidden", "true");
    videoHost.style.cssText = "position:fixed;left:-20000px;top:0;width:640px;pointer-events:none";
    return { videoHost, videoOutput: null, screenPreviews: new Set() };
}
