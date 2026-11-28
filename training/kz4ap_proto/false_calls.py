"""Milestone D's D1a false-call test: automatic judges of each reported call, calibrated against the owner's ear copy.

    python -m kz4ap_proto.false_calls population --recordings RECS.csv --us-licenses HD.dat [--known MASTER.SCP] --out CALLS.csv
    python -m kz4ap_proto.false_calls labels --scored-a A.csv --final-b B.csv --key-a KA.csv --key-b KB.csv --out LABELS.csv
    python -m kz4ap_proto.false_calls clips --calls CALLS.csv --labels LABELS.csv --recordings RECS.csv --readings DIR
        --us-licenses HD.dat [--known MASTER.SCP] --wavs WAVS.csv --out JOBS.csv
    python -m kz4ap_proto.false_calls judge --calls CALLS.csv --labels LABELS.csv --recordings RECS.csv --readings DIR
        --us-licenses HD.dat [--known MASTER.SCP] [--deepcw DEEPCW.csv] --out JUDGED.csv
    python -m kz4ap_proto.false_calls calibrate --judged JUDGED.csv --labels LABELS.csv --out-dir DIR
    python -m kz4ap_proto.false_calls shares --judged JUDGED.csv --labels LABELS.csv --recordings RECS.csv --out-dir DIR [--draws N]

RECS.csv: recording, set, rbn_csv, start_utc, seconds, center_khz, ours_list, cws_spots, cws_open_local_s, from_s (`read_recordings`);
DIR holds each recording's `kz4ap-calls --readings` file as NAME.csv; WAVS.csv: recording, wav, mirror (where DeepCW's clips are cut);
DEEPCW.csv: job, text (DeepCW's text of each clip of JOBS.csv, from an outside-decoder harness).

The test (docs/design/2026-09-25-kz4ap-skimmer-design.md, section 3.1, D1a): a program's false share is its false calls divided by its
calls, pooled over the D1a recordings (1 - precision); a call is one base callsign (calls_score.base_call) reported on one recording.
The RBN part takes the calls tagged as calling CQ (our list's `cq` column; CW Skimmer's spots tagged CQ), the individual-user part every
reported call. Calls no judge rules on are taken both ways: counted as false, and left out of both counts. Results analysis only
(CLAUDE.md, Languages): the evidence comes from the engine's own outputs (its readings, `kz4ap-calls --readings`), CW Skimmer's spots,
the RBN's day files, the FCC's license file, MASTER.SCP and VE3NEA's DeepCW, an outside decoder run by its own harness.

**Times and frequencies.** Every time is the recording's own, s (a span's cut start, `from_s`, added); every frequency an offset from
the recording's center, Hz, in the receiver's unmirrored sense (as our lists and CW Skimmer's spots give them). CW Skimmer's spot time
is its line's local time less the playback's start (build/cq-1/strata.py's conversion); its frequency field is kHz in 0.1 kHz steps,
so it places a station to +/-50 Hz only.

**The evidence of a call** (`evidence`), for program P's call C on a recording. Its *place* is P's frequency for it: our list's
`freq_hz`, or the median of CW Skimmer's spot frequencies of C moved to the median frequency of our readings of C within
CWS_SNAP_HZ of it, when there are any (they place the station to a few Hz). Our *readings* are every call-shaped word our decoder read
on the recording (the call stage's reading log: reported or not, with its role, `sender` after DE or CQ, `named` before DE, 5NN or UR,
else `unknown`); a reading of C is one whose base call is C. A *transmission* is a run of readings whose starts lie within
TRANSMISSION_GAP_S of the previous one's.

**The judges** (each returns `real`, `false` or no ruling, with its reason):

1. `rbn`: the RBN spotted C in the recording's window and span (rbn_judge's `rbn_window`): real. The RBN spots only stations calling CQ,
   so the lack of a spot is no evidence (no ruling).
2. `others`: another station sent C: a reading of C with the role `named` (sent by whoever holds that track, so by C's correspondent)
   within OTHERS_HZ of the place, or a reading of C on another track (between SAME_HZ and OTHERS_HZ from the place): real.
3. `repeats`: C read at its place (within SAME_HZ) in at least REPEATS_MIN separate transmissions: real. Calibrated and reported,
   but not used by `combine` (REAL_JUDGES): a bust a station's fist or a decoder's habit makes is repeated too.
4. `fcc`: a call of the US form never issued (rbn_judge.us_license `never`): false. `active` is weak alone (a one-edit garble of a
   confirmed US call is an active license 38.1% of the time, decision log 2026-11-19), so it rules nothing by itself.
5. `neighbor`: a better-supported call B read near C's place (within NEIGHBOR_HZ) and time (within NEIGHBOR_S of a reading of C), B one
   edit from C (calls_score.edit_distance_one) or C a truncation of B (B starts or ends with C, one or two characters longer): false.
   B is better supported when the RBN confirmed it in the window, or it was read in at least NEIGHBOR_RATIO times as many
   transmissions as C and in at least two.
6. `deepcw`: VE3NEA's DeepCW, run on clips at C's readings' times and frequencies (each clip one reading's time and frequency: up to
   CLIPS_PER_CALL transmissions, CLIP_BEFORE_S of lead-in, a band of CLIP_BAND_HZ around the station), or, for a CW Skimmer call we
   never read at its place, at its spots' times and its place +/-40 Hz: real when its text holds C as a word, a word whose base call is
   C, or C with CW words run onto it (`word_forms`); false when it does not, but holds a call-shaped word one edit from C or of which C
   is a truncation; no ruling when it holds neither.
7. `scp`: C is in MASTER.SCP and has at least SCP_MIN_CHARS characters: real. The evidence is one-sided (owner, 2026-11-19): a call
   not in it is undecided.
8. `other_program`: the other program reported C on the same recording, at any frequency: real. A second decoder, as DeepCW is, but
   one whose reports are compared, not its text. No frequency is required, since a call is judged as a callsign on a recording (the
   test's unit), and the two programs often place one station differently (a runner's call is also read at its callers' places).

The combination rule and its provenance are in `combine` and in docs/decision-log.md (2026-11-28, judges-1).
"""

from __future__ import annotations

import argparse
import csv
import math
import random
import re
import statistics
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from pathlib import Path

from kz4ap_proto import rbn_judge as RJ
from kz4ap_proto.calls_score import base_call, edit_distance_one

