# SPDX-License-Identifier: GPL-2.0-or-later
import unittest

from pair import NatProxy, build_parser, needs_net_proxy, validate_args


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
