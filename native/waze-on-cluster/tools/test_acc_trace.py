#!/usr/bin/env python3
import csv
import io
import json
import tarfile
import tempfile
import unittest
from pathlib import Path

import acc_trace


class AccTraceTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def rows(self):
        rows = []
        for seq, when, setting in [(1, 1000, 40), (2, 1100, 40), (4, 2000, 60), (5, 2100, 60)]:
            rows.append({"v": 1, "seq": seq, "session": "boot-a", "t": when, "mono": when,
                         "source": "guidance", "speed": 20, "age": 10,
                         "raw": {"valueRequestSpeed": setting * 10, "flags": 0x1234}})
        rows.insert(1, {"v": 1, "seq": 9, "session": "other", "t": 1050,
                        "source": "desired1", "event": "subscribed"})
        return rows

    def test_raw_summary_csv_gaps_and_hex(self):
        path = self.root / "acc.jsonl"
        path.write_text("\n".join(json.dumps(row) for row in self.rows()) + "\n{bad\n")
        records, bad = acc_trace.read_records([str(path)])
        self.assertEqual((len(records), bad), (5, 1))
        self.assertEqual(acc_trace.gaps(records), (1, 0))
        out = io.StringIO()
        acc_trace.summary(records, bad, out)
        self.assertIn("400 (0x190)", out.getvalue())
        self.assertIn("subscribed=1", out.getvalue())
        csv_path = self.root / "timeline.csv"
        acc_trace.write_csv(records, csv_path)
        with csv_path.open() as stream:
            data = list(csv.DictReader(stream))
        self.assertEqual(json.loads(data[0]["raw"])["valueRequestSpeed"], 400)

    def test_archive_reads_rotated_before_current(self):
        archive = self.root / "woc-logs.tar.gz"
        with tarfile.open(archive, "w:gz") as tar:
            for name, seq in [("run-waze-on-cluster-acc.jsonl", 2),
                              ("run-waze-on-cluster-acc.jsonl.1", 1)]:
                body = (json.dumps({"v": 1, "seq": seq, "session": "x", "t": seq,
                                    "source": "speed", "raw": seq}) + "\n").encode()
                info = tarfile.TarInfo("saved/" + name)
                info.size = len(body)
                tar.addfile(info, io.BytesIO(body))
        records, bad = acc_trace.read_records([str(archive)])
        self.assertEqual(bad, 0)
        self.assertEqual([r["seq"] for r in records], [1, 2])

    def test_labels_find_scaled_candidate_without_guessing_unlabeled_data(self):
        ranked = acc_trace.rank(self.rows(), [(900, 1200, 40), (1900, 2200, 60)])
        best = next(row for row in ranked if row[1] == "guidance.raw.valueRequestSpeed")
        self.assertLess(best[0], 0.001)
        self.assertEqual(best[5], 2)
        out = io.StringIO()
        acc_trace.print_ranked(self.rows(), [(900, 1200, 40), (1900, 2200, 60)], out, 4)
        self.assertIn("RMSE 0.000", out.getvalue())

    def test_mask_before_pooling_and_no_speed_as_candidate(self):
        labels = [(0, 100, 40), (10000, 10100, 60), (20000, 20100, 50)]
        records = []
        for t, _, speed in labels:
            for extra in (0, 1, 2, 3):
                records.append({"t": t, "source": "desired1", "raw": speed | (extra << 9)})
            records.append({"t": t, "source": "speed", "raw": speed})
        best = acc_trace.rank(records, labels)
        self.assertEqual({r[1] for r in best}, {"desired1.raw"})
        self.assertEqual(best[0][0], 0)

    def test_events_alone_are_not_samples(self):
        out = io.StringIO()
        row = {"v": 1, "seq": 1, "session": "x", "t": 1, "source": "desired2", "event": "error"}
        acc_trace.summary([row], 0, out)
        self.assertIn("0 samples, 1 events", out.getvalue())

    def test_vehicle_speed_correlation_flags_false_candidate(self):
        rows = [{"t": n, "source": "xad", "speed": n * 10, "age": 20,
                 "raw": {"followsCar": n * 20}} for n in range(1, 5)]
        correlation = acc_trace.speed_correlations(rows)[0]
        self.assertEqual(correlation[2], "xad.raw.followsCar")
        self.assertAlmostEqual(correlation[1], 1.0)


if __name__ == "__main__":
    unittest.main()
