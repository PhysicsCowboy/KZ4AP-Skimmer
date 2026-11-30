"""Receiver audio as a receiver's audio output carries it, for the plain decoder (docs/signal-processing.md, A.1, A.11).

A receiver hears the band through its IF filter, an AGC and its audio stages; a sound card records the result as one real
channel. This module makes such recordings from the generator's signals, in this order:

1. The signals: generate.generate(..., add_noise=False) at fs = 48 000 samples/s with each signal's freq_offset_hz an
   audio tone frequency (Hz); the real audio is the real part, so a complex tone a e^(j2 pi f t) becomes a cos 2 pi f t.
2. The band's noise: real white Gaussian noise of sigma_r = DEFAULT_NOISE_SIGMA / 2 = 0.01 FS per sample. Its analytic
   signal has N0 = 4 sigma_r^2 / fs = sigma^2 / fs FS^2/Hz, the generator's complex noise's (derived; A.1 step 8), so a
   signal's label snr_db stays its S500 (dB SNR in 500 Hz) against the noise density at its own frequency: the filter
   below scales both alike.
3. The IF filter, as an exact bilinear-transformed Butterworth band-pass of 2 x RX_FILTER_ORDER poles (heuristic: the
   K3's crystal filters have 8 poles; a crystal filter's ripple and steeper skirt are not modeled), applied in the
   frequency domain to the whole padded record, so the response is the causal IIR filter's own (magnitude and phase):
   H(e^(jw)) = H_a(j (2 fs) tan(w / 2)), with the band-pass made from the low-pass prototype by
   s' = (s^2 + W0^2) / (B s), W0^2 = W_lo W_hi and B = W_hi - W_lo at the prewarped -3 dB edges (standard; derived).
   A "cw" filter is centered (geometric mean of its edges) on center_hz with -3 dB width bandwidth_hz; an "ssb" filter
   runs from lo_hz to hi_hz.
4. The AGC (optional; heuristic throughout, labeled so): a level detector on the filtered audio's analytic envelope |y|,
   block means over AGC_STEP_S = 0.25 ms, rising toward |y| with the attack time constant attack_s (2 ms) and falling
   toward it with the decay time constant decay_s; gain g = (T / L)^(1 - 1 / ratio) for a level L above the threshold
   T, else 1, interpolated linearly to every sample and applied to the filtered audio. T is threshold_db above the
   rms of the noise the filter passes (computed from the filter's own noise bandwidth, derived), so noise alone barely
   moves it and a station above it pulls the gain down by (L / T)^(1 - 1 / ratio): compression `ratio` dB in per dB out.
5. The line output: scaled so that the noise at the filter's center reads NOISE_DBFS_500 (dBFS rms in 500 Hz) at unity
   AGC gain, then written as 16-bit mono PCM, rounded (16-bit quantization, -101 dBFS rms over 24 kHz, stands for the
   sound card's own floor, far below the receiver's noise in its filter: the near-silence outside it).

Values: fs 48 kHz (the owner's sound card, 2026-11-29); the 8 poles, the AGC's form, ratio 10, step 0.25 ms, attack 2 ms,
the decays and NOISE_DBFS_500 = -50 dBFS in 500 Hz: heuristics. The threshold, 2 dB re the in-filter noise rms, is set so
that the model compresses as the owner's K3 did (AGC-F, 300 Hz filter, two stations at about +8 dB S500, 2026-11-29; measured
by the rx-audio-2 session on his recording: the noise beside the stations 7.7 dB lower during key-down than late in key-ups
of 300 ms or more, and back to that level about 150 ms after a key-up, -5 dB at 50 ms, -1.5 dB at 100 ms); the model, at
+8.5 dB S500 in a 300 Hz filter, compresses by (13.7 dB - 5 dB) x 0.9 = 7.8 dB (derived), and with a decay of 0.08 s
recovers in about 150 ms. One receiver, one setting, one SNR: the fast cell's decays (0.05-0.15 s) straddle it, the slow
cell's (0.3-0.6 s) are not measured. At that threshold noise alone moves the gain too, its envelope's peaks passing it: about
-1.8 dB re no AGC in the noise's power (measured, test_receiver.py).
"""

from __future__ import annotations

import argparse
import json
import math
import re
import wave
from dataclasses import asdict, dataclass, field, replace
from pathlib import Path

import numpy as np

