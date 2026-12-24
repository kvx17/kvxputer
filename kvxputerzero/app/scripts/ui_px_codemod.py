#!/usr/bin/env python3
"""Wrap literal layout pixels in ui::px() so one screen source serves every UI profile.

The compact (Cardputer Zero) profile defines ui::px(n) == n, so the rewritten code
compiles to the same values there; the large (HackberryPi CM5) profile doubles them.

What gets rewritten (src/view/**, src/app/*.cpp):
  * integer literals in the pixel arguments of LVGL geometry/style calls
    (lv_obj_set_size/pos/x/y/width/height, lv_obj_align(_to) offsets, scroll_by/to,
    lv_obj_set_style_<pad|margin|radius|border_width|...>, lv_style_set_<same>);
    literals that are factors or divisors (next to * / %), indexes or comparison
    operands are left alone, as are LV_PCT()/lv_pct() and nested getter calls;
    bare 320 / 170 become the profile screen width / height, 312 / 316 full width
    minus the inset
  * `constexpr int kFooH = 12;`-style constants whose name ends in a pixel suffix
  * `y += 16;` steps on pixel-named locals, and initializers derived from the screen
    metrics (`int w = view::kScreenWidth - 20;`)

Usage: scripts/ui_px_codemod.py [--dry-run] [--report FILE] [paths...]
Running it twice is a no-op (already wrapped values are skipped).
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
DEFAULT_PATHS = [ROOT / "src" / "view", ROOT / "src" / "app"]
SKIP_FILES = {
    "desktop_simulator_frame.cpp", "desktop_simulator_frame.h",
    "desktop_virtual_keypad.cpp", "desktop_virtual_keypad.h", "ui_profile.h",
    "matrix_rain_hd.cpp", "matrix_rain_hd.h",  # written in real pixels for the large profile
}

# call name -> indexes of pixel arguments
CALLS: dict[str, tuple[int, ...]] = {
    "lv_obj_set_size": (1, 2),
    "lv_obj_set_width": (1,),
    "lv_obj_set_height": (1,),
    "lv_obj_set_content_width": (1,),
    "lv_obj_set_content_height": (1,),
    "lv_obj_set_pos": (1, 2),
    "lv_obj_set_x": (1,),
    "lv_obj_set_y": (1,),
    "lv_obj_align": (2, 3),
    "lv_obj_align_to": (3, 4),
    "lv_obj_set_ext_click_area": (1,),
    "lv_obj_scroll_by": (1, 2),
    "lv_obj_scroll_by_bounded": (1, 2),
    "lv_obj_scroll_to": (1, 2),
    "lv_obj_scroll_to_x": (1,),
    "lv_obj_scroll_to_y": (1,),
    # view/kvx_style.h helpers (qualified or called from inside namespace view)
    "view::align": (2, 3),
    "align": (2, 3),
    "view::set_pad_start": (1,),
    "set_pad_start": (1,),
    "view::style_tile": (1,),
    "style_tile": (1,),
    "view::make_list": (1,),
    "make_list": (1,),
    "view::make_panel": (1,),
    "make_panel": (1,),
    # screen-local helpers that take x / y / w / h
    "make_cell": (1, 2, 3, 4),        # HidRemoteScreen
    "make_focus_row": (0, 1),         # HomeControlPanel
    "make_half_row": (0, 1, 2, 3),    # HomeControlPanel
    "style_status": (2,),             # TitleBar
    "make_rect": (1, 2, 3, 4),        # GuitarChordsScreen (parent, x, y, w, h, color)
    "add_line": (1,),                 # MapScreen overlay (text, y)
    "make_line": (0,),                # HomeLayoutScreen (y, title, out)
    "keys_.build": (3, 4),            # CalcKeyBar::build(parent, tokens, font, y, width, ...)
    "view::make_line_input": (3,),
    "make_line_input": (3,),
}
STYLE_PROPS = (
    r"pad_\w+|margin_\w+|radius|border_width|outline_width|outline_pad|line_width|"
    r"line_dash_width|line_dash_gap|arc_width|shadow_width|shadow_spread|shadow_offset_x|"
    r"shadow_offset_y|translate_x|translate_y|width|height|min_width|max_width|min_height|"
    r"max_height|length|text_letter_space|text_line_space|transform_width|transform_height|x|y"
)
STYLE_CALL_RE = re.compile(r"\b(lv_obj_set_style_(?:%s)|lv_style_set_(?:%s))\s*\(" % (STYLE_PROPS, STYLE_PROPS))
PLAIN_CALL_RE = re.compile(
    r"(?<![:\w.>])(%s)\s*\(" % "|".join(re.escape(c) for c in sorted(CALLS, key=len, reverse=True))
)

# Calls whose contents are never pixels (or are already profile-scaled).
SKIP_INNER = {
    "LV_PCT", "lv_pct", "px", "font_px", "sizeof", "tr", "N_", "LV_GRID_FR",
    "lv_font_get_line_height", "lv_color_hex", "lv_color_make", "LV_COORD_MAX",
}
SKIP_INNER_PREFIX = ("lv_obj_get_", "lv_display_get_", "lv_text_", "lv_label_get_")

PX_SUFFIX_RE = re.compile(
    r"^k[A-Za-z0-9_]*?(H|W|Gap|Top|Y|X|Left|Right|Width|Bottom|Pad|PadV|Height|Inset|Border|"
    r"Swatch|Slack|Reserve|Cross|Btn|MagnetPx|QrPx|QuietPx|AvgCharPx|DotSize|QrSize|"
    r"ScrollStep|PageScroll|LineScroll|VizBase|VizMax|Margin|Radius|Spacing|Indent)$"
)
# Pixel-looking names that are not layout pixels.
CONST_EXCLUDE = {"kDetectJpegWidth", "kKvxLogoW", "kKvxLogoH", "kTile", "kDrawW"}
CONST_RE = re.compile(
    r"^(?P<head>\s*(?:static\s+)?(?:inline\s+)?constexpr\s+(?:int|int32_t|int16_t|lv_coord_t|uint16_t|"
    r"uint32_t|unsigned)\s+(?P<name>k[A-Za-z0-9_]+)\s*=\s*)(?P<val>-?\d+)(?P<tail>\s*;.*)$",
    re.M,
)

TOKEN_RE = re.compile(
    r"""(?P<ws>\s+)|(?P<str>"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*')|"""
    r"""(?P<num>0[xX][0-9a-fA-F]+[uUlL]*|\d+\.\d*(?:[eE][-+]?\d+)?[fF]?|\d+[uUlLfF]*)|"""
    r"""(?P<id>[A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)*)|"""
    r"""(?P<op><<|>>|<=|>=|==|!=|&&|\|\||->|::|[-+*/%<>()\[\]{}?:,!&|^~.=])"""
)
# Operands that are counts or indexes: `cols - 1`, `i + 1` are not pixels.
COUNT_NAME_RE = re.compile(
    r"(^|_|::)(n|i|j|idx|index|count|cols|rows|col|row|len|num|page|pages|slot|slots|players|items|lines|"
    r"size|kCols|kRows|kCount|dot|attempts|pos|xpos|ypos)_?$|(Count|Cols|Rows|Num|Index|Len|Slots|Attempts)_?$"
)
PIXEL_NAME_RE = re.compile(r"kScreen|kContent|BarHeight|Width|Height|(^|_)(w|h)_?$|_w_?$|_h_?$|W$|H$")
NON_PIXEL_NEIGHBOURS = {"*", "/", "%", "<<", ">>", "<", ">", "<=", ">=", "==", "!=", "&&", "||", "!", "[", "]", "&", "|", "^"}


