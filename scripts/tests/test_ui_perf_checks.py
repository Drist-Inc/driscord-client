#!/usr/bin/env python3
"""Unit tests for scripts/check_qml_perf.py and scripts/check_cpp_ui_blocking.py."""

from __future__ import annotations

import io
import sys
import tempfile
import unittest
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path

SCRIPTS_DIR = Path(__file__).resolve().parent.parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import check_cpp_ui_blocking as cpp_lint  # noqa: E402
import check_qml_perf as qml_lint  # noqa: E402


class TestCheckQmlPerf(unittest.TestCase):
    def test_no_fbo_in_delegate_flags_layer_canvas_and_multieffect(self) -> None:
        src = (
            "import QtQuick\n"
            "ListView {\n"
            "    delegate: Item {\n"
            "        layer.enabled: true\n"
            "        Canvas { width: 16; height: 16 }\n"
            "        MultiEffect { source: parent }\n"
            "    }\n"
            "}\n"
        )
        violations = qml_lint.check_qml_source("views/List.qml", src)
        rules = [v.rule_id for v in violations]
        self.assertEqual(rules.count("no-fbo-in-delegate"), 3)
        self.assertEqual([v.line for v in violations], [4, 5, 6])

    def test_no_fbo_in_delegate_does_not_double_flag_layer_effect(self) -> None:
        src = (
            "import QtQuick\n"
            "ListView {\n"
            "    delegate: Item {\n"
            "        layer.enabled: true\n"
            "        layer.effect: MultiEffect {}\n"
            "    }\n"
            "}\n"
        )
        violations = qml_lint.check_qml_source("views/List.qml", src)
        self.assertEqual([v.rule_id for v in violations], ["no-fbo-in-delegate"])
        self.assertEqual(violations[0].line, 4)

    def test_no_fbo_in_delegate_ignores_explicit_false(self) -> None:
        src = (
            "import QtQuick\n"
            "ListView {\n"
            "    delegate: Item {\n"
            "        layer.enabled: false\n"
            "    }\n"
            "}\n"
        )
        self.assertEqual(qml_lint.check_qml_source("views/List.qml", src), [])

    def test_no_fbo_on_live_video_requires_radius_guard(self) -> None:
        bad = (
            "import QtQuick\n"
            "Rectangle {\n"
            "    layer.enabled: true\n"
            "    FusedVideoOutput {}\n"
            "}\n"
        )
        bad_v = qml_lint.check_qml_source("calls/Surface.qml", bad)
        self.assertEqual([v.rule_id for v in bad_v], ["no-fbo-on-live-video"])
        self.assertEqual(bad_v[0].line, 3)

        bad_vo = (
            "import QtQuick\n"
            "Item {\n"
            "    layer.enabled: GraphicsInfo.api !== GraphicsInfo.Software\n"
            "    VideoOutput {}\n"
            "}\n"
        )
        self.assertEqual(
            [v.rule_id for v in qml_lint.check_qml_source("calls/Surface2.qml", bad_vo)],
            ["no-fbo-on-live-video"],
        )

        good = (
            "import QtQuick\n"
            "Rectangle {\n"
            "    layer.enabled: root.radius > 0 && GraphicsInfo.api !== GraphicsInfo.Software\n"
            "    FusedVideoOutput {}\n"
            "}\n"
        )
        self.assertEqual(qml_lint.check_qml_source("calls/Surface.qml", good), [])

    def test_async_image_in_delegate_allows_icons_and_async_true(self) -> None:
        src = (
            "import QtQuick\n"
            "ListView {\n"
            "    delegate: Item {\n"
            '        Image { source: "qrc:/icons/mic.svg" }\n'
            "        Image { source: model.avatarUrl; asynchronous: true }\n"
            "        Image { source: model.avatarUrl }\n"
            "        Image { source: model.bannerUrl; asynchronous: false }\n"
            "    }\n"
            "}\n"
        )
        violations = qml_lint.check_qml_source("views/Feed.qml", src)
        self.assertEqual([v.rule_id for v in violations], ["async-image-in-delegate", "async-image-in-delegate"])
        self.assertEqual([v.line for v in violations], [6, 7])

    def test_no_unbounded_repeater_checks_terminal_model_and_allows_slice(self) -> None:
        src = (
            "import QtQuick\n"
            "Column {\n"
            "    Repeater { model: root.messages.conversations; Item {} }\n"
            "    Repeater { model: root.messages.blockedUsers; Item {} }\n"
            "    Repeater { model: root.participants.slice(0, 3); Item {} }\n"
            "    Repeater { model: call.visibleTiles; Item {} }\n"
            "}\n"
        )
        violations = qml_lint.check_qml_source("views/Panel.qml", src)
        self.assertEqual([v.rule_id for v in violations], ["no-unbounded-repeater", "no-unbounded-repeater"])
        self.assertEqual([v.line for v in violations], [3, 6])

    def test_selectable_label_immediate_handles_default_false_and_true(self) -> None:
        omitted = (
            "import QtQuick\n"
            "Item {\n"
            "    SelectableLabel { onActivated: open() }\n"
            "}\n"
        )
        self.assertEqual(
            [v.rule_id for v in qml_lint.check_qml_source("views/A.qml", omitted, selectable_default_immediate=False)],
            ["selectable-label-immediate"],
        )
        self.assertEqual(
            qml_lint.check_qml_source("views/A.qml", omitted, selectable_default_immediate=True),
            [],
        )

        explicit_false = (
            "import QtQuick\n"
            "Item {\n"
            "    SelectableLabel { activateImmediately: false; onActivated: open() }\n"
            "}\n"
        )
        self.assertEqual(
            [
                v.rule_id
                for v in qml_lint.check_qml_source("views/B.qml", explicit_false, selectable_default_immediate=True)
            ],
            ["selectable-label-immediate"],
        )

        explicit_true = (
            "import QtQuick\n"
            "Item {\n"
            "    SelectableLabel { activateImmediately: true; onActivated: open() }\n"
            "}\n"
        )
        self.assertEqual(
            qml_lint.check_qml_source("views/C.qml", explicit_true, selectable_default_immediate=False),
            [],
        )

    def test_no_layout_size_animation(self) -> None:
        hot_src = (
            "import QtQuick\n"
            "Rectangle {\n"
            "    Behavior on width { NumberAnimation { duration: 150 } }\n"
            "    Behavior on height { NumberAnimation { duration: 150 } }\n"
            "}\n"
        )
        violations = qml_lint.check_qml_source("servers/Sidebar.qml", hot_src)
        self.assertEqual([v.rule_id for v in violations], ["no-layout-size-animation", "no-layout-size-animation"])

        layered_src = (
            "import QtQuick\n"
            "Rectangle {\n"
            "    layer.enabled: true\n"
            "    Behavior on width { NumberAnimation { duration: 120 } }\n"
            "}\n"
        )
        self.assertEqual(
            [v.rule_id for v in qml_lint.check_qml_source("settings/Card.qml", layered_src)],
            ["no-layout-size-animation"],
        )

        # Non-hot directory without layer.enabled is allowed.
        self.assertEqual(qml_lint.check_qml_source("settings/Card.qml", hot_src), [])

    def test_bounded_fast_timer(self) -> None:
        src = (
            "import QtQuick\n"
            "Item {\n"
            "    Timer { interval: 16; repeat: true; running: true }\n"
            "    Timer { interval: 16; repeat: true; running: root.visible }\n"
            "    Timer { interval: 250; repeat: true; running: true }\n"
            "    Timer { interval: 16; repeat: false; running: true }\n"
            "}\n"
        )
        violations = qml_lint.check_qml_source("views/T.qml", src)
        self.assertEqual([v.rule_id for v in violations], ["bounded-fast-timer"])
        self.assertEqual(violations[0].line, 3)

    def test_no_deferred_menu_action(self) -> None:
        src = (
            "import QtQuick\n"
            "Popup {\n"
            "    onClosed: {\n"
            "        const action = root.then;\n"
            "        root.then = 0;\n"
            "    }\n"
            "}\n"
        )
        violations = qml_lint.check_qml_source("views/Menu.qml", src)
        self.assertEqual([v.rule_id for v in violations], ["no-deferred-menu-action"])
        self.assertEqual(violations[0].line, 5)

        safe = (
            "import QtQuick\n"
            "Popup {\n"
            "    onClosed: root.resetState()\n"
            "}\n"
        )
        self.assertEqual(qml_lint.check_qml_source("views/Menu.qml", safe), [])

    def test_reuse_items_constant(self) -> None:
        src = (
            "import QtQuick\n"
            "Item {\n"
            "    ListView { reuseItems: !menu.visible }\n"
            "    GridView { reuseItems: root.visible }\n"
            "    ListView { reuseItems: true }\n"
            "    GridView { reuseItems: false }\n"
            "}\n"
        )
        violations = qml_lint.check_qml_source("views/L.qml", src)
        self.assertEqual([v.rule_id for v in violations], ["reuse-items-constant", "reuse-items-constant"])
        self.assertEqual([v.line for v in violations], [3, 4])

    def test_ignores_comments_strings_and_regex_literals(self) -> None:
        src = (
            "import QtQuick\n"
            "Item {\n"
            "    // ListView { reuseItems: !menu.visible }\n"
            "    /* Timer { interval: 16; repeat: true; running: true } */\n"
            '    property string fake: "https://example.com ListView { delegate: Item { Canvas {} } }"\n'
            "    property var rx: /^https?:\\/\\//i\n"
            "    ListView { reuseItems: true }\n"
            "}\n"
        )
        self.assertEqual(qml_lint.check_qml_source("views/Clean.qml", src), [])

    def test_directory_scan_allowlist_and_cli_exit_codes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            qml_dir = root / "client" / "qml" / "views"
            qml_dir.mkdir(parents=True)
            bad_file = qml_dir / "Bad.qml"
            bad_file.write_text(
                "import QtQuick\nListView { reuseItems: !menu.visible }\n",
                encoding="utf-8",
            )

            violations, unused = qml_lint.scan_qml_directory(root, allowlist={})
            self.assertEqual(len(violations), 1)
            self.assertEqual(violations[0].format(), "views/Bad.qml:2: [reuse-items-constant] ListView.reuseItems must be a constant boolean, got '!menu.visible'")
            self.assertEqual(unused, [])

            # Allowlisted entry suppresses violation.
            allow = {("views/Bad.qml", "reuse-items-constant"): "intentional"}
            v2, u2 = qml_lint.scan_qml_directory(root, allowlist=allow, strict_allowlist=True)
            self.assertEqual(v2, [])
            self.assertEqual(u2, [])

            # Stale allowlist fails only when strict_allowlist=True.
            stale = {
                ("views/Bad.qml", "reuse-items-constant"): "intentional",
                ("views/Ghost.qml", "bounded-fast-timer"): "stale",
            }
            v_nonstrict, u_nonstrict = qml_lint.scan_qml_directory(root, allowlist=stale, strict_allowlist=False)
            self.assertEqual(v_nonstrict, [])
            self.assertEqual(u_nonstrict, [("views/Ghost.qml", "bounded-fast-timer")])

            v_strict, _ = qml_lint.scan_qml_directory(root, allowlist=stale, strict_allowlist=True)
            self.assertEqual([v.rule_id for v in v_strict], ["stale-allowlist"])

            # CLI returns 1 on violation and prints file:line: [rule-id].
            err = io.StringIO()
            with redirect_stderr(err):
                rc = qml_lint.main(["--root", str(root)])
            self.assertEqual(rc, 1)
            self.assertIn("views/Bad.qml:2: [reuse-items-constant]", err.getvalue())

            # Fix file -> CLI returns 0.
            bad_file.write_text("import QtQuick\nListView { reuseItems: true }\n", encoding="utf-8")
            out = io.StringIO()
            with redirect_stdout(out):
                rc_ok = qml_lint.main(["--root", str(root)])
            self.assertEqual(rc_ok, 0)


