"""Strip the staged AppImage and retain CEF symbols; never modify the SDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess


def run(*args, env=None):
    return subprocess.check_output(args, text=True, env=env)


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def debug_bytes(path):
    sections = run("readelf", "-SW", str(path))
    return sum(int(size, 16) for size in re.findall(
        r"\]\s+\.z?debug\S*\s+\S+\s+\S+\s+\S+\s+([0-9a-fA-F]+)", sections))


def elf_files(root):
    for path in root.rglob("*"):
        if path.is_file() and not path.is_symlink():
            with path.open("rb") as stream:
                if stream.read(4) == b"\x7fELF":
                    yield path


def has_symbols(path):
    return re.search(r"\]\s+\.(?:z?debug\S*|symtab)\s", run("readelf", "-SW", str(path)))


def build_id(path):
    match = re.search(r"Build ID: (\w+)", run("readelf", "-n", str(path)))
    if not match:
        raise ValueError(f"Missing ELF build ID: {path}")
    return match[1]


def inventory(root):
    files, by_size = [], {}
    for path in sorted(root.rglob("*")):
        name = path.relative_to(root).as_posix()
        if path.is_symlink():
            files.append({"path": name, "link": str(path.readlink())})
        elif path.is_file():
            entry = {"path": name, "bytes": path.stat().st_size}
            with path.open("rb") as stream:
                if stream.read(4) == b"\x7fELF":
                    entry["debug_bytes"] = debug_bytes(path)
            files.append(entry)
            by_size.setdefault(entry["bytes"], []).append(path)
    duplicates = []
    for size, paths in by_size.items():
        if size and len(paths) > 1:
            by_hash = {}
            for path in paths:
                by_hash.setdefault(digest(path), []).append(path.relative_to(root).as_posix())
            duplicates.extend({"bytes_each": size, "paths": names}
                              for names in by_hash.values() if len(names) > 1)
    return {"file_bytes": sum(entry.get("bytes", 0) for entry in files),
            "files": files, "duplicates": duplicates}


HOST_XCB_LIBRARIES = frozenset({"libxcb.so.1", "libxcb-glx.so.0", "libxcb-dri3.so.0"})


def read_runpath(path):
    dynamic = run("readelf", "-d", str(path))
    match = re.search(r"\(RUNPATH\)\s+Library runpath: \[([^\]]*)\]", dynamic)
    return match[1] if match else ""


def expected_runpath(root, path):
    rel = path.relative_to(root)
    if rel == Path("bin/driscord_client"):
        return "$ORIGIN:$ORIGIN/../lib:$ORIGIN/cef"
    if rel in (Path("bin/cef/chrome-sandbox"), Path("bin/proxy/sing-box")) or len(rel.parts) == 1:
        return None
    if rel.parts[0] not in ("lib", "bin", "plugins", "qml"):
        return None
    to_lib = os.path.relpath(root / "lib", path.parent)
    lib_entry = "$ORIGIN" if to_lib == "." else f"$ORIGIN/{to_lib}"
    if rel.parts[:2] == ("bin", "cef"):
        return f"$ORIGIN:{lib_entry}"
    return lib_entry


def ensure_runpath(root, path):
    desired = expected_runpath(root, path)
    if desired is None or read_runpath(path) == desired:
        return
    patched = path.with_name(f"{path.name}.rpath")
    try:
        # Copy first so hard-linked SDK or build files are never mutated in place.
        shutil.copy2(path, patched)
        run("patchelf", "--set-rpath", desired, str(patched))
        shutil.copymode(path, patched)
        patched.replace(path)
    finally:
        patched.unlink(missing_ok=True)


def verify_qxcb_dependencies(root):
    qxcb = root / "plugins/platforms/libqxcb.so"
    if not qxcb.is_file():
        return
    env = dict(os.environ)
    env.pop("LD_LIBRARY_PATH", None)
    output = run("ldd", str(qxcb), env=env)
    lib_dir = (root / "lib").resolve()
    for line in output.splitlines():
        if "=>" not in line:
            continue
        soname, target = (part.strip() for part in line.split("=>", 1))
        if target.startswith("not found"):
            raise ValueError(f"Unresolved dependency in plugins/platforms/libqxcb.so: {soname}")
        if not re.fullmatch(r"(?:libxcb-.+|libxkbcommon(?:-[a-z0-9]+)?)\.so(?:\.[0-9]+)*", soname):
            continue
        if soname in HOST_XCB_LIBRARIES:
            continue
        resolved = Path(target.split(" ", 1)[0]).resolve()
        if not resolved.is_relative_to(lib_dir):
            raise ValueError(
                f"plugins/platforms/libqxcb.so resolved {soname} outside package lib/: {resolved}")


def verify(root):
    cef = root / "bin/cef/libcef.so"
    for path in root.rglob("*"):
        if re.fullmatch(r"lib(?:wayland-.*|gbm|drm(?:_[a-z0-9]+)?|va(?:-(?:drm|x11|wayland|glx))?|vulkan)\.so.*|"
                        r"lib(?:EGL|GL|GLX|GLdispatch|OpenGL)\.so\..*", path.name):
            raise ValueError(f"Host graphics library in package: {path}")
        if path.name == "libcef.so" and not path.is_symlink() and path != cef:
            raise ValueError(f"Duplicate CEF library in package: {path}")
    alias = root / "lib/libcef.so"
    if cef.is_symlink() or not cef.is_file():
        raise ValueError("bin/cef/libcef.so must be a regular staged file")
    if not alias.is_symlink() or alias.readlink() != Path("../bin/cef/libcef.so"):
        raise ValueError("lib/libcef.so must link to ../bin/cef/libcef.so")
    for path in elf_files(root):
        if has_symbols(path):
            raise ValueError(f"Debug or local symbol sections leaked into the runtime: {path}")
    for path in root.rglob("*"):
        if path.is_symlink() and (not path.exists() or not path.resolve().is_relative_to(root)):
            raise ValueError(f"Broken or external package symlink: {path}")
    verify_qxcb_dependencies(root)
    for path in elf_files(root):
        desired = expected_runpath(root, path)
        if desired is None:
            continue
        actual = read_runpath(path)
        if desired not in actual.split(":") and actual != desired:
            raise ValueError(f"Missing package RUNPATH ({desired}) in {path}: got {actual!r}")


def prepare(root, prefix):
    if prefix.resolve().is_relative_to(root):
        raise ValueError("Diagnostic artifacts must be outside the runtime")
    cef = root / "bin/cef/libcef.so"
    alias = root / "lib/libcef.so"
    if cef.is_symlink() or not cef.is_file():
        raise ValueError("bin/cef/libcef.so must be a regular staged file")
    if alias.is_symlink():
        if alias.resolve() != cef.resolve():
            raise ValueError("Unexpected CEF library link")
    elif alias.exists() and digest(alias) != digest(cef):
        raise ValueError("CEF library copies differ")

    report = {"before": inventory(root), "cef_build_id": build_id(cef)}
    prefix.parent.mkdir(parents=True, exist_ok=True)
    symbols = Path(f"{prefix}-libcef.so.debug")
    run("objcopy", "--only-keep-debug", str(cef), str(symbols))
    if alias.exists() or alias.is_symlink():
        alias.unlink()
    alias.parent.mkdir(parents=True, exist_ok=True)
    alias.symlink_to("../bin/cef/libcef.so")
    for path in list(elf_files(root)):
        if has_symbols(path):
            stripped = path.with_name(f"{path.name}.stripped")
            try:
                # An output file avoids mutating a hard-linked SDK or build copy.
                run("objcopy", "--strip-unneeded", str(path), str(stripped))
                shutil.copymode(path, stripped)
                stripped.replace(path)
            finally:
                stripped.unlink(missing_ok=True)
        ensure_runpath(root, path)
    if build_id(cef) != report["cef_build_id"] or build_id(symbols) != report["cef_build_id"]:
        raise ValueError("CEF build ID changed while separating symbols")
    verify(root)
    report["after"] = inventory(root)
    Path(f"{prefix}-payload.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"Runtime file bytes: {report['before']['file_bytes']} -> {report['after']['file_bytes']}; "
          f"CEF symbols: {symbols}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--output-prefix", type=Path)
    args = parser.parse_args()
    root = args.root.resolve()
    if args.output_prefix:
        prepare(root, args.output_prefix)
    else:
        verify(root)


if __name__ == "__main__":
    main()