# Heuristics (each a choice, none fit to the owner's labels unless its comment says so).
TRANSMISSION_GAP_S = 8.0   # s: a CQ or an over lasts about 5-15 s and readings inside one lie a few s apart
SAME_HZ = 30.0             # Hz: one station's readings (our tracks place a station to a few Hz)
CWS_SNAP_HZ = 80.0         # Hz: CW Skimmer's 0.1 kHz rounding (+/-50 Hz) plus a margin
OTHERS_HZ = 300.0          # Hz: a correspondent within a few hundred Hz of the station it works
REPEATS_MIN = 2            # transmissions
NEIGHBOR_HZ = 50.0         # Hz: the same station's track
NEIGHBOR_S = 60.0          # s
NEIGHBOR_RATIO = 2.0       # transmissions of B per transmission of C
# Characters: a misreading of a listed call is itself listed 12.2% (3 characters), 9.5% (4), 1.4% (5), 0.3% (6) of the time (measured on
# MASTER.SCP of 2026-11-18, busts_of of 5 000 listed calls; decision log, judges-1), against 30-50% of real stations listed: the list
# separates from 5 characters on.
SCP_MIN_CHARS = 5
REAL, FALSE = "real", "false"
PROGRAMS = ("ours", "cwskimmer")
JUDGES = ("rbn", "others", "repeats", "fcc", "neighbor", "deepcw", "scp", "other_program")

_SPOT = re.compile(r"^(\d\d):(\d\d):(\d\d(?:\.\d+)?)\s+DX de \S*\s+(-?\d+(?:\.\d+)?)\s+(\S+)\s+(-?\d+)\s+dB\s+(\d+)\s+WPM\s*([A-Z]*)")
_WORD = re.compile(r"[A-Z0-9/]+")


@dataclass(frozen=True)
class Recording:
    name: str
    part: str
    rbn_csv: str
    window: RJ.Window
    ours_list: str
    cws_spots: str
    cws_open_local_s: float
    from_s: float


@dataclass(frozen=True)
class Reading:
    base: str
    call: str
    how: str
    role: str
    start_s: float
    end_s: float
    freq_hz: float
    cq: bool


@dataclass(frozen=True)
class CwsSpot:
    base: str
    t_s: float
    freq_hz: float
    tag: str


def read_recordings(path: str | Path) -> list[Recording]:
    """The recordings' table: recording, set, rbn_csv, start_utc, seconds, center_khz, ours_list, cws_spots, cws_open_local_s, from_s."""
    out = []
    with Path(path).open(encoding="utf-8", newline="") as f:
        for r in csv.DictReader(f):
            out.append(Recording(r["recording"], r["set"], r["rbn_csv"],
                                 RJ.Window(RJ.parse_utc(r["start_utc"]), float(r["seconds"]), float(r["center_khz"])),
                                 r["ours_list"], r["cws_spots"], float(r["cws_open_local_s"]), float(r["from_s"])))
    return out


def read_readings(path: str | Path, from_s: float = 0.0) -> list[Reading]:
    """`kz4ap-calls --readings`: every call-shaped word read, by start time; words with no base call's form are dropped."""
    out = []
    with Path(path).open(encoding="utf-8", newline="") as f:
        for r in csv.DictReader(f):
            b = base_call(r["call"])
            if not b:
                continue
            out.append(Reading(b, r["call"].upper(), r["how"], r["role"], from_s + float(r["start_s"]), from_s + float(r["end_s"]),
                               float(r["freq_hz"]), r["cq"] == "1"))
    out.sort(key=lambda x: x.start_s)
    return out


def _sod(h: str, m: str, s: str) -> float:
    return int(h) * 3600 + int(m) * 60 + float(s)


def read_cws_spots(path: str | Path, open_local_s: float, from_s: float = 0.0) -> list[CwsSpot]:
    """CW Skimmer's telnet spots with a leading local time: base call, recording s, Hz from the center, tag (CQ, DE or empty)."""
    out = []
    with Path(path).open(encoding="latin-1") as f:
        for line in f:
            g = _SPOT.match(line)
            if not g:
                continue
            t = _sod(*g.groups()[:3]) - open_local_s
            if t < -3600:
                t += 86400
            word = g.group(5).upper()
            out.append(CwsSpot(base_call(word) or word, from_s + t, float(g.group(4)) * 1000.0, g.group(8)))
    return out


def read_known(path: str | Path | None) -> set[str]:
    return RJ.read_known(path) if path else set()


def transmissions(times: list[float], gap_s: float = TRANSMISSION_GAP_S) -> int:
    """The number of runs of times whose members lie within gap_s of the previous one."""
    n, last = 0, None
    for t in sorted(times):
        if last is None or t - last > gap_s:
            n += 1
        last = t
    return n


def truncation_of(short: str, long: str) -> bool:
    """Whether `short` is `long` cut by one or two characters at its start or end (KB8BG of KB8BGU, N0Z of N0ZA)."""
    d = len(long) - len(short)
    return 1 <= d <= 2 and (long.startswith(short) or long.endswith(short))


def related(c: str, b: str) -> bool:
    """B is a call C may be a bust of: one edit from it, or C a truncation of B."""
    return edit_distance_one(c, b) or truncation_of(c, b)


# ----------------------------------------------------------------------------------------------------------------------------------
# The population: one row per (recording, base call) that either program reported.

POP_COLUMNS = ("recording", "set", "call", "ours", "cwskimmer", "ours_cq", "cwskimmer_cq", "rbn_class", "rbn_skimmers", "us_license",
               "in_scp", "ours_freq_hz", "ours_first_s", "cws_freq_hz", "cws_first_s", "cws_spots")


def ours_rows(path: str | Path, from_s: float) -> dict[str, dict]:
    with Path(path).open(encoding="utf-8", newline="") as f:
        rows = {}
        for r in csv.DictReader(f):
            b = r["base"].strip()
            if b and b not in rows:
                rows[b] = dict(freq_hz=float(r["freq_hz"]), first_s=from_s + float(r["first_s"]), cq=r["cq"] == "1")
            elif b and r["cq"] == "1":
                rows[b]["cq"] = True
        return rows


def rbn_classes(spots: list[RJ.Spot], window: RJ.Window) -> tuple[dict[str, int], set[str]]:
    """The calls the RBN spotted in the window and span, with their numbers of distinct skimmers (rbn_judge's `rbn_window`), and every
    call it spotted that day."""
    inw: dict[str, set[str]] = defaultdict(set)
    for s in spots:
        if window.holds(s):
            inw[s.base].add(s.skimmer)
    return {b: len(v) for b, v in inw.items()}, {s.base for s in spots}


