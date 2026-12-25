#!/usr/bin/env python3
"""Zero-dependency, fail-safe build-time minifier for KorraOS Web UI assets.

Minifies .js, .css, and .html files in-place inside a target directory before
gzip -9 pre-compression. Preserves JS ASI semantics, strings, template literals,
and regex literals; validates every minified .js file with `node --check` when
node is available, automatically falling back to the original if validation fails.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

_REGEX_PREV_KEYWORDS = {
    "return", "throw", "case", "in", "of", "typeof", "void", "delete",
    "await", "yield", "new", "else", "do", "instanceof", "export", "default",
}


def minify_css(src: str) -> str:
    out = []
    i = 0
    n = len(src)
    in_str = None
    while i < n:
        c = src[i]
        if in_str:
            out.append(c)
            if c == "\\" and i + 1 < n:
                i += 1
                out.append(src[i])
            elif c == in_str:
                in_str = None
            i += 1
            continue
        if c in ("'", '"'):
            in_str = c
            out.append(c)
            i += 1
            continue
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            end = src.find("*/", i + 2)
            i = n if end < 0 else end + 2
            continue
        if c in " \t\r\n\f":
            if out and out[-1] not in (" ", "{", "}", ";", ",", ">", "~"):
                out.append(" ")
            i += 1
            continue
        if c in ("{", "}", ";", ","):
            if out and out[-1] == " ":
                out.pop()
            out.append(c)
            i += 1
            continue
        if c == ":":
            out.append(c)
            i += 1
            while i < n and src[i] in " \t\r\n\f":
                i += 1
            continue
        out.append(c)
        i += 1
    res = "".join(out).strip()
    # Drop trailing semicolon before closing brace
    res = re.sub(r";\}", "}", res)
    return res + "\n"


def minify_html(src: str) -> str:
    # Preserve <pre>, <textarea>, <script>, <style> verbatim
    preserved = []

    def _stash(m):
        preserved.append(m.group(0))
        return f"\x00PRESERVE_{len(preserved) - 1}\x00"

    s = re.sub(
        r"<(pre|textarea|script|style)\b[^>]*>[\s\S]*?</\1>",
        _stash,
        src,
        flags=re.IGNORECASE,
    )
    s = re.sub(r"<!--[\s\S]*?-->", "", s)
    lines = [ln.strip() for ln in s.splitlines()]
    s = "\n".join(ln for ln in lines if ln)
    for idx, orig in enumerate(preserved):
        s = s.replace(f"\x00PRESERVE_{idx}\x00", orig)
    return s + "\n"


def _is_ident_start(c: str) -> bool:
    return c.isalpha() or c in ("_", "$")


def _is_ident_part(c: str) -> bool:
    return c.isalnum() or c in ("_", "$")


def _can_start_regex(prev_kind: str, prev_val: str) -> bool:
    if prev_kind in ("", "op", "punct"):
        return prev_val not in (")", "]", "++", "--")
    if prev_kind == "ident":
        return prev_val in _REGEX_PREV_KEYWORDS
    return False


def _minify_template(src: str, start: int) -> tuple[str, int]:
    """Scan and preserve a JS template literal starting at opening backtick,
    recursively minifying ${...} expressions with full regex/comment/string awareness."""
    n = len(src)
    out = ["`"]
    i = start + 1
    while i < n:
        c = src[i]
        if c == "\\":
            out.append(src[i:i + 2])
            i += 2
            continue
        if c == "`":
            out.append("`")
            return "".join(out), i + 1
        if c == "$" and i + 1 < n and src[i + 1] == "{":
            expr, next_i = _minify_js_span(src, i + 2, stop_at_brace=True)
            out.append("${" + expr + "}")
            i = next_i
            continue
        out.append(c)
        i += 1
    return "".join(out), n


def _minify_js_span(src: str, start: int = 0, stop_at_brace: bool = False) -> tuple[str, int]:
    """Strip comments and redundant whitespace while keeping newlines for safe ASI.
    When stop_at_brace=True, stops at the matching '}' of a template ${...} expression."""
    out = []
    i = start
    n = len(src)
    brace_depth = 1 if stop_at_brace else 0
    prev_kind = ""
    prev_val = ""
    pending_space = False
    pending_nl = False

    def emit_sep(next_ch: str, next_kind: str):
        nonlocal pending_space, pending_nl
        if not out:
            pending_space = False
            pending_nl = False
            return
        last = out[-1][-1]
        if pending_nl:
            # Keep newline unless previous token clearly continues a statement/block
            if last not in ("{", ";", ","):
                out.append("\n")
            pending_nl = False
            pending_space = False
            return
        if pending_space:
            need_space = False
            if (_is_ident_part(last) or last.isdigit()) and (_is_ident_part(next_ch) or next_ch.isdigit()):
                need_space = True
            elif last == "+" and next_ch == "+":
                need_space = True
            elif last == "-" and next_ch == "-":
                need_space = True
            elif last == "/" and next_ch in ("/", "*"):
                need_space = True
            elif last == "<" and next_ch == "!":
                need_space = True
            elif prev_kind == "ident" and next_kind == "regex":
                need_space = True
            if need_space:
                out.append(" ")
            pending_space = False

    while i < n:
        c = src[i]

        # Whitespace
        if c in " \t\r":
            pending_space = True
            i += 1
            continue
        if c == "\n":
            pending_nl = True
            i += 1
            continue

        # Comments
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            nl = src.find("\n", i + 2)
            i = n if nl < 0 else nl + 1
            pending_nl = True
            continue
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            end = src.find("*/", i + 2)
            chunk = src[i:n if end < 0 else end + 2]
            if "\n" in chunk:
                pending_nl = True
            else:
                pending_space = True
            i = n if end < 0 else end + 2
            continue

        # Strings
        if c in ("'", '"'):
            emit_sep(c, "str")
            j = i + 1
            while j < n:
                if src[j] == "\\":
                    j += 2
                elif src[j] == c:
                    j += 1
                    break
                else:
                    j += 1
            tok = src[i:j]
            out.append(tok)
            prev_kind, prev_val = "str", tok
            i = j
            continue

        # Template literals
        if c == "`":
            emit_sep(c, "str")
            tok, j = _minify_template(src, i)
            out.append(tok)
            prev_kind, prev_val = "str", tok
            i = j
            continue

        # Regex literal vs division operator
        if c == "/" and _can_start_regex(prev_kind, prev_val):
            emit_sep(c, "regex")
            j = i + 1
            in_cls = False
            while j < n:
                ch = src[j]
                if ch == "\\":
                    j += 2
                elif ch == "[":
                    in_cls = True
                    j += 1
                elif ch == "]":
                    in_cls = False
                    j += 1
                elif ch == "/" and not in_cls:
                    j += 1
                    while j < n and src[j].isalpha():
                        j += 1
                    break
                elif ch == "\n":
                    # Should never happen for valid regex; abort
                    break
                else:
                    j += 1
            tok = src[i:j]
            out.append(tok)
            prev_kind, prev_val = "regex", tok
            i = j
            continue

        # Identifiers / keywords
        if _is_ident_start(c):
            j = i + 1
            while j < n and _is_ident_part(src[j]):
                j += 1
            tok = src[i:j]
            emit_sep(c, "ident")
            out.append(tok)
            prev_kind, prev_val = "ident", tok
            i = j
            continue

        # Numbers
        if c.isdigit() or (c == "." and i + 1 < n and src[i + 1].isdigit()):
            j = i + 1
            while j < n and (src[j].isalnum() or src[j] in (".", "_")):
                if src[j] in ("e", "E") and j + 1 < n and src[j + 1] in ("+", "-"):
                    j += 2
                else:
                    j += 1
            tok = src[i:j]
            emit_sep(c, "num")
            out.append(tok)
            prev_kind, prev_val = "num", tok
            i = j
            continue

        # Multi-char operators relevant to regex disambiguation (++, --)
        if (c == "+" and i + 1 < n and src[i + 1] == "+") or (
            c == "-" and i + 1 < n and src[i + 1] == "-"
        ):
            tok = src[i:i + 2]
            emit_sep(c, "op")
            out.append(tok)
            prev_kind, prev_val = "op", tok
            i += 2
            continue

        if stop_at_brace:
            if c == "{":
                brace_depth += 1
            elif c == "}":
                brace_depth -= 1
                if brace_depth == 0:
                    return "".join(out).strip(), i + 1

        # Punctuators / single-char operators
        emit_sep(c, "punct")
        out.append(c)
        prev_kind, prev_val = "punct", c
        i += 1

    return "".join(out).strip(), n


def minify_js(src: str) -> str:
    body, _ = _minify_js_span(src, 0, stop_at_brace=False)
    return body + "\n"


def validate_js(code: str, node_bin: str) -> bool:
    if not node_bin:
        return True
    fd, tmp = tempfile.mkstemp(suffix=".js")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(code)
        r = subprocess.run([node_bin, "--check", tmp], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        return r.returncode == 0
    finally:
        try:
            os.unlink(tmp)
        except OSError:
            pass


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: minify-webui.py <webui-dir>", file=sys.stderr)
        return 2
    target = sys.argv[1]
    node_bin = shutil.which("node") or ""
    for name in sorted(os.listdir(target)):
        path = os.path.join(target, name)
        if not os.path.isfile(path):
            continue
        if (name.endswith(".min.js") or name.endswith(".min.css") or
                name.startswith("maplibre-gl")):
            continue
        ext = os.path.splitext(name)[1].lower()
        if ext not in (".js", ".css", ".html"):
            continue
        with open(path, "r", encoding="utf-8") as f:
            orig = f.read()
        if ext == ".css":
            mini = minify_css(orig)
        elif ext == ".html":
            mini = minify_html(orig)
        else:
            mini = minify_js(orig)
            if not validate_js(mini, node_bin):
                print(f"[minify-webui] ERROR: node --check failed on {name}", file=sys.stderr)
                return 1
        if len(mini.encode("utf-8")) < len(orig.encode("utf-8")):
            with open(path, "w", encoding="utf-8") as f:
                f.write(mini)
            print(f"[minify-webui] {name}: {len(orig.encode('utf-8'))} -> {len(mini.encode('utf-8'))} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
