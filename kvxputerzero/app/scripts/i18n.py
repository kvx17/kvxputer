#!/usr/bin/env python3
"""Translation workflow for the on-device UI. Needs gettext (xgettext, msgmerge, msgfmt).

  i18n.py extract        collect tr()/trc()/trn()/N_() strings into i18n/*.pot, update i18n/*.po
  i18n.py build          compile i18n/*.po to assets/i18n/*.mo (checked in, used by the app), and the Hindi font
  i18n.py fonts          make the other assets/fonts/i18n/*.otf (checked in); needs fontTools and Noto Sans installed
  i18n.py check          fail on missing or broken translations (see check() below); needs fontTools, Pillow
  i18n.py lint           list UI text in finished files that is not translatable yet
  i18n.py status         progress and native-review count per language
  i18n.py pseudo OUT.mo  test language: every translated string becomes [!Ţéxţ~~~!]

A "# needs-native-review" line above an entry marks a draft; delete it once a native speaker agrees.
Hindi needs uharfbuzz for build, fonts and check: python3 -m venv --system-site-packages DIR, pip install uharfbuzz.
"// i18n: max N px at S" above a call makes check() enforce the width at font size S.
"""
import functools
import re
import subprocess
import sys
import tempfile
import unicodedata
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PO_DIR = ROOT / "i18n"
MO_DIR = ROOT / "assets/i18n"
POT = PO_DIR / "kvxputerzero.pot"
FONT_DIR = ROOT / "assets/fonts"
FONTS = ["NotoSans-Bold.ttf", "NotoSans-Regular.ttf"]
# Languages Noto Sans lacks: font family, and the national standard whose characters are included
# besides those the translations use, so that common SSIDs and file names are readable too.
SCRIPT_FONTS = {"zh-Hans": ("Noto Sans CJK SC", "gb2312"), "ja": ("Noto Sans CJK JP", "euc_jp"),
                "ar": ("Noto Sans Arabic UI", "arabic")}
RTL = {"ar"}
# LVGL draws one glyph per character and cannot join or reorder these scripts. So HarfBuzz shapes the
# translations here, and every syllable becomes one ready-made glyph under a private code (see Baked).
# Font family, and the Unicode block, whose plain letters are included for text from outside the app.
SHAPED = {"hi": ("Noto Sans Devanagari UI", range(0x900, 0x980))}
# Their names, shown in any language, have codes of their own; kLanguages in i18n.h spells them.
SHAPED_NAMES = {"hi": "हिन्दी"}
BAKED, BAKED_NAMES = 0xF1000, 0xF4F00  # below U+F1000 LVGL's Arabic code could mistake them
# Blocks LVGL draws Arabic with: letters, and their joined forms (lv_text_ap.c).
ARABIC = [*range(0x600, 0x700), *range(0xFB50, 0xFE00), *range(0xFE70, 0xFF00)]
LRM, ALM = "\u200e", "\u061c"  # invisible left-to-right and Arabic marks
MIN_SCRIPT_PX = 12  # kMinScriptPx in asset_manager.cpp
QUESTION = ("?", "？", "؟")
REVIEW = "needs-native-review"

# Files whose UI text is fully translatable. Add files here as they are finished.
LINTED = """
src/app/app.cpp src/app/screen_manager.cpp src/view/favorites_actions.cpp
src/model/tool_registry.h src/model/channel_registry.h src/model/launch_catalog.cpp
src/view/screens/{about,channel_grid,doc,home_layout,home_layout_table,info,kvx,options_list,prompt,result_list,run,search,shortcut_capture,shortcut_pick,work}_screen.cpp
src/view/date_text.h src/view/screens/{chronometer,clock_face,clock_world,counter,csv_sheet,life_counter,timer}_screen.cpp
src/view/screens/{pda_calendar,pda_edit,pda_hub,pda_list,pda_view,pda_world_clock,weather,weather_settings}_screen.cpp
src/view/screens/{audio,audio_bypass,camera,camera_settings,dtmf_dialer,file_share,file_text,gallery,guitar_chords,mass_storage,metronome,qr_scan,radio,sam,world_radio}_screen.cpp
src/view/screens/audio_screen.h src/tools/guitar_chords_lib.cpp
src/view/screens/ai_{chat,code,editor,models,project,run,vision}_screen.cpp
src/view/screens/{calculator,cvss_calc,elements_table,eng_calc,flashlight,level,passgen,totp_show}_screen.cpp
src/view/screens/dictionary_{entry,flashcards,languages,lookup,manage}_screen.cpp
src/app/gps_screens.cpp src/view/screens/{map,wardrive}_screen.cpp
src/view/screens/{net_analyzer_screen,net_instrument,wifi_analyzer_screen}.cpp
src/view/screens/hid_remote_screen.cpp
src/view/screens/{jam_detect,rf_listen,rf_record,rf_replay,rf_send_code,rf_send_test,rf_settings,rf_spectrum}_screen.cpp
src/view/widgets/{action_bar,calc_help_modal,context_menu,help_popup,home_control_panel,navbar,titlebar,toast}.cpp
""".split()

