"""Named benchmark suites: which synthetic recordings to make, a runner that
scores each with kz4ap-bench, and a summary.

    python -m kz4ap_synth.suites generate --suite full --out build/suite/full [--seeds 3]
    python -m kz4ap_synth.suites generate --suite dev2 --out build/suite/dev2 [--seeds 3] [--per-cell A2=4] [--groups A2,S2]
    python -m kz4ap_synth.suites generate --suite n2 --out build/suite/n2 [--seeds 3]
    python -m kz4ap_synth.suites run --out build/suite/full --bench PATH/kz4ap-bench \
        --decoder baseline --decoder matched [--decoder bank] [--decoder viterbi]
    python -m kz4ap_synth.suites run --out build/suite/dev2 --bench PATH/kz4ap-bench --decoder viterbi \
        --jobs 10 --name NAME [--set NAME=VALUE ...] [--genie KIND ...] [--stats [--stats-detail]] [--only REGEX] \
        [--overwrite | --skip-existing]
    python -m kz4ap_synth.suites summarize --out build/suite/full

"smoke" is the recording bench/smoke.sh makes (the CI check); "full" is for
local runs, sized for --seeds 3; "dev2" is the jittered development set; "n2" is
its noise-only group (10 channel-hours of white noise, each channel opened by a
station far below any decodable level; not part of DEV2). S500 everywhere:
key-down carrier power over noise power in 500 Hz, dB.

Group B is anchored to VE3NEA's DeepCW benchmark: his Butterworth fading
spectrum and f_D grid, his SNR points converted to S500 (his key-on SNR in
3 kHz + 7.78 dB), his keying styles with a per-operator imbalance, his 2 ms
centered keying edges, his style mix and speed range (one recording), and
filler text with his statistics. Groups G and H send whole ragchew QSOs
(G: one speed and style for both stations on one carrier; H: two operators
0-200 Hz apart). Group S (the stretch test, Plan B) copies group A's 25 WPM
recordings at 12 WPM and 3.19 dB lower S500. Every rate in the summary carries
a bootstrap 95% interval over signals, so a difference smaller than the
intervals is not a result.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import subprocess
import zlib
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass, replace
from pathlib import Path
from typing import NamedTuple

import numpy as np

from .generate import (D17_EDGES, MESSAGES, Sender, SignalSpec, draw_answer_offset_hz, fill_text, generate, labels,
                       plan_intervals, qso_spec, random_callsign, scenario_band, signal_end_s, station_labels,
                       with_interferer, write_wav)
from .jitter import SNR_CELLS, SPEED_CELLS, Cells, pick, record
from .keying import VE3NEA_STYLE_MIX, VE3NEA_WPM_RANGE, draw_imbalance_dits, draw_style
from .messages import ragchew as ragchew_overs
from .messages import random_operator, random_text
from .morse import keying_intervals, symbols

BIN_HZ = 48000 / 2048  # the engine's FFT bin width at 48 kHz (and at 192 kHz), Hz
# How the detector sorts a QSO's two stations into tracks depends on the front end's attribution
# rule (docs/signal-processing.md section 6). Envelope path (Attribution::Bins): the milestone-1
# min_separation_bins, a peak closer than 3 bins to a track's bin is that track's.
ENVELOPE_SEPARATION_BINS = 3
# Matched path (Attribution::Distance, the default): a peak whose interpolated frequency is within
# the channel distance D_ch of a track's current frequency is that track's, and a track follows its
# own peak within D_ch (EngineConfig::channel_distance_hz).
CHANNEL_DISTANCE_HZ = 47.0
# The detector compares interpolated frequencies, each clamped to +/-1/2 bin around its peak bin,
# and a clean tone's peak bin is within 1/2 bin of its carrier: each interpolated frequency can be
# up to one bin from its carrier (derived bound), so two carriers up to D_ch + 2 bins apart
# (93.9 Hz) can read closer than D_ch. Measured (full suite, 3 seeds): at 50 Hz, 4 of 6 grid QSOs
# stayed one track on the Matched path, and the drawn QSO at 53.9 Hz ended with the caller's track
# on the answering station.
MATCHED_AMBIGUOUS_BELOW_HZ = CHANNEL_DISTANCE_HZ + 2 * BIN_HZ
SWEEP_SNR_DB = [float(x) for x in range(-10, 22, 2)]  # S500 sweep: -10 ... +20 dB
VE3NEA_RHO_DB = (-16.0, -12.0, -6.0, -3.0, 0.0, 6.0, 10.0, 20.0, 30.0, 50.0)  # his key-on SNR, noise in 3 kHz, dB
RHO_TO_S500_DB = 10 * math.log10(3000.0 / 500.0)  # 7.78 dB: the same white noise measured in 500 Hz, not 3 kHz
VE3NEA_SNR_DB = [round(r + RHO_TO_S500_DB, 2) for r in VE3NEA_RHO_DB]  # S500: -8.22 ... 57.78 dB
VE3NEA_SPREADS_HZ = (0.1, 0.3, 1.0, 3.0)  # his f_D grid, Hz
VE3NEA_EDGE_S = 0.002  # his raised-cosine keying edges, s, centered on each element's ends
CER_THRESHOLDS = (0.05, 0.10)
# The engine's decoders by results folder (results/<name>); the identifiers keep their old "front end" names.
FRONT_ENDS = ("baseline", "matched", "bank", "viterbi", "segmental")
# kz4ap-bench --decoder (--front-end is its old alias); the bench's default is Matched
BENCH_FRONT_END = {"baseline": "envelope", "matched": "matched", "bank": "bank", "viterbi": "viterbi", "segmental": "segmental"}
# kz4ap-bench --genie (the new decoder's, oracle channels only): the truth about each station that its label gives
GENIE_KINDS = ("fist", "frequency", "fading")
# A name for a run's results folder (results/<name>, run_suite's `name`): it must stay one folder under results/.
RUN_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*")
# A decoder setting handed to the bench: NAME=VALUE, NAME an identifier (a ViterbiConfig field), VALUE for the bench to
# parse.
SETTING = re.compile(r"[A-Za-z_][A-Za-z0-9_.]*=")
COUNT_KEYS = ("symbols", "edits", "chars", "char_edits", "spaces", "space_edits",
              "first_word_symbols", "first_word_edits", "nospace_symbols", "nospace_edits")
BOOTSTRAP_RESAMPLES = 1000
MIN_SIGNALS_FOR_INTERVAL = 2  # a bootstrap over one signal has no spread: no interval is printed
MIN_SIGNALS_PER_POINT = 2     # an S500 crossing is computed only if every point holds this many signals
# The oracle channel's response relative to its passband (measured, docs/signal-processing.md
# appendix A.7): -1.17 dB at 100 Hz from its center, -6.02 dB at 150 Hz, -18.0 dB at 200 Hz. An
# oracle QSO label (channel on the caller) holds the answering station below the -6 dB point.
ORACLE_CHANNEL_CUTOFF_HZ = 150.0
# With oracle channels (no detector), the Matched tracker's anchor is the labeled frequency and it
# fine-tunes only within +/-12 Hz of it (docs/signal-processing.md section 7, "Frequency
# re-centering"): a carrier that drifts, or an answering station that sits, farther from the
# label is out of its reach, so those Matched rows are "not meaningful (oracle anchor)".
ORACLE_ANCHOR_RANGE_HZ = 12.0
ANCHOR_NOTE = "not meaningful (oracle anchor)"
PLANNED_SEEDS = 3  # the full suite's per-point sizes below assume --seeds 3

FADING_ROWS = ([(keying, 24.0, f_d) for keying in ("paddle", "hand") for f_d in VE3NEA_SPREADS_HZ]
               + [("paddle", 12.0, 0.1), ("paddle", 40.0, 0.1)])  # (keying, WPM, f_D Hz)
FIST_STYLES = ("machine", "computer", "paddle", "bug", "hand")
SPEED_CASES = [(20.0, 35.0, "step", "step 20->35"), (35.0, 20.0, "step", "step 35->20"),
               (15.0, 30.0, "ramp", "ramp 15->30"), (30.0, 15.0, "ramp", "ramp 30->15"),
               (10.0, None, "step", "10 wpm"), (60.0, None, "step", "60 wpm")]
QRM_OFFSETS_HZ = (20.0, 50.0, 100.0, 150.0)
QRM_RELATIVE_DB = (-10.0, 0.0, 10.0, 20.0)
TUNING_OFFSETS_HZ = (0.0, 2.9, 5.9, 8.8, 11.7)  # from the bin center: 0 to 1/2 bin
DRIFT_HZ_PER_S = (0.2, 0.5, 1.0, 2.0)
PAUSES_S = (2.0, 5.0, 10.0, 20.0)
TUNE_UP_S = (0.3, 0.6, 1.0, 2.0)
CROWDED_SPACING_HZ = (200.0, 100.0, 50.0, 0.0)
RAGCHEW_SNR_DB = (0.0, 4.0, 8.0, 12.0, 16.0, 20.0)
QSO_OFFSETS_HZ = (0.0, 10.0, 25.0, 50.0, 100.0, 200.0)  # the answering station's carrier offset from the caller's, Hz
QSO_WPM_RANGE = (20.0, 32.0)
FARNSWORTH_ROWS = ((18.0, 5.0), (18.0, 10.0), (25.0, 13.0), (25.0, 18.0))  # (character, overall) speed, WPM
FARNSWORTH_SNR_DB = (5.0, 10.0, 20.0)
FARNSWORTH_KEYING = ("machine", "paddle")


@dataclass
class Recording:
    name: str
    group: str         # scenario group, used in summaries
    sample_rate: int
    duration_s: float
    noise_seed: int    # the seed passed to generate() and labels()
    oracle: bool       # score with kz4ap-bench --oracle
    specs: list[SignalSpec]
    station_labels: bool = False  # also score against one label per QSO station (generate.station_labels)
    # Write only the labels per QSO station, as the recording's one labels file (no per-QSO label is written or
    # scored); for a QSO group whose per-QSO labels cannot fit (H2: the stations 200-300 Hz apart)
    per_station_only: bool = False


def qso_regime(offset_hz: float, front_end: str = "baseline") -> str:
    """How the detector of front_end's path sees a QSO whose stations are offset_hz apart.

    "baseline" (the Envelope path, and the regime written into group H's tags when the
    recordings are generated): the 3-bin rule at 23.4 Hz bins (derived): within 2 bins
    (46.9 Hz) the two peaks are always closer than 3 bins (one track); from 3 bins (70.3 Hz)
    on they never are (two tracks); between, it depends on where the stations fall within
    their bins.

    "matched" (the default path): below D_ch = 47 Hz one track; from D_ch up to
    MATCHED_AMBIGUOUS_BELOW_HZ (D_ch + 2 bins, 93.9 Hz) ambiguous, because the detector
    compares interpolated frequencies that can each be up to one bin from their carriers
    (derived bound; see MATCHED_AMBIGUOUS_BELOW_HZ); from there on, two tracks.

    "bank", "viterbi" and "segmental": these decoders run on the Matched path's detector, so their regimes are Matched's."""
    df = abs(offset_hz)
    if front_end in ("matched", "bank", "viterbi", "segmental"):
        if df < CHANNEL_DISTANCE_HZ:
            return "same-track"
        if df < MATCHED_AMBIGUOUS_BELOW_HZ:
            return "ambiguous"
        return "separate-track"
    if front_end != "baseline":
        raise ValueError(f"unknown decoder {front_end!r}")
    if df <= (ENVELOPE_SEPARATION_BINS - 1) * BIN_HZ:
        return "same-track"
    if df < ENVELOPE_SEPARATION_BINS * BIN_HZ:
        return "ambiguous"
    return "separate-track"


def _answer_offset_hz(label: dict) -> float | None:
    """A QSO label's answering-station offset from the caller, Hz (None for other labels)."""
    senders = label.get("senders") or []
    return max(abs(s.get("offset_hz", 0.0)) for s in senders) if len(senders) > 1 else None


def _message(rng) -> str:
    # The milestone-1 suite's message, frozen evidence: its calls as drawn before 2026-11-28 (issued_only False).
    return MESSAGES[rng.integers(len(MESSAGES))].format(c=random_callsign(rng, issued_only=False))


def _text(rng, wpm: float, available_s: float, keying: str = "machine") -> str:
    """A repeated contest message that fits available_s; random keying runs longer, so it gets 30% slack."""
    return fill_text(_message(rng), wpm, available_s * (1.0 if keying == "machine" else 0.7))


def _filler(rng, wpm: float, available_s: float, keying: str = "hand") -> str:
    """VE3NEA-statistics random text (messages.random_text) that fits available_s at exact
    timing; random keying runs longer, so it gets 30% slack."""
    budget = available_s * (1.0 if keying == "machine" else 0.7)
    # VE3NEA's words average 3.06 characters, about 0.6 of a PARIS word: 2 per PARIS word is ample
    words = random_text(rng, int(2 * budget / 60.0 * wpm) + 20).split()
    lo, hi = 1, len(words)
    while lo < hi:  # the longest prefix that fits
        mid = (lo + hi + 1) // 2
        if keying_intervals(" ".join(words[:mid]), wpm)[-1][1] <= budget:
            lo = mid
        else:
            hi = mid - 1
    return " ".join(words[:lo])


def _fitted_duration(specs: list[SignalSpec], noise_seed: int) -> float:
    """The recording length that holds every signal, plus 2 s, rounded up to whole seconds."""
    ends = [signal_end_s(s, p) for s, p in zip(specs, plan_intervals(specs, noise_seed))]
    return float(math.ceil(max(ends) + 2.0))


def _start(rng) -> float:
    return round(float(rng.uniform(0.5, 2.0)), 3)


def _slots(count: int, spacing_hz: float, rng, jitter_hz: float) -> list[float]:
    """count frequencies spacing_hz apart, centered on 0 Hz, each moved by a uniform offset
    within +/-jitter_hz so stations fall anywhere relative to the FFT bins."""
    centers = (np.arange(count) - (count - 1) / 2) * spacing_hz
    return [round(float(c + rng.uniform(-jitter_hz, jitter_hz)), 1) for c in centers]


