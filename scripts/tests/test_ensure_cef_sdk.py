"""Pure-CMake CEF SDK cache reuse, pinned OCI blob fetch, archive fallback, and validation."""
import hashlib
import http.server
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[2]
PIN = json.loads((ROOT / "third_party/cef.json").read_text())


def _run_cef_fetch(repo_root, target, env_overrides, *, out_file=None):
    env = dict(os.environ)
    env.update(env_overrides)
    cmd = [
        "cmake",
        f"-DDRISCORD_CEF_REPO_ROOT={repo_root}",
        f"-DDRISCORD_CEF_TARGET={target}",
    ]
    if out_file is not None:
        cmd.append(f"-DDRISCORD_CEF_OUT_FILE={out_file}")
    cmd += ["-P", str(ROOT / "cmake/deps/CEFFetch.cmake")]
    return subprocess.run(cmd, env=env, capture_output=True, text=True)


def _write_cef_fixture(sdk_dir, *, version=PIN["version"], commit=PIN["commit"],
                       target="linux", lib_bytes=b"fixture-libcef-binary"):
    library = {
        "linux": "libcef.so",
        "windows": "libcef.dll",
        "mac": "Chromium Embedded Framework.framework/Chromium Embedded Framework",
    }[target]
    extra = {
        "linux": {
            "Release/chrome-sandbox": b"sandbox",
            "Release/v8_context_snapshot.bin": b"snapshot",
            "Resources/icudtl.dat": b"icu",
            "Resources/resources.pak": b"res",
            "Resources/chrome_100_percent.pak": b"pak100",
            "Resources/chrome_200_percent.pak": b"pak200",
            "Resources/locales/en-US.pak": b"en-US",
        },
        "windows": {
            "Release/libcef.lib": b"importlib",
            "Release/bootstrap.exe": b"bootstrap",
            "Release/chrome_elf.dll": b"elf",
            "Release/v8_context_snapshot.bin": b"snapshot",
            "Resources/icudtl.dat": b"icu",
            "Resources/resources.pak": b"res",
            "Resources/chrome_100_percent.pak": b"pak100",
            "Resources/chrome_200_percent.pak": b"pak200",
            "Resources/locales/en-US.pak": b"en-US",
        },
        "mac": {
            "Release/Chromium Embedded Framework.framework/Resources/icudtl.dat": b"icu",
            "Release/Chromium Embedded Framework.framework/Resources/resources.pak": b"res",
            "Release/Chromium Embedded Framework.framework/Resources/chrome_100_percent.pak": b"pak100",
            "Release/Chromium Embedded Framework.framework/Resources/chrome_200_percent.pak": b"pak200",
            "Release/Chromium Embedded Framework.framework/Resources/en.lproj/locale.pak": b"en",
        },
    }[target]
    files = {
        "include/cef_version.h": f'#define CEF_VERSION "{version}"\n#define CEF_COMMIT_HASH "{commit}"\n'.encode(),
        "cmake/FindCEF.cmake": b"set(CEF_FOUND TRUE)\nset(CEF_LIBCEF_DLL_WRAPPER_PATH \"${CMAKE_CURRENT_LIST_DIR}/../libcef_dll\")\n",
        "libcef_dll/stub.c": b"int driscord_cef_stub(void) { return 0; }\n",
        "libcef_dll/CMakeLists.txt": b"add_library(libcef_dll_wrapper STATIC stub.c)\n",
        "LICENSE.txt": b"license\n",
        f"Release/{library}": lib_bytes,
        **extra,
    }
    for relative, data in files.items():
        path = sdk_dir / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    return hashlib.sha256(lib_bytes).hexdigest()