def population(recs: list[Recording], us: dict[str, str], known: set[str]) -> list[dict]:
    """One row per base call either program reported on each recording: whether each did and flagged it CQ, the RBN's class
    (`rbn_window` as rbn_judge's, `rbn_day`, else `unspotted`; the one-edit classes are not needed here), the FCC's status, MASTER.SCP,
    and each program's place and first time."""
    out, rbn_cache = [], {}
    for rec in recs:
        if rec.rbn_csv not in rbn_cache:
            rbn_cache[rec.rbn_csv] = RJ.read_rbn(rec.rbn_csv)
        window_calls, day_calls = rbn_classes(rbn_cache[rec.rbn_csv], rec.window)
        ours = ours_rows(rec.ours_list, rec.from_s)
        spots = read_cws_spots(rec.cws_spots, rec.cws_open_local_s, rec.from_s)
        by_call = defaultdict(list)
        for s in spots:
            by_call[s.base].append(s)
        for b in sorted(set(ours) | set(by_call)):
            o, sp = ours.get(b), by_call.get(b, [])
            kind = "rbn_window" if b in window_calls else ("rbn_day" if b in day_calls else "unspotted")
            out.append(dict(recording=rec.name, set=rec.part, call=b, ours=int(o is not None), cwskimmer=int(bool(sp)),
                            ours_cq=int(bool(o and o["cq"])), cwskimmer_cq=int(any(s.tag == "CQ" for s in sp)),
                            rbn_class=kind, rbn_skimmers=window_calls.get(b, 0),
                            us_license=RJ.us_license(b, us), in_scp=int(b in known),
                            ours_freq_hz=f"{o['freq_hz']:.1f}" if o else "", ours_first_s=f"{o['first_s']:.1f}" if o else "",
                            cws_freq_hz=f"{statistics.median(s.freq_hz for s in sp):.1f}" if sp else "",
                            cws_first_s=f"{min(s.t_s for s in sp):.1f}" if sp else "", cws_spots=len(sp)))
    return out


_ALPHABET = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"


def busts_of(call: str) -> set[str]:
    """The calls a misreading of `call` can give, of a base call's form: one character changed, added or dropped, or one or two cut
    from either end."""
    out = set()
    for i in range(len(call) + 1):
        for ch in _ALPHABET:
            out.add(call[:i] + ch + call[i:])
            if i < len(call):
                out.add(call[:i] + ch + call[i + 1:])
        if i < len(call):
            out.add(call[:i] + call[i + 1:])
    out |= {call[k:] for k in (1, 2)} | {call[:-k] for k in (1, 2)}
    out.discard(call)
    return {w for w in out if base_call(w) == w}


def coincidence(window_calls: set[str]) -> tuple[int, int]:
    """(busts that are themselves window calls, busts): over every window call, its busts_of, counted with repeats. The chance that a
    misreading of a real station is confirmed by the RBN anyway, because it equals another station spotted in the window."""
    hits = total = 0
    for c in window_calls:
        b = busts_of(c)
        total += len(b)
        hits += len(b & window_calls)
    return hits, total


# ----------------------------------------------------------------------------------------------------------------------------------
# Evidence and judges.

@dataclass
class Evidence:
    recording: str
    program: str
    call: str
    place_hz: float
    rbn_class: str
    us_license: str
    in_scp: bool
    other_program: bool
    readings: list[Reading]            # our readings of the call, anywhere on the recording
    at_place: list[Reading]            # those within SAME_HZ of the place
    named_near: int                    # readings of the call with the role named within OTHERS_HZ
    other_track: int                   # readings of the call between SAME_HZ and OTHERS_HZ from the place
    tx_at_place: int                   # transmissions at the place
    neighbor: str = ""                 # the better-supported call it may be a bust of, and why
    deepcw: str = ""                   # "real" / "false" / "" with the word found
    deepcw_word: str = ""
    deepcw_clips: int = 0
    cws_times: list[float] = field(default_factory=list)


def cws_place(spot_freqs: list[float], readings: list[Reading]) -> float:
    """CW Skimmer's place for a call: its spots' median frequency, snapped to our readings of the call within CWS_SNAP_HZ of it."""
    f = statistics.median(spot_freqs)
    near = [r.freq_hz for r in readings if abs(r.freq_hz - f) <= CWS_SNAP_HZ]
    return statistics.median(near) if near else f


class RecordingIndex:
    """One recording's readings, by base call, and the support of each call at each place."""

    def __init__(self, readings: list[Reading]):
        self.readings = readings
        self.by_base: dict[str, list[Reading]] = defaultdict(list)
        for r in readings:
            self.by_base[r.base].append(r)

    def support(self, base: str, place_hz: float, near_s: tuple[float, float] | None = None) -> int:
        """Transmissions of `base` within SAME_HZ of place_hz (any role)."""
        rs = [r for r in self.by_base.get(base, ()) if abs(r.freq_hz - place_hz) <= SAME_HZ]
        return transmissions([r.start_s for r in rs])

    def near(self, place_hz: float, times: list[float]) -> set[str]:
        """Base calls read within NEIGHBOR_HZ of place_hz and within NEIGHBOR_S of any of `times`."""
        if not times:
            return set()
        ts = sorted(times)
        out = set()
        for r in self.readings:
            if abs(r.freq_hz - place_hz) > NEIGHBOR_HZ:
                continue
            i = _bisect(ts, r.start_s)
            if any(0 <= j < len(ts) and abs(ts[j] - r.start_s) <= NEIGHBOR_S for j in (i - 1, i)):
                out.add(r.base)
        return out


def _bisect(a: list[float], x: float) -> int:
    lo, hi = 0, len(a)
    while lo < hi:
        mid = (lo + hi) // 2
        if a[mid] < x:
            lo = mid + 1
        else:
            hi = mid
    return lo


def evidence(row: dict, program: str, index: RecordingIndex, rbn_window_calls: set[str],
             cws_spots: list[CwsSpot]) -> Evidence:
    """The evidence of `program`'s call in population row `row` (see the module's docstring)."""
    c = row["call"]
    rs = index.by_base.get(c, [])
    mine = [s for s in cws_spots if s.base == c]
    if program == "ours":
        place = float(row["ours_freq_hz"])
    else:
        place = cws_place([s.freq_hz for s in mine], rs) if mine else float(row["cws_freq_hz"])
    at = [r for r in rs if abs(r.freq_hz - place) <= SAME_HZ]
    named = sum(1 for r in rs if r.role == "named" and abs(r.freq_hz - place) <= OTHERS_HZ)
    other_track = sum(1 for r in rs if SAME_HZ < abs(r.freq_hz - place) <= OTHERS_HZ)
    tx = transmissions([r.start_s for r in at if r.role != "named"])
    op = bool(mine) if program == "ours" else row.get("ours") == "1"
    ev = Evidence(row["recording"], program, c, place, row["rbn_class"], row["us_license"], row["in_scp"] == "1", op, rs, at, named,
                  other_track, tx, cws_times=[s.t_s for s in mine])
    times = [r.start_s for r in at] or ev.cws_times
    my_tx = max(tx, 1)
    best = ""
    for b in sorted(index.near(place, times) - {c}):
        if not related(c, b) or truncation_of(b, c):
            continue
        sup = index.support(b, place)
        if b in rbn_window_calls:
            best = f"{b} (RBN-confirmed)"
            break
        if sup >= 2 and sup >= NEIGHBOR_RATIO * my_tx:
            best = best or f"{b} ({sup} transmissions against {tx})"
    ev.neighbor = best
    return ev


