#!/usr/bin/env python3
"""Compile WordNet 3.0 + CMUdict into a packed DCT1 dictionary blob.

Inputs under <cache>/ (downloaded automatically when missing):
  wordnet/ or dict/      WordNet 3.0 (index.* + data.*)
  cmudict*               CMU Pronouncing Dictionary

The packed blob is installed with the app — end users never download it.
Use --allow-empty only for CI smoke builds without network.

Outputs:
  <out_path>             DCT1 binary
  <license_out>          WordNet license text copy (optional arg)

Binary layout (little-endian):
  magic[4] = b'DCT1'
  version u16 = 1
  lemma_count u32
  buckets[27]: {start u32, count u32}   # a-z then 'other'
  index[lemma_count]: {lemma_off u32, record_off u32}  # offsets from file start
  pool_size u32
  string pool (NUL-terminated UTF-8; offset 0 is "")
  records…
    Each record:
      pron_off u32          # pool offset (0 = none); ASCII respelling
      sam_off u32           # pool offset (0 = none); SAM phoneme string
      sense_count u8
      pad[3]
      For each sense (≤5):
        pos u8              # 'n','v','a','r'
        pad[3]
        def_off u32
        example_off u32     # 0 = none
        syn_count u8
        ant_count u8
        pad u16
        syn_off[syn_count] u32
        ant_off[ant_count] u32
"""

from __future__ import annotations

import argparse
import re
import struct
import sys
import urllib.request
import zipfile
from collections import defaultdict
from pathlib import Path

# NLTK corpora package (WordNet 3.0 files at wordnet/data.*).
WORDNET_ZIP_URLS = (
    "https://raw.githubusercontent.com/nltk/nltk_data/gh-pages/packages/corpora/wordnet.zip",
    "https://github.com/nltk/nltk_data/raw/gh-pages/packages/corpora/wordnet.zip",
)
CMUDICT_URLS = (
    "https://svn.code.sf.net/p/cmusphinx/code/trunk/cmudict/cmudict-0.7b",
    "https://raw.githubusercontent.com/cmusphinx/cmudict/master/cmudict-0.7b",
)

POS_FILES = (
    ("noun", "n"),
    ("verb", "v"),
    ("adj", "a"),
    ("adv", "r"),
)

# ARPAbet (without stress digit) → ASCII respelling fragment.
ARPA_SPELL = {
    "AA": "ah", "AE": "a", "AH": "uh", "AO": "aw", "AW": "ow", "AY": "igh",
    "B": "b", "CH": "ch", "D": "d", "DH": "dh", "EH": "e", "ER": "er",
    "EY": "ay", "F": "f", "G": "g", "HH": "h", "IH": "i", "IY": "ee",
    "JH": "j", "K": "k", "L": "l", "M": "m", "N": "n", "NG": "ng",
    "OW": "oh", "OY": "oy", "P": "p", "R": "r", "S": "s", "SH": "sh",
    "T": "t", "TH": "th", "UH": "oo", "UW": "oo", "V": "v", "W": "w",
    "Y": "y", "Z": "z", "ZH": "zh",
}

# Rough CMU → SAM phoneme tokens (SAM phonetic mode). Empty = skip.
ARPA_SAM = {
    "AA": "AA", "AE": "AE", "AH": "AH", "AO": "AO", "AW": "AW", "AY": "AY",
    "B": "B", "CH": "CH", "D": "D", "DH": "DH", "EH": "EH", "ER": "ER",
    "EY": "EY", "F": "F", "G": "G", "HH": "H", "IH": "IH", "IY": "IY",
    "JH": "J", "K": "K", "L": "L", "M": "M", "N": "N", "NG": "NX",
    "OW": "OW", "OY": "OY", "P": "P", "R": "R", "S": "S", "SH": "SH",
    "T": "T", "TH": "TH", "UH": "UH", "UW": "UW", "V": "V", "W": "W",
    "Y": "Y", "Z": "Z", "ZH": "ZH",
}


def fold(s: str) -> str:
    return "".join(c.lower() for c in s if c.isascii())


def display_lemma(raw: str) -> str:
    return raw.replace("_", " ")


def write_empty(out: Path) -> None:
    out.parent.mkdir(parents=True, exist_ok=True)
    blob = bytearray()
    blob += b"DCT1"
    blob += struct.pack("<H", 1)
    blob += struct.pack("<I", 0)
    for _ in range(27):
        blob += struct.pack("<II", 0, 0)
    blob += struct.pack("<I", 1)  # pool_size: just ""
    blob += b"\0"
    out.write_bytes(bytes(blob))
    print(f"wrote empty {out} ({len(blob)} bytes)", file=sys.stderr)


