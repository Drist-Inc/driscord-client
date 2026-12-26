#!/usr/bin/env python3
"""Deterministic static QML UI performance and responsiveness guardrail linter."""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

UNBOUNDED_MODELS = frozenset(
    {
        "conversations",
        "messages",
        "serverMembers",
        "participants",
        "visibleTiles",
        "voiceChannels",
        "sounds",
        "objectCatalog",
    }
)

UNBOUNDED_MODEL_RE = re.compile(
    r"\b(" + "|".join(sorted(UNBOUNDED_MODELS)) + r")\b(?!\s*\.)"
)

BOUNDED_SLICE_RE = re.compile(r"\.slice\s*\(\s*0\s*,")

DELEGATE_COMPONENT_FILES = frozenset(
    {
        "AvatarBox.qml",
        "AvatarOrnament.qml",
        "GifThumb.qml",
        "MediaTile.qml",
        "MemberRow.qml",
        "MessageRow.qml",
        "MobileChatRow.qml",
        "ProfileOrnament.qml",
        "RoundedClip.qml",
        "ServerIcon.qml",
        "SpaceAvatar.qml",
        "SpaceObjectCard.qml",
    }
)

DELEGATE_FILE_SUFFIXES = (
    "Delegate.qml",
    "Tile.qml",
    "Thumb.qml",
)

HOT_SIZE_ANIM_DIRS = frozenset(
    {"chat", "calls", "servers", "session", "mobile", "spaces"}
)

ICON_SOURCE_RE = re.compile(r"""["'](?:qrc:)?/icons/""")

# Explicit baseline allowlist: (relative_path_from_client_qml, rule_id) -> justification.
# Tracks 3 and 4 clean up existing violations in parallel; run with --strict-allowlist
# after integration to prune stale entries down to true permanent exceptions.
ALLOWLIST: dict[tuple[str, str], str] = {
    ("calls/CallStage.qml", "no-unbounded-repeater"): "Tile repeater bounded by active call stage viewports",
    ("calls/MediaTile.qml", "no-fbo-in-delegate"): "Conditional rounded-corner video clip mask when radius > 0",
    ("chat/Lightbox.qml", "no-fbo-on-live-video"): "Lightbox rounded frame mask at zoom == 1",
    ("chat/RoundedClip.qml", "no-fbo-in-delegate"): "Shared rounded clip helper (avoid in hot scrolling delegates)",
    ("mobile/MobileServer.qml", "no-unbounded-repeater"): "Mobile voiceChannels list inside server drawer",
    ("servers/ChannelList.qml", "no-unbounded-repeater"): "Voice channels list inside server sidebar",
    ("servers/ServerColumn.qml", "no-layout-size-animation"): "ServerColumn active pill height animation",
    ("servers/ServerIcon.qml", "no-fbo-in-delegate"): "Conditional ServerIcon rounded mask when pictured and visible",
    ("servers/ServerMembersPanel.qml", "reuse-items-constant"): "Paired with model: root.visible ? ... : null so hiding releases delegates cleanly in Qt 6",
    ("session/WelcomePage.qml", "no-unbounded-repeater"): "WelcomePage voiceChannels preview repeater",
    ("spaces/SpaceAvatar.qml", "no-fbo-in-delegate"): "SpaceAvatar rounded mask",
    ("spaces/SpaceObjectCard.qml", "async-image-in-delegate"): "SpaceObjectCard image preview",
    ("ui/AvatarBox.qml", "no-fbo-in-delegate"): "Conditional AvatarBox rounded mask when imageReady and visible",
    ("ui/AvatarOrnament.qml", "no-fbo-in-delegate"): "Lazy-loaded AvatarOrnament canvas/effect",
    ("ui/ProfileOrnament.qml", "no-fbo-in-delegate"): "ProfileOrnament canvas/effect",
}


@dataclass(frozen=True)
class Violation:
    rel_path: str
    line: int
    rule_id: str
    message: str

    def format(self) -> str:
        return f"{self.rel_path}:{self.line}: [{self.rule_id}] {self.message}"


@dataclass
class QmlProperty:
    name: str
    expr_masked: str
    expr_raw: str
    line: int