# Literals that are not UI text: ids, paths, file and log formats, key and product names.
NOT_TEXT = re.compile(
    r"""^(?:[a-z0-9_:.\-+/=]*          # ids, stages, option names
        |/.*|.*\.(?:h|ttf|png|conf|json|mo|uiscript|csv|CSV|gpx)
        |(?:%[-\d.]*[lz]*[a-zA-Z]|[\W\d_])*      # only placeholders and punctuation
        |__\w+__\|*|CSV|hPa|\[x\]\ |\ v|KVX_\w+|[A-Z][A-Z_]{3,}=
        |A|IP|URL|SSIDs|BSSIDs|Ping|Dig|Curl-lite|WireGuard|MQTT
        |[A-Z]|F\d+|PgUp|PgDn|SPC|Spc|Enter|OK|Vol[+-]|\\b  # keys
        |Esc|ESC|\^v|B\ V\ N\ R|F\ X\ Z\ C|F\ /\ X|Z/Left|C/Right|DEG|RAD|GitHub|Language|\ /\ Language
        |XDG_CONFIG_HOME|HOME|model\ name|Processor|Hardware|Model|PMF|could\ not|Y  # compared or read, not shown
        |SSID|BSSID|MAC|RSSI|GPS|HDOP|UTC|UART|CVE|BLE|FLAG|WIFI|Wi-Fi|WEP|WPA\d?|[MG]Hz|dBm  # names and units
        |%[-\d.]*[lz]*[a-z]\ (?:m|km|ft|mi|ms|dBm)
        |US|EU|PA|RX\ BW|OOK\d*|2-FSK|FSK|RAW|\ *DEMO|%u\ Hz|%\.0f\ kHz|%\+d\ dB|0x%\w+|\ MHz\ *  # radio regions, modulations and units
        |[KMG]iB|Mem\w+:.*|%[\d.]*[lz]*[duf]\ ?[KMG]?B?  # sizes
        |kvxputerzero.*|(?:github|buymeacoffee)\.com/.*
        )$""",
    re.X,
)
LITERAL = re.compile(r'(?<!\')"((?:[^"\\\n]|\\.)*)"')


def run(*cmd, **kw):
    return subprocess.run([str(c) for c in cmd], check=True, cwd=ROOT, text=True, **kw)


def languages():
    return sorted(PO_DIR.glob("*.po"))


def write_pot(out):
    files = sorted(str(p.relative_to(ROOT)) for ext in ("cpp", "h") for p in (ROOT / "src").rglob(f"*.{ext}")
                   if "third_party" not in p.parts and "i18n" not in p.parts and "helpers" not in p.parts)
    run("xgettext", "--language=C++", "--from-code=UTF-8", "--keyword", "--keyword=tr", "--keyword=trc:1c,2",
        "--keyword=trn:1,2", "--keyword=N_", "--keyword=NC_:1c,2", "--flag=tr:1:pass-c-format", "--add-comments=i18n:",
        "--package-name=kvxputerzero", "--sort-by-file", "-o", out, "-f", "-", input="\n".join(files))
    text = out.read_text()
    out.write_text(re.sub(r'"POT-Creation-Date:.*\n', "", text))  # same input, same file


def extract():
    write_pot(POT)
    for po in languages():
        run("msgmerge", "--quiet", "--update", "--backup=none", "--no-fuzzy-matching", "--sort-by-file", po, POT)


