#!/usr/bin/env python3
"""Verify parity between docs/ui-contract.json, client/qml/Theme.qml, QML breakpoints, and client/web CSS."""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path
from typing import Any


PALETTES = ("dark", "light", "amoled", "contrast")


def _strip_js_comments(source: str) -> str:
    return re.sub(r"//[^\n]*", "", source)


def parse_theme_fallback_colors(theme_source: str) -> dict[str, dict[str, str]]:
    match = re.search(
        r"readonly\s+property\s+var\s+fallbackColors\s*:\s*\(\{(.*?)\}\)",
        theme_source,
        re.S,
    )
    if not match:
        raise ValueError("Could not locate fallbackColors in Theme.qml")
    body = _strip_js_comments(match.group(1))
    result: dict[str, dict[str, str]] = {}
    for entry in re.finditer(r"(\w+)\s*:\s*(\[[^\]]+\])", body):
        token = entry.group(1)
        values = json.loads(entry.group(2))
        if not values:
            raise ValueError(f"Empty fallbackColors list for {token}")
        resolved: dict[str, str] = {}
        for idx, palette in enumerate(PALETTES):
            resolved[palette] = (values[idx] if idx < len(values) else values[0]).lower()
        result[token] = resolved
    return result


def parse_theme_dp_properties(theme_source: str) -> dict[str, int]:
    result: dict[str, int] = {}
    for match in re.finditer(
        r"readonly\s+property\s+int\s+(\w+)\s*:\s*(?:Math\.max\(\d+,\s*)?root\.dp\((\d+)\)",
        theme_source,
    ):
        result[match.group(1)] = int(match.group(2))
    return result


def parse_theme_animations(theme_source: str) -> dict[str, int | float]:
    result: dict[str, int | float] = {}
    for name in ("animFast", "animNormal", "animSlow"):
        m = re.search(
            rf"readonly\s+property\s+int\s+{name}\s*:\s*root\.reducedMotion\s*\?\s*0\s*:\s*(\d+)",
            theme_source,
        )
        if m:
            result[name] = int(m.group(1))
    for name in (
        "scrollDuration",
        "animAttentionHold",
        "animAttentionFade",
        "animSceneFloor",
        "animAmbient",
        "animAmbientSlow",
    ):
        m = re.search(rf"readonly\s+property\s+int\s+{name}\s*:\s*(\d+)", theme_source)
        if m:
            result[name] = int(m.group(1))
    m = re.search(
        r"readonly\s+property\s+real\s+surfaceStartScale\s*:\s*root\.reducedMotion\s*\?\s*1\s*:\s*([\d.]+)",
        theme_source,
    )
    if m:
        result["surfaceStartScale"] = float(m.group(1))
    return result


def parse_js_object_literals(block: str) -> dict[str, str]:
    cleaned = _strip_js_comments(block)
    pairs: dict[str, str] = {}
    for m in re.finditer(r'(?:"([^"]+)"|(\w+))\s*:\s*"([^"]+)"', cleaned):
        key = m.group(1) or m.group(2)
        pairs[key] = m.group(3)
    return pairs