class CefSdkTest(unittest.TestCase):
    def test_cef_pin_schema_includes_oci_and_library_sha256(self):
        for target in ("linux", "windows", "mac"):
            entry = PIN["targets"][target]
            self.assertRegex(entry["sha256"], r"^[a-f0-9]{64}$", target)
            self.assertRegex(entry["oci_sha256"], r"^[a-f0-9]{64}$", target)
            self.assertRegex(entry["library_sha256"], r"^[a-f0-9]{64}$", target)

    def test_cached_sdk_rejects_empty_directory_missing_resources_and_wrong_library(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cache = root / "cache"
            target = "linux"
            sha = "a" * 64
            sdk = cache / "cmake-v1" / f"{target}-{sha}"
            lib_sha = _write_cef_fixture(sdk, target=target)
            pin = {
                "version": PIN["version"],
                "commit": PIN["commit"],
                "targets": {"linux": {"platform": "linux64", "sha256": sha, "library_sha256": lib_sha}},
            }
            (root / "third_party").mkdir()
            (root / "third_party/cef.json").write_text(json.dumps(pin))
            out_file = root / "resolved.txt"
            env = {
                "DRISCORD_CEF_SDK_CACHE": str(cache),
                "CI_SUPPLY_URL": "",
                "DRISCORD_CEF_SDK_REGISTRY": "",
                "CI_FETCH_URL": "",
                "DRISCORD_CEF_UPSTREAM_BASE_URL": "",
            }
            res = _run_cef_fetch(root, target, env, out_file=out_file)
            self.assertEqual(res.returncode, 0, res.stderr)
            self.assertEqual(out_file.read_text().strip(), str(sdk.resolve()))

            # Zero-byte library is rejected.
            (sdk / "Release/libcef.so").write_bytes(b"")
            bad = _run_cef_fetch(root, target, env, out_file=out_file)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("empty", bad.stderr)

            # Directory masquerading as libcef.so is rejected.
            (sdk / "Release/libcef.so").unlink()
            (sdk / "Release/libcef.so").mkdir()
            bad = _run_cef_fetch(root, target, env, out_file=out_file)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("incomplete", bad.stderr)
            (sdk / "Release/libcef.so").rmdir()

            # Wrong library contents (digest mismatch) is rejected.
            (sdk / "Release/libcef.so").write_bytes(b"tampered-libcef")
            bad = _run_cef_fetch(root, target, env, out_file=out_file)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("library checksum mismatch", bad.stderr)

            # Missing mandatory packaging inputs are rejected.
            for missing_rel in (
                "Release/v8_context_snapshot.bin",
                "Resources/resources.pak",
                "Resources/chrome_200_percent.pak",
                "Resources/locales/en-US.pak",
            ):
                _write_cef_fixture(sdk, target=target)
                (sdk / missing_rel).unlink()
                bad = _run_cef_fetch(root, target, env, out_file=out_file)
                self.assertNotEqual(bad.returncode, 0, missing_rel)
                self.assertIn("incomplete", bad.stderr)

            # Wrong version header is rejected.
            _write_cef_fixture(sdk, target=target)
            (sdk / "include/cef_version.h").write_text("a different version")
            bad = _run_cef_fetch(root, target, env, out_file=out_file)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("version mismatch", bad.stderr)

    def test_cmake_cef_fetch_oci_blob_pin_fallback_eviction_and_cleanup(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            version = "156.0.30+g6028375+chromium-156.0.8078.96"
            commit = "6028375a4532fb89d23b58635f5c0d3a82c93959"
            platform = "linux64"
            top_name = f"cef_binary_{version}_{platform}_minimal"

            src_sdk = root / top_name
            lib_sha = _write_cef_fixture(src_sdk, version=version, commit=commit, target="linux")

            def pack_oci(src_dir, dest):
                with tarfile.open(dest, "w:gz") as packed:
                    for child in src_dir.iterdir():
                        packed.add(child, arcname=child.name)
                raw = dest.read_bytes()
                return raw, hashlib.sha256(raw).hexdigest()

            oci_bytes, oci_sha = pack_oci(src_sdk, root / "oci.tar.gz")
            corrupt_tar_bytes = b"not-a-valid-tar-archive"
            corrupt_tar_sha = hashlib.sha256(corrupt_tar_bytes).hexdigest()

            bz2_path = root / f"{top_name}.tar.bz2"
            with tarfile.open(bz2_path, "w:bz2") as packed:
                packed.add(src_sdk, arcname=top_name)
            bz2_bytes = bz2_path.read_bytes()
            bz2_sha = hashlib.sha256(bz2_bytes).hexdigest()
            encoded_bz2 = f"{top_name}.tar.bz2".replace("+", "%2B")

            state = {"oci_mode": "ok", "upstream_mode": "ok", "requests": []}

            class Handler(http.server.BaseHTTPRequestHandler):
                def do_GET(self):
                    state["requests"].append(self.path)
                    if self.path == f"/v2/supply/blobs/sha256:{oci_sha}":
                        mode = state["oci_mode"]
                        if mode == "ok":
                            self.send_response(200)
                            self.send_header("Content-Type", "application/octet-stream")
                            self.send_header("Content-Length", str(len(oci_bytes)))
                            self.end_headers()
                            self.wfile.write(oci_bytes)
                        elif mode == "tampered":
                            self.send_response(200)
                            self.send_header("Content-Type", "application/octet-stream")
                            self.end_headers()
                            self.wfile.write(b"tampered-oci-archive")
                        else:
                            self.send_response(404)
                            self.end_headers()
                        return
                    if self.path == f"/v2/supply/blobs/sha256:{corrupt_tar_sha}":
                        self.send_response(200)
                        self.send_header("Content-Type", "application/octet-stream")
                        self.send_header("Content-Length", str(len(corrupt_tar_bytes)))
                        self.end_headers()
                        self.wfile.write(corrupt_tar_bytes)
                        return
                    if self.path == f"/upstream/{encoded_bz2}":
                        if state["upstream_mode"] == "ok":
                            self.send_response(200)
                            self.send_header("Content-Type", "application/octet-stream")
                            self.send_header("Content-Length", str(len(bz2_bytes)))
                            self.end_headers()
                            self.wfile.write(bz2_bytes)
                        elif state["upstream_mode"] == "tampered":
                            self.send_response(200)
                            self.send_header("Content-Type", "application/octet-stream")
                            self.end_headers()
                            self.wfile.write(b"corrupt-bz2")
                        else:
                            self.send_response(404)
                            self.end_headers()
                        return
                    self.send_response(404)
                    self.end_headers()

                def log_message(self, *args):
                    pass

            server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
            port = server.server_address[1]
            thread = threading.Thread(target=server.serve_forever, daemon=True)
            thread.start()
            try:
                base_url = f"http://127.0.0.1:{port}"
                (root / "third_party").mkdir()
                pin_path = root / "third_party/cef.json"
                pin_path.write_text(json.dumps({
                    "version": version,
                    "commit": commit,
                    "targets": {
                        "linux": {
                            "platform": platform,
                            "sha256": bz2_sha,
                            "oci_sha256": oci_sha,
                            "library_sha256": lib_sha,
                        }
                    },
                }))
                out_file = root / "cef.out"

                # 1. Pinned OCI blob hit fetches fast tar.gz directly and verifies oci_sha256 + library_sha256.
                oci_cache = root / "oci-cache"
                res = _run_cef_fetch(root, "linux", {
                    "DRISCORD_CEF_SDK_CACHE": str(oci_cache),
                    "CI_SUPPLY_URL": f"{base_url}/v2/supply/blobs",
                    "DRISCORD_CEF_SDK_REGISTRY": "",
                    "CI_FETCH_URL": "",
                    "DRISCORD_CEF_UPSTREAM_BASE_URL": f"{base_url}/upstream",
                }, out_file=out_file)
                self.assertEqual(res.returncode, 0, res.stderr)
                expected = (oci_cache / "cmake-v1" / f"linux-{bz2_sha}").resolve()
                self.assertEqual(out_file.read_text().strip(), str(expected))
                self.assertEqual(state["requests"], [f"/v2/supply/blobs/sha256:{oci_sha}"])

                # 2. Tampered OCI blob (e.g. altered bootstrap/wrapper bytes) is rejected by oci_sha256.
                tampered_oci_cache = root / "tampered-oci-cache"
                state["oci_mode"] = "tampered"
                res = _run_cef_fetch(root, "linux", {
                    "DRISCORD_CEF_SDK_CACHE": str(tampered_oci_cache),
                    "CI_SUPPLY_URL": f"{base_url}/v2/supply/blobs",
                    "DRISCORD_CEF_SDK_REGISTRY": "",
                    "CI_FETCH_URL": "",
                    "DRISCORD_CEF_UPSTREAM_BASE_URL": "",
                }, out_file=out_file)
                self.assertNotEqual(res.returncode, 0)
                self.assertIn("sha256 mismatch", res.stderr)

                # 3. Failed archive extraction cleans up staging dir cleanly.
                corrupt_cache = root / "corrupt-tar-cache"
                pin_path.write_text(json.dumps({
                    "version": version,
                    "commit": commit,
                    "targets": {
                        "linux": {
                            "platform": platform,
                            "sha256": bz2_sha,
                            "oci_sha256": corrupt_tar_sha,
                            "library_sha256": lib_sha,
                        }
                    },
                }))
                res = _run_cef_fetch(root, "linux", {
                    "DRISCORD_CEF_SDK_CACHE": str(corrupt_cache),
                    "CI_SUPPLY_URL": f"{base_url}/v2/supply/blobs",
                    "DRISCORD_CEF_SDK_REGISTRY": "",
                    "CI_FETCH_URL": "",
                    "DRISCORD_CEF_UPSTREAM_BASE_URL": "",
                }, out_file=out_file)
                self.assertNotEqual(res.returncode, 0)
                self.assertEqual(list((corrupt_cache / "cmake-v1").glob(".cef-*")), [])

                # Restore normal pin for fallback tests.
                pin_path.write_text(json.dumps({
                    "version": version,
                    "commit": commit,
                    "targets": {
                        "linux": {
                            "platform": platform,
                            "sha256": bz2_sha,
                            "oci_sha256": oci_sha,
                            "library_sha256": lib_sha,
                        }
                    },
                }))

                # 4. OCI blob 404 miss falls back to upstream tar.bz2 with %2B encoding.
                fb_cache = root / "fallback-cache"
                state["oci_mode"] = "404"
                state["requests"].clear()
                res = _run_cef_fetch(root, "linux", {
                    "DRISCORD_CEF_SDK_CACHE": str(fb_cache),
                    "CI_SUPPLY_URL": f"{base_url}/v2/supply/blobs",
                    "DRISCORD_CEF_SDK_REGISTRY": "",
                    "CI_FETCH_URL": "",
                    "DRISCORD_CEF_UPSTREAM_BASE_URL": f"{base_url}/upstream",
                }, out_file=out_file)
                self.assertEqual(res.returncode, 0, res.stderr)
                self.assertEqual(state["requests"], [
                    f"/v2/supply/blobs/sha256:{oci_sha}",
                    f"/upstream/{encoded_bz2}",
                ])

                # 5. 30-day eviction removes stale CEF cache entries.
                stale = fb_cache / "cmake-v1" / f"linux-{'e' * 64}"
                stale.mkdir()
                os.utime(stale, (1_000_000_000, 1_000_000_000))
                res = _run_cef_fetch(root, "linux", {
                    "DRISCORD_CEF_SDK_CACHE": str(fb_cache),
                    "CI_SUPPLY_URL": "",
                    "DRISCORD_CEF_SDK_REGISTRY": "",
                    "CI_FETCH_URL": "",
                    "DRISCORD_CEF_UPSTREAM_BASE_URL": "",
                }, out_file=out_file)
                self.assertEqual(res.returncode, 0, res.stderr)
                self.assertFalse(stale.exists())

                # 6. Tampered upstream tar.bz2 is rejected on SHA-256 mismatch.
                state["upstream_mode"] = "tampered"
                bad_cache = root / "bad-cache"
                res = _run_cef_fetch(root, "linux", {
                    "DRISCORD_CEF_SDK_CACHE": str(bad_cache),
                    "CI_SUPPLY_URL": "",
                    "DRISCORD_CEF_SDK_REGISTRY": "",
                    "CI_FETCH_URL": "",
                    "DRISCORD_CEF_UPSTREAM_BASE_URL": f"{base_url}/upstream",
                }, out_file=out_file)
                self.assertNotEqual(res.returncode, 0)
                self.assertIn("sha256 mismatch", res.stderr)
            finally:
                server.shutdown()
                server.server_close()

    def test_cef_activities_reconfigure_override_precedence_and_legacy_migration(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cache = root / "cache"
            build = root / "build"
            (root / "cmake/deps").mkdir(parents=True)
            (root / "third_party").mkdir()
            shutil.copy2(ROOT / "cmake/deps/CEFFetch.cmake", root / "cmake/deps/CEFFetch.cmake")
            shutil.copy2(ROOT / "cmake/deps/CefActivities.cmake", root / "cmake/deps/CefActivities.cmake")
            (root / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.25)\n'
                'project(cef_pin_probe LANGUAGES C CXX)\n'
                'include("${CMAKE_SOURCE_DIR}/cmake/deps/CefActivities.cmake")\n'
                'file(WRITE "${CMAKE_BINARY_DIR}/selected_cef.txt" "${CEF_ROOT}\\n")\n'
            )

            sha1, sha2 = "1" * 64, "2" * 64
            legacy_sdk = cache / f"linux-{sha1}"
            managed_sdk1 = cache / "cmake-v1" / f"linux-{sha1}"
            managed_sdk2 = cache / "cmake-v1" / f"linux-{sha2}"
            offline_hash_sdk = root / "offline" / f"linux-{sha1}"
            env_sdk = root / "env-override-cef"
            cli_sdk = root / "cli-override-cef"

            lib1 = _write_cef_fixture(legacy_sdk, lib_bytes=b"lib-v1")
            _write_cef_fixture(managed_sdk1, lib_bytes=b"lib-v1")
            lib2 = _write_cef_fixture(managed_sdk2, lib_bytes=b"lib-v2")
            _write_cef_fixture(offline_hash_sdk, lib_bytes=b"lib-v1")
            _write_cef_fixture(env_sdk, lib_bytes=b"lib-v1")
            _write_cef_fixture(cli_sdk, lib_bytes=b"lib-v1")

            pin_file = root / "third_party/cef.json"
            pin_file.write_text(json.dumps({
                "version": PIN["version"],
                "commit": PIN["commit"],
                "targets": {"linux": {"platform": "linux64", "sha256": sha1, "library_sha256": lib1}},
            }))

            base_env = dict(
                os.environ,
                DRISCORD_CEF_SDK_CACHE=str(cache),
                DRISCORD_CEF_ROOT="",
                CI_SUPPLY_URL="",
                DRISCORD_CEF_SDK_REGISTRY="",
                CI_FETCH_URL="",
                DRISCORD_CEF_UPSTREAM_BASE_URL="",
            )

            # 1. Legacy Python-populated DRISCORD_CEF_ROOT inside known cache migrates automatically.
            subprocess.run(
                ["cmake", "-S", str(root), "-B", str(build), "-G", "Ninja", f"-DDRISCORD_CEF_ROOT={legacy_sdk}"],
                env=base_env, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            )
            self.assertEqual((build / "selected_cef.txt").read_text().strip(), str(managed_sdk1.resolve()))

            # 2. Digest-only pin update switches automatically.
            pin_file.write_text(json.dumps({
                "version": PIN["version"],
                "commit": PIN["commit"],
                "targets": {"linux": {"platform": "linux64", "sha256": sha2, "library_sha256": lib2}},
            }))
            subprocess.run(
                ["cmake", "-S", str(root), "-B", str(build), "-G", "Ninja"],
                env=base_env, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            )
            self.assertEqual((build / "selected_cef.txt").read_text().strip(), str(managed_sdk2.resolve()))

            # 3. Temporary env override takes effect, and removing it returns to managed resolution.
            pin_file.write_text(json.dumps({
                "version": PIN["version"],
                "commit": PIN["commit"],
                "targets": {"linux": {"platform": "linux64", "sha256": sha1, "library_sha256": lib1}},
            }))
            subprocess.run(
                ["cmake", "-S", str(root), "-B", str(build), "-G", "Ninja"],
                env=dict(base_env, DRISCORD_CEF_ROOT=str(env_sdk)),
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            )
            self.assertEqual((build / "selected_cef.txt").read_text().strip(), str(env_sdk.resolve()))

            subprocess.run(
                ["cmake", "-S", str(root), "-B", str(build), "-G", "Ninja"],
                env=base_env, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            )
            self.assertEqual((build / "selected_cef.txt").read_text().strip(), str(managed_sdk1.resolve()))

            # 4. Explicit CLI -DDRISCORD_CEF_ROOT beats ENV override AND is NOT misclassified even if named linux-<64hex>.
            cli_build = root / "cli-build"
            subprocess.run(
                ["cmake", "-S", str(root), "-B", str(cli_build), "-G", "Ninja", f"-DDRISCORD_CEF_ROOT={cli_sdk}"],
                env=dict(base_env, DRISCORD_CEF_ROOT=str(env_sdk)),
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            )
            self.assertEqual((cli_build / "selected_cef.txt").read_text().strip(), str(cli_sdk.resolve()))

            offline_build = root / "offline-build"
            subprocess.run(
                ["cmake", "-S", str(root), "-B", str(offline_build), "-G", "Ninja", f"-DDRISCORD_CEF_ROOT={offline_hash_sdk}"],
                env=base_env, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
            )
            self.assertEqual((offline_build / "selected_cef.txt").read_text().strip(), str(offline_hash_sdk.resolve()))

    def test_desktop_release_presets_package_cef_without_enabling_android(self):
        presets = json.loads((ROOT / "CMakePresets.json").read_text())["configurePresets"]
        by_name = {preset["name"]: preset for preset in presets}
        for platform in ("linux", "windows", "macos"):
            for suffix in ("", "-testing"):
                preset = by_name[platform + "-release" + suffix]
                self.assertEqual(preset["cacheVariables"]["DRISCORD_ENABLE_PACKAGING"], "ON")
                self.assertNotIn("DRISCORD_ENABLE_CEF_ACTIVITIES", preset["cacheVariables"])
        self.assertNotIn("DRISCORD_ENABLE_CEF_ACTIVITIES", by_name["client-android"]["cacheVariables"])


if __name__ == "__main__":
    unittest.main()
