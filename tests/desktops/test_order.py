"""The order and the timestamps must be checked before interpreting the trial."""

import unittest
import order


class Schedule(unittest.TestCase):
    def rows(self):
        return [
            {"Round": turn, "Position": position, "File": name, "Activation": 200, "Total": 1000}
            for turn, group in enumerate(order.orders(), 1)
            for position, name in enumerate(group, 1)
        ]

    def test_every_position_once_per_file(self):
        rows = self.rows()
        order.validate(rows)
        self.assertEqual(len(rows), 49)
        for offset in range(7):
            self.assertCountEqual([row["File"] for row in rows[offset::7]], order.FILES)

    def test_incomplete_or_mislabeled_round(self):
        rows = self.rows()
        with self.assertRaises(ValueError):
            order.validate(rows[1:])
        rows[3]["File"] = rows[4]["File"]
        with self.assertRaises(ValueError):
            order.validate(rows)

    def test_inconsistent_timestamps(self):
        rows = self.rows()
        rows[0]["Activation"] = 1001
        with self.assertRaises(ValueError):
            order.validate(rows)
