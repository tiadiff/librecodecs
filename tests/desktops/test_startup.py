"""A diagnostic trace annotates the player's result; it cannot replace missing or slow trials."""

import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock

import startup


class Startup(unittest.TestCase):
    def setUp(self):
        self.files = ["tone.mp3", "prores.mov"]
        self.table = {"store tone.mp3": [900, 1000, 950], "store prores.mov": [2103, 1406, 6263]}
        self.rows = []
        for file in self.files:
            for attempt, total in enumerate(self.table["store " + file], 1):
                self.rows.append(dict(File=file, Trial=attempt, CallAt=2, ReturnAt=300, MeterAt=310,
                                      Total=total, EndAt=total, Polls=80, MeterErrors=0, HResult=0))

    def check(self):
        startup.validate(self.rows, self.files, self.table)

    def test_keep_tail_and_rounded_time(self):
        self.rows[-1]["EndAt"] -= 1
        self.check()
        self.rows[-1]["Total"] = 1406
        with self.assertRaises(ValueError):
            self.check()

    def test_missing_and_swapped_launches(self):
        self.rows[0], self.rows[1] = self.rows[1], self.rows[0]
        with self.assertRaises(ValueError):
            self.check()
        self.rows.pop()
        with self.assertRaises(ValueError):
            self.check()

    def test_boundaries(self):
        for key, value in (("CallAt", 350), ("ReturnAt", -1), ("MeterAt", 901), ("HResult", -1), ("Polls", 0)):
            with self.subTest(key=key):
                old = self.rows[0][key]
                self.rows[0][key] = value
                with self.assertRaises(ValueError):
                    self.check()
                self.rows[0][key] = old

    def test_native_silence_and_refusal_stay_negative(self):
        self.table["store tone.mp3"][:2] = [-1, -2]
        self.rows[0].update(Total=-1, EndAt=15002)
        self.rows[1].update(Total=-2, CallAt=-1, ReturnAt=10, MeterAt=-1, EndAt=10, HResult=-1)
        self.check()
        self.rows[0]["EndAt"] = 14999
        with self.assertRaises(ValueError):
            self.check()

    def test_invalid_log_still_reports_failure(self):
        with TemporaryDirectory() as folder:
            run = Mock(results=Path(folder))
            output = "\n".join("TRACE " + json.dumps(row) for row in self.rows[:-1])
            startup.record(run, "with", self.files, self.table, output)
            self.assertFalse(run.check.call_args.args[0])
            saved = json.loads((run.results / "startup-with.json").read_text("utf-8"))
            self.assertEqual(saved, self.rows[:-1])

    def test_no_early_success_on_latched_peak_or_missing_packets(self):
        row = self.rows[0]
        row["AlignmentMs"] = 0.001
        w = dict(Error=None, Errors=0, PrePolls=12, PreActive=0, MeterMs=900, TimestampErrors=0, ToneMs=885, ToneSpanMs=20)
        row["Witness"] = w
        self.assertTrue(startup.calibrated(row))
        for key, value in (("PreActive", 1), ("PrePolls", 0), ("MeterMs", -1), ("ToneSpanMs", 19.9),
                           ("ToneMs", -1), ("TimestampErrors", 1), ("Errors", 1)):
            with self.subTest(key=key):
                row["Witness"] = {**w, key: value}
                self.assertFalse(startup.calibrated(row))
        row["Witness"] = w
        row["Total"] = -1
        self.assertFalse(startup.calibrated(row))

    def test_three_calibrated_mp3s_required_without_changing_the_recorded_times(self):
        rows = self.rows[:3]
        for row in rows:
            row["AlignmentMs"] = 0.001
            row["Witness"] = dict(Error=None, Errors=0, Rate=48000, PrePolls=11, PreActive=0,
                                  MeterMs=900, TimestampErrors=0, ToneMs=890, ToneSpanMs=50)
        original = [row["Total"] for row in rows]
        run = Mock()
        startup.verify_witness(run, "without", rows, "QUIET True\n")
        self.assertTrue(all(call.args[0] for call in run.check.call_args_list))
        rows[1]["Witness"]["PreActive"] = 3
        startup.verify_witness(run, "without", rows, "QUIET True\n")
        self.assertFalse(run.check.call_args.args[0])
        self.assertEqual(original, [row["Total"] for row in rows])

    def test_a_spurious_peak_on_a_video_invalidates_the_candidate_witness(self):
        for row in self.rows:
            row["AlignmentMs"] = 0.0005
            row["Witness"] = dict(Error=None, Errors=0, Rate=48000, PrePolls=12, PreActive=0,
                                  MeterMs=900, TimestampErrors=0, ToneMs=880, ToneSpanMs=50)
        self.rows[4]["Witness"]["ToneSpanMs"] = 0
        run = Mock()
        startup.verify_witness(run, "with", self.rows, "QUIET True\n")
        self.assertEqual([call.args[0] for call in run.check.call_args_list], [True, True, True, False])
