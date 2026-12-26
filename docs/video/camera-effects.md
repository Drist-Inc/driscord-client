# Camera background processing

Desktop and web link `dseg::dseg` from `Drist-Inc/dseg`. The library provides
two Qt-free C++23 components with no external ML runtime.

- `Segmenter` converts RGBA to fixed 256x144 RGB in `[-1, 1]` and executes
  PaddleSeg's Apache-2.0 **PP-HumanSegV2-Lite** model (`.dseg` v1, FP16 weights
  decoded portably once at load time, 114 fused ops, 9 static arena slots) using
  built-in SIMD kernels (x86_64 SSE2 + AVX2+FMA RTCD, ARM64 NEON, and WebAssembly
  SIMD128).
- `Compositor` refines the 256x144 probability matte with an O(N) edge-aware
  Guided Filter (luma guide, `r = 2`, `eps = 2e-4`) and motion-aware temporal
  EMA (damping small edge jitter while snapping immediately on large motion,
  resetting on camera reopen, device switch, rotation change, resolution change,
  mode change, or capture gap > 500 ms). Background blur uses 4-channel
  premultiplied normalized convolution (`blur(bg * w) / blur(w)`) so foreground
  colors do not bleed into the blurred halo, with smooth fallback on full-person
  frames. Replacement images use centered cover cropping. Output is opaque RGBA.

`CameraEffects` is the Qt I/O boundary. Model loading and bounded image decoding
run on the thread pool; `CameraController::closeCamera` increments the atomic
temporal generation so the converter thread resets EMA state safely. Preparation
publishes an immutable processor handle; the selected mode is off, blur, or
image, and preparation is off, loading, ready, or failed. Frames are dropped
while effects are unavailable (raw frames are never published silently).

[Dseg.cmake](../../cmake/deps/Dseg.cmake) pins the library and model SHA-256.
CMake verifies a local `DRISCORD_DSEG_MODEL_FILE` or looks under
`<DRISCORD_DEP_CACHE>/dseg/<sha256>/` (default cache root `.cache`). On a miss
it downloads the model from the pinned GitHub release, falling back to
`v0.1.0` only on HTTP 404. Set `DRISCORD_GIT_TOKEN` or `GITHUB_TOKEN` for private mirror builds.
Backend comparisons and speed gates run in the standalone dseg repository.
Driscord tests and benchmarks use automatic CPU dispatch.

Desktop embeds `portrait_pp_humansegv2_lite.dseg` and its Apache-2.0 license in
Qt resources with build-time SHA-256 verification and ships zero external ML
shared libraries. Web compiles the exact same C++23 `Segmenter` and `Compositor`
into standalone `driscord_camera_effects.wasm` (`-msimd128`), running inference,
Guided Filter, temporal EMA, and normalized-convolution blur inside the worker
before GPU `OffscreenCanvas` full-resolution compositing.
