# Map pack companion (PC)

Builds **raster MBTiles** for kvxputerzero Offline Map from OpenStreetMap data via Protomaps.

## Policy

- Do **not** bulk-download from `tile.openstreetmap.org`. That violates OSM tile policy.
- This tool runs `pmtiles extract` once against the Protomaps daily build (HTTP range requests for one region), then rasterizes locally.
- Copy the finished `.mbtiles` to the device (`~/kvxputer/maps/packs/`). The Cardputer never hits Protomaps.
- Maps are an ODbL produced work. The app shows **© OpenStreetMap contributors**.

## Dependencies (PC)

```bash
pip install mapbox-vector-tile Pillow
# pmtiles CLI: https://docs.protomaps.com/pmtiles/cli
# Optional: b3sum to verify the daily build hash
```

## Usage

```bash
# Estimate / extract Berlin (default maxzoom 14)
python3 prepare.py --name berlin --bbox 13.088,52.338,13.761,52.675

# Country-scale (maxzoom 12)
python3 prepare.py --name austria --bbox 9.53,46.37,17.16,49.02 --maxzoom 12

# Tiny fixture for the desktop emulator (no network)
python3 prepare.py --fixture --out ./fixture.mbtiles
```

Outputs next to the pack:

- `<id>.mbtiles`
- `<id>.mbtiles.sha256`
- `<id>.places.csv` (towns for offline nearest-name)
- `<id>.json` (name, bbox, zooms, source date)

Copy those files into `~/kvxputer/maps/packs/` on the device (USB mass storage or scp).