def check_theme_parity(contract: dict[str, Any], theme_source: str) -> list[str]:
    errors: list[str] = []

    qml_colors = parse_theme_fallback_colors(theme_source)
    contract_colors: dict[str, dict[str, str]] = contract["colors"]

    missing_in_contract = sorted(set(qml_colors) - set(contract_colors))
    missing_in_qml = sorted(set(contract_colors) - set(qml_colors))
    for token in missing_in_contract:
        errors.append(f"Theme.qml color token '{token}' missing from docs/ui-contract.json")
    for token in missing_in_qml:
        errors.append(f"docs/ui-contract.json color token '{token}' missing from Theme.qml")

    for token in sorted(set(qml_colors) & set(contract_colors)):
        for palette in PALETTES:
            expected = contract_colors[token][palette].lower()
            actual = qml_colors[token][palette].lower()
            if expected != actual:
                errors.append(
                    f"Color mismatch for {token}.{palette}: contract={expected}, Theme.qml={actual}"
                )

    derived = contract["derivedColors"]
    bh_match = re.search(
        r'brandHover:.*?Qt\.darker\(root\.fallbackColor\("light",\s*"brand"\),\s*([\d.]+)\)\s*:\s*"(#[0-9a-fA-F]+)"',
        theme_source,
        re.S,
    )
    if not bh_match:
        errors.append("Could not parse derived brandHover in Theme.qml")
    else:
        if float(bh_match.group(1)) != float(derived["brandHover"]["lightDarkerFactor"]):
            errors.append(
                f"brandHover lightDarkerFactor mismatch: contract={derived['brandHover']['lightDarkerFactor']}, Theme.qml={bh_match.group(1)}"
            )
        if bh_match.group(2).lower() != derived["brandHover"]["dark"].lower():
            errors.append(
                f"brandHover dark mismatch: contract={derived['brandHover']['dark']}, Theme.qml={bh_match.group(2)}"
            )

    ba_match = re.search(
        r'brandActive:.*?Qt\.darker\(root\.fallbackColor\("light",\s*"brand"\),\s*([\d.]+)\)\s*:\s*"(#[0-9a-fA-F]+)"',
        theme_source,
        re.S,
    )
    if not ba_match:
        errors.append("Could not parse derived brandActive in Theme.qml")
    else:
        if float(ba_match.group(1)) != float(derived["brandActive"]["lightDarkerFactor"]):
            errors.append(
                f"brandActive lightDarkerFactor mismatch: contract={derived['brandActive']['lightDarkerFactor']}, Theme.qml={ba_match.group(1)}"
            )
        if ba_match.group(2).lower() != derived["brandActive"]["dark"].lower():
            errors.append(
                f"brandActive dark mismatch: contract={derived['brandActive']['dark']}, Theme.qml={ba_match.group(2)}"
            )

    link_match = re.search(
        r'(?:root\.paletteMode|mode)\s*===\s*"contrast"\s*\?\s*"(#[0-9a-fA-F]+)"\s*:\s*"(#[0-9a-fA-F]+)"',
        theme_source,
    )
    if not link_match:
        errors.append("Could not parse derived link colors in Theme.qml")
    else:
        if link_match.group(1).lower() != derived["link"]["contrast"].lower():
            errors.append(
                f"link contrast mismatch: contract={derived['link']['contrast']}, Theme.qml={link_match.group(1)}"
            )
        if link_match.group(2).lower() != derived["link"]["dark"].lower():
            errors.append(
                f"link dark mismatch: contract={derived['link']['dark']}, Theme.qml={link_match.group(2)}"
            )

    link_text_match = re.search(
        r'linkText:.*?root\.link\s*:\s*"(#[0-9a-fA-F]+)"',
        theme_source,
        re.S,
    )
    if not link_text_match:
        errors.append("Could not parse derived linkText in Theme.qml")
    elif link_text_match.group(1).lower() != derived["linkText"]["dark"].lower():
        errors.append(
            f"linkText dark mismatch: contract={derived['linkText']['dark']}, Theme.qml={link_text_match.group(1)}"
        )

    for list_name, expected_list in contract["palettesLists"].items():
        m = re.search(rf"readonly\s+property\s+var\s+{list_name}\s*:\s*(\[[^\]]+\])", theme_source)
        if not m:
            errors.append(f"Could not parse {list_name} in Theme.qml")
            continue
        actual_list = [c.lower() for c in json.loads(m.group(1))]
        if actual_list != [c.lower() for c in expected_list]:
            errors.append(f"{list_name} mismatch: contract={expected_list}, Theme.qml={actual_list}")

    qml_dp = parse_theme_dp_properties(theme_source)
    expected_dp: dict[str, int] = {}
    for section in ("spacing", "radii", "typography", "dimensions"):
        for k, v in contract[section].items():
            if isinstance(v, int):
                expected_dp[k] = v

    for token in sorted(set(qml_dp) - set(expected_dp)):
        errors.append(f"Theme.qml dp token '{token}' ({qml_dp[token]}) missing from docs/ui-contract.json")
    for token in sorted(set(expected_dp) - set(qml_dp)):
        errors.append(f"docs/ui-contract.json dp token '{token}' missing from Theme.qml")
    for token in sorted(set(qml_dp) & set(expected_dp)):
        if qml_dp[token] != expected_dp[token]:
            errors.append(
                f"dp token mismatch for {token}: contract={expected_dp[token]}, Theme.qml={qml_dp[token]}"
            )

    outline_match = re.search(
        r'function\s+popupOutlineWidthFor\(base:\s*string\):\s*int\s*\{\s*return\s+base\s*===\s*"amoled"\s*\|\|\s*base\s*===\s*"contrast"\s*\?\s*(\d+)\s*:\s*(\d+);',
        theme_source,
        re.S,
    )
    if not outline_match:
        errors.append("Could not parse popupOutlineWidthFor in Theme.qml")
    else:
        zero_val, one_val = int(outline_match.group(1)), int(outline_match.group(2))
        expected_outline = contract["dimensions"]["popupOutlineWidth"]
        actual_outline = {"dark": one_val, "light": one_val, "amoled": zero_val, "contrast": zero_val}
        if actual_outline != expected_outline:
            errors.append(
                f"popupOutlineWidth mismatch: contract={expected_outline}, Theme.qml={actual_outline}"
            )

    qml_anim = parse_theme_animations(theme_source)
    for token, expected in contract["animations"].items():
        if token not in qml_anim:
            errors.append(f"Animation token '{token}' missing from Theme.qml")
        elif qml_anim[token] != expected:
            errors.append(f"Animation mismatch for {token}: contract={expected}, Theme.qml={qml_anim[token]}")

    return errors