from .generate import DEFAULT_NOISE_SIGMA, D17_EDGES, Sender, amplitude_for_snr, generate, keying_envelope, labels, \
    plan_intervals, qso_spec, signal_end_s, station_labels
from .jitter import Cells, pick
from .keying import draw_imbalance_dits
from .messages import ragchew, random_operator

RX_RATE = 48000
RX_FILTER_ORDER = 4             # the low-pass prototype's order: 8 poles in the band-pass (heuristic)
REAL_NOISE_SIGMA = DEFAULT_NOISE_SIGMA / 2.0  # 0.01 FS: the analytic N0 of the generator's complex noise (derived)
NOISE_DBFS_500 = -50.0          # the line output's noise at the filter's center, dBFS rms in 500 Hz (heuristic)
AGC_STEP_S = 0.00025            # the AGC's level detector's step, s (heuristic)
# The sound card's own floor for the silence group (rx_silence_suite): white noise of one-sided density -138.7 dB re 1 FS^2/Hz,
# -94.9 dBFS rms over 24 kHz: the owner's K3 recording's level from 1.5 to 2.5 kHz, outside its 300 Hz filter (measured,
# 2026-11-29). Silence is that, not exact zeros.
CARD_FLOOR_DB_PER_HZ = -138.7
PAD_S = 1.0                     # silence padded after the record before filtering, s: the IIR's ringing dies in it


@dataclass
class ReceiverSpec:
    """The receiver between the band and the sound card. Frequencies are audio tone frequencies, Hz."""
    filter_kind: str = "cw"          # "cw" (center_hz, bandwidth_hz) or "ssb" (lo_hz, hi_hz)
    center_hz: float = 600.0         # cw: the filter's center, Hz (geometric mean of its -3 dB edges)
    bandwidth_hz: float = 400.0      # cw: its -3 dB width, Hz
    lo_hz: float = 300.0             # ssb: its -3 dB edges, Hz
    hi_hz: float = 2700.0
    agc: str = "off"                 # "off", "fast" or "slow" (a name for the summaries; decay_s sets it)
    attack_s: float = 0.002          # AGC attack time constant, s (heuristic)
    decay_s: float = 0.1             # AGC decay time constant, s (heuristic)
    threshold_db: float = 2.0        # AGC threshold, dB re the rms of the noise the filter passes (heuristic, calibrated below)
    ratio: float = 10.0              # AGC compression above the threshold, dB in per dB out (heuristic)
    order: int = RX_FILTER_ORDER     # the low-pass prototype's order: 2 x order poles (2: slow skirts)

    def edges_hz(self) -> tuple[float, float]:
        if self.filter_kind == "ssb":
            return self.lo_hz, self.hi_hz
        if self.filter_kind != "cw":
            raise ValueError(f"unknown filter kind {self.filter_kind!r}")
        # geometric centering: lo * hi = center^2 and hi - lo = bandwidth
        half = self.bandwidth_hz / 2.0
        lo = math.sqrt(self.center_hz ** 2 + half ** 2) - half
        return lo, lo + self.bandwidth_hz


def filter_response(freqs_hz: np.ndarray, rx: ReceiverSpec, fs: int = RX_RATE) -> np.ndarray:
    """The digital Butterworth band-pass's complex response at freqs_hz (0 <= f < fs / 2), unity at its center."""
    lo, hi = rx.edges_hz()
    warp = lambda f: 2.0 * fs * np.tan(np.pi * np.asarray(f, dtype=float) / fs)  # bilinear prewarping, rad/s
    w_lo, w_hi = warp(lo), warp(hi)
    w0_sq, bw = w_lo * w_hi, w_hi - w_lo
    n = rx.order
    poles = np.exp(1j * np.pi * (2 * np.arange(1, n + 1) + n - 1) / (2 * n))  # the prototype's, left half-plane
    s = 1j * warp(np.clip(freqs_hz, 1e-9, fs / 2 * (1 - 1e-9)))
    sp = (s * s + w0_sq) / (bw * s)
    h = np.ones_like(sp)
    for p in poles:
        h = h / (sp - p)
    # the prototype's gain at s' = 0 (the band-pass's center) is 1 / prod(-p) = 1 for Butterworth poles; normalize anyway
    h0 = 1.0 / np.prod(-poles)
    return h / h0


