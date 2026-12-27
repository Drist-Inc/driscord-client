import { loadSdk, liveKitSignalUrl } from "./sdk.js";
import { participantKey } from "./video-targets.js";
import { createActivityPreviews } from "./activity-previews.js";
import { acknowledgePreview, discardPreviewFrame, previewChunks, previewImageTopic, receivePreviewChunk } from "./preview-images.js";
import { createPreviewRoom, previewRequestTopic, previewLeaseRenewMs, previewStopTimeoutMs } from "./preview-room.js";

export function createPreviews(session, targets) {
    const joinedScreenPreviews = new Map();
    const roomPreviewAccess = new WeakMap();
    const detachedScreenPreviews = new Map();
    let screenPreviewPublisher = null;
    let nextImageId = 0n;

    function detachPreviewVideo(preview) {
        if (!preview.element) return;
        targets.videoOutput?.(preview.sinkId, null);
        preview.track.detach(preview.element);
        preview.element.remove();
        preview.element = null;
        preview.track = null;
    }

    function requestPreviewVideo(preview, enabled) {
        return preview.control.localParticipant.publishData(Uint8Array.of(enabled ? 1 : 0), {
            topic: previewRequestTopic, reliable: true, destinationIdentities: [preview.identity],
        });
    }

    function renewPreviewRequests(preview, current, stop) {
        let requesting = false;
        const renew = async () => {
            if (requesting || !current()) return;
            requesting = true;
            try { await requestPreviewVideo(preview, true); }
            catch { if (current()) stop(); }
            finally { requesting = false; }
        };
        preview.renewal = setInterval(renew, previewLeaseRenewMs);
        void renew();
    }

    async function connectPreviewVideo(preview, sdk, token, path, current, stop) {
        const video = preview.video = createPreviewRoom(sdk);
        const events = sdk.RoomEvent;
        const target = (publication, participant) => participant.identity === preview.identity &&
            publication.source === sdk.Track.Source.Camera && publication.kind === sdk.Track.Kind.Video;
        const subscribe = (publication, participant) => {
            if (current() && target(publication, participant)) publication.setSubscribed(true);
        };
        video.on(events.Disconnected, stop);
        video.on(events.TrackPublished, subscribe);
        video.on(events.TrackSubscribed, (track, publication, participant) => {
            if (!current() || !target(publication, participant)) return;
            detachPreviewVideo(preview);
            const element = document.createElement("video");
            element.muted = true;
            element.autoplay = true;
            element.playsInline = true;
            if (!targets.videoHost.isConnected) document.body.append(targets.videoHost);
            targets.videoHost.append(element);
            preview.track = track;
            preview.element = element;
            if (preview.onImage) element.addEventListener("loadeddata", () => {
                if (preview.element === element) {
                    preview.onImage = null;
                    discardPreviewFrame(preview);
                }
            }, { once: true });
            track.attach(element);
            targets.videoOutput?.(preview.sinkId, element, false, true);
        });
        video.on(events.TrackUnsubscribed, track => {
            if (current() && track === preview.track) detachPreviewVideo(preview);
        });
        await video.connect(liveKitSignalUrl(path), token, { autoSubscribe: false, maxRetries: 0 });
        if (!current()) return;
        const source = video.remoteParticipants.get(preview.identity);
        if (source) for (const publication of source.trackPublications.values()) subscribe(publication, source);
    }

    function closePreviewVideo(preview) {
        clearInterval(preview.renewal);
        detachPreviewVideo(preview);
        void preview.video?.dispose().catch(() => {});
    }

    function stopJoinedScreenPreview(preview) {
        if (joinedScreenPreviews.get(preview.identity) !== preview) return;
        joinedScreenPreviews.delete(preview.identity);
        closePreviewVideo(preview);
        if (preview.control.state === "connected")
            void requestPreviewVideo(preview, false).catch(() => {});
    }

    function stopJoinedScreenPreviews(selected) {
        for (const preview of joinedScreenPreviews.values())
            if (preview.control === selected) stopJoinedScreenPreview(preview);
    }

    function reconcileJoinedScreenPreviews(selected) {
        const access = roomPreviewAccess.get(selected);
        if (selected !== session.room || !access) return;
        const screenPeer = identity => {
            if (selected.state !== "connected" || !targets.screenPreviews.has(identity) ||
                !/^[1-9][0-9]{0,9}$/.test(identity)) return;
            const participant = selected.remoteParticipants.get(identity);
            if (/^PA_[A-Za-z0-9_-]{1,84}$/.test(participant?.sid) &&
                participant.getTrackPublication(access.sdk.Track.Source.ScreenShare))
                return participant.sid;
        };
        for (const preview of joinedScreenPreviews.values()) {
            if (preview.control === selected && screenPeer(preview.identity) !== preview.peer)
                stopJoinedScreenPreview(preview);
        }
        for (const identity of targets.screenPreviews) {
            const peer = screenPeer(identity);
            if (!peer || joinedScreenPreviews.has(identity)) continue;
            const preview = { identity, peer, control: selected, sinkId: `preview:${participantKey(identity)}` };
            const current = () => selected === session.room && joinedScreenPreviews.get(identity) === preview;
            const stop = () => stopJoinedScreenPreview(preview);
            joinedScreenPreviews.set(identity, preview);
            renewPreviewRequests(preview, current, stop);
            void connectPreviewVideo(preview, access.sdk, access.previewToken(),
                `/channel-preview/${identity}/${peer}`, current, stop).catch(stop);
        }
    }

    function stopScreenPreviewPublisher(selected) {
        const publisher = screenPreviewPublisher;
        if (!publisher || publisher.selected !== selected) return;
        screenPreviewPublisher = null;
        clearTimeout(publisher.expiry);
        publisher.capture?.stop();
        void publisher.video?.dispose().catch(() => {});
    }

    function captureScreenThumbnail(source, { width, height, fps }) {
        // Applying constraints to a display-track clone can throttle its shared capturer in Chromium.
        const canvas = document.createElement("canvas");
        const painter = canvas.getContext("2d", { alpha: false });
        if (!painter) throw new Error("Screen thumbnail canvas is unavailable");
        const input = document.createElement("video");
        input.muted = true;
        input.playsInline = true;
        input.style.cssText = "width:1px;height:1px";
        function fit(inputWidth, inputHeight) {
            const scale = Math.min(1, width / inputWidth, height / inputHeight);
            const nextWidth = Math.max(1, Math.floor(inputWidth * scale));
            const nextHeight = Math.max(1, Math.floor(inputHeight * scale));
            if (canvas.width !== nextWidth) canvas.width = nextWidth;
            if (canvas.height !== nextHeight) canvas.height = nextHeight;
        }
        const settings = source.getSettings();
        fit(settings.width || width, settings.height || height);
        const [track] = canvas.captureStream(fps).getVideoTracks();
        if (!targets.videoHost.isConnected) document.body.append(targets.videoHost);
        targets.videoHost.append(input);
        input.srcObject = new MediaStream([source]);
        function draw() {
            if (input.readyState < 2 || !input.videoWidth || !input.videoHeight) return;
            fit(input.videoWidth, input.videoHeight);
            painter.drawImage(input, 0, 0, canvas.width, canvas.height);
        }
        const timer = setInterval(draw, Math.ceil(1000 / fps));
        return {
            track,
            ready: input.play().then(draw),
            async snapshot() {
                if (!input.srcObject || input.readyState < 2 || !input.videoWidth || !input.videoHeight) return;
                const image = document.createElement("canvas");
                const scale = Math.min(1, 384 / input.videoWidth, 216 / input.videoHeight);
                image.width = Math.max(1, Math.floor(input.videoWidth * scale));
                image.height = Math.max(1, Math.floor(input.videoHeight * scale));
                image.getContext("2d", { alpha: false }).drawImage(input, 0, 0, image.width, image.height);
                const blob = await new Promise(resolve => image.toBlob(resolve, "image/jpeg", 0.75));
                if (blob?.type === "image/jpeg") return new Uint8Array(await blob.arrayBuffer());
            },
            stop() {
                clearInterval(timer);
                track.stop();
                input.srcObject = null;
                input.remove();
            },
        };
    }

    async function publishScreenPreview(publisher, sdk, previewToken, limits) {
        const current = () => publisher === screenPreviewPublisher && publisher.selected === session.room;
        const stop = () => {
            if (current()) stopScreenPreviewPublisher(publisher.selected);
        };
        try {
            const video = publisher.video = createPreviewRoom(sdk);
            video.on(sdk.RoomEvent.Disconnected, stop);
            const capture = publisher.capture = captureScreenThumbnail(publisher.source, limits);
            // The first JPEG can travel over the existing room while the VP8 publisher joins.
            await Promise.all([capture.ready, video.connect(liveKitSignalUrl("/preview-source/screen"), previewToken(), {
                autoSubscribe: false, maxRetries: 0,
            })]);
            if (!current()) return;
            await video.localParticipant.publishTrack(capture.track, {
                source: sdk.Track.Source.Camera, videoCodec: "vp8", backupCodec: false, simulcast: false,
                videoEncoding: { ...sdk.VideoPresets.h540.encoding, maxFramerate: limits.fps },
            });
        } catch { stop(); }
    }

    function bindScreenPreviewPublisher(selected, sdk, previewToken, limits) {
        function screenSource() {
            const track = selected.localParticipant.getTrackPublication(sdk.Track.Source.ScreenShare)?.videoTrack;
            if (track?.mediaStreamTrack.readyState === "live" && !track.isMuted) return track.mediaStreamTrack;
        }

        async function sendFirstImage(publisher, identity, viewer) {
            const current = () => publisher === screenPreviewPublisher && session.room === selected &&
                selected.state === "connected" && publisher.source === screenSource() &&
                publisher.viewers.get(identity) === viewer && viewer.expiry > performance.now();
            await publisher.capture.ready;
            if (!current()) return;
            const jpeg = await publisher.capture.snapshot();
            if (!jpeg) return;
            for (const chunk of previewChunks(jpeg, ++nextImageId)) {
                if (!current()) return;
                await selected.localParticipant.publishData(chunk, {
                    topic: previewImageTopic, reliable: true, destinationIdentities: [identity],
                });
            }
        }

        function updateDemand(publisher) {
            clearTimeout(publisher.expiry);
            const now = performance.now();
            let expiry = Infinity;
            for (const [identity, viewer] of publisher.viewers) {
                if (viewer.expiry <= now) publisher.viewers.delete(identity);
                else expiry = Math.min(expiry, viewer.expiry);
            }
            if (publisher.viewers.size === 0) {
                stopScreenPreviewPublisher(selected);
                return;
            }
            publisher.expiry = setTimeout(() => {
                if (screenPreviewPublisher === publisher) updateDemand(publisher);
            }, Math.ceil(expiry - now));
        }
        selected.on(sdk.RoomEvent.ParticipantDisconnected, participant => {
            const publisher = screenPreviewPublisher;
            if (publisher?.selected === selected && publisher.viewers.get(participant.identity)?.sid === participant.sid &&
                publisher.viewers.delete(participant.identity))
                updateDemand(publisher);
        });
        selected.on(sdk.RoomEvent.DataReceived, (payload, participant, _kind, topic, _encryption, identity) => {
            if (selected !== session.room || selected.state !== "connected" || topic !== previewRequestTopic ||
                payload.length !== 1 || (payload[0] !== 0 && payload[0] !== 1) || !identity) return;
            // Hidden participants are absent from Room.remoteParticipants. LiveKit supplies their identity on the packet.
            const detached = identity.startsWith("preview:");
            if (detached) {
                const prefix = `preview:${selected.localParticipant.sid}:`;
                if (!identity.startsWith(prefix) || !/^[0-9a-f]{32}$/.test(identity.slice(prefix.length))) return;
                if (participant && selected.remoteParticipants.get(identity) !== participant) return;
            } else if (!participant || selected.remoteParticipants.get(identity) !== participant) return;
            let publisher = screenPreviewPublisher;
            if (payload[0] === 0) {
                if (publisher?.selected === selected && publisher.viewers.delete(identity)) updateDemand(publisher);
                return;
            }
            const source = screenSource();
            if (!source) return;
            if (!publisher || publisher.selected !== selected || publisher.source !== source) {
                if (publisher) stopScreenPreviewPublisher(publisher.selected);
                publisher = { selected, source, viewers: new Map() };
                screenPreviewPublisher = publisher;
                void publishScreenPreview(publisher, sdk, previewToken, limits);
                if (publisher !== screenPreviewPublisher) return;
            }
            const now = performance.now();
            const previous = publisher.viewers.get(identity);
            if (previous && previous.expiry > now && previous.sid === participant?.sid) {
                previous.expiry = now + limits.leaseMs;
            } else {
                const viewer = { sid: participant?.sid, expiry: now + limits.leaseMs };
                publisher.viewers.set(identity, viewer);
                if (detached) void sendFirstImage(publisher, identity, viewer).catch(() => {});
            }
            updateDemand(publisher);
        });
    }

    async function disposePreviewControl(preview) {
        if (preview.renewal) {
            let deadline;
            try {
                await Promise.race([requestPreviewVideo(preview, false),
                    new Promise(resolve => { deadline = setTimeout(resolve, previewStopTimeoutMs); })]);
            } catch {} finally { clearTimeout(deadline); }
        }
        await preview.control?.dispose();
    }

    function stopDetachedScreenPreview(handle, preview = detachedScreenPreviews.get(handle)) {
        if (!preview || detachedScreenPreviews.get(handle) !== preview) return;
        detachedScreenPreviews.delete(handle);
        discardPreviewFrame(preview);
        preview.onImage = null;
        closePreviewVideo(preview);
        void disposePreviewControl(preview).catch(() => {});
    }

    function receiveFirstImage(preview, sdk, publisher, screen, current) {
        const { control, identity, peer } = preview;
        const waiting = () => current() && preview.onImage && control.state === "connected" &&
            control.remoteParticipants.get(identity) === publisher && publisher.sid === peer &&
            publisher.getTrackPublication(sdk.Track.Source.ScreenShare) === screen &&
            !(preview.element?.readyState >= 2);
        control.on(sdk.RoomEvent.DataReceived, (payload, sender, kind, topic, _encryption, senderIdentity) => {
            if (topic !== previewImageTopic || kind !== (sdk.DataPacket_Kind?.RELIABLE ?? 0) ||
                sender !== publisher || sender.identity !== identity || (senderIdentity && senderIdentity !== identity) ||
                preview.imageReceived || !waiting()) return;
            const jpeg = receivePreviewChunk(preview, payload, value => {
                void acknowledgePreview(value).catch(() => {});
            });
            if (!jpeg) return;
            preview.imageReceived = true;
            void createImageBitmap(jpeg).then(image => {
                try {
                    if (waiting() && image.width <= 960 && image.height <= 540) {
                        preview.onImage(image);
                        preview.onImage = null;
                    }
                } finally { image.close(); }
            }).catch(() => {});
        });
    }

    async function startDetachedScreenPreview(handle, { identity, peer, token }, onImage) {
        stopDetachedScreenPreview(handle);
        const preview = { identity, peer, sinkId: `preview:${peer}`, onImage, newestFrameId: 0n, finishedFrameId: 0n };
        detachedScreenPreviews.set(handle, preview);
        const current = () => detachedScreenPreviews.get(handle) === preview;
        const stop = () => {
            if (!current()) return;
            stopDetachedScreenPreview(handle, preview);
            onImage?.(null);
        };
        try {
            const sdk = await loadSdk();
            if (!current()) return;
            const events = sdk.RoomEvent;
            const { ScreenShare } = sdk.Track.Source;
            const control = preview.control = createPreviewRoom(sdk);
            const targetPeer = participant => participant?.identity === identity && participant.sid === peer;
            control.on(events.Disconnected, stop);
            control.on(events.ParticipantDisconnected, participant => {
                if (targetPeer(participant)) stop();
            });
            control.on(events.TrackUnpublished, (publication, participant) => {
                if (publication.source === ScreenShare && targetPeer(participant)) stop();
            });
            await control.connect(liveKitSignalUrl(), token, { autoSubscribe: false, maxRetries: 0 });
            if (!current()) return;
            const publisher = control.remoteParticipants.get(identity);
            const screen = publisher?.getTrackPublication(ScreenShare);
            if (!targetPeer(publisher) || !screen) {
                stop();
                return;
            }
            if (onImage && typeof createImageBitmap === "function")
                receiveFirstImage(preview, sdk, publisher, screen, current);
            renewPreviewRequests(preview, current, stop);
            await connectPreviewVideo(preview, sdk, token, "/preview-video", current, stop);
        } catch { stop(); }
    }

    return {
        ...createActivityPreviews(session),
        detachedScreenPreviews, stopDetachedScreenPreview, stopJoinedScreenPreviews,
        stopScreenPreviewPublisher, roomPreviewAccess, bindScreenPreviewPublisher,
        reconcileJoinedScreenPreviews, joinedScreenPreviews,
        startDetachedScreenPreview,
    };
}