def check_window_and_panels(repo_root: Path, contract: dict[str, Any]) -> list[str]:
    errors: list[str] = []
    wp = contract["windowAndPanels"]

    main_qml = (repo_root / "client/qml/Main.qml").read_text(encoding="utf-8")
    checks = [
        ("desktopInitialWidth", main_qml, r"width:.*:\s*(\d+)"),
        ("desktopInitialHeight", main_qml, r"height:.*:\s*(\d+)"),
        ("desktopMinimumWidth", main_qml, r"minimumWidth:\s*Platform\.isMobile\s*\?\s*0\s*:\s*(\d+)"),
        ("desktopMinimumHeight", main_qml, r"minimumHeight:\s*Platform\.isMobile\s*\?\s*0\s*:\s*(\d+)"),
    ]
    for key, text, pattern in checks:
        m = re.search(pattern, text)
        if not m:
            errors.append(f"Could not locate {key} in client/qml/Main.qml")
        elif int(m.group(1)) != wp[key]:
            errors.append(f"windowAndPanels.{key} mismatch: contract={wp[key]}, Main.qml={m.group(1)}")

    main_screen = (repo_root / "client/qml/session/MainScreen.qml").read_text(encoding="utf-8")
    for key in ("sidebarDefaultWidth", "sidebarMinimumWidth"):
        m = re.search(rf"readonly\s+property\s+int\s+{key}\s*:\s*(\d+)", main_screen)
        if not m:
            errors.append(f"Could not locate {key} in client/qml/session/MainScreen.qml")
        elif int(m.group(1)) != wp[key]:
            errors.append(f"windowAndPanels.{key} mismatch: contract={wp[key]}, MainScreen.qml={m.group(1)}")

    max_m = re.search(
        r"readonly\s+property\s+int\s+sidebarMaximumWidth\s*:\s*sidebarDefaultWidth\s*\*\s*3\s*/\s*2",
        main_screen,
    )
    if not max_m:
        errors.append("Could not verify sidebarMaximumWidth formula in MainScreen.qml")
    elif wp["sidebarDefaultWidth"] * 3 // 2 != wp["sidebarMaximumWidth"]:
        errors.append("windowAndPanels.sidebarMaximumWidth does not equal sidebarDefaultWidth * 3 / 2")

    if wp["membersPanelWidth"] != contract["dimensions"]["membersPanelWidth"]:
        errors.append("windowAndPanels.membersPanelWidth does not match dimensions.membersPanelWidth")

    voice_chat = (repo_root / "client/qml/calls/VoiceChatPanel.qml").read_text(encoding="utf-8")
    vc_m = re.search(r"property\s+int\s+defaultChatWidth\s*:\s*Theme\.dp\((\d+)\)", voice_chat)
    if not vc_m:
        errors.append("Could not locate defaultChatWidth in client/qml/calls/VoiceChatPanel.qml")
    elif int(vc_m.group(1)) != wp["voiceChatDefaultWidth"]:
        errors.append(
            f"windowAndPanels.voiceChatDefaultWidth mismatch: contract={wp['voiceChatDefaultWidth']}, VoiceChatPanel.qml={vc_m.group(1)}"
        )

    return errors