def noise_bandwidth_hz(rx: ReceiverSpec, fs: int = RX_RATE) -> float:
    """The filter's equivalent noise bandwidth, Hz: integral of |H|^2 over 0 ... fs / 2 (|H| = 1 at the center)."""
    f = np.linspace(0.0, fs / 2.0, 200001)
    h2 = np.abs(filter_response(f, rx, fs)) ** 2
    return float(np.sum(h2) * (f[1] - f[0]))


def _agc_gain(envelope: np.ndarray, rx: ReceiverSpec, threshold: float, fs: int) -> np.ndarray:
    """The AGC's gain per sample (module docstring, stage 4)."""
    step = max(1, int(round(AGC_STEP_S * fs)))
    m = len(envelope) // step
    blocks = envelope[: m * step].reshape(m, step).mean(axis=1)
    up = 1.0 - math.exp(-AGC_STEP_S / rx.attack_s)
    down = 1.0 - math.exp(-AGC_STEP_S / rx.decay_s)
    level = np.empty(m)
    current = 0.0
    for i, x in enumerate(blocks.tolist()):  # a plain loop: 4 000 steps per s of audio
        current += (up if x > current else down) * (x - current)
        level[i] = current
    gain = np.where(level > threshold, (threshold / np.maximum(level, 1e-30)) ** (1.0 - 1.0 / rx.ratio), 1.0)
    centers = (np.arange(m) + 0.5) * step
    return np.interp(np.arange(len(envelope)), centers, gain)


def receiver_audio(signals, rx: ReceiverSpec, duration_s: float, seed: int, fs: int = RX_RATE) -> np.ndarray:
    """The line output (FS, real) for signals heard through rx: module docstring, stages 1-5 before the quantization."""
    n = int(round(duration_s * fs))
    audio = generate(signals, fs, duration_s, seed=seed, add_noise=False).real
    noise_rng = np.random.default_rng([seed, 77])
    audio = audio + REAL_NOISE_SIGMA * noise_rng.standard_normal(n)
    pad = int(round(PAD_S * fs))
    total = n + pad
    spectrum = np.fft.rfft(np.concatenate([audio, np.zeros(pad)]))
    freqs = np.fft.rfftfreq(total, 1.0 / fs)
    spectrum *= filter_response(freqs, rx, fs)
    filtered = np.fft.irfft(spectrum, total)[:n]
    if rx.agc != "off":
        # the analytic envelope: the positive frequencies doubled
        analytic = np.zeros(total, dtype=complex)
        analytic[: len(spectrum)] = spectrum
        analytic[1: len(spectrum) - (1 if total % 2 == 0 else 0)] *= 2.0
        envelope = np.abs(np.fft.ifft(analytic)[:n])
        noise_rms = REAL_NOISE_SIGMA * math.sqrt(2.0 * noise_bandwidth_hz(rx, fs) / fs)  # derived: one-sided 2 sigma^2 / fs
        # the envelope of narrow-band noise of rms r is Rayleigh with rms sqrt(2) r
        threshold = math.sqrt(2.0) * noise_rms * 10 ** (rx.threshold_db / 20.0)
        filtered = filtered * _agc_gain(envelope, rx, threshold, fs)
    noise_500 = REAL_NOISE_SIGMA * math.sqrt(2.0 * 500.0 / fs)  # rms of the band's noise in 500 Hz, FS (derived)
    return filtered * (10 ** (NOISE_DBFS_500 / 20.0) / noise_500)


def write_wav_channels(path, channels: list, fs: int = RX_RATE) -> int:
    """16-bit PCM of one or more channels (FS each), rounded and clipped at full scale; returns the clipped samples."""
    data = np.stack(channels, axis=1) if len(channels) > 1 else channels[0][:, None]
    scaled = np.round(data * 32768.0)
    clipped = int(np.count_nonzero((scaled > 32767) | (scaled < -32768)))
    pcm = np.clip(scaled, -32768, 32767).astype("<i2")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(len(channels))
        w.setsampwidth(2)
        w.setframerate(fs)
        w.writeframes(pcm.tobytes())
    return clipped


def write_mono_wav(path, audio: np.ndarray, fs: int = RX_RATE) -> int:
    """16-bit mono PCM, rounded and clipped at full scale; returns the number of clipped samples."""
    scaled = np.round(audio * 32768.0)
    clipped = int(np.count_nonzero((scaled > 32767) | (scaled < -32768)))
    pcm = np.clip(scaled, -32768, 32767).astype("<i2")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(fs)
        w.writeframes(pcm.tobytes())
    return clipped