def tokenize(text: str) -> list[tuple[str, str]]:
    out = []
    pos = 0
    while pos < len(text):
        m = TOKEN_RE.match(text, pos)
        if not m:
            out.append(("op", text[pos]))
            pos += 1
            continue
        kind = m.lastgroup
        out.append((kind, m.group()))
        pos = m.end()
    return out


def transform_expr(expr: str, metrics: bool = True) -> str:
    toks = tokenize(expr)
    sig = [i for i, (k, _) in enumerate(toks) if k != "ws"]
    out = list(t for _, t in toks)
    # Mark ranges inside skipped calls.
    skipped = set()
    for si, i in enumerate(sig):
        kind, tok = toks[i]
        if kind == "id" and si + 1 < len(sig) and toks[sig[si + 1]][1] == "(":
            base = tok.split("::")[-1]
            if base in SKIP_INNER or tok in SKIP_INNER or base.startswith(SKIP_INNER_PREFIX):
                depth = 0
                for sj in range(si + 1, len(sig)):
                    t = toks[sig[sj]][1]
                    if t == "(":
                        depth += 1
                    elif t == ")":
                        depth -= 1
                    skipped.add(sig[sj])
                    if depth == 0:
                        break
    for si, i in enumerate(sig):
        kind, tok = toks[i]
        if kind != "num" or i in skipped:
            continue
        if not re.fullmatch(r"\d+[uUlL]*", tok):
            continue  # hex, float
        value = int(re.match(r"\d+", tok).group())
        if value == 0:
            continue
        prev = toks[sig[si - 1]][1] if si > 0 else None
        nxt = toks[sig[si + 1]][1] if si + 1 < len(sig) else None
        prev2 = toks[sig[si - 2]][1] if si > 1 else None
        nxt2 = toks[sig[si + 2]][1] if si + 2 < len(sig) else None
        # `i * 16` is a pixel stride; `w * 2`, `w / 2`, `x % 8`, `kScreenWidth * 25 / 100` are ratios.
        other = prev2 if prev == "*" else nxt2 if nxt == "*" else None
        stride = (
            value >= 4
            and value not in (10, 100, 1000, 1024)
            and other is not None
            and not PIXEL_NAME_RE.search(other)
            and other != ")"
            and other not in ("dot", "scale", "ui::kUi.scale")  # already a scale factor
            and ((prev == "*" and nxt not in NON_PIXEL_NEIGHBOURS) or (nxt == "*" and prev not in NON_PIXEL_NEIGHBOURS))
        )
        nxt3 = toks[sig[si + 3]][1] if si + 3 < len(sig) else None
        # `cols - 1`, `n + 1`: count arithmetic (but `24 + i * 15` is a pixel offset).
        if prev in ("+", "-") and prev2 and COUNT_NAME_RE.search(prev2):
            continue
        if nxt in ("+", "-") and nxt2 and COUNT_NAME_RE.search(nxt2) and nxt3 != "*" and prev not in ("+", "-"):
            continue
        if not stride and (prev in NON_PIXEL_NEIGHBOURS or nxt in NON_PIXEL_NEIGHBOURS):
            continue
        if prev is not None and toks[sig[si - 1]][0] == "id" and prev in ("px", "ui::px"):
            continue
        standalone = prev in (None, "(", ",", "?", ":", "+", "-") and nxt in (None, ")", ",", "?", ":", "+", "-")
        if not metrics:
            out[i] = f"ui::px({tok})"
        elif value == 320 and standalone:
            out[i] = "ui::kUi.screen_width"
        elif value in (312, 316) and standalone and prev not in ("+", "-"):
            # Full-width rows inset by 8 / 4 px on the 320 px panel.
            out[i] = f"(ui::kUi.screen_width - ui::px({320 - value}))"
        elif value == 170 and standalone:
            out[i] = "ui::kUi.screen_height"
        else:
            out[i] = f"ui::px({tok})"
    return "".join(out)


