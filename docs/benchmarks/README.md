# Client Performance Baselines

Reproducible Release (`-O3 -DNDEBUG`) baselines recorded across three x86_64 Linux CPUs using identical binaries and 3 full suite repetitions per device (median across runs to reject outliers; each binary internally runs 5 to 7 rounds).

## Hardware Profiles

| Profile | CPU | Cores / Threads | RAM | Baseline File |
| --- | --- | ---: | ---: | --- |
| `ryzen9-7900x-zen4` | AMD Ryzen 9 7900X (Zen 4, AVX-512-VNNI) | 12c / 24t | 61 GiB | [ryzen9-7900x-zen4-linux.json](baselines/ryzen9-7900x-zen4-linux.json) |
| `ryzen9-5950x-zen3` | AMD Ryzen 9 5950X (Zen 3, AVX2) | 16c / 32t | 125 GiB | [ryzen9-5950x-zen3-linux.json](baselines/ryzen9-5950x-zen3-linux.json) |
| `ryzen5-5600h-zen3m` | AMD Ryzen 5 5600H (Zen 3 mobile, AVX2) | 6c / 12t | 15 GiB | [ryzen5-5600h-zen3m-linux.json](baselines/ryzen5-5600h-zen3m-linux.json) |

## Measured Improvements (2026-12-27, Before -> After)

| Metric | Ryzen 9 7900X (Zen 4) | Ryzen 9 5950X (Zen 3) | Ryzen 5 5600H (Mobile) | Bytes/iter B -> A |
| --- | --- | --- | --- | --- |
| `storage.encrypted_cache.read_50_hits_in_500` | 39.78 ms -> 0.99 ms (-98%) | 61.77 ms -> 1.63 ms (-97%) | 103.89 ms -> 1.47 ms (-99%) | 3257 MB -> 2.9 MB |
| `storage.encrypted_cache.read_50_misses_in_500` | 38.37 ms -> 0.72 ms (-98%) | 52.36 ms -> 0.95 ms (-98%) | 93.54 ms -> 1.04 ms (-99%) | 56.3 MB -> 480 KB |
| `storage.encrypted_cache.write_25_in_500` | 20.32 ms -> 1.14 ms (-94%) | 28.92 ms -> 2.05 ms (-93%) | 49.64 ms -> 1.94 ms (-96%) | 28.8 MB -> 777 KB |
| `client_data.chat.to_html_plain_500msgs` | 3.86 ms -> 0.47 ms (-88%) | 5.01 ms -> 0.68 ms (-86%) | 8.91 ms -> 0.81 ms (-91%) | 80 KB -> 80 KB |
| `client_data.chat.to_html_mentions_emoji_500msgs` | 6.77 ms -> 1.11 ms (-84%) | 9.81 ms -> 1.70 ms (-83%) | 18.85 ms -> 1.95 ms (-90%) | 468 KB -> 468 KB |
| `client_data.roster.directory_members_refresh_1000` | 6.19 ms -> 2.11 ms (-66%) | 12.10 ms -> 3.81 ms (-69%) | 15.58 ms -> 3.35 ms (-78%) | 6.7 MB -> 2.7 MB |
| `client_data.timeline.cold_300msgs_60att` | 4.96 ms -> 3.46 ms (-30%) | 7.95 ms -> 5.59 ms (-30%) | 11.94 ms -> 5.13 ms (-57%) | 4.6 MB -> 4.2 MB |
| `client_data.timeline.incremental_1msg_in_300` | 405 us -> 247 us (-39%) | 597 us -> 331 us (-45%) | 940 us -> 345 us (-63%) | 680 KB -> 108 KB |
| `client_data.feed.chat_feed_refresh_100` | 260 us -> 221 us (-15%) | 364 us -> 302 us (-17%) | 632 us -> 354 us (-44%) | 331 KB -> 329 KB |
| `video_app.CameraEffects.gpuPreview Blur NV12 1080p` | 4.80 ms -> 3.64 ms (-24%) | 7.21 ms -> 7.07 ms (-2%) | 12.24 ms -> 8.19 ms (-33%) | 528 B -> 528 B |
| `video_app.CameraEffects.e2e Blur NV12 1080p` | 5.77 ms -> 4.67 ms (-19%) | 8.44 ms -> 8.79 ms (+4%) | 14.75 ms -> 9.77 ms (-34%) | 560 B -> 560 B |
| `video_core.HybridRtp.decode_delta_ui 1440p60` | 2.41 ms -> 2.12 ms (-12%) | 4.61 ms -> 3.46 ms (-25%) | 6.14 ms -> 4.36 ms (-29%) | 14.1 MB -> 1 KB |
| `startup.app_ctor_ms` (offscreen, no CEF) | 428.2 ms -> 30.2 ms (-93%) | 116.8 ms -> 31 ms* | 352.1 ms -> 31.1 ms (-91%) | 0 B |
| `startup.total_ms` (offscreen, no CEF) | 615.7 ms -> 226.0 ms (-63%) | 323.5 ms -> 319.8 ms (-1%) | 662.6 ms -> 234.8 ms (-65%) | 284 MB -> 132 MB RSS |

## Running and Comparing

```sh
# Build all benchmark targets in Release
cmake --build --preset core-tests --target benchmark_video_core bench_audio_dsp
cmake --build --preset client-tests --target benchmark_client_data benchmark_storage benchmark_spaces benchmark_video_app driscord_client

# Run 3 repetitions when CPU is idle and save results
python3 scripts/run_benchmarks.py --runs 3 --max-cpu-busy 20 --label my-cpu --out /tmp/after.json

# Compare against a saved baseline
python3 scripts/compare_benchmarks.py docs/benchmarks/baselines/ryzen9-7900x-zen4-linux.json /tmp/after.json
```
