# Red-team tools — device test checklist

The ported attack/capture tools were verified only in the desktop emulator for **wiring**
(menus, prompts, gates, build). Their real behaviour runs a Linux tool as root and **can
only be tested on the device**. Use this to find where a port is incomplete versus the
Cardputer ADV. For each tool: does it start, does it do the job, and does the UI show
what the ADV showed.

## 0. Setup (do once)

- [ ] Deploy: `cmake --workflow --preset cp0-cross-package`, install the new
      `dist/kvxputerzero_0.1.0_rev<N>_arm64.deb`, reboot or restart the app.
- [ ] Confirm the binary on the device matches the build (timestamp/size), not a stale one.
- [ ] Each tool gates on the **admin password** (first root tool per session prompts). Have it ready.
- [ ] 802.11 tools (Sniffer/Handshake/Probes/Kvxgotchi/Evil Portal) need a **USB adapter**
      that supports monitor and/or AP mode — select it in **WiFi → Monitor adapter**.
- [ ] Press **Fn+H** inside any tool to read its built-in help (controls, example, what it needs).
- [ ] Install the tools from the device: Modules → Install Tools → Install all
      (or open a tool and pick Install when it is missing). responder and enum4linux-ng
      are fetched from GitHub; the rest come from apt.
      evil-ssdp is not included — install it from its project if you use SSDP Poisoner.

For every tool, note: **STARTS?** (no crash, reaches the live screen) · **WORKS?** (does
the real thing) · **UI OK?** (shows results like the ADV) · **STOPS?** (Esc tears it down,
no hang).

## 1. NetOps

- [ ] **Responder** — on a LAN with Windows hosts, trigger a name lookup; expect poisoned
      answers in the log and NTLMv2 hashes captured. *Gap to check:* hashes go to Responder's
      own logs dir (`/opt/kvxputerzero/Responder/logs` after the GitHub install) — the screen does **not** surface the path or a
      count (ADV may). Confirm the iface is your LAN iface.
- [ ] **Reverse Shell** — start `nc -lvnp 4444` on another box, enter `that-ip:4444`; expect a
      root shell on the listener. *Gap:* device screen only shows status (correct). Needs bash `/dev/tcp`.
- [ ] **Reverse Tunnel** — `user@host rport lport` with an SSH **key** already trusted for root;
      expect the remote port to reach the device-local one. *Gap:* key auth only — with no key it
      just errors; there's no password path.
- [ ] **EAP Identity Sniff** — on an 802.1X segment; expect EAPOL/EAP-Identity lines. *Gap:* only
      sees frames the iface can see (wired span port or associated).
- [ ] **SSDP Poisoner** — expect it to answer SSDP and serve the fake page; a victim opening it is
      logged. *Gap:* needs `evil-ssdp` **and** the `-t microsoft-azure` template to exist in your
      install — if the template name differs it won't start.
- [ ] **SMB Enum** — point at a host IP; expect shares/users/policy. *Gap:* none major.
- [ ] **Switch DNS** — set a DNS IP; expect `/etc/resolv.conf` to change. *Known gap:* on a
      systemd-resolved system `resolv.conf` is a managed symlink and the change **won't persist** /
      may be ignored. ADV parity needs handling resolved.
- [ ] **Network Hijack** — victim IP; expect its traffic to route through the device (ip_forward on).
      *Gap:* positions the MITM only — **no on-screen view of intercepted traffic** (pair with
      Sniffer). ADV may show captures.
- [ ] **Rogue DHCP** — gateway/DNS IP to hand out; connect a test client; expect it to get a lease
      pointing at your IP. *Gap:* the lease range is guessed from the iface /24 (fails if the iface
      has no IPv4); port 67/NetworkManager conflicts can block it.
- [ ] **IPv6-RA MITM** — IPv6 prefix; expect clients to pick you as the default IPv6 router. *Gap:*
      needs IPv6-capable clients; `fake_router6` must be installed (thc-ipv6).

## 2. WiFi

- [ ] **Change MAC** — `random` or a MAC; expect the iface MAC to change (screen prints the new one).
      *Gap:* NetworkManager may bounce/reset the iface right after.
- [ ] **Sniffer** — expect live packets; on a monitor adapter, 802.11 frames; else the active iface.
      *Gap:* no pcap save (live view only). Needs tcpdump.