class TestCheckCppUiBlocking(unittest.TestCase):
    def test_no_nested_event_loop(self) -> None:
        src = (
            "void f() {\n"
            "    QEventLoop loop;\n"
            "    loop.exec();\n"
            "    QCoreApplication::processEvents();\n"
            "}\n"
        )
        violations = cpp_lint.check_cpp_source("app/Foo.cpp", src)
        self.assertEqual([v.rule_id for v in violations], ["no-nested-event-loop", "no-nested-event-loop"])
        self.assertEqual(sorted(v.line for v in violations), [3, 4])

    def test_no_blocking_wait(self) -> None:
        src = (
            "void f() {\n"
            "    p.waitForFinished(100);\n"
            "    s.waitForReadyRead(100);\n"
            "    s.waitForConnected(100);\n"
            "    s.waitForBytesWritten(100);\n"
            "    run_and_wait();\n"
            "    QThread::msleep(10);\n"
            "    QThread::sleep(1);\n"
            "    std::this_thread::sleep_for(std::chrono::milliseconds(5));\n"
            "    QMetaObject::invokeMethod(o, fn, Qt::BlockingQueuedConnection);\n"
            "}\n"
        )
        violations = cpp_lint.check_cpp_source("app/Wait.cpp", src)
        self.assertEqual(len(violations), 9)
        self.assertTrue(all(v.rule_id == "no-blocking-wait" for v in violations))

    def test_no_gpu_stall(self) -> None:
        src = (
            "void f() {\n"
            "    gl->glFinish();\n"
            "    Sleep(0);\n"
            "}\n"
        )
        violations = cpp_lint.check_cpp_source("media/Gpu.cpp", src)
        self.assertEqual([v.rule_id for v in violations], ["no-gpu-stall", "no-gpu-stall"])
        self.assertEqual([v.line for v in violations], [2, 3])

    def test_no_sync_disk_commit_including_companion_header(self) -> None:
        header = "class Store { QSaveFile m_out; QSettings m_cfg; };\n"
        src = (
            "void Store::flush() {\n"
            "    m_out.commit();\n"
            "    m_cfg.sync();\n"
            "    QDir(p).removeRecursively();\n"
            "    QProcess::execute(cmd, args);\n"
            "    auto n = QNetworkInterface::allInterfaces();\n"
            "}\n"
        )
        violations = cpp_lint.check_cpp_source("storage/Store.cpp", src, companion_header=header)
        self.assertEqual(len(violations), 5)
        self.assertTrue(all(v.rule_id == "no-sync-disk-commit" for v in violations))

    def test_no_sync_image_codec_exempts_threadpool_and_qpainter(self) -> None:
        src = (
            "void uiFunc() {\n"
            "    QPainter painter;\n"
            "    painter.save();\n"
            "    QImage img;\n"
            '    img.save("/tmp/x.png", "PNG");\n'
            "    decode_image_sandboxed(span);\n"
            "    QThreadPool::globalInstance()->start([=] {\n"
            "        QImage bg;\n"
            '        bg.save("/tmp/ok.png", "PNG");\n'
            "        decode_image_sandboxed(span);\n"
            "    });\n"
            "}\n"
        )
        violations = cpp_lint.check_cpp_source("data/Img.cpp", src)
        self.assertEqual([v.rule_id for v in violations], ["no-sync-image-codec", "no-sync-image-codec"])
        self.assertEqual(sorted(v.line for v in violations), [5, 6])

    def test_no_data_changed_without_roles(self) -> None:
        src = (
            "void wire() {\n"
            "    connect(m, &QAbstractItemModel::dataChanged, this, [this] { rebuild(); });\n"
            "    connect(m, &QAbstractItemModel::dataChanged, this, [this](const QModelIndex&, const QModelIndex&) { rebuild(); });\n"
            "    connect(m, &QAbstractItemModel::dataChanged, this, &Panel::rebuild);\n"
            "    connect(m, &QAbstractItemModel::dataChanged, this, [this](const QModelIndex&, const QModelIndex&, const QList<int>& roles) { filter(roles); });\n"
            "    connect(m, &QAbstractItemModel::dataChanged, this, &Panel::onDataChanged);\n"
            "}\n"
        )
        violations = cpp_lint.check_cpp_source("calls/Panel.cpp", src)
        self.assertEqual(len(violations), 3)
        self.assertEqual([v.line for v in violations], [2, 3, 4])

    def test_ignores_comments_strings_raw_strings_and_digit_separators(self) -> None:
        src = (
            "// QCoreApplication::processEvents(); glFinish(); Sleep(0);\n"
            "/* QThread::msleep(10); QSaveFile f; f.commit(); */\n"
            'const char* msg = "waitForFinished removeRecursively decode_image_sandboxed";\n'
            'const char* raw = R"tag(QEventLoop::exec(); QSettings::sync();)tag";\n'
            "constexpr int timeout = 30'000;\n"
            "void safe() { return; }\n"
        )
        self.assertEqual(cpp_lint.check_cpp_source("app/Clean.cpp", src), [])

    def test_worker_exempt_files_and_cli_exit_codes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            app_dir = root / "client" / "app" / "storage"
            app_dir.mkdir(parents=True)
            # Worker-exempt filename is skipped.
            (app_dir / "EncryptedCache.cpp").write_text(
                "void f() { QSaveFile f; f.commit(); QThread::msleep(5); }\n",
                encoding="utf-8",
            )
            # Non-exempt GUI file is scanned.
            gui_file = app_dir / "UiPanel.cpp"
            gui_file.write_text("void f() { glFinish(); }\n", encoding="utf-8")

            err = io.StringIO()
            with redirect_stderr(err):
                rc = cpp_lint.main(["--root", str(root)])
            self.assertEqual(rc, 1)
            self.assertIn("storage/UiPanel.cpp:1: [no-gpu-stall]", err.getvalue())

            # Allowlist suppresses it; stale entry fails in strict mode.
            allow = {("storage/UiPanel.cpp", "no-gpu-stall"): "ok"}
            v, u = cpp_lint.scan_cpp_directory(root, allowlist=allow, strict_allowlist=True)
            self.assertEqual(v, [])
            self.assertEqual(u, [])

            gui_file.write_text("void f() {}\n", encoding="utf-8")
            out = io.StringIO()
            with redirect_stdout(out):
                rc_ok = cpp_lint.main(["--root", str(root)])
            self.assertEqual(rc_ok, 0)


if __name__ == "__main__":
    unittest.main()
