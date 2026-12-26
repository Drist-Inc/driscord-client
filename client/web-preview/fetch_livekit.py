"""Fetch the pinned, bundled browser SDK without an npm installation."""

import argparse
import base64
import hashlib
import io
import os
import tarfile
import urllib.request
from pathlib import Path


VERSION = "2.26.0"
URL = f"https://registry.npmjs.org/livekit-client/-/livekit-client-{VERSION}.tgz"
SHA512 = "Zl10MCQtj7FIWOceszPMR8moW/D+j4b4l4wvp0BESxM3xaLv8GtPgK2XbRTLcGK5ffD82wQB7JQnfd6ujf5p3A=="
FILES = {
    "package/dist/livekit-client.umd.js": "livekit-client.umd.js",
    "package/LICENSE": "livekit-client.LICENSE",
}


def patch_room_cleanup(bundle):
    # LiveKit 2.26.0 keeps the cleanup controller in a FinalizationRegistry.
    # Explicit disposal can then keep the Room alive through the abort error's stack.
    registration = b"n.register(this,e)):t=this.handleDeviceChange"
    disposal = b"null===(t=this.cleanupController)||void 0===t||t.abort()}}))}get logContext()"
    changes = (
        (registration, b"n.register(this,e,this)):t=this.handleDeviceChange"),
        (disposal, b"this.constructor.cleanupRegistry?.unregister(this)," + disposal),
    )
    for original, fixed in changes:
        if bundle.count(original) != 1:
            raise ValueError(f"LiveKit {VERSION} does not match the Room cleanup patch")
        bundle = bundle.replace(original, fixed, 1)
    return bundle


def patch_screen_scalability_mode(bundle):
    # LiveKit 2.26.0 overwrites the explicit screen-share mode for SVC codecs.
    # Keep its default for callers that did not opt into a single layer.
    original = b'o.scalabilityMode="L1T3","contentHint"in r.mediaStreamTrack'
    fixed = b'o.scalabilityMode="L1T1"===o.scalabilityMode?"L1T1":"L1T3","contentHint"in r.mediaStreamTrack'
    if bundle.count(original) != 1:
        raise ValueError(f"LiveKit {VERSION} does not match the screen scalability mode patch")
    return bundle.replace(original, fixed, 1)


def ensure_sdk(directory):
    directory.mkdir(parents=True, exist_ok=True)
    archive_path = directory / f"livekit-client-{VERSION}.tgz"
    if archive_path.is_file():
        archive = archive_path.read_bytes()
    else:
        mirror = os.environ.get("CI_FETCH_URL", "").rstrip("/")
        url = f"{mirror}/{URL.removeprefix('https://')}" if mirror else URL
        with urllib.request.urlopen(url, timeout=60) as response:
            archive = response.read()
    digest = base64.b64encode(hashlib.sha512(archive).digest()).decode("ascii")
    if digest != SHA512:
        raise ValueError(f"LiveKit {VERSION} archive failed SHA-512 verification")
    with tarfile.open(fileobj=io.BytesIO(archive), mode="r:gz") as package:
        for member, filename in FILES.items():
            contents = package.extractfile(member).read()
            if filename == "livekit-client.umd.js":
                contents = patch_screen_scalability_mode(patch_room_cleanup(contents))
            (directory / filename).write_bytes(contents)
    archive_path.write_bytes(archive)
    return directory


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "directory",
        nargs="?",
        type=Path,
        default=Path(__file__).resolve().parents[2] / ".cache/browser-livekit",
    )
    print(ensure_sdk(parser.parse_args().directory).resolve())
