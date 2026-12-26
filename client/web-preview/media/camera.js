import { loadSdk } from "./sdk.js";

export function createCamera(session, targets) {
    let cameraOperation = 0;
    let cameraSettingsObserver = null;
    let cameraDevices = [];
    let cameraDeviceEnumeration = 0;
    let cameraDevice = "";
    let cameraPreview = null;
    let cameraBackgroundMode = "off";
    let cameraBackgroundImage;
    let cameraBackgroundError = "";
    let cameraBackgroundLoading = 0;
    let cameraBackgroundRevision = 0;
    let cameraImageJob;
    const cameraEffectJobs = new WeakMap();
    const cameraEffectPaused = new WeakSet();

    function reportCameraSettings() {
        cameraSettingsObserver?.({
            supported: typeof navigator.mediaDevices?.getUserMedia === "function",
            devices: cameraDevices,
            preview: cameraPreview?.state ?? "off",
            error: cameraPreview?.error ?? "",
            backgroundSupported: window.driscordCameraEffects?.supported?.() ?? false,
            backgroundLoading: cameraBackgroundMode !== "off" && cameraBackgroundLoading > 0,
            backgroundError: cameraBackgroundMode === "off" ? "" : cameraBackgroundError ||
                (cameraBackgroundMode === "image" && cameraBackgroundImage === null ? "imageRequired" : ""),
            backgroundImageName: cameraBackgroundImage?.name ?? "",
        });
    }

    function observeCameraSettings(observer) {
        cameraSettingsObserver = observer;
        if (observer) {
            reportCameraSettings();
            void refreshCameraDevices();
            if (window.driscordCameraEffects?.supported?.()) void readCameraBackgroundImage();
        } else {
            closeCameraPreview();
        }
    }

    async function refreshCameraDevices() {
        if (!cameraSettingsObserver || !navigator.mediaDevices?.enumerateDevices) return;
        const request = ++cameraDeviceEnumeration;
        try {
            const devices = await navigator.mediaDevices.enumerateDevices();
            if (request !== cameraDeviceEnumeration || !cameraSettingsObserver) return;
            cameraDevices = devices.filter(device => device.kind === "videoinput" && device.deviceId &&
                device.deviceId !== "default" && device.label)
                .map(device => ({ id: device.deviceId, name: device.label }));
            reportCameraSettings();
        } catch {
            // Device names are only available once the browser has permission.
        }
    }

    function setCameraDevice(device) {
        if (cameraDevice === device) return;
        cameraDevice = device;
        if (cameraPreview) void openCameraPreview();
    }

    function readCameraBackgroundImage() {
        if (cameraImageJob) return cameraImageJob;
        if (cameraBackgroundImage !== undefined) return Promise.resolve(cameraBackgroundImage);
        cameraImageJob = Promise.resolve(window.driscordCameraEffects?.loadImage?.()).catch(() => null).then(result => {
            cameraBackgroundImage = result ?? null;
            reportCameraSettings();
            return cameraBackgroundImage;
        });
        return cameraImageJob;
    }

    function setCameraBackgroundMode(mode) {
        if (!["off", "blur", "image"].includes(mode) ||
            (mode === cameraBackgroundMode && !cameraBackgroundError)) return;
        cameraBackgroundMode = mode;
        updateCameraBackground();
    }

    async function setCameraBackgroundImage(name, bytes) {
        const previous = readCameraBackgroundImage();
        ++cameraBackgroundLoading;
        reportCameraSettings();
        const save = previous.catch(() => null).then(() => {
            if (!window.driscordCameraEffects?.saveImage)
                throw new Error("runtime");
            return window.driscordCameraEffects.saveImage(name, bytes);
        });
        cameraImageJob = save.catch(() => cameraBackgroundImage);
        try {
            const selected = await save;
            cameraBackgroundImage = selected;
            updateCameraBackground();
        } catch {
            cameraBackgroundError = "image";
        } finally {
            --cameraBackgroundLoading;
            reportCameraSettings();
        }
    }

    function updateCameraBackground() {
        ++cameraBackgroundRevision;
        cameraBackgroundError = "";
        reportCameraSettings();
        const preview = cameraPreview;
        if (preview?.track) {
            if (preview.element) targets.videoOutput?.("cam:preview", null);
            void showCameraPreview(preview);
        }
        const selected = session.room;
        const published = () => selected?.localParticipant.getTrackPublication("camera")?.videoTrack;
        const track = published();
        if (track) void prepareCameraEffects(track, () => selected === session.room && published() === track, true);
    }

    async function prepareCameraEffects(track, current, published = false) {
        const apply = async () => {
            while (current()) {
                const revision = cameraBackgroundRevision;
                const mode = cameraBackgroundMode;
                const processor = track.getProcessor();
                if (mode === "off") {
                    if (processor) await track.stopProcessor(false);
                } else {
                    if (published && !processor && !track.isUpstreamPaused) {
                        await track.pauseUpstream();
                        cameraEffectPaused.add(track);
                    }
                    if (!window.driscordCameraEffects?.supported?.() || !window.driscordCameraEffects.CameraEffects)
                        throw new Error("runtime");
                    const selected = mode === "image" ? await readCameraBackgroundImage() : null;
                    if (!current()) return false;
                    if (revision !== cameraBackgroundRevision) continue;
                    if (mode === "image" && !selected) throw new Error("imageRequired");
                    if (processor) {
                        await processor.update(selected?.image ?? null);
                    } else {
                        const effects = new window.driscordCameraEffects.CameraEffects(selected?.image ?? null,
                            error => cameraEffectsFailed(track, error));
                        await track.setProcessor(effects);
                    }
                }
                if (revision !== cameraBackgroundRevision) continue;
                if (!current()) return false;
                if (cameraEffectPaused.delete(track)) await track.resumeUpstream();
                return true;
            }
            return false;
        };
        const previous = cameraEffectJobs.get(track);
        const job = (previous ?? Promise.resolve()).then(apply);
        cameraEffectJobs.set(track, job.catch(() => {}));
        ++cameraBackgroundLoading;
        reportCameraSettings();
        try {
            return await job;
        } catch (error) {
            if (current()) {
                cameraBackgroundError = ["image", "imageRequired"].includes(error.message) ? error.message : "runtime";
            }
            return false;
        } finally {
            --cameraBackgroundLoading;
            reportCameraSettings();
        }
    }

    function cameraEffectsFailed(track, error) {
        const preview = cameraPreview;
        const selected = session.room;
        const publication = selected?.localParticipant.getTrackPublication("camera");
        if (preview?.track !== track && publication?.videoTrack !== track) return;
        cameraBackgroundError = error === "image" ? "image" : "runtime";
        if (preview?.track === track) failCameraPreview(preview, "capture");
        if (publication?.videoTrack === track) {
            void selected.localParticipant.unpublishTrack(track, true).finally(session.changed).catch(() => track.stop());
        }
        reportCameraSettings();
    }

    async function captureCamera(device, current, allowDefault = false) {
        const sdk = await loadSdk();
        if (!current()) return null;
        try {
            return await sdk.createLocalVideoTrack(device ? { deviceId: { exact: device } } : undefined);
        } catch (error) {
            if (!allowDefault || !device || cameraCaptureError(error) !== "none") throw error;
            if (!current()) return null;
            const listed = await navigator.mediaDevices.enumerateDevices().catch(() => []);
            if (listed.some(item => item.kind === "videoinput" && item.deviceId === device)) throw error;
            return current() ? await sdk.createLocalVideoTrack() : null;
        } finally {
            void refreshCameraDevices();
        }
    }

    function cameraCaptureError(error) {
        if (["NotAllowedError", "SecurityError", "PermissionDeniedError"].includes(error?.name)) return "permission";
        if (["NotFoundError", "OverconstrainedError", "DevicesNotFoundError"].includes(error?.name)) return "none";
        return "capture";
    }

    function releaseCameraPreview(preview, stopTrack = true) {
        if (!preview) return;
        preview.source?.removeEventListener("ended", preview.ended);
        if (preview.element) {
            targets.videoOutput?.("cam:preview", null);
            preview.track?.detach(preview.element);
            preview.element.remove();
        }
        if (stopTrack) preview.track?.stop();
    }

    function closeCameraPreview() {
        const preview = cameraPreview;
        if (!preview) return;
        cameraPreview = null;
        releaseCameraPreview(preview);
        reportCameraSettings();
    }

    function takeCameraPreview() {
        const preview = cameraPreview;
        if (preview?.state !== "on" || preview.track?.mediaStreamTrack.readyState !== "live") return null;
        cameraPreview = null;
        releaseCameraPreview(preview, false);
        reportCameraSettings();
        return preview.track;
    }

    async function openCameraPreview() {
        releaseCameraPreview(cameraPreview);
        const current = { state: "starting", error: "" };
        cameraPreview = current;
        reportCameraSettings();
        try {
            const track = await captureCamera(cameraDevice, () => cameraPreview === current, true);
            if (!track) return;
            if (cameraPreview !== current) {
                track.stop();
                return;
            }
            current.track = track;
            if (track.mediaStreamTrack.readyState !== "live") {
                failCameraPreview(current, "capture");
                return;
            }
            current.source = track.mediaStreamTrack;
            current.ended = () => failCameraPreview(current, "capture");
            current.source.addEventListener("ended", current.ended, { once: true });
            await showCameraPreview(current);
        } catch (error) {
            failCameraPreview(current, cameraCaptureError(error));
        }
    }

    async function showCameraPreview(current) {
        const track = current.track;
        const revision = (current.renderRevision ?? 0) + 1;
        current.renderRevision = revision;
        const live = () => cameraPreview === current && current.track === track && current.renderRevision === revision;
        if (!await prepareCameraEffects(track, live) || !live()) return;
        try {
            if (!current.element) {
                const element = document.createElement("video");
                current.element = element;
                element.autoplay = true;
                element.muted = true;
                element.playsInline = true;
                if (!targets.videoHost.isConnected) document.body.append(targets.videoHost);
                targets.videoHost.append(element);
            }
            // Replacing the source through LiveKit can pause an already attached preview element.
            track.attach(current.element);
            await current.element.play();
            if (!live()) return;
            targets.videoOutput?.("cam:preview", current.element, false);
            current.state = "on";
            reportCameraSettings();
        } catch (error) {
            if (live()) failCameraPreview(current, cameraCaptureError(error));
        }
    }

    function failCameraPreview(preview, error) {
        if (cameraPreview !== preview) return;
        releaseCameraPreview(preview);
        cameraPreview = { state: "failed", error };
        reportCameraSettings();
    }

    navigator.mediaDevices?.addEventListener?.("devicechange", refreshCameraDevices);

    async function setCameraEnabled(enabled) {
        const selected = enabled ? session.connectedRoom() : session.room;
        if (!selected) return session.snapshot();
        const request = ++cameraOperation;
        const publication = selected.localParticipant.getTrackPublication("camera");
        if (!enabled) {
            if (publication?.videoTrack) await selected.localParticipant.unpublishTrack(publication.videoTrack, true);
            session.changed();
            return session.snapshot();
        }
        if (publication) return session.snapshot();
        const active = () => request === cameraOperation && selected === session.room && selected.state !== "disconnected";
        const track = takeCameraPreview() ?? await captureCamera(cameraDevice, active);
        if (!track) return session.snapshot();
        try {
            if (!active()) return session.snapshot();
            if (!await prepareCameraEffects(track, active) || !active()) {
                track.stop();
                return session.snapshot();
            }
            await selected.localParticipant.publishTrack(track);
            if (!active()) await selected.localParticipant.unpublishTrack(track, true);
        } catch (error) {
            await selected.localParticipant.unpublishTrack(track, true).catch(() => {});
            track.stop();
            throw error;
        } finally {
            if (!active()) track.stop();
            session.changed();
        }
        return session.snapshot();
    }

    function cancelCamera() {
        ++cameraOperation;
        closeCameraPreview();
    }

    return {
        closeCameraPreview,
        get cameraPreview() { return cameraPreview; },
        setCameraEnabled, observeCameraSettings, setCameraDevice, openCameraPreview,
        setCameraBackgroundMode, setCameraBackgroundImage, cancelCamera,
    };
}
