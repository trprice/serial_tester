"""Decode a logic-analyser transitions CSV as UART 8N1 and time serial_tester frames.

Input: a CSV with a header row, time in seconds in the first column and one
column of 0/1 levels per channel, one row per change (KingstVIS "export data").
The request and reply channels are picked by header name. The file ends at the
last edge, so the capture's true end is unknown.

Frames: STX, type 'Q' or 'R', 8 upper-case hex digits of sequence, payload,
4 upper-case hex digits of CRC-16/CCITT-FALSE over everything between STX and
the CRC, ETX.

Measurements:
  bit    UART bit time, fitted from falling edges inside each byte against that
         byte's own start edge: no idle, and threshold skew cancels.
  pitch  byte start-to-start time / 10: includes any idle between bytes.
  gap    idle after a byte: next start minus (start + 10 bits).
  span   first falling edge to the end of ETX's stop bit.
  two-line fit: the best single change of pitch within a frame, with the rms
         residual before and after. Small changes are noise: compare with the
         same figures on a channel whose rate is known to be steady.

Usage:
  python -I tools/uart_timing.py capture.csv [--request "Channel 0"] [--reply "Channel 8"]
         [--baud 115384.6] [--glitch 0.25] [--log main.log [--run N]]
"""

import argparse
import bisect
import csv
import heapq
import math
import re
import sys

STX, ETX = 0x02, 0x03
OVERHEAD = 15  # STX + type + 8 hex + 4 hex + ETX
MIN_FIT_BYTES = 40  # fewer bytes than this: no half or two-line rates
HEX = re.compile(rb"[0-9A-F]+")  # what the driver's parser accepts


def crc16_ccitt_false(data):
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def parse_hex(raw):
    return int(raw, 16) if HEX.fullmatch(raw) else None


# ---------------------------------------------------------------- input


def open_or_exit(path, **kwargs):
    try:
        return open(path, **kwargs)
    except OSError as error:
        sys.exit(f"cannot open {path}: {error.strerror}")


def load(path, names):
    with open_or_exit(path, newline="") as fh:
        reader = csv.reader(fh)
        try:
            header = [h.strip() for h in next(reader)]
        except StopIteration:
            sys.exit(f"{path}: empty file")
        cols = []
        for name in names:
            if name not in header:
                sys.exit(f"no column '{name}' in {path}; columns are {header}")
            cols.append(header.index(name))
        times, levels = [], [[] for _ in names]
        decimals = 0
        for lineno, row in enumerate(reader, start=2):
            if not row or not row[0].strip():
                continue
            try:
                text = row[0].strip()
                t = float(text)
                if "." in text and "e" not in text.lower():
                    decimals = max(decimals, len(text.split(".")[1]))
                vals = [int(row[c]) for c in cols]
            except (ValueError, IndexError):
                sys.exit(f"{path}:{lineno}: cannot read row {row}")
            if times and t < times[-1]:
                sys.exit(f"{path}:{lineno}: time goes backwards")
            if any(v not in (0, 1) for v in vals):
                sys.exit(f"{path}:{lineno}: level is not 0 or 1")
            times.append(t)
            for lv, v in zip(levels, vals):
                lv.append(v)
    if not times:
        sys.exit(f"{path}: no data rows")
    return times, levels, 10.0**-decimals if decimals else 0.0


class Line:
    """One channel as an initial level plus a list of edges, glitches removed."""

    def __init__(self, times, levels, glitch):
        self.t_end = times[-1]
        self.init = levels[0]
        ts, lv = [], []
        prev = levels[0]
        for t, v in zip(times[1:], levels[1:]):
            if v != prev:
                ts.append(t)
                lv.append(v)
                prev = v
        self.raw_pulses = [ts[k + 1] - ts[k] for k in range(len(ts) - 1)]
        # Drop pulses shorter than `glitch` seconds, shortest first, so a real
        # edge next to a glitch survives: both edges of the short pulse go and
        # the line keeps the level around it. Their times are kept to flag frames.
        # A heap of pulses over a linked list of edges: O(n log n).
        self.glitches = []
        n = len(ts)
        nxt = list(range(1, n + 1))  # n means none
        prv = list(range(-1, n - 1))
        alive = [True] * n
        heap = [(ts[k + 1] - ts[k], k, k + 1) for k in range(n - 1) if ts[k + 1] - ts[k] < glitch]
        heapq.heapify(heap)
        while heap:
            width, a, b = heapq.heappop(heap)
            if not (alive[a] and alive[b] and nxt[a] == b):
                continue  # stale: one of its edges has gone
            self.glitches.append((ts[a], ts[b]))
            alive[a] = alive[b] = False
            before, after = prv[a], nxt[b]
            if before >= 0:
                nxt[before] = after
            if after < n:
                prv[after] = before
            if before >= 0 and after < n and ts[after] - ts[before] < glitch:
                heapq.heappush(heap, (ts[after] - ts[before], before, after))
        self.ts = [t for t, keep in zip(ts, alive) if keep]
        self.lv = [v for v, keep in zip(lv, alive) if keep]

    def level(self, t):
        i = bisect.bisect_right(self.ts, t)
        return self.lv[i - 1] if i else self.init

    def pulses(self):
        """(width, level) of every complete pulse after glitch removal."""
        return [(self.ts[k + 1] - self.ts[k], self.lv[k]) for k in range(len(self.ts) - 1)]


