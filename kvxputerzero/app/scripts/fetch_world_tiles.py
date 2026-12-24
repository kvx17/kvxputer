#!/usr/bin/env python3
"""Fetch Protomaps PMTiles for the whole world through max_zoom (default 3).

Writes <out>/<archive_date>/z/x/y.mvt and a world.json manifest into --packs-dir
when given. Stdlib only (urllib + gzip). Used by CMake to seed the offline map.
"""

from __future__ import annotations

import argparse
import gzip
import json
import struct
import sys
import urllib.error
import urllib.request
from pathlib import Path

USER_AGENT = "kvxputerzero-map-seed/0.1 (+https://example.invalid/kvxputerzero)"


def fetch_range(url: str, start: int, end: int) -> bytes:
    req = urllib.request.Request(
        url,
        headers={
            "User-Agent": USER_AGENT,
            "Range": f"bytes={start}-{end}",
        },
    )
    with urllib.request.urlopen(req, timeout=120) as resp:
        return resp.read()


def read_u64(buf: bytes, off: int) -> int:
    return struct.unpack_from("<Q", buf, off)[0]


def read_varint(data: bytes, i: int) -> tuple[int, int]:
    shift = 0
    out = 0
    while i < len(data):
        b = data[i]
        i += 1
        out |= (b & 0x7F) << shift
        if (b & 0x80) == 0:
            return out, i
        shift += 7
        if shift > 63:
            raise ValueError("varint overflow")
    raise ValueError("truncated varint")


def rotate(n: int, x: int, y: int, rx: int, ry: int) -> tuple[int, int]:
    if ry == 0:
        if rx == 1:
            x = n - 1 - x
            y = n - 1 - y
        x, y = y, x
    return x, y


def xy_to_hilbert(n: int, x: int, y: int) -> int:
    d = 0
    s = n // 2
    while s > 0:
        rx = 1 if (x & s) else 0
        ry = 1 if (y & s) else 0
        d += s * s * ((3 * rx) ^ ry)
        x, y = rotate(s, x, y, rx, ry)
        s //= 2
    return d


def zxy_to_id(z: int, x: int, y: int) -> int:
    acc = 0
    for i in range(z):
        acc += 1 << (2 * i)
    return acc + xy_to_hilbert(1 << z, x, y)


def gunzip(data: bytes) -> bytes:
    if len(data) >= 2 and data[0] == 0x1F and data[1] == 0x8B:
        return gzip.decompress(data)
    return data


def decode_directory(raw: bytes) -> list[dict]:
    data = gunzip(raw)
    i = 0
    num, i = read_varint(data, i)
    entries: list[dict] = []
    last_id = 0
    for _ in range(num):
        delta, i = read_varint(data, i)
        last_id += delta
        entries.append({"tile_id": last_id, "run_length": 0, "length": 0, "offset": 0})
    for e in entries:
        e["run_length"], i = read_varint(data, i)
    for e in entries:
        e["length"], i = read_varint(data, i)
    for idx, e in enumerate(entries):
        off, i = read_varint(data, i)
        if idx > 0 and off == 0:
            e["offset"] = entries[idx - 1]["offset"] + entries[idx - 1]["length"]
        else:
            e["offset"] = off - 1
    return entries


def find_entry(entries: list[dict], tile_id: int) -> tuple[dict | None, bool]:
    """Return (entry, is_leaf). run_length==0 means leaf directory pointer."""
    leaf = None
    for e in entries:
        if e["run_length"] == 0:
            if e["tile_id"] <= tile_id:
                leaf = e
            continue
        if e["tile_id"] <= tile_id < e["tile_id"] + e["run_length"]:
            return e, False
        if e["tile_id"] > tile_id and leaf is not None:
            break
    if leaf is not None:
        return leaf, True
    return None, False


