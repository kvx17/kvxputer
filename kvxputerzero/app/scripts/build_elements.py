#!/usr/bin/env python3
"""Convert an open periodic-table dataset into app/assets/files/elements.json.

Source data: Bowserinator/Periodic-Table-JSON (code MIT, data from Wikipedia,
CC BY-SA 3.0). We only carry fields the source actually provides; nothing is
invented. Run once and commit the output; not wired into the build.

  python3 scripts/build_elements.py PeriodicTableJSON.json assets/files/elements.json

Fetch the input with:
  curl -LO https://raw.githubusercontent.com/Bowserinator/Periodic-Table-JSON/master/PeriodicTableJSON.json
"""
import json
import sys

# Elements with no stable isotope (mass = most stable isotope): Tc, Pm, and Z>=84.
# shortcut: Bi (83) is treated as stable here; upgrade if primordial-radioactivity matters.
def no_stable_isotope(z: int) -> bool:
    return z in (43, 61) or z >= 84


def norm_category(c: str) -> str:
    c = (c or "").strip().lower()
    # Collapse the source's diatomic/polyatomic split into one "nonmetal".
    if "nonmetal" in c:
        return "nonmetal"
    if c.startswith("unknown"):
        return "unknown"
    return c.replace(" ", "-")


def main() -> int:
    src, out = sys.argv[1], sys.argv[2]
    data = json.load(open(src, encoding="utf-8"))
    rows = []
    for e in data["elements"]:
        z = e.get("number")
        if not isinstance(z, int) or not (1 <= z <= 118):
            continue
        ion = e.get("ionization_energies") or []
        rows.append({
            "z": z,
            "symbol": e["symbol"],
            "name": e["name"],
            "mass": e.get("atomic_mass"),
            "mass_is_most_stable": no_stable_isotope(z),
            "category": norm_category(e.get("category")),
            "group": e.get("group"),  # null for the f-block
            "period": e.get("period"),
            "block": e.get("block"),
            "xpos": e.get("xpos"),  # standard periodic-table layout, 1..18
            "ypos": e.get("ypos"),  # 1..10 (f-block on rows 9/10, row 8 is the gap)
            "phase": (e.get("phase") or "").lower() or None,
            "electron_configuration": e.get("electron_configuration"),
            "config_noble": e.get("electron_configuration_semantic"),
            "shells": e.get("shells"),
            "electronegativity": e.get("electronegativity_pauling"),
            "ionization_kj_mol": (ion[0] if ion else None),
            "melt_k": e.get("melt"),
            "boil_k": e.get("boil"),
            "density_g_cm3": e.get("density"),
            "appearance": e.get("appearance"),
            "discovered_by": e.get("discovered_by"),
            "radioactive": no_stable_isotope(z),
            "summary": e.get("summary"),
        })
    rows.sort(key=lambda r: r["z"])
    doc = {
        "version": "1.0.0",
        "source": "Wikipedia via Bowserinator/Periodic-Table-JSON (CC BY-SA 3.0)",
        "elements": rows,
    }
    with open(out, "w", encoding="utf-8") as f:
        json.dump(doc, f, ensure_ascii=False, separators=(",", ":"))
        f.write("\n")
    print(f"wrote {len(rows)} elements to {out}")
    assert len(rows) == 118, f"expected 118, got {len(rows)}"
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
