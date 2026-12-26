#!/usr/bin/env python3
"""Deterministic static C++ UI-thread blocking and GPU-stall guardrail linter."""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

CPP_EXTENSIONS = frozenset({".h", ".hpp", ".cpp", ".mm"})

# Explicitly classified worker-thread, CLI, and benchmark files exempt from GUI-thread rules.
WORKER_EXEMPT_FILES = frozenset(
    {
        "SecureStoreWorker.cpp",
        "EncryptedCache.cpp",
        "LogArchive.cpp",
        "ActivityRuntimeBroker.cpp",
        "SpacesResourceCache.cpp",
        "AvatarImageProvider.cpp",
        "AvatarTintProvider.cpp",
        "PreviewImages.cpp",
        "CameraEffects.cpp",
        "JsonDecoder.cpp",
        "CefActivitySmoke.cpp",
        "preview_main.cpp",
        "BenchRunner.cpp",
    }
)

# Explicit baseline allowlist: (relative_path_from_client_app, rule_id) -> justification.
# Tracks 1 and 2 clean up UI-thread stalls in parallel; run with --strict-allowlist
# after integration to prune stale entries down to justified startup/shutdown exceptions.
ALLOWLIST: dict[tuple[str, str], str] = {
    ("activities/cef/CefActivityRuntime.cpp", "no-blocking-wait"): "Startup/install permissions helper process on QThreadPool",
    ("activities/cef/CefActivityRuntime.cpp", "no-nested-event-loop"): "Shutdown closingLoop waiting for CEF browser close after app.exec()",
    ("app/AppearanceSettings.cpp", "no-sync-disk-commit"): "Explicit user preset import/export file commit",
    ("app/InviteProtocol.cpp", "no-sync-disk-commit"): "Startup OS protocol registration sync",
    ("app/LinuxInviteProtocol.cpp", "no-sync-disk-commit"): "Startup desktop file registration commit",
    ("app/Logging.cpp", "no-sync-disk-commit"): "Startup diagnostic marker file commit",
    ("app/NetworkWatcher.cpp", "no-sync-disk-commit"): "QNetworkInterface::allInterfaces executed inside QThreadPool runnable",
    ("app/main.cpp", "no-sync-disk-commit"): "macOS startup privacy grant migration before UI launch",
    ("calls/Tiles.cpp", "no-data-changed-without-roles"): "Tiles::forward filters roles explicitly inside its slot",
    ("data/AttachmentCache.cpp", "no-sync-disk-commit"): "Synchronous helper kept for unit tests; production uses storeVideoPosterAsync",
    ("data/AttachmentCache.cpp", "no-sync-image-codec"): "Image validation helper invoked from QThreadPool in production",
    ("data/ChatFeedModel.cpp", "no-data-changed-without-roles"): "ChatFeedModel forwards source dataChanged to feed views",
    ("data/UserModels.cpp", "no-sync-image-codec"): "Avatar reel JPEG encoding helper invoked from QThreadPool worker",
    ("spaces/SpaceCanvas.cpp", "no-sync-image-codec"): "Artwork decode fallback when not yet in background decoded cache",
    ("spaces/SpacesDocuments.cpp", "no-sync-disk-commit"): "Space document commit invoked from QThreadPool worker",
    ("storage/NativeKeychain.cpp", "no-sync-disk-commit"): "Storage helper settings sync invoked from storage worker",
    ("testing/TestControlServer.cpp", "no-sync-image-codec"): "Test-only HTTP /ui/screenshot PNG encoding",
    ("update/UpdateManager.cpp", "no-sync-disk-commit"): "Pre-restart update preference sync",
}


@dataclass(frozen=True)
class Violation:
    rel_path: str
    line: int
    rule_id: str
    message: str

    def format(self) -> str:
        return f"{self.rel_path}:{self.line}: [{self.rule_id}] {self.message}"