def check_breakpoints(repo_root: Path, contract: dict[str, Any]) -> list[str]:
    errors: list[str] = []
    bp = contract["breakpoints"]

    def require_regex(rel_path: str, pattern: str, label: str) -> None:
        text = (repo_root / rel_path).read_text(encoding="utf-8")
        if not re.search(pattern, text):
            errors.append(f"Breakpoint parity failed for {label}: pattern '{pattern}' not found in {rel_path}")

    # 700: SettingsDialog + settings.ts + extras.css (698 container)
    px = bp["settingsCompactWidth"]["px"]
    require_regex(bp["settingsCompactWidth"]["qml"], rf"root\.width\s*<\s*Theme\.dp\({px}\)", "settingsCompactWidth (QML)")
    require_regex(bp["settingsCompactWidth"]["webTs"], rf"dialog\.clientWidth\s*<\s*{px}\b", "settingsCompactWidth (web TS)")
    css_px = bp["settingsCompactWidth"]["webCssContainer"]["px"]
    require_regex(
        bp["settingsCompactWidth"]["webCssContainer"]["file"],
        rf"@container\s*\(width\s*<\s*{css_px}px\)",
        "settingsCompactWidth (web CSS container)",
    )

    # 700: ServerSettingsDialog + account.css (698 container)
    px = bp["serverSettingsCompactWidth"]["px"]
    require_regex(
        bp["serverSettingsCompactWidth"]["qml"],
        rf"minimumDesktopWidth:\s*Theme\.dp\({px}\)",
        "serverSettingsCompactWidth (QML)",
    )
    css_px = bp["serverSettingsCompactWidth"]["webCssContainer"]["px"]
    require_regex(
        bp["serverSettingsCompactWidth"]["webCssContainer"]["file"],
        rf"@container\s+server-settings\s*\(width\s*<\s*{css_px}px\)",
        "serverSettingsCompactWidth (web CSS container)",
    )

    # 580: dialogCompactHeight
    px = bp["dialogCompactHeight"]["px"]
    for qml_file in bp["dialogCompactHeight"]["qml"]:
        require_regex(qml_file, rf"root\.height\s*<\s*Theme\.dp\({px}\)", f"dialogCompactHeight ({qml_file})")
    for entry in bp["dialogCompactHeight"]["webCssContainers"]:
        require_regex(
            entry["file"],
            rf"height\s*<\s*{entry['px']}px",
            f"dialogCompactHeight ({entry['file']} {entry['context']})",
        )

    # 600: ChannelSettingsDialog + account.css
    px = bp["channelSettingsCompactWidth"]["px"]
    require_regex(
        bp["channelSettingsCompactWidth"]["qml"],
        rf"root\.width\s*<\s*Theme\.dp\({px}\)",
        "channelSettingsCompactWidth (QML)",
    )
    css_px = bp["channelSettingsCompactWidth"]["webCssContainer"]["px"]
    require_regex(
        bp["channelSettingsCompactWidth"]["webCssContainer"]["file"],
        rf"@container\s+server-settings\s*\(width\s*<\s*{css_px}px\)",
        "channelSettingsCompactWidth (web CSS container)",
    )

    # 680: ProfileAppearanceSettingsPage + extras.css
    px = bp["profileAppearanceTwoColumnWidth"]["px"]
    require_regex(
        bp["profileAppearanceTwoColumnWidth"]["qml"],
        rf"width\s*>=\s*Theme\.dp\({px}\)",
        "profileAppearanceTwoColumnWidth (QML)",
    )
    css_px = bp["profileAppearanceTwoColumnWidth"]["webCssContainer"]["px"]
    require_regex(
        bp["profileAppearanceTwoColumnWidth"]["webCssContainer"]["file"],
        rf"@container\s*\(width\s*<\s*{css_px}px\)",
        "profileAppearanceTwoColumnWidth (web CSS container)",
    )

    # 620: AccountSettingsPage + extras.css
    px = bp["accountSecurityThreeColumnWidth"]["px"]
    require_regex(
        bp["accountSecurityThreeColumnWidth"]["qml"],
        rf"width\s*>=\s*Theme\.dp\({px}\)",
        "accountSecurityThreeColumnWidth (QML)",
    )
    css_px = bp["accountSecurityThreeColumnWidth"]["webCssContainer"]["px"]
    require_regex(
        bp["accountSecurityThreeColumnWidth"]["webCssContainer"]["file"],
        rf"@container\s*\(min-width:\s*{css_px}px\)",
        "accountSecurityThreeColumnWidth (web CSS container)",
    )

    # 400: incomingCallNarrowWidth
    px = bp["incomingCallNarrowWidth"]["px"]
    require_regex(
        bp["incomingCallNarrowWidth"]["qml"],
        rf"narrow:\s*width\s*<\s*Theme\.dp\({px}\)",
        "incomingCallNarrowWidth (QML)",
    )
    css_px = bp["incomingCallNarrowWidth"]["webCssContainer"]["px"]
    require_regex(
        bp["incomingCallNarrowWidth"]["webCssContainer"]["file"],
        rf"@container\s*\(width\s*<\s*{css_px}px\)",
        "incomingCallNarrowWidth (web CSS container)",
    )

    # 820: webMobileLayoutMaxWidth
    px = bp["webMobileLayoutMaxWidth"]["px"]
    for css_file in bp["webMobileLayoutMaxWidth"]["webMediaFiles"]:
        require_regex(css_file, rf"@media[^{{]*max-width:\s*{px}px", f"webMobileLayoutMaxWidth ({css_file})")

    return errors