def direction_marks(text):
    """Keep placeholders, numbers and Latin words in order inside right-to-left text (LVGL's bidi is simple)."""
    core = r"(?:%(?:\d+\$)?[-+#0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z)?[a-zA-Z%]|[A-Za-z0-9])"
    token = re.compile(rf"((?:\+/-|[#~+-])?{core}(?:[^\s\"()\u0600-\u06ff]*{core})*°?|\+/-)")
    # Between two marked values: other signs, and the wide gaps that separate the parts of a hint.
    apart = re.compile(r"[^\s\w.,;'\"`!?\\()\[\]{}<>@&$|،؛؟]| {2,}")
    words = lambda part: "".join(LRM + t + LRM if i % 2 else apart.sub(ALM + r"\g<0>" + ALM, t)
                                 for i, t in enumerate(token.split(part)))
    mark = lambda line: "`".join(LRM + part + LRM if i % 2 else words(part) for i, part in enumerate(line.split("`")))
    # DocScreen reads "# " and "- " at the start of a line.
    return "\n".join(m[1] + mark(m[2]) for m in (re.match(r"(# |- |)(.*)", line) for line in text.split("\n")))


def quote(text):
    return '"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


class Baked:
    """Shaped syllables of `texts`, each with a private code from `first` on."""

    def __init__(self, lang, texts, first):
        import uharfbuzz as hb
        from fontTools.ttLib import TTFont

        family, self.block = SHAPED[lang]
        self.file, index = find_font(family)
        self.hb, self.names = hb, TTFont(self.file, fontNumber=int(index)).getGlyphOrder()
        self.font = hb.Font(hb.Face(hb.Blob.from_file_path(self.file), int(index)))
        self.bad = {0, self.font.get_nominal_glyph(0x25CC)}  # no glyph; dotted circle of a broken syllable
        self.runs = re.compile(f"[{chr(self.block.start)}-{chr(self.block.stop - 1)}\u200c\u200d]+")
        found = {s for t in texts for run in self.runs.findall(t) for s in self.shape(run)}
        self.codes = {s: first + i for i, s in enumerate(sorted(found))}

    @functools.lru_cache(maxsize=None)
    def shape(self, run):
        buf = self.hb.Buffer()
        buf.add_str(run)
        buf.guess_segment_properties()
        self.hb.shape(self.font, buf, {"kern": False})  # a syllable looks the same everywhere
        out, last = [], None
        for info, pos in zip(buf.glyph_infos, buf.glyph_positions):
            if info.codepoint in self.bad:
                sys.exit(f"cannot shape {run!r}: broken syllable or no glyph")
            if info.cluster != last:
                out.append([0])
                last = info.cluster
            out[-1].append((self.names[info.codepoint], out[-1][0] + pos.x_offset, pos.y_offset))
            out[-1][0] += pos.x_advance
        return [tuple(s) for s in out]

    def text(self, text):
        return self.runs.sub(lambda m: "".join(chr(self.codes[s]) for s in self.shape(m[0])), text)

    def write_font(self, out, letters=()):
        from fontTools.fontBuilder import FontBuilder
        from fontTools.pens.ttGlyphPen import TTGlyphPen
        from fontTools.subset import Options, Subsetter
        from fontTools.ttLib import TTFont

        font = TTFont(self.file, recalcTimestamp=False)
        subsetter = Subsetter(Options(layout_features=[], hinting=False, drop_tables=["GSUB", "GPOS", "GDEF"]))
        subsetter.populate(glyphs={g[0] for s in self.codes for g in s[1:]}, unicodes=letters)
        subsetter.subset(font)
        cmap = {c: g for c, g in font.getBestCmap().items() if c in letters}
        for (advance, *glyphs), code in self.codes.items():
            pen = TTGlyphPen(font["glyf"])
            for name, x, y in glyphs:
                pen.addComponent(name, (1, 0, 0, 1, x, y))
            name = f"u{code:X}"
            font["glyf"][name] = glyph = pen.glyph()
            glyph.recalcBounds(font["glyf"])
            font["hmtx"][name] = (advance, getattr(glyph, "xMin", 0))
            cmap[code] = name
        FontBuilder(font=font).setupCharacterMap(cmap)
        font.save(out)


@functools.lru_cache(maxsize=None)
def baked(lang):
    return Baked(lang, [t for e in entries(PO_DIR / f"{lang}.po") for t in e["texts"]], BAKED)


def baked_names():
    first = BAKED_NAMES
    for lang, name in SHAPED_NAMES.items():
        b = Baked(lang, [name], first)
        first += len(b.codes)
        yield lang, b, b.text(name)


def shown(lang, text):
    """The text as stored in the .mo file."""
    return direction_marks(text) if lang in RTL else baked(lang).text(text) if lang in SHAPED else text


