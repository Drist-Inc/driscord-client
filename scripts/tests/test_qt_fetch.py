"""Pure-CMake Qt kit cache reuse, OCI supply fetch, release fallback, and validation."""
import hashlib
import http.server
import io
import json
import os
from pathlib import Path
import subprocess
import tarfile
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[2]
PIN = json.loads((ROOT / "third_party/qt.json").read_text(encoding="utf-8"))

REQUIRED_MODULES = (
    "Core",
    "Gui",
    "Network",
    "Qml",
    "Quick",
    "QuickControls2",
    "QuickDialogs2",
    "Svg",
    "Multimedia",
    "MultimediaPrivate",
    "WebSockets",
    "Test",
    "QuickTest",
)
TARGET_SENTINEL = {
    "linux": "lib/libQt6Core.so.6",
    "windows": "bin/Qt6Core.dll",
    "mac": "lib/QtCore.framework/QtCore",
    "android": "lib/libQt6Core_arm64-v8a.so",
}


def _run_qt_fetch(repo_root, target, env_overrides, *, env_file=None):
    env = dict(os.environ)
    env.update(env_overrides)
    cmd = [
        "cmake",
        f"-DDRISCORD_QT_REPO_ROOT={repo_root}",
        f"-DDRISCORD_QT_TARGET={target}",
    ]
    if env_file is not None:
        cmd.append(f"-DDRISCORD_QT_ENV_FILE={env_file}")
    cmd += ["-P", str(ROOT / "cmake/deps/QtFetch.cmake")]
    return subprocess.run(cmd, env=env, capture_output=True, text=True)


def _write_qt_fixture(kit_dir, *, target="linux", repository=PIN["repository"],
                      version=PIN["version"], revision=PIN["revision"],
                      build_type="Release", patches_sha256=None,
                      qconfig_text="CONFIG += release\n"):
    manifest = {
        "repository": repository,
        "target": target,
        "version": version,
        "revision": revision,
        "build_type": build_type,
    }
    if patches_sha256 is not None:
        manifest["patches_sha256"] = patches_sha256
    files = {
        "driscord-qt.json": json.dumps(manifest).encode("utf-8"),
        "mkspecs/qconfig.pri": qconfig_text.encode("utf-8"),
        "lib/cmake/Qt6Core/Qt6CoreTargets-release.cmake": b"# release targets\n",
        TARGET_SENTINEL[target]: b"qt-core-binary",
    }
    for module in REQUIRED_MODULES:
        files[f"lib/cmake/Qt6{module}/Qt6{module}Config.cmake"] = f"# Qt6{module}\n".encode("utf-8")
    for relative, data in files.items():
        path = kit_dir / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)


def _pack_qt_tarball(kit_dir):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
        tar.add(kit_dir, arcname="qt-kit")
    data = buf.getvalue()
    return data, hashlib.sha256(data).hexdigest()


class _FixtureServer:
    def __init__(self, routes):
        self.routes = routes
        self.requests = []
        server_self = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                server_self.requests.append((self.path, self.headers.get("Authorization")))
                payload = server_self.routes.get(self.path)
                if payload is None:
                    self.send_response(404)
                    self.end_headers()
                    return
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                self.wfile.write(payload)

            def log_message(self, format, *args):
                pass

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.httpd.server_address[1]
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, exc_type, exc, tb):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(timeout=5)


