#!/usr/bin/env bash
set -euo pipefail

export DRISCORD_REQUIRE_PROXY_E2E=1
report=$(mktemp)
trap 'rm -f -- "$report"' EXIT
ctest --preset client-tests -j 2 --no-tests=error --output-on-failure \
  -R '^test_proxy_call_e2e_(vless|hysteria2)$' --output-junit "$report"
# CTest can succeed if just one protocol was registered or a case was skipped.
python3 - "$report" <<'PY'
import sys
import xml.etree.ElementTree as ET

cases = ET.parse(sys.argv[1]).findall(".//testcase")
passed = {case.attrib["name"] for case in cases
          if case.get("status") == "run" and case.find("skipped") is None}
for protocol in ("vless", "hysteria2"):
    if f"test_proxy_call_e2e_{protocol}" not in passed:
        sys.exit(f"Missing or skipped proxy call test for {protocol}")
PY