def compile_po(po, out):
    msgfmt = ["msgfmt", "--no-hash", "--endianness=little", "-o"]
    run(*msgfmt, out, "--check-format", "--check-domain", po)
    if po.stem not in RTL and po.stem not in SHAPED:
        return
    lines = [po.read_text().split("\n\n")[0] + "\n"]
    for e in entries(po):
        lines.append((f"msgctxt {quote(e['ctx'])}\n" if e["ctx"] else "") + f"msgid {quote(e['id'])}\n" + (
            f"msgid_plural {quote(e['plural'])}\n" if e["plural"] else "") + "".join(
            f"msgstr{f'[{i}]' if e['plural'] else ''} {quote(shown(po.stem, t))}\n" for i, t in enumerate(e["texts"])))
    run(*msgfmt, out, "-", input="\n".join(lines))


def build():
    MO_DIR.mkdir(parents=True, exist_ok=True)
    for po in languages():
        compile_po(po, MO_DIR / f"{po.stem}.mo")
        if po.stem in SHAPED:  # codes in the catalog and the font belong together
            baked(po.stem).write_font(FONT_DIR / f"i18n/{po.stem}.otf", baked(po.stem).block)


def escaped(text):
    return "".join(f"\\U{ord(c):08X}" for c in text)


def language_names():
    return "".join(re.findall(r'\{"[\w-]+", "(.+?)"[,}]', (ROOT / "src/i18n/i18n.h").read_text()))


def find_font(family):
    file, index, found = run("fc-match", "-f", "%{file}|%{index}|%{family}", f"{family}:style=Medium",
                              capture_output=True).stdout.split("|")
    if family not in found:
        sys.exit(f"{family} is not installed (packages noto-fonts, noto-fonts-cjk or fonts-noto-core, fonts-noto-cjk)")
    return file, index


def subset(family, chars, out):
    file, index = find_font(family)
    with tempfile.NamedTemporaryFile("w", suffix=".txt") as text:
        text.write("".join(sorted(chars)))
        text.flush()
        run("pyftsubset", file, f"--font-number={index}", f"--text-file={text.name}", "--no-hinting",
            "--desubroutinize", "--layout-features=", "--no-recalc-timestamp", f"--output-file={out}")


def joined_forms(text):
    """Arabic letters of `text` plus every form LVGL may join them into."""
    letters = {c for c in text if ord(c) in ARABIC}
    return letters | {chr(c) for c in ARABIC if (d := unicodedata.decomposition(chr(c))).startswith("<")
                      and " " not in (form := d.split("> ", 1)[1]) and chr(int(form, 16)) in letters}


def fonts():
    out = FONT_DIR / "i18n"
    out.mkdir(exist_ok=True)
    for lang, (family, charset) in SCRIPT_FONTS.items():
        chars = {c for e in entries(PO_DIR / f"{lang}.po") for t in e["texts"] for c in t if ord(c) > 0x7F}
        if charset == "arabic":
            chars |= {chr(c) for c in ARABIC}
        else:
            for pair in ((a, b) for a in range(0xA1, 0xFF) for b in range(0xA1, 0xFF)):
                chars |= set(bytes(pair).decode(charset, "ignore"))
        subset(family, chars, out / f"{lang}.otf")
    subset("Noto Sans CJK SC", {c for c in language_names() if ord(c) > 0x2E7F}, out / "names.otf")
    subset("Noto Sans Arabic UI", joined_forms(language_names()), out / "names-ar.otf")
    for lang, b, name in baked_names():
        b.write_font(out / f"names-{lang}.otf")
        print(f'{SHAPED_NAMES[lang]} in kLanguages: "{escaped(name)}"')


def entries(path):
    """Yield one dict per message: ctx, id, plural, texts, comments, flags, refs."""
    for block in path.read_text().split("\n\n"):
        e = {"comments": [], "flags": "", "refs": [], "texts": []}
        fields, key = {}, None
        for line in block.splitlines():
            if line.startswith("#~"):
                break
            if line.startswith("#:"):
                e["refs"] += line[2:].split()
            elif line.startswith("#,"):
                e["flags"] += line[2:]
            elif line.startswith("#"):
                e["comments"].append(line.lstrip("#. "))
            elif m := re.match(r'(\w+(?:\[\d\])?) "(.*)"$', line):
                key = m[1]
                fields[key] = m[2]
            elif line.startswith('"') and key:
                fields[key] += line[1:-1]
        if not fields.get("msgid"):
            continue
        unq = {k: re.sub(r"\\(.)", lambda m: {"n": "\n", "t": "\t"}.get(m[1], m[1]), v) for k, v in fields.items()}
        e.update(ctx=unq.get("msgctxt"), id=unq["msgid"], plural=unq.get("msgid_plural"),
                 texts=[v for k, v in unq.items() if k.startswith("msgstr")])
        yield e


