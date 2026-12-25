"""GPS read stream: fix / no-fix / no-data."""

from __future__ import annotations

from protocol import APP_COMMANDS, PcConnectSession

from apps._common import LiveTable, run_live_table


def _status(d: dict) -> str:
    if not d.get("data"):
        return "no-data"
    if d.get("fix"):
        return "fix"
    return "no-fix"


def run(session: PcConnectSession) -> str:
    def render_row(d: dict) -> str:
        st = _status(d)
        lat = d.get("lat", "")
        lon = d.get("lon", "")
        return (
            f"{st:<8}  sats={d.get('sats', 0)!s:<3}  "
            f"{lat!s:<12}  {lon!s:<12}  alt={d.get('alt', '-')}  {d.get('utc') or ''}"
        )

    table = LiveTable(
        title="GPS Read",
        app_id="gps.read",
        columns=["status", "sats", "lat", "lon", "alt", "utc"],
        key_field="status",
        sort_keys=["status"],
        bell_on_new=False,
        render_row=render_row,
        text_fields=["utc"],
    )
    return run_live_table(session, APP_COMMANDS["gps.read"], table, "gps")