# --- The receiver-audio QSO set (rx-audio-2): a jittered grid (CLAUDE.md; docs/plans/2026-10-06-development-set-redesign.md)

RX_SNR_CELLS = Cells(tuple(float(x) for x in range(0, 37, 6)), "linear", "dB SNR in 500 Hz")  # 6 cells, 0-36 dB
RX_SPEED_CELLS = Cells((10.0, 12.6, 15.9, 20.0, 25.0), "log", "WPM")    # 4 cells, 10-25 WPM (factor 1.26 each)
RX_CW_WIDTH = Cells((200.0, 500.0), "log", "Hz")                        # the CW filter's -3 dB width
RX_PITCH_JITTER = Cells((-30.0, 30.0), "linear", "Hz")                   # the caller's pitch re the filter's center
RX_ANSWER_OFFSET = Cells((0.0, 50.0), "linear", "Hz")                    # the answering station's |offset| re the caller
RX_RELATIVE = Cells((-6.0, 6.0), "linear", "dB")                         # its key-down power re the caller's
RX_DECAY = {"fast": Cells((0.05, 0.15), "log", "s"), "slow": Cells((0.3, 0.6), "log", "s")}
RX_FILTERS = ("cw", "ssb")
RX_AGCS = ("off", "fast", "slow")
RX_STYLES = ("hand", "bug")  # straight key and bug, the SKCC rag-chew's (owner, 2026-11-29); VE3NEA's styles
RX_PITCH_HZ = 600.0          # the receiver's CW pitch and its CW filter's center, Hz (the owner's setting)
RX_TURN_S = (0.5, 2.0)       # silence before each over after the first, s (the generator's QSO default)


@dataclass
class RxRecording:
    name: str
    noise_seed: int
    duration_s: float
    rx: ReceiverSpec
    specs: list
    design: dict = field(default_factory=dict)
    mutes: list = field(default_factory=list)  # (start_s, end_s): the receiver silent (muted, transmitting): the card's floor only


def _rx_qso(rng, snr_cell: int, filter_kind: str, agc: str) -> tuple[list, ReceiverSpec, dict]:
    """One QSO through one receiver: three overs of a ragchew (messages.ragchew's third to fifth: the caller's report,
    the answer's, the caller's station; two turnovers, about 330 characters), each station with its own speed (a cell
    drawn uniformly from RX_SPEED_CELLS, the value within it), fist (straight key or bug, even odds) and VE3NEA's
    imbalance; the caller at the pitch +/- 30 Hz, the answering station 0-50 Hz above or below it at -6 to +6 dB."""
    a, b = random_operator(rng), random_operator(rng)
    snr, d_snr = pick(RX_SNR_CELLS, snr_cell, rng)
    speeds = [pick(RX_SPEED_CELLS, int(rng.integers(1, len(RX_SPEED_CELLS) + 1)), rng) for _ in range(2)]
    styles = [RX_STYLES[int(rng.integers(2))] for _ in range(2)]
    imbalances = [round(draw_imbalance_dits(rng), 3) for _ in range(2)]
    jitter, d_jitter = pick(RX_PITCH_JITTER, 1, rng)
    offset, d_offset = pick(RX_ANSWER_OFFSET, 1, rng)
    sign = 1.0 if rng.random() < 0.5 else -1.0
    relative, d_relative = pick(RX_RELATIVE, 1, rng)
    rx = ReceiverSpec(filter_kind=filter_kind, agc=agc)
    design = {"group": "RX2", "s500_db": d_snr, "speed_wpm": speeds[0][1], "answer_speed_wpm": speeds[1][1],
              "keying": styles[0], "answer_keying": styles[1], "pitch_jitter_hz": d_jitter,
              "answer_offset_hz": {**d_offset, "sign": sign}, "answer_relative_db": d_relative,
              "filter": filter_kind, "agc": agc}
    if filter_kind == "cw":
        width, d_width = pick(RX_CW_WIDTH, 1, rng)
        rx.bandwidth_hz = round(width, 1)
        design["cw_width_hz"] = d_width
    if agc != "off":
        decay, d_decay = pick(RX_DECAY[agc], 1, rng)
        rx.decay_s = round(decay, 4)
        design["agc_decay_s"] = d_decay
    senders = [Sender(a.call, round(speeds[0][0], 2), styles[0], imbalances[0]),
               Sender(b.call, round(speeds[1][0], 2), styles[1], imbalances[1], offset_hz=round(sign * offset, 1),
                      relative_db=round(relative, 1))]
    overs = ragchew(rng, a, b)[2:5]
    spec = qso_spec(overs, senders, round(RX_PITCH_HZ + jitter, 1), round(snr, 2), 1.0, tag=f"{filter_kind}, AGC {agc}",
                    turn_s=RX_TURN_S, **D17_EDGES, design=design)
    return [spec], rx, design


