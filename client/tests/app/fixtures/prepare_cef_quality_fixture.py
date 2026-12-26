"""Prepare the optional external CEF quality smoke fixture using FFmpeg.

This helper is an opt-in external integration fixture. It requires the
YouTube activity player assets from a separate server/apps checkout, passed
via --youtube-assets or DRISCORD_YOUTUBE_ASSETS.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--ffmpeg', required=True)
parser.add_argument('--output', required=True, type=Path)
parser.add_argument(
    '--youtube-assets',
    type=Path,
    default=Path(os.environ['DRISCORD_YOUTUBE_ASSETS']) if 'DRISCORD_YOUTUBE_ASSETS' in os.environ else None,
    help='Path to external YouTube activity assets directory (or set DRISCORD_YOUTUBE_ASSETS)',
)
args = parser.parse_args()
if args.youtube_assets is None or not args.youtube_assets.is_dir():
    raise SystemExit(
        'This optional external integration fixture requires --youtube-assets '
        '(or DRISCORD_YOUTUBE_ASSETS) pointing to a YouTube activity assets directory.'
    )
assets = args.youtube_assets.resolve()
out = args.output.resolve()
out.mkdir(parents=True, exist_ok=True)
for name, size in [('high', '256x144'), ('low', '128x72')]:
    path = out / (name + '.webm')
    subprocess.run([args.ffmpeg, '-hide_banner', '-loglevel', 'error', '-y',
                    '-f', 'lavfi', '-i', f'testsrc2=size={size}:rate=30',
                    '-t', '8', '-an', '-c:v', 'libvpx-vp9', '-g', '30',
                    '-cpu-used', '8', '-b:v', '300k', '-cluster_time_limit', '1000', str(path)], check=True, timeout=30)
shutil.copy2(assets / 'vendor/shaka-player.compiled.js', out / 'shaka.js')
for path in ('quality_switch.mjs', 'media_player.mjs', 'quality.mjs', 'i18n.mjs',
             'locales/en.json', 'locales/ru.json'):
    target = out / path
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(assets / path, target)
subprocess.run([args.ffmpeg, '-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi',
                '-i', 'sine=frequency=440:sample_rate=48000', '-t', '8', '-vn',
                '-c:a', 'libopus', '-b:a', '64k', str(out / 'audio.webm')], check=True, timeout=30)
shutil.copy2(Path(__file__).with_name('cef_quality_handoff.mjs'), out / 'handoff.mjs')
representations = []

def element(data, offset):
    def vint(at, keep_marker=False):
        width = 1
        while not data[at] & (0x80 >> (width - 1)):
            width += 1
        value = int.from_bytes(data[at:at + width], 'big')
        return value if keep_marker else value & ((1 << (7 * width)) - 1), width
    kind, size_id = vint(offset, True)
    size, size_length = vint(offset + size_id)
    body = offset + size_id + size_length
    return kind, body, min(len(data), body + size)

def clusters(data):
    at = 0
    while at < len(data):
        kind, body, end = element(data, at)
        if kind == 0x18538067:  # Segment
            at = body
        elif kind == 0x1f43b675:  # Cluster; FFmpeg starts each at a keyframe.
            child = body
            while child < end:
                child_kind, child_body, child_end = element(data, child)
                if child_kind == 0xe7:
                    yield at, end, int.from_bytes(data[child_body:child_end], 'big')
                    break
                child = child_end
            at = end
        else:
            at = end

for name, width, height, bandwidth in [('high', 256, 144, 300000), ('low', 128, 72, 100000)]:
    data = (out / (name + '.webm')).read_bytes()
    groups = list(clusters(data))
    if len(groups) != 8 or [g[2] for g in groups] != list(range(0, 8000, 1000)):
        raise RuntimeError('Generated WebM fixture must have eight aligned keyframe clusters')
    start = groups[0][0]
    uri = '/media/stream/fixture/video-' + name
    timeline = ''.join(f'<S t="{time}" d="1000"/>' for _, _, time in groups)
    segments = ''.join(f'<SegmentURL media="{uri}" mediaRange="{begin}-{end - 1}"/>' for begin, end, _ in groups)
    representations.append(
        f'<Representation id="{name}" bandwidth="{bandwidth}" codecs="vp9" width="{width}" height="{height}">'
        f'<BaseURL>{uri}</BaseURL><SegmentList timescale="1000"><Initialization range="0-{start - 1}"/>'
        f'<SegmentTimeline>{timeline}</SegmentTimeline>{segments}'
        '</SegmentList></Representation>')
(out / 'ladder.mpd').write_text(
    '<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" '
    'profiles="urn:mpeg:dash:profile:webm-on-demand:2012" mediaPresentationDuration="PT8S" minBufferTime="PT0.2S">'
    '<Period id="0" start="PT0S"><AdaptationSet contentType="video" mimeType="video/webm">'
    + ''.join(representations) + '</AdaptationSet></Period></MPD>', encoding='utf-8')
data = (out / 'audio.webm').read_bytes()
start = data.find(bytes.fromhex('1f43b675'))
end = data.rfind(bytes.fromhex('1c53bb6b'))
if not 0 < start < end < len(data):
    raise RuntimeError('Generated audio fixture has no usable Cluster/Cues boundaries')
uri = '/media/stream/fixture/audio'
(out / 'audio.mpd').write_text(
    '<MPD xmlns="urn:mpeg:dash:schema:mpd:2011" type="static" '
    'profiles="urn:mpeg:dash:profile:webm-on-demand:2012" mediaPresentationDuration="PT8S" minBufferTime="PT0.2S">'
    '<Period id="0" start="PT0S"><AdaptationSet contentType="audio" mimeType="audio/webm">'
    '<Representation id="audio" bandwidth="64000" codecs="opus" audioSamplingRate="48000">'
    f'<BaseURL>{uri}</BaseURL><SegmentList timescale="1"><Initialization range="0-{start - 1}"/>'
    f'<SegmentTimeline><S t="0" d="8"/></SegmentTimeline><SegmentURL media="{uri}" mediaRange="{start}-{end - 1}"/>'
    '</SegmentList></Representation></AdaptationSet></Period></MPD>', encoding='utf-8')
print('Prepared VP9 resolutions, independent Opus and exact-range DASH fixture:', out)
