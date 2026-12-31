#!/usr/bin/env python3
"""Pre-build script for PlatformIO and standalone CLI:
Inlines web/hid_protocol.js into web/index.html, safely strips HTML/CSS comments,
gzips web/index.html and web/settings.html deterministically, verifies the combined
gzipped size is <= 12,288 bytes, and writes include/web_assets.h.
"""

from __future__ import annotations

import argparse
import gzip
import re
import sys
from pathlib import Path

MAX_GZIPPED_BYTES = 12288

_IMPORT_RE = re.compile(
    r"""import\s*\*\s*as\s+HidProto\s+from\s+['"]\.\/hid_protocol\.js['"]\s*;?"""
)
_DECL_EXPORT_RE = re.compile(
    r"(?m)^([ \t]*)export[ \t]+(?:(const|let|var)[ \t]+([A-Za-z_$][\w$]*)|((?:async[ \t]+)?function\*?)[ \t]*([A-Za-z_$][\w$]*)|(class)[ \t]+([A-Za-z_$][\w$]*))"
)
_BRACE_EXPORT_RE = re.compile(
    r"(?m)^[ \t]*export[ \t]*\{([^}]*)\}[ \t]*;?[ \t]*\r?\n?"
)
_BLOCK_SPLIT_RE = re.compile(
    r"(<script\b[^>]*>[\s\S]*?</script>|<style\b[^>]*>[\s\S]*?</style>)",
    re.IGNORECASE,
)
_STYLE_PARTS_RE = re.compile(
    r"^(<style\b[^>]*>)([\s\S]*?)(</style>)$",
    re.IGNORECASE,
)
_HTML_COMMENT_RE = re.compile(r"<!--[\s\S]*?-->")


def _strip_css_comments(css: str) -> str:
    """Strip CSS /* ... */ comments while preserving quoted strings."""
    out: list[str] = []
    i = 0
    n = len(css)
    in_quote: str | None = None

    while i < n:
        ch = css[i]
        if in_quote is not None:
            out.append(ch)
            if ch == "\\" and i + 1 < n:
                out.append(css[i + 1])
                i += 2
                continue
            if ch == in_quote:
                in_quote = None
            i += 1
        else:
            if ch in ("'", '"'):
                in_quote = ch
                out.append(ch)
                i += 1
            elif ch == "/" and i + 1 < n and css[i + 1] == "*":
                end = css.find("*/", i + 2)
                if end == -1:
                    break
                i = end + 2
            else:
                out.append(ch)
                i += 1
    return "".join(out)


_SCRIPT_PARTS_RE = re.compile(
    r"<script\b[^>]*>([\s\S]*?)</script>",
    re.IGNORECASE,
)
_RESIDUAL_IMPORT_RE = re.compile(
    r"""(?m)^[ \t]*import\s+[^;]*?\s+from\s+['"][^'"]+['"]"""
)


def minify_html(html: str) -> str:
    """Strip HTML and CSS comments safely without modifying <script> contents."""
    parts = _BLOCK_SPLIT_RE.split(html)
    out: list[str] = []

    for idx, part in enumerate(parts):
        if not part:
            continue
        if idx % 2 == 1:
            lower = part.lstrip().lower()
            if lower.startswith("<style"):
                m = _STYLE_PARTS_RE.match(part)
                if m:
                    open_tag, body, close_tag = m.groups()
                    cleaned_body = _strip_css_comments(body)
                    lines = [line.strip() for line in cleaned_body.splitlines() if line.strip()]
                    out.append(f"{open_tag}{' '.join(lines)}{close_tag}")
                else:
                    out.append(part)
            else:
                # Preserve <script> blocks intact so JS regexes, strings, and URLs (http://) are never altered.
                out.append(part)
        else:
            no_comments = _HTML_COMMENT_RE.sub("", part)
            lines = [line.strip() for line in no_comments.splitlines() if line.strip()]
            if lines:
                out.append("\n".join(lines))

    return "\n".join(out) + "\n"


def inline_hid_protocol(index_html: str, hid_protocol_js: str) -> str:
    """Wrap exported symbols from hid_protocol.js into an IIFE and inline into index.html."""
    if not _IMPORT_RE.search(index_html):
        raise ValueError(
            "Expected `import * as HidProto from './hid_protocol.js';` in index.html"
        )

    exports: list[str] = []
    seen_aliases: set[str] = set()

    def _add_export(entry: str, alias: str) -> None:
        if alias not in seen_aliases:
            seen_aliases.add(alias)
            exports.append(entry)

    def _replace_decl(m: re.Match[str]) -> str:
        indent = m.group(1)
        if m.group(2):  # const/let/var
            kw, name = m.group(2), m.group(3)
        elif m.group(4):  # function
            kw, name = m.group(4), m.group(5)
        else:  # class
            kw, name = m.group(6), m.group(7)
        _add_export(name, name)
        return f"{indent}{kw} {name}"

    stripped = _DECL_EXPORT_RE.sub(_replace_decl, hid_protocol_js)

    def _replace_brace(m: re.Match[str]) -> str:
        items = m.group(1).split(",")
        for raw in items:
            item = raw.strip()
            if not item:
                continue
            as_match = re.match(r"^([A-Za-z_$][\w$]*)\s+as\s+([A-Za-z_$][\w$]*)$", item)
            if as_match:
                orig, alias = as_match.group(1), as_match.group(2)
                _add_export(f"{alias}: {orig}", alias)
            else:
                _add_export(item, item)
        return ""

    stripped = _BRACE_EXPORT_RE.sub(_replace_brace, stripped)

    export_list = ", ".join(exports)
    iife = (
        "const HidProto = (() => {\n"
        f"{stripped.rstrip()}\n"
        f"return {{ {export_list} }};\n"
        "})();"
    )

    inlined = _IMPORT_RE.sub(lambda _: iife, index_html, count=1)

    script_bodies = _SCRIPT_PARTS_RE.findall(inlined)
    bodies_to_check = script_bodies if script_bodies else [inlined]
    for body in bodies_to_check:
        if _RESIDUAL_IMPORT_RE.search(body):
            raise ValueError("Unresolved ES module `import ... from` statement remains in <script> after inlining")

    return inlined