def rx_suite(seed: int = 1, per_cell: int = 2) -> list[RxRecording]:
    """Every (S500 cell, filter, AGC) cell, per_cell QSOs each: 6 x 2 x 3 x per_cell recordings, one QSO each."""
    out = []
    for snr_cell in RX_SNR_CELLS.numbers:
        for f_i, filter_kind in enumerate(RX_FILTERS):
            for a_i, agc in enumerate(RX_AGCS):
                for rep in range(per_cell):
                    rng = np.random.default_rng([seed, 92, snr_cell, f_i, a_i, rep])
                    specs, rx, design = _rx_qso(rng, snr_cell, filter_kind, agc)
                    noise_seed = 1_000_000 * seed + 10_000 * snr_cell + 1000 * f_i + 100 * a_i + rep
                    end = max(signal_end_s(s, p) for s, p in zip(specs, plan_intervals(specs, noise_seed)))
                    name = f"RX2-s{seed}-c{snr_cell}-{filter_kind}-{agc}-r{rep}"
                    out.append(RxRecording(name, noise_seed, round(end + 3.0, 1), rx, specs, design))
    return out


def rx_silence_suite(seed: int = 1) -> list[RxRecording]:
    """QSOs with the receiver silent at each turnover (its audio muted, as while transmitting): a CW filter, AGC off or fast,
    silences of 20 s or 60 s, 2 each, 8 recordings; S500 drawn from cells 2-5 (6-30 dB). Each turnover's gap is the silence plus
    4 s, the mute from 2 s after the over's end to 2 s before the next over; the card's floor (CARD_FLOOR_DB_PER_HZ) throughout."""
    out = []
    for a_i, agc in enumerate(("off", "fast")):
        for silence_s in (20.0, 60.0):
            for rep in range(2):
                rng = np.random.default_rng([seed, 93, a_i, int(silence_s), rep])
                snr_cell = int(rng.integers(2, 6))
                specs, rx, design = _rx_qso(rng, snr_cell, "cw", agc)
                specs = [replace(specs[0], turn_s=(silence_s + 4.0, silence_s + 4.0))]
                design = {**design, "group": "RX2-silence", "silence_s": silence_s}
                specs[0].design = design
                noise_seed = 9_000_000 + 1_000_000 * seed + 10_000 * a_i + 100 * int(silence_s) + rep
                plan = plan_intervals(specs, noise_seed)[0]
                start = specs[0].start_s
                mutes = [(round(start + a[1] + 2.0, 3), round(start + b[0] - 2.0, 3))
                         for a, b in zip(plan.transmissions, plan.transmissions[1:])]
                end = signal_end_s(specs[0], plan)
                out.append(RxRecording(f"RX2S-s{seed}-{agc}-{int(silence_s)}s-r{rep}", noise_seed, round(end + 3.0, 1), rx, specs,
                                       design, mutes))
    return out


