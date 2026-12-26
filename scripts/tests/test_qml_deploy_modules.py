"""Run with python3 -m unittest discover -s scripts/tests -p test_qml_deploy_modules.py."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]


def deployed(name):
    text = (ROOT / "client/CMakeLists.txt").read_text()
    found = re.search(r"set\(" + name + r"\s+(.*?)\)", text, re.S)
    return set(found.group(1).split())


def imported():
    modules = {}
    for path in (ROOT / "client/qml").rglob("*.qml"):
        for module in re.findall(r"^import\s+(Qt[\w.]*)", path.read_text(), re.M):
            modules.setdefault(module.replace(".", "/"), path.relative_to(ROOT))
    return modules


class QmlDeployModulesTest(unittest.TestCase):
    def test_every_qt_qml_import_is_bundled_on_windows_and_macos(self):
        modules = imported()
        self.assertIn("QtQuick", modules)
        for name in ("_driscord_win_qml_modules", "_driscord_mac_qml_modules"):
            listed = deployed(name)
            missing = {module: str(path) for module, path in modules.items() if module not in listed}
            self.assertEqual(missing, {}, name + " lacks QML modules the client imports")


if __name__ == "__main__":
    unittest.main()