# ---------------------------------------------------------------- UART


def decode(line, bit):
    """Bytes as dicts: start, value, framing_ok, rise (start of the stop bit or
    None), falls. Also counts false starts and says if the last byte was cut."""
    out, false_starts, cut = [], 0, False
    ts, lv = line.ts, line.lv
    i = 0
    while i < len(ts):
        if lv[i] != 0:
            i += 1
            continue
        start = ts[i]
        if line.level(start + 0.5 * bit) != 0:
            false_starts += 1  # not a start bit
            i += 1
            continue
        # The edge that starts the stop bit: the first rising edge within half a
        # bit of bit 9. It exists only when bit 7 is 0.
        rise = None
        for k in range(bisect.bisect_left(ts, start + 8.5 * bit), bisect.bisect_right(ts, start + 9.5 * bit)):
            if lv[k] == 1:
                rise = ts[k]
                break
        if start + 9.5 * bit > line.t_end:
            # Keep the byte only if its stop bit's rising edge is the last edge
            # seen, so the line stays high. Otherwise the capture cut it.
            if rise is None or rise != ts[-1]:
                cut = True
                break
        value = 0
        for b in range(8):
            value |= line.level(start + (1.5 + b) * bit) << b
        framing_ok = line.level(start + 9.5 * bit) == 1
        # Falling edges inside the byte, as (bits after the start edge, seconds
        # after it). Same polarity as the start edge, so threshold skew cancels.
        falls = []
        for k in range(bisect.bisect_right(ts, start), bisect.bisect_left(ts, start + 9.5 * bit)):
            if lv[k] == 0:
                d = ts[k] - start
                falls.append((round(d / bit), d))
        out.append(dict(start=start, value=value, framing_ok=framing_ok, rise=rise, falls=falls))
        # Next start bit: the first falling edge after the middle of the stop bit.
        i = bisect.bisect_right(ts, start + 9.5 * bit)
    return out, false_starts, cut


def split_frames(stream):
    """Frames (lists of bytes) between STX and ETX; counts what fell outside."""
    frames, cur, outside, aborted = [], None, 0, 0
    for b in stream:
        if b["value"] == STX:
            if cur is not None:
                aborted += 1  # a new STX before ETX: drop the partial frame
            cur = [b]
        elif cur is not None:
            cur.append(b)
            if b["value"] == ETX:
                frames.append(cur)
                cur = None
        else:
            outside += 1
    return frames, outside, aborted, cur is not None


# ---------------------------------------------------------------- fitting


def lsq(xs, ys):
    n = len(xs)
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    slope = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx
    resid = [y - my - slope * (x - mx) for x, y in zip(xs, ys)]
    return slope, resid