# --- RX3: receivers of every kind, and the operator's own sending (rx-audio-2, after the owner's 2026-11-29 notes: "this program
# should be flexible enough to deal with any potential receiver"; "I always operate QSK"; his line out carries the sidetone). Each
# QSO is three overs: the other station, the operator's own over, the other station again. The operator's over reaches the audio
# only as the receiver's sidetone (a clean tone at the pitch, after the receiver's filter and AGC), the receiver muted during his
# key-downs (QSK, the main case) or for the whole over (semi break-in); with no sidetone his over is not in the audio and not in the
# reference. Values drawn over ranges; the K3's (his file's) calibration is one point within them (labeled where used).
RX3_FILTERS = ("cw", "cw-slow", "ssb")            # 8-pole CW, 4-pole CW (slow skirts), 4-pole SSB
RX3_CW_WIDTH = Cells((100.0, 500.0), "log", "Hz")
RX3_AGCS = ("off", "on")
RX3_ATTACK = Cells((0.001, 0.010), "log", "s")
RX3_DECAY = Cells((0.05, 1.0), "log", "s")
RX3_THRESHOLD = Cells((0.0, 10.0), "linear", "dB re the in-filter noise rms")
RX3_SIDETONES = ("qsk", "semi", "none")
RX3_SIDETONE_LEVEL = Cells((-20.0, 20.0), "linear", "dB re the other station's key-down")
RX3_SNR_CELLS = Cells((0.0, 12.0, 24.0, 36.0), "linear", "dB SNR in 500 Hz")
RX3_LINE = Cells((-50.0, -10.0), "linear", "dBFS rms of the whole recording")
RX3_CHANNELS = ("mono", "left", "right")


def _rx3_qso(rng, snr_cell: int, filter_kind: str, agc: str, sidetone: str):
    a, b = random_operator(rng), random_operator(rng)
    snr, d_snr = pick(RX3_SNR_CELLS, snr_cell, rng)
    speeds = [pick(RX_SPEED_CELLS, int(rng.integers(1, len(RX_SPEED_CELLS) + 1)), rng) for _ in range(2)]
    styles = [RX_STYLES[int(rng.integers(2))] for _ in range(2)]
    imbalances = [round(draw_imbalance_dits(rng), 3) for _ in range(2)]
    jitter, d_jitter = pick(RX_PITCH_JITTER, 1, rng)
    rx = ReceiverSpec(filter_kind="ssb" if filter_kind == "ssb" else "cw", order=4 if filter_kind == "cw" else 2)
    design = {"group": "RX3", "s500_db": d_snr, "speed_wpm": speeds[0][1], "operator_speed_wpm": speeds[1][1],
              "keying": styles[0], "operator_keying": styles[1], "pitch_jitter_hz": d_jitter, "filter": filter_kind, "agc": agc,
              "sidetone": sidetone}
    if rx.filter_kind == "cw":
        width, design["cw_width_hz"] = pick(RX3_CW_WIDTH, 1, rng)
        rx.bandwidth_hz = round(width, 1)
    if agc == "on":
        rx.agc = "on"
        attack, design["agc_attack_s"] = pick(RX3_ATTACK, 1, rng)
        decay, design["agc_decay_s"] = pick(RX3_DECAY, 1, rng)
        threshold, design["agc_threshold_db"] = pick(RX3_THRESHOLD, 1, rng)
        rx.attack_s, rx.decay_s, rx.threshold_db = round(attack, 5), round(decay, 4), round(threshold, 2)
    level, design["sidetone_db"] = pick(RX3_SIDETONE_LEVEL, 1, rng)
    line, design["line_dbfs"] = pick(RX3_LINE, 1, rng)
    channel = RX3_CHANNELS[int(rng.integers(3))]
    design["channel"] = channel
    caller = round(RX_PITCH_HZ + jitter, 1)
    senders = [Sender(a.call, round(speeds[0][0], 2), styles[0], imbalances[0]),
               # the operator: at the pitch exactly (his sidetone), never through the receiver (-300 dB there)
               Sender(b.call, round(speeds[1][0], 2), styles[1], imbalances[1], offset_hz=round(RX_PITCH_HZ - caller, 1),
                      relative_db=-300.0)]
    overs = ragchew(rng, a, b)[2:5]
    spec = qso_spec(overs, senders, caller, round(snr, 2), 1.0, tag=f"{filter_kind}, AGC {agc}, sidetone {sidetone}",
                    turn_s=RX_TURN_S, **D17_EDGES, design=design)
    return spec, rx, design, round(level, 2), round(line, 2), channel


