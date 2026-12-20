#!/usr/bin/env python3
"""Build the bundled CVE/CVSS pack for kvxputerzero (run once on the dev PC, commit the output).

Tier 1 (MVP): CISA KEV (known-exploited) enriched with CVSS from the official cve.org
CVE Records (CVE Services API). KEV alone has no CVSS, so each record's score/vector is
pulled from https://cveawg.mitre.org/api/cve/<id> (cna.metrics or adp.metrics).

  python3 -I scripts/build_cve_pack.py assets/files/cve_kev.json [cache_dir]

Fuller, optional tiers (downloaded in-app via Pocket CVSS -> Check for updates). These use
NVD API 2.0 for bulk CVSS (cve.org has no bulk query); same CVE ids, authoritative CVSS.
Commit/host the output so the app can fetch it (default URL = repo raw ...assets/files/):
  python3 -I scripts/build_cve_pack.py --tier recent assets/files/cve_recent.json   # HIGH+CRITICAL
  python3 -I scripts/build_cve_pack.py --tier full   assets/files/cve_full.json      # everything (slow)

Not wired into the build. Re-run manually to refresh; a cache_dir skips already-fetched
records so refreshes are cheap. Output shape mirrors assets/files/elements.json so
src/tools/cvelib.cpp can reuse the elements.json loader pattern.

shortcut: KEV tier only (~1.9k, in-memory JSON). The recent-window and full-corpus tiers
need the on-disk indexed pack; upgrade this script + cvelib when that tier is added.
"""
import json
import os
import sys
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor

KEV_URL = "https://www.cisa.gov/sites/default/files/feeds/known_exploited_vulnerabilities.json"
CVE_API = "https://cveawg.mitre.org/api/cve/"
WORKERS = 16


def fetch(url, timeout=30, retries=4):
    last = None
    for attempt in range(retries):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "kvxputerzero-cve-pack/1"})
            with urllib.request.urlopen(req, timeout=timeout) as r:
                return r.read()
        except Exception as e:  # transient NVD/network errors over a long run
            last = e
            time.sleep(3 * (attempt + 1))
    raise last


def severity_from(score):
    if score is None:
        return ""
    if score >= 9.0:
        return "CRITICAL"
    if score >= 7.0:
        return "HIGH"
    if score >= 4.0:
        return "MEDIUM"
    if score > 0.0:
        return "LOW"
    return "NONE"


def pick_cvss(record):
    """Return (score, vector, severity, version) from the best available CVSS metric."""
    containers = record.get("containers", {})
    metric_lists = [containers.get("cna", {}).get("metrics", []) or []]
    for adp in containers.get("adp", []) or []:
        metric_lists.append(adp.get("metrics", []) or [])
    # Prefer v4.0, then v3.1, then v3.0.
    for key in ("cvssV4_0", "cvssV3_1", "cvssV3_0"):
        for metrics in metric_lists:
            for m in metrics:
                c = m.get(key)
                if c and c.get("baseScore") is not None:
                    score = float(c["baseScore"])
                    sev = c.get("baseSeverity") or severity_from(score)
                    return score, c.get("vectorString", ""), sev.upper(), c.get("version", "")
    return None, "", "", ""


def enrich(entry, cache_dir):
    cid = entry["cveID"]
    raw = None
    cache = os.path.join(cache_dir, cid + ".json") if cache_dir else None
    if cache and os.path.exists(cache):
        try:
            raw = open(cache, "rb").read()
        except OSError:
            raw = None
    if raw is None:
        try:
            raw = fetch(CVE_API + cid)
            if cache:
                open(cache, "wb").write(raw)
        except Exception as e:  # network/HTTP error: keep the KEV fields, no CVSS
            print("  warn: %s: %s" % (cid, e), file=sys.stderr)
            raw = b"{}"
    try:
        score, vector, sev, ver = pick_cvss(json.loads(raw))
    except Exception:
        score, vector, sev, ver = None, "", "", ""
    return {
        "id": cid,
        "cvss": score,
        "severity": sev or "KEV",  # KEV = known-exploited but no published CVSS
        "vector": vector,
        "cvss_version": ver,
        "vendor": entry.get("vendorProject", ""),
        "product": entry.get("product", ""),
        "name": entry.get("vulnerabilityName", ""),
        "desc": entry.get("shortDescription", ""),
        "date_added": entry.get("dateAdded", ""),
        "ransomware": entry.get("knownRansomwareCampaignUse", ""),
        "cwes": entry.get("cwes", []),
    }