def two_line(xs, ys):
    """Best single break for a two-line fit, each part >= 10% of the points.
    Prefix sums make each candidate O(1). Returns (k, slope1, slope2, sse)."""
    n = len(xs)
    y0 = ys[0]
    ys = [y - y0 for y in ys]  # keep the sums small
    px, py, pxx, pxy, pyy = [0.0], [0.0], [0.0], [0.0], [0.0]
    for x, y in zip(xs, ys):
        px.append(px[-1] + x)
        py.append(py[-1] + y)
        pxx.append(pxx[-1] + x * x)
        pxy.append(pxy[-1] + x * y)
        pyy.append(pyy[-1] + y * y)

    def fit(a, b):  # points a..b-1
        m = b - a
        sx, sy = px[b] - px[a], py[b] - py[a]
        sxx = pxx[b] - pxx[a] - sx * sx / m
        sxy = pxy[b] - pxy[a] - sx * sy / m
        syy = pyy[b] - pyy[a] - sy * sy / m
        slope = sxy / sxx
        return slope, max(syy - slope * sxy, 0.0)

    lo = max(5, n // 10)
    best = None
    for k in range(lo, n - lo):
        s1, e1 = fit(0, k + 1)
        s2, e2 = fit(k, n)
        if best is None or e1 + e2 < best[3]:
            best = (k, s1, s2, e1 + e2)
    return best


# ---------------------------------------------------------------- frames


class Frame:
    def __init__(self, data_bytes, nominal_bit, glitch_times):
        self.bytes = data_bytes
        raw = bytes(b["value"] for b in data_bytes)
        self.raw = raw
        self.n = len(raw)
        self.first = data_bytes[0]["start"]
        self.problems = []
        if self.n < OVERHEAD:
            self.problems.append(f"only {self.n} bytes")
        self.type = chr(raw[1]) if self.n > 1 and 32 <= raw[1] < 127 else "?"
        if self.type not in "QR":
            self.problems.append(f"type {raw[1:2]!r}")
        self.seq = parse_hex(raw[2:10]) if self.n >= 10 else None
        if self.n >= 10 and self.seq is None:
            self.problems.append(f"sequence {raw[2:10]!r}")
        if self.n >= OVERHEAD:
            sent = parse_hex(raw[-5:-1])
            if sent is None or sent != crc16_ccitt_false(raw[1:-5]):
                self.problems.append("CRC mismatch")
        framing = sum(not b["framing_ok"] for b in data_bytes)
        if framing:
            self.problems.append(f"{framing} framing errors")

        self.last_rise = data_bytes[-1]["rise"]  # ETX's bit 7 is 0
        self.bit = self._bit(data_bytes, nominal_bit)
        end = self.end if self.end is not None else data_bytes[-1]["start"] + 10 * self.bit
        # A glitch up to a bit before the first edge may have moved it.
        inside = [g for g in glitch_times if g[1] >= self.first - self.bit and g[0] <= end]
        if inside:
            self.problems.append(f"{len(inside)} glitches removed")

        xs = [10 * k for k in range(self.n)]
        ys = [b["start"] - self.first for b in data_bytes]
        if self.n >= 2:
            self.pitch, resid = lsq(xs, ys)
            self.resid_max = max(abs(r) for r in resid)
            self.rms1 = math.sqrt(sum(r * r for r in resid) / self.n)
        else:
            self.pitch, self.resid_max, self.rms1 = nominal_bit, 0.0, 0.0
        # The idle after each byte, and the high time from each measurable stop
        # bit edge (bit 7 = 0) to the next start: one stop bit plus any idle.
        self.gaps, self.stop_idle = [], []
        for a, b in zip(data_bytes, data_bytes[1:]):
            self.gaps.append(b["start"] - (a["start"] + 10 * self.bit))
            if a["rise"] is not None:
                self.stop_idle.append(b["start"] - a["rise"])
        self.half = self.brk = None
        if self.n >= MIN_FIT_BYTES:
            h = self.n // 2
            self.half = (lsq(xs[: h + 1], ys[: h + 1])[0], lsq(xs[h:], ys[h:])[0])
            k, s1, s2, sse = two_line(xs, ys)
            self.brk = (k, s1, s2, math.sqrt(sse / self.n))

    @staticmethod
    def _bit(data_bytes, nominal_bit):
        # Least squares through the origin over every (bit index, delay) pair.
        skk = sum(k * k for b in data_bytes for k, _ in b["falls"])
        skd = sum(k * d for b in data_bytes for k, d in b["falls"])
        return skd / skk if skk else nominal_bit

    @property
    def end(self):
        """End of ETX's stop bit."""
        return None if self.last_rise is None else self.last_rise + self.bit

    @property
    def span(self):
        return None if self.end is None else self.end - self.first

    @property
    def good(self):
        return not self.problems and self.end is not None


def precision_text(precision):
    """How finely the export writes times. The analyser's sample period, which
    the export doesn't record, may be coarser: that is the real resolution."""
    if not precision:
        return "timestamps in exponent notation; resolution is the analyser's sample period"
    return f"timestamps to {precision * 1e6:g} us; resolution is that or the analyser's sample period"


def baud(bit):
    return 1 / bit


# ---------------------------------------------------------------- report


def read_log(path, run):
    """{sequence: round trip ms} for one run of a serial_tester main log. The
    log is appended to, so runs are split at each 'main instance on' line."""
    start = re.compile(r"main instance on ")
    pat = re.compile(r"#(\d+): .*round trip ([0-9.]+) ms")
    runs = []  # one per 'main instance on' line, even if it has no round trips
    with open_or_exit(path, encoding="utf-8", errors="replace") as fh:
        for text in fh:
            if start.search(text):
                runs.append({})
                continue
            m = pat.search(text)
            if m:
                if not runs:
                    runs.append({})  # a log that starts mid-run
                seq = int(m.group(1))
                if seq in runs[-1]:
                    sys.exit(f"{path}: #{seq} appears twice in one run")
                runs[-1][seq] = float(m.group(2))
    if not runs:
        sys.exit(f"{path}: no runs found")
    if run is None:
        if len(runs) > 1:
            sys.exit(f"{path} holds {len(runs)} runs: pick one with --run (1 = first, -1 = last)")
        run = 1
    try:
        chosen = runs[run - 1 if run > 0 else run]
    except IndexError:
        sys.exit(f"{path} holds {len(runs)} runs; there is no run {run}")
    if not chosen:
        sys.exit(f"{path}: run {run} has no round trips")
    return chosen


def stats(values):
    if not values:
        return "n=0"
    vs = sorted(values)
    mean = sum(vs) / len(vs)
    sd = math.sqrt(sum((v - mean) ** 2 for v in vs) / (len(vs) - 1)) if len(vs) > 1 else 0.0
    return f"min {vs[0]:.4f}  mean {mean:.4f}  max {vs[-1]:.4f}  sd {sd:.4f}  (n={len(vs)})"


def channel_report(name, expect, line, bit, precision):
    stream, false_starts, cut = decode(line, bit)
    raw_frames, outside, aborted, still_open = split_frames(stream)
    frames = [Frame(f, bit, line.glitches) for f in raw_frames]
    print(f"== {name}: {len(line.ts)} edges, {len(stream)} bytes, {len(frames)} frames")
    print(
        f"   bytes outside frames {outside}, frames cut by a new STX {aborted}, "
        f"frame open at end {'yes' if still_open else 'no'}, "
        f"last byte cut by end of capture {'yes' if cut else 'no'}, false starts {false_starts}"
    )
    if line.raw_pulses:
        print(
            f"   shortest raw pulse {min(line.raw_pulses) * 1e6:.3f} us, "
            f"glitches removed {len(line.glitches)}"
        )
    pulses = line.pulses()
    hi = [w for w, v in pulses if v == 1 and 0.5 * bit < w < 1.5 * bit]
    lo = [w for w, v in pulses if v == 0 and 0.5 * bit < w < 1.5 * bit]
    if hi and lo:
        print(
            f"   single-bit pulses: high {sum(hi) / len(hi) * 1e6:.3f} us, "
            f"low {sum(lo) / len(lo) * 1e6:.3f} us (difference is threshold skew)"
        )
    for f in frames:
        seq = f"{f.seq}" if f.seq is not None else "?"
        span = f"{f.span * 1e3:.4f}" if f.span is not None else "?"
        text = (
            f"   {f.type} #{seq:<4} {f.n} bytes  first {f.first * 1e3:10.4f} ms  span {span} ms  "
            f"bit {baud(f.bit):8.0f} baud  pitch {baud(f.pitch):8.0f} baud"
        )
        if f.gaps:
            text += f"  max gap {max(f.gaps) * 1e6:+.2f} us"
        if f.stop_idle:
            text += f"  stop+idle {min(f.stop_idle) * 1e6:.2f}-{max(f.stop_idle) * 1e6:.2f} us"
        if f.half:
            text += f"  pitch halves {baud(f.half[0]):.0f}/{baud(f.half[1]):.0f}"
        if f.brk:
            k, s1, s2, rms2 = f.brk
            text += (
                f"  two-line @byte {k}: {baud(s1):.0f}->{baud(s2):.0f} "
                f"({baud(s2) - baud(s1):+.0f}), rms {f.rms1 * 1e6:.2f}->{rms2 * 1e6:.2f} us"
            )
        if f.problems:
            text += "  PROBLEMS: " + ", ".join(f.problems)
        print(text)
    wrong = [f for f in frames if f.type in "QR" and f.type != expect]
    if wrong and not any(f.type == expect for f in frames):
        print(f"   WARNING: {len(wrong)} frames of type {wrong[0].type} here: are the channels swapped?")
    gaps = [g for f in frames if f.good for g in f.gaps]
    if gaps:
        print(
            f"   largest idle between bytes in good frames: {max(gaps) * 1e6:+.2f} us "
            f"({precision_text(precision)})"
        )
    if not frames:
        print("   no frames found: check the column and --baud")
    elif any(abs(baud(f.bit) - baud(bit)) > 0.02 * baud(bit) for f in frames):
        print("   WARNING: a measured bit rate differs from --baud by over 2%")
    return frames


def exchanges(req, rep, log):
    """Pair each request with the first good reply of the same sequence that
    starts after it ends and before the next request starts."""
    print("\n== exchanges (requests and replies matched by sequence number and time)")
    req = sorted(req, key=lambda f: f.first)
    used = set()
    # The log is keyed by sequence, which restarts on every run and otherwise
    # only goes up: a sequence that repeats or goes back means the capture holds
    # more than one run, and the log can't be matched to it.
    numbers = [q.seq for q in req if q.type == "Q" and q.good]  # a corrupt number can't mislead
    back = next(((a, b) for a, b in zip(numbers, numbers[1:]) if b <= a), None)
    if log and back:
        print(f"   sequence goes back in the capture (#{back[1]} after #{back[0]}): it holds more "
              f"than one run, so no overhead is worked out")
        log = {}
    turns, spans, overheads, seen = [], [], [], set()
    for idx, q in enumerate(req):
        at = f"at {q.first * 1e3:.4f} ms"
        if q.type == "R":
            continue  # a reply seen on the request channel (echo or a shared bus)
        if q.type == "Q" and q.seq is not None:
            seen.add(q.seq)
        if not q.good:
            label = f"#{q.seq}" if q.seq is not None else "request"
            print(f"   {label} {at}: request has problems ({', '.join(q.problems) or 'no stop edge'}), skipped")
            continue
        # The window ends at the next frame on this channel that is not a
        # reply, so an echoed reply doesn't close it but a corrupt request does.
        limit = next((f.first for f in req[idx + 1 :] if f.type != "R"), math.inf)
        cands = [
            r for r in rep
            if r.type == "R" and r.good and r.seq == q.seq and id(r) not in used
            and q.end - 0.5 * q.bit <= r.first < limit
        ]
        if not cands:
            print(f"   #{q.seq} {at}: no complete, good reply before the next request")
            continue
        r = min(cands, key=lambda f: f.first)
        used.add(id(r))
        turn, span = r.first - q.end, r.end - q.first
        turns.append(turn)
        spans.append(span)
        text = f"   #{q.seq}: turnaround {turn * 1e3:.4f} ms  wire span {span * 1e3:.4f} ms"
        if q.seq in log:
            over = log[q.seq] - span * 1e3
            overheads.append(over)
            text += f"  logged {log[q.seq]:.3f} ms  overhead {over:.3f} ms"
            if over < 0:
                text += "  WARNING: negative, so the log is from another run (check --run)"
        print(text)
    for r in rep:
        if r.type == "R" and r.good and id(r) not in used:
            print(f"   reply #{r.seq} at {r.first * 1e3:.4f} ms: not paired (request missing, bad or already answered)")
    print(f"   turnaround ms: {stats([t * 1e3 for t in turns])}")
    print(f"   wire span ms:  {stats([s * 1e3 for s in spans])}")
    if log:
        print(f"   overhead ms:   {stats(overheads)}")
        missing = sorted(set(log) - seen)
        if missing:
            print(f"   in the log but not the capture: {missing}")
    return len(turns)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("csv")
    ap.add_argument("--request", default="Channel 0", help="column with the requests")
    ap.add_argument("--reply", default="Channel 8", help="column with the replies")
    ap.add_argument("--baud", type=float, default=3e6 / 26, help="nominal rate for sampling")
    ap.add_argument("--glitch", type=float, default=0.25, help="drop pulses shorter than this many bits")
    ap.add_argument("--log", help="serial_tester main log, for this end's overhead")
    ap.add_argument("--run", type=int, help="which run in the log: 1 = first, -1 = last")
    args = ap.parse_args()
    if not (args.baud > 0 and math.isfinite(args.baud)):
        ap.error("--baud must be a positive number")
    if not (0 <= args.glitch < 0.5):
        ap.error("--glitch must be at least 0 and under 0.5 bits")
    if args.run is not None and (args.run == 0 or not args.log):
        ap.error("--run needs --log and is 1-based (negative counts from the end)")

    bit = 1 / args.baud
    times, levels, precision = load(args.csv, [args.request, args.reply])
    log = read_log(args.log, args.run) if args.log else {}
    print(f"capture {times[0] * 1e3:.4f} to {times[-1] * 1e3:.4f} ms (last edge); {precision_text(precision)}")
    print(f"sampling at {args.baud:.1f} baud; glitches under {args.glitch} bits removed\n")

    glitch = args.glitch * bit
    req = channel_report("requests", "Q", Line(times, levels[0], glitch), bit, precision)
    rep = channel_report("replies", "R", Line(times, levels[1], glitch), bit, precision)
    pairs = exchanges(req, rep, log)
    if not pairs:
        print("   no exchanges paired: check --request and --reply")
        sys.exit(1)


if __name__ == "__main__":
    main()
