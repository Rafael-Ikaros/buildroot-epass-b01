#!/usr/bin/env python3
"""Summarize bambu_panel continuous-test logs.

Usage:
    python3 tools/health_summary.py /path/to/bambulab.log
    python3 tools/health_summary.py /path/to/bambulab.log --json

Only reads [HEALTH] lines; safe to run on a copied log.
"""
import argparse
import json
import re
import sys
from datetime import datetime

HEALTH_RE = re.compile(
    r"\[(?P<ts>[^\]]+)\]\s+\[INFO\]\s+\[HEALTH\]\s+"
    r"up=(?P<up>\d+)s\s+rss=(?P<rss>\d+)KB\s+wifi=(?P<wifi>\S+)\s+"
    r"rssi=(?P<rssi>-?\d+)dBm\s+link=(?P<link>.+?)\s+"
    r"mqtt=(?P<ma>\d+)/(?P<mf>\d+)/(?P<md>\d+)\s+cam=(?P<cam>.+?)\s+"
    r"frames=(?P<frames>\d+)\s+decode_err=(?P<decode>\d+)\s+"
    r"conn_err=(?P<conn>\d+)\s+connects=(?P<connects>\d+)\s+"
    r"reconnects=(?P<reconnects>\d+)\s+last_frame=(?P<age>-?\d+)s"
)


def parse(path):
    samples = []
    starts = 0
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            if "Bambu 面板启动" in line:
                starts += 1
            m = HEALTH_RE.search(line)
            if not m:
                continue
            d = m.groupdict()
            samples.append({
                "ts": d["ts"],
                "up": int(d["up"]),
                "rss": int(d["rss"]),
                "wifi": d["wifi"],
                "rssi": int(d["rssi"]),
                "link": d["link"],
                "ma": int(d["ma"]),
                "mf": int(d["mf"]),
                "md": int(d["md"]),
                "cam": d["cam"],
                "frames": int(d["frames"]),
                "decode": int(d["decode"]),
                "conn": int(d["conn"]),
                "connects": int(d["connects"]),
                "reconnects": int(d["reconnects"]),
                "age": int(d["age"]),
            })
    return samples, starts


def summarize(samples, starts):
    if not samples:
        return {"samples": 0, "starts": starts, "error": "no [HEALTH] lines"}

    first, last = samples[0], samples[-1]
    links, cams = {}, {}
    for s in samples:
        links[s["link"]] = links.get(s["link"], 0) + 1
        cams[s["cam"]] = cams.get(s["cam"], 0) + 1
    gaps = []
    for a, b in zip(samples, samples[1:]):
        if b["up"] - a["up"] > 120:
            gaps.append({"from": a["ts"], "to": b["ts"], "seconds": b["up"] - a["up"]})

    return {
        "samples": len(samples),
        "starts": starts,
        "first_up_s": first["up"],
        "last_up_s": last["up"],
        "duration_s": last["up"] - first["up"],
        "rss_kb": {
            "min": min(s["rss"] for s in samples),
            "max": max(s["rss"] for s in samples),
            "first": first["rss"],
            "last": last["rss"],
            "delta": last["rss"] - first["rss"],
        },
        "wifi": sorted({s["wifi"] for s in samples}),
        "rssi_dbm": {
            "min": min((s["rssi"] for s in samples if s["rssi"] > -126), default=-127),
            "max": max((s["rssi"] for s in samples if s["rssi"] > -126), default=-127),
            "first_valid": next((s["rssi"] for s in samples if s["rssi"] > -126), -127),
            "last": last["rssi"],
        },
        "links": links,
        "mqtt": {
            "attempts": last["ma"] - first["ma"],
            "failures": last["mf"] - first["mf"],
            "disconnects": last["md"] - first["md"],
        },
        "camera_states": cams,
        "frames": {
            "first": first["frames"],
            "last": last["frames"],
            "delta": last["frames"] - first["frames"],
        },
        "decode_errors_delta": last["decode"] - first["decode"],
        "connect_errors_delta": last["conn"] - first["conn"],
        "connects_delta": last["connects"] - first["connects"],
        "reconnects_delta": last["reconnects"] - first["reconnects"],
        "max_last_frame_age_s": max(s["age"] for s in samples),
        "gaps_over_120s": gaps,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("log")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    try:
        samples, starts = parse(args.log)
    except OSError as e:
        print(f"cannot read {args.log}: {e}", file=sys.stderr)
        return 2
    s = summarize(samples, starts)
    if args.json:
        print(json.dumps(s, ensure_ascii=False, indent=2))
        return 0

    print("B0.1 continuous-test summary")
    print(f"  samples          : {s.get('samples')}")
    print(f"  app starts       : {s.get('starts')}  (1 expected)")
    if s.get("samples"):
        print(f"  duration         : {s['duration_s']} s (~{s['duration_s']/3600:.2f} h)")
        r = s["rss_kb"]
        print(f"  RSS KB           : min {r['min']} / max {r['max']} / last {r['last']} / delta {r['delta']}")
        print(f"  WiFi             : {', '.join(s['wifi'])}")
        r = s["rssi_dbm"]
        print(f"  RSSI dBm         : min {r['min']} / max {r['max']} / last {r['last']} (startup -127 ignored)")
        print(f"  link samples     : {s['links']}")
        print(f"  MQTT             : attempts +{s['mqtt']['attempts']} / failures +{s['mqtt']['failures']} / disconnects +{s['mqtt']['disconnects']}")
        print(f"  camera states    : {s['camera_states']}")
        print(f"  frames           : +{s['frames']['delta']} (last {s['frames']['last']})")
        print(f"  decode errors    : +{s['decode_errors_delta']}")
        print(f"  connect errors   : +{s['connect_errors_delta']}")
        print(f"  connects         : +{s['connects_delta']}")
        print(f"  reconnects       : +{s['reconnects_delta']}")
        print(f"  max frame age    : {s['max_last_frame_age_s']} s")
        if s["gaps_over_120s"]:
            print("  gaps >120s       :")
            for g in s["gaps_over_120s"]:
                print(f"    {g['from']} -> {g['to']} ({g['seconds']}s)")
        else:
            print("  gaps >120s       : none")
    elif s.get("error"):
        print(f"  error            : {s['error']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