def _format_c_array(name: str, data: bytes) -> str:
    hex_items = [f"0x{b:02x}" for b in data]
    lines: list[str] = []
    for i in range(0, len(hex_items), 16):
        lines.append("    " + ", ".join(hex_items[i : i + 16]))
    body = ",\n".join(lines)
    return (
        f"const uint8_t {name}[] PROGMEM = {{\n"
        f"{body}\n"
        "};\n"
        f"const size_t {name}_LEN = {len(data)};\n"
    )


def embed_web_assets(
    project_root: Path | str,
    out_header: Path | str | None = None,
    max_gz_bytes: int = MAX_GZIPPED_BYTES,
) -> tuple[int, int]:
    """Build include/web_assets.h from web/ files. Returns (index_gz_len, settings_gz_len)."""
    root = Path(project_root)
    web_dir = root / "web"
    header_path = Path(out_header) if out_header is not None else root / "include" / "web_assets.h"

    hid_js_path = web_dir / "hid_protocol.js"
    index_path = web_dir / "index.html"
    settings_path = web_dir / "settings.html"

    for p in (hid_js_path, index_path, settings_path):
        if not p.is_file():
            raise FileNotFoundError(f"Missing required web asset file: {p}")

    hid_js = hid_js_path.read_text(encoding="utf-8")
    index_html = index_path.read_text(encoding="utf-8")
    settings_html = settings_path.read_text(encoding="utf-8")

    inlined_index = inline_hid_protocol(index_html, hid_js)
    min_index = minify_html(inlined_index)
    min_settings = minify_html(settings_html)

    index_gz = gzip.compress(min_index.encode("utf-8"), compresslevel=9, mtime=0)
    settings_gz = gzip.compress(min_settings.encode("utf-8"), compresslevel=9, mtime=0)

    total_gz = len(index_gz) + len(settings_gz)
    if total_gz > max_gz_bytes:
        raise ValueError(
            f"Combined gzipped web assets ({total_gz} bytes) exceed budget of {max_gz_bytes} bytes "
            f"(index.html.gz={len(index_gz)}, settings.html.gz={len(settings_gz)})"
        )

    header_content = (
        "#pragma once\n"
        "\n"
        "#include <cstddef>\n"
        "#include <cstdint>\n"
        "\n"
        "#if __has_include(<pgmspace.h>)\n"
        "#include <pgmspace.h>\n"
        "#elif !defined(PROGMEM)\n"
        "#define PROGMEM\n"
        "#endif\n"
        "\n"
        f"{_format_c_array('INDEX_HTML_GZ', index_gz)}\n"
        f"{_format_c_array('SETTINGS_HTML_GZ', settings_gz)}"
    )

    header_path.parent.mkdir(parents=True, exist_ok=True)
    if not header_path.exists() or header_path.read_text(encoding="utf-8") != header_content:
        header_path.write_text(header_content, encoding="utf-8")

    return len(index_gz), len(settings_gz)


# PlatformIO SCons pre-build hook (guarded so unittest/CLI imports work cleanly)
try:
    Import("env")  # type: ignore[name-defined]
    _pio_env = env  # type: ignore[name-defined]
except NameError:
    _pio_env = None

if _pio_env is not None:
    _proj_dir = Path(_pio_env.subst("$PROJECT_DIR"))
    _idx_len, _set_len = embed_web_assets(_proj_dir)
    print(
        f"[embed_web] Generated include/web_assets.h "
        f"(index={_idx_len} B, settings={_set_len} B, total={_idx_len + _set_len}/{MAX_GZIPPED_BYTES} B)"
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Embed and gzip web assets into include/web_assets.h")
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Project root directory containing web/ (default: repo root)",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=None,
        help="Output header path (default: <root>/include/web_assets.h)",
    )
    args = parser.parse_args(argv)
    idx_len, set_len = embed_web_assets(args.root, args.output)
    print(
        f"Embedded web assets: index={idx_len} B, settings={set_len} B, "
        f"total={idx_len + set_len}/{MAX_GZIPPED_BYTES} B"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
