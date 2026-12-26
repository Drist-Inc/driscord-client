import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
MODULE = ROOT / "cmake/packaging/StageCefModuleResources.cmake"


@unittest.skipIf(os.name == "nt", "The Linux bundle uses POSIX resource links")
class CefModuleResourcesTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="driscord-cef-layout-")
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.runtime = self.root / "bin/cef"
        self.runtime.mkdir(parents=True)
        self.resources = ["icudtl.dat", "resources.pak", "chrome_100_percent.pak",
                          "chrome_200_percent.pak", "v8_context_snapshot.bin", "locales"]
        for name in self.resources[:-1]:
            (self.runtime / name).write_bytes(name.encode())
        (self.runtime / "locales").mkdir()
        (self.runtime / "locales/en-US.pak").write_bytes(b"locale data")

    def stage(self, resources=None):
        script = self.root / "stage.cmake"
        entries = ";".join(self.resources if resources is None else resources)
        script.write_text(
            f'include("{MODULE.as_posix()}")\n'
            f'driscord_stage_cef_module_resources("{self.root.as_posix()}" '
            f'"bin/cef" "lib" "{entries}")\n',
            encoding="utf-8",
        )
        return subprocess.run(["cmake", "-P", str(script)], capture_output=True, text=True)

    def test_early_module_lookups_resolve_the_same_resource_bytes(self):
        self.assertFalse((self.root / "lib/icudtl.dat").exists())
        result = self.stage()
        self.assertEqual(result.returncode, 0, result.stderr)
        for name in self.resources[:-1]:
            target = self.root / "lib" / name
            self.assertTrue(target.is_symlink(), name)
            self.assertFalse(Path(os.readlink(target)).is_absolute(), name)
            self.assertEqual(target.read_bytes(), (self.runtime / name).read_bytes())
        self.assertEqual((self.root / "lib/locales/en-US.pak").read_bytes(), b"locale data")
        result = self.stage()
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_missing_canonical_resource_fails_the_package(self):
        (self.runtime / "icudtl.dat").unlink()
        result = self.stage()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Missing installed CEF resource", result.stderr)

    def test_different_existing_module_file_is_not_overwritten(self):
        (self.root / "lib").mkdir()
        collision = self.root / "lib/icudtl.dat"
        collision.write_bytes(b"preexisting data")
        result = self.stage()
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(collision.read_bytes(), b"preexisting data")

    def test_resource_entry_cannot_escape_its_bundle(self):
        result = self.stage(["../outside"])
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("Invalid CEF resource entry", result.stderr)


if __name__ == "__main__":
    unittest.main()