- [ ] **Handshake / PMKID** — with a monitor adapter; expect captures written to
      `/tmp/kvxputerzero-captures/*.pcapng`. *Gap:* **no on-screen count** of handshakes/PMKIDs; raw
      hcxdumptool log only. hcxdumptool flags vary by version — confirm `-i`/`-w` are accepted.
- [ ] **Evil Portal** — pick a frontend (Built-in, or `.html` in `~/kvxputer/portals`), set an SSID;
      expect the SSID to appear **and a phone to actually connect, get an IP, and see the portal**,
      with submitted fields logged to `/tmp/kvxputerzero-evilportal/creds.log`. **Known likely gaps
      (your report):** (a) the AP iface is still managed by NetworkManager/wpa_supplicant, so clients
      can't associate — needs `nmcli dev set <iface> managed no` (or stop wpa_supplicant on it) before
      hostapd; (b) `dnsmasq` can't bind DHCP/DNS if `systemd-resolved` holds port 53 — no lease, no
      connect; (c) no `country_code`/regdomain in hostapd can block some clients. These are real
      port gaps to fix.
- [ ] **Pass Recovery** — expect a list of saved SSIDs + PSKs. *Gap:* only finds NetworkManager-
      stored creds.
- [ ] **Probes** — with a monitor adapter; expect probe-request lines (MAC + requested SSID). *Gap:*
      monitor mode required.
- [ ] **Kvxgotchi** — with a monitor adapter; expect the face screen, uptime ticking, and
      **PWND/PMKID counts climbing** as handshakes land. *Gap:* counts depend on parsing hcxdumptool
      status strings — if your hcxdumptool's output format differs, the face never changes and counts
      stay 0 even while captures happen.

## 3. BLE

- [ ] **iBeacon** — enter UUID/major/minor (or accept the sample); expect a phone BLE scanner (e.g.
      nRF Connect) to see the iBeacon. *Gap:* uses adapter index 0 and needs BT powered;
      no on-screen confirmation that advertising actually started beyond "advertising...".

## 4. BadUSB / Bad BLE (kvxkeyboard HID → "BadUSB Script")

Drop a DuckyScript payload (`*.txt`) in `~/kvxputer/badusb` first. Open **kvxkeyboard HID**
(usb or ble channel), pick the transport, connect the host, then **Menu → BadUSB Script**.

- [ ] **BadUSB (USB)** — switch the Cardputer to Slave, plug into a test PC; pick a payload,
      Enter to run. Expect the keystrokes to land on the PC and the progress to reach
      `Finished - N / N`. Try a payload using `GUI r`, `STRING`, `STRINGLN`, `DELAY`,
      `CTRL ALT DELETE`, `REPEAT`. *Gap to check:* non-US keyboard hosts (layout is US-only);
      `ALTCHAR`/`ALTSTRING` are not implemented (ignored as Unknown).
- [ ] **Bad BLE** — same payloads over the **Bluetooth LE** transport to a paired host; a BLE
      key delay that is too low can drop keys (type slowly / add `STRING_DELAY`).
- [ ] **Esc behaviour** — mid-run Esc stops fast (worker is cancelled, not left hanging);
      a second Esc leaves the mode. Confirm no hang on exit.

## Cross-cutting checks (the "half-ported" smell)

- [ ] **Dependency present but tool silent?** Most wrappers just stream the Linux tool — if the tool
      isn't installed you get the gate card; if it *is* installed but the screen stays empty, the
      wrapper's flags/args are probably wrong for your version (note which).
- [ ] **Captures you can't see:** Handshake, Kvxgotchi, Responder, Evil Portal write files but don't
      surface counts/paths on screen. Compare to ADV — if ADV showed a count/preview, that's a gap.
- [ ] **Esc hangs?** Should stop within ~2 s (SIGTERM→SIGKILL). If any tool hangs on Esc, note it.
- [ ] **Interface management:** the AP/monitor tools assume the iface is free. If NetworkManager or
      wpa_supplicant owns it, they fight. This is the most likely root cause of "starts but does
      nothing" across Evil Portal / Rogue DHCP / Change MAC.

Record per tool: STARTS / WORKS / UI-OK / STOPS and a one-line note. Bring the list back and
each confirmed gap becomes a fix.
