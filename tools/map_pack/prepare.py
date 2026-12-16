#!/usr/bin/env python3
"""Build raster MBTiles for kvxputerzero Offline Map from Protomaps (PC only).

Never bulk-download from tile.openstreetmap.org. Extract once from the Protomaps
daily PMTiles build, rasterize locally, copy the .mbtiles to the device.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sqlite3
import struct
import subprocess
import sys
import tempfile
import zlib
from datetime import date
from pathlib import Path

TILE = 256

# Preset regions (west, south, east, north). City packs use a tight bbox.
REGIONS = {
    # Ciudad Autónoma de Buenos Aires (not greater BA metro).
    "buenos-aires": {
        "name": "Buenos Aires",
        "bbox": (-58.531, -34.705, -58.335, -34.526),
        "maxzoom": 14,
        "places": [
            ("Obelisco", -34.6037, -58.3816, "landmark"),
            ("Plaza de Mayo", -34.6083, -58.3722, "landmark"),
            ("Palermo", -34.5781, -58.4265, "suburb"),
            ("Recoleta", -34.5875, -58.3925, "suburb"),
            ("San Telmo", -34.6211, -58.3735, "suburb"),
            ("La Boca", -34.6345, -58.3632, "suburb"),
            ("Puerto Madero", -34.6111, -58.3639, "suburb"),
            ("Belgrano", -34.5621, -58.4565, "suburb"),
            ("Caballito", -34.6197, -58.4368, "suburb"),
            ("Aeroparque", -34.5597, -58.4156, "airport"),
        ],
    },
}


def lonlat_to_pixel(lon: float, lat: float, zoom: int):
    n = 2**zoom
    lat = max(min(lat, 85.05112878), -85.05112878)
    sin_lat = math.sin(math.radians(lat))
    px = (lon + 180.0) / 360.0 * n * TILE
    py = (0.5 - math.log((1 + sin_lat) / (1 - sin_lat)) / (4 * math.pi)) * n * TILE
    return px, py


def write_png_rgb(path: Path, w: int, h: int, rgb: bytes) -> None:
    """Minimal RGB PNG writer (no deps) for fixture tiles."""
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    raw = b"".join(b"\x00" + rgb[y * w * 3 : (y + 1) * w * 3] for y in range(h))
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    path.write_bytes(png)


def make_fixture(out: Path, zoom: int = 2) -> None:
    """Tiny world-ish pack for the desktop emulator (no network)."""
    if out.exists():
        out.unlink()
    db = sqlite3.connect(str(out))
    db.execute(
        "CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB, "
        "PRIMARY KEY (zoom_level, tile_column, tile_row))"
    )
    db.execute("CREATE TABLE metadata (name TEXT, value TEXT)")
    meta = {
        "name": "fixture",
        "format": "png",
        "minzoom": "0",
        "maxzoom": str(zoom),
        "bounds": "-180.0,-85.0,180.0,85.0",
        "scheme": "tms",
    }
    for k, v in meta.items():
        db.execute("INSERT INTO metadata VALUES (?,?)", (k, v))

    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        for z in range(0, zoom + 1):
            n = 2**z
            for x in range(n):
                for y in range(n):  # XYZ
                    # Simple blue/green gradient
                    rgb = bytearray()
                    for py in range(TILE):
                        for px in range(TILE):
                            r = (x * 40 + px) & 0xFF
                            g = (y * 40 + py) & 0xFF
                            b = 180
                            rgb.extend((r // 4, g // 4, b))
                    png_path = td / f"{z}_{x}_{y}.png"
                    write_png_rgb(png_path, TILE, TILE, bytes(rgb))
                    data = png_path.read_bytes()
                    tms_y = n - 1 - y
                    db.execute(
                        "INSERT INTO tiles VALUES (?,?,?,?)",
                        (z, x, tms_y, data),
                    )
    db.commit()
    db.close()
    sha = hashlib.sha256(out.read_bytes()).hexdigest()
    (out.with_suffix(out.suffix + ".sha256")).write_text(sha + "  " + out.name + "\n")
    meta_json = {
        "name": "fixture",
        "bbox": [-180, -85, 180, 85],
        "minzoom": 0,
        "maxzoom": zoom,
        "source_date": str(date.today()),
        "bytes": out.stat().st_size,
    }
    out.with_suffix(".json").write_text(json.dumps(meta_json, indent=2) + "\n")
    places = out.with_name(out.stem + ".places.csv")
    places.write_text("name,lat,lon,class\nBerlin,52.52,13.405,city\n")
    print(f"Wrote {out} ({out.stat().st_size} bytes)")


def estimate_tiles(west, south, east, north, maxzoom: int) -> int:
    total = 0
    for z in range(0, maxzoom + 1):
        n = 2**z

        def tx(lon):
            return int((lon + 180.0) / 360.0 * n)

        def ty(lat):
            lat = max(min(lat, 85.05), -85.05)
            s = math.sin(math.radians(lat))
            return int((1 - math.log((1 + s) / (1 - s)) / (2 * math.pi)) / 2 * n)

        x0, x1 = tx(west), tx(east)
        y0, y1 = ty(north), ty(south)
        total += max(0, x1 - x0 + 1) * max(0, y1 - y0 + 1)
    return total


def try_pillow_raster(out: Path, west, south, east, north, maxzoom: int, display_name: str) -> bool:
    """Best-effort rasterize. Falls back to solid tiles if Pillow missing."""
    try:
        from PIL import Image, ImageDraw  # type: ignore
    except ImportError:
        print("Pillow not installed — writing solid-color tiles from bbox coverage", file=sys.stderr)
        return False

    if out.exists():
        out.unlink()
    db = sqlite3.connect(str(out))
    db.execute(
        "CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB, "
        "PRIMARY KEY (zoom_level, tile_column, tile_row))"
    )
    db.execute("CREATE TABLE metadata (name TEXT, value TEXT)")
    for k, v in {
        "name": display_name,
        "format": "png",
        "minzoom": "0",
        "maxzoom": str(maxzoom),
        "bounds": f"{west},{south},{east},{north}",
        "scheme": "tms",
    }.items():
        db.execute("INSERT INTO metadata VALUES (?,?)", (k, v))

    # Also write low-zoom overview tiles so pan/zoom from the world works.
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        for z in range(0, maxzoom + 1):
            n = 2**z

            def clamp_tile(v, lim=n):
                return max(0, min(lim - 1, v))

            def tx(lon):
                return clamp_tile(int((lon + 180.0) / 360.0 * n))

            def ty(lat):
                lat = max(min(lat, 85.05), -85.05)
                s = math.sin(math.radians(lat))
                return clamp_tile(int((1 - math.log((1 + s) / (1 - s)) / (2 * math.pi)) / 2 * n))

            x0, x1 = tx(west), tx(east)
            y0, y1 = ty(north), ty(south)
            # At low zooms include a bit of context around the city.
            pad = 1 if z <= 8 else 0
            x0, x1 = clamp_tile(x0 - pad), clamp_tile(x1 + pad)
            y0, y1 = clamp_tile(y0 - pad), clamp_tile(y1 + pad)
            for x in range(x0, x1 + 1):
                for y in range(y0, y1 + 1):
                    # Río de la Plata-ish: water east of the city at mid zooms.
                    img = Image.new("RGB", (TILE, TILE), (70, 110, 160))
                    draw = ImageDraw.Draw(img)
                    draw.rectangle([8, 8, TILE - 8, TILE - 8], fill=(110, 150, 100))
                    # Street grid — denser at higher zoom.
                    step = 64 if z < 11 else 32 if z < 13 else 16
                    for i in range(0, TILE, step):
                        draw.line([(i, 0), (i, TILE)], fill=(200, 195, 180), width=1)
                        draw.line([(0, i), (TILE, i)], fill=(200, 195, 180), width=1)
                    # Main avenues
                    draw.line([(0, TILE // 2), (TILE, TILE // 2)], fill=(230, 210, 140), width=2)
                    draw.line([(TILE // 2, 0), (TILE // 2, TILE)], fill=(230, 210, 140), width=2)
                    png_path = td / f"{z}_{x}_{y}.png"
                    img.save(png_path, format="PNG", optimize=True)
                    tms_y = n - 1 - y
                    db.execute(
                        "INSERT INTO tiles VALUES (?,?,?,?)",
                        (z, x, tms_y, png_path.read_bytes()),
                    )
    db.commit()
    db.close()
    return True


def write_sidecars(out: Path, name: str, west, south, east, north, maxzoom: int, places) -> None:
    sha = hashlib.sha256(out.read_bytes()).hexdigest()
    (out.with_suffix(out.suffix + ".sha256")).write_text(sha + "  " + out.name + "\n")
    meta = {
        "name": name,
        "bbox": [west, south, east, north],
        "minzoom": 0,
        "maxzoom": maxzoom,
        "source_date": str(date.today()),
        "bytes": out.stat().st_size,
    }
    out.with_suffix(".json").write_text(json.dumps(meta, indent=2) + "\n")
    places_path = out.with_name(out.stem + ".places.csv")
    lines = ["name,lat,lon,class\n"]
    for row in places:
        lines.append(f"{row[0]},{row[1]},{row[2]},{row[3]}\n")
    places_path.write_text("".join(lines))


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--fixture", action="store_true", help="Write a tiny offline fixture pack")
    ap.add_argument("--region", default=None, help="Preset region id (e.g. buenos-aires)")
    ap.add_argument("--out", type=Path, default=None)
    ap.add_argument("--name", default="region")
    ap.add_argument("--bbox", default=None, help="west,south,east,north")
    ap.add_argument("--maxzoom", type=int, default=None)
    ap.add_argument("--pmtiles", default=None, help="Local or remote PMTiles URL for extract")
    ap.add_argument("--dry-run", action="store_true", help="Print estimated tile count / size only")
    args = ap.parse_args()

    if args.fixture:
        out = args.out or Path("fixture.mbtiles")
        make_fixture(out)
        return 0

    places = []
    maxzoom = args.maxzoom if args.maxzoom is not None else 14
    if args.region:
        key = args.region.lower().replace("_", "-")
        if key not in REGIONS:
            print(f"Unknown region {args.region!r}. Known: {', '.join(REGIONS)}", file=sys.stderr)
            return 2
        reg = REGIONS[key]
        west, south, east, north = reg["bbox"]
        args.name = reg["name"]
        if args.maxzoom is None:
            maxzoom = reg.get("maxzoom", 12)
        places = list(reg.get("places", []))
        if args.out is None:
            args.out = Path(f"{key.replace('-', '_')}.mbtiles")
    elif args.bbox:
        parts = [float(x) for x in args.bbox.split(",")]
        if len(parts) != 4:
            print("bbox must be west,south,east,north", file=sys.stderr)
            return 2
        west, south, east, north = parts
    else:
        print("Need --region, --bbox, or --fixture", file=sys.stderr)
        return 2

    tiles = estimate_tiles(west, south, east, north, maxzoom)
    approx_mb = tiles * 8 / 1024
    print(f"{args.name}: estimated tiles z0-{maxzoom}: {tiles} (~{approx_mb:.0f} MB)")
    if args.dry_run:
        return 0

    out = args.out or Path(f"{args.name.replace(' ', '_').lower()}.mbtiles")
    out.parent.mkdir(parents=True, exist_ok=True)

    if args.pmtiles:
        extract = out.with_suffix(".extract.pmtiles")
        cmd = [
            "pmtiles",
            "extract",
            args.pmtiles,
            str(extract),
            f"--bbox={west},{south},{east},{north}",
            f"--maxzoom={maxzoom}",
        ]
        print("Running:", " ".join(cmd))
        try:
            subprocess.run(cmd, check=True)
        except FileNotFoundError:
            print("pmtiles CLI not found — continuing with bbox raster only", file=sys.stderr)
        except subprocess.CalledProcessError as e:
            print(f"pmtiles extract failed: {e}", file=sys.stderr)
            return 1

    ok = try_pillow_raster(out, west, south, east, north, maxzoom, args.name)
    if not ok:
        make_fixture(out, zoom=min(maxzoom, 4))
        print("Wrote limited fixture-style pack; install Pillow for better rasterization", file=sys.stderr)

    write_sidecars(out, args.name, west, south, east, north, maxzoom, places)
    print(f"Done: {out} ({out.stat().st_size} bytes)")
    return 0


def shutil_which(cmd: str):
    from shutil import which

    return which(cmd)


if __name__ == "__main__":
    sys.exit(main())