def rx3_suite(seed: int = 3) -> list:
    """Every (filter, AGC, sidetone, S500 cell) cell once: 3 x 2 x 3 x 3 = 54 QSOs; the CW width, AGC times and threshold, sidetone
    level, line level and channel drawn within their ranges."""
    out = []
    for f_i, filter_kind in enumerate(RX3_FILTERS):
        for a_i, agc in enumerate(RX3_AGCS):
            for s_i, sidetone in enumerate(RX3_SIDETONES):
                for snr_cell in RX3_SNR_CELLS.numbers:
                    rng = np.random.default_rng([seed, 94, f_i, a_i, s_i, snr_cell])
                    spec, rx, design, level, line, channel = _rx3_qso(rng, snr_cell, filter_kind, agc, sidetone)
                    noise_seed = 20_000_000 + 1_000_000 * seed + 10_000 * f_i + 1000 * a_i + 100 * s_i + snr_cell
                    end = signal_end_s(spec, plan_intervals([spec], noise_seed)[0])
                    rec = RxRecording(f"RX3-s{seed}-{filter_kind}-{agc}-{sidetone}-c{snr_cell}", noise_seed, round(end + 3.0, 1), rx,
                                      [spec], design)
                    rec.sidetone = (sidetone, level)
                    rec.line_dbfs = line
                    rec.channel = channel
                    out.append(rec)
    return out


def _operator_audio(rec, n: int, fs: int = RX_RATE):
    """The operator's keying (0..1 at each sample, his over's own envelope) and its span, from the QSO's plan."""
    spec = rec.specs[0]
    plan = plan_intervals(rec.specs, rec.noise_seed)[0]
    env = np.zeros(n)
    span = None
    for (on, off), k in zip(plan.transmissions, plan.senders):
        if k != 1:
            continue
        part = [iv for iv in plan.intervals if on <= iv[0] and iv[1] <= off]
        env += keying_envelope(part, spec.start_s, n, fs, spec.edge_s, placement=spec.edge_placement)
        span = (spec.start_s + on, spec.start_s + off)
    return np.clip(env, 0.0, 1.0), span


def rx3_audio(rec, fs: int = RX_RATE) -> list:
    """RX3's channels: the receiver's line output (receiver_audio, the operator silent in it), muted for his key-downs (QSK) or his
    whole over (semi break-in), his sidetone added at the pitch, the card's floor, then the whole set to its line level; for a stereo
    channel the other one is another receiver's noise (a sub receiver) at the same level."""
    spec = rec.specs[0]
    n = int(round(rec.duration_s * fs))
    audio = receiver_audio(rec.specs, rec.rx, rec.duration_s, rec.noise_seed, fs)
    env, span = _operator_audio(rec, n, fs)
    mode, level_db = rec.sidetone
    t = np.arange(n) / fs
    if span is not None:
        mute = env.copy() if mode in ("qsk", "none") else ((t >= span[0] - 0.05) & (t <= span[1] + 0.3)).astype(float)
        audio = audio * (1.0 - mute)
        if mode != "none":
            # the other station's key-down amplitude in the line output (before any AGC): the generator's complex amplitude, which
            # the real part keeps, times the output's scale (derived)
            a_other = amplitude_for_snr(spec.snr_db, fs) * (10 ** (NOISE_DBFS_500 / 20.0) / (REAL_NOISE_SIGMA * math.sqrt(2.0 * 500.0 / fs)))
            audio = audio + a_other * 10 ** (level_db / 20.0) * env * np.cos(2.0 * np.pi * RX_PITCH_HZ * t)
    sigma = math.sqrt(10 ** (CARD_FLOOR_DB_PER_HZ / 10.0) * fs / 2.0)
    audio = audio + sigma * np.random.default_rng([rec.noise_seed, 78]).standard_normal(n)
    rms = float(np.sqrt(np.mean(audio ** 2)))
    audio = audio * (10 ** (rec.line_dbfs / 20.0) / max(rms, 1e-12))
    if rec.channel == "mono":
        return [audio]
    other = np.random.default_rng([rec.noise_seed, 79]).standard_normal(n) * float(np.sqrt(np.mean(audio ** 2)))
    return [audio, other] if rec.channel == "left" else [other, audio]