def split_args(text: str, start: int) -> tuple[list[tuple[int, int]], int] | None:
    """text[start] is just after '('. Returns arg spans and index of the closing ')'."""
    depth = 0
    spans = []
    arg_start = start
    i = start
    while i < len(text):
        c = text[i]
        if c in "\"'":
            q = c
            i += 1
            while i < len(text) and text[i] != q:
                i += 2 if text[i] == "\\" else 1
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                spans.append((arg_start, i))
                return spans, i
            depth -= 1
        elif c == "," and depth == 0:
            spans.append((arg_start, i))
            arg_start = i + 1
        elif c == "/" and text.startswith("//", i):
            nl = text.find("\n", i)
            i = len(text) if nl < 0 else nl
            continue
        i += 1
    return None


def rewrite_calls(text: str, report: list[str], path: str) -> str:
    out = []
    pos = 0
    pattern = re.compile(PLAIN_CALL_RE.pattern + "|" + STYLE_CALL_RE.pattern)
    while True:
        m = pattern.search(text, pos)
        if not m:
            out.append(text[pos:])
            break
        name = m.group(1) or m.group(2)
        indexes = CALLS.get(name, (1,))
        parsed = split_args(text, m.end())
        if not parsed:
            out.append(text[pos:m.end()])
            pos = m.end()
            continue
        spans, close = parsed
        out.append(text[pos:m.end()])
        cursor = m.end()
        for idx, (a, b) in enumerate(spans):
            out.append(text[cursor:a])
            arg = text[a:b]
            if idx in indexes:
                new = transform_expr(arg)
                if new != arg:
                    line = text.count("\n", 0, a) + 1
                    report.append(f"{path}:{line}: {name}: {arg.strip()} -> {new.strip()}")
                arg = new
            out.append(arg)
            cursor = b
        out.append(text[cursor:close])
        pos = close
    return "".join(out)


def rewrite_consts(text: str, report: list[str], path: str) -> str:
    def repl(m: re.Match) -> str:
        name, val = m.group("name"), m.group("val")
        if name in CONST_EXCLUDE or not PX_SUFFIX_RE.match(name) or int(val) == 0:
            return m.group(0)
        line = text.count("\n", 0, m.start()) + 1
        report.append(f"{path}:{line}: const {name} = {val} -> ui::px({val})")
        return f"{m.group('head')}ui::px({val}){m.group('tail')}"

    return CONST_RE.sub(repl, text)


