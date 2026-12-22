# Map pack companion

Offline Map draws Protomaps vector tiles on the device. Region downloads (continents / countries) are HTTP Range extracts against the pinned public archive (`build.protomaps.com`). This folder no longer builds raster MBTiles.

## Bundled landmarks

`assets/buenos_aires.places.csv` is copied into the package for Capital Federal landmark pins. CMake installs that CSV only.

## Policy

- The Cardputer never bulk-downloads OSM PNG tiles.
- The device never stores the ~100 GB planet file; it only ranges into it for visible tiles and for a chosen region bbox.
- Attribution on the map: **© OpenStreetMap © Protomaps**.