def judge_all(ev: Evidence) -> dict[str, str]:
    """Each judge's ruling: `real`, `false` or "" (no ruling)."""
    return dict(
        rbn=REAL if ev.rbn_class == "rbn_window" else "",
        others=REAL if ev.named_near or ev.other_track else "",
        repeats=REAL if ev.tx_at_place >= REPEATS_MIN else "",
        fcc=FALSE if ev.us_license == "never" else "",
        neighbor=FALSE if ev.neighbor else "",
        deepcw=ev.deepcw,
        scp=REAL if ev.in_scp and len(ev.call) >= SCP_MIN_CHARS else "",
        other_program=REAL if ev.other_program else "",
    )


# The judges whose `real` counts in the combination. `repeats` is computed and calibrated but rules nothing in it: on the development
# half of the labels 8 of the 42 calls it ruled real were false (19%), the busts a station's fist or a decoder's habit repeats in every
# transmission (WB3F, W0H), so alone it is little better than no ruling (decision log, judges-1).
REAL_JUDGES = ("deepcw", "other_program", "others", "scp")
# The two rules every share is reported by: `combined`, and `combined_noop`, the same without the other program's report. That judge
# is not independent of the comparison (a call both programs report is ruled real for both), so each share is shown both ways.
COMBINED = ("combined", "combined_noop")


def combine(rulings: dict[str, str]) -> str:
    """The combination rule (fixed before it was applied to the population; docs/decision-log.md, judges-1): the RBN first; then strong
    evidence of a bust (a better-supported neighbor, a never-issued US call); then any evidence that the call is real (REAL_JUDGES);
    then DeepCW's contrary reading; else no ruling."""
    if rulings["rbn"] == REAL:
        return REAL
    if rulings["neighbor"] == FALSE or rulings["fcc"] == FALSE:
        return FALSE
    if any(rulings[j] == REAL for j in REAL_JUDGES):
        return REAL
    if rulings["deepcw"] == FALSE:
        return FALSE
    return ""


# ----------------------------------------------------------------------------------------------------------------------------------
# DeepCW's clips: where to listen for each call.

# The band and lead-in were chosen on 120 RBN-confirmed calls none of which is labeled (build/judges-1, dcw_variants.py), never on the
# owner's labels: DeepCW read the call (its word, `deepcw_ruling` real) in 18 of 120 clips with a 150 Hz band and 10 s of lead-in, 17
# with 150 Hz and 30 s, 59 with 250 Hz and 10 s, 73 with 2000 Hz and 30 s (D3's setting; and a wrong word, `false`, in 9), and in 1 of
# 240 control clips 600 Hz away; with up to JOIN_WORDS words of its text joined (it spaces a call's characters apart), 80 of 120 at
# 2000 Hz and 30 s, the controls unchanged. Its input is a 22-bin strip of +/-129 Hz trained on white noise across it: a band narrower
# than the strip blinds it. (A decision log entry, judges-1, records the departure from the 100-150 Hz clip first planned.)
CLIP_BAND_HZ = 2000.0         # Hz: the clip's band, centered on the station
CLIP_BEFORE_S = 30.0          # s of lead-in before a reading's start
CLIP_AFTER_S = 4.0            # s after a reading's end (DeepCW emits a character after it ends)
CLIP_SPOT_BEFORE_S = 34.0     # s before a CW Skimmer spot (it spots after it has read the call): the call's last seconds and lead-in
CLIP_SPOT_AFTER_S = 2.0
CLIPS_PER_CALL = 3            # transmissions listened to: the first, the middle one and the last
SPOT_OFFSETS_HZ = (-40.0, 0.0, 40.0)  # a spot's place known to +/-50 Hz: three clips side by side
SPOT_TIMES_PER_CALL = 2