def find_cmudict(cache: Path) -> Path | None:
    for name in ("cmudict-0.7b", "cmudict.0.7b", "cmudict", "cmudict.txt"):
        p = cache / name
        if p.is_file():
            return p
    for p in sorted(cache.glob("cmudict*")):
        if p.is_file():
            return p
    return None


def find_wordnet_dir(cache: Path) -> Path | None:
    for cand in (cache / "dict", cache / "wordnet" / "dict", cache / "wordnet"):
        if cand.is_dir() and all(
            (cand / f"data.{name}").is_file() and (cand / f"index.{name}").is_file()
            for name, _ in POS_FILES
        ):
            return cand
    return None


def _download(url: str, dest: Path) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".partial")
    print(f"downloading {url}", file=sys.stderr)
    req = urllib.request.Request(url, headers={"User-Agent": "kvxputerzero-dictionary-build/1.0"})
    with urllib.request.urlopen(req, timeout=120) as resp, tmp.open("wb") as out:
        while True:
            chunk = resp.read(1024 * 256)
            if not chunk:
                break
            out.write(chunk)
    tmp.replace(dest)


def ensure_sources(cache: Path) -> None:
    """Fetch WordNet + CMUdict into cache when missing (build-time only)."""
    cache.mkdir(parents=True, exist_ok=True)

    if find_wordnet_dir(cache) is None:
        zip_path = cache / "wordnet.zip"
        last_err: Exception | None = None
        for url in WORDNET_ZIP_URLS:
            try:
                _download(url, zip_path)
                last_err = None
                break
            except Exception as ex:  # noqa: BLE001 — try next mirror
                last_err = ex
                print(f"WordNet download failed ({url}): {ex}", file=sys.stderr)
        if last_err is not None and not zip_path.is_file():
            raise RuntimeError(f"could not download WordNet: {last_err}") from last_err
        unpack = cache / "_wordnet_unpack"
        if unpack.exists():
            import shutil

            shutil.rmtree(unpack)
        unpack.mkdir(parents=True, exist_ok=True)
        with zipfile.ZipFile(zip_path) as zf:
            zf.extractall(unpack)
        # NLTK layout: wordnet/data.noun …
        src = unpack / "wordnet"
        if not (src / "data.noun").is_file():
            nested = unpack / "dict"
            if (nested / "data.noun").is_file():
                src = nested
        dest = cache / "wordnet"
        import shutil

        if dest.exists():
            shutil.rmtree(dest)
        shutil.move(str(src), str(dest))
        print(f"WordNet ready at {dest}", file=sys.stderr)

    if find_cmudict(cache) is None:
        dest = cache / "cmudict-0.7b"
        last_err = None
        for url in CMUDICT_URLS:
            try:
                _download(url, dest)
                last_err = None
                break
            except Exception as ex:  # noqa: BLE001
                last_err = ex
                print(f"CMUdict download failed ({url}): {ex}", file=sys.stderr)
        if last_err is not None and not dest.is_file():
            raise RuntimeError(f"could not download CMUdict: {last_err}") from last_err
        print(f"CMUdict ready at {dest}", file=sys.stderr)


def load_cmudict(path: Path) -> dict[str, list[str]]:
    """Map folded lemma → list of ARPAbet tokens (with stress digits)."""
    out: dict[str, list[str]] = {}
    with path.open(encoding="latin-1", errors="replace") as f:
        for line in f:
            if not line or line.startswith(";;;"):
                continue
            line = line.strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) < 2:
                continue
            word = parts[0]
            # Variants: AMBER(2)
            if "(" in word:
                word = word.split("(", 1)[0]
            key = fold(word)
            if not key or key in out:
                continue
            phones = [p for p in parts[1:] if p[0].isalpha()]
            if phones:
                out[key] = phones
    return out


_VOWELS = {
    "AA", "AE", "AH", "AO", "AW", "AY", "EH", "ER", "EY", "IH", "IY",
    "OW", "OY", "UH", "UW",
}