@dataclass
class QmlNode:
    kind: str  # "root", "element", "js_block"
    type_name: str
    assigned_to: str | None
    behavior_target: str | None
    start_line: int
    open_pos: int
    close_pos: int
    parent: QmlNode | None = None
    children: list[QmlNode] = field(default_factory=list)
    properties: dict[str, list[QmlProperty]] = field(default_factory=dict)

    def first_prop(self, name: str) -> QmlProperty | None:
        items = self.properties.get(name)
        return items[0] if items else None


def _can_start_regex(prev_char: str, prev_word: str) -> bool:
    if prev_word in {"return", "case", "typeof", "void", "delete", "in", "of", "throw", "else"}:
        return True
    return prev_char in {"", "(", "[", "{", ",", ";", ":", "=", "?", "!", "&", "|", "^", "~", "+", "-", "*", "%", "<", ">"}


def mask_qml_source(source: str) -> str:
    """Mask comments, string interiors, and regex interiors while preserving length and line breaks."""
    n = len(source)
    out = list(source)
    i = 0
    prev_non_ws = ""
    prev_word = ""

    while i < n:
        ch = source[i]

        # Track previous non-whitespace token for JS regex literal disambiguation.
        if ch.isalpha() or ch == "_" or ch == "$":
            j = i + 1
            while j < n and (source[j].isalnum() or source[j] in "_$"):
                j += 1
            prev_word = source[i:j]
            prev_non_ws = source[j - 1]
            i = j
            continue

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

        # String or template literal
        if ch in ('"', "'", "`"):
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
                if c == "\n" and quote != "`":
                    # Unterminated single-line string; stop safely.
                    break
                if c != "\n":
                    out[i] = " "
                i += 1
            prev_non_ws = quote
            prev_word = ""
            continue

        # JS regex literal /.../flags
        if ch == "/" and _can_start_regex(prev_non_ws, prev_word):
            # Scan ahead on the same line to verify a closing / exists.
            j = i + 1
            in_class = False
            found_end = -1
            while j < n and source[j] != "\n":
                c = source[j]
                if c == "\\":
                    j += 2
                    continue
                if c == "[":
                    in_class = True
                elif c == "]":
                    in_class = False
                elif c == "/" and not in_class:
                    found_end = j
                    break
                j += 1
            if found_end != -1:
                for k in range(i + 1, found_end):
                    out[k] = " "
                i = found_end + 1
                while i < n and source[i].isalpha():
                    i += 1
                prev_non_ws = "/"
                prev_word = ""
                continue

        if not ch.isspace():
            prev_non_ws = ch
            prev_word = ""
        i += 1

    return "".join(out)


def _line_of_offset(source: str, offset: int) -> int:
    return source.count("\n", 0, offset) + 1