def check():
    """Missing or fuzzy entries, placeholders and plural counts (msgfmt), question marks, characters
    the fonts lack, text too wide for a fixed slot, generated files that are out of date."""
    from fontTools.ttLib import TTFont
    from PIL import ImageFont

    errors = []
    cmap = lambda name: set(TTFont(FONT_DIR / name).getBestCmap())
    latin = set.intersection(*(cmap(f) for f in FONTS))
    if lost := {c for c in language_names() if ord(c) not in latin | cmap("i18n/names.otf") | cmap("i18n/names-ar.otf")}:
        errors.append(f"language names: fonts lack {' '.join(sorted(lost))}: run i18n.py fonts")
    for lang, _, name in baked_names():
        if escaped(name) not in language_names() or not cmap(f"i18n/names-{lang}.otf") >= {ord(c) for c in name}:
            errors.append(f"{lang}: language name in kLanguages or its font is out of date: run i18n.py fonts")

    def width(text, size, script):
        px = lambda name, s, t: ImageFont.truetype(str(FONT_DIR / name), s).getlength(t)
        own = "".join(c for c in text if ord(c) in latin)
        rest = "".join(c for c in text if ord(c) not in latin)
        return px(FONTS[0], size, own) + (px(script, max(size, MIN_SCRIPT_PX), rest) if rest else 0)

    with tempfile.TemporaryDirectory() as tmp:
        fresh = Path(tmp) / "new.pot"
        write_pot(fresh)
        if not POT.exists() or fresh.read_bytes() != POT.read_bytes():
            errors.append("strings changed: run i18n.py extract")
        for po in languages():
            lang = po.stem
            mo = Path(tmp) / "new.mo"
            try:
                compile_po(po, mo)
            except subprocess.CalledProcessError:
                errors.append(f"{lang}: msgfmt rejected {po.name} (see above)")
                continue
            built = MO_DIR / f"{lang}.mo"
            if not built.exists() or built.read_bytes() != mo.read_bytes():
                errors.append(f"{lang}: {built.name} is out of date: run i18n.py build")
            if lang in SHAPED:
                baked(lang).write_font(Path(tmp) / "new.otf", baked(lang).block)
                if (Path(tmp) / "new.otf").read_bytes() != (FONT_DIR / f"i18n/{lang}.otf").read_bytes():
                    errors.append(f"{lang}: {lang}.otf is out of date: run i18n.py build")
            forms = int(re.search(r"nplurals=(\d+)", po.read_text())[1])
            script = f"i18n/{lang}.otf"
            chars = latin | cmap(script) if lang in SCRIPT_FONTS or lang in SHAPED else latin
            have = set()
            for e in entries(po):
                have.add((e["ctx"], e["id"]))
                where = f"{lang}: {e['id']!r} ({', '.join(e['refs'][:1])})"
                if "fuzzy" in e["flags"] or not all(e["texts"]):
                    errors.append(f"{where}: not translated")
                    continue
                if e["plural"] and len(e["texts"]) != forms:
                    errors.append(f"{where}: needs {forms} plural forms")
                limit = next((re.search(r"max (\d+) px at (\d+)", c) for c in e["comments"] if "max" in c), None)
                if e["ctx"] == "calculator":  # field labels and mode tabs
                    limit = (None, 64, 10)
                for text in e["texts"]:
                    drawn = baked(lang).text(text) if lang in SHAPED else text
                    if e["id"].endswith("?") and not text.endswith(QUESTION):
                        errors.append(f"{where}: must end with a question mark")
                    if e["id"].strip() == e["id"] and text.strip() != text:
                        errors.append(f"{where}: stray space at the start or end")
                    lost = {c for c in {*drawn, *joined_forms(text)} if c != "\n" and ord(c) not in chars}
                    if lang in RTL and (marks := [c for c in text if ord(c) in (*range(0x64B, 0x653), *range(0x660, 0x66A), *range(0x6F0, 0x6FA))]):
                        errors.append(f"{where}: vowel marks or non-European digits: {' '.join(marks)}")
                    if lost:
                        errors.append(f"{where}: fonts lack {' '.join(sorted(lost))}")
                    words = next((re.search(r"(\d+) words", c) for c in e["comments"] if "words" in c), None)
                    if words and len(text.split(" ")) != int(words[1]):
                        errors.append(f"{where}: needs {words[1]} words, separated by one space")
                    if limit and not lost and (px := max(width(line, int(limit[2]), script) for line in drawn.split("\n"))) > int(limit[1]):
                        errors.append(f"{where}: {text!r} is {px:.0f} px, limit {limit[1]}")
            for e in entries(fresh):
                if (e["ctx"], e["id"]) not in have:
                    errors.append(f"{lang}: {e['id']!r}: missing from {po.name}")
    print("\n".join(errors) or f"i18n check: ok ({', '.join(p.stem for p in languages())})")
    return bool(errors)


