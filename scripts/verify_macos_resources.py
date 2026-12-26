"""Check preserved Qt resource seals and the unchanged pinned CEF framework payload."""
import argparse
import hashlib
import os
from pathlib import Path, PurePosixPath
import plistlib
import sys


def bounded(path, root):
    resolved = path.resolve()
    if not resolved.is_relative_to(root):
        raise ValueError(f"Framework resource escapes {root}: {path}")
    return resolved


def verify_cef(framework, reference):
    def contents(root):
        root = root.resolve(strict=True)
        result = {}
        for path in root.rglob("*"):
            bounded(path, root)
            relative = path.relative_to(root).as_posix()
            if path.is_symlink():
                result[relative] = ("symlink", os.readlink(path))
            elif path.is_file():
                digest = hashlib.sha256()
                with path.open("rb") as stream:
                    for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                        digest.update(chunk)
                result[relative] = ("file", digest.hexdigest())
        return result

    if contents(framework) != contents(reference):
        raise ValueError(f"CEF framework differs from the pinned SDK: {framework}")


def verify(frameworks, cef_framework=None):
    frameworks = frameworks.resolve(strict=True)
    sealed_files = set()
    sealed_headers = set()
    framework_roots = set()
    count = 0
    for framework in sorted(frameworks.glob("*.framework")):
        framework_roots.add(bounded(framework, frameworks))
        if framework.name == "Chromium Embedded Framework.framework":
            if cef_framework is None:
                raise ValueError("CEF framework requires its pinned SDK reference")
            verify_cef(framework, cef_framework)
            count += 1
            continue
        version = framework / "Versions/A"
        resources = version / "_CodeSignature/CodeResources"
        bounded(resources, frameworks)
        if not resources.is_file():
            raise ValueError(f"Framework resource seal is missing: {resources}")
        seal = plistlib.loads(resources.read_bytes())
        for group in ("files", "files2"):
            for relative, record in seal.get(group, {}).items():
                parts = PurePosixPath(relative)
                if parts.is_absolute() or ".." in parts.parts or "\\" in relative:
                    raise ValueError(f"Invalid sealed resource path in {resources}: {relative}")
                path = version / relative
                resolved = bounded(path, frameworks)
                if isinstance(record, bytes):
                    record = {"hash": record}
                if not path.exists() and not path.is_symlink():
                    if record.get("optional", False):
                        continue
                    raise ValueError(f"Required sealed resource is missing: {path}")
                if "symlink" in record:
                    if not path.is_symlink() or os.readlink(path) != record["symlink"]:
                        raise ValueError(f"Sealed resource symlink changed: {path}")
                elif "cdhash" in record:
                    if path.is_symlink() or not (path / "Contents/_CodeSignature/CodeResources").is_file():
                        raise ValueError(f"Nested code lost its own seal: {path}")
                else:
                    if path.is_symlink():
                        raise ValueError(f"Sealed resource became a symlink: {path}")
                    data = path.read_bytes()
                    for field, algorithm in (("hash", hashlib.sha1), ("hash2", hashlib.sha256)):
                        if field in record and algorithm(data).digest() != record[field]:
                            raise ValueError(f"Sealed resource hash changed: {path}")
                sealed_files.add(path)
                if parts.parts and parts.parts[0] == "Headers":
                    sealed_headers.add(bounded(version / "Headers", frameworks))
        count += 1
    for path in frameworks.rglob("*"):
        if path.name != "Headers" and path.suffix != ".prl" and "Headers" not in path.relative_to(frameworks).parts:
            continue
        resolved = bounded(path, frameworks)
        inside_framework = any(path.is_relative_to(framework) for framework in framework_roots)
        sealed = (any(resolved.is_relative_to(header) for header in sealed_headers)
                  if path.is_dir() else path in sealed_files)
        if not inside_framework or not sealed:
            raise ValueError(f"Unsealed development file in package: {path}")
    return count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("frameworks", type=Path)
    parser.add_argument("--cef-framework", type=Path)
    args = parser.parse_args()
    try:
        count = verify(args.frameworks, args.cef_framework)
    except (OSError, ValueError, RuntimeError) as error:
        print(error, file=sys.stderr)
        return 1
    print(f"Verified {count} macOS framework resource payloads")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