NVD_URL = "https://services.nvd.nist.gov/rest/json/cves/2.0"


def nvd_entry(v):
    """One pack entry from an NVD API 2.0 vulnerability object (CVSS included)."""
    cve = v.get("cve", {})
    desc = ""
    for d in cve.get("descriptions", []):
        if d.get("lang") == "en":
            desc = d.get("value", "")
            break
    score = vector = sev = ver = None
    metrics = cve.get("metrics", {})
    for key in ("cvssMetricV40", "cvssMetricV31", "cvssMetricV30"):
        arr = metrics.get(key)
        if arr:
            cd = arr[0].get("cvssData", {})
            score = cd.get("baseScore")
            vector = cd.get("vectorString", "")
            sev = (cd.get("baseSeverity") or "").upper()
            ver = cd.get("version", "")
            break
    vendor = product = ""
    for cfg in cve.get("configurations", []):
        for node in cfg.get("nodes", []):
            for mt in node.get("cpeMatch", []):
                parts = mt.get("criteria", "").split(":")  # cpe:2.3:a:vendor:product:...
                if len(parts) > 5:
                    vendor, product = parts[3].replace("_", " "), parts[4].replace("_", " ")
                    break
            if vendor:
                break
        if vendor:
            break
    cwes = []
    for w in cve.get("weaknesses", []):
        for dd in w.get("description", []):
            if str(dd.get("value", "")).startswith("CWE"):
                cwes.append(dd["value"])
    return {
        "id": cve.get("id", ""),
        "cvss": score,
        "severity": sev or severity_from(score),
        "vector": vector or "",
        "cvss_version": ver or "",
        "vendor": vendor,
        "product": product,
        "name": "",
        "desc": desc,
        "date_added": (cve.get("published", "") or "")[:10],
        "ransomware": "",
        "cwes": cwes[:5],
    }


def fetch_nvd(tier):
    """Fetch CVEs with CVSS from NVD API 2.0. recent = HIGH+CRITICAL only; full = everything.
    Unauthenticated rate limit is 5 requests / 30s, so this is slow (full ~15 min+)."""
    severities = ["CRITICAL", "HIGH"] if tier == "recent" else [None]
    items = {}
    for sev in severities:
        start = 0
        while True:
            url = NVD_URL + "?resultsPerPage=2000&startIndex=%d" % start
            if sev:
                url += "&cvssV3Severity=" + sev
            data = json.loads(fetch(url, timeout=60))
            total = data.get("totalResults", 0)
            batch = data.get("vulnerabilities", [])
            for v in batch:
                e = nvd_entry(v)
                if e["id"]:
                    items[e["id"]] = e
            start += 2000
            print("  %s %d/%d" % (sev or "all", min(start, total), total), file=sys.stderr)
            if start >= total or not batch:
                break
            time.sleep(6)  # stay under 5 req / 30s
    return list(items.values())


