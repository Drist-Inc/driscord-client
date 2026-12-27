"""Run with python3 -m unittest discover -s scripts/tests -p test_verify_macos_resources.py."""
import hashlib
import importlib.util
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("resources", ROOT / "scripts/verify_macos_resources.py")
resources = importlib.util.module_from_spec(spec)
spec.loader.exec_module(resources)


class MacResourcesTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.frameworks = self.root / "Frameworks"
        self.framework = self.frameworks / "QtCore.framework"
        self.version = self.framework / "Versions/A"
        (self.version / "Headers").mkdir(parents=True)
        (self.version / "Resources").mkdir()
        (self.version / "_CodeSignature").mkdir()
        self.header = self.version / "Headers/qobject.h"
        self.prl = self.version / "Resources/QtCore.prl"
        self.header.write_bytes(b"sealed header\n")
        self.prl.write_bytes(b"sealed PRL\n")
        (self.version / "QtCore").write_bytes(b"framework binary fixture\n")
        (self.version / "Resources/Info.plist").write_bytes(b"framework metadata fixture\n")
        self.seal = {
            "files": {"Resources/QtCore.prl": hashlib.sha1(self.prl.read_bytes()).digest()},
            "files2": {
                "Headers/qobject.h": {"hash2": hashlib.sha256(self.header.read_bytes()).digest()},
                "Resources/QtCore.prl": {"hash2": hashlib.sha256(self.prl.read_bytes()).digest()},
                "Resources/optional.txt": {"hash2": b"\0" * 32, "optional": True},
            },
        }
        self.write_seal()

    def write_seal(self, fmt=plistlib.FMT_XML):
        (self.version / "_CodeSignature/CodeResources").write_bytes(plistlib.dumps(self.seal, fmt=fmt))

    def link(self, path, target, directory=False):
        try:
            path.symlink_to(target, target_is_directory=directory)
        except OSError as error:
            self.skipTest(f"Symlinks are unavailable: {error}")

    def test_intact_xml_and_binary_seals_allow_required_development_resources(self):
        for fmt in (plistlib.FMT_XML, plistlib.FMT_BINARY):
            with self.subTest(fmt=fmt):
                self.write_seal(fmt)
                self.assertEqual(resources.verify(self.frameworks), 1)

    def test_flat_cef_framework_must_match_the_pinned_sdk(self):
        reference = self.root / "cef-sdk/Chromium Embedded Framework.framework"
        (reference / "Resources").mkdir(parents=True)
        (reference / "Chromium Embedded Framework").write_bytes(b"pinned binary")
        (reference / "Resources/icudtl.dat").write_bytes(b"pinned data")
        installed = self.frameworks / reference.name
        shutil.copytree(reference, installed)
        self.assertEqual(resources.verify(self.frameworks, reference), 2)
        with self.assertRaisesRegex(ValueError, "requires its pinned SDK"):
            resources.verify(self.frameworks)
        for path in (installed / "Chromium Embedded Framework", installed / "Resources/icudtl.dat"):
            original = path.read_bytes()
            path.write_bytes(b"corrupted")
            with self.assertRaisesRegex(ValueError, "differs from the pinned SDK"):
                resources.verify(self.frameworks, reference)
            path.write_bytes(original)
        (installed / "Resources/extra.pak").touch()
        with self.assertRaisesRegex(ValueError, "differs from the pinned SDK"):
            resources.verify(self.frameworks, reference)

    def test_old_pruned_framework_is_rejected(self):
        for path in (self.header, self.prl):
            with self.subTest(path=path.name):
                data = path.read_bytes()
                path.unlink()
                with self.assertRaisesRegex(ValueError, "Required sealed resource is missing"):
                    resources.verify(self.frameworks)
                path.write_bytes(data)

    def test_modified_required_resource_is_rejected(self):
        for path in (self.header, self.prl):
            with self.subTest(path=path.name):
                data = path.read_bytes()
                path.write_bytes(b"changed\n")
                with self.assertRaisesRegex(ValueError, "Sealed resource hash changed"):
                    resources.verify(self.frameworks)
                path.write_bytes(data)

    def test_resource_symlink_must_keep_its_signed_target(self):
        alias = self.version / "Headers/QObject"
        self.link(alias, "qobject.h")
        self.link(self.framework / "Versions/Current", "A", directory=True)
        self.link(self.framework / "Headers", "Versions/Current/Headers", directory=True)
        self.seal["files2"]["Headers/QObject"] = {"symlink": "qobject.h"}
        self.write_seal()
        self.assertEqual(resources.verify(self.frameworks), 1)
        alias.unlink()
        self.link(alias, "../Headers/qobject.h")
        with self.assertRaisesRegex(ValueError, "Sealed resource symlink changed"):
            resources.verify(self.frameworks)

    def test_nested_code_keeps_its_own_seal(self):
        seal = self.version / "Helpers/Helper.app/Contents/_CodeSignature/CodeResources"
        seal.parent.mkdir(parents=True)
        seal.touch()
        self.seal["files2"]["Helpers/Helper.app"] = {"cdhash": b"\0" * 20, "requirement": "identifier helper"}
        self.write_seal()
        self.assertEqual(resources.verify(self.frameworks), 1)
        seal.unlink()
        with self.assertRaisesRegex(ValueError, "Nested code lost its own seal"):
            resources.verify(self.frameworks)

    def test_sealed_paths_and_symlinks_cannot_escape_frameworks(self):
        self.seal["files2"]["../../../outside"] = {"hash2": b"\0" * 32}
        self.write_seal()
        with self.assertRaisesRegex(ValueError, "Invalid sealed resource path"):
            resources.verify(self.frameworks)
        del self.seal["files2"]["../../../outside"]
        alias = self.version / "Headers/outside"
        self.link(alias, str(self.root / "outside"))
        self.seal["files2"]["Headers/outside"] = {"symlink": str(self.root / "outside")}
        self.write_seal()
        with self.assertRaisesRegex(ValueError, "Framework resource escapes"):
            resources.verify(self.frameworks)

    def test_unsealed_development_files_are_rejected(self):
        for path in (self.version / "Headers/unsealed.h", self.version / "Resources/unsealed.prl"):
            with self.subTest(path=path.name):
                path.write_bytes(b"unsealed\n")
                with self.assertRaisesRegex(ValueError, "Unsealed development file"):
                    resources.verify(self.frameworks)
                path.unlink()
        (self.version / "_CodeSignature/CodeResources").unlink()
        with self.assertRaisesRegex(ValueError, "Framework resource seal is missing"):
            resources.verify(self.frameworks)

    def inspection_tools(self):
        tools = self.root / "tools"
        tools.mkdir()
        otool = tools / "otool"
        otool.write_text(f'''#!{sys.executable}
import sys
print(sys.argv[-1] + ":")
if '-D' in sys.argv:
    if 'QtCore.framework' in sys.argv[-1]:
        print('@rpath/QtCore.framework/Versions/A/QtCore')
else:
    print("\\t@rpath/QtCore.framework/Versions/A/QtCore (compatibility version 6.11.0, current version 6.11.3)")
''')
        lipo = tools / "lipo"
        lipo.write_text(f'''#!{sys.executable}
from pathlib import Path
import sys
assert Path(sys.argv[-1]).read_bytes() in (b'framework binary fixture\\n', b'executable fixture\\n')
print('arm64')
''')
        otool.chmod(0o755)
        lipo.chmod(0o755)
        return otool, lipo

    @unittest.skipIf(sys.platform == "win32", "The fake otool uses a Unix executable script")
    def test_macho_identity_is_not_a_loaded_dependency(self):
        otool, _ = self.inspection_tools()
        otool.write_text(f'''#!{sys.executable}
import sys
print(sys.argv[-1] + ':')
identity = '@executable_path/../Frameworks/Chromium Embedded Framework.framework/Chromium Embedded Framework'
if '-D' in sys.argv:
    print(identity)
else:
    print('\\t' + identity + ' (compatibility version 0.0.0, current version 0.0.0)')
    print('\\t/usr/lib/libSystem.B.dylib (compatibility version 1.0.0, current version 1.0.0)')
''')
        check = self.root / "check.cmake"
        check.write_text(f'''include("{ROOT / 'cmake/packaging/MachO.cmake'}")
driscord_macho_references("{otool}" "framework" references)
if(NOT references STREQUAL "/usr/lib/libSystem.B.dylib")
    message(FATAL_ERROR "Unexpected dependencies: ${{references}}")
endif()
''')
        subprocess.run(["cmake", "-P", str(check)], check=True)

    @unittest.skipIf(sys.platform == "win32", "The fake otool uses a Unix executable script")
    def test_macho_package_rejects_debug_and_local_symbols(self):
        otool, _ = self.inspection_tools()
        check = self.root / "check.cmake"
        check.write_text(f'''include("{ROOT / 'cmake/packaging/MachO.cmake'}")
driscord_macho_require_stripped("{otool}" "client")
''')
        for output, exit_code, error in (
            ("cmd LC_DYSYMTAB\n nlocalsym 0\n nextdefsym 123", 0, ""),
            ("segname __DWARF\n nlocalsym 0", 0, "symbols leaked"),
            ("cmd LC_DYSYMTAB\n nlocalsym 177749", 0, "symbols leaked"),
            ("", 1, "otool -l failed"),
        ):
            with self.subTest(output=output, exit_code=exit_code):
                otool.write_text(f"#!{sys.executable}\nprint({output!r})\nraise SystemExit({exit_code})\n")
                result = subprocess.run(["cmake", "-P", str(check)], capture_output=True, text=True)
                if error:
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(error, result.stderr)
                else:
                    self.assertEqual(result.returncode, 0, result.stderr)

    @unittest.skipIf(sys.platform == "win32", "The CMake fake inspection tools use Unix executable scripts")
    def test_deploy_keeps_signed_framework_headers_and_prl(self):
        contents = self.root / "Driscord.app/Contents"
        (contents / "MacOS").mkdir(parents=True)
        (contents / "MacOS/driscord_client").write_bytes(b"executable fixture\n")
        (contents / "MacOS/proxy").mkdir()
        (contents / "MacOS/proxy/sing-box").write_bytes(b"executable fixture\n")
        otool, lipo = self.inspection_tools()
        subprocess.run([
            "cmake", f"-DDRISCORD_BUNDLE={contents.parent}",
            f"-DDRISCORD_QT_LIB_DIR={self.frameworks}",
            f"-DDRISCORD_OTOOL={otool}", f"-DDRISCORD_LIPO={lipo}",
            "-P", str(ROOT / "cmake/packaging/DeployMacBundle.cmake"),
        ], check=True)
        staged = contents / "Frameworks"
        self.assertEqual(resources.verify(staged), 1)
        self.assertEqual((staged / "QtCore.framework/Versions/A/Headers/qobject.h").read_bytes(), self.header.read_bytes())
        self.assertEqual((staged / "QtCore.framework/Versions/A/Resources/QtCore.prl").read_bytes(), self.prl.read_bytes())

    @unittest.skipIf(sys.platform == "win32", "The CMake fake inspection tools use Unix executable scripts")
    def test_full_package_gate_allows_only_sealed_framework_development_files(self):
        stage = self.root / "stage"
        contents = stage / "Driscord.app/Contents"
        (contents / "MacOS").mkdir(parents=True)
        (contents / "MacOS/driscord_client").write_bytes(b"executable fixture\n")
        (contents / "MacOS/driscord_codec_probe").write_bytes(b"executable fixture\n")
        (contents / "MacOS/proxy").mkdir()
        (contents / "MacOS/proxy/sing-box").write_bytes(b"executable fixture\n")
        (contents / "Info.plist").write_bytes(plistlib.dumps({
            "CFBundleExecutable": "driscord_client", "NSMicrophoneUsageDescription": "Microphone",
            "NSCameraUsageDescription": "Camera", "NSScreenCaptureUsageDescription": "Screen",
            "NSPrincipalClass": "DriscordCefApplication",
        }))
        (contents / "PkgInfo").write_bytes(b"APPL????")
        for relative in (
            "MacOS/proxy/LICENSE",
            "Resources/qt.conf", "Resources/driscord.icns", "Resources/CEF-LICENSE.txt",
            "Resources/qml/QtQuick/qmldir", "Resources/qml/QtQuick/Controls/qmldir",
            "Resources/qml/QtQuick/Controls/Basic/qmldir", "Resources/qml/QtQuick/Effects/qmldir",
        ):
            path = contents / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()
        for relative in (
            "platforms/libqcocoa.dylib", "styles/libqmacstyle.dylib",
            "tls/libqsecuretransportbackend.dylib", "iconengines/libqsvgicon.dylib",
            "multimedia/libffmpegmediaplugin.dylib", "imageformats/libqgif.dylib", "imageformats/libqjpeg.dylib",
        ):
            path = contents / "PlugIns" / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"framework binary fixture\n")
        for name in ("libavcodec.61.dylib", "libavutil.59.dylib", "libswresample.5.dylib"):
            (contents / "Frameworks").mkdir(exist_ok=True)
            (contents / "Frameworks" / name).write_bytes(b"framework binary fixture\n")
        for name in ("QtCore", "QtGui", "QtQuick", "QtMultimedia", "QtWebSockets"):
            destination = contents / "Frameworks" / f"{name}.framework"
            shutil.copytree(self.framework, destination)
            (destination / "Versions/A/QtCore").rename(destination / f"Versions/A/{name}")
        cef = contents / "Frameworks/Chromium Embedded Framework.framework"
        cef.mkdir()
        (cef / "Chromium Embedded Framework").write_bytes(b"framework binary fixture\n")
        for relative in (
            "Resources/Info.plist",
            "Resources/resources.pak",
            "Resources/chrome_100_percent.pak",
            "Resources/chrome_200_percent.pak",
            "Resources/icudtl.dat",
            "Resources/v8_context_snapshot.arm64.bin",
            "Resources/en.lproj/locale.pak",
        ):
            path = cef / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"framework binary fixture\n")
        cef_root = self.root / "cef-sdk"
        shutil.copytree(cef, cef_root / "Release/Chromium Embedded Framework.framework", symlinks=True)
        for suffix in ("", " (Alerts)", " (GPU)", " (Plugin)", " (Renderer)"):
            helper_contents = contents / f"Frameworks/Driscord Helper{suffix}.app/Contents"
            (helper_contents / "MacOS").mkdir(parents=True)
            (helper_contents / "Info.plist").write_bytes(b"helper metadata fixture\n")
            (helper_contents / "MacOS" / f"Driscord Helper{suffix}").write_bytes(b"framework binary fixture\n")
        otool, lipo = self.inspection_tools()
        command = [
            "cmake", f"-DCPACK_TEMPORARY_INSTALL_DIRECTORY={stage}",
            f"-DCPACK_DRISCORD_PYTHON3={sys.executable}",
            f"-DCPACK_DRISCORD_OTOOL={otool}", f"-DCPACK_DRISCORD_LIPO={lipo}",
            f"-DCPACK_DRISCORD_CEF_ROOT={cef_root}",
            "-DCPACK_DRISCORD_MAC_BUNDLE=Driscord.app",
            "-P", str(ROOT / "cmake/packaging/VerifyPackageMacos.cmake"),
        ]
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        testing_stage = self.root / "testing-stage"
        testing_bundle = testing_stage / "Driscord Testing.app"
        testing_stage.mkdir()
        shutil.copytree(contents.parent, testing_bundle, symlinks=True)
        for suffix in ("", " (Alerts)", " (GPU)", " (Plugin)", " (Renderer)"):
            helpers = testing_bundle / "Contents/Frameworks"
            helper = helpers / f"Driscord Helper{suffix}.app"
            (helper / "Contents/MacOS" / f"Driscord Helper{suffix}").rename(
                helper / "Contents/MacOS" / f"Driscord Testing Helper{suffix}")
            helper.rename(helpers / f"Driscord Testing Helper{suffix}.app")
        testing_command = [
            "cmake", f"-DCPACK_TEMPORARY_INSTALL_DIRECTORY={testing_stage}",
            f"-DCPACK_DRISCORD_PYTHON3={sys.executable}",
            f"-DCPACK_DRISCORD_OTOOL={otool}", f"-DCPACK_DRISCORD_LIPO={lipo}",
            f"-DCPACK_DRISCORD_CEF_ROOT={cef_root}",
            "-DCPACK_DRISCORD_MAC_BUNDLE=Driscord Testing.app",
            "-P", str(ROOT / "cmake/packaging/VerifyPackageMacos.cmake"),
        ]
        result = subprocess.run(testing_command, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

        unsealed = contents / "Frameworks/QtCore.framework/Versions/A/Headers/unsealed.h"
        unsealed.write_bytes(b"unsealed\n")
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Unsealed development file", result.stderr)
        unsealed.unlink()
        (contents / "Resources/unwanted.prl").touch()
        result = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Development files leaked", result.stderr)


if __name__ == "__main__":
    unittest.main()
