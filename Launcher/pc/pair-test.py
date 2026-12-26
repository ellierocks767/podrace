# SPDX-License-Identifier: GPL-2.0-or-later
import contextlib
import io
import os
import unittest
from unittest.mock import patch

from pair import NatProxy, build_parser, needs_net_proxy, validate_args


class FastPairTests(unittest.TestCase):
    @patch.dict(os.environ, clear=True)
    def test_fast_is_opt_in_and_keeps_the_full_tour(self):
        parser = build_parser()
        base = ["game.exe", "build", "--tour", "--synctest", "8"]
        normal = validate_args(parser, parser.parse_args(base))
        fast = validate_args(parser, parser.parse_args(base + ["--fast"]))
        self.assertFalse(normal.fast)
        self.assertTrue(fast.fast)
        self.assertEqual(vars(normal) | {"fast": True}, vars(fast))

    @patch.dict(os.environ, clear=True)
    def test_timing_tests_stay_paced(self):
        parser = build_parser()
        for flags in ("--latency 10", "--loss 1", "--jitter 5", "--timeout-test", "--blackout-secs 2",
                      "--soak 0", "--shots 300", "--fullscreen", "--lose-device 900", "--gait",
                      "--seat 0 --relay-listen localhost:4200"):
            with self.subTest(flags=flags), contextlib.redirect_stderr(io.StringIO()) as errors:
                args = parser.parse_args(["game.exe", "build", "--fast", *flags.split()])
                with self.assertRaises(SystemExit):
                    validate_args(parser, args)
                self.assertIn("--fast requires", errors.getvalue())


class ProxyTests(unittest.TestCase):
    def test_delay(self):
        parser = build_parser()
        args = validate_args(parser, parser.parse_args(["game.exe", "build"]))
        self.assertFalse(needs_net_proxy(args))
        args = validate_args(parser, parser.parse_args(["game.exe", "build", "--latency", "53.5"]))
        self.assertTrue(needs_net_proxy(args))
        self.assertEqual(NatProxy.sample_delay(args.latency / 1000, 0, None), 0.0535)

    def test_jitter(self):
        def samples(seed, seat):
            rng = NatProxy.make_jitter_rng(seed, seat)
            return [NatProxy.sample_delay(0.005, 0.010, rng) for _ in range(64)]

        delays = samples(171, 0)
        self.assertEqual(delays, samples(171, 0))
        self.assertNotEqual(delays, samples(171, 1))
        self.assertNotEqual(delays, samples(172, 0))
        self.assertEqual(min(delays), 0)
        self.assertLessEqual(max(delays), 0.015)


if __name__ == "__main__":
    unittest.main()
