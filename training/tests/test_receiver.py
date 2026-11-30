"""The receiver-audio generator (kz4ap_synth.receiver): the IF filter's response, the noise's level, the AGC's compression, the
set's jittered grid and its labels."""

import json
import math

import numpy as np

from kz4ap_synth.generate import SignalSpec
from kz4ap_synth.receiver import (NOISE_DBFS_500, REAL_NOISE_SIGMA, RX_RATE, ReceiverSpec, filter_response, noise_bandwidth_hz,
                                  receiver_audio, rx_suite, write_rx_suite)


def test_the_cw_filter_is_unity_at_its_center_and_3_db_down_at_its_edges():
    rx = ReceiverSpec("cw", center_hz=600.0, bandwidth_hz=300.0)
    lo, hi = rx.edges_hz()
    assert math.isclose(lo * hi, 600.0 ** 2, rel_tol=1e-12)  # geometric centering
    assert math.isclose(hi - lo, 300.0, rel_tol=1e-12)
    h = np.abs(filter_response(np.array([600.0, lo, hi, 1500.0]), rx))
    assert abs(20 * math.log10(h[0])) < 1e-9
    assert abs(20 * math.log10(h[1]) + 3.0103) < 0.01 and abs(20 * math.log10(h[2]) + 3.0103) < 0.01
    # 8 poles: at 1.5 kHz x = (1500^2 - 600^2) / (300 x 1500) = 4.2, |H|^2 = 1 / (1 + x^8): -49.8 dB (derived, unwarped)
    assert -51.0 < 20 * math.log10(h[3]) < -48.5
    # A Butterworth band-pass of 8 poles has a noise bandwidth a little over its -3 dB width (derived: pi/(2n sin(pi/2n)) = 1.026)
    assert 1.0 < noise_bandwidth_hz(rx) / 300.0 < 1.06


def test_the_noise_reads_its_level_in_500_hz_at_the_filter_center():
    rx = ReceiverSpec("ssb")
    audio = receiver_audio([], rx, 20.0, seed=3)
    spectrum = np.abs(np.fft.rfft(audio)) ** 2
    f = np.fft.rfftfreq(len(audio), 1.0 / RX_RATE)
    band = (f > 1250.0) & (f < 1750.0)  # 500 Hz at the middle of the 300-2700 Hz filter
    power_500 = 2.0 * spectrum[band].sum() / len(audio) ** 2  # one-sided: the real signal's power in the band, FS^2
    assert abs(10 * math.log10(power_500) - NOISE_DBFS_500) < 0.5


def test_the_agc_compresses_a_strong_station_and_leaves_noise_alone():
    rx_off = ReceiverSpec("cw", bandwidth_hz=400.0)
    rx_fast = ReceiverSpec("cw", bandwidth_hz=400.0, agc="fast", decay_s=0.08)
    carrier = [SignalSpec("T", 600.0, 10.0, 30.0, 1.0, tune_s=4.0)]  # a 4 s key-down at +30 dB S500
    off = receiver_audio(carrier, rx_off, 8.0, seed=5)
    fast = receiver_audio(carrier, rx_fast, 8.0, seed=5)
    on = slice(int(2.0 * RX_RATE), int(4.5 * RX_RATE))
    quiet = slice(int(6.5 * RX_RATE), int(8.0 * RX_RATE))
    gain_on = 10 * math.log10(np.mean(fast[on] ** 2) / np.mean(off[on] ** 2))
    gain_quiet = 10 * math.log10(np.mean(fast[quiet] ** 2) / np.mean(off[quiet] ** 2))
    # (30 + 10 log10(500/400) + 3 - (3 + 2)) dB of envelope over the threshold, x (1 - 1/10): about -26 dB (derived)
    assert -29.0 < gain_on < -23.0
    assert -3.0 < gain_quiet < 0.0  # noise alone moves it a little: its envelope's peaks pass the threshold (-1.8 dB measured)
    assert REAL_NOISE_SIGMA == 0.01


def test_the_set_is_a_jittered_grid_with_labels_per_qso(tmp_path):
    recs = rx_suite(seed=1, per_cell=1)
    assert len(recs) == 6 * 2 * 3
    cells = {(r.design["s500_db"]["cell"], r.design["filter"], r.design["agc"]) for r in recs}
    assert len(cells) == 36
    for r in recs:
        lo, hi = r.design["s500_db"]["range"]
        assert lo <= r.specs[0].snr_db <= hi
        assert 10.0 <= r.specs[0].senders[0].wpm <= 25.0 and 10.0 <= r.specs[0].senders[1].wpm <= 25.0
        assert abs(r.specs[0].senders[1].offset_hz) <= 50.0
        if r.rx.filter_kind == "cw":
            assert 200.0 <= r.rx.bandwidth_hz <= 500.0
    short = [r for r in recs if r.name == "RX2-s1-c6-cw-fast-r0"]
    write_rx_suite(short, tmp_path)
    labels = json.loads((tmp_path / "RX2-s1-c6-cw-fast-r0.json").read_text())
    assert labels["receiver_audio"] is True and labels["receiver"]["agc"] == "fast"
    assert len(labels["signals"]) == 1 and len(labels["signals"][0]["transmissions"]) == 3
    stations = json.loads((tmp_path / "RX2-s1-c6-cw-fast-r0.stations.json").read_text())
    assert len(stations["signals"]) == 2


def test_the_silence_group_mutes_each_turnover():
    from kz4ap_synth.generate import plan_intervals
    from kz4ap_synth.receiver import rx_silence_suite
    recs = rx_silence_suite(seed=1)
    assert len(recs) == 8
    for r in recs:
        plan = plan_intervals(r.specs, r.noise_seed)[0]
        tx = [(r.specs[0].start_s + a, r.specs[0].start_s + b) for a, b in plan.transmissions]
        assert len(r.mutes) == len(tx) - 1 == 2
        for (start, end), (_, off), (on, _) in zip(r.mutes, tx, tx[1:]):
            assert off < start < end < on
            assert abs((end - start) - r.design["silence_s"]) < 0.01


def test_rx3_spans_receivers_and_the_operators_sidetone(tmp_path):
    import wave as wavmod
    from kz4ap_synth.receiver import RX3_LINE, rx3_suite, write_rx3_suite
    recs = rx3_suite(seed=3)
    assert len(recs) == 3 * 2 * 3 * 3
    assert len({(r.design["filter"], r.design["agc"], r.design["sidetone"], r.design["s500_db"]["cell"]) for r in recs}) == 54
    assert {r.channel for r in recs} == {"mono", "left", "right"}
    for r in recs:
        assert RX3_LINE.edges[0] <= r.line_dbfs <= RX3_LINE.edges[1]
        assert r.specs[0].senders[1].relative_db == -300.0  # the operator never through the receiver
        if r.rx.filter_kind == "cw":
            assert 100.0 <= r.rx.bandwidth_hz <= 500.0
    one = [r for r in recs if r.design["sidetone"] == "none" and r.channel != "mono"][0]
    one.duration_s = 20.0  # a short piece: the labels and the channels, not the decode
    write_rx3_suite([one], tmp_path)
    lab = json.loads((tmp_path / f"{one.name}.json").read_text())
    assert all(tx["sender_index"] != 1 for tx in lab["signals"][0]["transmissions"])  # no sidetone: not in the reference
    with wavmod.open(str(tmp_path / f"{one.name}.wav")) as w:
        assert w.getnchannels() == 2
    assert json.loads((tmp_path / "manifest.json").read_text())["recordings"][0]["channel"] == one.channel
