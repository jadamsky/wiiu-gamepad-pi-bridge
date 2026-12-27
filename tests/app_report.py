# SPDX-License-Identifier: GPL-3.0-only
"""Where a picture's time goes in the PC app: python app_report.py [pacing-host-*.log]

Run the app with TOFFEE_PACING_PROFILE=1 to get the log. Without a name, takes the newest one."""
import glob, os, re, sys

path = sys.argv[1] if len(sys.argv) > 1 else max(
    glob.glob(os.path.expandvars(r"%LOCALAPPDATA%\*offee*\**\pacing-host-*.log"), recursive=True), key=os.path.getmtime)
events = {}
for line in open(path, encoding="utf-8", errors="replace"):
    row = dict(re.findall(r"(\w+)=(-?[\w.]+)", line))
    events.setdefault(row.pop("event", "?"), []).append({k: int(v) for k, v in row.items() if v.lstrip("-").isdigit()})
prepared = {r["prepare_id"]: r for r in events.get("prepare", [])}
submitted = {r["seq"]: r for r in events.get("submit", [])}
encoded = {r["seq"]: r for r in events.get("encoded", [])}
timing = {r["seq"]: r for r in events.get("steer", [])}


def show(name, values):
    v = sorted(values)
    if v:
        print(f"{name:34}" + "".join(f"{v[min(len(v) - 1, int(len(v) * q))] / 1000:8.2f}" for q in (0.5, 0.9, 0.99, 1)))


first = max(submitted, default=0) // 4  # leave out the start, while the rhythm settles
rows = [(prepared[s["prepare_id"]], s, encoded[n], timing.get(n)) for n, s in submitted.items()
        if n >= first and n in encoded and s["prepare_id"] in prepared]
print(f"{os.path.basename(path)}: {len(submitted)} pictures, {len(rows)} counted")
print(f"{'milliseconds':34}" + "".join(f"{x:>8}" for x in ("median", "90%", "99%", "worst")))
show("screen capture", [p["worker_done_us"] - p["worker_start_us"] - p["convert_us"] for p, *_ in rows])
show("colour conversion", [p["convert_us"] for p, *_ in rows])
show("handover to the encoder", [s["at_us"] - p["worker_done_us"] for p, s, *_ in rows])
show("encoder", [e["pipe_us"] for _, _, e, _ in rows])
show("capture to network, in all", [e["at_us"] - p["worker_start_us"] for p, _, e, _ in rows])
timed = [r for r in rows if r[3]]
show("waiting in the bridge", [t["early_us"] for *_, t in timed])
show("capture to radio, in all", [e["at_us"] - p["worker_start_us"] + t["early_us"] for p, _, e, t in timed])
print(f"pictures repeated because nothing changed: {sum(p['reused'] for p, *_ in rows)}")
print(f"jumps after a missed turn: {sum(abs(t['shift_us']) > 500 for *_, t in timed)}, "
      f"safety distance at the end: {timed[-1][3]['target_us'] if timed else '-'} us")
fulls = {n for n, e in encoded.items() if e["idr"]}
jumps = [n for n, t in timing.items() if abs(t["shift_us"]) > 500]
late = [timing[n]["early_us"] for n in fulls if n in timing]
print(f"all jumps: {len(jumps)}, of which within 2 pictures of a full one: {sum(bool({n, n - 1, n - 2} & fulls) for n in jumps)}; "
      f"{len(fulls)} fulls, wait of each: {[round(x / 1000, 1) for x in late][:24]}")
print(f"picture size: median {sorted(e['bytes'] for _, _, e, _ in rows)[len(rows) // 2]} bytes, fulls {sum(e['idr'] for _, _, e, _ in rows)}")
