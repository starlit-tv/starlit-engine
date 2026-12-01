"""Benchmark reporting regression tests; run with python -B -m unittest discover -s benchmarks."""
import unittest

from reporting import distribution, round_order, summarize, summarize_distribution


class ReportingTest(unittest.TestCase):
    def test_six_rounds_balance_every_order(self):
        names = ["baseline", "previous", "candidate"]
        orders = [round_order(names, index) for index in range(6)]
        self.assertEqual(len(set(orders)), 6)
        for name in names:
            for column in range(3):
                self.assertEqual(sum(row[column] == name for row in orders), 2)
                self.assertEqual(sum(row[column] == name for row in orders[:3]), 1)
        self.assertEqual(round_order(names, 6), orders[0])

    def test_four_rounds_balance_positions_and_carryover(self):
        names = ["baseline", "upstream", "previous", "candidate"]
        orders = [round_order(names, index) for index in range(4)]
        for column in range(4):
            self.assertEqual({row[column] for row in orders}, set(names))
        adjacent = [pair for row in orders for pair in zip(row, row[1:])]
        self.assertEqual(len(set(adjacent)), 12)
        self.assertEqual(round_order(names, 4), orders[0])

    def test_spread_is_robust_to_one_outlier(self):
        self.assertEqual(distribution([1, 2, 2, 3, 100]),
                         {"n": 5, "min": 1, "median": 2, "max": 100, "mad": 1})
        self.assertIsNone(distribution([]))

    def test_failed_trials_are_counted_but_not_averaged(self):
        rows = [
            {"engine": "candidate", "ok": True, "ready_ms": 2,
             "ranges": [{"label": "start", "mib_per_s": 9}]},
            {"engine": "candidate", "ok": True, "ready_ms": 4,
             "ranges": [{"label": "start", "mib_per_s": 11}]},
            {"engine": "candidate", "ok": False, "ready_ms": 100, "ranges": []},
        ]
        result = summarize(rows)["candidate"]
        self.assertEqual((result["successes"], result["trials"]), (2, 3))
        self.assertEqual(result["ready_ms"], 3)
        self.assertEqual(result["start"]["mib_per_s"], 10)
        self.assertEqual(summarize_distribution(rows)["candidate"]["ready_ms"]["max"], 4)


if __name__ == "__main__":
    unittest.main()