def _normalize_ws(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


_BEHAVIOR_HEADER_RE = re.compile(
    r"(?:^|[;\n])\s*Behavior\s+on\s+([A-Za-z_][A-Za-z0-9_.]*)\s*$"
)
_ELEMENT_HEADER_RE = re.compile(
    r"(?:^|[;\n])\s*"
    r"(?:(?:default\s+|readonly\s+|required\s+)?property\s+[A-Za-z0-9_.<>]+\s+([A-Za-z_][A-Za-z0-9_.]*)\s*:\s*"
    r"|component\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*"
    r"|([A-Za-z_][A-Za-z0-9_.]*)\s*:\s*)?"
    r"([A-Z][A-Za-z0-9_.]*)\s*$"
)
_PROP_BLOCK_HEADER_RE = re.compile(
    r"(?:^|[;\n])\s*([A-Za-z_][A-Za-z0-9_.]*)\s*:\s*$"
)


def _classify_block_header(header: str) -> tuple[str, str, str | None, str | None]:
    """Return (kind, type_name, assigned_to, behavior_target)."""
    bm = _BEHAVIOR_HEADER_RE.search(header)
    if bm:
        return ("element", "Behavior", None, bm.group(1))

    em = _ELEMENT_HEADER_RE.search(header)
    if em:
        assigned = em.group(1) or em.group(2) or em.group(3)
        raw_type = em.group(4)
        short_type = raw_type.rsplit(".", 1)[-1]
        return ("element", short_type, assigned, None)

    pm = _PROP_BLOCK_HEADER_RE.search(header)
    if pm:
        return ("js_block", "", pm.group(1), None)

    return ("js_block", "", None, None)


_PROP_START_RE = re.compile(
    r"(?:^|[;\n])[ \t]*([A-Za-z_][A-Za-z0-9_.]*)[ \t]*:(?!:)"
)


def _extract_properties_from_own_text(
    own_masked: str,
    own_raw: str,
    base_offset: int,
    full_source: str,
) -> dict[str, list[QmlProperty]]:
    """Parse top-level QML property bindings and handlers from a node's own text."""
    props: dict[str, list[QmlProperty]] = {}
    n = len(own_masked)
    pos = 0

    while pos < n:
        m = _PROP_START_RE.search(own_masked, pos)
        if not m:
            break
        name = m.group(1)
        # Skip JS switch/label keywords and QML property declaration prefixes.
        prefix_line_start = own_masked.rfind("\n", 0, m.start(1)) + 1
        line_prefix = own_masked[prefix_line_start : m.start(1)].strip()
        if name in {"case", "default"}:
            pos = m.end()
            continue
        if re.search(r"\b(?:property|signal|function|enum|component)\b", line_prefix):
            # Still allow `property bool x: expr` -> extract actual prop name as `x`.
            if not re.match(r"^(?:default\s+|readonly\s+|required\s+)?property\b", line_prefix):
                pos = m.end()
                continue

        # Ignore ternary `? a : b` colons: if a `?` precedes `name:` on the same statement.
        if "?" in line_prefix:
            pos = m.end()
            continue

        expr_start = m.end()
        while expr_start < n and own_masked[expr_start] in " \t":
            expr_start += 1
        if expr_start < n and own_masked[expr_start] == "\n":
            # Multiline binding split right after `:`
            expr_start += 1
            while expr_start < n and own_masked[expr_start] in " \t\n":
                expr_start += 1

        # Scan expression across lines while parens/brackets are open or continuation applies.
        idx = expr_start
        paren_depth = 0
        bracket_depth = 0
        line_buf_start = expr_start
        expr_end = expr_start

        while idx < n:
            ch = own_masked[idx]
            if ch == "(":
                paren_depth += 1
            elif ch == ")":
                paren_depth = max(0, paren_depth - 1)
            elif ch == "[":
                bracket_depth += 1
            elif ch == "]":
                bracket_depth = max(0, bracket_depth - 1)
            elif ch == ";" and paren_depth == 0 and bracket_depth == 0:
                expr_end = idx
                break
            elif ch == "\n" and paren_depth == 0 and bracket_depth == 0:
                prev_seg = own_masked[line_buf_start:idx].rstrip()
                next_pos = idx + 1
                while next_pos < n and own_masked[next_pos] in " \t":
                    next_pos += 1
                next_ch = own_masked[next_pos : next_pos + 2]
                continues = bool(
                    re.search(r"(\?|:|\+|&&|\|\||,|\.|===|!==|==|!=|<=|>=|<|>)\s*$", prev_seg)
                    or re.match(r"^(?:\?|:|\+|\.|&&|\|\|)", next_ch)
                )
                if not continues:
                    expr_end = idx
                    break
                line_buf_start = next_pos
            idx += 1
            expr_end = idx

        prop_line = _line_of_offset(full_source, base_offset + m.start(1))
        expr_m = own_masked[expr_start:expr_end].strip()
        expr_r = own_raw[expr_start:expr_end].strip()
        props.setdefault(name, []).append(
            QmlProperty(name=name, expr_masked=expr_m, expr_raw=expr_r, line=prop_line)
        )
        pos = max(expr_end, m.end())

    return props


def parse_qml(source: str) -> QmlNode:
    """Parse QML source into a structural block tree."""
    masked = mask_qml_source(source)
    root = QmlNode(
        kind="root",
        type_name="root",
        assigned_to=None,
        behavior_target=None,
        start_line=1,
        open_pos=0,
        close_pos=len(source),
    )

    stack: list[QmlNode] = [root]
    # Track last position where a header could begin at each stack depth.
    stmt_starts: list[int] = [0]

    for idx, ch in enumerate(masked):
        if ch == "{":
            header_start = stmt_starts[-1]
            header_text = masked[header_start:idx]
            kind, type_name, assigned_to, behavior_target = _classify_block_header(header_text)
            node = QmlNode(
                kind=kind,
                type_name=type_name,
                assigned_to=assigned_to,
                behavior_target=behavior_target,
                start_line=_line_of_offset(source, idx),
                open_pos=idx,
                close_pos=len(source),
                parent=stack[-1],
            )
            stack[-1].children.append(node)
            stack.append(node)
            stmt_starts.append(idx + 1)
        elif ch == "}":
            if len(stack) > 1:
                node = stack.pop()
                stmt_starts.pop()
                node.close_pos = idx
                stmt_starts[-1] = idx + 1
        elif ch == ";":
            stmt_starts[-1] = idx + 1

    # Populate top-level properties for every node by blanking out its children's `{...}` spans.
    def populate_properties(node: QmlNode) -> None:
        if node.kind == "element":
            inner_start = node.open_pos + 1
            inner_end = node.close_pos
            if inner_end > inner_start:
                own_m = list(masked[inner_start:inner_end])
                own_r = list(source[inner_start:inner_end])
                for child in node.children:
                    # Replace child's `{ ... }` body (keeping newlines) with spaces so
                    # nested properties never bleed into the parent's property table,
                    # while keeping `propName: ` before `{` so block-valued properties
                    # like `onClosed: { ... }` or `delegate: Item { ... }` are visible.
                    rel_open = child.open_pos - inner_start
                    rel_close = child.close_pos - inner_start
                    for k in range(max(0, rel_open), min(len(own_m), rel_close + 1)):
                        if own_m[k] != "\n":
                            own_m[k] = " "
                            own_r[k] = " "
                node.properties = _extract_properties_from_own_text(
                    "".join(own_m),
                    "".join(own_r),
                    inner_start,
                    source,
                )
        for child in node.children:
            populate_properties(child)

    populate_properties(root)
    return root


def _is_delegate_file(rel_path: str) -> bool:
    name = Path(rel_path).name
    return name in DELEGATE_COMPONENT_FILES or name.endswith(DELEGATE_FILE_SUFFIXES)


def _node_has_descendant_type(node: QmlNode, types: frozenset[str]) -> bool:
    for child in node.children:
        if child.kind == "element" and child.type_name in types:
            return True
        if _node_has_descendant_type(child, types):
            return True
    return False


def _has_enabled_layer(node: QmlNode) -> bool:
    prop = node.first_prop("layer.enabled")
    if prop is None:
        return False
    return _normalize_ws(prop.expr_masked) != "false"


def _layer_gated_on_radius(expr: str) -> bool:
    return bool(re.search(r"\bradius\b", expr))


def _selectable_label_defaults_immediate(qml_dir: Path) -> bool:
    label_path = qml_dir / "ui" / "SelectableLabel.qml"
    if not label_path.is_file():
        return False
    text = mask_qml_source(label_path.read_text(encoding="utf-8"))
    return bool(re.search(r"\bproperty\s+bool\s+activateImmediately\s*:\s*true\b", text))


def check_qml_source(
    rel_path: str,
    source: str,
    *,
    selectable_default_immediate: bool = False,
) -> list[Violation]:
    """Run all static QML responsiveness rules on a single QML file."""
    root = parse_qml(source)
    masked = mask_qml_source(source)
    violations: list[Violation] = []
    file_is_delegate = _is_delegate_file(rel_path)
    top_dir = Path(rel_path).parts[0] if len(Path(rel_path).parts) > 1 else ""
    in_hot_dir = top_dir in HOT_SIZE_ANIM_DIRS

    def visit(node: QmlNode, in_delegate: bool, ancestor_has_layer: bool) -> None:
        now_in_delegate = in_delegate or (node.assigned_to == "delegate")
        own_layer = node.first_prop("layer.enabled") if node.kind == "element" else None
        own_layer_active = own_layer is not None and _normalize_ws(own_layer.expr_masked) != "false"
        has_layer_context = ancestor_has_layer or own_layer_active

        # Rule 1: no-fbo-in-delegate
        if node.kind == "element" and (now_in_delegate or file_is_delegate):
            if own_layer_active and own_layer is not None:
                violations.append(
                    Violation(
                        rel_path,
                        own_layer.line,
                        "no-fbo-in-delegate",
                        f"layer.enabled inside delegate/row component '{node.type_name}' creates offscreen FBOs",
                    )
                )
            if node.type_name == "Canvas":
                violations.append(
                    Violation(
                        rel_path,
                        node.start_line,
                        "no-fbo-in-delegate",
                        "Canvas inside delegate/row component causes CPU rasterization and texture uploads",
                    )
                )
            elif node.type_name == "MultiEffect":
                parent_flagged_layer = (
                    node.assigned_to == "layer.effect"
                    and node.parent is not None
                    and _has_enabled_layer(node.parent)
                )
                if not parent_flagged_layer:
                    violations.append(
                        Violation(
                            rel_path,
                            node.start_line,
                            "no-fbo-in-delegate",
                            "MultiEffect inside delegate/row component creates offscreen FBO passes",
                        )
                    )

        # Rule 2: no-fbo-on-live-video
        if node.kind == "element" and own_layer_active and own_layer is not None:
            is_video_holder = node.type_name in {"FusedVideoOutput", "VideoOutput"} or _node_has_descendant_type(
                node, frozenset({"FusedVideoOutput", "VideoOutput"})
            )
            if is_video_holder and not _layer_gated_on_radius(own_layer.expr_masked):
                violations.append(
                    Violation(
                        rel_path,
                        own_layer.line,
                        "no-fbo-on-live-video",
                        "unconditional layer.enabled on live video surface forces per-frame FBO copy (gate on radius > 0)",
                    )
                )

        # Rule 3: async-image-in-delegate
        if node.kind == "element" and node.type_name == "Image" and (now_in_delegate or file_is_delegate):
            src_prop = node.first_prop("source")
            is_static_icon = src_prop is not None and bool(ICON_SOURCE_RE.search(src_prop.expr_raw))
            if not is_static_icon:
                async_prop = node.first_prop("asynchronous")
                if async_prop is None or _normalize_ws(async_prop.expr_masked) != "true":
                    violations.append(
                        Violation(
                            rel_path,
                            async_prop.line if async_prop is not None else node.start_line,
                            "async-image-in-delegate",
                            "Image inside delegate/row component must set asynchronous: true",
                        )
                    )

        # Rule 4: no-unbounded-repeater
        if node.kind == "element" and node.type_name == "Repeater":
            model_prop = node.first_prop("model")
            if model_prop is not None and not BOUNDED_SLICE_RE.search(model_prop.expr_masked):
                match = UNBOUNDED_MODEL_RE.search(model_prop.expr_masked)
                if match:
                    violations.append(
                        Violation(
                            rel_path,
                            model_prop.line,
                            "no-unbounded-repeater",
                            f"Repeater bound to unbounded model '{match.group(1)}'; use virtualized ListView/GridView",
                        )
                    )

        # Rule 5: selectable-label-immediate
        if node.kind == "element" and node.type_name == "SelectableLabel":
            on_act = node.first_prop("onActivated")
            if on_act is not None:
                imm = node.first_prop("activateImmediately")
                if imm is not None:
                    if _normalize_ws(imm.expr_masked) == "false":
                        violations.append(
                            Violation(
                                rel_path,
                                imm.line,
                                "selectable-label-immediate",
                                "SelectableLabel with onActivated must not disable activateImmediately",
                            )
                        )
                elif not selectable_default_immediate:
                    violations.append(
                        Violation(
                            rel_path,
                            on_act.line,
                            "selectable-label-immediate",
                            "SelectableLabel with onActivated must set activateImmediately: true to avoid 300ms click lag",
                        )
                    )

        # Rule 6: no-layout-size-animation
        if (
            node.kind == "element"
            and node.type_name == "Behavior"
            and node.behavior_target in {"width", "height"}
        ):
            if now_in_delegate or file_is_delegate or in_hot_dir or ancestor_has_layer:
                violations.append(
                    Violation(
                        rel_path,
                        node.start_line,
                        "no-layout-size-animation",
                        f"Behavior on {node.behavior_target} in hot/layered component triggers per-frame layout/FBO reallocations",
                    )
                )

        # Rule 7: bounded-fast-timer
        if node.kind == "element" and node.type_name == "Timer":
            repeat_prop = node.first_prop("repeat")
            interval_prop = node.first_prop("interval")
            running_prop = node.first_prop("running")
            if (
                repeat_prop is not None
                and _normalize_ws(repeat_prop.expr_masked) == "true"
                and interval_prop is not None
                and running_prop is not None
                and _normalize_ws(running_prop.expr_masked) == "true"
            ):
                m_int = re.fullmatch(r"(\d+(?:\.\d+)?)", _normalize_ws(interval_prop.expr_masked))
                if m_int and float(m_int.group(1)) < 100.0:
                    violations.append(
                        Violation(
                            rel_path,
                            running_prop.line,
                            "bounded-fast-timer",
                            f"repeating fast Timer (interval={m_int.group(1)}ms) sets running: true unconditionally",
                        )
                    )

        # Rule 8: no-deferred-menu-action
        if node.kind == "js_block" and node.assigned_to == "onClosed":
            body_masked = masked[node.open_pos : node.close_pos + 1]
            m_then = re.search(r"\bthen\s*=", body_masked)
            if m_then:
                violations.append(
                    Violation(
                        rel_path,
                        _line_of_offset(source, node.open_pos + m_then.start()),
                        "no-deferred-menu-action",
                        "deferred menu action in onClosed (then =) delays click response until close transition finishes",
                    )
                )
        elif node.kind == "element":
            on_closed = node.first_prop("onClosed")
            if on_closed is not None and re.search(r"\bthen\s*=", on_closed.expr_masked):
                violations.append(
                    Violation(
                        rel_path,
                        on_closed.line,
                        "no-deferred-menu-action",
                        "deferred menu action in onClosed (then =) delays click response until close transition finishes",
                    )
                )

        # Rule 9: reuse-items-constant
        if node.kind == "element" and node.type_name in {"ListView", "GridView"}:
            reuse_prop = node.first_prop("reuseItems")
            if reuse_prop is not None:
                norm = _normalize_ws(reuse_prop.expr_masked)
                if norm not in {"true", "false"}:
                    violations.append(
                        Violation(
                            rel_path,
                            reuse_prop.line,
                            "reuse-items-constant",
                            f"{node.type_name}.reuseItems must be a constant boolean, got '{reuse_prop.expr_raw}'",
                        )
                    )

        for child in node.children:
            visit(child, now_in_delegate, has_layer_context)

    visit(root, False, False)
    return violations


def scan_qml_directory(
    root_dir: Path,
    *,
    allowlist: dict[tuple[str, str], str] | None = None,
    strict_allowlist: bool = False,
) -> tuple[list[Violation], list[tuple[str, str]]]:
    """Scan all QML files under root_dir (or root_dir/client/qml) and filter allowlisted entries."""
    qml_dir = root_dir / "client" / "qml" if (root_dir / "client" / "qml").is_dir() else root_dir
    active_allowlist = ALLOWLIST if allowlist is None else allowlist
    selectable_default_immediate = _selectable_label_defaults_immediate(qml_dir)

    raw_violations: list[Violation] = []
    for path in sorted(qml_dir.rglob("*.qml")):
        rel_path = path.relative_to(qml_dir).as_posix()
        source = path.read_text(encoding="utf-8")
        raw_violations.extend(
            check_qml_source(
                rel_path,
                source,
                selectable_default_immediate=selectable_default_immediate,
            )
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
    """Verify every QML rule on synthetic cases and check the repository baseline."""
    cases: list[tuple[str, str, str, bool]] = [
        (
            "views/List.qml",
            'import QtQuick\nListView { delegate: Item { layer.enabled: true } }\n',
            "no-fbo-in-delegate",
            False,
        ),
        (
            "views/List.qml",
            'import QtQuick\nListView { delegate: Item { Canvas { width: 10; height: 10 } } }\n',
            "no-fbo-in-delegate",
            False,
        ),
        (
            "calls/BadVideo.qml",
            'import QtQuick\nRectangle { layer.enabled: true; FusedVideoOutput {} }\n',
            "no-fbo-on-live-video",
            False,
        ),
        (
            "views/List.qml",
            'import QtQuick\nListView { delegate: Item { Image { source: model.avatarUrl } } }\n',
            "async-image-in-delegate",
            False,
        ),
        (
            "views/Panel.qml",
            'import QtQuick\nColumn { Repeater { model: root.messages.conversations; Item {} } }\n',
            "no-unbounded-repeater",
            False,
        ),
        (
            "views/Row.qml",
            'import QtQuick\nItem { SelectableLabel { onActivated: open() } }\n',
            "selectable-label-immediate",
            False,
        ),
        (
            "views/Row.qml",
            'import QtQuick\nItem { SelectableLabel { activateImmediately: false; onActivated: open() } }\n',
            "selectable-label-immediate",
            True,
        ),
        (
            "chat/Panel.qml",
            'import QtQuick\nRectangle { Behavior on width { NumberAnimation { duration: 150 } } }\n',
            "no-layout-size-animation",
            False,
        ),
        (
            "views/Ticker.qml",
            'import QtQuick\nItem { Timer { interval: 16; repeat: true; running: true } }\n',
            "bounded-fast-timer",
            False,
        ),
        (
            "views/PopupMenu.qml",
            'import QtQuick\nPopup { onClosed: { const x = root.then; root.then = 0; } }\n',
            "no-deferred-menu-action",
            False,
        ),
        (
            "views/Feed.qml",
            'import QtQuick\nListView { reuseItems: !menu.visible }\n',
            "reuse-items-constant",
            False,
        ),
    ]
    for rel, src, expected_rule, default_imm in cases:
        found = check_qml_source(rel, src, selectable_default_immediate=default_imm)
        assert any(v.rule_id == expected_rule for v in found), (
            f"Expected {expected_rule} for {rel}, got {found}"
        )

    # Verify comments/strings and safe constructs produce zero violations.
    safe_src = (
        "import QtQuick\n"
        "Rectangle {\n"
        "  // ListView { delegate: Item { layer.enabled: true; Canvas {} } }\n"
        "  /* Timer { interval: 16; repeat: true; running: true } */\n"
        '  property string note: "Repeater { model: conversations } ListView { reuseItems: !menu.visible }"\n'
        "  layer.enabled: root.radius > 0 && GraphicsInfo.api !== GraphicsInfo.Software\n"
        "  FusedVideoOutput {}\n"
        "  ListView {\n"
        "    reuseItems: true\n"
        "    delegate: Item {\n"
        '      Image { source: "qrc:/icons/plus.svg" }\n'
        "      Image { source: model.avatarUrl; asynchronous: true }\n"
        "    }\n"
        "  }\n"
        "  SelectableLabel { activateImmediately: true; onActivated: open() }\n"
        "  Timer { interval: 16; repeat: true; running: root.visible }\n"
        "}\n"
    )
    safe_found = check_qml_source("calls/Safe.qml", safe_src, selectable_default_immediate=False)
    assert not safe_found, f"Unexpected violations on safe QML: {safe_found}"

    violations, unused = scan_qml_directory(root_dir)
    if violations:
        for v in violations:
            print(v.format(), file=sys.stderr)
        print(f"FAILED: {len(violations)} QML performance violation(s) found.", file=sys.stderr)
        return 1

    note = f" ({len(unused)} allowlist entries already cleaned up)" if unused else ""
    print(f"check_qml_perf.py self-test: PASS (11 rule checks + safe check + repo scan OK{note})")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root directory (or direct QML directory)",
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

    violations, unused = scan_qml_directory(root_dir, strict_allowlist=args.strict_allowlist)
    if violations:
        for v in violations:
            print(v.format(), file=sys.stderr)
        print(f"FAILED: {len(violations)} QML performance violation(s) found.", file=sys.stderr)
        return 1

    if unused:
        print(f"Note: {len(unused)} allowlist entry(s) no longer needed (pass --strict-allowlist to enforce).")
    print("QML performance rules OK: 0 violations.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