def mask_cpp_source(source: str) -> str:
    """Strip C++ comments and string/char/raw-string literals while preserving line numbers."""
    n = len(source)
    out = list(source)
    i = 0

    while i < n:
        ch = source[i]

        # Line comment //
        if ch == "/" and i + 1 < n and source[i + 1] == "/":
            out[i] = " "
            out[i + 1] = " "
            i += 2
            while i < n and source[i] != "\n":
                out[i] = " "
                i += 1
            continue

        # Block comment /* ... */
        if ch == "/" and i + 1 < n and source[i + 1] == "*":
            out[i] = " "
            out[i + 1] = " "
            i += 2
            while i < n:
                if source[i] == "*" and i + 1 < n and source[i + 1] == "/":
                    out[i] = " "
                    out[i + 1] = " "
                    i += 2
                    break
                if source[i] != "\n":
                    out[i] = " "
                i += 1
            continue

        # Raw string literal: R"delim(...)delim" (with optional u8/u/U/L prefix already passed)
        if ch == "R" and i + 1 < n and source[i + 1] == '"':
            # Verify R is not part of an identifier (e.g. fooR"")
            if i == 0 or not (source[i - 1].isalnum() or source[i - 1] == "_"):
                paren = source.find("(", i + 2)
                if paren != -1 and paren - (i + 2) <= 16:
                    delim = source[i + 2 : paren]
                    if "\n" not in delim and " " not in delim and ")" not in delim:
                        closing = ")" + delim + '"'
                        end_idx = source.find(closing, paren + 1)
                        if end_idx != -1:
                            end_pos = end_idx + len(closing)
                            for k in range(i + 2, end_pos - 1):
                                if source[k] != "\n":
                                    out[k] = " "
                            i = end_pos
                            continue

        # Standard string or char literal
        if ch in ('"', "'"):
            # Skip C++14 digit separators like 30'000
            if ch == "'" and i > 0 and source[i - 1].isdigit():
                i += 1
                continue
            quote = ch
            i += 1
            while i < n:
                c = source[i]
                if c == "\\":
                    out[i] = " "
                    if i + 1 < n:
                        if source[i + 1] != "\n":
                            out[i + 1] = " "
                        i += 2
                    else:
                        i += 1
                    continue
                if c == quote:
                    i += 1
                    break
                if c == "\n":
                    break
                out[i] = " "
                i += 1
            continue

        i += 1

    return "".join(out)


def _line_of_offset(source: str, offset: int) -> int:
    return source.count("\n", 0, offset) + 1


def _find_worker_lambda_ranges(masked: str) -> list[tuple[int, int]]:
    """Find character ranges of bodies passed to QThreadPool::start / QtConcurrent::run / std::thread."""
    ranges: list[tuple[int, int]] = []
    dispatch_re = re.compile(
        r"\b(?:QThreadPool\s*::\s*globalInstance\s*\(\s*\)\s*->\s*start"
        r"|QtConcurrent\s*::\s*run"
        r"|QRunnable\s*::\s*create"
        r"|std\s*::\s*j?thread)\s*\("
    )
    n = len(masked)
    for m in dispatch_re.finditer(masked):
        start = m.end() - 1
        depth = 0
        i = start
        while i < n:
            c = masked[i]
            if c == "(":
                depth += 1
            elif c == ")":
                depth -= 1
                if depth == 0:
                    ranges.append((start, i))
                    break
            i += 1
    return ranges


def _in_any_range(pos: int, ranges: list[tuple[int, int]]) -> bool:
    return any(a <= pos <= b for a, b in ranges)


def _collect_typed_vars(masked: str, type_name: str) -> set[str]:
    """Collect variable identifiers declared with a given Qt/C++ type."""
    pattern = re.compile(
        rf"\b{re.escape(type_name)}\b(?:\s*[*&]\s*|\s+)([A-Za-z_][A-Za-z0-9_]*)\b"
    )
    return {m.group(1) for m in pattern.finditer(masked)}


_NESTED_LOOP_DIRECT_RE = re.compile(
    r"\b(?:QEventLoop\s*::\s*exec|processEvents)\s*\("
)

_BLOCKING_WAIT_RE = re.compile(
    r"\b("
    r"waitForFinished"
    r"|waitForReadyRead"
    r"|waitForConnected"
    r"|waitForBytesWritten"
    r"|run_and_wait"
    r"|QThread\s*::\s*m?sleep"
    r"|std\s*::\s*this_thread\s*::\s*sleep_for"
    r"|BlockingQueuedConnection"
    r")\b"
)

_GPU_STALL_RE = re.compile(r"\b(glFinish\s*\(|Sleep\s*\(\s*0\s*\))")

_SYNC_DISK_DIRECT_RE = re.compile(
    r"\b("
    r"QSaveFile\s*::\s*commit\s*\("
    r"|QSettings\s*::\s*sync\s*\("
    r"|removeRecursively\s*\("
    r"|QProcess\s*::\s*execute\s*\("
    r"|QNetworkInterface\s*::\s*allInterfaces\s*\("
    r")"
)

_SYNC_IMAGE_DIRECT_RE = re.compile(
    r"\b(decode_image_sandboxed\s*\(|QImage\s*::\s*save\s*\()"
)

_CONNECT_START_RE = re.compile(r"\bconnect\s*\(")
_DATA_CHANGED_SIGNAL_RE = re.compile(r"&\s*QAbstractItemModel\s*::\s*dataChanged\b")


