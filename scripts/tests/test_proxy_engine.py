"""Exercise the sing-box download and cache without fetching a release."""
import hashlib
import http.server
import os
from pathlib import Path
import subprocess
import tempfile
import threading
import unittest


MODULE = Path(__file__).resolve().parents[2] / "cmake/deps/ProxyEngine.cmake"
ARCHIVE = b"complete proxy fixture"


class ProxyEngineTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cached = Path(tmp.name) / "fixture.tar.gz"
        self.script = Path(tmp.name) / "fetch.cmake"
        self.script.write_text(
            'cmake_minimum_required(VERSION 3.25)\n'
            f'include("{MODULE.as_posix()}")\n'
            f'_driscord_ensure_proxy_archive("{self.cached.as_posix()}" "1" "{hashlib.sha256(ARCHIVE).hexdigest()}")\n',
            encoding="utf-8",
        )
        replies = self.replies = []
        requests = self.requests = []

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                requests.append(self.path)
                data = replies.pop(0) if replies else b""
                self.send_response(200)
                self.send_header("Content-Length", str(len(ARCHIVE)))
                self.end_headers()
                self.wfile.write(data)

            def log_message(self, *_):
                pass

        server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
        self.addCleanup(server.server_close)
        self.mirror = f"http://127.0.0.1:{server.server_port}"
        thread = threading.Thread(target=server.serve_forever, args=(0.05,), daemon=True)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(server.shutdown)

    def fetch(self, offline=False):
        env = dict(os.environ, CI_FETCH_URL=self.mirror, NO_PROXY="127.0.0.1", no_proxy="127.0.0.1")
        return subprocess.run(
            ["cmake", f"-DDRISCORD_PROXY_ENGINE_OFFLINE={int(offline)}", "-P", str(self.script)],
            env=env, capture_output=True, text=True, timeout=15,
        )

    def test_interrupted_download_retries_and_repairs_partial_cache(self):
        self.cached.write_bytes(b"partial")
        self.replies.extend([ARCHIVE[:4], ARCHIVE])
        result = self.fetch()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.cached.read_bytes(), ARCHIVE)
        self.assertEqual(self.fetch(offline=True).returncode, 0)
        self.assertEqual(len(self.requests), 2)

    def test_failed_or_corrupt_download_is_never_cached(self):
        for replies, error in (
            ([ARCHIVE[:4], ARCHIVE[:4]], "Could not download"),
            ([b"x" * len(ARCHIVE)], "SHA256 mismatch"),
        ):
            with self.subTest(error=error):
                self.replies.extend(replies)
                result = self.fetch()
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(error, result.stderr)
                self.assertFalse(self.cached.exists())
                self.assertFalse(self.cached.with_suffix(".gz.tmp").exists())

    def test_offline_rejects_bad_cache_without_network(self):
        self.cached.write_bytes(b"partial")
        self.assertNotEqual(self.fetch(offline=True).returncode, 0)
        self.assertEqual(self.requests, [])