PIXEL_VAR_RE = re.compile(
    r"^(x|y|w|h|cx|cy|x0|y0|x1|y1|top|left|right|bottom)$|(_x|_y|_w|_h|_top|_left|_x0|_y0)_?$"
)
STEP_RE = re.compile(r"^(?P<head>\s*(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*[-+]=\s*)(?P<val>\d+)(?P<tail>\s*;.*)$", re.M)
METRIC_INIT_RE = re.compile(
    r"^(?P<head>[^;=\n]*?[A-Za-z0-9_\]]\s*=\s*)(?P<rhs>[^;\n]*\bk(?:ScreenWidth|ScreenHeight|ContentHeight|"
    r"TitleBarHeight|ActionBarHeight|NavBarHeight)\b[^;\n]*)(?P<tail>;.*)$",
    re.M,
)


LOCAL_PIXEL_NAME_RE = re.compile(
    r"^(x|y|w|h|x0|y0|cx|cy|top|bottom|margin|pad|padding|gap|inset|indent|spacing|"
    r"row_h|line_h|cell_h|cell_w|offset)$|(_y|_x|_w|_h|_top|_gap|_pad|_room|_margin|_inset|_left|_right|_bottom)$"
)
LOCAL_DECL_RE = re.compile(
    r"^(?P<head>\s*(?:const\s+|constexpr\s+|static\s+)*(?:int|int32_t|lv_coord_t)\s+(?P<name>[a-z][a-z0-9_]*)\s*=\s*)"
    r"(?P<rhs>[^;,\n]*)(?P<tail>;.*)$",
    re.M,
)


def rewrite_locals(text: str, report: list[str], path: str) -> str:
    def repl(m: re.Match) -> str:
        name, rhs = m.group("name"), m.group("rhs")
        if not LOCAL_PIXEL_NAME_RE.search(name) or COUNT_NAME_RE.search(name):
            return m.group(0)
        if "ui::px" in rhs or not re.search(r"\b\d+\b", rhs):
            return m.group(0)
        new = transform_expr(rhs, metrics=False)
        if new == rhs:
            return m.group(0)
        line = text.count("\n", 0, m.start()) + 1
        report.append(f"{path}:{line}: local {name} = {rhs.strip()} -> {new.strip()}")
        return m.group("head") + new + m.group("tail")

    return LOCAL_DECL_RE.sub(repl, text)


def rewrite_steps(text: str, report: list[str], path: str) -> str:
    def step(m: re.Match) -> str:
        if not PIXEL_VAR_RE.search(m.group("name")) or int(m.group("val")) == 0:
            return m.group(0)
        line = text.count("\n", 0, m.start()) + 1
        report.append(f"{path}:{line}: step {m.group('name')} {m.group('val')} -> ui::px({m.group('val')})")
        return f"{m.group('head')}ui::px({m.group('val')}){m.group('tail')}"

    def init(m: re.Match) -> str:
        head = m.group("head")
        if "==" in head or "!=" in head or "<=" in head or ">=" in head or head.strip().startswith("//"):
            return m.group(0)
        rhs = m.group("rhs")
        if re.search(r",\s*[A-Za-z_]\w*\s*=", rhs):
            return m.group(0)  # `int cols = 4, gap = 2, ...`: mixed declarators, fix by hand
        new = transform_expr(rhs)
        if new == rhs:
            return m.group(0)
        line = text.count("\n", 0, m.start()) + 1
        report.append(f"{path}:{line}: init {rhs.strip()} -> {new.strip()}")
        return head + new + m.group("tail")

    return METRIC_INIT_RE.sub(init, STEP_RE.sub(step, text))


def ensure_include(text: str) -> str:
    if "ui_profile.h" in text or '"theme.h"' in text:
        return text
    m = re.search(r'^#include ".*"\n', text, re.M) or re.search(r"^#include .*\n", text, re.M)
    if not m:
        return '#include "ui_profile.h"\n' + text
    return text[: m.end()] + '#include "ui_profile.h"\n' + text[m.end():]


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("paths", nargs="*", type=pathlib.Path)
    ap.add_argument("--dry-run", action="store_true")
    ap.add_argument("--report", type=pathlib.Path)
    args = ap.parse_args()

    files: list[pathlib.Path] = []
    for p in args.paths or DEFAULT_PATHS:
        files += [p] if p.is_file() else sorted(p.rglob("*.cpp")) + sorted(p.rglob("*.h"))
    report: list[str] = []
    changed = 0
    for f in files:
        if f.name in SKIP_FILES:
            continue
        text = f.read_text()
        rel = str(f.relative_to(ROOT)) if f.is_relative_to(ROOT) else str(f)
        new = rewrite_calls(text, report, rel)
        new = rewrite_consts(new, report, rel)
        new = rewrite_steps(new, report, rel)
        new = rewrite_locals(new, report, rel)
        if new != text:
            new = ensure_include(new)
            changed += 1
            if not args.dry_run:
                f.write_text(new)
    if args.report:
        args.report.write_text("\n".join(report) + "\n")
    print(f"{len(report)} rewrites in {changed} files{' (dry run)' if args.dry_run else ''}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