def _extract_balanced_call_args(masked: str, open_paren_pos: int) -> tuple[str, int] | None:
    """Extract balanced parenthesized argument string starting at '('."""
    depth = 0
    n = len(masked)
    i = open_paren_pos
    while i < n:
        c = masked[i]
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return masked[open_paren_pos + 1 : i], i
        i += 1
    return None


def _check_data_changed_connect(args: str) -> bool:
    """Return True if a dataChanged connect ignores roles (0-arg handler or non-role slot)."""
    sig_m = _DATA_CHANGED_SIGNAL_RE.search(args)
    if not sig_m:
        return False
    after = args[sig_m.end() :]
    # Lambda with parameter list: if it takes 3 arguments (topLeft, bottomRight, roles), OK.
    lambda_m = re.search(r"\[[^\]]*\]\s*\(([^)]*)\)", after)
    if lambda_m:
        params = [p.strip() for p in lambda_m.group(1).split(",") if p.strip()]
        return len(params) < 3
    # Lambda without parameter list `[this] { ... }` -> 0-arg lambda -> flag.
    if re.search(r"\[[^\]]*\]\s*\{", after):
        return True
    # Allow explicit role-forwarding/handling slots.
    if re.search(r"&\s*[A-Za-z0-9_:]+\s*::\s*(?:onDataChanged|handleDataChanged|dataChanged)\b", after):
        return False
    return True


def check_cpp_source(
    rel_path: str,
    source: str,
    *,
    companion_header: str = "",
) -> list[Violation]:
    """Run all UI-thread blocking static rules on a single C++ source/header."""
    masked = mask_cpp_source(source)
    header_masked = mask_cpp_source(companion_header) if companion_header else ""
    combined_decls = header_masked + "\n" + masked
    worker_ranges = _find_worker_lambda_ranges(masked)
    violations: list[Violation] = []

    # Rule 1: no-nested-event-loop
    for m in _NESTED_LOOP_DIRECT_RE.finditer(masked):
        if _in_any_range(m.start(), worker_ranges):
            continue
        violations.append(
            Violation(
                rel_path,
                _line_of_offset(source, m.start()),
                "no-nested-event-loop",
                f"nested event loop call '{m.group(0).strip()}' re-enters UI dispatch and causes reentrancy stalls",
            )
        )
    event_loop_vars = _collect_typed_vars(combined_decls, "QEventLoop")
    if event_loop_vars:
        loop_exec_re = re.compile(
            r"\b(" + "|".join(re.escape(v) for v in sorted(event_loop_vars)) + r")\s*(?:\.|->)\s*exec\s*\("
        )
        for m in loop_exec_re.finditer(masked):
            if _in_any_range(m.start(), worker_ranges):
                continue
            violations.append(
                Violation(
                    rel_path,
                    _line_of_offset(source, m.start()),
                    "no-nested-event-loop",
                    f"QEventLoop::exec() via '{m.group(1)}.exec(' creates a nested UI event loop",
                )
            )

    # Rule 2: no-blocking-wait
    for m in _BLOCKING_WAIT_RE.finditer(masked):
        if _in_any_range(m.start(), worker_ranges):
            continue
        violations.append(
            Violation(
                rel_path,
                _line_of_offset(source, m.start()),
                "no-blocking-wait",
                f"blocking wait '{m.group(1)}' on GUI thread stalls frame presentation",
            )
        )

    # Rule 3: no-gpu-stall
    for m in _GPU_STALL_RE.finditer(masked):
        violations.append(
            Violation(
                rel_path,
                _line_of_offset(source, m.start()),
                "no-gpu-stall",
                f"GPU/CPU synchronization stall '{m.group(1).strip()}' blocks pipeline throughput",
            )
        )

    # Rule 4: no-sync-disk-commit
    for m in _SYNC_DISK_DIRECT_RE.finditer(masked):
        if _in_any_range(m.start(), worker_ranges):
            continue
        violations.append(
            Violation(
                rel_path,
                _line_of_offset(source, m.start()),
                "no-sync-disk-commit",
                f"synchronous disk/process/interface call '{m.group(1).strip()}' on GUI thread",
            )
        )
    save_file_vars = _collect_typed_vars(combined_decls, "QSaveFile")
    if save_file_vars:
        commit_re = re.compile(
            r"\b(" + "|".join(re.escape(v) for v in sorted(save_file_vars)) + r")\s*(?:\.|->)\s*commit\s*\("
        )
        for m in commit_re.finditer(masked):
            if _in_any_range(m.start(), worker_ranges):
                continue
            violations.append(
                Violation(
                    rel_path,
                    _line_of_offset(source, m.start()),
                    "no-sync-disk-commit",
                    f"QSaveFile::commit() via '{m.group(1)}.commit(' performs synchronous fsync on GUI thread",
                )
            )
    settings_vars = _collect_typed_vars(combined_decls, "QSettings")
    if settings_vars:
        sync_re = re.compile(
            r"\b(" + "|".join(re.escape(v) for v in sorted(settings_vars)) + r")\s*(?:\.|->)\s*sync\s*\("
        )
        for m in sync_re.finditer(masked):
            if _in_any_range(m.start(), worker_ranges):
                continue
            violations.append(
                Violation(
                    rel_path,
                    _line_of_offset(source, m.start()),
                    "no-sync-disk-commit",
                    f"QSettings::sync() via '{m.group(1)}.sync(' performs synchronous disk flush on GUI thread",
                )
            )

    # Rule 5: no-sync-image-codec
    for m in _SYNC_IMAGE_DIRECT_RE.finditer(masked):
        if _in_any_range(m.start(), worker_ranges):
            continue
        violations.append(
            Violation(
                rel_path,
                _line_of_offset(source, m.start()),
                "no-sync-image-codec",
                f"synchronous image codec '{m.group(1).strip()}' on GUI thread outside worker pool",
            )
        )
    image_vars = _collect_typed_vars(combined_decls, "QImage")
    if image_vars:
        img_save_re = re.compile(
            r"\b(" + "|".join(re.escape(v) for v in sorted(image_vars)) + r")\s*(?:\.|->)\s*save\s*\("
        )
        for m in img_save_re.finditer(masked):
            if _in_any_range(m.start(), worker_ranges):
                continue
            violations.append(
                Violation(
                    rel_path,
                    _line_of_offset(source, m.start()),
                    "no-sync-image-codec",
                    f"QImage::save() via '{m.group(1)}.save(' encodes image synchronously on GUI thread",
                )
            )

    # Rule 6: no-data-changed-without-roles
    for m in _CONNECT_START_RE.finditer(masked):
        extracted = _extract_balanced_call_args(masked, m.end() - 1)
        if extracted is None:
            continue
        args, _ = extracted
        if _check_data_changed_connect(args):
            violations.append(
                Violation(
                    rel_path,
                    _line_of_offset(source, m.start()),
                    "no-data-changed-without-roles",
                    "QAbstractItemModel::dataChanged connected without role filtering; filter roles to avoid full model rebuilds",
                )
            )

    return violations