def pick(items: list, k: int) -> list:
    """Up to k items spread over the list: the first, the last, then the middle."""
    if len(items) <= k:
        return list(items)
    idx = sorted({0, len(items) - 1, len(items) // 2} if k >= 3 else {0, len(items) - 1})[:k]
    return [items[i] for i in idx]


def first_of_transmissions(readings: list[Reading]) -> list[Reading]:
    out, last = [], None
    for r in sorted(readings, key=lambda r: r.start_s):
        if last is None or r.start_s - last > TRANSMISSION_GAP_S:
            out.append(r)
        last = r.start_s
    return out


def clip_jobs(ev: Evidence, fallback_s: float | None = None) -> list[dict]:
    """The clips DeepCW hears for a call: each one reading's time and frequency (never one reading's time with another's frequency);
    for a CW Skimmer call with no reading of ours at its place, its spots' times at the place and 40 Hz either side."""
    jobs = []
    tx = first_of_transmissions(ev.at_place)
    if tx:
        for r in pick(tx, CLIPS_PER_CALL):
            jobs.append(dict(t0_s=max(0.0, r.start_s - CLIP_BEFORE_S), t1_s=r.end_s + CLIP_AFTER_S, freq_hz=r.freq_hz, basis="reading"))
    elif ev.cws_times:
        times = []
        for t in sorted(ev.cws_times):
            if not times or t - times[-1] > TRANSMISSION_GAP_S:
                times.append(t)
        for t in pick(times, SPOT_TIMES_PER_CALL):
            for d in SPOT_OFFSETS_HZ:
                jobs.append(dict(t0_s=max(0.0, t - CLIP_SPOT_BEFORE_S), t1_s=t + CLIP_SPOT_AFTER_S, freq_hz=ev.place_hz + d, basis="spot"))
    elif fallback_s is not None:
        jobs.append(dict(t0_s=max(0.0, fallback_s - CLIP_BEFORE_S), t1_s=fallback_s + 6.0, freq_hz=ev.place_hz, basis="list"))
    return jobs


# ----------------------------------------------------------------------------------------------------------------------------------
# DeepCW's text against a call.

JOIN_WORDS = 4   # words of DeepCW's text joined to find a call it spaced apart (a call has at most 4 runs: K 4 M W); for `real` only
CW_PREFIXES = ("CQ", "DE", "TU", "TEST", "5NN")      # words a decoder runs onto a call's front for lack of a space
CW_SUFFIXES = ("K", "KN", "BK", "DE", "TU", "5NN", "TEST", "AR", "SK", "UR")


def word_forms(word: str) -> set[str]:
    """A word and what is left of it after CW words run onto its front or back are taken off (DEW1ABC, W1ABCK: W1ABC), as base calls
    where they have the form."""
    out, todo = set(), [word]
    while todo:
        w = todo.pop()
        if w in out or not w:
            continue
        out.add(w)
        todo += [w[len(p):] for p in CW_PREFIXES if w.startswith(p) and len(w) > len(p) + 2]
        todo += [w[:-len(s)] for s in CW_SUFFIXES if w.endswith(s) and len(w) > len(s) + 2]
    return out | {b for w in list(out) if (b := base_call(w))}


def deepcw_ruling(call: str, texts: list[str]) -> tuple[str, str]:
    """(`real` | `false` | "", the word): real when a word of any text is the call, has it as its base call, or is it with CW words run
    onto its front or back (`word_forms`); false when none is, but a call-shaped word is one edit from it or has it as a truncation;
    else no ruling."""
    words = [w for t in texts for w in _WORD.findall(t.upper())]
    split = [_WORD.findall(t.upper()) for t in texts]
    for k in range(1, JOIN_WORDS + 1):   # DeepCW often spaces a call's characters apart (K 4 M W): up to JOIN_WORDS words joined
        for ws in split:
            for i in range(len(ws) - k + 1):
                if call in word_forms("".join(ws[i:i + k])):
                    return REAL, " ".join(ws[i:i + k])
    for w in words:
        for b in word_forms(w):
            if base_call(b) == b and b != call and related(call, b):
                return FALSE, w
    return "", ""


# ----------------------------------------------------------------------------------------------------------------------------------
# The owner's labels (build/earcalls-1): set A's verdicts and set B's final ones (set C folded in), each clip's recording from the keys.

TRUTH = {  # verdict -> truth; None: no truth (not copyable, unclear)
    "real": REAL, "bust_truncated": FALSE, "bust_other": FALSE, "not_copyable": None,
    "own": REAL, "other": REAL, "heard": REAL, "real_text": REAL,
    "bust": FALSE, "none_noise": FALSE, "none_fsk": FALSE, "none_text": FALSE, "in_text": FALSE, "not_call": FALSE,
    "elsewhere": FALSE, "unclear": None,
}
LABEL_COLUMNS = ("clip", "set", "program", "recording", "call", "verdict", "truth", "source", "answering", "split", "key_s",
                 "key_freq_hz")


def read_labels(scored_a: str | Path, final_b: str | Path, key_a: str | Path, key_b: str | Path, seed: int = 20261201) -> list[dict]:
    """One row per labeled clip: its set, program, recording, call, the owner's verdict and its truth (`real`, `false` or empty), the
    verdict's source (`ear`, or `text` for set B's clips settled from our own text), whether set A's call was the answering station,
    and a split (`dev` or `held`): half of each (set, program, truth, source) group, at random with `seed`, held out."""
    def rows(p):
        with Path(p).open(encoding="utf-8", newline="") as f:
            return list(csv.DictReader(f))
    ka = {r["clip"]: r for r in rows(key_a)}
    kb = {r["clip"]: r for r in rows(key_b)}
    out = []
    for r in rows(scored_a):
        v, k = r["ear_verdict"], ka[r["clip"]]
        out.append(dict(clip=r["clip"], set="A", program=r["program"], recording=k["recording"], call=r["call"],
                        verdict=v, truth=TRUTH[v] or "", source="ear", answering=r["answering_station"], split="",
                        key_s=k["report_s"], key_freq_hz=k["freq_offset_hz"]))
    for r in rows(final_b):
        v, k = r["verdict"], kb[r["clip"]]
        out.append(dict(clip=r["clip"], set="B", program=r["program"], recording=k["recording"], call=r["call"],
                        verdict=v, truth=TRUTH[v] or "", source="text" if r["source"] == "our text" else "ear", answering="",
                        split="", key_s=k["report_s"], key_freq_hz=k["freq_offset_hz"]))
    groups = defaultdict(list)
    for r in out:
        groups[(r["set"], r["program"], r["truth"], r["source"])].append(r)
    rng = random.Random(seed)
    for k in sorted(groups):
        g = sorted(groups[k], key=lambda r: r["clip"])
        rng.shuffle(g)
        for i, r in enumerate(g):
            r["split"] = "held" if i % 2 else "dev"
    return out


# ----------------------------------------------------------------------------------------------------------------------------------
# What is judged: every reported call of each program, and every labeled call (a label belongs to recording, program and base call, so
# it carries over to a newer list; a labeled call the newer list no longer reports is judged too, for calibration, at its key's place).

def read_csv(path: str | Path) -> list[dict]:
    with Path(path).open(encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f))


def write_csv(path: str | Path, rows: list[dict], columns: list[str] | tuple[str, ...] | None = None) -> None:
    with Path(path).open("w", encoding="utf-8", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(columns or rows[0]), lineterminator="\n", extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)


def subjects(pop: list[dict], labels: list[dict], us: dict[str, str], known: set[str], rbn_class: dict | None = None) -> list[dict]:
    """(row, program, in_population) for each program's reported calls, then each labeled call not among them. A labeled call that is
    not reported is given its population row if the other program reported it, its key's place, and the FCC's and MASTER.SCP's word."""
    pk = {(r["recording"], r["call"]): r for r in pop}
    out, seen = [], set()
    for r in pop:
        for p in PROGRAMS:
            if str(r[p]) == "1":
                out.append(dict(row=r, program=p, in_population=True))
                seen.add((r["recording"], p, r["call"]))
    for lab in labels:
        k = (lab["recording"], lab["program"], lab["call"])
        if k in seen:
            continue
        seen.add(k)
        base = dict(pk.get((lab["recording"], lab["call"]), {}))
        row = dict(base, recording=lab["recording"], call=lab["call"],
                   rbn_class=base.get("rbn_class") or (rbn_class or {}).get((lab["recording"], lab["call"]), "unspotted"),
                   us_license=RJ.us_license(lab["call"], us), in_scp=int(lab["call"] in known))
        row.setdefault("ours", 0)
        row.setdefault("cwskimmer", 0)
        row["ours_freq_hz" if lab["program"] == "ours" else "cws_freq_hz"] = lab["key_freq_hz"]
        row["ours_first_s" if lab["program"] == "ours" else "cws_first_s"] = lab["key_s"]
        out.append(dict(row=row, program=lab["program"], in_population=False))
    return out


class Context:
    """Every recording's readings, CW Skimmer's spots and the RBN's window calls."""

    def __init__(self, recs: list[Recording], readings_dir: str | Path):
        self.recs = {r.name: r for r in recs}
        self.index, self.spots, self.rbn_window = {}, {}, {}
        cache = {}
        for r in recs:
            self.index[r.name] = RecordingIndex(read_readings(Path(readings_dir) / f"{r.name}.csv", r.from_s))
            self.spots[r.name] = read_cws_spots(r.cws_spots, r.cws_open_local_s, r.from_s)
            if r.rbn_csv not in cache:
                cache[r.rbn_csv] = RJ.read_rbn(r.rbn_csv)
            self.rbn_window[r.name] = set(rbn_classes(cache[r.rbn_csv], r.window)[0])
        self.day = {r.name: {s.base for s in cache[r.rbn_csv]} for r in recs}

    def evidence(self, subject: dict) -> Evidence:
        row = {k: str(v) for k, v in subject["row"].items()}
        n = row["recording"]
        return evidence(row, subject["program"], self.index[n], self.rbn_window[n], self.spots[n])


def job_id(recording: str, program: str, call: str, i: int) -> str:
    return f"{recording}|{program}|{call}|{i}"


JUDGED_COLUMNS = ("recording", "set", "program", "call", "in_population", "cq", "rbn_class", "us_license", "in_scp", "place_hz",
                  "readings", "at_place", "tx_at_place", "named_near", "other_track", "other_program", "neighbor", "deepcw_clips",
                  "deepcw_word") + tuple("j_" + j for j in JUDGES) + COMBINED


def judged_row(subject: dict, ev: Evidence) -> dict:
    row, p = subject["row"], subject["program"]
    rulings = judge_all(ev)
    return dict(recording=ev.recording, set=row.get("set", ""), program=p, call=ev.call, in_population=int(subject["in_population"]),
                cq=int(str(row.get(p + "_cq", 0)) == "1"), rbn_class=ev.rbn_class, us_license=ev.us_license, in_scp=int(ev.in_scp),
                place_hz=f"{ev.place_hz:.1f}", readings=len(ev.readings), at_place=len(ev.at_place), tx_at_place=ev.tx_at_place,
                named_near=ev.named_near, other_track=ev.other_track, other_program=int(ev.other_program), neighbor=ev.neighbor,
                deepcw_clips=ev.deepcw_clips, deepcw_word=ev.deepcw_word, **{"j_" + j: rulings[j] for j in JUDGES},
                combined=combine(rulings), combined_noop=combine(dict(rulings, other_program="")))


def main(argv: list[str] | None = None) -> int:
    p = argparse.ArgumentParser(prog="python -m kz4ap_proto.false_calls", description=__doc__.split("\n\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)
    a = sub.add_parser("population")
    a.add_argument("--recordings", required=True)
    a.add_argument("--us-licenses", required=True)
    a.add_argument("--known")
    a.add_argument("--out", required=True)
    a = sub.add_parser("labels")
    for k in ("--scored-a", "--final-b", "--key-a", "--key-b", "--out"):
        a.add_argument(k, required=True)
    for name in ("clips", "judge"):
        a = sub.add_parser(name)
        a.add_argument("--calls", required=True)
        a.add_argument("--labels", required=True)
        a.add_argument("--recordings", required=True)
        a.add_argument("--readings", required=True)
        a.add_argument("--us-licenses", required=True)
        a.add_argument("--known")
        a.add_argument("--out", required=True)
        if name == "clips":
            a.add_argument("--wavs", required=True, help="recording,wav,mirror: each recording's I/Q file where DeepCW runs")
        else:
            a.add_argument("--clips", help="the clip jobs (clips' --out)")
            a.add_argument("--deepcw", nargs="+", default=[], help="DeepCW's texts of the clips (job,text,...), one or more files")
    a = sub.add_parser("calibrate")
    a.add_argument("--judged", required=True)
    a.add_argument("--labels", required=True)
    a.add_argument("--out-dir", required=True)
    a = sub.add_parser("shares")
    a.add_argument("--judged", required=True)
    a.add_argument("--labels", required=True)
    a.add_argument("--recordings", required=True)
    a.add_argument("--out-dir", required=True)
    a.add_argument("--draws", type=int, default=20000)
    args = p.parse_args(argv)
    if args.cmd == "population":
        recs = read_recordings(args.recordings)
        pop = population(recs, RJ.read_us_licenses(args.us_licenses), read_known(args.known))
        write_csv(args.out, pop, POP_COLUMNS)
        print_population(pop)
        return 0
    if args.cmd == "labels":
        write_csv(args.out, read_labels(args.scored_a, args.final_b, args.key_a, args.key_b), LABEL_COLUMNS)
        return 0
    if args.cmd in ("clips", "judge"):
        recs = read_recordings(args.recordings)
        ctx = Context(recs, args.readings)
        labels = read_csv(args.labels)
        rc = {(l["recording"], l["call"]): ("rbn_window" if l["call"] in ctx.rbn_window[l["recording"]]
                                            else "rbn_day" if l["call"] in ctx.day[l["recording"]] else "unspotted") for l in labels}
        subs = subjects(read_csv(args.calls), labels, RJ.read_us_licenses(args.us_licenses), read_known(args.known), rc)
        if args.cmd == "clips":
            wavs = {r["recording"]: r for r in read_csv(args.wavs)}
            jobs = []
            for s in subs:
                ev = ctx.evidence(s)
                first = s["row"].get("ours_first_s" if s["program"] == "ours" else "cws_first_s")
                for i, j in enumerate(clip_jobs(ev, float(first) if first not in (None, "") else None)):
                    jobs.append(dict(job=job_id(ev.recording, ev.program, ev.call, i), wav=wavs[ev.recording]["wav"],
                                     mirror=wavs[ev.recording]["mirror"], t0_s=f"{j['t0_s']:.2f}", t1_s=f"{j['t1_s']:.2f}",
                                     freq_hz=f"{j['freq_hz']:.1f}", band_hz=f"{CLIP_BAND_HZ:.0f}", basis=j["basis"]))
            write_csv(args.out, jobs)
            print(f"{len(subs)} calls, {len(jobs)} clips, {sum(float(j['t1_s']) - float(j['t0_s']) for j in jobs):.0f} s of audio")
            return 0
        texts = defaultdict(list)
        for path in args.deepcw:
            for r in read_csv(path):
                rec, prog, call, _ = r["job"].split("|")
                texts[(rec, prog, call)].append(r["text"])
        out = []
        for s in subs:
            ev = ctx.evidence(s)
            t = texts.get((ev.recording, ev.program, ev.call), [])
            ev.deepcw_clips = len(t)
            ev.deepcw, ev.deepcw_word = deepcw_ruling(ev.call, t) if t else ("", "")
            out.append(judged_row(s, ev))
        write_csv(args.out, out, JUDGED_COLUMNS)
        return 0
    if args.cmd == "calibrate":
        return calibrate_main(args)
    return shares_main(args)


def print_population(pop: list[dict]) -> None:
    """The CQ stratum and all calls, per program: calls, RBN-confirmed, unconfirmed."""
    for p in PROGRAMS:
        for name, keep in (("CQ-flagged", lambda r: str(r[p + "_cq"]) == "1"), ("all", lambda r: True)):
            rs = [r for r in pop if str(r[p]) == "1" and keep(r)]
            conf = sum(r["rbn_class"] == "rbn_window" for r in rs)
            print(f"{p} {name}: {len(rs)} calls, {conf} RBN-confirmed, {len(rs) - conf} unconfirmed")


# ----------------------------------------------------------------------------------------------------------------------------------
# Calibration: each judge and the combined rule against the owner's verdicts.

def clopper_pearson(k: int, n: int, level: float = 0.95) -> tuple[float, float]:
    """The exact (Clopper-Pearson) interval of a binomial proportion k/n, by bisection on the binomial tail (no scipy)."""
    if n == 0:
        return 0.0, 1.0
    a = (1 - level) / 2

    def tail_ge(p):  # P(X >= k)
        return 1.0 - sum(math.comb(n, i) * p ** i * (1 - p) ** (n - i) for i in range(k))

    def tail_le(p):  # P(X <= k)
        return sum(math.comb(n, i) * p ** i * (1 - p) ** (n - i) for i in range(k + 1))

    def solve(f, target, increasing):
        lo, hi = 0.0, 1.0
        for _ in range(60):
            mid = (lo + hi) / 2
            if (f(mid) < target) == increasing:
                lo = mid
            else:
                hi = mid
        return (lo + hi) / 2
    lower = 0.0 if k == 0 else solve(tail_ge, a, True)
    upper = 1.0 if k == n else solve(tail_le, a, False)
    return lower, upper


def joined(judged: list[dict], labels: list[dict]) -> list[dict]:
    """Each label with its call's judged row (by recording, program and call); a label with no truth is dropped."""
    jk = {(r["recording"], r["program"], r["call"]): r for r in judged}
    out = []
    for lab in labels:
        if not lab["truth"]:
            continue
        r = jk[(lab["recording"], lab["program"], lab["call"])]
        out.append(dict(r, **{"label_" + k: v for k, v in lab.items()}))
    return out


def ruling(r: dict, judge: str) -> str:
    return r[judge] if judge in COMBINED else r["j_" + judge]


def confusion(rows: list[dict], judge: str) -> dict:
    """Counts of truth (real, false) by ruling (real, false, none), with the error of each ruling: false among those ruled real and
    real among those ruled false, each with its Clopper-Pearson 95% interval; and the share of the calls it rules on."""
    c = Counter((r["label_truth"], ruling(r, judge) or "none") for r in rows)
    n = len(rows)
    ruled_real = c[(REAL, REAL)] + c[(FALSE, REAL)]
    ruled_false = c[(REAL, FALSE)] + c[(FALSE, FALSE)]
    out = dict(judge=judge, labels=n, real_real=c[(REAL, REAL)], real_false=c[(REAL, FALSE)], real_none=c[(REAL, "none")],
               false_real=c[(FALSE, REAL)], false_false=c[(FALSE, FALSE)], false_none=c[(FALSE, "none")],
               rules_on=ruled_real + ruled_false, rules_on_share=f"{(ruled_real + ruled_false) / n:.3f}" if n else "")
    for name, k, m in (("err_real", c[(FALSE, REAL)], ruled_real), ("err_false", c[(REAL, FALSE)], ruled_false)):
        lo, hi = clopper_pearson(k, m)
        out[name] = f"{k}/{m}"
        out[name + "_rate"] = f"{k / m:.3f}" if m else ""
        out[name + "_95"] = f"{lo:.3f}-{hi:.3f}" if m else ""
    return out


CONFUSION_COLUMNS = ("subset", "judge", "labels", "real_real", "real_false", "real_none", "false_real", "false_false", "false_none",
                     "rules_on", "rules_on_share", "err_real", "err_real_rate", "err_real_95", "err_false", "err_false_rate",
                     "err_false_95")


def subsets(rows: list[dict]) -> list[tuple[str, list[dict]]]:
    ear = [r for r in rows if r["label_source"] == "ear"]
    out = [("ear, all", ear), ("ear, in main's lists", [r for r in ear if r["in_population"] == "1"]),
           ("ear, held out", [r for r in ear if r["label_split"] == "held"]),
           ("ear, development half", [r for r in ear if r["label_split"] == "dev"])]
    for p in PROGRAMS:
        out.append((f"ear, {p}", [r for r in ear if r["program"] == p]))
    out.append(("ear and our text, all", rows))
    return out


def calibrate_main(args) -> int:
    rows = joined(read_csv(args.judged), read_csv(args.labels))
    out = []
    for name, rs in subsets(rows):
        for j in JUDGES + COMBINED:
            out.append(dict(subset=name, **confusion(rs, j)))
    Path(args.out_dir).mkdir(parents=True, exist_ok=True)
    write_csv(Path(args.out_dir) / "calibration.csv", out, CONFUSION_COLUMNS)
    for r in out:
        if r["subset"] in ("ear, all", "ear, held out"):
            print(f"{r['subset']:14} {r['judge']:13} n={r['labels']:3} rules on {r['rules_on']:3} ({r['rules_on_share']}); "
                  f"ruled real: false {r['err_real']} {r['err_real_95']}; ruled false: real {r['err_false']} {r['err_false_95']}")
    return 0


# ----------------------------------------------------------------------------------------------------------------------------------
# The false shares, with the judges' error.

def cell(r: dict, col: str = "combined") -> str:
    """A judged call's cell for the error estimate, by rule `col`: `rbn` (real by the RBN), `real` (real by any other judge), `false`,
    `none`."""
    v = r[col]
    if v == REAL:
        return "rbn" if r["j_rbn"] == REAL else REAL
    return v or "none"


def stratum(r: dict) -> tuple[str, str]:
    """The sampling stratum a call belongs to: its program, and whether it is flagged CQ (set A sampled CQ-flagged unconfirmed calls,
    set B non-CQ ones)."""
    return r["program"], "cq" if r["cq"] == "1" else "not_cq"


def label_counts(rows: list[dict], col: str = "combined") -> dict:
    """(false labels, labels) per (program, cq stratum, cell), from the ear labels of calls in main's lists."""
    k = defaultdict(lambda: [0, 0])
    for r in rows:
        if r["label_source"] != "ear" or r["in_population"] != "1":
            continue
        key = stratum(r) + (cell(r, col),)
        k[key][0] += r["label_truth"] == FALSE
        k[key][1] += 1
    return k


def rate_counts(k: dict, key: tuple[str, str, str]) -> tuple[int, int, str]:
    """The labels a cell's error rate rests on: its own; when it has none, both programs' in its CQ stratum; then every stratum's."""
    p, s, c = key
    if k.get(key, [0, 0])[1]:
        a, b = k[key]
        return a, b, "own"
    a = sum(v[0] for kk, v in k.items() if kk[1] == s and kk[2] == c)
    b = sum(v[1] for kk, v in k.items() if kk[1] == s and kk[2] == c)
    if b:
        return a, b, "both programs"
    a = sum(v[0] for kk, v in k.items() if kk[2] == c)
    b = sum(v[1] for kk, v in k.items() if kk[2] == c)
    return a, b, "all strata"


def shares(judged: list[dict], k: dict, p_coincide: float, draws: int = 20000, seed: int = 1, col: str = "combined") -> list[dict]:
    """For each program and part (rbn: CQ-flagged calls; user: all), the counts of calls judged real, false and not judged, the two false
    shares as the judges give them, and the same corrected for the judges' error with a 95% band.

    The correction: each call's chance of being false, given its cell (`cell`) and stratum, is drawn from the Jeffreys posterior
    Beta(f + 1/2, n - f + 1/2) of that cell's ear labels (f false of n; `rate_counts`' fallbacks when a cell has none), so that the
    labels' unequal sampling of the strata is undone (each stratum's rate applies to that stratum's calls only). A call the RBN
    confirmed is false only by coincidence (a misreading equal to another station spotted in the window): its expected number is
    p_coincide / (1 - p_coincide) times the false calls among the unconfirmed. Corrected false = expected false among the judged
    calls; the shares are corrected false / judged (unjudged left out) and (corrected false + unjudged) / calls (counted as false)."""
    pop = [r for r in judged if r["in_population"] == "1"]
    rng = random.Random(seed)
    out = []
    for p in PROGRAMS:
        for part, keep in (("rbn", lambda r: r["cq"] == "1"), ("user", lambda r: True)):
            rs = [r for r in pop if r["program"] == p and keep(r)]
            n_cell = Counter(stratum(r) + (cell(r, col),) for r in rs)
            n = len(rs)
            nr = sum(v for kk, v in n_cell.items() if kk[2] in ("rbn", REAL))
            nf = sum(v for kk, v in n_cell.items() if kk[2] == FALSE)
            nu = n - nr - nf
            sims_out, sims_in, sims_none = [], [], []
            for _ in range(draws):
                f_unconf = f_none = 0.0
                drawn = {}   # one draw per set of labels in a replicate, however many cells fall back on it
                for kk, m in n_cell.items():
                    if kk[2] == "rbn":
                        continue
                    a, b, src = rate_counts(k, kk)
                    sk = (src, kk[0] if src == "own" else "", kk[1] if src != "all strata" else "", kk[2])
                    if sk not in drawn:
                        drawn[sk] = rng.betavariate(a + 0.5, b - a + 0.5)
                    q = drawn[sk]
                    if kk[2] == "none":
                        f_none += m * q
                    else:
                        f_unconf += m * q
                n_rbn = sum(v for kk, v in n_cell.items() if kk[2] == "rbn")
                f_rbn = min(n_rbn, p_coincide / (1 - p_coincide) * (f_unconf + f_none))
                fj = f_unconf + f_rbn
                sims_out.append(fj / (nr + nf) if nr + nf else 0.0)
                sims_in.append((fj + nu) / n if n else 0.0)
                sims_none.append(f_none)
            q = lambda xs, a: sorted(xs)[min(len(xs) - 1, int(a * len(xs)))]
            out.append(dict(rule=col, program=p, part=part, calls=n, judged_real=nr, judged_real_rbn=sum(v for kk, v in n_cell.items() if kk[2] == "rbn"),
                            judged_false=nf, unjudged=nu,
                            share_out=f"{nf / (nr + nf):.4f}" if nr + nf else "", share_in=f"{(nf + nu) / n:.4f}" if n else "",
                            share_out_corrected=f"{statistics.median(sims_out):.4f}",
                            share_out_95=f"{q(sims_out, 0.025):.4f}-{q(sims_out, 0.975):.4f}",
                            share_in_corrected=f"{statistics.median(sims_in):.4f}",
                            share_in_95=f"{q(sims_in, 0.025):.4f}-{q(sims_in, 0.975):.4f}",
                            unjudged_false_est=f"{statistics.median(sims_none):.1f}",
                            unjudged_false_95=f"{q(sims_none, 0.025):.1f}-{q(sims_none, 0.975):.1f}"))
    return out


SHARE_COLUMNS = ("rule", "program", "part", "calls", "judged_real", "judged_real_rbn", "judged_false", "unjudged", "share_out", "share_in",
                 "share_out_corrected", "share_out_95", "share_in_corrected", "share_in_95", "unjudged_false_est", "unjudged_false_95")


def confirmed_rule(judged: list[dict]) -> list[dict]:
    """RBN-confirmed calls per recording and program, and ours as a share of CW Skimmer's (the rule: ours at least CW Skimmer's in
    total and at least 90% of its count on each recording)."""
    c = defaultdict(lambda: {p: 0 for p in PROGRAMS})
    for r in judged:
        if r["in_population"] == "1" and r["rbn_class"] == "rbn_window":
            c[r["recording"]][r["program"]] += 1
    out = [dict(recording=n, ours=v["ours"], cwskimmer=v["cwskimmer"],
                ratio=f"{v['ours'] / v['cwskimmer']:.3f}" if v["cwskimmer"] else "") for n, v in sorted(c.items())]
    t = {p: sum(v[p] for v in c.values()) for p in PROGRAMS}
    out.append(dict(recording="TOTAL", ours=t["ours"], cwskimmer=t["cwskimmer"], ratio=f"{t['ours'] / t['cwskimmer']:.3f}"))
    return out


def tag_errors(judged: list[dict], labels: list[dict]) -> list[dict]:
    """Set A's answering stations (the owner's copy: real, the station answering, not the one calling CQ), and whether each program
    still flags them CQ on its current list."""
    jk = {(r["recording"], r["program"], r["call"]): r for r in judged}
    out = []
    for lab in labels:
        if lab["set"] != "A" or lab["answering"] != "1":
            continue
        r = jk.get((lab["recording"], lab["program"], lab["call"]))
        listed = bool(r and r["in_population"] == "1")
        out.append(dict(clip=lab["clip"], program=lab["program"], recording=lab["recording"], call=lab["call"], listed=int(listed),
                        flagged_cq=int(listed and r["cq"] == "1")))
    return out


def shares_main(args) -> int:
    judged, labels = read_csv(args.judged), read_csv(args.labels)
    rows = joined(judged, labels)
    hits = total = 0
    cache = {}
    for rec in read_recordings(args.recordings):
        if rec.rbn_csv not in cache:
            cache[rec.rbn_csv] = RJ.read_rbn(rec.rbn_csv)
        h, t = coincidence(set(rbn_classes(cache[rec.rbn_csv], rec.window)[0]))
        hits, total = hits + h, total + t
    p = hits / total
    print(f"RBN coincidence: {hits} of {total} misreadings of window calls are window calls themselves ({100 * p:.3f}%)")
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    sh, cells = [], []
    for col in COMBINED:
        k = label_counts(rows, col)
        sh += shares(judged, k, p, args.draws, col=col)
        cells += [dict(rule=col, program=kk[0], stratum=kk[1], cell=kk[2], false_labels=v[0], labels=v[1]) for kk, v in sorted(k.items())]
    write_csv(out_dir / "shares.csv", sh, SHARE_COLUMNS)
    write_csv(out_dir / "cell_labels.csv", cells)
    write_csv(out_dir / "confirmed_rule.csv", confirmed_rule(judged))
    te = tag_errors(judged, labels)
    if te:
        write_csv(out_dir / "tag_errors.csv", te)
    for s in sh:
        print(" ".join(f"{c}={s[c]}" for c in SHARE_COLUMNS))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
