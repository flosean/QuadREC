"""Synthetic data only. These are tests of the log reader, never physical timings."""
import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from remote_timing import summarize


def trace(idx, start=1, edge=0, screen=90):
    def stamp(x):
        return (edge + x) & 0xFFFFFFFF
    key = f"g=7 id={idx}"
    return [f"I (41) remote: REC_JOB {key} dispatch={stamp(39)} returned={stamp(55)} ok=1",
            f"REC_INPUT {key} start={start} edge={edge} queued={stamp(32)}",
            f"REC_STATE {key} confirmed={stamp(408)}",
            f"REC_UI {key} screen={stamp(screen)} ok=1"]


class Reader(unittest.TestCase):
    def test_nearest_rank_and_wrap(self):
        lines = ["REMOTE_READY", "LINK_OPEN g=7 ms=9 protocol=2", "LINK_READY g=7 ms=709"]
        for i in range(1, 21):
            lines += trace(i, screen=81 + i)
        lines += trace(21, start=0, edge=2**32 - 34, screen=101)
        lines += ["LINK_CLOSED g=7 ms=999 clean=1 tasks=14 heap=1234 nvs=89 bonds=3 secret=1234"]
        out = summarize(lines)
        self.assertEqual(out["start"]["ms_from_edge"]["screen"], {"n": 20, "p50": 91, "p95": 100, "max": 101})
        self.assertTrue(out["start"]["screen_p95_within_100ms"])
        self.assertFalse(out["stop"]["screen_p95_within_100ms"])
        self.assertEqual(out["stop"]["ms_from_edge"]["confirmed"]["max"], 408)
        self.assertEqual(out["links"]["ready_ms"]["max"], 700)
        self.assertEqual(out["links"]["closures"][0]["nvs"], 89)
        self.assertNotIn("secret", str(out))

    def test_failed_screen_and_missing_report(self):
        events = trace(1)
        out = summarize([events[0], events[1], events[3].replace("ok=1", "ok=0")])
        self.assertFalse(out["start"]["all_stages_present"])
        self.assertFalse(out["start"]["screen_p95_within_100ms"])
        self.assertEqual(out["start"]["ms_from_edge"]["confirmed"]["n"], 0)

    def test_duplicate_malformed_and_restart(self):
        out = summarize(trace(1) + [trace(1)[0], "REC_UI g=7 id=1", "REMOTE_READY"] +
                        trace(1) + ["REC_STATE g=8 id=1 confirmed=3"])
        self.assertEqual(out["start"]["requested"], 2)
        self.assertEqual((out["duplicates"], out["malformed"], out["orphan_requests"]), (1, 1, 1))


if __name__ == "__main__":
    unittest.main()
