#!/usr/bin/env python3
"""Prepare the pinned browser build tools on the Linux CI runner."""

import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tarfile
import tempfile
import urllib.error
import urllib.request


ROOT = Path(__file__).resolve().parents[1]
EMSCRIPTEN_VERSION = "4.0.7"
EMSCRIPTEN_URL = (
    "https://storage.googleapis.com/webassembly/emscripten-releases-builds/linux/"
    "ef4e9cedeac3332e4738087567552063f4f250d3/wasm-binaries.tar.xz"
)
EMSCRIPTEN_SHA256 = "60079078b1ecc4e96ab01c4189aceeff9049a1bb2544123295e9841b91a9410d"
BROTLI_URL = "https://deb.debian.org/debian/pool/main/b/brotli/brotli_1.0.9-2+b6_amd64.deb"
BROTLI_SHA256 = "ca15fdfb0a589c647159ee6dea4b0468a62998005555b3b56507291b70f61ae1"

# The Linux builder ships Node.js without npm. esbuild resolves the native
# executable from its matching platform package without any postinstall scripts.
ESBUILD_VERSION = "0.25.12"
JS_PACKAGES = (
    ("esbuild", ESBUILD_VERSION, "227584145829e5c4782734b3fb7b91b49c6aa12876d6cf070e6a3d9d4de543f9"),
    ("@esbuild/linux-x64", ESBUILD_VERSION, "f7efc127658a108dcda9d4210b01804ee8f5d6b3acbd6d63f20aa51d3b50bd5f"),
    ("typescript", "5.9.3", "10e108c9cf7d5f2879053dff18515fb405abf2ccef63eaaf017d9c571687a1d3"),
)


def download(url, destination, expected_sha256):
    if destination.is_file():
        digest = hashlib.sha256(destination.read_bytes()).hexdigest()
        if digest == expected_sha256:
            return destination
        destination.unlink()
    temporary = destination.with_suffix(destination.suffix + ".part")
    mirror = os.environ.get("CI_FETCH_URL", "").rstrip("/")
    urls = [f"{mirror}/{url.removeprefix('https://')}" if mirror else url]
    if mirror:
        urls.append(url)
    failures = []
    for source in urls:
        digest = hashlib.sha256()
        try:
            with urllib.request.urlopen(source, timeout=60) as response, temporary.open("wb") as output:
                while block := response.read(1024 * 1024):
                    digest.update(block)
                    output.write(block)
            if digest.hexdigest() != expected_sha256:
                failures.append(f"SHA256 mismatch for {source}")
                continue
            temporary.replace(destination)
            return destination
        except (OSError, urllib.error.URLError) as error:
            failures.append(f"{source}: {error}")
        finally:
            temporary.unlink(missing_ok=True)
    raise RuntimeError("Could not download verified file: " + "; ".join(failures))


def install_js_tools(cache, modules):
    if (platform.system(), platform.machine()) != ("Linux", "x86_64"):
        raise RuntimeError("The pinned web packages require the Linux x64 builder")
    for name, version, digest in JS_PACKAGES:
        filename = f"{Path(name).name}-{version}.tgz"
        url = f"https://registry.npmjs.org/{name}/-/{filename}"
        archive = download(url, cache / filename, digest)
        with tarfile.open(archive) as packed:
            for member in packed:
                if not member.isfile() or not member.name.startswith("package/"):
                    raise ValueError(f"Unexpected member in {filename}: {member.name}")
                member.name = member.name.removeprefix("package/")
                packed.extract(member, modules / name, filter="data")


def ensure_brotli(cache):
    executable = shutil.which("brotli")
    if executable:
        return Path(executable)
    if not shutil.which("dpkg-deb"):
        raise RuntimeError("Install brotli or dpkg-deb before packaging the web release")
    package = download(BROTLI_URL, cache / "brotli_1.0.9-2+b6_amd64.deb", BROTLI_SHA256)
    directory = cache / "brotli-1.0.9-2+b6"
    executable = directory / "usr/bin/brotli"
    if not executable.is_file():
        subprocess.run(["dpkg-deb", "--extract", str(package), str(directory)], check=True)
    return executable


def emscripten(cache):
    sdk = cache / f"emscripten-{EMSCRIPTEN_VERSION}-{EMSCRIPTEN_SHA256[:16]}"
    emscripten_root = sdk / "upstream/emscripten"
    if not (emscripten_root / "emcc").is_file():
        if sdk.exists():
            shutil.rmtree(sdk)
        archive = download(EMSCRIPTEN_URL, cache / f"emscripten-{EMSCRIPTEN_VERSION}-linux-x86_64.tar.xz",
                           EMSCRIPTEN_SHA256)
        with tempfile.TemporaryDirectory(dir=cache) as temporary:
            staging = Path(temporary)
            with tarfile.open(archive) as packed:
                packed.extractall(staging, filter="data")
            (staging / "install").rename(staging / "upstream")
            (staging / ".emscripten").write_text(
                "import os\n"
                "emsdk_path = os.environ['EMSDK']\n"
                "LLVM_ROOT = emsdk_path + '/upstream/bin'\n"
                "BINARYEN_ROOT = emsdk_path + '/upstream'\n"
                "EMSCRIPTEN_ROOT = emsdk_path + '/upstream/emscripten'\n"
                "NODE_JS = 'node'\n"
            )
            staging.rename(sdk)
    return sdk


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--js-only", action="store_true", help="Prepare browser tests without the Emscripten SDK")
    args = parser.parse_args()
    cache = Path(os.environ.get("DRISCORD_WEB_CACHE", ROOT / ".cache/web-release")).resolve()
    cache.mkdir(parents=True, exist_ok=True)
    if not shutil.which("node"):
        raise RuntimeError("The web toolchain requires Node.js")
    if not args.js_only and not shutil.which("ccache"):
        raise RuntimeError("The web build requires ccache")
    os.environ.update(CCACHE_BASEDIR=str(ROOT), CCACHE_NOHASHDIR="1")
    with (cache / ".toolchain.lock").open("w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        install_js_tools(cache, ROOT / ".cache/web-typescript/node_modules")
        if args.js_only:
            return
        brotli = ensure_brotli(cache)
        sdk = emscripten(cache)
    print(f"EMSDK={sdk}")
    print(f"EM_CONFIG={sdk / '.emscripten'}")
    print(f"EMSCRIPTEN_ROOT={sdk / 'upstream/emscripten'}")
    print(f"DRISCORD_BROTLI={brotli}")


if __name__ == "__main__":
    main()
