#!/usr/bin/env python3
"""Round trip: records written by the C ring (towerlog_gen) decode to the same fields here.

Usage: tower_log_roundtrip.py TOWERLOG_GEN WORKDIR. Stdlib only; GPL-3.0.
"""
import csv
import os
import subprocess
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
import tower_log  # noqa: E402


class RoundTrip(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.gen, cls.work = sys.argv[1], sys.argv[2]
        cls.dump = os.path.join(cls.work, "ring.bin")
        cls.expected = os.path.join(cls.work, "expected.txt")
        subprocess.run([cls.gen, cls.dump, cls.expected], check=True)
        with open(cls.dump, "rb") as f:
            cls.records = tower_log.read_ring(f.read())
        with open(cls.expected) as f:
            cls.want = [tuple(int(x) for x in line.split()) for line in f if line.strip()]

    def test_every_record_decodes_in_order(self):
        self.assertEqual(len(self.records), len(self.want))
        for rec, w in zip(self.records, self.want):
            seq, rtype, city, unix_s, uptime, khz, cell, snr, level, carrier, busy, hits = w
            self.assertEqual(rec["seq"], seq)
            self.assertEqual((rec["type"], rec["city"], rec["unix"], rec["uptime_s"]), (rtype, city, unix_s, uptime))
            self.assertEqual((rec["khz"], rec["cell_id"], rec["snr_x10"], rec["level_x10"]), (khz, cell, snr, level))
            self.assertEqual((rec["carrier"], rec["busy"], rec["hits"]), (carrier, busy, hits))

    def test_torn_and_blank_are_skipped(self):
        with open(self.dump, "rb") as f:
            data = bytearray(f.read())
        data[5 * 32 + 9] ^= 0x40                # break record 6's CRC
        self.assertEqual(len(tower_log.read_ring(bytes(data))), len(self.want) - 1)
        blank = bytes([0xFF]) * 32
        self.assertIsNone(tower_log.decode_record(blank))

    def test_csv_is_sorted_and_local_time_is_sydney(self):
        out = os.path.join(self.work, "out.csv")
        self.assertEqual(tower_log.main([self.dump, "-o", out]), 0)
        with open(out, newline="") as f:
            rows = list(csv.DictReader(f))
        self.assertEqual(len(rows), len(self.want))
        seqs = [int(r["seq"]) for r in rows]
        self.assertEqual(seqs, sorted(seqs))
        first = rows[0]
        self.assertEqual(first["carrier"], "Optus")       # sample(1) has carrier 1
        self.assertIn("UTC", first["utc_time"])
        self.assertTrue(first["local_time"].endswith(("AEDT", "AEST")) or first["local_time"] == "")

    def test_unknown_zone_falls_back_to_utc(self):
        rec = tower_log.decode_record(bytes(32))
        self.assertIsNone(rec)
        tz = tower_log.zone_for("No/Such_Zone")
        self.assertEqual(tz, tower_log.timezone.utc)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=1)
