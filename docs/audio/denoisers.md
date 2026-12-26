# Noise suppressors

Noise suppression lives in `client/core/media/audio/denoisers/`:

```text
denoisers/
  mode.hpp/.cpp         persisted mode names and parsing
  denoiser.hpp          portable process/reset interface
  rnnoise/              RNNoise implementation of the common interface
  webrtc/               capture format adapter (`Stream`)
```

`Denoiser::process` accepts one mono 480-sample frame at 48 kHz in float-S16
amplitude units. It returns `std::expected<std::optional<float>, std::string>`:
the optional value is a speech probability (RNNoise supplies it), absence asks
the caller to use its normal VAD, and an error leaves input samples untouched.
`reset()` clears stream history. Neither interface exposes Qt, WebRTC types, or
RNNoise handles.

`webrtc/Stream` owns an independent RNNoise `Denoiser` per capture stream (calls
and the microphone test each get their own processing state) and handles the
capture boundary: mode transitions, reset, downmixing, resampling to/from 48 kHz,
and committing output to all channels only on success. Failures are logged once
through the existing logger while preserving the original input buffer.

RNNoise directly implements `Denoiser`. There are no generic model inheritance
hierarchies, factory layers, or forwarding adapters.

Standard WebRTC suppression is configured directly inside
`client/core/media/audio/microphone/processor.cpp` and executes inside the
existing APM. It must not run again as a second custom PCM processor. `Off` and
`WebRtc` therefore pass through `Stream` without custom denoising. Echo
cancellation, gain control, microphone metering, and the input gate retain their
existing owners.

The Qt noise-suppression selector lists Neural (RNNoise), Standard, and Off.
The RNNoise speech-probability slider remains specific to RNNoise. Persisted
mode names are `rnnoise`, `webrtc`, and `off`; unknown legacy values fall back
to the default denoiser.

To add another custom suppressor later, implement the `Denoiser` contract in its
own subdirectory, add its enum/name and selector metadata, and instantiate it in
`webrtc/Stream` for its mode.

`cmake/deps/Denoisers.cmake` builds the portable RNNoise implementation; the
WebRTC stream adapter is compiled in the existing WebRTC backend.

## Windows microphone meter at hardware mute

Driscord requests 48 kHz from WebRTC's Windows audio device module, which opens
the capture stream as 16-bit PCM. In a WASAPI probe with the microphone
physically muted, the same endpoint returned exact zeros in 32-bit float. The
16-bit stream contained `+1` and `−1` samples at about −96.7 dBFS RMS, with and
without WASAPI's automatic conversion flags. This is consistent with dither
from Windows' bit-depth conversion before the samples reach WebRTC.

Automatic gain control can lift this residual level, and echo cancellation can
change the reading when playback is active. The Audio settings meters display
levels below −85 dBFS as silence, or use the lower threshold when the user sets
manual input sensitivity below that floor. This is a display rule. Voice gating
and mic-test playback use the processed samples.