def _bin_centers(count: int, spacing_bins: int) -> list[float]:
    """count exact FFT-bin centers spacing_bins apart around 0 Hz (48 kHz recordings)."""
    return [(k - count // 2) * spacing_bins * BIN_HZ for k in range(count)]


def sensitivity(seed: int) -> list[Recording]:
    """Two 120 s recordings per speed, each with 2 stations per S500 point: 4 stations per
    point per seed. Filler text with VE3NEA's statistics, machine keying."""
    recs = []
    points = [snr for snr in SWEEP_SNR_DB for _ in range(2)]
    for code, wpm in enumerate((12.0, 25.0, 40.0)):
        for part in (0, 1):
            rng = np.random.default_rng([seed, 1, code, part])
            specs = []
            for f, snr in zip(_slots(len(points), 1200.0, rng, BIN_HZ / 2), points):
                start = _start(rng)
                specs.append(SignalSpec(_filler(rng, wpm, 118.0 - start, "machine"), f, wpm, snr, start,
                                        tag=f"{wpm:g} wpm"))
            recs.append(Recording(f"A-awgn-{wpm:g}wpm-{part}-s{seed}", "A sensitivity", 48000, 120.0,
                                  1000 * seed + 10 + 2 * code + part, True, specs))
    return recs


STRETCH_FROM_WPM = 25.0  # group A's speed whose recordings are stretched
STRETCH_TO_WPM = 12.0
# The stretch test (stage-2 spec section 4.1): the keying timeline scaled in time by 25/12 = 2.0833 (derived: machine
# keying at 12 WPM is 25 WPM's timeline times 25/12, 1.2 s / WPM per dit) ...
STRETCH_FACTOR = STRETCH_FROM_WPM / STRETCH_TO_WPM
# ... and S500 lowered by 10 log10(25/12) = 3.19 dB, so the energy per dit relative to the noise density is unchanged
# (derived: key-down power times dit length).
STRETCH_SNR_DB = 10.0 * math.log10(STRETCH_FACTOR)


def stretch_source(name: str) -> str | None:
    """The group-A recording (or result) name a stretched recording copies ("S-stretch-25wpm-0-s1" ->
    "A-awgn-25wpm-0-s1"); None for any other name."""
    return "A-awgn-" + name[len("S-stretch-"):] if name.startswith("S-stretch-") else None


def stretch(seed: int) -> list[Recording]:
    """The stretch test (time-base invariance; stage-2 spec section 4.1): each group-A 25 WPM recording again, its
    signals' keying timelines scaled in time by STRETCH_FACTOR = 25/12 from each signal's first mark (the same
    texts, frequencies and first-mark times, at 12 WPM) and their S500 lowered by STRETCH_SNR_DB = 3.19 dB, so that
    the energy per dit relative to the noise density is unchanged. The raised-cosine keying edges are scaled too
    (5 ms to 10.42 ms), so each signal's envelope is exactly the original's in a time base 25/12 slower and the
    energy per dit is exactly unchanged (derived; with 5 ms edges a stretched dit would carry 0.33 dB more energy).
    The recording lasts 25/12 of the original's 120 s, 250 s; the noise is new (its own seed). A time-base-invariant
    decoder decodes both alike."""
    recs = []
    prefix = f"A-awgn-{STRETCH_FROM_WPM:g}wpm-"
    for rec in sensitivity(seed):
        if not rec.name.startswith(prefix):
            continue
        part = int(rec.name[len(prefix):].split("-")[0])
        specs = [SignalSpec(s.text, s.freq_offset_hz, STRETCH_TO_WPM, s.snr_db - STRETCH_SNR_DB, s.start_s,
                            edge_s=s.edge_s * STRETCH_FACTOR, edge_placement=s.edge_placement,
                            tag=f"{STRETCH_TO_WPM:g} wpm, stretched from {STRETCH_FROM_WPM:g} wpm")
                 for s in rec.specs]
        recs.append(Recording(rec.name.replace("A-awgn-", "S-stretch-"), "S stretch", rec.sample_rate,
                              round(rec.duration_s * STRETCH_FACTOR, 6), 1000 * seed + 160 + part, True, specs))
    return recs


def fading(seed: int) -> list[Recording]:
    """VE3NEA-anchored: his Butterworth fading spectrum and f_D grid, his SNR points (as S500),
    his keying styles with a per-operator imbalance, his 2 ms centered edges, and his
    random-text statistics. 3 stations per point for 180 s (240 s below 20 WPM, so every
    point holds at least 1000 characters over 3 seeds)."""
    recs = []
    points = [snr for snr in VE3NEA_SNR_DB for _ in range(3)]
    for code, (keying, wpm, f_d) in enumerate(FADING_ROWS):
        rng = np.random.default_rng([seed, 2, code])
        duration = 240.0 if wpm < 20.0 else 180.0
        specs = []
        for f, snr in zip(_slots(len(points), 1200.0, rng, BIN_HZ / 2), points):
            start = _start(rng)
            specs.append(SignalSpec(_filler(rng, wpm, duration - 2.0 - start, keying), f, wpm, snr, start,
                                    keying=keying,
                                    imbalance_dits=round(draw_imbalance_dits(rng), 3), fading_hz=f_d,
                                    fading_shape="butterworth", edge_s=VE3NEA_EDGE_S, edge_placement="centered",
                                    tag=f"{keying} {wpm:g} wpm fD {f_d:g} Hz"))
        recs.append(Recording(f"B-fading-{keying}-{wpm:g}wpm-{f_d:g}Hz-s{seed}", "B fading", 48000, duration,
                              1000 * seed + 20 + code, True, specs))
    rng = np.random.default_rng([seed, 2, len(FADING_ROWS)])
    specs = []
    for f, snr in zip(_slots(len(points), 1200.0, rng, BIN_HZ / 2), points):
        start = _start(rng)
        wpm = round(float(rng.uniform(*VE3NEA_WPM_RANGE)), 1)
        f_d = float(rng.choice(VE3NEA_SPREADS_HZ))
        keying = draw_style(rng)
        specs.append(SignalSpec(_filler(rng, wpm, 178.0 - start, keying), f, wpm, snr, start, keying=keying,
                                imbalance_dits=round(draw_imbalance_dits(rng), 3), fading_hz=f_d,
                                fading_shape="butterworth", edge_s=VE3NEA_EDGE_S, edge_placement="centered",
                                tag="VE3NEA mix"))
    recs.append(Recording(f"B-fading-mix-s{seed}", "B fading", 48000, 180.0, 1000 * seed + 20 + len(FADING_ROWS),
                          True, specs))
    return recs


def fists(seed: int) -> list[Recording]:
    """3 stations per (S500, imbalance) combination for 120 s."""
    recs = []
    for code, keying in enumerate(FIST_STYLES):
        rng = np.random.default_rng([seed, 3, code])
        combos = [(snr, imb) for snr in (5.0, 10.0, 20.0) for imb in (0.0, 0.1, -0.1) for _ in range(3)]
        specs = []
        for f, (snr, imb) in zip(_slots(len(combos), 1200.0, rng, BIN_HZ / 2), combos):
            start = _start(rng)
            specs.append(SignalSpec(_text(rng, 25.0, 118.0 - start, keying), f, 25.0, snr, start, keying=keying,
                                    imbalance_dits=imb, tag=f"{keying} imbalance {imb:+.1f}"))
        recs.append(Recording(f"C-fists-{keying}-s{seed}", "C fists", 48000, 120.0, 1000 * seed + 30 + code,
                              True, specs))
    return recs


def speed(seed: int) -> list[Recording]:
    rng = np.random.default_rng([seed, 4])
    cases = SPEED_CASES * 2
    specs = []
    for f, (wpm, wpm_end, profile, tag) in zip(_slots(len(cases), 1500.0, rng, BIN_HZ / 2), cases):
        start = _start(rng)
        slowest = min(wpm, wpm_end if wpm_end is not None else wpm)  # timed at the slowest speed, so it fits
        specs.append(SignalSpec(_text(rng, slowest, 58.0 - start), f, wpm, 15.0, start, wpm_end=wpm_end,
                                speed_profile=profile, tag=tag))
    return [Recording(f"D-speed-s{seed}", "D speed", 48000, 60.0, 1000 * seed + 40, True, specs)]


def interference(seed: int) -> list[Recording]:
    rng = np.random.default_rng([seed, 5])
    pairs = [(df, rel) for df in QRM_OFFSETS_HZ for rel in QRM_RELATIVE_DB]
    specs = []
    for f, (df, rel) in zip(_slots(len(pairs), 1200.0, rng, BIN_HZ / 2), pairs):
        start = _start(rng)
        wanted = SignalSpec(_text(rng, 25.0, 58.0 - start), f, 25.0, 10.0, start,
                            tag=f"df {df:g} Hz, {rel:+g} dB re wanted key-down power")
        specs += with_interferer(wanted, df, rel, 30.0, _text(rng, 30.0, 58.0 - start))
    return [Recording(f"E-qrm-s{seed}", "E interference", 48000, 60.0, 1000 * seed + 50, True, specs)]


def tuning(seed: int) -> list[Recording]:
    rng = np.random.default_rng([seed, 6, 0])
    cases = [(wpm, off, snr) for wpm in (20.0, 25.0) for off in TUNING_OFFSETS_HZ for snr in (0.0, 5.0)]
    specs = []
    for c, (wpm, off, snr) in zip(_bin_centers(len(cases), 51), cases):
        start = _start(rng)
        specs.append(SignalSpec(_text(rng, wpm, 58.0 - start), round(c + off, 3), wpm, snr, start,
                                tag=f"offset {off:g} Hz {wpm:g} wpm"))
    offsets = Recording(f"F-offset-s{seed}", "F tuning", 48000, 60.0, 1000 * seed + 60, True, specs)
    rng = np.random.default_rng([seed, 6, 1])
    drifts = [d for d in DRIFT_HZ_PER_S for _ in range(2)]
    specs = []
    for c, d in zip(_bin_centers(len(drifts), 51), drifts):
        start = _start(rng)
        specs.append(SignalSpec(_text(rng, 25.0, 28.0 - start), round(c, 3), 25.0, 5.0, start, drift_hz_per_s=d,
                                tag=f"drift {d:g} Hz/s"))
    drift = Recording(f"F-drift-s{seed}", "F tuning", 48000, 30.0, 1000 * seed + 61, True, specs)
    return [offsets, drift]


def strong(seed: int) -> list[Recording]:
    rng = np.random.default_rng([seed, 7])
    snrs = [s for s in (30.0, 40.0, 50.0, 60.0) for _ in range(2)]
    specs = []
    for f, snr in zip(_slots(len(snrs), 5000.0, rng, BIN_HZ / 2), snrs):
        start = _start(rng)
        specs.append(SignalSpec(_text(rng, 25.0, 28.0 - start), f, 25.0, snr, start, tag=f"S500 {snr:g} dB"))
    return [Recording(f"strong-s{seed}", "strong", 48000, 30.0, 1000 * seed + 70, False, specs)]


def pauses(seed: int) -> list[Recording]:
    rng = np.random.default_rng([seed, 8])
    cases = [p for p in PAUSES_S for _ in range(2)]
    specs = []
    for f, p in zip(_slots(len(cases), 2400.0, rng, BIN_HZ / 2), cases):
        start = _start(rng)
        call = random_callsign(rng, issued_only=False)  # frozen milestone-1 evidence
        specs.append(SignalSpec(f"CQ TEST {call} {call}", f, 25.0, 15.0, start, repeats=3, pause_s=p,
                                tag=f"pause {p:g} s"))
    return [Recording(f"pauses-s{seed}", "pauses", 48000, 80.0, 1000 * seed + 80, False, specs)]


def tune_up(seed: int) -> list[Recording]:
    rng = np.random.default_rng([seed, 9])
    cases = [t for t in TUNE_UP_S for _ in range(2)]
    specs = []
    for f, t in zip(_slots(len(cases), 2400.0, rng, BIN_HZ / 2), cases):
        start = _start(rng)
        specs.append(SignalSpec(_text(rng, 25.0, 27.5 - start - t), f, 25.0, 15.0, start, tune_s=t,
                                tag=f"tune-up {t:g} s"))
    return [Recording(f"tune-up-s{seed}", "tune-up", 48000, 30.0, 1000 * seed + 90, False, specs)]


def first_sample(seed: int) -> list[Recording]:
    rng = np.random.default_rng([seed, 10])
    specs = [SignalSpec(_text(rng, 25.0, 18.0), f, 25.0, 15.0, 0.0, tag="from the first sample")
             for f in _slots(4, 3000.0, rng, BIN_HZ / 2)]
    return [Recording(f"first-sample-s{seed}", "first sample", 48000, 20.0, 1000 * seed + 100, False, specs)]


def crowded(seed: int) -> list[Recording]:
    recs = []
    for code, spacing in enumerate(CROWDED_SPACING_HZ):
        rng = np.random.default_rng([seed, 11, code])
        specs = scenario_band(rng, 25, 40.0, 48000, min_spacing_hz=spacing, span_hz=5000.0,
                              wpm_range=(10.0, 60.0), snr_range=(10.0, 30.0), issued_only=False)
        for s in specs:
            s.tag = f"spacing {spacing:g} Hz"
        recs.append(Recording(f"crowded-{spacing:g}Hz-s{seed}", "crowded", 48000, 40.0, 1000 * seed + 110 + code,
                              False, specs))
    return recs


def band(seed: int) -> list[Recording]:
    rng = np.random.default_rng([seed, 12])
    specs = scenario_band(rng, 20, 30.0, 192000, wpm_range=(10.0, 60.0), snr_range=(10.0, 60.0), issued_only=False)
    for s in specs:
        s.tag = "band"
    return [Recording(f"band-s{seed}", "band", 192000, 30.0, 1000 * seed + 120, False, specs)]


def ragchew(seed: int) -> list[Recording]:
    """Whole ragchew QSOs, both sides on one frequency at one speed and style, so only the
    text (prosigns, abbreviations, overs and the pauses between them) differs from group A."""
    rng = np.random.default_rng([seed, 13])
    points = [snr for snr in RAGCHEW_SNR_DB for _ in range(2)]
    specs = []
    for f, snr in zip(_slots(len(points), 1500.0, rng, BIN_HZ / 2), points):
        a, b = random_operator(rng, issued_only=False), random_operator(rng, issued_only=False)  # frozen evidence
        senders = [Sender(a.call, 25.0, "paddle"), Sender(b.call, 25.0, "paddle")]
        specs.append(qso_spec(ragchew_overs(rng, a, b), senders, f, snr, _start(rng), tag="ragchew 25 wpm"))
    noise_seed = 1000 * seed + 130
    return [Recording(f"G-ragchew-s{seed}", "G ragchew", 48000, _fitted_duration(specs, noise_seed), noise_seed,
                      True, specs)]


def _qso(rng, f: float, offset_hz: float, tag: str) -> SignalSpec:
    """A whole ragchew by two operators with their own speeds (QSO_WPM_RANGE), styles
    (VE3NEA's mix) and imbalances; the answering one offset_hz away, -6 ... +6 dB re the
    caller's key-down power; the caller at S500 = 15 dB."""
    a, b = random_operator(rng, issued_only=False), random_operator(rng, issued_only=False)  # frozen evidence
    senders = [Sender(op.call, round(float(rng.uniform(*QSO_WPM_RANGE)), 1), draw_style(rng),
                      round(draw_imbalance_dits(rng), 3)) for op in (a, b)]
    senders[1].offset_hz = offset_hz
    senders[1].relative_db = round(float(rng.uniform(-6.0, 6.0)), 1)
    return qso_spec(ragchew_overs(rng, a, b), senders, f, 15.0, _start(rng), tag=tag)


def two_station_qso(seed: int) -> list[Recording]:
    """Whole ragchew QSOs as a listener hears them, in three regimes of the answering
    station's offset (qso_regime): on the grid QSO_OFFSETS_HZ, 2 QSOs each, through the
    detector and again with oracle channels (the front end's turnover apart from
    detection); and 12 QSOs with offsets drawn from generate.ANSWER_OFFSET_BANDS_HZ.
    Each is also scored with one label per station."""
    rng = np.random.default_rng([seed, 14])
    offsets = [df for df in QSO_OFFSETS_HZ for _ in range(2)]
    specs = [_qso(rng, f, df, f"{qso_regime(df)}, offset {df:g} Hz")
             for f, df in zip(_slots(len(offsets), 2400.0, rng, BIN_HZ / 2), offsets)]
    noise_seed = 1000 * seed + 140
    duration = _fitted_duration(specs, noise_seed)
    grid = Recording(f"H-qso-s{seed}", "H two-station QSO", 48000, duration, noise_seed, False, specs, True)
    oracle = Recording(f"H-qso-oracle-s{seed}", "H two-station QSO, oracle", 48000, duration, noise_seed, True,
                       specs, True)
    rng = np.random.default_rng([seed, 15])
    specs = []
    for f in _slots(12, 2400.0, rng, BIN_HZ / 2):
        df = draw_answer_offset_hz(rng)
        specs.append(_qso(rng, f, df, f"{qso_regime(df)}, drawn offset"))
    noise_seed = 1000 * seed + 141
    drawn = Recording(f"H-qso-drawn-s{seed}", "H two-station QSO", 48000, _fitted_duration(specs, noise_seed),
                      noise_seed, False, specs, True)
    return [grid, oracle, drawn]


def farnsworth(seed: int) -> list[Recording]:
    """Farnsworth spacing (keying.farnsworth_gap_s): character and word gaps stretched to the
    overall speed, elements at the character speed. Two stations per (speeds, S500) point, one
    recording per keying style, filler text, 180 s. T_g/T = 7.84, 3.11, 3.43, 2.02 for the rows
    (derived)."""
    recs = []
    for code, keying in enumerate(FARNSWORTH_KEYING):
        rng = np.random.default_rng([seed, 16, code])
        combos = [(c, s, snr) for c, s in FARNSWORTH_ROWS for snr in FARNSWORTH_SNR_DB for _ in range(2)]
        specs = []
        for f, (c, s, snr) in zip(_slots(len(combos), 1200.0, rng, BIN_HZ / 2), combos):
            start = _start(rng)
            # Sized at the overall speed: VE3NEA text has about PARIS's ratio of gap to element units
            # (4.31 to 7.08 per character against 19 to 31), so it runs about 60/s s per PARIS word;
            # the paddle slack (0.7) covers the rest.
            specs.append(SignalSpec(_filler(rng, s, 178.0 - start, "paddle"), f, c, snr, start, keying=keying,
                                    farnsworth_wpm=s, tag=f"farnsworth {c:g}/{s:g} wpm {keying}"))
        recs.append(Recording(f"I-farnsworth-{keying}-s{seed}", "I Farnsworth", 48000, 180.0,
                              1000 * seed + 150 + code, True, specs))
    return recs


# ----------------------------------------------------------------------------------------------------------------------
# The jittered development set (docs/plans/2026-10-06-development-set-redesign.md, task D1): groups A2 ... I2 and S2.
# Every condition is a jittered grid (jitter.py): each signal's value is drawn uniformly within its cell (in ln for
# speeds and f_D), from a generator seeded by (seed, group, its cells, its replicate), so a signal's draws do not depend
# on per_cell or on the other signals. Every drawn value is recorded in the label file (SignalSpec.design, written as
# "design") with its cell number and the cell's range; a value drawn from one range is cell 1 of a one-cell Cells.
# Values are not rounded (rounding could move a value across its cell's edge). S500 is dB SNR in 500 Hz throughout.
# Recording names start with the group letter and a 2; experiments.DEV2 selects seed 1 of the oracle ones.

DEV2_TEXT_CHARS = 100        # characters per signal, spaces counted, a prosign one character (plan principle 4)
DEV2_TEXT_TOLERANCE = 5      # +/- characters
PARIS_S_PER_CHAR_PER_WPM = 12.0  # PARIS: 60/WPM s per 5-character word, space counted, so 12/WPM s per character
DEV2_MAX_STATIONS = 32       # stations per recording at DEV2_SLOT_HZ (as group A): within +/-18.6 kHz of 48 kHz's
DEV2_SLOT_HZ = 1200.0        # +/-21.6 kHz span (check_recording), slots jittered by +/- half a bin
DEV2_BIN_SLOT_BINS = 51      # group F2: exact FFT-bin centers 51 bins (1195.3 Hz) apart, as group F
DEV2_SAMPLE_RATE = 48000
# Noise seeds 10^6 x seed + 10^4 x group code + the group's recording number: apart from every old suite's (1000 x seed
# + at most 161) and from each other's (the A2 detector copies share their oracle recordings' noise, as group H's do).
DEV2_SEED_BASE = 1_000_000
DEV2_GROUP_SEED = 10_000
# Signals per cell by default (the plan sets A2's pilot value, 4; the others are this task's choice, sized to give each
# group's main comparison tens of signals per cell of interest; task D3's pilot scales them).
DEV2_PER_CELL = {"A2": 4, "B2": 2, "C2": 2, "D2": 3, "E2": 3, "F2": 2, "G2": 2, "H2": 2, "I2": 2}
S500_UNIT = SNR_CELLS.unit
FADING2_CELLS = Cells((0.05, 0.2, 0.6, 2.0, 5.0), "log", "Hz (f_D, 2 sigma)")
FADING2_SNR_CELLS = Cells((0.0, 10.0, 20.0), "linear", S500_UNIT)
FIST2_SNR_CELLS = Cells((2.0, 8.0, 14.0, 20.0), "linear", S500_UNIT)
FIST2_IMBALANCE = Cells((-0.1, 0.1), "linear", "dits")
SPEED2_FACTOR = Cells((1.3, 2.0), "log", "ratio of speeds")
SPEED2_SNR = Cells((10.0, 20.0), "linear", S500_UNIT)
SPEED2_DIRECTIONS = ("up", "down")
SPEED2_PROFILES = ("step", "ramp")
QRM2_OFFSET_CELLS = Cells((0.0, 25.0, 60.0, 120.0), "linear", "Hz (neighbor above the wanted signal)")
QRM2_RELATIVE = Cells((-6.0, 12.0), "linear", "dB relative to the wanted key-down power")
QRM2_SNR = Cells((8.0, 14.0), "linear", S500_UNIT)
TUNING2_OFFSET = Cells((0.0, 12.0), "linear", "Hz above the FFT bin center (23.4375 Hz bins)")
# F2's drift as the total excursion over the signal, 0-40 Hz (controller's ruling, 2026-10-06: a rate up to 2 Hz/s moved
# a slow signal's carrier up to about 300 Hz, outside the channel; the test is following within the channel). Cells
# (heuristic): within the oracle anchor's +/-12 Hz, up to about one bin (23.4 Hz), up to 40 Hz. The rate follows from
# the signal's own keying time (first key-down to last key-up).
TUNING2_EXCURSION = Cells((0.0, 12.0, 25.0, 40.0), "linear", "Hz (total drift over the signal's keying time)")
TUNING2_SNR = Cells((0.0, 10.0), "linear", S500_UNIT)
QSO2_SNR = Cells((10.0, 20.0), "linear", S500_UNIT + " (the caller)")
QSO2_RELATIVE = Cells((-6.0, 6.0), "linear", "dB relative to the caller's key-down power")
# G2: the answering station within the zero-beat band (generate.ANSWER_OFFSET_BANDS_HZ's first band), so one track on
# every path (Envelope: within 2 bins; Matched and bank: below D_ch = 47 Hz) and within the oracle anchor's +/-12 Hz.
QSO2_SAME_OFFSET = Cells((0.0, 10.0), "linear", "Hz (answering station above the caller)")
# H2: 200-300 Hz apart, so two tracks on every path (from 93.9 Hz on) and, with oracle channels, each station at least
# 18.0 dB below the other's channel passband (measured: -18.0 dB relative to the passband at 200 Hz, appendix A.7).
QSO2_SEPARATE_OFFSET = Cells((200.0, 300.0), "linear", "Hz (answering station above the caller)")
FARNSWORTH2_CHAR = Cells((18.0, 25.0, 33.0), "log", "WPM (character speed)")
FARNSWORTH2_OVERALL = Cells((5.0, 8.0, 12.0, 16.0), "log", "WPM (overall speed)")
FARNSWORTH2_SNR = Cells((2.0, 8.0, 14.0, 20.0), "linear", S500_UNIT)
STRETCH2_FACTOR = 2.0        # S2: A2's speed-cell-5 signals stretched in time by exactly 2 ...
STRETCH2_SNR_DB = 10.0 * math.log10(STRETCH2_FACTOR)  # ... with S500 3.01 dB lower: the same energy per dit (derived)
STRETCH2_FROM_CELL = 5       # 20.10-25.30 WPM, stretched to 10.05-12.65 WPM
SPEED_MIN_WPM, SPEED_MAX_WPM = SPEED_CELLS.edges[0], SPEED_CELLS.edges[-1]
NOT_A_CELL = None            # the cell of a value drawn from a distribution rather than a cell
STYLE_MIX_TEXT = "VE3NEA's mix: " + ", ".join(f"{name} {p:.2f}" for name, p in VE3NEA_STYLE_MIX)
IMBALANCE_TEXT = "normal, mean 0, standard deviation 0.1 dit (VE3NEA's per-operator imbalance)"


def text_chars(text: str) -> int:
    """Characters as the plan counts them: spaces counted, a prosign token ("<BT>") one character."""
    return len(symbols(text))


def text_100(rng, chars: int = DEV2_TEXT_CHARS, tolerance: int = DEV2_TEXT_TOLERANCE) -> str:
    """VE3NEA-statistics random text (messages.random_text) of chars +/- tolerance characters (text_chars): of 70
    drawn words (about 284 characters at his mean of 3.06 characters a word), the prefix of whole words whose length is
    closest to chars (the shorter on a tie); drawn again from the same generator in the rare case that none lies within
    the tolerance (a long word straddling the bound)."""
    while True:
        words = random_text(rng, 70).split()
        n, best = 0, None
        for k, word in enumerate(words):
            n += text_chars(word) + (1 if k else 0)
            if best is None or abs(n - chars) < abs(best[1] - chars):
                best = (k + 1, n)
            if n > chars + tolerance:
                break
        if best is not None and abs(best[1] - chars) <= tolerance:
            return " ".join(words[:best[0]])


def nominal_duration_s(text: str, wpm: float) -> float:
    """The keying time of text at wpm on PARIS's average, 12/WPM s per character (spaces counted), s. A signal's
    recording time is its start offset plus its keying time; recordings are sized from the actual plan
    (_fitted_duration), which differs from this by the text's own mix of characters and the keying style."""
    return PARIS_S_PER_CHAR_PER_WPM / wpm * text_chars(text)


def _signal_rng(seed: int, code: int, *key: int) -> np.random.Generator:
    """One signal's generator: (seed, 100 + group code, 0, its cell numbers ..., its replicate). numpy's SeedSequence
    pads short entropy with zeros ([a, b, c] seeds as [a, b, c, 0]), so two keys must never differ only by trailing
    zeros; the 100 + code in the second word keeps these keys apart from every old suite's and from _pack's."""
    return np.random.default_rng([seed, 100 + code, 0, *key])


def _pack(batches, *, prefix: str, group: str, seed: int, code: int, oracle: bool = True,
          station_labels: bool = False, bin_slots: bool = False) -> list[Recording]:
    """Places units of signals in recordings. batches: [(name, units)], one batch per cell of the condition that
    sets the signals' lengths (a speed cell), so that a recording's channels last about as long as its signals; a unit
    is a list of SignalSpecs whose freq_offset_hz is relative to the unit's slot (one signal; a wanted signal at 0 Hz
    and its neighbor; one QSO). Each batch is split into the fewest recordings of at most DEV2_MAX_STATIONS units, as
    even as possible; within a recording the units' order is shuffled (so no condition is tied to a frequency) and the
    units take slots DEV2_SLOT_HZ apart around 0 Hz, each moved by a uniform offset within +/- half a bin (bin_slots:
    exact FFT-bin centers DEV2_BIN_SLOT_BINS bins apart, for group F2's offsets from the bin center). A recording lasts
    until 2 s after its last signal ends, rounded up to whole seconds. Names: <prefix>-<batch>-<part>-s<seed>."""
    recs = []
    number = 0
    for batch, units in batches:
        if not units:
            continue
        parts = math.ceil(len(units) / DEV2_MAX_STATIONS)
        for part, chunk in enumerate(np.array_split(np.arange(len(units)), parts)):
            rng = np.random.default_rng([seed, 100 + code, 1, number])
            order = [int(i) for i in rng.permutation(chunk)]
            slots = (_bin_centers(len(order), DEV2_BIN_SLOT_BINS) if bin_slots
                     else _slots(len(order), DEV2_SLOT_HZ, rng, BIN_HZ / 2))
            specs = [replace(s, freq_offset_hz=f + s.freq_offset_hz) for f, i in zip(slots, order) for s in units[i]]
            noise_seed = DEV2_SEED_BASE * seed + DEV2_GROUP_SEED * code + number
            recs.append(Recording(f"{prefix}-{batch}-{part}-s{seed}", group, DEV2_SAMPLE_RATE,
                                  _fitted_duration(specs, noise_seed), noise_seed, oracle, specs, station_labels))
            number += 1
    return recs


def _per_cell(group: str, per_cell: int | None) -> int:
    n = DEV2_PER_CELL[group] if per_cell is None else int(per_cell)
    if n < 1:
        raise ValueError(f"{group}: per_cell must be at least 1, not {n}")
    return n


def _distribution(value, text: str) -> dict:
    """A drawn value that has no cell (a style or an imbalance drawn from a distribution), as the labels record it."""
    return {"value": value, "cell": NOT_A_CELL, "distribution": text}


def sensitivity2(seed: int, per_cell: int | None = None) -> list[Recording]:
    """A2, sensitivity: white noise, machine keying, 10 speed cells x 14 S500 cells (-8 ... +20 dB), per_cell signals
    per cell (default 4, the pilot's), each 100 +/- 5 characters of VE3NEA-statistics text, starting 0.5-2 s in. One
    batch per speed cell (56 signals at 4 per cell: 2 recordings of 28)."""
    n = _per_cell("A2", per_cell)
    batches = []
    for v in SPEED_CELLS.numbers:
        lo, hi = SPEED_CELLS.bounds(v)
        units = []
        for k in SNR_CELLS.numbers:
            for rep in range(n):
                rng = _signal_rng(seed, 1, v, k, rep)
                wpm, d_wpm = pick(SPEED_CELLS, v, rng)
                snr, d_snr = pick(SNR_CELLS, k, rng)
                text = text_100(rng)
                units.append([SignalSpec(text, 0.0, wpm, snr, _start(rng), tag=f"speed cell {v} ({lo:.2f}-{hi:.2f} WPM)",
                                         **D17_EDGES,
                                         design={"group": "A2", "speed_wpm": d_wpm, "s500_db": d_snr})])
        batches.append((f"c{v:02d}", units))
    return _pack(batches, prefix="A2-awgn", group="A2 sensitivity", seed=seed, code=1)


def sensitivity2_detector(seed: int, per_cell: int | None = None) -> list[Recording]:
    """A2 through the detector path (detection recall against S500 per speed cell): each A2 recording again, the same
    signals and noise (the same noise seed, so the same samples), decoded without oracle channels. Not in DEV2."""
    return [Recording(r.name.replace("A2-awgn-", "A2-detector-"), "A2 sensitivity, detector", r.sample_rate,
                      r.duration_s, r.noise_seed, False, r.specs) for r in sensitivity2(seed, per_cell)]


def stretch2_source(name: str) -> str | None:
    """The A2 recording (or result) name an S2 recording copies ("S2-stretch-c05-0-s1" -> "A2-awgn-c05-0-s1"); None
    for any other name."""
    return "A2-awgn-" + name[len("S2-stretch-"):] if name.startswith("S2-stretch-") else None


def stretch2(seed: int, per_cell: int | None = None) -> list[Recording]:
    """S2, the stretch test (time-base invariance, paired; as B9's group S): every A2 recording of speed cell 5
    (20.10-25.30 WPM) again, each signal at exactly half its speed (10.05-12.65 WPM) with the same text, frequency and
    first-mark time, S500 lowered by 10 log10(2) = 3.01 dB and its raised-cosine edges twice as long (5 ms to 10 ms), so
    its envelope is exactly the original's in a time base 2 times slower and its energy per dit relative to the noise
    density is unchanged (derived). The recording lasts twice the original's; the noise is new. per_cell: A2's. The
    labels record the stretched values with the A2 cells' ranges stretched alike (speed range halved, S500 range 3.01 dB
    lower), the cell numbers of the A2 originals, and the source recording and signal."""
    recs = []
    prefix = f"A2-awgn-c{STRETCH2_FROM_CELL:02d}-"
    for rec in sensitivity2(seed, per_cell):
        if not rec.name.startswith(prefix):
            continue
        part = int(rec.name[len(prefix):].split("-")[0])
        specs = []
        for i, s in enumerate(rec.specs):
            d_wpm, d_snr = s.design["speed_wpm"], s.design["s500_db"]
            design = {"group": "S2", "source": rec.name, "source_index": i, "stretch_factor": STRETCH2_FACTOR,
                      "speed_wpm": {**d_wpm, "value": s.wpm / STRETCH2_FACTOR,
                                    "range": [x / STRETCH2_FACTOR for x in d_wpm["range"]], "source_value": s.wpm},
                      "s500_db": {**d_snr, "value": s.snr_db - STRETCH2_SNR_DB,
                                  "range": [x - STRETCH2_SNR_DB for x in d_snr["range"]], "source_value": s.snr_db}}
            specs.append(SignalSpec(s.text, s.freq_offset_hz, s.wpm / STRETCH2_FACTOR, s.snr_db - STRETCH2_SNR_DB,
                                    s.start_s, edge_s=s.edge_s * STRETCH2_FACTOR,  # D17's edges x 2 (Ruling 62)
                                    edge_placement=s.edge_placement,
                                    tag=f"speed cell {STRETCH2_FROM_CELL} stretched by {STRETCH2_FACTOR:g}",
                                    design=design))
        recs.append(Recording(rec.name.replace("A2-awgn-", "S2-stretch-"), "S2 stretch", rec.sample_rate,
                              rec.duration_s * STRETCH2_FACTOR,
                              DEV2_SEED_BASE * seed + DEV2_GROUP_SEED * 11 + part, True, specs))
    return recs


def fading2(seed: int, per_cell: int | None = None) -> list[Recording]:
    """B2, Rayleigh fading with VE3NEA's Butterworth Doppler spectrum: 10 speed cells x 4 f_D cells (0.05-0.2, 0.2-0.6,
    0.6-2, 2-5 Hz, drawn in ln f_D) x 2 S500 cells (0-10, 10-20 dB), per_cell signals per cell (default 2: 160 signals,
    40 per f_D and S500 cell). Each signal's keying style from VE3NEA's mix and its imbalance from his distribution
    (recorded, without a cell), his 2 ms centered edges. One batch per speed cell."""
    n = _per_cell("B2", per_cell)
    batches = []
    for v in SPEED_CELLS.numbers:
        units = []
        for fc in FADING2_CELLS.numbers:
            for k in FADING2_SNR_CELLS.numbers:
                for rep in range(n):
                    rng = _signal_rng(seed, 2, v, fc, k, rep)
                    wpm, d_wpm = pick(SPEED_CELLS, v, rng)
                    f_d, d_fd = pick(FADING2_CELLS, fc, rng)
                    snr, d_snr = pick(FADING2_SNR_CELLS, k, rng)
                    keying = draw_style(rng)
                    imbalance = draw_imbalance_dits(rng)
                    design = {"group": "B2", "speed_wpm": d_wpm, "fading_hz": d_fd, "s500_db": d_snr,
                              "keying": _distribution(keying, STYLE_MIX_TEXT),
                              "imbalance_dits": _distribution(imbalance, IMBALANCE_TEXT)}
                    units.append([SignalSpec(text_100(rng), 0.0, wpm, snr, _start(rng), keying=keying,
                                             imbalance_dits=imbalance, fading_hz=f_d, fading_shape="butterworth",
                                             edge_s=VE3NEA_EDGE_S, edge_placement="centered",
                                             tag=f"fD cell {fc} ({FADING2_CELLS.bounds(fc)[0]:g}-"
                                                 f"{FADING2_CELLS.bounds(fc)[1]:g} Hz)", design=design)])
        batches.append((f"c{v:02d}", units))
    return _pack(batches, prefix="B2-fading", group="B2 fading", seed=seed, code=2)


def fists2(seed: int, per_cell: int | None = None) -> list[Recording]:
    """C2, keying styles: 5 styles x 10 speed cells x 3 S500 cells (2-8, 8-14, 14-20 dB), per_cell signals per cell
    (default 2: 300 signals, 60 per style), each with an imbalance drawn uniformly from -0.1 to +0.1 dit. One batch
    per speed cell (30 signals at 2 per cell)."""
    n = _per_cell("C2", per_cell)
    batches = []
    for v in SPEED_CELLS.numbers:
        units = []
        for sc, keying in enumerate(FIST_STYLES, start=1):
            for k in FIST2_SNR_CELLS.numbers:
                for rep in range(n):
                    rng = _signal_rng(seed, 3, v, sc, k, rep)
                    wpm, d_wpm = pick(SPEED_CELLS, v, rng)
                    snr, d_snr = pick(FIST2_SNR_CELLS, k, rng)
                    imbalance, d_imb = pick(FIST2_IMBALANCE, 1, rng)
                    design = {"group": "C2", "speed_wpm": d_wpm, "s500_db": d_snr, "imbalance_dits": d_imb,
                              "keying": {"value": keying, "cell": sc, "cells": list(FIST_STYLES)}}
                    units.append([SignalSpec(text_100(rng), 0.0, wpm, snr, _start(rng), keying=keying,
                                             imbalance_dits=imbalance, tag=keying, **D17_EDGES, design=design)])
        batches.append((f"c{v:02d}", units))
    return _pack(batches, prefix="C2-fists", group="C2 fists", seed=seed, code=3)


def speed2(seed: int, per_cell: int | None = None) -> list[Recording]:
    """D2, speed changes: from each speed cell, up or down by a factor drawn in ln from 1.3 to 2.0, as a step (at the
    middle word) or a ramp (linear per word), S500 10-20 dB; per_cell signals per (cell, direction, profile)
    (default 3). Both speeds stay within 8-80 WPM: where part of a cell cannot change by 1.3 (up: above
    80/1.3 = 61.54 WPM; down: below 8 x 1.3 = 10.40 WPM) the speed is drawn from the rest of the cell, and the factor
    is drawn from 1.3 to the smaller of 2.0 and the factor that reaches the edge (both recorded as drawn_within); a
    (cell, direction) with no such part is left out (cell 1 down, cell 10 up): 36 combinations, 108 signals at 3. The
    end speed is recorded with its speed cell. One batch per starting speed cell; texts timed at both speeds."""
    n = _per_cell("D2", per_cell)
    f_lo, f_hi = SPEED2_FACTOR.edges
    batches = []
    for v in SPEED_CELLS.numbers:
        lo, hi = SPEED_CELLS.bounds(v)
        units = []
        for dc, direction in enumerate(SPEED2_DIRECTIONS, start=1):
            within = (0.0, SPEED_MAX_WPM / f_lo) if direction == "up" else (SPEED_MIN_WPM * f_lo, math.inf)
            if max(lo, within[0]) > min(hi, within[1]):
                continue
            for pc, profile in enumerate(SPEED2_PROFILES, start=1):
                for rep in range(n):
                    rng = _signal_rng(seed, 4, v, dc, pc, rep)
                    restricted = within[0] > lo or within[1] < hi
                    wpm, d_wpm = pick(SPEED_CELLS, v, rng, within if restricted else None)
                    reach = SPEED_MAX_WPM / wpm if direction == "up" else wpm / SPEED_MIN_WPM
                    factor, d_f = pick(SPEED2_FACTOR, 1, rng, (f_lo, reach) if reach < f_hi else None)
                    end = min(wpm * factor, SPEED_MAX_WPM) if direction == "up" else max(wpm / factor, SPEED_MIN_WPM)
                    snr, d_snr = pick(SPEED2_SNR, 1, rng)
                    design = {"group": "D2", "speed_wpm": d_wpm, "factor": d_f, "s500_db": d_snr,
                              "end_speed_wpm": record(SPEED_CELLS, SPEED_CELLS.cell_of(end), end),
                              "direction": {"value": direction, "cell": dc, "cells": list(SPEED2_DIRECTIONS)},
                              "profile": {"value": profile, "cell": pc, "cells": list(SPEED2_PROFILES)}}
                    units.append([SignalSpec(text_100(rng), 0.0, wpm, snr, _start(rng), wpm_end=end,
                                             speed_profile=profile, tag=f"{profile} {direction}", **D17_EDGES,
                                             design=design)])
        batches.append((f"c{v:02d}", units))
    return _pack(batches, prefix="D2-speed", group="D2 speed changes", seed=seed, code=4)


def interference2(seed: int, per_cell: int | None = None) -> list[Recording]:
    """E2, a neighbor station: 10 speed cells x 3 offset cells (0-25, 25-60, 60-120 Hz, the neighbor above the wanted
    signal), per_cell wanted signals per cell (default 3: 90). The wanted signal at S500 8-14 dB; the neighbor (not
    scored) at -6 to +12 dB relative to the wanted key-down power, its speed cell drawn uniformly from the 10 and its
    speed within that cell, machine keying, starting with the wanted signal and keying VE3NEA-statistics text for as
    long as the wanted signal's text lasts at exact timing (whole words, so it may end early: its coverage, keying
    time over the wanted's, is recorded). The neighbor's values are recorded in the wanted signal's labels. One batch
    per wanted speed cell."""
    n = _per_cell("E2", per_cell)
    batches = []
    for v in SPEED_CELLS.numbers:
        units = []
        for oc in QRM2_OFFSET_CELLS.numbers:
            for rep in range(n):
                rng = _signal_rng(seed, 5, v, oc, rep)
                wpm, d_wpm = pick(SPEED_CELLS, v, rng)
                offset, d_off = pick(QRM2_OFFSET_CELLS, oc, rng)
                relative, d_rel = pick(QRM2_RELATIVE, 1, rng)
                snr, d_snr = pick(QRM2_SNR, 1, rng)
                nv = int(rng.integers(1, len(SPEED_CELLS) + 1))
                n_wpm, d_nwpm = pick(SPEED_CELLS, nv, rng)
                text = text_100(rng)
                start = _start(rng)
                design = {"group": "E2", "speed_wpm": d_wpm, "s500_db": d_snr, "offset_hz": d_off,
                          "neighbor_relative_db": d_rel,
                          "neighbor_speed_wpm": {**d_nwpm, "cell_drawn": "uniformly from the 10 speed cells"}}
                wanted = SignalSpec(text, 0.0, wpm, snr, start,
                                    tag=f"offset cell {oc} ({QRM2_OFFSET_CELLS.bounds(oc)[0]:g}-"
                                        f"{QRM2_OFFSET_CELLS.bounds(oc)[1]:g} Hz)", **D17_EDGES, design=design)
                wanted_s = keying_intervals(text, wpm)[-1][1]
                neighbor_text = _filler(rng, n_wpm, wanted_s, "machine")
                design["neighbor_coverage"] = {
                    "value": keying_intervals(neighbor_text, n_wpm)[-1][1] / wanted_s, "cell": NOT_A_CELL,
                    "derived": "the neighbor's keying time over the wanted signal's (both exact timing): whole "
                               "words, so it can end early"}
                units.append(with_interferer(wanted, offset, relative, n_wpm, neighbor_text))
        batches.append((f"c{v:02d}", units))
    return _pack(batches, prefix="E2-qrm", group="E2 interference", seed=seed, code=5)


def tuning2(seed: int, per_cell: int | None = None) -> list[Recording]:
    """F2, tuning: 10 speed cells x an offset from the FFT bin center drawn from 0-12 Hz (each signal at an exact bin
    center plus its offset), per_cell signals per speed cell; and 10 speed cells x 3 drift-excursion cells
    (TUNING2_EXCURSION: 0-12, 12-25, 25-40 Hz, the total frequency change over the signal; controller's ruling),
    per_cell signals per cell, each signal's rate its excursion over its own keying time, first key-down to last
    key-up (machine keying, so exactly keying_intervals'), recorded as derived. S500 0-10 dB. Default per_cell 2: 20
    offset and 60 drift signals. One batch per speed cell; F2-offset and F2-drift recordings."""
    n = _per_cell("F2", per_cell)
    offsets, drifts = [], []
    for v in SPEED_CELLS.numbers:
        units = []
        for rep in range(n):
            rng = _signal_rng(seed, 6, v, rep)
            wpm, d_wpm = pick(SPEED_CELLS, v, rng)
            offset, d_off = pick(TUNING2_OFFSET, 1, rng)
            snr, d_snr = pick(TUNING2_SNR, 1, rng)
            units.append([SignalSpec(text_100(rng), offset, wpm, snr, _start(rng), tag="offset from the bin center",
                                     **D17_EDGES,
                                     design={"group": "F2", "speed_wpm": d_wpm, "offset_hz": d_off, "s500_db": d_snr})])
        offsets.append((f"c{v:02d}", units))
        units = []
        for ec in TUNING2_EXCURSION.numbers:
            for rep in range(n):
                rng = _signal_rng(seed, 7, v, ec, rep)
                wpm, d_wpm = pick(SPEED_CELLS, v, rng)
                excursion, d_exc = pick(TUNING2_EXCURSION, ec, rng)
                snr, d_snr = pick(TUNING2_SNR, 1, rng)
                text = text_100(rng)
                keyed = keying_intervals(text, wpm)
                keying_s = keyed[-1][1] - keyed[0][0]
                drift = excursion / keying_s
                design = {"group": "F2", "speed_wpm": d_wpm, "drift_excursion_hz": d_exc, "s500_db": d_snr,
                          "drift_hz_per_s": {"value": drift, "cell": NOT_A_CELL, "keying_time_s": keying_s,
                                             "derived": "drift_excursion_hz over the keying time, first key-down "
                                                        "to last key-up, Hz/s"}}
                lo, hi = TUNING2_EXCURSION.bounds(ec)
                units.append([SignalSpec(text, 0.0, wpm, snr, _start(rng), drift_hz_per_s=drift,
                                         tag=f"drift cell {ec} ({lo:g}-{hi:g} Hz over the signal)", **D17_EDGES,
                                         design=design)])
        drifts.append((f"c{v:02d}", units))
    return (_pack(offsets, prefix="F2-offset", group="F2 tuning", seed=seed, code=6, bin_slots=True)
            + _pack(drifts, prefix="F2-drift", group="F2 tuning", seed=seed, code=7, bin_slots=True))


def _qso2(rng, caller_cell: int, offsets: Cells, group: str, tag: str, issued_only: bool = False,
          edges: dict | None = None) -> SignalSpec:
    """A whole ragchew (messages.ragchew, as groups G and H) by two operators: the caller's speed drawn within
    caller_cell; the answering station's speed cell drawn uniformly from the 10 and its speed within it; each side's
    keying style from VE3NEA's mix and its imbalance from his distribution; the answering station offsets (cell 1)
    above the caller, at -6 to +6 dB relative to the caller's key-down power; the caller at S500 10-20 dB.
    issued_only: random_operator's; False for DEV2, frozen as generated (the coordinator's ruling, 2026-11-28), True for
    D1b's copies (d1b_qso_suite). edges: the keying edges' SignalSpec fields, D17_EDGES (DEV2e) when None."""
    edges = D17_EDGES if edges is None else edges
    a, b = random_operator(rng, issued_only), random_operator(rng, issued_only)
    wpm_a, d_a = pick(SPEED_CELLS, caller_cell, rng)
    cell_b = int(rng.integers(1, len(SPEED_CELLS) + 1))
    wpm_b, d_b = pick(SPEED_CELLS, cell_b, rng)
    styles = [draw_style(rng), draw_style(rng)]
    imbalances = [draw_imbalance_dits(rng), draw_imbalance_dits(rng)]
    offset, d_off = pick(offsets, 1, rng)
    relative, d_rel = pick(QSO2_RELATIVE, 1, rng)
    snr, d_snr = pick(QSO2_SNR, 1, rng)
    senders = [Sender(a.call, wpm_a, styles[0], imbalances[0]),
               Sender(b.call, wpm_b, styles[1], imbalances[1], offset_hz=offset, relative_db=relative)]
    design = {"group": group, "speed_wpm": d_a,
              "answer_speed_wpm": {**d_b, "cell_drawn": "uniformly from the 10 speed cells"},
              "keying": _distribution(styles[0], STYLE_MIX_TEXT),
              "answer_keying": _distribution(styles[1], STYLE_MIX_TEXT),
              "imbalance_dits": _distribution(imbalances[0], IMBALANCE_TEXT),
              "answer_imbalance_dits": _distribution(imbalances[1], IMBALANCE_TEXT),
              "answer_offset_hz": d_off, "answer_relative_db": d_rel, "s500_db": d_snr}
    return qso_spec(ragchew_overs(rng, a, b), senders, 0.0, snr, _start(rng), tag=tag, **edges, design=design)


def _qsos2(seed: int, per_cell: int | None, group: str, code: int, offsets: Cells, prefix: str, name: str,
           tag: str, per_station: bool, issued_only: bool = False, edges: dict | None = None) -> list[Recording]:
    n = _per_cell(group, per_cell)
    batches = [(f"c{v:02d}", [[_qso2(_signal_rng(seed, code, v, rep), v, offsets, group, tag, issued_only, edges)]
                              for rep in range(n)])
               for v in SPEED_CELLS.numbers]
    recs = _pack(batches, prefix=prefix, group=name, seed=seed, code=code)
    return [replace(r, per_station_only=per_station) for r in recs]


def qso2_same_track(seed: int, per_cell: int | None = None) -> list[Recording]:
    """G2, overs and turnovers on one track: whole QSOs (_qso2), the answering station 0-10 Hz above the caller (one
    track on every path, within the oracle anchor), per_cell QSOs per caller speed cell (default 2: 20 QSOs), oracle
    channels, scored against one label per QSO (the same-track view). One batch per caller speed cell. A QSO is not
    100 characters: it is a whole ragchew, about 680 characters (measured over 50 drawn QSOs: 364 the caller's, 317
    the answering station's on average)."""
    return _qsos2(seed, per_cell, "G2", 8, QSO2_SAME_OFFSET, "G2-qso", "G2 QSO, same track", "same track", False)


def qso2_separate_tracks(seed: int, per_cell: int | None = None) -> list[Recording]:
    """H2, overs and turnovers on two tracks: whole QSOs (_qso2), the answering station 200-300 Hz above the caller
    (two tracks on every path; with oracle channels each station 18 dB or more down in the other's channel),
    per_cell QSOs per caller speed cell (default 2: 20 QSOs), oracle channels. Only the labels per station are
    written, as each recording's one labels file, and scored (the separate-track view; controller's ruling: a per-QSO
    label cannot fit, the answering station being outside the caller's channel, so it gets no channel). One batch per
    caller speed cell."""
    return _qsos2(seed, per_cell, "H2", 9, QSO2_SEPARATE_OFFSET, "H2-qso", "H2 QSO, separate tracks",
                  "separate tracks", True)


def d1b_qso_suite(seeds: int = 2) -> list[Recording]:
    """D1b's G2 and H2 files (milestone D's generated call sets, design §3.1): DEV2's G2 and H2 QSOs of seeds 1 ... seeds
    as first generated on 2026-10-06 (the files D1b was first scored on: SignalSpec's default edges, 5 ms inside the
    marks, before DEV2e's D17 edges), but with the issued-only call draw, so that a QSO without a call the FCC never
    issues is byte for byte that file and the four of seeds 1 and 2 that had one (G2-qso-c01-0-s2, G2-qso-c08-0-s2,
    H2-qso-c02-0-s1, H2-qso-c04-0-s2) carry it in its issued form. Names as DEV2's."""
    recs = []
    for seed in range(1, seeds + 1):
        recs += _qsos2(seed, None, "G2", 8, QSO2_SAME_OFFSET, "G2-qso", "G2 QSO, same track", "same track", False,
                       issued_only=True, edges={})
        recs += _qsos2(seed, None, "H2", 9, QSO2_SEPARATE_OFFSET, "H2-qso", "H2 QSO, separate tracks",
                       "separate tracks", True, issued_only=True, edges={})
    return recs


def farnsworth2(seed: int, per_cell: int | None = None) -> list[Recording]:
    """I2, Farnsworth spacing: character speed cells 18-25, 25-33 WPM x overall speed cells 5-8, 8-12, 12-16 WPM (both
    drawn in ln) x S500 cells 2-8, 8-14, 14-20 dB x keying machine and paddle (as group I), per_cell signals per cell
    (default 2: 72 signals). One batch per overall speed cell (the overall speed sets the length)."""
    n = _per_cell("I2", per_cell)
    batches = []
    for oc in FARNSWORTH2_OVERALL.numbers:
        units = []
        for cc in FARNSWORTH2_CHAR.numbers:
            for k in FARNSWORTH2_SNR.numbers:
                for kc, keying in enumerate(FARNSWORTH_KEYING, start=1):
                    for rep in range(n):
                        rng = _signal_rng(seed, 10, oc, cc, k, kc, rep)
                        char_wpm, d_c = pick(FARNSWORTH2_CHAR, cc, rng)
                        overall, d_o = pick(FARNSWORTH2_OVERALL, oc, rng)
                        snr, d_snr = pick(FARNSWORTH2_SNR, k, rng)
                        design = {"group": "I2", "speed_wpm": d_c, "farnsworth_wpm": d_o, "s500_db": d_snr,
                                  "keying": {"value": keying, "cell": kc, "cells": list(FARNSWORTH_KEYING)}}
                        units.append([SignalSpec(text_100(rng), 0.0, char_wpm, snr, _start(rng), keying=keying,
                                                 farnsworth_wpm=overall, tag=f"farnsworth {keying}", **D17_EDGES,
                                                 design=design)])
        batches.append((f"o{oc}", units))
    return _pack(batches, prefix="I2-farnsworth", group="I2 Farnsworth", seed=seed, code=10)


# N2, the noise-only group (docs/plans/2026-10-20-new-decoder-prototype-1.md, D8; owner, 2026-10-20): 100 channels x
# 360 s (10 channel-hours) of white noise, to count the false characters a decoder prints per hour of channel time
# (the standard-practice check's false-alarm measure). DEV2 has no such group, and N2 is not part of it: it is a
# suite of its own ("n2"), so DEV2's totals and analyses stay what they were.
N2_GROUP_CODE = 12                 # the next group code after DEV2's: A2 ... I2 use 1 ... 10 and S2's noise seeds 11
N2_STATIONS_PER_SPEED_CELL = 10    # x the 10 speed cells = 100 channels, _pack's 4 recordings of 25
N2_DURATION_S = 360.0              # s, every recording
N2_S500_DB = -60.0                 # dB SNR in 500 Hz: 52 dB below A2's lowest S500 (-8 dB)


def noise2(seed: int) -> list[Recording]:
    """N2, noise only (plan D8): 100 channels of white noise, 360 s each, as 4 recordings of 25 channels at DEV2's
    48 kHz and DEV2's noise (sigma 0.02 FS per complex sample, generate.DEFAULT_NOISE_SIGMA). Oracle channels open
    at the labels' frequencies, so each channel carries a labeled station, at S500 -60 dB (dB SNR in 500 Hz; its
    key-down power is 10^-6 of the noise power in 500 Hz): far below any decodable level, so every character a
    decoder prints on these channels is false, and the characters per hour of channel time are what N2 measures.

    A station is a DEV2 signal: 100 +/- 5 characters of VE3NEA-statistics text, machine keying, starting 0.5-2 s in,
    at a speed drawn in one of DEV2's ten speed cells, ten stations per cell (recorded in its labels like A2's, with
    the one fixed value, S500). _pack places them as in DEV2 (slots 1200 Hz apart around 0 Hz, each moved by up to
    half a bin, in a shuffled order within a recording) and names the recordings N2-noise-<part>-s<seed>; the units
    are ordered so that every recording holds every speed cell, two or three times. A recording lasts N2_DURATION_S
    instead of _pack's fitted length. Reproducible by seed, like DEV2's groups."""
    units = []
    for rep in range(N2_STATIONS_PER_SPEED_CELL):
        for v in SPEED_CELLS.numbers:
            rng = _signal_rng(seed, N2_GROUP_CODE, v, rep)
            wpm, d_wpm = pick(SPEED_CELLS, v, rng)
            text = text_100(rng)
            design = {"group": "N2", "speed_wpm": d_wpm,
                      "s500_db": {"value": N2_S500_DB, "cell": NOT_A_CELL, "unit": S500_UNIT,
                                  "fixed": "far below any decodable level: the station only opens the oracle channel"}}
            units.append([SignalSpec(text, 0.0, wpm, N2_S500_DB, _start(rng), tag="noise only", **D17_EDGES,
                                     design=design)])
    recs = _pack([("noise", units)], prefix="N2", group="N2 noise only", seed=seed, code=N2_GROUP_CODE)
    return [replace(r, duration_s=N2_DURATION_S) for r in recs]


def n2_suite(seeds: int = 1) -> list[Recording]:
    """The noise-only group for seeds 1 ... seeds (as dev2_suite's)."""
    return [r for seed in range(1, seeds + 1) for r in noise2(seed)]


# The groups in order, each with its builders (A2 also through the detector path; S2 takes A2's per_cell).
DEV2_BUILDERS = {"A2": (sensitivity2, sensitivity2_detector), "B2": (fading2,), "C2": (fists2,), "D2": (speed2,),
                 "E2": (interference2,), "F2": (tuning2,), "G2": (qso2_same_track,), "H2": (qso2_separate_tracks,),
                 "I2": (farnsworth2,), "S2": (stretch2,)}


def dev2_suite(seeds: int = 1, per_cell: dict | None = None, groups=None) -> list[Recording]:
    """The jittered development set, seeds 1 ... seeds (seed 1 is the development seed; 2 and 3 are held out).
    per_cell: {group: signals per cell} overriding DEV2_PER_CELL (S2 follows A2's); groups: the groups to build
    (default all, DEV2_BUILDERS' keys)."""
    per_cell = dict(per_cell or {})
    unknown = sorted(set(per_cell) - set(DEV2_PER_CELL)) + sorted(set(groups or ()) - set(DEV2_BUILDERS))
    if unknown:
        raise ValueError(f"unknown development-set group(s) {unknown}")
    recs = []
    for seed in range(1, seeds + 1):
        for group, builders in DEV2_BUILDERS.items():
            if groups is not None and group not in groups:
                continue
            for build in builders:
                recs += build(seed, per_cell.get("A2" if group == "S2" else group))
    return recs


def smoke_suite(seeds: int = 1) -> list[Recording]:
    """The recording bench/smoke.sh makes: band scenario, 8 signals, 30 s, seed 1 (noise seed 2)."""
    specs = scenario_band(np.random.default_rng(1), 8, 30.0, 192000)
    return [Recording("smoke-band", "smoke", 192000, 30.0, 2, False, specs)]


def full_suite(seeds: int = 1) -> list[Recording]:
    recs = []
    for seed in range(1, seeds + 1):
        for build in (sensitivity, fading, fists, speed, interference, tuning, ragchew, two_station_qso, farnsworth,
                      strong, pauses, tune_up, first_sample, crowded, band, stretch):
            recs += build(seed)
    return recs


SUITES = {"smoke": smoke_suite, "full": full_suite, "dev2": dev2_suite, "n2": n2_suite, "d1b-qso": d1b_qso_suite}


def check_recording(rec: Recording) -> None:
    """Raises ValueError if a signal runs past the end or lies outside the span."""
    for spec, plan in zip(rec.specs, plan_intervals(rec.specs, rec.noise_seed)):
        end = signal_end_s(spec, plan)
        if end > rec.duration_s:
            raise ValueError(f"{rec.name}: signal at {spec.freq_offset_hz} Hz ends at {end:.2f} s, "
                             f"after the recording's {rec.duration_s} s")
        if abs(spec.freq_offset_hz) + max((abs(s.offset_hz) for s in spec.senders), default=0.0) \
                > 0.45 * rec.sample_rate:
            raise ValueError(f"{rec.name}: signal at {spec.freq_offset_hz} Hz is outside the span")


def write_suite(recordings: list[Recording], out_dir: Path, suite_name: str, only: str | None = None) -> None:
    """Writes every recording (WAV plus labels) and manifest.json into out_dir. only: a regular
    expression; a recording whose name does not match it is not rewritten (its files must already
    be in out_dir from an earlier run of the same suite), but the manifest lists every recording."""
    out_dir.mkdir(parents=True, exist_ok=True)
    entries = []
    for rec in recordings:
        check_recording(rec)
        wav = out_dir / f"{rec.name}.wav"
        stations = out_dir / f"{rec.name}.stations.json"
        if rec.per_station_only and rec.station_labels:
            raise ValueError(f"{rec.name}: per_station_only already makes the station labels its labels")
        entries.append({"name": rec.name, "group": rec.group, "oracle": rec.oracle, "wav": wav.name,
                        "labels": wav.with_suffix(".json").name,
                        "station_labels": stations.name if rec.station_labels else None,
                        **({"per_station": True} if rec.per_station_only else {})})
        if only is not None and not re.search(only, rec.name):
            needed = [wav, wav.with_suffix(".json")] + ([stations] if rec.station_labels else [])
            missing = [p.name for p in needed if not p.exists()]
            if missing:
                raise FileNotFoundError(f"{', '.join(missing)} missing from {out_dir}: generate without --only first")
            continue
        write_wav(wav, generate(rec.specs, rec.sample_rate, rec.duration_s, seed=rec.noise_seed), rec.sample_rate)
        extra = {"recording": rec.name, "group": rec.group, "oracle": rec.oracle}
        lab = (station_labels if rec.per_station_only else labels)(rec.specs, rec.sample_rate, rec.duration_s,
                                                                   seed=rec.noise_seed)
        wav.with_suffix(".json").write_text(json.dumps({**lab, **extra}, indent=2) + "\n")
        if rec.station_labels:
            per_station = station_labels(rec.specs, rec.sample_rate, rec.duration_s, seed=rec.noise_seed)
            stations.write_text(json.dumps({**per_station, **extra}, indent=2) + "\n")
        print(f"wrote {wav.name}")
    (out_dir / "manifest.json").write_text(json.dumps({"suite": suite_name, "recordings": entries}, indent=2) + "\n")


def _scorings(rec: dict) -> list[tuple[str, str, str]]:
    """(labels file, result name, group) for each way a recording is scored."""
    out = [(rec["labels"], rec["name"], rec["group"])]
    if rec.get("station_labels"):
        out.append((rec["station_labels"], f"{rec['name']}.stations", f"{rec['group']} (per station)"))
    return out


# The detector-only groups, scored again with oracle channels for the filter-bank prototype (milestone 2b,
# stage 1; owner, 2026-09-30), so every regime is compared like for like. Group H has its own oracle copy.
ORACLE_COPY_GROUPS = ("pauses", "strong", "tune-up", "first sample", "band", "crowded")


def oracle_copies(rec: dict) -> list[tuple[str, str, str]]:
    """(labels file, result name, group) of the oracle copy of a recording decoded through the detector path, or []."""
    if rec["oracle"] or rec["group"] not in ORACLE_COPY_GROUPS:
        return []
    return [(rec["labels"], f"{rec['name']}.oracle", f"{rec['group']}, oracle")]


def _stats_version(path: Path) -> int | None:
    """The format version that a statistics file declares, read from its first bytes (kz4ap-bench writes "format" and
    "version" first); None if it does not say."""
    try:
        with path.open(encoding="utf-8") as f:
            head = f.read(512)
    except OSError:
        return None
    found = re.search(r'"version":\s*(\d+)', head)
    return int(found.group(1)) if found else None


class _Job(NamedTuple):
    """One bench call of run_suite: a test case of one decoder's run."""
    folder: str          # the results folder, results/<folder>
    result: str          # the test case's result name
    cmd: list            # the bench's command
    result_file: Path    # the bench's --json
    stats_file: Path     # where its --stats goes (written only if the run asks for statistics)
    decoder: str         # the bench's --decoder


def _same_run(job: _Job, settings: list, genie: list, stats_version: int | None) -> None:
    """Raises ValueError unless the finished test case `job` was made by the run described by the rest: the bench's
    --set settings and --genie kinds (each once, in the order first given), and the form of its statistics file (the
    format version; None: the run asks for none, so the test case must have none: a run that drops --stats on a resume
    would leave a folder in which only some test cases have statistics)."""
    made = json.loads(job.result_file.read_text(encoding="utf-8"))
    where = f"results/{job.folder}/{job.result_file.name}"
    resume = "a run that is resumed must be the run it resumes"
    if made.get("decoder") != job.decoder:
        raise ValueError(f"{where} was made by the {made.get('decoder')!r} decoder, this run's is {job.decoder!r}: "
                         + resume)
    if made.get("settings", []) != settings:
        raise ValueError(f"{where} was made with the settings {made.get('settings', [])}, this run's are {settings}: "
                         + resume)
    if made.get("genie", {}).get("kinds", []) != genie:
        raise ValueError(f"{where} was made with the genie {made.get('genie', {}).get('kinds', [])}, this run's is "
                         f"{genie}: " + resume)
    if stats_version is not None and _stats_version(job.stats_file) != stats_version:
        raise ValueError(f"the statistics file {job.stats_file.name} in results/{job.folder} is of format version "
                         f"{_stats_version(job.stats_file)}, this run's are version {stats_version} "
                         f"({'every line' if stats_version == 1 else 'the summary'}): " + resume)
    if stats_version is None and job.stats_file.exists():
        raise ValueError(f"the statistics file {job.stats_file.name} in results/{job.folder} was written by the run "
                         "being resumed, but this run asks for no statistics (--stats): " + resume)


def run_suite(out_dir: Path, bench: Path, front_ends, only: str | None = None, jobs: int = 1,
              name: str | None = None, settings=(), stats: bool = False, stats_detail: bool = False, genie=(),
              overwrite: bool = False, skip_existing: bool = False) -> None:
    """Scores every recording of the manifest (or those whose names match `only`, a regular
    expression) with kz4ap-bench, once per front end (and once more per front end against
    per-station labels where the manifest has them).

    A run to be compared with others gets a name of its own, and its settings:
    - jobs: bench processes running at once, one test case each (1: one after another, in the manifest's order);
    - name: the results folder, results/<name>, in place of the decoder's own (a run needs one decoder to be named);
    - settings: "NAME=VALUE" strings, each handed to every bench call as --set NAME=VALUE (a decoder setting: the bench
      refuses a name it does not know);
    - genie: kinds of GENIE_KINDS, each handed to every bench call as --genie KIND (the true speed and fist, carrier or
      fading spread of each station, read from its label; oracle test cases only);
    - stats: the bench also writes its statistics file, results/<folder>/<test case>.stats.json (oracle test cases
      only): a summary for each channel, or with stats_detail every newborn line (45 kB per channel-second).
    stats and genie are of oracle channels, so a selection with a recording that is not an oracle one is refused before
    anything runs (select the oracle test cases with `only`; the plan's runs pass kz4ap_proto.experiments.DEV2).

    Results cost hours and cannot be recovered, so a run does not write into a folder that already holds result files
    (any *.json) unless it is told to: overwrite replaces the files of the test cases it runs; skip_existing resumes the
    run, skipping the test cases that are done (a result file that reads, and the statistics file if asked for), which
    must have been made by this run (decoder, settings, genie and the statistics' form: none, the summary or every
    line; or it is refused before anything runs). Before a test case is run its stale statistics file and any partial file of an earlier try are
    removed, so that they cannot pass for this run's. The bench writes its files under a name of their own and renames
    them when they are complete (the statistics after the result), so a file that exists is a complete one.
    The first failure stops the run (the bench processes already running finish) and names its test case."""
    front_ends, settings, genie = list(front_ends), list(settings), list(genie)
    for fe in front_ends:
        if fe not in FRONT_ENDS:
            raise ValueError(f"unknown decoder {fe!r}")
    if name is not None:
        if len(front_ends) != 1:
            raise ValueError(f"a run's name needs exactly one decoder, not {len(front_ends)}")
        if not RUN_NAME.fullmatch(name):
            raise ValueError(f"name {name!r}: a folder under results/ of letters, digits, '.', '_' and '-', "
                             "starting with a letter or digit")
    for setting in settings:
        if not SETTING.match(setting):
            raise ValueError(f"setting {setting!r}: expected NAME=VALUE, NAME a setting's name")
    for kind in genie:
        if kind not in GENIE_KINDS:
            raise ValueError(f"genie {kind!r}: one of {', '.join(GENIE_KINDS)}")
    if jobs < 1:
        raise ValueError(f"jobs must be at least 1, not {jobs}")
    if stats_detail and not stats:
        raise ValueError("stats_detail needs stats: it is the full form of the statistics file")
    if overwrite and skip_existing:
        raise ValueError("overwrite and skip_existing exclude each other: one replaces the test cases that are "
                         "done, the other skips them")
    manifest = json.loads((out_dir / "manifest.json").read_text())
    selected = [rec for rec in manifest["recordings"] if only is None or re.search(only, rec["name"])]
    detector_path = [rec["name"] for rec in selected if not rec["oracle"]]
    if (stats or genie) and detector_path:
        raise ValueError(f"stats and genie are of oracle channels, but {len(detector_path)} of the {len(selected)} "
                         f"selected recordings are not oracle ones, the first {detector_path[0]!r}: select the oracle "
                         "test cases with only (the plan's runs pass kz4ap_proto.experiments.DEV2)")
    work = []
    for fe in front_ends:
        folder = name or fe
        results = out_dir / "results" / folder
        for rec in selected:
            for label_file, result, _group in _scorings(rec):
                result_file, stats_file = results / f"{result}.json", results / f"{result}.stats.json"
                cmd = [str(bench), str(out_dir / rec["wav"]), "--labels", str(out_dir / label_file),
                       "--json", str(result_file)]
                if rec["oracle"]:
                    cmd.append("--oracle")
                cmd += ["--decoder", BENCH_FRONT_END[fe]]
                for setting in settings:
                    cmd += ["--set", setting]
                for kind in genie:
                    cmd += ["--genie", kind]
                if stats:
                    cmd += ["--stats", str(stats_file)] + (["--stats-detail"] if stats_detail else [])
                work.append(_Job(folder, result, cmd, result_file, stats_file, BENCH_FRONT_END[fe]))
    # Results that are there: refused, unless the run is told to replace them or to resume.
    for folder in dict.fromkeys(name or fe for fe in front_ends):
        held = sorted((out_dir / "results" / folder).glob("*.json")) if (out_dir / "results" / folder).is_dir() else []
        if held and not (overwrite or skip_existing):
            shown = ", ".join(p.name for p in held[:3]) + (", ..." if len(held) > 3 else "")
            raise ValueError(f"results/{folder} already holds {len(held)} result file{'s' if len(held) > 1 else ''} "
                             f"({shown}): give the run a new name, or pass overwrite (--overwrite) to replace the "
                             "test cases it runs, or skip_existing (--skip-existing) to resume it")
    # With skip_existing: which test cases are done (a result file that reads, and the statistics file if asked for),
    # and were they made by this run?
    todo, done_already = [], []
    for job in work:
        finished = False
        if skip_existing and job.result_file.exists() and (not stats or job.stats_file.exists()):
            try:
                made = json.loads(job.result_file.read_text(encoding="utf-8"))
                finished = isinstance(made, dict) and "score" in made   # a result file that was cut short is not one
            except (OSError, ValueError):
                finished = False
        if finished:
            _same_run(job, settings, list(dict.fromkeys(genie)), (1 if stats_detail else 2) if stats else None)
        (done_already if finished else todo).append(job)
    for folder in dict.fromkeys(job.folder for job in work):
        (out_dir / "results" / folder).mkdir(parents=True, exist_ok=True)
    # What an earlier try may have left of a test case that is run now must not pass for this run's.
    for job in todo:
        for stale in (job.result_file.with_name(job.result_file.name + ".partial"), job.stats_file,
                      job.stats_file.with_name(job.stats_file.name + ".partial")):
            stale.unlink(missing_ok=True)

    def run_one(job: _Job) -> str:
        done = subprocess.run(job.cmd, capture_output=True, text=True)
        if done.returncode != 0:
            raise RuntimeError(f"kz4ap-bench failed on {job.result} ({job.folder}):\n{done.stderr}")
        out_lines = done.stdout.strip().splitlines()
        if not out_lines:
            raise RuntimeError(f"kz4ap-bench printed nothing on {job.result} ({job.folder}) although it exited 0; "
                               f"stderr:\n{done.stderr}")
        if stats and not job.stats_file.exists():
            raise RuntimeError(f"kz4ap-bench wrote no statistics file for {job.result} ({job.folder}) although asked "
                               f"for it; stderr:\n{done.stderr}")
        return f"{job.folder:9s} {job.result}: {out_lines[-1]}"

    for job in done_already:
        print(f"{job.folder:9s} {job.result}: skipped (already done)")
    if jobs == 1:
        for job in todo:
            print(run_one(job))
        return
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        futures = [pool.submit(run_one, job) for job in todo]
        try:
            for future in as_completed(futures):
                print(future.result())
        except BaseException:
            for future in futures:
                future.cancel()  # those not started; the ones running finish before the error is raised
            raise


def crossing_snr(points, threshold: float) -> float | None:
    """S500 (dB) at which CER falls to threshold. points: (S500 dB, CER) pairs. Scanning
    down from the highest S500, the first point above threshold and the point above it
    bracket the crossing (linear interpolation in dB). None if the highest point already
    fails; the lowest S500 if no point fails (an upper bound)."""
    pts = sorted(points)
    if not pts or pts[-1][1] > threshold:
        return None
    for i in range(len(pts) - 1, 0, -1):
        lo, hi = pts[i - 1], pts[i]
        if lo[1] > threshold:
            return lo[0] + (lo[1] - threshold) / (lo[1] - hi[1]) * (hi[0] - lo[0])
    return pts[0][0]


def _ratio(num, den) -> float:
    return num / den if den else 0.0


def _rng_for(key) -> np.random.Generator:
    """A generator seeded by the group's key, so every interval is reproducible."""
    return np.random.default_rng(zlib.crc32(repr(key).encode()))


def _interval(values) -> tuple[float, float] | None:
    """The central 95% of bootstrap values; None unless at least 95% of resamples gave one."""
    kept = [v for v in values if v is not None]
    if len(kept) < 0.95 * len(values):
        return None
    return float(np.percentile(kept, 2.5)), float(np.percentile(kept, 97.5))


def bootstrap_cer(signals, rng) -> tuple[float, float] | None:
    """95% interval of pooled CER (summed edits over summed symbols) by resampling signals
    with replacement: errors cluster within a signal, so signals, not symbols, are the units."""
    if not signals:
        return None
    edits = np.array([e for e, _ in signals], dtype=float)
    syms = np.array([s for _, s in signals], dtype=float)
    picks = rng.integers(len(signals), size=(BOOTSTRAP_RESAMPLES, len(signals)))
    return _interval([_ratio(edits[p].sum(), syms[p].sum()) for p in picks])


def bootstrap_crossing(by_snr, threshold: float, rng) -> tuple[float, float] | None:
    """95% interval of crossing_snr, resampling signals within each S500 point."""
    snrs = sorted(by_snr)
    values = []
    for _ in range(BOOTSTRAP_RESAMPLES):
        points = []
        for snr in snrs:
            sig = by_snr[snr]
            p = rng.integers(len(sig), size=len(sig))
            points.append((snr, _ratio(sum(sig[i][0] for i in p), sum(sig[i][1] for i in p))))
        values.append(crossing_snr(points, threshold))
    return _interval(values)


def aggregate(rows) -> dict:
    """Pools scored signals by (front end, group, tag); rates are summed edits over summed
    symbols, each with a bootstrap 95% interval over signals."""
    groups: dict = {}
    for r in rows:
        if not r["scored"]:
            continue
        key = (r["front_end"], r["group"], r["tag"])
        g = groups.setdefault(key, {"signals": 0, "detected": 0, "by_snr": {}, "freq_errors": [],
                                    "beyond_oracle_anchor": False, "drifting_oracle": False, "regimes": set(),
                                    **{k: 0 for k in COUNT_KEYS}})
        g["signals"] += 1
        if r.get("regime"):
            g["regimes"].add(r["regime"])
        g["beyond_oracle_anchor"] |= bool(r.get("beyond_oracle_anchor"))
        g["drifting_oracle"] |= bool(r.get("drifting_oracle"))
        g["detected"] += int(r["detected"])
        for k in COUNT_KEYS:
            g[k] += r[k]
        g["by_snr"].setdefault(r["snr_db"], []).append((r["edits"], r["symbols"]))
        if r.get("freq_error_hz") is not None:
            g["freq_errors"].append(r["freq_error_hz"])
    out = {}
    for key, g in groups.items():
        rng = _rng_for(key)
        points = [(snr, _ratio(sum(e for e, _ in sig), sum(s for _, s in sig)))
                  for snr, sig in sorted(g["by_snr"].items())]
        # A crossing needs a designed sweep: at least three S500 points, each with at least
        # MIN_SIGNALS_PER_POINT signals (groups that draw S500 per signal have one per point).
        crossing = len(points) >= 3 and all(len(sig) >= MIN_SIGNALS_PER_POINT for sig in g["by_snr"].values())
        out[key] = {
            "signals": g["signals"],
            "detected": g["detected"],
            "cer": _ratio(g["edits"], g["symbols"]),
            "cer_interval": (bootstrap_cer([s for sig in g["by_snr"].values() for s in sig], rng)
                             if g["signals"] >= MIN_SIGNALS_FOR_INTERVAL else None),
            "char_cer": _ratio(g["char_edits"], g["chars"]),
            "space_error_rate": _ratio(g["space_edits"], g["spaces"]),
            "first_word_cer": _ratio(g["first_word_edits"], g["first_word_symbols"]),
            "nospace_cer": _ratio(g["nospace_edits"], g["nospace_symbols"]),
            "cer_by_snr": points,
            "min_symbols_per_point": min(sum(s for _, s in sig) for sig in g["by_snr"].values()),
            "snr_at_cer": {f"{t:g}": crossing_snr(points, t) for t in CER_THRESHOLDS} if crossing else {},
            "snr_at_cer_interval": ({f"{t:g}": bootstrap_crossing(g["by_snr"], t, rng) for t in CER_THRESHOLDS}
                                    if crossing else {}),
            # True where no point fails: the reported crossing is the lowest point, an upper bound
            "snr_at_cer_upper_bound": ({f"{t:g}": all(c <= t for _, c in points) for t in CER_THRESHOLDS}
                                       if crossing else {}),
            "freq_error_hz_median": float(np.median(g["freq_errors"])) if g["freq_errors"] else None,
            "beyond_oracle_anchor": g["beyond_oracle_anchor"],
            "drifting_oracle": g["drifting_oracle"],
            # Group H through the detector, QSO labels only: the QSOs' regimes on this row's path
            "regimes": sorted(g["regimes"]),
        }
    return out


def paired_differences(rows, a: str = "baseline", b: str = "matched") -> dict:
    """b minus a CER, signal by signal on the same recordings, pooled by (group, tag): mean difference and
    its bootstrap 95% interval over signals (defaults: Matched minus baseline)."""
    by_front_end: dict = {}
    for r in rows:
        if r["scored"]:
            by_front_end.setdefault(r["front_end"], {})[(r["group"], r["tag"], r["recording"], r["index"])] = r
    rows_a, rows_b = by_front_end.get(a, {}), by_front_end.get(b, {})
    diffs: dict = {}
    limited: dict = {}
    for key in sorted(set(rows_a) & set(rows_b)):
        ra, rb = rows_a[key], rows_b[key]
        diffs.setdefault(key[:2], []).append(_ratio(rb["edits"], rb["symbols"]) - _ratio(ra["edits"], ra["symbols"]))
        limited[key[:2]] = (limited.get(key[:2], False) or bool(rb.get("beyond_oracle_anchor"))
                            or (b == "bank" and bool(rb.get("drifting_oracle"))))
    out = {}
    for key, d in diffs.items():
        values = np.array(d)
        picks = _rng_for(key).integers(len(values), size=(BOOTSTRAP_RESAMPLES, len(values)))
        out[key] = {"signals": len(values), "mean": float(values.mean()), "beyond_oracle_anchor": limited[key],
                    "interval": (_interval([float(values[p].mean()) for p in picks])
                                 if len(values) >= MIN_SIGNALS_FOR_INTERVAL else None)}
    return out


def _label_truth_hz(label: dict) -> float:
    """The frequency the latest text came from: a QSO's last over's sender's carrier."""
    transmissions = label.get("transmissions") or []
    return label["freq_offset_hz"] + (transmissions[-1].get("offset_hz", 0.0) if transmissions else 0.0)


def _excursion_hz(label: dict) -> float:
    """How far the label's sound gets from its labeled frequency, Hz: the drift over the
    signal's length, or a QSO's answering station's offset."""
    drift = abs(label.get("drift_hz_per_s") or 0.0) * (label.get("end_s", label["start_s"]) - label["start_s"])
    offsets = [abs(s.get("offset_hz", 0.0)) for s in label.get("senders") or []]
    return max([drift] + offsets)


def beyond_oracle_anchor(oracle: bool, label: dict) -> bool:
    """Whether an oracle channel's fixed anchor (the label, +/-ORACLE_ANCHOR_RANGE_HZ) cannot
    reach the label's sound, so the Matched or bank decoder's result on it is not meaningful."""
    return oracle and _excursion_hz(label) > ORACLE_ANCHOR_RANGE_HZ


# The decoders whose oracle channels are anchored at the label: Matched's tracker fine-tunes within
# +/-ORACLE_ANCHOR_RANGE_HZ of it; the bank mixes at the label (without its drift) and has no tracker at all.
ANCHORED_DECODERS = ("matched", "bank")


def _anchor_limited(front_end: str, v: dict) -> bool:
    """A row (or signal) of front_end is "not meaningful (oracle anchor)": beyond the anchor's +/-12 Hz for Matched
    and the bank; for the bank also any drifting label of an oracle recording, since it mixes without the drift (the
    prototype mixed with it, so such rows are not comparable either; controller's ruling, milestone 2c Task 10)."""
    if front_end not in ANCHORED_DECODERS:
        return False
    return bool(v.get("beyond_oracle_anchor", False) or (front_end == "bank" and v.get("drifting_oracle", False)))


def _row_regime(oracle: bool, label: dict, front_end: str) -> str | None:
    """A QSO label's regime on front_end's path through the detector (None with oracle
    channels, for other labels, or for a results directory that names no front end)."""
    offset = _answer_offset_hz(label)
    if oracle or offset is None or front_end not in FRONT_ENDS:
        return None
    return qso_regime(offset, front_end)


def front_end_dirs(out_dir: Path, results_dirs=None, front_ends=None) -> list[Path]:
    """The front-end directories under results_dirs (default: out_dir/results), sorted by name, or only those named
    in front_ends. A front-end name found under two roots is an error: its results would be counted twice."""
    roots = results_dirs if results_dirs is not None else [Path(out_dir) / "results"]
    found = [p for root in roots if Path(root).exists() for p in Path(root).iterdir() if p.is_dir()
             and (front_ends is None or p.name in front_ends)]
    names = [p.name for p in found]
    twice = sorted({n for n in names if names.count(n) > 1})
    if twice:
        raise ValueError(f"decoder(s) {twice} found under more than one results directory")
    return sorted(found, key=lambda p: p.name)


def load_results(out_dir: Path, results_dirs=None, front_ends=None):
    """Per-signal rows and per-recording timings from every front-end directory in results_dirs (default:
    out_dir/results), or only those named in front_ends."""
    manifest = json.loads((out_dir / "manifest.json").read_text())
    rows, timings = [], []
    for fe_dir in front_end_dirs(out_dir, results_dirs, front_ends):
        for rec in manifest["recordings"]:
            scorings = [(s, rec["oracle"]) for s in _scorings(rec)] + [(s, True) for s in oracle_copies(rec)]
            for (label_file, result_name, group), oracle in scorings:
                path = fe_dir / f"{result_name}.json"
                if not path.exists():
                    continue
                result = json.loads(path.read_text())
                label_signals = json.loads((out_dir / label_file).read_text())["signals"]
                for sig in result["score"]["signals"]:
                    label = label_signals[sig["index"]]
                    tracked = sig.get("tracked_freq_hz")
                    freq_error = (abs(tracked - _label_truth_hz(label))
                                  if tracked is not None and not label.get("drift_hz_per_s") else None)
                    rows.append({"front_end": fe_dir.name, "recording": result_name, "group": group,
                                 "tag": label.get("tag", ""), "index": sig["index"], "snr_db": sig["snr_db"],
                                 "scored": sig["scored"], "detected": sig["track_id"] is not None,
                                 "freq_error_hz": freq_error,
                                 "regime": _row_regime(oracle, label, fe_dir.name),
                                 "beyond_oracle_anchor": beyond_oracle_anchor(oracle, label),
                                 "drifting_oracle": bool(oracle and label.get("drift_hz_per_s")),
                                 **{k: sig[k] for k in COUNT_KEYS}})
                if result_name == rec["name"]:
                    timing = result.get("timing", {})
                    channel_s = result.get("channel_seconds", 0.0)
                    timings.append({"front_end": fe_dir.name, "channel_seconds": channel_s,
                                    "cpu_s": timing.get("cpu_s", 0.0),
                                    "decoder_s": timing.get("decoder_ms_per_channel_s", 0.0) * channel_s / 1000.0})
    return rows, timings


def over_rows(out_dir: Path) -> list[dict]:
    """One row per over of every scored QSO (labels whose transmissions name a sender):
    the over's reference symbols and the edits the bench charged to them (its
    per-transmission counts, so the bench's own alignment decides)."""
    manifest = json.loads((out_dir / "manifest.json").read_text())
    rows = []
    for fe_dir in sorted(p for p in (out_dir / "results").iterdir() if p.is_dir()):
        for rec in manifest["recordings"]:
            path = fe_dir / f"{rec['name']}.json"
            if not path.exists():
                continue
            label_signals = json.loads((out_dir / rec["labels"]).read_text())["signals"]
            for sig in json.loads(path.read_text())["score"]["signals"]:
                label = label_signals[sig["index"]]
                overs = label.get("transmissions", [])
                if not sig["scored"] or not overs or "sender" not in overs[0]:
                    continue
                for k, (over, counts) in enumerate(zip(overs, sig["transmissions"])):
                    rows.append({"front_end": fe_dir.name, "group": rec["group"],
                                 "tag": label_signals[sig["index"]].get("tag", ""), "over": k,
                                 "sender": over["sender"], "keying": over["keying"], "wpm": over["wpm"],
                                 "symbols": counts["symbols"], "edits": counts["edits"],
                                 "beyond_oracle_anchor": beyond_oracle_anchor(rec["oracle"], label),
                                 "drifting_oracle": bool(rec["oracle"] and label.get("drift_hz_per_s"))})
    return rows


def aggregate_overs(rows) -> dict:
    """Per-over CER pooled by (front end, group, keying style of the over's sender)."""
    groups: dict = {}
    for r in rows:
        g = groups.setdefault((r["front_end"], r["group"], r["keying"]),
                              {"overs": 0, "symbols": 0, "edits": 0, "beyond_oracle_anchor": False,
                               "drifting_oracle": False})
        g["overs"] += 1
        g["beyond_oracle_anchor"] |= bool(r.get("beyond_oracle_anchor"))
        g["drifting_oracle"] |= bool(r.get("drifting_oracle"))
        g["symbols"] += r["symbols"]
        g["edits"] += r["edits"]
    return {k: {**g, "cer": _ratio(g["edits"], g["symbols"])} for k, g in groups.items()}


def track_splits(out_dir: Path, results_dirs=None, front_ends=None, only: str | None = None) -> dict:
    """Group H through the detector: for each QSO label, the tracks that decoded text within
    25 Hz of either station's carrier (birth frequency), averaged by (front end, tag).
    1 means the QSO stayed one track; 2 means it split into one per station. results_dirs and
    front_ends as in load_results; only: a regular expression on recording names."""
    manifest = json.loads((out_dir / "manifest.json").read_text())
    counts: dict = {}
    for fe_dir in front_end_dirs(out_dir, results_dirs, front_ends):
        for rec in manifest["recordings"]:
            path = fe_dir / f"{rec['name']}.json"
            if rec["oracle"] or not rec.get("station_labels") or not path.exists():
                continue
            if only is not None and not re.search(only, rec["name"]):
                continue
            tracks = [t for t in json.loads(path.read_text()).get("tracks", []) if t["text"].strip()]
            for label in json.loads((out_dir / rec["labels"]).read_text())["signals"]:
                carriers = [label["freq_offset_hz"] + s["offset_hz"] for s in label.get("senders", [])]
                near = sum(any(abs(t["freq_hz"] - c) <= 25.0 for c in carriers) for t in tracks)
                counts.setdefault((fe_dir.name, label.get("tag", "")), []).append(near)
    return {k: {"qsos": len(v), "mean_tracks": float(np.mean(v))} for k, v in counts.items()}


def correction_stats(out_dir: Path, results_dirs=None, front_ends=None) -> dict:
    """The corrections the engine's text events carried, from the bench's per-track "corrections" (written for the
    bank decoder: when, reach in s, reason, characters removed and inserted), by (decoder, group): count, count by
    reason, per channel-minute of the group's engine runs, the reach (s: the correction's time minus the start of
    the first character it replaced): median, 99th percentile and maximum (numpy's linear percentile), and the
    characters the corrections removed and inserted (each correction's smallest differing block, TrackText), in all
    and per channel-minute (None if any correction of the group was written without the counts). Each engine run
    counts once: a
    detector-path recording's station-label result is the same run as its main result and is left out; an oracle
    recording's station labels have their own channels and run."""
    manifest = json.loads((Path(out_dir) / "manifest.json").read_text())
    acc: dict = {}
    for fe_dir in front_end_dirs(out_dir, results_dirs, front_ends):
        for rec in manifest["recordings"]:
            runs = [(r, g) for _, r, g in _scorings(rec) if rec["oracle"] or r == rec["name"]]
            runs += [(r, g) for _, r, g in oracle_copies(rec)]
            for result, group in runs:
                path = fe_dir / f"{result}.json"
                if not path.exists():
                    continue
                j = json.loads(path.read_text())
                if j.get("decoder") != "bank":
                    continue
                g = acc.setdefault((fe_dir.name, group), {"runs": 0, "channel_seconds": 0.0, "reaches": [],
                                                          "by_reason": {}, "removed": 0, "inserted": 0,
                                                          "counted": True})
                g["runs"] += 1
                g["channel_seconds"] += j.get("channel_seconds", 0.0)
                for t in j.get("tracks", []):
                    for c in t.get("corrections", []):
                        g["reaches"].append(float(c["reach_s"]))
                        g["by_reason"][c["reason"]] = g["by_reason"].get(c["reason"], 0) + 1
                        if "removed" in c and "inserted" in c:
                            g["removed"] += int(c["removed"])
                            g["inserted"] += int(c["inserted"])
                        else:  # written by a bench before the per-correction counts
                            g["counted"] = False
    out = {}
    for key, g in acc.items():
        r = np.array(g["reaches"])
        minutes = g["channel_seconds"] / 60.0
        per_minute = (lambda n: n / minutes if minutes > 0 else None)  # noqa: E731
        counted = g["counted"]
        out[key] = {"runs": g["runs"], "channel_minutes": minutes, "corrections": len(r),
                    "by_reason": dict(sorted(g["by_reason"].items())),
                    "per_channel_minute": len(r) / minutes if minutes > 0 else None,
                    "chars_removed": g["removed"] if counted else None,
                    "chars_inserted": g["inserted"] if counted else None,
                    "chars_removed_per_channel_minute": per_minute(g["removed"]) if counted else None,
                    "chars_inserted_per_channel_minute": per_minute(g["inserted"]) if counted else None,
                    "reach_median_s": float(np.median(r)) if len(r) else None,
                    "reach_p99_s": float(np.percentile(r, 99)) if len(r) else None,
                    "reach_max_s": float(r.max()) if len(r) else None}
    return out


def _format_corrections(stats: dict) -> list[str]:
    if not stats:
        return []
    fmt = lambda x, f: "—" if x is None else f"{x:{f}}"  # noqa: E731
    lines = ["## Corrections", "",
             "The corrections in the engine's text events (the bank decoder), per group: each engine run counted once "
             "(a detector-path recording's station labels share its run). Reach: the correction's time minus the "
             "start of the first character it replaced, s. Characters removed and inserted: per correction, the "
             "replaced characters against the new ones less what the two share at their start and end (the smallest "
             "block that differs, an upper bound of the correction's edit distance), summed, per channel-minute.", "",
             "| group | decoder | runs | channel-minutes | corrections | per channel-minute | by reason | "
             "reach median (s) | reach 99th percentile (s) | reach maximum (s) | "
             "characters removed per channel-minute | characters inserted per channel-minute |",
             "|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for (fe, group), v in sorted(stats.items(), key=lambda kv: (kv[0][1], kv[0][0])):
        reasons = ", ".join(f"{k} {n}" for k, n in v["by_reason"].items()) or "—"
        lines.append(f"| {group} | {fe} | {v['runs']} | {v['channel_minutes']:.1f} | {v['corrections']} | "
                     f"{fmt(v['per_channel_minute'], '.2f')} | {reasons} | {fmt(v['reach_median_s'], '.3f')} | "
                     f"{fmt(v['reach_p99_s'], '.3f')} | {fmt(v['reach_max_s'], '.3f')} | "
                     f"{fmt(v['chars_removed_per_channel_minute'], '.2f')} | "
                     f"{fmt(v['chars_inserted_per_channel_minute'], '.2f')} |")
    return lines + [""]


def cpu_summary(timings) -> dict:
    out: dict = {}
    for t in timings:
        c = out.setdefault(t["front_end"], {"channel_seconds": 0.0, "cpu_s": 0.0, "decoder_s": 0.0})
        for k in ("channel_seconds", "cpu_s", "decoder_s"):
            c[k] += t[k]
    return {fe: {"channel_seconds": c["channel_seconds"],
                 "cpu_ms_per_channel_s": 1000.0 * _ratio(c["cpu_s"], c["channel_seconds"]),
                 "decoder_ms_per_channel_s": 1000.0 * _ratio(c["decoder_s"], c["channel_seconds"])}
            for fe, c in out.items()}


def _tag_offset_hz(tag: str) -> float | None:
    """The answering station's offset named in a group-H tag ("..., offset 100 Hz"), Hz."""
    m = re.search(r"offset (-?\d+(?:\.\d+)?) Hz", tag)
    return float(m.group(1)) if m else None


def _tag_regime(tag: str) -> str | None:
    """The regime word a group-H tag starts with: the Envelope path's (qso_regime's default),
    written when the recording was generated."""
    return next((r for r in ("same-track", "ambiguous", "separate-track") if tag.startswith(r)), None)


def view_fits(group: str, tag: str, regimes=None) -> bool:
    """Whether a group-H scoring view fits the QSO. Through the detector, by the regimes of
    the row's QSOs on the row's own path (`regimes`: qso_regime with the row's front end, from
    aggregate), or by the tag's regime word (the Envelope path's) when they are not given:
    labels per QSO fit unless every QSO is separate-track, labels per station unless every
    QSO is same-track (ambiguous QSOs, and rows mixing regimes, fit both). With oracle
    channels (one opened per label), by the channel's passband: the QSO label's channel, on
    the caller, holds the answering station when |offset| < ORACLE_CHANNEL_CUTOFF_HZ (its
    -6 dB point, measured), so the QSO view fits there and the station view fits otherwise."""
    if not group.startswith("H two-station QSO"):
        return True
    per_station = group.endswith("(per station)")
    offset = _tag_offset_hz(tag)
    if ", oracle" in group and offset is not None:
        inside = abs(offset) < ORACLE_CHANNEL_CUTOFF_HZ
        return not inside if per_station else inside
    found = set(regimes) if regimes else {_tag_regime(tag)}
    return found != {"same-track" if per_station else "separate-track"}


def _qso_regimes(agg: dict, fe: str, group: str, tag: str) -> list[str]:
    """The regimes on front end fe of a group-H row's QSOs, from its QSO-label row (station
    labels carry no offsets; they share the QSO label's tag and recordings)."""
    return agg.get((fe, group.removesuffix(" (per station)"), tag), {}).get("regimes", [])


def _db(x) -> str:
    return "—" if x is None else f"{x:.1f}"


def _with_interval(value, interval, fmt: str) -> str:
    if value is None:
        return "—"
    if interval is None:
        return f"{value:{fmt}}"
    return f"{value:{fmt}} ({interval[0]:{fmt}}–{interval[1]:{fmt}})"


def _crossing_cell(v: dict, threshold: str) -> str:
    """A crossing with its interval, or "≤ x" where no point fails (the lowest point, an upper bound)."""
    value = v["snr_at_cer"].get(threshold)
    if value is not None and v.get("snr_at_cer_upper_bound", {}).get(threshold):
        return f"≤ {value:.1f}"
    return _with_interval(value, v["snr_at_cer_interval"].get(threshold), ".1f")


def format_markdown(agg: dict, cpu: dict, overs: dict | None = None, paired: dict | None = None,
                    splits: dict | None = None, corrections: dict | None = None) -> str:
    lines = ["# Benchmark summary", "",
             "S₅₀₀: key-down carrier power over noise power in 500 Hz, dB. CER counts word spaces; "
             "character CER and space error rate split its edits; first-word CER scores the first word "
             "of each transmission (each over, for a QSO); no-space CER is VE3NEA's metric (Levenshtein "
             "distance with spaces removed). First-word CER (and the per-over CER below) is an upper "
             "bound, not an exact attribution: an edit the alignment could place in more than one "
             "position is charged to the earliest, and insertions decoded before a transmission are "
             "charged to its first word, so it can exceed 1 (docs/signal-processing.md, appendix A.11). "
             "Parentheses: bootstrap 95% interval over signals; none is printed for a row with fewer "
             "than 2 signals. S₅₀₀ at a CER threshold is computed only for a sweep of at least three "
             "S₅₀₀ points with at least 2 signals each; groups that draw S₅₀₀ per signal (band, crowded) "
             "have one signal per point and show —. ≤ x : no point fails, so x, the lowest point, is an "
             "upper bound. — : not reached, or no sweep. "
             f"{ANCHOR_NOTE}: a Matched or bank row of an oracle recording in which some label's sound gets more "
             f"than {ORACLE_ANCHOR_RANGE_HZ:g} Hz from its labeled frequency (a drift over the signal's length, or "
             "a QSO's answering station): with no detector, Matched's tracker is anchored at the label and "
             f"fine-tunes only within ±{ORACLE_ANCHOR_RANGE_HZ:g} Hz of it; the bank mixes at the label, without "
             "its drift, and has no tracker (its ±"
             f"{ORACLE_ANCHOR_RANGE_HZ:g} Hz limit is heuristic: about where a 25 words/min branch loses 3 dB "
             "relative to 0 Hz, docs/signal-processing.md appendix A.8c), so a bank row is marked for any drifting "
             "label of an oracle recording too (not comparable with the prototype, which mixed with the drift). "
             "† : this group-H view does not fit the QSO. "
             "Through the detector, by the QSO's regime on the row's own path: labels per station for a "
             "same-track QSO, where both match one track and each is charged the other's text; labels per "
             "QSO for a separate-track QSO, where the caller's track lacks the answering station's overs. "
             "A group-H tag's regime word is the Envelope path's (3-bin rule: same-track up to 46.9 Hz, "
             "ambiguous below 70.3 Hz, separate-track from 70.3 Hz); on the Matched path (the bank decoder's "
             "too) the rule is the "
             f"channel distance D_ch = {CHANNEL_DISTANCE_HZ:g} Hz (same-track below it; ambiguous below "
             f"{MATCHED_AMBIGUOUS_BELOW_HZ:.1f} Hz, D_ch plus two bins, because interpolated frequencies "
             "can each read up to one bin from their carriers; separate-track from there on), and a row "
             "whose QSOs fall in another regime on its path says so (\"on this path: …\"). "
             "With oracle channels, by "
             "the channel's passband (measured: −1.17 dB relative to the passband at 100 Hz from its "
             "center, −6.02 dB at 150 Hz, −18.0 dB at 200 Hz): labels per QSO fit when the answering "
             "station is less than 150 Hz from the caller (inside the −6 dB point), labels per station "
             "otherwise. Read the other view.", ""]
    for group in sorted({k[1] for k in agg}):
        lines += [f"## {group}", "",
                  "| tag | decoder | signals | detected | CER | character CER | space error rate | "
                  "first-word CER | no-space CER | fewest symbols at one S₅₀₀ point | "
                  "S₅₀₀ at CER 0.10 (dB) | S₅₀₀ at CER 0.05 (dB) | median frequency error (Hz) |",
                  "|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
        for (fe, g, tag), v in sorted(agg.items(), key=lambda kv: (kv[0][2], kv[0][0])):
            if g != group:
                continue
            regimes = _qso_regimes(agg, fe, g, tag)
            mark = "" if view_fits(g, tag, regimes) else " †"
            if regimes and set(regimes) != {_tag_regime(tag)}:
                mark += f" (on this path: {', '.join(regimes)})"
            mark += f" ({ANCHOR_NOTE})" if _anchor_limited(fe, v) else ""
            lines.append(f"| {tag}{mark} | {fe} | {v['signals']} | {v['detected']} | "
                         f"{_with_interval(v['cer'], v['cer_interval'], '.3f')} | "
                         f"{v['char_cer']:.3f} | {v['space_error_rate']:.3f} | {v['first_word_cer']:.3f} | "
                         f"{v['nospace_cer']:.3f} | {v['min_symbols_per_point']} | "
                         f"{_crossing_cell(v, '0.1')} | {_crossing_cell(v, '0.05')} | "
                         f"{_db(v['freq_error_hz_median'])} |")
        lines.append("")
    if paired:
        lines += ["## Matched − baseline, paired by signal", "",
                  "Mean over signals of (Matched CER − baseline CER) on the same recordings; negative favors "
                  "Matched. An interval that contains 0 is no evidence either way.", "",
                  "| group | tag | signals | mean CER difference |", "|---|---|---|---|"]
        for (group, tag), v in sorted(paired.items()):
            note = f" ({ANCHOR_NOTE})" if v.get("beyond_oracle_anchor") else ""
            lines.append(f"| {group} | {tag}{note} | {v['signals']} | "
                         f"{_with_interval(v['mean'], v['interval'], '+.3f')} |")
        lines.append("")
    if overs:
        lines += ["## Per over", "",
                  "CER of each over (from its first to its last symbol) pooled by the sending station's "
                  "keying style. An upper bound, like first-word CER: ambiguous edits are charged to the "
                  "earliest position and insertions before an over to its first word, so it can exceed 1 "
                  "(docs/signal-processing.md, appendix A.11).", "",
                  "| group | keying | decoder | overs | CER |", "|---|---|---|---|---|"]
        for (fe, group, keying), v in sorted(overs.items(), key=lambda kv: (kv[0][1], kv[0][2], kv[0][0])):
            note = f" ({ANCHOR_NOTE})" if _anchor_limited(fe, v) else ""
            lines.append(f"| {group} | {keying}{note} | {fe} | {v['overs']} | {v['cer']:.3f} |")
        lines.append("")
    if splits:
        lines += ["## Tracks per QSO (group H, detector)", "",
                  "Tracks that decoded text within 25 Hz of either station's carrier; 1 = one track for the "
                  "QSO, 2 = one per station. Values above 2 mean a station's track dropped and was re-born "
                  "(about once per over), not false tracks.", "",
                  "| tag | decoder | QSOs | mean tracks |", "|---|---|---|---|"]
        for (fe, tag), v in sorted(splits.items(), key=lambda kv: (kv[0][1], kv[0][0])):
            lines.append(f"| {tag} | {fe} | {v['qsos']} | {v['mean_tracks']:.2f} |")
        lines.append("")
    lines += _format_corrections(corrections or {})
    lines += ["## CPU", "",
              "| decoder | channel-seconds (s) | CPU per channel-second (ms/s) | decoders per channel-second (ms/s) |",
              "|---|---|---|---|"]
    for fe, c in sorted(cpu.items()):
        lines.append(f"| {fe} | {c['channel_seconds']:.1f} | {c['cpu_ms_per_channel_s']:.3f} | "
                     f"{c['decoder_ms_per_channel_s']:.3f} |")
    return "\n".join(lines) + "\n"


def _intervals_json(v: dict) -> dict:
    return {**v, "cer_by_snr": [list(p) for p in v["cer_by_snr"]]}


def write_summary(out_dir: Path) -> None:
    rows, timings = load_results(out_dir)
    agg = aggregate(rows)
    cpu = cpu_summary(timings)
    overs = aggregate_overs(over_rows(out_dir))
    paired = paired_differences(rows)
    splits = track_splits(out_dir)
    corrections = correction_stats(out_dir)
    summary = {
        # beyond_oracle_anchor is a limit of the anchored decoders (Matched, bank): set only on their rows, as the
        # markdown marks them
        "groups": [{"front_end": fe, "group": g, "tag": tag, **_intervals_json(v),
                    "beyond_oracle_anchor": _anchor_limited(fe, v)}
                   for (fe, g, tag), v in sorted(agg.items())],
        "paired": [{"group": g, "tag": tag, **v} for (g, tag), v in sorted(paired.items())],
        "overs": [{"front_end": fe, "group": g, "keying": k, **v, "beyond_oracle_anchor": _anchor_limited(fe, v)}
                  for (fe, g, k), v in sorted(overs.items())],
        "track_splits": [{"front_end": fe, "tag": tag, **v} for (fe, tag), v in sorted(splits.items())],
        "corrections": [{"front_end": fe, "group": g, **v} for (fe, g), v in sorted(corrections.items())],
        "cpu": cpu,
    }
    (out_dir / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    (out_dir / "summary.md").write_text(format_markdown(agg, cpu, overs, paired, splits, corrections),
                                        encoding="utf-8")
    print(f"wrote {out_dir / 'summary.md'}")


def main(argv=None) -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    g = sub.add_parser("generate", help="write a suite's recordings and manifest")
    g.add_argument("--suite", choices=sorted(SUITES), required=True)
    g.add_argument("--seeds", type=int, default=1)
    g.add_argument("--out", type=Path, required=True)
    g.add_argument("--only", default=None, help="regular expression: write only matching recordings (the others "
                                                "must exist)")
    g.add_argument("--per-cell", action="append", default=[], metavar="GROUP=N",
                   help="dev2 only: signals per cell for a group (repeatable; default DEV2_PER_CELL)")
    g.add_argument("--groups", default=None, help="dev2 only: comma-separated groups to build (default all)")
    r = sub.add_parser("run", help="score every recording with kz4ap-bench")
    r.add_argument("--out", type=Path, required=True)
    r.add_argument("--bench", type=Path, required=True)
    r.add_argument("--decoder", "--front-end", dest="front_ends", action="append", choices=FRONT_ENDS,
                   help="the decoder (repeatable; --front-end is its old name)")
    r.add_argument("--only", default=None, help="regular expression on recording names: score only matching "
                                                "recordings (--stats and --genie need oracle ones: the plan's runs "
                                                "pass kz4ap_proto.experiments.DEV2, the oracle test cases)")
    r.add_argument("--jobs", type=int, default=1, help="bench processes at once, one test case each (default 1)")
    r.add_argument("--name", default=None, help="the run's results folder, results/NAME, in place of the decoder's "
                                                "own (needs one --decoder); give every run a new name")
    r.add_argument("--set", dest="settings", action="append", default=[], metavar="NAME=VALUE",
                   help="a decoder setting, handed to the bench as --set NAME=VALUE (repeatable)")
    r.add_argument("--genie", dest="genie", action="append", default=[], choices=GENIE_KINDS, metavar="KIND",
                   help="the truth about each station, from its label, handed to the bench as --genie KIND: "
                        f"{', '.join(GENIE_KINDS)} (repeatable; oracle test cases only)")
    r.add_argument("--stats", action="store_true",
                   help="the bench also writes its statistics file, results/NAME/<test case>.stats.json: a summary "
                        "for each channel (oracle test cases only)")
    r.add_argument("--stats-detail", action="store_true",
                   help="the statistics file in its full form, every newborn line (45 kB per channel-second, so for "
                        "a small run); asks for --stats")
    existing = r.add_mutually_exclusive_group()
    existing.add_argument("--overwrite", action="store_true",
                          help="write into a results folder that already holds result files, replacing the test "
                               "cases this run does (without it, or --skip-existing, such a folder is refused)")
    existing.add_argument("--skip-existing", action="store_true",
                          help="resume a run: skip the test cases already done (result file, and statistics file if "
                               "asked for), which must have been made with the same decoder, settings, genie and "
                               "statistics form")
    s = sub.add_parser("summarize", help="write summary.json and summary.md")
    s.add_argument("--out", type=Path, required=True)
    args = parser.parse_args(argv)
    if args.command == "generate":
        if args.suite == "dev2":
            per_cell = {}
            for item in args.per_cell:
                group, _, count = item.partition("=")
                per_cell[group] = int(count)
            groups = args.groups.split(",") if args.groups else None
            recordings = dev2_suite(args.seeds, per_cell, groups)
        elif args.per_cell or args.groups:
            parser.error("--per-cell and --groups apply to the dev2 suite only")
        else:
            recordings = SUITES[args.suite](args.seeds)
        write_suite(recordings, args.out, args.suite, only=args.only)
    elif args.command == "run":
        try:
            run_suite(args.out, args.bench, args.front_ends or ["baseline"], only=args.only, jobs=args.jobs,
                      name=args.name, settings=args.settings, stats=args.stats or args.stats_detail,
                      stats_detail=args.stats_detail, genie=args.genie, overwrite=args.overwrite,
                      skip_existing=args.skip_existing)
        except ValueError as refusal:  # a refusal before anything ran, reported as a usage error, not a traceback
            r.error(str(refusal))
    else:
        write_summary(args.out)


if __name__ == "__main__":
    main()
