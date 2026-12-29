"""Summarize a saved Remote serial log offline. No device I/O or raw log lines in output."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
import re

STAMP = re.compile(r"\b(REMOTE_READY|REC_INPUT|REC_JOB|REC_UI|REC_STATE|LINK_OPEN|LINK_READY|LINK_CLOSED)\b")
FIELDS = re.compile(r"\b([a-z_]+)=(-?[0-9]+)\b")
KEYS = {
    "REC_INPUT": ("start", "edge", "queued"), "REC_JOB": ("dispatch", "returned", "ok"),
    "REC_STATE": ("confirmed",), "REC_UI": ("screen", "ok"),
    "LINK_OPEN": ("ms", "protocol"), "LINK_READY": ("ms",), "LINK_CLOSED": ("ms", "clean"),
}


def elapsed(begin, end):
    if begin is None or end is None:
        return None
    delta = (end - begin) & 0xFFFFFFFF
    return delta if delta < 0x80000000 else None


def stats(values):
    values = sorted(v for v in values if v is not None)
    if not values:
        return {"n": 0}
    return {"n": len(values), "p50": values[(50 * len(values) - 1) // 100],
            "p95": values[(95 * len(values) - 1) // 100], "max": values[-1]}


def summarize(lines):
    shots, links = defaultdict(dict), defaultdict(dict)
    boot = malformed = duplicates = 0
    for line in lines:
        marker = STAMP.search(line)
        if not marker:
            continue
        event = marker[1]
        if event == "REMOTE_READY":
            boot += 1
            continue
        fields = {k: int(v) for k, v in FIELDS.findall(line[marker.end():])}
        rec = event.startswith("REC_")
        if (not fields.get("g") or (rec and not fields.get("id")) or
                any(k not in fields for k in KEYS[event]) or
                any(not 0 <= fields.get(k, 0) <= 0xFFFFFFFF
                    for k in ("ms", "g", "id", "edge", "queued", "screen", "dispatch", "returned", "confirmed")) or
                any(fields.get(k, 0) not in (0, 1) for k in ("start", "ok", "clean"))):
            malformed += 1
            continue
        row = shots[boot, fields["g"], fields["id"]] if rec else links[boot, fields["g"]]
        if event in row:
            duplicates += 1
        else:
            row[event] = fields

    def latency(row, event, field):
        record = row.get(event, {})
        if record.get("ok") == 0:
            return None
        return elapsed(row.get("REC_INPUT", {}).get("edge"), record.get(field))

    phases = {"queued": ("REC_INPUT", "queued"), "dispatch": ("REC_JOB", "dispatch"),
              "returned": ("REC_JOB", "returned"), "screen": ("REC_UI", "screen"),
              "confirmed": ("REC_STATE", "confirmed")}
    summary = {"boots": boot, "malformed": malformed, "duplicates": duplicates,
               "orphan_requests": sum("REC_INPUT" not in row for row in shots.values())}
    for start, label in ((1, "start"), (0, "stop")):
        rows = [r for r in shots.values() if r.get("REC_INPUT", {}).get("start") == start]
        times = {name: stats(latency(r, *field) for r in rows) for name, field in phases.items()}
        complete = all(v["n"] == len(rows) for v in times.values())
        summary[label] = {"requested": len(rows), "ms_from_edge": times,
                          "all_stages_present": bool(rows) and complete,
                          "screen_p95_within_100ms": bool(rows) and times["screen"]["n"] == len(rows)
                          and times["screen"]["p95"] <= 100}
    summary["links"] = {
        "opened": sum("LINK_OPEN" in r for r in links.values()),
        "ready_ms": stats(elapsed(r.get("LINK_OPEN", {}).get("ms"), r.get("LINK_READY", {}).get("ms"))
                          for r in links.values()),
        "closures": [{"boot": key[0], **{k: v for k, v in r["LINK_CLOSED"].items()
                                      if k in ("g", "ms", "clean", "tasks", "heap", "low", "stack", "nvs", "bonds")}}
                     for key, r in links.items() if "LINK_CLOSED" in r],
    }
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    with args.log.open(encoding="utf-8-sig", errors="replace") as f:
        result = summarize(f)
    print(json.dumps(result, indent=2))
    if result["malformed"] or result["duplicates"] or result["orphan_requests"] or not any(
            result[k]["requested"] for k in ("start", "stop")):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