def parse_header(first: bytes) -> dict:
    if first[:7] != b"PMTiles":
        raise ValueError("not a PMTiles archive")
    return {
        "root_offset": read_u64(first, 8),
        "root_length": read_u64(first, 16),
        "metadata_offset": read_u64(first, 24),
        "metadata_length": read_u64(first, 32),
        "leaf_offset": read_u64(first, 40),
        "leaf_length": read_u64(first, 48),
        "tile_offset": read_u64(first, 56),
        "tile_length": read_u64(first, 64),
        "min_zoom": first[100],
        "max_zoom": first[101],
        "internal_compression": first[97],
        "tile_compression": first[98],
    }


def locate_tile(url: str, hdr: dict, root: list[dict], leaf_cache: dict, z: int, x: int, y: int):
    tid = zxy_to_id(z, x, y)
    e, is_leaf = find_entry(root, tid)
    if e is None:
        return None
    if is_leaf:
        key = (e["offset"], e["length"])
        if key not in leaf_cache:
            start = hdr["leaf_offset"] + e["offset"]
            end = start + e["length"] - 1
            leaf_cache[key] = decode_directory(fetch_range(url, start, end))
        e2, is_leaf2 = find_entry(leaf_cache[key], tid)
        if e2 is None or is_leaf2:
            return None
        e = e2
    return hdr["tile_offset"] + e["offset"], e["length"]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="https://build.protomaps.com/20260811.pmtiles")
    ap.add_argument("--date", default="20261215")
    ap.add_argument("--max-zoom", type=int, default=3)
    ap.add_argument("--out", required=True, help="tiles root (writes <date>/z/x/y.mvt)")
    ap.add_argument("--packs-dir", default="", help="optional dir for world.json manifest")
    args = ap.parse_args()

    out_root = Path(args.out) / args.date
    out_root.mkdir(parents=True, exist_ok=True)

    tiles = [(z, x, y) for z in range(args.max_zoom + 1) for x in range(1 << z) for y in range(1 << z)]
    path = lambda z, x, y: out_root / str(z) / str(x) / f"{y}.mvt"
    have = lambda t: path(*t).exists() and path(*t).stat().st_size > 0
    todo = [t for t in tiles if not have(t)]
    if todo:  # the site deletes old archives, so only contact it when a tile is missing
        print(f"fetching header from {args.url}", flush=True)
        first = fetch_range(args.url, 0, 16383)
        hdr = parse_header(first)
        root_end = hdr["root_offset"] + hdr["root_length"]
        if root_end > len(first):
            root_bytes = fetch_range(args.url, hdr["root_offset"], root_end - 1)
        else:
            root_bytes = first[hdr["root_offset"] : root_end]
        root = decode_directory(root_bytes)
        leaf_cache: dict = {}
    for z, x, y in todo:
        loc = locate_tile(args.url, hdr, root, leaf_cache, z, x, y)
        if loc is None:
            print(f"missing {z}/{x}/{y}", file=sys.stderr)
            continue
        off, length = loc
        dest = path(z, x, y)
        body = fetch_range(args.url, off, off + length - 1)
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(body)
        print(f"wrote {dest.relative_to(out_root)} ({len(body)} B)", flush=True)
    sizes = [path(*t).stat().st_size for t in tiles if have(t)]
    written, bytes_total = len(sizes), sum(sizes)

    if args.packs_dir:
        packs = Path(args.packs_dir)
        packs.mkdir(parents=True, exist_ok=True)
        manifest = {
            "id": "world",
            "name": "World",
            "west": -180.0,
            "south": -85.0511,
            "east": 180.0,
            "north": 85.0511,
            "min_zoom": 0,
            "max_zoom": args.max_zoom,
            "bytes": bytes_total,
            "archive_date": args.date,
        }
        (packs / "world.json").write_text(json.dumps(manifest, indent=2) + "\n")
        print(f"wrote world.json ({written} tiles, {bytes_total} bytes)", flush=True)

    print(f"done: {written} tiles", flush=True)
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except urllib.error.URLError as e:
        print(f"network error: {e}", file=sys.stderr)
        raise SystemExit(2)
    except Exception as e:
        print(f"error: {e}", file=sys.stderr)
        raise SystemExit(1)
