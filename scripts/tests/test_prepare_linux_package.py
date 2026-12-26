import ctypes
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("linux_package", ROOT / "scripts/prepare_linux_package.py")
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)


@unittest.skipUnless(os.name == "posix" and shutil.which("objcopy") and shutil.which("ccache"),
                     "Linux ELF tools and ccache required")
class LinuxPackageTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="driscord-package-test-")
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.root = self.directory / "AppDir"
        self.cef = self.root / "bin/cef/libcef.so"
        self.cef.parent.mkdir(parents=True)
        (self.root / "lib").mkdir()
        source = self.directory / "fixture.c"
        source.write_text("int driscord_fixture(void) { return 42; }\n")
        compiled = self.directory / "fixture.o"
        environment = dict(os.environ, CCACHE_BASEDIR=str(ROOT), CCACHE_NOHASHDIR="1")
        subprocess.run(["ccache", "cc", "-fPIC", "-g", "-c", str(source), "-o", str(compiled)],
                       env=environment, check=True)
        subprocess.run(["cc", "-shared", "-Wl,--build-id", str(compiled), "-o", str(self.cef)],
                       env=environment, check=True)
        self.alias = self.root / "lib/libcef.so"
        shutil.copy2(self.cef, self.alias)
        self.prefix = self.directory / "artifacts/client-test"

    def test_symbols_are_separate_and_sdk_and_runtime_still_work(self):
        sdk = self.directory / "sdk-libcef.so"
        os.link(self.cef, sdk)
        original = package.digest(sdk)
        original_id = package.build_id(sdk)
        package.prepare(self.root, self.prefix)
        self.assertEqual(package.digest(sdk), original)
        self.assertGreater(package.debug_bytes(sdk), 0)
        self.assertEqual(package.debug_bytes(self.cef), 0)
        symbols = Path(f"{self.prefix}-libcef.so.debug")
        self.assertGreater(package.debug_bytes(symbols), 0)
        self.assertEqual(package.build_id(symbols), original_id)
        self.assertEqual(package.build_id(self.cef), original_id)
        self.assertEqual(ctypes.CDLL(str(self.alias)).driscord_fixture(), 42)
        self.assertTrue(self.alias.is_symlink())
        report = json.loads(Path(f"{self.prefix}-payload.json").read_text())
        self.assertLess(report["after"]["file_bytes"], report["before"]["file_bytes"])
        self.assertTrue(report["before"]["duplicates"])
        package.verify(self.root)

    def test_different_library_copy_is_not_overwritten(self):
        self.alias.write_bytes(b"another SDK")
        with self.assertRaisesRegex(ValueError, "copies differ"):
            package.prepare(self.root, self.prefix)
        self.assertEqual(self.alias.read_bytes(), b"another SDK")

    def test_debug_library_and_wrong_links_are_rejected(self):
        self.alias.unlink()
        self.alias.symlink_to("../bin/cef/libcef.so")
        with self.assertRaisesRegex(ValueError, "symbol sections"):
            package.verify(self.root)
        self.alias.unlink()
        self.alias.symlink_to("/tmp/outside-libcef.so")
        with self.assertRaisesRegex(ValueError, "Unexpected CEF library link"):
            package.prepare(self.root, self.prefix)

    def test_host_graphics_files_and_dangling_links_are_rejected_recursively(self):
        self.alias.unlink()
        self.alias.symlink_to("../bin/cef/libcef.so")
        directory = self.root / "plugins/nested"
        directory.mkdir(parents=True)
        for name in ("libwayland-client.so.0", "libgbm.so.1", "libdrm.so.2", "libdrm_amdgpu.so.1",
                     "libva.so.2", "libva-drm.so.2", "libva-x11.so.2", "libva-wayland.so.2",
                     "libvulkan.so.1",
                     "libEGL.so.1", "libGL.so.1", "libGLX.so.0", "libGLdispatch.so.0"):
            path = directory / name
            for link in (False, True):
                if link:
                    path.symlink_to("missing")
                else:
                    path.write_bytes(b"old graphics library")
                with self.assertRaisesRegex(ValueError, "Host graphics library"):
                    package.verify(self.root)
                path.unlink()

    def test_qt_drm_plugin_is_kept(self):
        package.prepare(self.root, self.prefix)
        (self.root / "libdrm-egl-server.so").write_bytes(b"Qt plugin")
        package.verify(self.root)

    def test_second_regular_cef_library_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "Duplicate CEF library"):
            package.verify(self.root)

    def test_other_elfs_are_stripped_without_changing_sdk_modes_or_exports(self):
        plugin = self.root / "lib/plugin.so"
        shutil.copy2(self.cef, plugin)
        debug = self.directory / "plugin.so.debug"
        subprocess.run(["objcopy", "--only-keep-debug", str(plugin), str(debug)], check=True)
        subprocess.run(["objcopy", f"--add-gnu-debuglink={debug}", str(plugin)], check=True)
        plugin.chmod(0o4751)
        sdk = self.directory / "sdk-plugin.so"
        os.link(plugin, sdk)
        original = package.digest(sdk)
        package.prepare(self.root, self.prefix)
        self.assertFalse(package.has_symbols(plugin))
        self.assertEqual(plugin.stat().st_mode, sdk.stat().st_mode)
        self.assertEqual(package.digest(sdk), original)
        self.assertEqual(package.build_id(plugin), package.build_id(sdk))
        self.assertEqual(package.run("readelf", "-x", ".gnu_debuglink", str(plugin)),
                         package.run("readelf", "-x", ".gnu_debuglink", str(sdk)))
        self.assertEqual(ctypes.CDLL(str(plugin)).driscord_fixture(), 42)
        shutil.copy2(sdk, self.root / "lib/unstripped.so")
        with self.assertRaisesRegex(ValueError, "symbol sections"):
            package.verify(self.root)

    def test_symbol_table_without_dwarf_or_build_id_is_removed(self):
        original = self.directory / "symbols-only.so"
        shutil.copy2(self.cef, original)
        subprocess.run(["objcopy", "--strip-debug", "--remove-section=.note.gnu.build-id",
                        str(original)], check=True)
        self.assertEqual(package.debug_bytes(original), 0)
        package.prepare(self.root, self.prefix)
        plugin = self.root / "lib/plugin.so"
        shutil.copy2(original, plugin)
        with self.assertRaisesRegex(ValueError, "symbol sections"):
            package.verify(self.root)
        package.prepare(self.root, self.prefix)
        self.assertFalse(package.has_symbols(plugin))
        self.assertEqual(ctypes.CDLL(str(plugin)).driscord_fixture(), 42)

    def test_legacy_debug_sections_are_rejected(self):
        package.prepare(self.root, self.prefix)
        payload = self.directory / "debug-data"
        payload.write_bytes(b"symbols")
        plugin = self.root / "lib/plugin.so"
        for name in (".debug", ".zdebug", ".debugline"):
            with self.subTest(section=name):
                subprocess.run(["objcopy", f"--add-section={name}={payload}",
                                str(self.cef), str(plugin)], check=True)
                self.assertEqual(package.debug_bytes(plugin), len(b"symbols"))
                with self.assertRaisesRegex(ValueError, "symbol sections"):
                    package.verify(self.root)

    def test_qxcb_xcb_dependencies_must_resolve_inside_package(self):
        package.prepare(self.root, self.prefix)
        host_dir = self.directory / "host-xcb"
        host_dir.mkdir()
        xcb_src = self.directory / "xcb_xkb.c"
        xcb_src.write_text("int driscord_xcb_xkb(void) { return 7; }\n")
        host_xcb = host_dir / "libxcb-xkb.so.1"
        missing_xcb = host_dir / "libxcb-missing-fixture.so.0"
        subprocess.run(["cc", "-shared", "-fPIC", "-Wl,-soname,libxcb-xkb.so.1",
                        str(xcb_src), "-o", str(host_xcb)], check=True)
        subprocess.run(["cc", "-shared", "-fPIC", "-Wl,-soname,libxcb-missing-fixture.so.0",
                        str(xcb_src), "-o", str(missing_xcb)], check=True)
        qxcb_src = self.directory / "qxcb.c"
        qxcb_src.write_text("int driscord_xcb_xkb(void);\nint driscord_qxcb(void) { return driscord_xcb_xkb(); }\n")
        qxcb = self.root / "plugins/platforms/libqxcb.so"
        qxcb.parent.mkdir(parents=True, exist_ok=True)

        subprocess.run(["cc", "-shared", "-fPIC", str(qxcb_src), str(missing_xcb),
                        "-Wl,-rpath,$ORIGIN/../../lib", "-o", str(qxcb)], check=True)
        subprocess.run(["objcopy", "--strip-unneeded", str(qxcb)], check=True)
        with self.assertRaisesRegex(ValueError, "Unresolved dependency.*libxcb-missing-fixture.so.0"):
            package.verify(self.root)

        subprocess.run(["cc", "-shared", "-fPIC", str(qxcb_src), str(host_xcb),
                        f"-Wl,-rpath,{host_dir}", "-o", str(qxcb)], check=True)
        subprocess.run(["objcopy", "--strip-unneeded", str(qxcb)], check=True)
        with self.assertRaisesRegex(ValueError, "resolved libxcb-xkb.so.1 outside package lib/"):
            package.verify(self.root)

        bundled_xcb = self.root / "lib/libxcb-xkb.so.1"
        shutil.copy2(host_xcb, bundled_xcb)
        subprocess.run(["objcopy", "--strip-unneeded", str(bundled_xcb)], check=True)
        subprocess.run(["cc", "-shared", "-fPIC", str(qxcb_src), str(host_xcb),
                        "-Wl,-rpath,$ORIGIN/../../lib", "-o", str(qxcb)], check=True)
        subprocess.run(["objcopy", "--strip-unneeded", str(qxcb)], check=True)
        subprocess.run(["patchelf", "--set-rpath", "$ORIGIN", str(bundled_xcb)], check=True)
        package.verify(self.root)

    def test_prepare_sets_relative_runpath_without_mutating_sdk(self):
        sdk = self.directory / "sdk-rpath-libcef.so"
        os.link(self.cef, sdk)
        original = package.digest(sdk)
        package.prepare(self.root, self.prefix)
        self.assertEqual(package.digest(sdk), original)
        self.assertEqual(package.read_runpath(self.cef), "$ORIGIN:$ORIGIN/../../lib")
        plugin = self.root / "lib/helper.so"
        shutil.copy2(sdk, plugin)
        package.prepare(self.root, self.prefix)
        self.assertEqual(package.read_runpath(plugin), "$ORIGIN")


if __name__ == "__main__":
    unittest.main()