def scan_cpp_directory(
    root_dir: Path,
    *,
    allowlist: dict[tuple[str, str], str] | None = None,
    strict_allowlist: bool = False,
) -> tuple[list[Violation], list[tuple[str, str]]]:
    """Scan client/app C++ files for UI-thread blocking violations."""
    app_dir = root_dir / "client" / "app" if (root_dir / "client" / "app").is_dir() else root_dir
    active_allowlist = ALLOWLIST if allowlist is None else allowlist

    raw_violations: list[Violation] = []
    for path in sorted(app_dir.rglob("*")):
        if not path.is_file() or path.suffix not in CPP_EXTENSIONS:
            continue
        if path.name in WORKER_EXEMPT_FILES:
            continue
        rel_path = path.relative_to(app_dir).as_posix()
        source = path.read_text(encoding="utf-8")
        companion_header = ""
        if path.suffix in {".cpp", ".mm"}:
            for hdr_ext in (".h", ".hpp"):
                hdr = path.with_suffix(hdr_ext)
                if hdr.is_file():
                    companion_header = hdr.read_text(encoding="utf-8")
                    break
        raw_violations.extend(
            check_cpp_source(rel_path, source, companion_header=companion_header)
        )

    matched_keys: set[tuple[str, str]] = set()
    kept: list[Violation] = []
    for v in raw_violations:
        key = (v.rel_path, v.rule_id)
        if key in active_allowlist:
            matched_keys.add(key)
        else:
            kept.append(v)

    unused = sorted(set(active_allowlist.keys()) - matched_keys)
    if strict_allowlist:
        for rel_path, rule_id in unused:
            kept.append(
                Violation(
                    rel_path,
                    1,
                    "stale-allowlist",
                    f"allowlist entry ({rel_path}, {rule_id}) matched no violations; remove it",
                )
            )
    return kept, unused


