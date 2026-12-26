export function createCommandHandler({ session, previews, tabControl, audioIO, metrics, sharing, camera, streams }) {
    const bridges = new Map();

    function removeBridge(handle) {
        const entry = bridges.get(handle);
        if (!entry) return;
        window.removeEventListener("driscord-media-state", entry.listener);
        entry.pendingStreamStats.clear();
        entry.pendingVoiceStats = false;
        bridges.delete(handle);
    }

    function command(handle, request, report) {
        if (request.name === "startDetachedScreenPreview") {
            void previews.startDetachedScreenPreview(`${handle}:${request.previewId}`, request);
            return;
        }
        if (request.name === "stopDetachedScreenPreview") {
            previews.stopDetachedScreenPreview(`${handle}:${request.previewId}`);
            return;
        }
        if (request.name === "watchCall") {
            tabControl.watchTabCalls(request.account, state => report(request.generation, {
                callTabAccount: request.account, otherTabCall: state,
            }), () => report(request.generation, { callTabAccount: request.account, tabTransfer: true }));
            return;
        }
        if (request.name === "claimCall") {
            tabControl.claimTabCall(request).then(claimed => report(request.generation, { callTabClaimed: claimed }));
            return;
        }
        if (request.name === "releaseCall") {
            tabControl.releaseTabCall();
            return;
        }
        if (request.name === "gains") {
            audioIO.setAudioGains(request.master, request.input);
            return;
        }
        if (request.name === "noiseSuppression") {
            const selected = session.room;
            audioIO.setNoiseSuppression(request.mode, request.threshold)?.catch(error => session.failed(error, selected));
            return;
        }
        if (request.name === "leave" || request.name === "dispose") {
            removeBridge(handle);
            session.disconnectMedia(request.name === "leave");
            if (request.name === "dispose") {
                for (const preview of previews.detachedScreenPreviews.keys()) {
                    if (preview.startsWith(`${handle}:`)) previews.stopDetachedScreenPreview(preview);
                }
                tabControl.watchTabCalls("", () => {});
            }
            return;
        }
        if (request.name === "join") {
            removeBridge(handle);
            const entry = { joining: true, generation: request.generation, listener: null,
                pendingStreamStats: new Set(), pendingVoiceStats: false };
            const notify = detail => {
                if (bridges.get(handle) === entry)
                    report(request.generation, detail);
            };
            entry.listener = ({ detail }) => {
                if (!entry.joining || detail.connection !== "disconnected" || detail.disconnectCause) notify(detail);
            };
            bridges.set(handle, entry);
            window.addEventListener("driscord-media-state", entry.listener);
            session.join(request.access, request.options).then(detail => {
                entry.joining = false;
                notify(detail);
            }).catch(error => {
                entry.joining = false;
                notify({ ...session.snapshot(), failed: true, status: error.status ?? null });
            });
            return;
        }
        const entry = bridges.get(handle);
        if (!entry || entry.generation !== request.generation) return;
        let operation;
        try {
            switch (request.name) {
            case "streamStats": {
                const key = request.key;
                if (entry.pendingStreamStats.has(key)) return;
                entry.pendingStreamStats.add(key);
                const reply = streamStats => {
                    entry.pendingStreamStats.delete(key);
                    if (bridges.get(handle) === entry)
                        report(request.generation, { streamStats });
                };
                metrics.screenStreamStats(key, request.identity).then(reply, () => reply({ key, valid: false }))
                    .catch(() => console.warn("Could not report media statistics"));
                return;
            }
            case "voiceStats": {
                if (entry.pendingVoiceStats) return;
                entry.pendingVoiceStats = true;
                const reply = voiceStats => {
                    entry.pendingVoiceStats = false;
                    if (bridges.get(handle) === entry)
                        report(request.generation, { voiceStats });
                };
                metrics.voiceConnectionStats().then(reply, () => reply({ valid: false }))
                    .catch(() => console.warn("Could not report media statistics"));
                return;
            }
            case "voice": operation = session.setVoiceMode(request.mode); break;
            case "screen": operation = sharing.setScreenShareEnabled(request.enabled, request.options); break;
            case "screenAudioBitrate": operation = sharing.setScreenAudioBitrate(request.bitrate); break;
            case "camera": operation = camera.setCameraEnabled(request.enabled); break;
            case "audio": operation = session.startAudio(); break;
            case "watch": operation = session.watch(request.identity, request.enabled); break;
            case "screenSurface":
                if (request.enabled) streams.screenSurfaces.add(request.identity);
                else streams.screenSurfaces.delete(request.identity);
                session.reconcileSubscriptions();
                break;
            case "screenPreview": streams.setScreenPreview(request.identity, request.enabled); break;
            case "sound": streams.setPeerSound(request.identity, request.kind, request.volume, request.muted); break;
            case "soundboardPlay": audioIO.playSoundboard(request.samples, request.sampleRate, request.volume); break;
            case "soundboardVolume": audioIO.setSoundboardVolume(request.volume); break;
            case "soundboardStop": audioIO.stopSoundboard(); break;
            case "cameraDisabled": streams.setCameraDisabled(request.identity, request.disabled); break;
            case "viewport": streams.setViewport(request.identity, request.source, request.width, request.height); break;
            }
            const complete = error => {
                if (bridges.get(handle) !== entry) return;
                if (error) session.failed(error);
                if (request.operation)
                    report(request.generation, { ...session.snapshot(), operation: { id: request.operation, name: request.name,
                        error: error ? String(error.message || error) : "" } });
            };
            operation?.then(() => complete(null), complete);
        } catch (error) {
            if (bridges.get(handle) === entry) {
                session.failed(error);
                if (request.operation)
                    report(request.generation, { ...session.snapshot(), operation: { id: request.operation, name: request.name,
                        error: String(error.message || error) } });
            }
        }
    }

    return command;
}