def check_web_parity(repo_root: Path, contract: dict[str, Any]) -> list[str]:
    errors: list[str] = []
    wp = contract["webParity"]

    app_css = (repo_root / wp["themeInjectionFile"]).read_text(encoding="utf-8")
    if wp["themeInjectionMarker"] not in app_css:
        errors.append(f"Missing theme injection marker '{wp['themeInjectionMarker']}' in {wp['themeInjectionFile']}")

    outline_default = contract["dimensions"]["popupOutlineWidth"]["dark"]
    outline_amoled = contract["dimensions"]["popupOutlineWidth"]["amoled"]
    if f"--popup-outline:{outline_default}px" not in app_css:
        errors.append(f"app.css missing --popup-outline:{outline_default}px")
    if f"--popup-outline:{outline_amoled}px" not in app_css:
        errors.append(f"app.css missing --popup-outline:{outline_amoled}px for amoled/contrast")

    account_css = (repo_root / "client/web/account.css").read_text(encoding="utf-8")
    derived = contract["derivedColors"]
    bh_css = re.search(r"--brand-hover:\s*(#[0-9a-fA-F]+);", account_css)
    ba_css = re.search(r"--brand-active:\s*(#[0-9a-fA-F]+);", account_css)
    if not bh_css or bh_css.group(1).lower() != derived["brandHover"]["dark"].lower():
        errors.append(
            f"client/web/account.css --brand-hover mismatch: expected {derived['brandHover']['dark']}, found {bh_css.group(1) if bh_css else 'none'}"
        )
    if not ba_css or ba_css.group(1).lower() != derived["brandActive"]["dark"].lower():
        errors.append(
            f"client/web/account.css --brand-active mismatch: expected {derived['brandActive']['dark']}, found {ba_css.group(1) if ba_css else 'none'}"
        )
    bh_factor = derived["brandHover"]["lightDarkerFactor"]
    ba_factor = derived["brandActive"]["lightDarkerFactor"]
    if f"calc(100% / {bh_factor})" not in account_css:
        errors.append(f"client/web/account.css light --brand-hover missing factor {bh_factor}")
    if f"calc(100% / {ba_factor})" not in account_css:
        errors.append(f"client/web/account.css light --brand-active missing factor {ba_factor}")

    stage_js = (repo_root / wp["stageScript"]).read_text(encoding="utf-8")
    colors_block = re.search(r"const\s+colors\s*=\s*\{(.*?)\};", stage_js, re.S)
    if not colors_block:
        errors.append(f"Could not locate color map in {wp['stageScript']}")
    else:
        stage_colors = parse_js_object_literals(colors_block.group(1))
        if stage_colors != wp["cssColorMap"]:
            missing = sorted(set(wp["cssColorMap"]) - set(stage_colors))
            extra = sorted(set(stage_colors) - set(wp["cssColorMap"]))
            changed = [
                f"{k}: contract={wp['cssColorMap'][k]} vs stage.mjs={stage_colors[k]}"
                for k in sorted(set(wp["cssColorMap"]) & set(stage_colors))
                if wp["cssColorMap"][k] != stage_colors[k]
            ]
            errors.append(
                f"stage.mjs cssColorMap drift (missing={missing}, extra={extra}, changed={changed})"
            )
        for css_name, qml_token in stage_colors.items():
            if qml_token not in contract["colors"]:
                errors.append(f"stage.mjs maps --{css_name} to unknown Theme token '{qml_token}'")

    sizes_block = re.search(r"const\s+sizes\s*=\s*\{(.*?)\};", stage_js, re.S)
    if not sizes_block:
        errors.append(f"Could not locate size map in {wp['stageScript']}")
    else:
        stage_sizes = parse_js_object_literals(sizes_block.group(1))
        if stage_sizes != wp["cssSizeMap"]:
            missing = sorted(set(wp["cssSizeMap"]) - set(stage_sizes))
            extra = sorted(set(stage_sizes) - set(wp["cssSizeMap"]))
            changed = [
                f"{k}: contract={wp['cssSizeMap'][k]} vs stage.mjs={stage_sizes[k]}"
                for k in sorted(set(wp["cssSizeMap"]) & set(stage_sizes))
                if wp["cssSizeMap"][k] != stage_sizes[k]
            ]
            errors.append(
                f"stage.mjs cssSizeMap drift (missing={missing}, extra={extra}, changed={changed})"
            )

    spacing_match = re.search(r"for\s*\(const\s+size\s+of\s*(\[[^\]]+\])\)", stage_js)
    if not spacing_match:
        errors.append(f"Could not locate spacing token loop in {wp['stageScript']}")
    else:
        actual_spaces = json.loads(spacing_match.group(1))
        if actual_spaces != wp["cssSpacingTokens"]:
            errors.append(
                f"stage.mjs spacing list drift: contract={wp['cssSpacingTokens']}, stage.mjs={actual_spaces}"
            )

    return errors