def run_self_test(root_dir: Path) -> int:
    """Verify every C++ rule on synthetic cases and check the repository baseline."""
    cases: list[tuple[str, str, str]] = [
        ("ui/BadLoop.cpp", "void f() { QEventLoop loop; loop.exec(); }\n", "no-nested-event-loop"),
        ("ui/BadProc.cpp", "void f() { QCoreApplication::processEvents(); }\n", "no-nested-event-loop"),
        ("ui/BadWait.cpp", "void f() { proc.waitForFinished(1000); }\n", "no-blocking-wait"),
        ("ui/BadSleep.cpp", "void f() { QThread::msleep(50); }\n", "no-blocking-wait"),
        ("ui/BadConn.cpp", "void f() { connect(a, &A::s, b, &B::t, Qt::BlockingQueuedConnection); }\n", "no-blocking-wait"),
        ("ui/BadGl.cpp", "void f() { fn->glFinish(); }\n", "no-gpu-stall"),
        ("ui/BadWin.cpp", "void f() { Sleep(0); }\n", "no-gpu-stall"),
        ("ui/BadCommit.cpp", "void f() { QSaveFile file(p); file.commit(); }\n", "no-sync-disk-commit"),
        ("ui/BadSync.cpp", "void f() { QSettings cfg; cfg.sync(); }\n", "no-sync-disk-commit"),
        ("ui/BadRm.cpp", "void f() { QDir(d).removeRecursively(); }\n", "no-sync-disk-commit"),
        ("ui/BadNet.cpp", "void f() { auto xs = QNetworkInterface::allInterfaces(); }\n", "no-sync-disk-commit"),
        ("ui/BadCodec.cpp", "void f() { decode_image_sandboxed(data); }\n", "no-sync-image-codec"),
        ("ui/BadSave.cpp", "void f() { QImage img; img.save(path, \"PNG\"); }\n", "no-sync-image-codec"),
        (
            "ui/BadModel.cpp",
            "void f() { connect(m, &QAbstractItemModel::dataChanged, this, [this] { rebuild(); }); }\n",
            "no-data-changed-without-roles",
        ),
    ]
    for rel, src, expected_rule in cases:
        found = check_cpp_source(rel, src)
        assert any(v.rule_id == expected_rule for v in found), (
            f"Expected {expected_rule} for {rel}, got {found}"
        )

    # Safe code: comments, string literals, QThreadPool worker lambda, QPainter::save, 3-arg dataChanged.
    safe_src = (
        "// QCoreApplication::processEvents(); glFinish(); QThread::msleep(10);\n"
        "/* QSaveFile f; f.commit(); QSettings s; s.sync(); Sleep(0); */\n"
        'const char* s = "waitForFinished decode_image_sandboxed removeRecursively";\n'
        "void ok() {\n"
        "    QPainter painter;\n"
        "    painter.save();\n"
        "    QThreadPool::globalInstance()->start([=] {\n"
        "        QImage img;\n"
        '        img.save("/tmp/a.png", "PNG");\n'
        "        decode_image_sandboxed(buf);\n"
        "    });\n"
        "    connect(m, &QAbstractItemModel::dataChanged, this,\n"
        "            [this](const QModelIndex&, const QModelIndex&, const QList<int>& roles) {\n"
        "                if (roles.contains(NameRole)) refresh();\n"
        "            });\n"
        "}\n"
    )
    safe_found = check_cpp_source("ui/Safe.cpp", safe_src)
    assert not safe_found, f"Unexpected violations on safe C++: {safe_found}"

    violations, unused = scan_cpp_directory(root_dir)
    if violations:
        for v in violations:
            print(v.format(), file=sys.stderr)
        print(f"FAILED: {len(violations)} C++ UI-blocking violation(s) found.", file=sys.stderr)
        return 1

    note = f" ({len(unused)} allowlist entries already cleaned up)" if unused else ""
    print(f"check_cpp_ui_blocking.py self-test: PASS (14 rule checks + safe check + repo scan OK{note})")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root directory (or direct client/app directory)",
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Run built-in unit checks and verify the repository",
    )
    parser.add_argument(
        "--strict-allowlist",
        action="store_true",
        help="Fail if any allowlist entry matches zero violations",
    )
    args = parser.parse_args(argv)
    root_dir = args.root.resolve()

    if args.self_test:
        return run_self_test(root_dir)

    violations, unused = scan_cpp_directory(root_dir, strict_allowlist=args.strict_allowlist)
    if violations:
        for v in violations:
            print(v.format(), file=sys.stderr)
        print(f"FAILED: {len(violations)} C++ UI-blocking violation(s) found.", file=sys.stderr)
        return 1

    if unused:
        print(f"Note: {len(unused)} allowlist entry(s) no longer needed (pass --strict-allowlist to enforce).")
    print("C++ UI blocking rules OK: 0 violations.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