def lint():
    found = 0
    for pattern in LINTED:
        m = re.match(r"(.*)\{(.*)\}(.*)", pattern)
        for name in [m[1] + x + m[3] for x in m[2].split(",")] if m else [pattern]:
            code = (ROOT / name).read_text()
            code = re.sub(r"/\*.*?\*/", lambda c: re.sub(r"[^\n]", " ", c[0]), code, flags=re.S)
            code = re.sub(r'("(?:[^"\\\n]|\\.)*")|//[^\n]*', lambda c: c[1] or "", code)
            # Blank out translated calls (including multi-line literals) and log lines.
            code = re.sub(r'\b(?:trc?|trn|N_|NC_)\(\s*(?:"(?:[^"\\\n]|\\.)*"[\s,]*)+',
                          lambda c: re.sub(r"[^\n]", " ", c[0]), code)
            code = re.sub(r"LOG_\w+\(.*?\);", lambda c: re.sub(r"[^\n]", " ", c[0]), code, flags=re.S)
            for n, line in enumerate(code.splitlines(), 1):
                if re.search(r"^\s*#|\b(?:out|stats|gpx) <<", line) or "i18n-ignore" in (ROOT / name).read_text().splitlines()[n - 1]:
                    continue
                for lit in LITERAL.finditer(line):
                    if not NOT_TEXT.match(re.sub(r"\\(?:u[0-9A-Fa-f]{4}|x[0-9A-Fa-f]{2}|[nt])", "", lit[1])):
                        print(f"{name}:{n}: {lit[0]}")
                        found += 1
    print(f"i18n lint: {found} untranslatable strings" if found else "i18n lint: ok")
    return found > 0


def status():
    for po in languages():
        all_ = list(entries(po))
        done = sum(all(e["texts"]) and "fuzzy" not in e["flags"] for e in all_)
        review = sum(REVIEW in e["comments"] for e in all_)
        print(f"{po.stem}: {done}/{len(all_)} translated, {review} need native review")


def pseudo(out):
    accents = str.maketrans("AEIOUYaeiouyCcNnSsTtZz", "ÀÉÎÖÛÝàéîöûýÇçÑñŠšŢţŽž")
    fmt = re.compile(r"(%(?:\d+\$)?[-+ #0]*\d*(?:\.\d+)?(?:hh|h|ll|l|z)?[a-zA-Z%])")
    esc = lambda s: s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")

    def fake(text):
        body = "".join(p if i % 2 else p.translate(accents) for i, p in enumerate(fmt.split(text)))
        start = "\n" if text.startswith("\n") else ""  # msgfmt wants both texts to start alike
        return start + "[!" + body.removeprefix(start) + "~" * (len(text) // 3) + "!]" + ("?" if text.endswith("?") else "")

    lines = ['msgid ""\nmsgstr "Content-Type: text/plain; charset=UTF-8\\nPlural-Forms: nplurals=2; plural=n != 1;\\n"\n']
    for e in entries(POT):
        lines.append((f'msgctxt "{esc(e["ctx"])}"\n' if e["ctx"] else "") + f'msgid "{esc(e["id"])}"\n' + (
            f'msgid_plural "{esc(e["plural"])}"\nmsgstr[0] "{esc(fake(e["id"]))}"\nmsgstr[1] "{esc(fake(e["plural"]))}"\n'
            if e["plural"] else f'msgstr "{esc(fake(e["id"]))}"\n'))
    run("msgfmt", "--no-hash", "--endianness=little", "-o", Path(out).resolve(), "-", input="\n".join(lines))


if __name__ == "__main__":
    commands = {"extract": extract, "build": build, "fonts": fonts, "check": check, "lint": lint, "status": status, "pseudo": pseudo}
    if len(sys.argv) < 2 or sys.argv[1] not in commands or (sys.argv[1] == "pseudo") != (len(sys.argv) == 3):
        sys.exit(__doc__)
    sys.exit(commands[sys.argv[1]](*sys.argv[2:]))
