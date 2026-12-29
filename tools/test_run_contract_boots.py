#!/usr/bin/env python3
"""tools/run_contract_boots.py on made-up output: a run that breaks off, a row without an answer and
a bad exit code are found."""
import unittest

import run_contract_boots as boots

FILE = "# a comment\nname\tdirection\tvm\nA\tlua->c\tsim\nB\tlua->c\tuser\nB\tlua->c\tuser\n"
HEAD = "# contract run (boot=game) — name\tvm\tverdict\tdetail\n"
GOOD = HEAD + "A\tsim\tpass\t\nB\tuser\tpass\t\nB\tuser\tskipped\t\n" \
    "# 2 pass, 1 skipped, 0 not-in-this-boot, 0 failing\n"


class Judge(unittest.TestCase):
    rows = boots.rows_of(FILE)

    def wrong(self, output, code=0):
        return boots.judge("run", self.rows, code, output)[0]

    def test_good(self):
        self.assertEqual(self.wrong("a line of the log\n" + GOOD), [])

    def test_breaks_off(self):
        self.assertEqual(len(self.wrong("")), 1)
        self.assertEqual(len(self.wrong(HEAD + "A\tsim\tpass\t\n", code=2)), 1)

    def test_two_sums(self):
        self.assertEqual(len(self.wrong(GOOD + GOOD)), 1)

    def test_row_without_answer(self):
        self.assertEqual(self.wrong(GOOD.replace("B\tuser\tpass\t\n", "", 1)),
                         ["run: no answer for B (user)"])
        self.assertEqual(self.wrong(GOOD.replace("A\tsim", "C\tsim")),
                         ["run: no answer for A (sim)", "run: an answer for C (sim), which is in no row"])

    def test_failing_row(self):
        self.assertEqual(self.wrong(GOOD.replace("A\tsim\tpass", "A\tsim\twrong-owner"), code=1),
                         ["run: A (sim): wrong-owner"])

    def test_bad_end(self):
        self.assertEqual(len(self.wrong(GOOD, code=139)), 1)

    def test_not_seen(self):
        files = {"f": self.rows}
        here = boots.judge("run", self.rows, 0, GOOD)[1]
        away = boots.judge("run", self.rows, 0, GOOD.replace("A\tsim\tpass", "A\tsim\tnot-in-this-boot"))[1]
        self.assertEqual(boots.not_seen(files, [("f", away)]), ["f: no run could look at A (sim)"])
        self.assertEqual(boots.not_seen(files, [("f", away), ("f", here)]), [])


if __name__ == "__main__":
    unittest.main()