def hex_to_rgb(hex_color: str) -> tuple[float, float, float]:
    value = hex_color.strip().lstrip("#")
    if len(value) == 8:
        value = value[2:]
    if len(value) != 6:
        raise ValueError(f"Unsupported hex color '{hex_color}' for WCAG calculation")
    return (
        int(value[0:2], 16) / 255.0,
        int(value[2:4], 16) / 255.0,
        int(value[4:6], 16) / 255.0,
    )


def relative_luminance(hex_color: str) -> float:
    def linearize(channel: float) -> float:
        return channel / 12.92 if channel <= 0.04045 else ((channel + 0.055) / 1.055) ** 2.4

    r, g, b = hex_to_rgb(hex_color)
    return 0.2126 * linearize(r) + 0.7152 * linearize(g) + 0.0722 * linearize(b)


def contrast_ratio(fg_hex: str, bg_hex: str) -> float:
    l1 = relative_luminance(fg_hex)
    l2 = relative_luminance(bg_hex)
    lighter, darker = (l1, l2) if l1 >= l2 else (l2, l1)
    return (lighter + 0.05) / (darker + 0.05)


def check_contrast_rules(contract: dict[str, Any]) -> list[str]:
    errors: list[str] = []
    rules = contract.get("contrastRules")
    if not rules:
        return ["docs/ui-contract.json missing 'contrastRules' section"]

    colors: dict[str, dict[str, str]] = contract["colors"]

    for pair in rules.get("pairs", []):
        rule_id = pair["id"]
        fg_token = pair["foreground"]
        bg_token = pair["background"]
        min_ratio = float(pair["minRatio"])
        palettes = pair.get("palettes", list(PALETTES))

        if fg_token not in colors:
            errors.append(f"Contrast rule '{rule_id}' references unknown foreground token '{fg_token}'")
            continue
        if bg_token not in colors:
            errors.append(f"Contrast rule '{rule_id}' references unknown background token '{bg_token}'")
            continue

        for palette in palettes:
            fg_hex = colors[fg_token][palette]
            bg_hex = colors[bg_token][palette]
            ratio = contrast_ratio(fg_hex, bg_hex)
            if ratio + 1e-9 < min_ratio:
                errors.append(
                    f"WCAG contrast failure [{rule_id}] in '{palette}': "
                    f"{fg_token} ({fg_hex}) on {bg_token} ({bg_hex}) = {ratio:.2f}:1 < {min_ratio:.2f}:1"
                )

    for lum_rule in rules.get("surfaceLuminanceRules", []):
        rule_id = lum_rule["id"]
        palette = lum_rule["palette"]
        min_lum = float(lum_rule["minRelativeLuminance"])
        for token in lum_rule["tokens"]:
            if token not in colors:
                errors.append(f"Luminance rule '{rule_id}' references unknown token '{token}'")
                continue
            hex_val = colors[token][palette]
            lum = relative_luminance(hex_val)
            if lum + 1e-9 < min_lum:
                errors.append(
                    f"Surface luminance failure [{rule_id}] in '{palette}': "
                    f"{token} ({hex_val}) relativeLuminance={lum:.3f} < {min_lum:.2f}"
                )

    return errors