def arpa_to_respelling(phones: list[str]) -> str:
    """ASCII syllable respelling; primary-stress syllable fully UPPER.

    Syllable breaks before each new vowel; the preceding consonant (if any)
    moves to the new syllable onset so AE1 M B ER0 → AM-ber.
    """
    syllables: list[str] = []
    cur: list[str] = []
    cur_stress = 0
    cur_has_vowel = False

    def flush(carry: list[str] | None = None) -> None:
        nonlocal cur, cur_stress, cur_has_vowel
        if not cur:
            cur = list(carry or [])
            cur_stress = 0
            cur_has_vowel = False
            return
        piece = "".join(cur)
        if cur_stress == 1:
            piece = piece.upper()
        # Unstressed syllables stay lowercase (AM-ber).
        syllables.append(piece)
        cur = list(carry or [])
        cur_stress = 0
        cur_has_vowel = False

    for ph in phones:
        stress = 0
        base = ph
        if ph and ph[-1].isdigit():
            stress = int(ph[-1])
            base = ph[:-1]
        spell = ARPA_SPELL.get(base, base.lower())
        is_vowel = base in _VOWELS
        if is_vowel and cur_has_vowel:
            # Steal last consonant fragment as onset of the new syllable.
            carry: list[str] = []
            if cur:
                carry = [cur.pop()]
            flush(carry)
        if is_vowel:
            cur_stress = max(cur_stress, stress)
            cur_has_vowel = True
        cur.append(spell)
    flush()
    return "-".join(s for s in syllables if s)


def arpa_to_sam(phones: list[str]) -> str:
    parts: list[str] = []
    for ph in phones:
        stress = ""
        base = ph
        if ph and ph[-1].isdigit():
            stress = ph[-1]
            base = ph[:-1]
        tok = ARPA_SAM.get(base)
        if not tok:
            continue
        if stress and stress != "0":
            parts.append(tok + stress)
        else:
            parts.append(tok)
    return " ".join(parts)


def parse_gloss(gloss: str) -> tuple[str, str]:
    """Split WordNet gloss into definition + first example."""
    gloss = gloss.strip()
    example = ""
    # Examples are "; \"....\"" segments.
    m = re.search(r';\s*"([^"]+)"', gloss)
    if m:
        example = m.group(1).strip()
        gloss = gloss[: m.start()].rstrip(" ;")
    # Drop remaining example fragments.
    if ";" in gloss:
        gloss = gloss.split(";", 1)[0].strip()
    if gloss and not gloss.endswith("."):
        gloss = gloss[:1].upper() + gloss[1:] + "."
    elif gloss:
        gloss = gloss[:1].upper() + gloss[1:]
    if example and not example.endswith("."):
        example = example[:1].upper() + example[1:] + "."
    elif example:
        example = example[:1].upper() + example[1:]
    return gloss, example


def load_data_file(path: Path) -> dict[int, tuple[str, list[str], list[tuple[str, int]], str]]:
    """offset → (ss_type, words, pointers[(type, offset)], gloss)."""
    out: dict[int, tuple[str, list[str], list[tuple[str, int]], str]] = {}
    with path.open(encoding="utf-8", errors="replace") as f:
        for line in f:
            if not line or not line[0].isdigit():
                continue
            try:
                meta, gloss = line.split("|", 1)
            except ValueError:
                continue
            parts = meta.split()
            if len(parts) < 4:
                continue
            offset = int(parts[0])
            ss_type = parts[2]
            w_cnt = int(parts[3], 16)
            words: list[str] = []
            i = 4
            for _ in range(w_cnt):
                if i + 1 >= len(parts):
                    break
                words.append(parts[i])
                i += 2  # skip lex_id
            pointers: list[tuple[str, int]] = []
            if i < len(parts):
                try:
                    p_cnt = int(parts[i])
                except ValueError:
                    p_cnt = 0
                i += 1
                for _ in range(p_cnt):
                    if i + 3 >= len(parts):
                        break
                    ptr_symbol = parts[i]
                    ptr_off = int(parts[i + 1])
                    pointers.append((ptr_symbol, ptr_off))
                    i += 4  # symbol offset pos source/target
            out[offset] = (ss_type, words, pointers, gloss.strip())
    return out


def load_index(path: Path) -> list[tuple[str, list[int]]]:
    """lemma → synset offsets (capped later)."""
    rows: list[tuple[str, list[int]]] = []
    with path.open(encoding="utf-8", errors="replace") as f:
        for line in f:
            if not line or line.startswith(" "):
                continue
            parts = line.split()
            if len(parts) < 5:
                continue
            lemma = parts[0]
            try:
                synset_cnt = int(parts[2])
                p_cnt = int(parts[3])
            except ValueError:
                continue
            # Skip pointer symbols
            idx = 4 + p_cnt
            if idx + 1 >= len(parts):
                continue
            try:
                sense_cnt = int(parts[idx])
            except ValueError:
                continue
            idx += 2  # sense_cnt tagsense_cnt
            offs: list[int] = []
            for j in range(sense_cnt):
                if idx + j >= len(parts):
                    break
                try:
                    offs.append(int(parts[idx + j]))
                except ValueError:
                    break
            if offs:
                rows.append((lemma, offs[:synset_cnt]))
    return rows