def write_sqlite(path, out):
    """On-device format for big tiers (Phase 2): queried on-disk, low RAM. Schema must match
    src/tools/cvelib.cpp cve_db_* (cve table columns + meta)."""
    import sqlite3
    if os.path.exists(path):
        os.remove(path)
    con = sqlite3.connect(path)
    con.executescript(
        "PRAGMA journal_mode=OFF;PRAGMA synchronous=OFF;"
        "CREATE TABLE meta(key TEXT PRIMARY KEY,value TEXT);"
        "CREATE TABLE cve(id TEXT PRIMARY KEY,cvss REAL,severity TEXT,vector TEXT,cvss_version TEXT,"
        "vendor TEXT,product TEXT,name TEXT,desc TEXT,date_added TEXT,ransomware TEXT,cwes TEXT);")
    con.executemany("INSERT INTO meta VALUES(?,?)",
                    [("version", out["version"]), ("date", out["date"]),
                     ("source", out["source"]), ("count", str(out["count"]))])

    def row(i):
        return (i["id"], float(i["cvss"]) if i.get("cvss") is not None else -1.0,
                i.get("severity", ""), i.get("vector", ""), i.get("cvss_version", ""),
                i.get("vendor", ""), i.get("product", ""), i.get("name", ""), i.get("desc", ""),
                i.get("date_added", ""), i.get("ransomware", ""), ", ".join(i.get("cwes", [])))

    con.executemany("INSERT OR REPLACE INTO cve VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
                    (row(i) for i in out["items"]))
    con.execute("CREATE INDEX ix_cve_cvss ON cve(cvss)")
    con.commit()
    con.close()


def write_pack(out_path, out):
    """Write JSON (bundled KEV) or SQLite (big recent/full tiers) by file extension."""
    if out_path.endswith(".sqlite"):
        write_sqlite(out_path, out)
    else:
        with open(out_path, "w") as f:
            json.dump(out, f, ensure_ascii=False, separators=(",", ":"))


def main():
    args = sys.argv[1:]
    tier = "kev"
    if "--tier" in args:
        i = args.index("--tier")
        tier = args[i + 1]
        del args[i:i + 2]
    if not args:
        sys.exit(__doc__)
    out_path = args[0]
    cache_dir = args[1] if len(args) > 1 else ""
    if cache_dir:
        os.makedirs(cache_dir, exist_ok=True)

    if tier in ("full", "recent"):
        print("fetching %s CVE set from NVD (this is slow)..." % tier)
        items = fetch_nvd(tier)
        items.sort(key=lambda x: x["id"])
        with_cvss = sum(1 for i in items if i["cvss"] is not None)
        today = time.strftime("%Y.%m.%d")
        out = {
            "version": today + "-" + tier,
            "date": today,
            "source": "NVD CVE API 2.0 (" + tier + ")",
            "count": len(items),
            "items": items,
        }
        write_pack(out_path, out)
        assert len(items) > 100 and all(i["id"].startswith("CVE-") for i in items)
        print("wrote %s: %d entries, %d with CVSS, %d bytes"
              % (out_path, len(items), with_cvss, os.path.getsize(out_path)))
        return

    print("fetching KEV catalog...")
    kev = json.loads(fetch(KEV_URL))
    vulns = kev["vulnerabilities"]
    print("enriching %d records with CVSS from cve.org (%d workers)..." % (len(vulns), WORKERS))
    with ThreadPoolExecutor(max_workers=WORKERS) as ex:
        items = list(ex.map(lambda e: enrich(e, cache_dir), vulns))

    items.sort(key=lambda x: x["id"])
    with_cvss = sum(1 for i in items if i["cvss"] is not None)
    out = {
        "version": kev.get("catalogVersion", ""),
        "date": kev.get("dateReleased", ""),
        "source": "CISA KEV + cve.org CVE Records (public domain / CC0)",
        "count": len(items),
        "items": items,
    }
    write_pack(out_path, out)

    # self-check
    assert len(items) > 1000, "too few KEV entries"
    assert all(i["id"].startswith("CVE-") for i in items), "bad CVE id"
    assert with_cvss > len(items) // 2, "most entries missing CVSS"
    print("wrote %s: %d entries, %d with CVSS, %d bytes"
          % (out_path, len(items), with_cvss, os.path.getsize(out_path)))


if __name__ == "__main__":
    main()