def check_backend_catalog_parity(repo_root: Path, contract: dict[str, Any]) -> list[str]:
    errors: list[str] = []
    catalog_path = repo_root / "backend/go-api/internal/adapters/outbound/appearancecatalog/catalog.json"
    if not catalog_path.exists():
        return errors
    catalog = json.loads(catalog_path.read_text(encoding="utf-8"))
    colors: dict[str, dict[str, str]] = contract["colors"]
    for theme in catalog.get("themes", []):
        palette = theme.get("id")
        if palette not in PALETTES:
            continue
        for entry in theme.get("colors", []):
            token = entry["token"]
            actual = entry["value"].lower()
            if token not in colors:
                errors.append(f"Backend catalog.json unknown color token '{token}' in '{palette}'")
                continue
            expected = colors[token][palette].lower()
            if actual != expected:
                errors.append(
                    f"Backend catalog.json mismatch for {token}.{palette}: contract={expected}, catalog.json={actual}"
                )
    return errors


def check_contract_text_rules(contract_path: Path) -> list[str]:
    text = contract_path.read_text(encoding="utf-8")
    errors: list[str] = []
    if "\u2014" in text:
        errors.append(f"{contract_path} contains forbidden U+2014 em dash")
    if "\u00b7" in text:
        errors.append(f"{contract_path} contains forbidden U+00B7 middle dot")
    return errors


def run_all_checks(repo_root: Path, contract_path: Path) -> list[str]:
    errors = check_contract_text_rules(contract_path)
    contract = json.loads(contract_path.read_text(encoding="utf-8"))
    theme_path = repo_root / contract["sourceOfTruth"]
    theme_source = theme_path.read_text(encoding="utf-8")

    errors.extend(check_theme_parity(contract, theme_source))
    errors.extend(check_contrast_rules(contract))
    errors.extend(check_backend_catalog_parity(repo_root, contract))
    errors.extend(check_window_and_panels(repo_root, contract))
    errors.extend(check_breakpoints(repo_root, contract))
    errors.extend(check_web_parity(repo_root, contract))
    return errors