def build(
    cache: Path,
    out: Path,
    license_src: Path | None,
    license_out: Path | None,
    *,
    allow_empty: bool = False,
    fetch: bool = True,
) -> int:
    if fetch:
        try:
            ensure_sources(cache)
        except Exception as ex:  # noqa: BLE001
            if not allow_empty:
                print(f"error: dictionary sources unavailable: {ex}", file=sys.stderr)
                return 1
            print(f"warning: dictionary fetch failed ({ex}); writing empty blob", file=sys.stderr)

    dict_dir = find_wordnet_dir(cache)
    cmu_path = find_cmudict(cache)

    if license_src and license_out:
        license_out.parent.mkdir(parents=True, exist_ok=True)
        if license_src.is_file():
            license_out.write_bytes(license_src.read_bytes())
        else:
            license_out.write_text("WordNet license text missing at build time.\n")

    if dict_dir is None:
        if allow_empty:
            print("WordNet missing — writing empty blob", file=sys.stderr)
            write_empty(out)
            return 0
        print("error: WordNet data not found in cache (and --allow-empty not set)", file=sys.stderr)
        return 1

    print(f"loading WordNet from {dict_dir}", file=sys.stderr)
    data_by_pos: dict[str, dict[int, tuple]] = {}
    for name, pos in POS_FILES:
        data_by_pos[pos] = load_data_file(dict_dir / f"data.{name}")

    # Map (pos, offset) → words for antonym resolution across files.
    # Adj satellites live in data.adj with ss_type 's'.
    offset_words: dict[tuple[str, int], list[str]] = {}
    for pos, table in data_by_pos.items():
        for off, (ss_type, words, _ptrs, _g) in table.items():
            key_pos = "a" if ss_type in ("a", "s") else ss_type
            offset_words[(key_pos, off)] = words
            offset_words[(ss_type, off)] = words

    cmu = load_cmudict(cmu_path) if cmu_path else {}
    if cmu_path:
        print(f"loaded CMUdict {cmu_path} ({len(cmu)} entries)", file=sys.stderr)

    # lemma_fold → {display, senses:[{pos, def, example, syns, ants}], pron}
    entries: dict[str, dict] = {}

    for name, default_pos in POS_FILES:
        index_path = dict_dir / f"index.{name}"
        data = data_by_pos[default_pos]
        for lemma, offsets in load_index(index_path):
            key = fold(display_lemma(lemma))
            if not key:
                continue
            slot = entries.setdefault(
                key,
                {"lemma": display_lemma(lemma), "senses": [], "seen": set()},
            )
            for off in offsets:
                if len(slot["senses"]) >= 5:
                    break
                syn = data.get(off)
                if not syn:
                    continue
                ss_type, words, pointers, gloss = syn
                pos = "a" if ss_type in ("a", "s") else ss_type
                if pos not in ("n", "v", "a", "r"):
                    pos = default_pos
                sense_key = (pos, off)
                if sense_key in slot["seen"]:
                    continue
                slot["seen"].add(sense_key)
                definition, example = parse_gloss(gloss)
                if not definition:
                    continue
                head = lemma
                syns = [
                    display_lemma(w)
                    for w in words
                    if fold(display_lemma(w)) != key
                ]
                ants: list[str] = []
                for ptr_sym, ptr_off in pointers:
                    if ptr_sym != "!":
                        continue
                    for try_pos in (pos, "a", "n", "v", "r", "s"):
                        ws = offset_words.get((try_pos, ptr_off))
                        if ws:
                            for w in ws:
                                dw = display_lemma(w)
                                if fold(dw) != key and dw not in ants:
                                    ants.append(dw)
                            break
                slot["senses"].append(
                    {
                        "pos": pos,
                        "def": definition,
                        "example": example,
                        "syns": syns[:12],
                        "ants": ants[:12],
                    }
                )

    # Attach pronunciation
    for key, slot in entries.items():
        phones = cmu.get(key)
        if phones:
            slot["pron"] = arpa_to_respelling(phones)
            slot["sam"] = arpa_to_sam(phones)
        else:
            # Try without spaces / hyphens
            alt = key.replace(" ", "").replace("-", "")
            phones = cmu.get(alt)
            if phones:
                slot["pron"] = arpa_to_respelling(phones)
                slot["sam"] = arpa_to_sam(phones)
            else:
                slot["pron"] = ""
                slot["sam"] = ""

    # Drop empty
    items = [(k, v) for k, v in entries.items() if v["senses"]]
    items.sort(key=lambda kv: kv[0])

    # String pool
    pool = bytearray(b"\0")
    offsets: dict[str, int] = {"": 0}

    def intern(s: str) -> int:
        if s in offsets:
            return offsets[s]
        off = len(pool)
        pool.extend(s.encode("utf-8", errors="replace"))
        pool.append(0)
        offsets[s] = off
        return off

    records = bytearray()
    index_rows: list[tuple[str, int, int]] = []  # fold, lemma_off, record_off_in_records

    for key, slot in items:
        lemma_off = intern(slot["lemma"])
        pron_off = intern(slot.get("pron") or "")
        # Store SAM string in pool too (optional lookup via same pron path not needed;
        # we store as a sibling string after pron for the runtime if we want —
        # plan only needs pron ASCII on screen; SAM derived at runtime from CMU
        # is optional. We embed sam after pron in a second pool string keyed by
        # storing it as "__sam__:"+lemma is wasteful. Instead append to record:
        # after pron_off, we already only have pron. Runtime converts from
        # stored sam_off. Add sam_off to record.
        sam_off = intern(slot.get("sam") or "")

        rec_start = len(records)
        senses = slot["senses"][:5]
        records += struct.pack("<IIBxxx", pron_off, sam_off, len(senses))
        for sense in senses:
            def_off = intern(sense["def"])
            ex_off = intern(sense["example"]) if sense["example"] else 0
            syn_offs = [intern(s) for s in sense["syns"]]
            ant_offs = [intern(s) for s in sense["ants"]]
            records += struct.pack(
                "<BxxxIIBBH",
                ord(sense["pos"]),
                def_off,
                ex_off,
                len(syn_offs),
                len(ant_offs),
                0,
            )
            for o in syn_offs:
                records += struct.pack("<I", o)
            for o in ant_offs:
                records += struct.pack("<I", o)
        index_rows.append((key, lemma_off, rec_start))

    # Buckets
    buckets = [(0, 0)] * 27

    def bucket_of(k: str) -> int:
        if k and "a" <= k[0] <= "z":
            return ord(k[0]) - ord("a")
        return 26

    i = 0
    while i < len(index_rows):
        b = bucket_of(index_rows[i][0])
        j = i + 1
        while j < len(index_rows) and bucket_of(index_rows[j][0]) == b:
            j += 1
        buckets[b] = (i, j - i)
        i = j

    # Assemble file. Offsets are absolute from file start.
    header = bytearray()
    header += b"DCT1"
    header += struct.pack("<H", 1)
    header += struct.pack("<I", len(index_rows))
    for start, count in buckets:
        header += struct.pack("<II", start, count)

    # index size known; compute base offsets
    index_bytes = len(index_rows) * 8
    pool_size = len(pool)
    # layout: header | index | pool_size u32 | pool | records
    header_len = len(header)
    index_start = header_len
    pool_size_off = index_start + index_bytes
    pool_start = pool_size_off + 4
    records_start = pool_start + pool_size

    index_blob = bytearray()
    for _key, lemma_off, rec_rel in index_rows:
        # lemma_off is already pool-relative; store absolute = pool_start + lemma_off
        # record_off absolute = records_start + rec_rel
        # BUT pool strings are referenced from records as pool-relative offsets.
        # Index lemma_off: store absolute into pool for easy strcmp, or pool-relative.
        # Plan: lemma_off / record_off from file start. Strings in records stay pool-relative.
        index_blob += struct.pack("<II", pool_start + lemma_off, records_start + rec_rel)

    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open("wb") as f:
        f.write(header)
        f.write(index_blob)
        f.write(struct.pack("<I", pool_size))
        f.write(pool)
        f.write(records)

    size = out.stat().st_size
    print(f"wrote {out} ({size} bytes, {len(index_rows)} lemmas)", file=sys.stderr)
    return 0


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cache_dir", type=Path, help="app/.cache/dictionary")
    ap.add_argument("out_path", type=Path)
    ap.add_argument("--license-src", type=Path, default=None)
    ap.add_argument("--license-out", type=Path, default=None)
    ap.add_argument(
        "--allow-empty",
        action="store_true",
        help="Write an empty DCT1 blob if sources cannot be fetched (CI only)",
    )
    ap.add_argument(
        "--no-fetch",
        action="store_true",
        help="Do not download WordNet/CMUdict; use cache only",
    )
    args = ap.parse_args()
    return build(
        args.cache_dir,
        args.out_path,
        args.license_src,
        args.license_out,
        allow_empty=args.allow_empty,
        fetch=not args.no_fetch,
    )


if __name__ == "__main__":
    raise SystemExit(main())