class QtFetchTest(unittest.TestCase):
    def test_qt_pin_schema_has_all_targets(self):
        self.assertRegex(PIN["repository"], r"^[0-9A-Za-z._-]+/[0-9A-Za-z._-]+$")
        self.assertRegex(PIN["release"], r"^[0-9A-Za-z._-]+$")
        self.assertRegex(PIN["revision"], r"^[a-f0-9]{40}$")
        self.assertTrue(PIN["version"])
        for target in ("linux", "windows", "mac", "android"):
            self.assertRegex(PIN["targets"][target]["sha256"], r"^[a-f0-9]{64}$", target)

    def test_cached_kit_validation_rejects_debug_missing_module_and_mismatch(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cache = root / "cache"
            sha = "a" * 64
            kit = cache / f"linux-{sha}"
            _write_qt_fixture(kit, target="linux", patches_sha256="b" * 64)
            pin = {
                "repository": PIN["repository"],
                "release": PIN["release"],
                "revision": PIN["revision"],
                "version": PIN["version"],
                "targets": {"linux": {"sha256": sha, "patches_sha256": "b" * 64}},
            }
            (root / "third_party").mkdir()
            (root / "third_party/qt.json").write_text(json.dumps(pin), encoding="utf-8")
            env_file = root / "qt.env"
            env = {
                "DRISCORD_QT_KIT_CACHE": str(cache),
                "DRISCORD_QT_KIT_REGISTRY": "",
                "CI_SUPPLY_URL": "",
                "DRISCORD_QT_RELEASE_BASE_URL": "",
            }
            res = _run_qt_fetch(root, "linux", env, env_file=env_file)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(env_file.read_text(encoding="utf-8").strip(), f"CMAKE_PREFIX_PATH={kit.resolve()}")

            # Debug feature in qconfig.pri must fail.
            (kit / "mkspecs/qconfig.pri").write_text("CONFIG += release debug\n", encoding="utf-8")
            res = _run_qt_fetch(root, "linux", env, env_file=env_file)
            self.assertNotEqual(res.returncode, 0)
            self.assertIn("debug configuration", res.stderr)

            # Restore qconfig.pri, remove required module config.
            (kit / "mkspecs/qconfig.pri").write_text("CONFIG += release\n", encoding="utf-8")
            (kit / "lib/cmake/Qt6QuickTest/Qt6QuickTestConfig.cmake").unlink()
            res = _run_qt_fetch(root, "linux", env, env_file=env_file)
            self.assertNotEqual(res.returncode, 0)
            self.assertIn("QuickTest", res.stderr)

    def test_fetch_from_oci_and_release_fallback_for_android_outputs_host_and_target(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cache = root / "cache"
            stage = root / "stage"
            _write_qt_fixture(stage / "linux", target="linux")
            _write_qt_fixture(stage / "android", target="android")
            linux_tar, linux_sha = _pack_qt_tarball(stage / "linux")
            android_tar, android_sha = _pack_qt_tarball(stage / "android")

            pin = {
                "repository": "Drist-Inc/qt",
                "release": "v6.11.3-test",
                "revision": PIN["revision"],
                "version": PIN["version"],
                "targets": {
                    "linux": {"sha256": linux_sha},
                    "android": {"sha256": android_sha},
                },
            }
            (root / "third_party").mkdir()
            (root / "third_party/qt.json").write_text(json.dumps(pin), encoding="utf-8")

            # Serve linux from OCI supply, and android only from release fallback (404 on OCI).
            routes = {
                f"/v2/supply/blobs/sha256:{linux_sha}": linux_tar,
                "/custom-org/qt/releases/download/v6.11.3-test/qt-kit-android.tar.gz": android_tar,
            }
            with _FixtureServer(routes) as srv:
                base = f"http://127.0.0.1:{srv.port}"
                env_file = root / "qt-android.env"
                env = {
                    "DRISCORD_QT_KIT_CACHE": str(cache),
                    "CI_SUPPLY_URL": f"{base}/v2/supply/blobs",
                    "DRISCORD_QT_KIT_REGISTRY": "",
                    "DRISCORD_QT_RELEASE_BASE_URL": base,
                    "DRISCORD_DEP_ORG": "custom-org",
                    "DRISCORD_QT_RELEASE_TOKEN": "secret-tok",
                }
                res = _run_qt_fetch(root, "android", env, env_file=env_file)
                self.assertEqual(res.returncode, 0, res.stderr)

                lines = env_file.read_text(encoding="utf-8").splitlines()
                self.assertEqual(
                    lines,
                    [
                        f"QT_HOST_PATH={(cache / f'linux-{linux_sha}').resolve()}",
                        f"DRISCORD_QT_ANDROID_ROOT={(cache / f'android-{android_sha}').resolve()}",
                    ],
                )
                release_reqs = [
                    auth for path, auth in srv.requests
                    if path.endswith("qt-kit-android.tar.gz")
                ]
                self.assertEqual(release_reqs, ["token secret-tok"])


if __name__ == "__main__":
    unittest.main()
