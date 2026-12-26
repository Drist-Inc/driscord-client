import { applyScreenEncoding, screenCodecs, screenEncoderOptions, shareScreenBudget } from "./screen-codecs.js";

export function createScreenSharing(session, audioIO) {
    let screenOperation = 0;
    const screenUpdates = new WeakMap();
    const screenBudgets = new WeakMap();
    const screenBitrateTransports = new WeakMap();
    let staticScreenBitrate = true;
    const screenAudioBitrates = new WeakMap();
    const screenAudioUpdates = new WeakMap();
    const screenPublisherCodecs = new WeakMap();
    const webScreenMaxFps = 60;
    const screenDegradationPreference = "maintain-resolution";

    function screenBitrateFloor(selected, publisher) {
        const budget = screenBudgets.get(selected);
        if (!staticScreenBitrate || selected !== session.room || budget?.track.readyState !== "live" ||
            selected.localParticipant.getTrackPublication("microphone") || audioIO.isCapturingMicrophone(selected))
            return 0;
        // The SDP hint affects the publisher connection, shared by screen and camera.
        const video = publisher.getTransceivers().filter(transceiver =>
            transceiver.sender.track?.kind === "video" && transceiver.direction !== "stopped");
        return video.length === 1 && video[0].sender.track === budget.track ? Math.floor(budget.encoding.maxBitrate / 1000) : 0;
    }

    function screenBitrateAnswer(description, mid, floor) {
        const sections = description.sdp.split(/\r?\nm=/);
        const index = sections.findIndex((section, index) =>
            index > 0 && section.startsWith("video ") && section.split(/\r?\n/).includes("a=mid:" + mid));
        if (index < 0) return description;
        const lines = sections[index].split(/\r?\n/);
        const payloads = new Set(lines.flatMap(line => {
            const match = /^a=rtpmap:(\d+) (?:H264|AV1)\/90000$/i.exec(line);
            return match ? [match[1]] : [];
        }));
        let changed = false;
        sections[index] = lines.map(line => {
            if (!payloads.has(/^a=fmtp:(\d+) /.exec(line)?.[1]) || line.includes("x-google-min-bitrate=")) return line;
            changed = true;
            return line + ";x-google-min-bitrate=" + floor;
        }).join("\r\n");
        return changed ? { type: description.type, sdp: sections.join("\r\nm=") } : description;
    }

    function screenBitrateTransport(selected) {
        const publisher = selected.engine?.pcManager?.publisher;
        if (!publisher || typeof publisher.setRemoteDescription !== "function" ||
            typeof publisher.getTransceivers !== "function") return;
        if (screenBitrateTransports.has(publisher)) return publisher;

        const policy = { applied: 0 };
        screenBitrateTransports.set(publisher, policy);
        const setDescription = publisher.setRemoteDescription;
        // Limit the Chromium SDP hint to this publisher's screen answer.
        publisher.setRemoteDescription = async function (description, offerId) {
            if (description.type !== "answer" || !description.sdp)
                return setDescription.call(this, description, offerId);
            const floor = screenBitrateFloor(selected, this);
            const mid = floor && this.getTransceivers().find(transceiver =>
                transceiver.sender.track === screenBudgets.get(selected)?.track)?.mid;
            const answer = mid ? screenBitrateAnswer(description, mid, floor) : description;
            const previous = this.getRemoteDescription()?.sdp;
            let accepted;
            try {
                accepted = await setDescription.call(this, answer, offerId);
            } catch (error) {
                if (answer === description || this.getRemoteDescription()?.sdp !== previous) throw error;
                accepted = await setDescription.call(this, description, offerId);
                if (accepted) policy.applied = 0;
                return accepted;
            }
            if (accepted) policy.applied = answer === description ? 0 : floor;
            return accepted;
        };
        return publisher;
    }

    function updateScreenBitrateMode(selected) {
        if (selected !== session.room || selected?.state !== "connected" || !screenBudgets.has(selected)) return;
        const publisher = screenBitrateTransport(selected);
        if (!publisher || screenBitrateTransports.get(publisher).applied === screenBitrateFloor(selected, publisher))
            return;
        void selected.engine.negotiate().catch(error => session.failed(error, selected));
    }

    function setScreenBitrateMode(useStatic) {
        if (staticScreenBitrate === useStatic) return;
        staticScreenBitrate = useStatic;
        updateScreenBitrateMode(session.room);
    }

    async function applyScreenDegradation(publication) {
        const track = publication?.videoTrack;
        if (!track?.sender) return;
        if (track.sender.getParameters().degradationPreference !== screenDegradationPreference)
            await track.setDegradationPreference(screenDegradationPreference);
        if (publication.options) publication.options.degradationPreference = screenDegradationPreference;
    }

    async function updateScreenShare(selected, request, options, encoding) {
        const participant = selected.localParticipant;
        const publication = participant.getTrackPublication("screen_share");
        const track = publication?.videoTrack;
        if (!track || !track.sender || !(options.width > 0 && options.height > 0 && options.fps > 0))
            throw new Error("The shared screen cannot be updated");

        const video = track.mediaStreamTrack;
        const stillPublished = () => selected === session.room && video.readyState === "live" &&
            participant.getTrackPublication("screen_share") === publication && publication.videoTrack === track;
        const currentRequest = () => request === screenOperation && selected === session.room;
        const update = Promise.resolve(screenUpdates.get(track)).catch(() => {}).then(async () => {
            if (!currentRequest()) return;
            if (!stillPublished()) throw new Error("The shared screen has stopped");
            const fps = encoding.maxFramerate;
            const previous = video.getConstraints();
            await video.applyConstraints({
                ...previous,
                width: { ideal: options.width, max: options.width },
                height: { ideal: options.height, max: options.height },
                frameRate: { ideal: fps, max: fps },
            });
            let committed = false;
            try {
                if (!currentRequest()) return;
                if (!stillPublished()) throw new Error("The shared screen has stopped");
                await applyScreenEncoding(track, encoding);
                committed = true;
                if (!stillPublished()) throw new Error("The shared screen has stopped");
                video.contentHint = "detail";
                for (const profile of [publication.options?.screenShareEncoding, publication.options?.backupCodec?.encoding,
                    screenBudgets.get(selected)?.encoding]) {
                    if (profile) Object.assign(profile, encoding);
                }
                updateScreenBitrateMode(selected);
                await applyScreenDegradation(publication);
            } finally {
                // Keep the previous capture profile if the active sender could not adopt the new one.
                if (!committed && stillPublished())
                    await video.applyConstraints(previous).catch(() => console.warn("Could not restore the shared screen constraints"));
            }
        });
        screenUpdates.set(track, update);
        try {
            await update;
        } finally {
            if (screenUpdates.get(track) === update) screenUpdates.delete(track);
        }
    }

    function preferScreenH264Baseline(selected, stream, baseline) {
        const track = stream.find(item => item.kind === "video")?.mediaStreamTrack;
        const manager = selected.engine?.pcManager;
        if (!track || typeof manager?.addPublisherTransceiver !== "function") return;
        const codecs = globalThis.RTCRtpSender?.getCapabilities?.("video")?.codecs ?? [];
        let screens = screenPublisherCodecs.get(manager);
        if (!screens) {
            screens = new WeakMap();
            const add = manager.addPublisherTransceiver;
            // LiveKit 2.26 creates the publisher transceiver before negotiating.
            // Scope the preference to this screen track and this room's publisher.
            manager.addPublisherTransceiver = function (mediaTrack, init) {
                const transceiver = add.call(this, mediaTrack, init);
                const preferred = screens.get(mediaTrack);
                if (preferred) {
                    try {
                        transceiver.setCodecPreferences(preferred);
                    } catch {
                        console.debug("Could not prefer the screen H.264 profile");
                    }
                }
                return transceiver;
            };
            screenPublisherCodecs.set(manager, screens);
        }
        screens.set(track, [baseline, ...codecs.filter(codec => codec.mimeType.toLowerCase() === "video/rtx")]);
    }

    async function applyScreenAudioBitrate(selected) {
        const participant = selected.localParticipant;
        const publication = participant.getTrackPublication("screen_share_audio");
        const track = publication?.audioTrack;
        const sender = track?.sender;
        if (!sender || !screenAudioBitrates.has(selected)) return;
        const current = () => selected === session.room && track.sender === sender &&
            track.mediaStreamTrack.readyState === "live" &&
            participant.getTrackPublication("screen_share_audio") === publication;
        const update = Promise.resolve(screenAudioUpdates.get(sender)).catch(() => {}).then(async () => {
            if (!current()) return;
            const bitrate = screenAudioBitrates.get(selected);
            const parameters = sender.getParameters();
            try {
                if (parameters.encodings?.some(encoding => encoding.maxBitrate !== bitrate)) {
                    for (const encoding of parameters.encodings)
                        encoding.maxBitrate = bitrate;
                    await sender.setParameters(parameters);
                }
            } catch (error) {
                if (current()) throw error;
                return;
            }
            // LiveKit reuses the saved options when it republishes on reconnect.
            if (current() && publication.options)
                publication.options.audioPreset = { ...publication.options.audioPreset, maxBitrate: bitrate };
        });
        screenAudioUpdates.set(sender, update);
        try {
            await update;
        } finally {
            if (screenAudioUpdates.get(sender) === update) screenAudioUpdates.delete(sender);
        }
    }

    function setScreenAudioBitrate(bitrate) {
        const selected = session.room;
        if (!selected || !Number.isSafeInteger(bitrate) || bitrate <= 0) return;
        screenAudioBitrates.set(selected, bitrate);
        return applyScreenAudioBitrate(selected);
    }

    async function setScreenShareEnabled(enabled, options = {}) {
        const selected = enabled ? session.connectedRoom() : session.room;
        if (!selected) return session.snapshot();
        const request = ++screenOperation;
        session.clearError();
        let captured = [];
        try {
            if (!enabled) {
                screenBudgets.delete(selected);
                for (const source of ["screen_share", "screen_share_audio"]) {
                    const track = selected.localParticipant.getTrackPublication(source)?.track;
                    if (track) await selected.localParticipant.unpublishTrack(track, true);
                }
                session.changed();
                return session.snapshot();
            }
            const fps = options.fps > 0 ? Math.min(options.fps, webScreenMaxFps) : 30;
            const encoding = { maxBitrate: 5000000, maxFramerate: fps, scalabilityMode: "L1T1" };
            if (options.bitrate > 0) encoding.maxBitrate = options.bitrate;
            if (options.update) {
                await updateScreenShare(selected, request, options, encoding);
                if (request === screenOperation && selected === session.room) session.changed();
                return session.snapshot();
            }
            if (selected.localParticipant.isScreenShareEnabled) return session.snapshot();
            const bitrate = options.screenAudioBitrateBps;
            if (Number.isSafeInteger(bitrate) && bitrate > 0)
                screenAudioBitrates.set(selected, bitrate);
            const capture = {
                audio: options.audio === false ? false : {
                    channelCount: 2,
                    echoCancellation: false,
                    noiseSuppression: false,
                    autoGainControl: false,
                },
                contentHint: "detail",
                selfBrowserSurface: "exclude",
                systemAudio: "include",
            };
            if (options.width > 0 && options.height > 0) {
                capture.resolution = { width: options.width, height: options.height, frameRate: fps };
            }
            // Keep this call before any await so getDisplayMedia retains the button's user gesture.
            captured = await selected.localParticipant.createScreenTracks(capture);
            if (request !== screenOperation || selected !== session.room) {
                captured.forEach(track => track.stop());
                return session.snapshot();
            }
            const screen = captured.find(track => track.source === "screen_share");
            const video = screen?.mediaStreamTrack;
            if (video?.getSettings().frameRate > fps) {
                await video.applyConstraints({ ...video.getConstraints(), frameRate: { ideal: fps, max: fps } });
                if (request !== screenOperation || selected !== session.room) {
                    captured.forEach(track => track.stop());
                    return session.snapshot();
                }
            }
            const { publish: codecs, baseline } = await screenCodecs(window.LivekitClient,
                video?.getSettings() ?? options, encoding, options.codec);
            if (request !== screenOperation || selected !== session.room) {
                captured.forEach(track => track.stop());
                return session.snapshot();
            }
            if (baseline) preferScreenH264Baseline(selected, captured, baseline);
            if (video) {
                if (codecs.backupCodec) shareScreenBudget(screen, encoding);
                screenBudgets.set(selected, { track: video, encoding });
                screenBitrateTransport(selected);
            }
            const publishOptions = {
                ...codecs,
                simulcast: false,
                scalabilityMode: encoding.scalabilityMode,
                degradationPreference: screenDegradationPreference,
                screenShareEncoding: encoding,
            };
            const screenAudioBitrate = screenAudioBitrates.get(selected);
            const audioPublishOptions = {
                audioPreset: screenAudioBitrate ? { maxBitrate: screenAudioBitrate }
                    : window.LivekitClient.AudioPresets.musicHighQualityStereo,
                forceStereo: true,
                dtx: false,
                red: true,
            };
            await Promise.all(captured.map(track => selected.localParticipant.publishTrack(
                track, track.source === "screen_share_audio" ? audioPublishOptions : publishOptions)));
            if (request !== screenOperation || selected !== session.room) {
                await Promise.all(captured.map(track => selected.localParticipant.unpublishTrack(track, true)));
                captured.forEach(track => track.stop());
            } else if (video) {
                // LiveKit defaults SVC screens to motion during negotiation.
                video.contentHint = "detail";
            }
            session.changed();
            return session.snapshot();
        } catch (error) {
            await Promise.all(captured.map(track => selected.localParticipant.unpublishTrack(track, true).catch(() => {})));
            captured.forEach(track => track.stop());
            if (request !== screenOperation || selected !== session.room) return session.snapshot();
            session.diagnostics?.lifecycle("capture_failed", "screen", "out", undefined, selected);
            session.failed(error, selected);
            throw error;
        }
    }

    return {
        webScreenMaxFps, applyScreenAudioBitrate, updateScreenBitrateMode, screenBudgets,
        setScreenShareEnabled, setScreenAudioBitrate, setScreenBitrateMode, screenEncoderOptions,
    };
}