def run_self_test(repo_root: Path, contract_path: Path) -> int:
    contract = json.loads(contract_path.read_text(encoding="utf-8"))
    theme_source = (repo_root / contract["sourceOfTruth"]).read_text(encoding="utf-8")

    # 1. Baseline must pass.
    baseline_errors = run_all_checks(repo_root, contract_path)
    assert not baseline_errors, f"Baseline failed: {baseline_errors}"

    # 2. Mutated color must fail.
    mutated_theme = theme_source.replace('"#1a1a1e"', '"#111111"', 1)
    color_errors = check_theme_parity(contract, mutated_theme)
    assert any("bgPrimary.dark" in err for err in color_errors), f"Expected bgPrimary drift error, got: {color_errors}"

    # 3. Mutated spacing must fail.
    mutated_space = theme_source.replace("space16: root.dp(16)", "space16: root.dp(18)", 1)
    space_errors = check_theme_parity(contract, mutated_space)
    assert any("space16" in err for err in space_errors), f"Expected space16 drift error, got: {space_errors}"

    # 4. Mutated derived brandHover must fail.
    mutated_brand = theme_source.replace('"#4752c4"', '"#444444"', 1)
    brand_errors = check_theme_parity(contract, mutated_brand)
    assert any("brandHover" in err for err in brand_errors), f"Expected brandHover drift error, got: {brand_errors}"

    # 5. Putting dark #515871 neutral back into Light mode must fail luminance AND contrast checks.
    dark_light_contract = json.loads(json.dumps(contract))
    dark_light_contract["colors"]["neutral"]["light"] = "#515871"
    dark_light_errors = check_contrast_rules(dark_light_contract)
    assert any("Surface luminance failure" in err and "neutral" in err for err in dark_light_errors), (
        f"Expected Light surface luminance failure for #515871 neutral, got: {dark_light_errors}"
    )
    assert any("button-neutral-rest" in err for err in dark_light_errors), (
        f"Expected button-neutral-rest contrast failure for #515871 neutral, got: {dark_light_errors}"
    )
    assert any("button-danger-rest" in err for err in dark_light_errors), (
        f"Expected button-danger-rest contrast failure for #515871 neutral, got: {dark_light_errors}"
    )

    # 6. Lowering dangerText contrast in dark mode below 4.5:1 must fail WCAG contrast check.
    bad_danger_contract = json.loads(json.dumps(contract))
    bad_danger_contract["colors"]["dangerText"]["dark"] = "#ed4245"
    bad_danger_errors = check_contrast_rules(bad_danger_contract)
    assert any("button-danger-rest" in err and "'dark'" in err for err in bad_danger_errors), (
        f"Expected dark button-danger-rest contrast failure, got: {bad_danger_errors}"
    )
    assert any("button-danger-hover" in err and "'dark'" in err for err in bad_danger_errors), (
        f"Expected dark button-danger-hover contrast failure, got: {bad_danger_errors}"
    )

    print("check_ui_contract.py self-test: PASS (baseline + 5 drift/contrast detection assertions)")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root directory",
    )
    parser.add_argument(
        "--contract",
        type=Path,
        default=None,
        help="Path to ui-contract.json (defaults to <repo-root>/docs/ui-contract.json)",
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Run built-in drift detection unit tests in addition to parity verification",
    )
    args = parser.parse_args(argv)
    repo_root = args.repo_root.resolve()
    contract_path = (args.contract or (repo_root / "docs/ui-contract.json")).resolve()

    if args.self_test:
        return run_self_test(repo_root, contract_path)

    errors = run_all_checks(repo_root, contract_path)
    if errors:
        for err in errors:
            print(f"UI CONTRACT DRIFT: {err}", file=sys.stderr)
        print(f"FAILED: {len(errors)} UI contract parity issue(s) found.", file=sys.stderr)
        return 1

    contract = json.loads(contract_path.read_text(encoding="utf-8"))
    contrast_pairs = len(contract.get("contrastRules", {}).get("pairs", []))
    print(
        f"UI contract parity OK: {len(contract['colors'])} color tokens x {len(PALETTES)} palettes, "
        f"{contrast_pairs} WCAG contrast rules, "
        f"{len(contract['spacing'])} spacing, {len(contract['radii'])} radii, "
        f"{len(contract['typography'])} typography, {len(contract['breakpoints'])} breakpoints, "
        f"{len(contract['webParity']['cssColorMap'])} web CSS color mappings verified."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