def write_rx3_suite(recordings: list, out_dir: Path, only: str | None = None) -> None:
    """RX3's WAVs (mono or stereo), labels (the operator's over in the reference only when his sidetone is in the audio) and
    manifest (with each recording's channel)."""
    out_dir.mkdir(parents=True, exist_ok=True)
    entries = []
    for rec in recordings:
        wav = out_dir / f"{rec.name}.wav"
        entries.append({"name": rec.name, "group": "RX3", "oracle": False, "wav": wav.name, "labels": wav.with_suffix(".json").name,
                        "station_labels": None, "receiver": asdict(rec.rx), "channel": rec.channel})
        if only is not None and not re.search(only, rec.name):
            continue
        clipped = write_wav_channels(wav, rx3_audio(rec))
        lab = labels(rec.specs, RX_RATE, rec.duration_s, seed=rec.noise_seed)
        sig = lab["signals"][0]
        if rec.sidetone[0] == "none":
            sig["transmissions"] = [tx for tx in sig["transmissions"] if tx["sender_index"] != 1]
            sig["text"] = " ".join(tx["text"] for tx in sig["transmissions"])
        extra = {"recording": rec.name, "group": "RX3", "oracle": False, "receiver": asdict(rec.rx), "receiver_audio": True,
                 "clipped_samples": clipped, "sidetone": {"mode": rec.sidetone[0], "level_db": rec.sidetone[1]},
                 "line_dbfs": rec.line_dbfs, "channel": rec.channel}
        wav.with_suffix(".json").write_text(json.dumps({**lab, **extra}, indent=2) + "\n")
        print(f"wrote {wav.name} ({rec.duration_s:.0f} s{', %d clipped' % clipped if clipped else ''})")
    (out_dir / "manifest.json").write_text(json.dumps({"suite": "rx3", "recordings": entries}, indent=2) + "\n")


def write_rx_suite(recordings: list[RxRecording], out_dir: Path, only: str | None = None) -> None:
    """Each recording's WAV, its labels (one per QSO: the plain decoder's pane is scored against the whole QSO) and its
    labels per station, with the receiver recorded in both; and manifest.json."""
    out_dir.mkdir(parents=True, exist_ok=True)
    entries = []
    for rec in recordings:
        wav = out_dir / f"{rec.name}.wav"
        entries.append({"name": rec.name, "group": "RX2", "oracle": False, "wav": wav.name,
                        "labels": wav.with_suffix(".json").name, "station_labels": f"{rec.name}.stations.json",
                        "receiver": asdict(rec.rx)})
        if only is not None and not re.search(only, rec.name):
            continue
        audio = receiver_audio(rec.specs, rec.rx, rec.duration_s, rec.noise_seed)
        if rec.mutes:
            for start, end in rec.mutes:
                audio[int(start * RX_RATE):int(end * RX_RATE)] = 0.0
            sigma = math.sqrt(10 ** (CARD_FLOOR_DB_PER_HZ / 10.0) * RX_RATE / 2.0)  # one-sided density x fs / 2 (derived)
            audio = audio + sigma * np.random.default_rng([rec.noise_seed, 78]).standard_normal(len(audio))
        clipped = write_mono_wav(wav, audio)
        extra = {"recording": rec.name, "group": "RX2", "oracle": False, "receiver": asdict(rec.rx),
                 "receiver_audio": True, "clipped_samples": clipped, "mutes_s": [list(m) for m in rec.mutes]}
        lab = labels(rec.specs, RX_RATE, rec.duration_s, seed=rec.noise_seed)
        wav.with_suffix(".json").write_text(json.dumps({**lab, **extra}, indent=2) + "\n")
        per_station = station_labels(rec.specs, RX_RATE, rec.duration_s, seed=rec.noise_seed)
        (out_dir / f"{rec.name}.stations.json").write_text(json.dumps({**per_station, **extra}, indent=2) + "\n")
        print(f"wrote {wav.name} ({rec.duration_s:.0f} s{', %d clipped' % clipped if clipped else ''})")
    (out_dir / "manifest.json").write_text(json.dumps({"suite": "rx2", "recordings": entries}, indent=2) + "\n")


def main(argv=None) -> None:
    parser = argparse.ArgumentParser(description="Receiver-audio QSOs (rx-audio-2): mono 48 kHz WAVs and their labels.")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--per-cell", type=int, default=2)
    parser.add_argument("--only", default=None, help="a regular expression: write only the recordings it matches")
    parser.add_argument("--silence", action="store_true", help="the silence group (rx_silence_suite) instead")
    parser.add_argument("--rx3", action="store_true", help="RX3, receivers of every kind and the operator's sidetone, instead")
    args = parser.parse_args(argv)
    if args.rx3:
        write_rx3_suite(rx3_suite(args.seed), args.out, args.only)
        return
    recs = rx_silence_suite(args.seed) if args.silence else rx_suite(args.seed, args.per_cell)
    write_rx_suite(recs, args.out, args.only)


if __name__ == "__main__":
    main()
