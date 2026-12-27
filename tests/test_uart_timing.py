"""Tests for tools/uart_timing.py on generated captures with known answers.

Run: python -I tests/test_uart_timing.py   (CTest runs it as "uart_timing")
"""

import os
import re
import subprocess
import sys
import tempfile
import unittest

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), os.pardir, "tools", "uart_timing.py")
BIT = 26 / 3e6  # the FT232R's 115,385 baud, the tool's default
HEADER = "Time[s], Channel 0, Channel 8"


def crc16(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def frame(kind, seq, payload=b"RS485 test payload 0123456789", bad_crc=False):
    body = kind.encode() + b"%08X" % seq + payload
    crc = crc16(body) ^ (1 if bad_crc else 0)
    return b"\x02" + body + b"%04X" % crc + b"\x03"


def edges(data, start, bit=BIT, gaps=None, bit_after=None, skew=0.0, bad_stop=()):
    """(time, level) edges of 8N1 bytes from `start`.
    gaps: byte index -> idle seconds after that byte.
    bit_after: (index, bit) - bytes from that index on use the second bit time.
    skew: seconds added to every rising edge (threshold skew).
    bad_stop: byte indexes sent with a low stop bit (framing error)."""
    gaps = gaps or {}
    out, level, t = [], 1, start
    for i, value in enumerate(data):
        b_t = bit_after[1] if bit_after and i >= bit_after[0] else bit
        bits = [0] + [(value >> k) & 1 for k in range(8)] + [0 if i in bad_stop else 1]
        for k, b in enumerate(bits):
            if b != level:
                out.append((t + k * b_t + (skew if b else 0.0), b))
                level = b
        if level == 0:  # a low stop bit: return to idle so the next start is seen
            out.append((t + 10 * b_t + skew, 1))
            level = 1
            t += b_t
        t += 10 * b_t + gaps.get(i, 0.0)
    return out


def write_csv(path, ch0, ch8, first=-0.001, fmt="%.7f", quantum=None):
    events = sorted([(t, 0, v) for t, v in ch0] + [(t, 1, v) for t, v in ch8])
    state = [1, 1]
    rows = [(first, 1, 1)]
    for t, c, v in events:
        if quantum:
            t = round(t / quantum) * quantum
        state[c] = v
        rows.append((t, state[0], state[1]))
    with open(path, "w") as fh:
        fh.write(HEADER + "\n")
        fh.writelines((fmt + ", %d, %d\n") % r for r in rows)


class Tool(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def path(self, name):
        return os.path.join(self.dir.name, name)

    def run_tool(self, csv_name, *args):
        proc = subprocess.run(
            [sys.executable, "-I", TOOL, self.path(csv_name), *args],
            capture_output=True,
            text=True,
            timeout=60,
        )
        return proc.returncode, proc.stdout, proc.stderr

    def write_log(self, name, *runs):
        """A main log with one 'main instance on' header per run; each run is a
        list of (sequence, round trip ms)."""
        with open(self.path(name), "w") as fh:
            for run in runs:
                fh.write("2026-01-01 00:00:00.000 INFO  main instance on COM1 at 115200 baud\n")
                for seq, ms in run:
                    fh.write(f"2026-01-01 00:00:00.100 INFO  #{seq}: to wire 1.000 ms "
                             f"(OS to wire 1.000 ms), round trip {ms:.3f} ms\n")
        return self.path(name)

    def exchange_lines(self, out):
        return re.findall(r"#(\d+): turnaround ([0-9.]+) ms  wire span ([0-9.]+) ms", out)

    def test_clean_exchange(self):
        req, rep = frame("Q", 1), frame("R", 1)
        write_csv(self.path("c.csv"), edges(req, 0.0), edges(rep, 0.010))
        rc, out, err = self.run_tool("c.csv")
        self.assertEqual(rc, 0, err)
        (seq, turn, span), = self.exchange_lines(out)
        bits = 10 * len(req)
        self.assertEqual(seq, "1")
        self.assertAlmostEqual(float(turn), (0.010 - bits * BIT) * 1e3, delta=0.0002)
        self.assertAlmostEqual(float(span), (0.010 + 10 * len(rep) * BIT) * 1e3, delta=0.0002)
        # The bit rate is fitted from the edges, not assumed.
        rate = int(re.search(r"Q #1 .* bit +(\d+) baud", out).group(1))
        self.assertLess(abs(rate - 1 / BIT), 15)
        self.assertNotIn("PROBLEMS", out)
        lo, hi = map(float, re.search(r"Q #1 .* stop\+idle ([0-9.]+)-([0-9.]+) us", out).groups())
        self.assertGreater(lo, BIT * 1e6 - 0.2)
        self.assertLess(hi, BIT * 1e6 + 0.2)
        self.assertIn("timestamps to 0.1 us", out)

    def test_measures_another_rate(self):
        bit = BIT * 1.01  # 1% slow: within sampling tolerance, rate must be measured
        req, rep = frame("Q", 1), frame("R", 1)
        write_csv(self.path("s.csv"), edges(req, 0.0, bit), edges(rep, 0.010, bit))
        rc, out, err = self.run_tool("s.csv")
        self.assertEqual(rc, 0, err)
        rate = int(re.search(r"R #1 .* bit +(\d+) baud", out).group(1))
        self.assertLess(abs(rate - 1 / bit), 15)
        span = float(re.search(r"R #1 .* span ([0-9.]+) ms", out).group(1))
        self.assertAlmostEqual(span, 10 * len(rep) * bit * 1e3, delta=0.0002)

    def test_gap_between_bytes(self):
        req = frame("Q", 1)
        write_csv(self.path("g.csv"), edges(req, 0.0, gaps={20: 50e-6}), edges(frame("R", 1), 0.010))
        rc, out, err = self.run_tool("g.csv")
        self.assertEqual(rc, 0, err)
        gap = float(re.search(r"Q #1 .* max gap \+([0-9.]+) us", out).group(1))
        self.assertAlmostEqual(gap, 50.0, delta=0.2)

    def test_glitch_beside_real_edge(self):
        req = frame("Q", 1)
        ch0 = edges(req, 0.0)
        last = ch0[-1][0]  # ETX's stop-bit edge
        ch0 += [(last + 0.2 * BIT, 0), (last + 0.2 * BIT + 2e-7, 1)]
        write_csv(self.path("gl.csv"), ch0, edges(frame("R", 1), 0.010))
        rc, out, err = self.run_tool("gl.csv")
        self.assertIn("glitches removed 1", out)
        span = float(re.search(r"Q #1 .* span ([0-9.]+) ms", out).group(1))
        self.assertAlmostEqual(span, 10 * len(req) * BIT * 1e3, delta=0.0002)
        self.assertIn("PROBLEMS: 1 glitches removed", out)
        self.assertEqual(self.exchange_lines(out), [])  # flagged frames are not timed

    def test_glitch_at_frame_start(self):
        # Contact bounce on the STX start edge moves the first falling edge.
        ch0 = edges(frame("Q", 1), 0.0)
        ch0[1:1] = [(0.03 * BIT, 1), (0.20 * BIT, 0)]
        write_csv(self.path("gs.csv"), ch0, edges(frame("R", 1), 0.010))
        rc, out, _ = self.run_tool("gs.csv")
        self.assertIn("Q #1", out)
        self.assertIn("PROBLEMS: 1 glitches removed", out)
        self.assertEqual(self.exchange_lines(out), [])

    def test_rate_change_within_frame(self):
        payload = bytes(range(0x20, 0x7F)) * 3  # 285 bytes, 300 with overhead
        req = frame("Q", 1, payload)
        fast = BIT / 1.005
        write_csv(self.path("r.csv"), edges(req, 0.0, bit_after=(150, fast)),
                  edges(frame("R", 1), 0.050))
        rc, out, err = self.run_tool("r.csv")
        self.assertEqual(rc, 0, err)
        k, before, after = map(int, re.search(r"Q #1 .* two-line @byte (\d+): (\d+)->(\d+)", out).groups())
        self.assertLessEqual(abs(k - 150), 2)
        self.assertLess(abs(before - 1 / BIT), 20)
        self.assertLess(abs(after - 1 / fast), 20)
        h1, h2 = map(int, re.search(r"Q #1 .* pitch halves (\d+)/(\d+)", out).groups())
        self.assertLess(abs(h1 - 1 / BIT), 20)
        self.assertLess(abs(h2 - 1 / fast), 20)
        # A steady frame shows no change of note.
        _, b2, a2 = map(int, re.search(r"R #1 .* two-line @byte (\d+): (\d+)->(\d+)", out).groups())
        self.assertLess(abs(a2 - b2), 20)

    def test_threshold_skew_cancels(self):
        req, rep = frame("Q", 1), frame("R", 1)
        skew = 0.3e-6  # rising edges late, as a slow threshold makes them
        write_csv(self.path("k.csv"), edges(req, 0.0, skew=skew), edges(rep, 0.010, skew=skew))
        rc, out, err = self.run_tool("k.csv")
        self.assertEqual(rc, 0, err)
        rate = int(re.search(r"Q #1 .* bit +(\d+) baud", out).group(1))
        self.assertLess(abs(rate - 1 / BIT), 15)
        high, low = map(float, re.search(r"single-bit pulses: high ([0-9.]+) us, low ([0-9.]+) us", out).groups())
        self.assertAlmostEqual(low - high, 2 * skew * 1e6, delta=0.1)
        (_, turn, span), = self.exchange_lines(out)
        self.assertAlmostEqual(float(turn), (0.010 - 10 * len(req) * BIT) * 1e3, delta=0.001)

    def test_framing_error(self):
        write_csv(self.path("f.csv"), edges(frame("Q", 1), 0.0, bad_stop={20}),
                  edges(frame("R", 1), 0.010))
        rc, out, _ = self.run_tool("f.csv")
        self.assertIn("PROBLEMS: 1 framing errors", out)
        self.assertEqual(self.exchange_lines(out), [])

    def test_reports_export_precision(self):
        # 24 MS/s written to 9 decimals: the tool reports what the export
        # writes and says the sample period may be coarser.
        write_csv(self.path("q.csv"), edges(frame("Q", 1), 0.0), edges(frame("R", 1), 0.010),
                  fmt="%.9f", quantum=1 / 24e6)
        rc, out, err = self.run_tool("q.csv")
        self.assertEqual(rc, 0, err)
        self.assertIn("timestamps to 0.001 us; resolution is that or the analyser's sample period", out)

    def test_bad_crc_is_flagged(self):
        write_csv(
            self.path("b.csv"),
            edges(frame("Q", 1, bad_crc=True), 0.0) + edges(frame("Q", 2), 0.1),
            edges(frame("R", 1), 0.010) + edges(frame("R", 2), 0.110),
        )
        rc, out, err = self.run_tool("b.csv")
        self.assertEqual(rc, 0, err)
        self.assertIn("CRC mismatch", out)
        self.assertEqual([s for s, _, _ in self.exchange_lines(out)], ["2"])
        self.assertIn("reply #1 at 10.0000 ms: not paired", out)

    def test_lost_reply_does_not_borrow_the_next(self):
        # Two runs in one capture, both starting at #1; the first reply is lost.
        write_csv(
            self.path("l.csv"),
            edges(frame("Q", 1), 0.0) + edges(frame("Q", 1), 1.0),
            edges(frame("R", 1), 1.010),
        )
        rc, out, err = self.run_tool("l.csv")
        self.assertEqual(rc, 0, err)
        self.assertIn("#1 at 0.0000 ms: no complete, good reply", out)
        (seq, turn, _), = self.exchange_lines(out)
        self.assertLess(float(turn), 10.0)

    def test_echo_on_request_channel(self):
        rep = edges(frame("R", 1), 0.010)
        write_csv(self.path("e.csv"), edges(frame("Q", 1), 0.0) + rep, rep)
        rc, out, err = self.run_tool("e.csv")
        self.assertEqual(rc, 0, err)
        self.assertEqual(len(self.exchange_lines(out)), 1)
        self.assertNotIn("swapped", out)

    def test_swapped_channels(self):
        write_csv(self.path("w.csv"), edges(frame("R", 1), 0.010), edges(frame("Q", 1), 0.0))
        rc, out, _ = self.run_tool("w.csv")
        self.assertEqual(rc, 1)
        self.assertIn("are the channels swapped?", out)

    def test_capture_cut_mid_frame(self):
        write_csv(self.path("cut.csv"), edges(frame("Q", 1)[:12], 0.0), [])
        rc, out, _ = self.run_tool("cut.csv")
        self.assertEqual(rc, 1)
        self.assertIn("frame open at end yes", out)

    def test_log_overhead_and_runs(self):
        req, rep = frame("Q", 1), frame("R", 1)
        write_csv(self.path("o.csv"), edges(req, 0.0), edges(rep, 0.010))
        span_ms = (0.010 + 10 * len(rep) * BIT) * 1e3
        head = "2026-01-01 00:00:00.000 INFO  main instance on COM1 at 115200 baud\n"
        line = "2026-01-01 00:00:00.100 INFO  #1: to wire 1.000 ms (OS to wire 1.000 ms), round trip %.3f ms\n"
        with open(self.path("one.log"), "w") as fh:
            fh.write(head + line % (span_ms + 0.5))
        rc, out, err = self.run_tool("o.csv", "--log", self.path("one.log"))
        self.assertEqual(rc, 0, err)
        over = float(re.search(r"#1: .* overhead ([0-9.]+) ms", out).group(1))
        self.assertAlmostEqual(over, 0.5, delta=0.002)

        with open(self.path("three.log"), "w") as fh:
            fh.write(head + line % 99.0 + head + head + line % (span_ms + 0.25))
        rc, _, err = self.run_tool("o.csv", "--log", self.path("three.log"))
        self.assertEqual(rc, 1)
        self.assertIn("holds 3 runs", err)
        rc, _, err = self.run_tool("o.csv", "--log", self.path("three.log"), "--run", "2")
        self.assertEqual(rc, 1)
        self.assertIn("run 2 has no round trips", err)
        rc, out, err = self.run_tool("o.csv", "--log", self.path("three.log"), "--run", "-1")
        self.assertEqual(rc, 0, err)
        over = float(re.search(r"#1: .* overhead ([0-9.]+) ms", out).group(1))
        self.assertAlmostEqual(over, 0.25, delta=0.002)

    def test_log_checks(self):
        write_csv(self.path("o.csv"), edges(frame("Q", 1), 0.0), edges(frame("R", 1), 0.010))
        rc, out, err = self.run_tool("o.csv", "--log", self.write_log("m.log", [(1, 30.0), (2, 30.0)]))
        self.assertEqual(rc, 0, err)
        self.assertIn("in the log but not the capture: [2]", out)
        rc, out, err = self.run_tool("o.csv", "--log", self.write_log("n.log", [(1, 1.0)]))
        self.assertIn("WARNING: negative", out)
        rc, _, err = self.run_tool("o.csv", "--log", self.write_log("d.log", [(1, 30.0), (1, 31.0)]))
        self.assertEqual(rc, 1)
        self.assertIn("#1 appears twice in one run", err)
        rc, _, err = self.run_tool("o.csv", "--log", self.path("missing.log"))
        self.assertEqual(rc, 1)
        self.assertIn("cannot open", err)

    def test_two_runs_in_capture_give_no_overhead(self):
        write_csv(
            self.path("t.csv"),
            edges(frame("Q", 1), 0.0) + edges(frame("Q", 1), 1.0),
            edges(frame("R", 1), 0.010) + edges(frame("R", 1), 1.010),
        )
        log = self.write_log("t.log", [(1, 30.0)], [(1, 11.0)])
        rc, out, err = self.run_tool("t.csv", "--log", log, "--run", "-1")
        self.assertEqual(rc, 0, err)
        self.assertEqual(len(self.exchange_lines(out)), 2)
        self.assertIn("sequence goes back in the capture (#1 after #1)", out)
        self.assertNotIn("logged", out)
        self.assertNotIn("overhead ms:", out)

    def test_capture_spanning_two_runs_gives_no_overhead(self):
        # The end of one run (#50) and the start of the next (#1): nothing repeats.
        write_csv(
            self.path("s2.csv"),
            edges(frame("Q", 50), 0.0) + edges(frame("Q", 1), 1.0),
            edges(frame("R", 50), 0.010) + edges(frame("R", 1), 1.010),
        )
        rc, out, err = self.run_tool("s2.csv", "--log", self.write_log("s2.log", [(1, 30.0), (50, 30.0)]))
        self.assertEqual(rc, 0, err)
        self.assertIn("sequence goes back in the capture (#1 after #50)", out)
        self.assertNotIn("logged", out)

    def test_corrupt_request_does_not_hide_overhead(self):
        # #2's sequence digits are damaged to #7 (so its CRC fails): the good
        # frames #1 and #3 are in order, so overhead is still worked out.
        damaged = frame("Q", 2).replace(b"00000002", b"00000007")
        write_csv(
            self.path("cd.csv"),
            edges(frame("Q", 1), 0.0) + edges(damaged, 0.1) + edges(frame("Q", 3), 0.2),
            edges(frame("R", 1), 0.010) + edges(frame("R", 3), 0.210),
        )
        log = self.write_log("cd.log", [(1, 30.0), (2, 30.0), (3, 30.0)])
        rc, out, err = self.run_tool("cd.csv", "--log", log)
        self.assertEqual(rc, 0, err)
        self.assertIn("CRC mismatch", out)
        self.assertNotIn("goes back", out)
        self.assertEqual(out.count("logged 30.000 ms"), 2)

    def test_bad_input(self):
        open(self.path("empty.csv"), "w").close()
        rc, _, err = self.run_tool("empty.csv")
        self.assertEqual(rc, 1)
        self.assertIn("empty file", err)
        write_csv(self.path("ok.csv"), edges(frame("Q", 1), 0.0), edges(frame("R", 1), 0.010))
        rc, _, _ = self.run_tool("ok.csv", "--baud", "0")
        self.assertEqual(rc, 2)
        rc, _, err = self.run_tool("nothere.csv")
        self.assertEqual(rc, 1)
        self.assertIn("cannot open", err)
        rc, _, err = self.run_tool("ok.csv", "--reply", "Channel 9")
        self.assertEqual(rc, 1)
        self.assertIn("no column 'Channel 9'", err)


if __name__ == "__main__":
    unittest.main()
