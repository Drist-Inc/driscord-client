"""Extract the standalone web bundle and smoke-test its Linux proxy on loopback."""

import hashlib
import http.client
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tarfile


def _extract_bundle(bundle: Path, destination: Path) -> None:
    if destination.exists():
        shutil.rmtree(destination)
    destination.mkdir(parents=True, exist_ok=True)
    with tarfile.open(bundle, "r:gz") as archive:
        members = archive.getmembers()
        for member in members:
            rel = PurePosixPath(member.name)
            if rel.is_absolute() or ".." in rel.parts:
                raise RuntimeError(f"bundle contains unsafe path: {member.name}")
            if not (member.isfile() or member.isdir()):
                raise RuntimeError(f"bundle contains unsupported entry type: {member.name}")
        archive.extractall(destination, members=members, filter="data")
    if not (destination / "runtime").is_dir() or not (destination / "web-preview").is_file():
        raise RuntimeError("bundle is missing expected runtime/ directory or web-preview binary")


def verify(bundle, destination):
    checksum = hashlib.sha256()
    with bundle.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            checksum.update(block)
    digest = checksum.hexdigest()
    _extract_bundle(bundle, destination)
    for encoded in (destination / "runtime").iterdir():
        if encoded.suffix in (".br", ".gz") and encoded.stat().st_mtime_ns < encoded.with_suffix("").stat().st_mtime_ns:
            raise RuntimeError(f"release would skip stale compressed asset {encoded.name}")
    with subprocess.Popen(
        [str(destination / "web-preview"), "-listen", "127.0.0.1:0", "-runtime", str(destination / "runtime")],
        stdout=subprocess.PIPE, text=True,
    ) as proxy:
        try:
            address = proxy.stdout.readline().strip()
            match = re.fullmatch(r"http://127\.0\.0\.1:(\d+)/", address)
            if not match:
                raise RuntimeError("bundled web proxy did not start on loopback")
            client = http.client.HTTPConnection("127.0.0.1", int(match[1]), timeout=10)
            try:
                client.request("GET", "/")
                response = client.getresponse()
                page = response.read()
                if (response.status != 200 or b"driscord_web.wasm" not in page or b"./app.js" not in page
                        or b"qtloader" in page or b"driscord_client." in page):
                    raise RuntimeError("release does not serve the standalone web entry point")
                client.request("GET", "/driscord_web.wasm", headers={"Accept-Encoding": "br"})
                response = client.getresponse()
                if (response.status != 200 or response.getheader("Content-Encoding") != "br"
                        or response.getheader("Content-Type") != "application/wasm"
                        or response.read() != (destination / "runtime/driscord_web.wasm.br").read_bytes()):
                    raise RuntimeError("release does not serve the packaged Brotli WASM core")
                client.request("GET", "/emoji-0.svg", headers={"Accept-Encoding": "br"})
                response = client.getresponse()
                if (response.status != 200 or response.getheader("Content-Encoding") != "br"
                        or response.getheader("Content-Type") != "image/svg+xml"
                        or response.read() != (destination / "runtime/emoji-0.svg.br").read_bytes()):
                    raise RuntimeError("release does not serve a packaged Brotli emoji sheet")
                for worker in ("media-worker.js", "audio-sensitivity-worklet.js"):
                    client.request("GET", "/" + worker, headers={"Accept-Encoding": "br"})
                    response = client.getresponse()
                    if (response.status != 200 or response.getheader("Content-Encoding") != "br"
                            or response.read() != (destination / "runtime" / (worker + ".br")).read_bytes()):
                        raise RuntimeError(f"release does not serve the packaged {worker}")
            finally:
                client.close()
        finally:
            proxy.terminate()
    print(f"Verified standalone browser release {bundle.name} (SHA-256 {digest})")


if __name__ == "__main__":
    verify(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
