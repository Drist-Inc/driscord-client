#!/usr/bin/env python3
"""Generate Linux CEF forwarding entries from the pinned SDK declarations."""

import argparse
from pathlib import Path
import re
import subprocess


EXPORT = '__attribute__((visibility("default")))'
DECLARATION = re.compile(
    re.escape(EXPORT) + r"\s+([^;{}()]+?)\b(cef_\w+)\s*\(([^;{}]*?)\);", re.S
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("compiler", nargs="+")
    args = parser.parse_args()

    headers = [
        path.relative_to(args.sdk).as_posix()
        for path in sorted((args.sdk / "include").rglob("*.h"))
        if re.search(r"^CEF_EXPORT[ \t\n]+", path.read_text(), re.M)
    ]
    includes = "\n".join(f'#include "{header}"' for header in headers)
    source = subprocess.run(
        [*args.compiler, "-E", "-P", "-x", "c++", "-DCEF_API_VERSION=CEF_API_VERSION_LAST",
         "-DUNIT_TEST", "-I", str(args.sdk), "-"],
        input=includes + "\n", text=True, stdout=subprocess.PIPE, check=True,
    ).stdout

    entries = {}
    for result, name, parameters in DECLARATION.findall(source):
        parameters = " ".join(parameters.split())
        arguments = []
        if parameters not in ("", "void"):
            for parameter in parameters.split(","):
                argument = re.search(r"\b([A-Za-z_]\w*)$", parameter.strip())
                if argument is None:
                    raise ValueError(f"{name}: unsupported parameter {parameter!r}")
                arguments.append(argument[1])
        entry = f"CEF_ENTRY({' '.join(result.split())}, {name}, ({parameters}), ({', '.join(arguments)}))"
        if entries.setdefault(name, entry) != entry:
            raise ValueError(f"{name}: conflicting declarations")
    if "cef_initialize" not in entries or "cef_shutdown" not in entries:
        raise ValueError("CEF lifecycle declarations are missing")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(
        "// Generated from the Linux CEF SDK.\n"
        "#ifndef CEF_ENTRY\n#define UNIT_TEST\n" + includes +
        "\n#undef UNIT_TEST\n#else\n" + "\n".join(entries.values()) + "\n#endif\n"
    )


if __name__ == "__main__":
    main()
