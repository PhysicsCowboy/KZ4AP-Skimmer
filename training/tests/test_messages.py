import os
import re
from pathlib import Path

import numpy as np
import pytest

from kz4ap_synth.messages import (
    US_PREFIXES_2,
    VE3NEA_CHAR_WEIGHTS,
    VE3NEA_WORD_LENGTH_PROBS,
    callsign,
    contest_exchange,
    issued_suffix,
    us_form_issued,
    cq_call,
    ragchew,
    random_operator,
    random_text,
)
from kz4ap_synth.morse import CODES, symbols

CALL_PATTERN = re.compile(r"^[A-Z]{1,2}\d[A-Z]{1,3}(/P)?$")


def test_the_engines_symbol_prior_is_these_weights():
    # engine/src/viterbi/symbol_prior.cpp keeps a copy of VE3NEA_CHAR_WEIGHTS, the new decoder's symbol prior: a weight
    # changed here only would leave the decoder with the old one, without an error.
    from pathlib import Path

    source = (Path(__file__).resolve().parents[2] / "engine" / "src" / "viterbi" / "symbol_prior.cpp").read_text(encoding="utf-8")
    block = re.search(r"// VE3NEA_CHAR_WEIGHTS begin(.*?)// VE3NEA_CHAR_WEIGHTS end", source, re.S)
    assert block is not None
    rows = re.findall(r'\{"([^"]+)", (\d+)\}', block.group(1))
    assert {symbol: int(count) for symbol, count in rows} == VE3NEA_CHAR_WEIGHTS
    assert len(rows) == len(VE3NEA_CHAR_WEIGHTS)


def _qso(seed, chat_rounds=0):
    rng = np.random.default_rng(seed)
    return ragchew(rng, random_operator(rng), random_operator(rng), chat_rounds)


def _words(over):
    return over.text.split()


def test_callsigns_look_real():
    rng = np.random.default_rng(1)
    calls = [callsign(rng) for _ in range(500)]
    assert all(CALL_PATTERN.match(c) for c in calls)
    assert len(set(calls)) > 450
    assert any(c.endswith("/P") for c in calls)


_PARTS = re.compile(r"^([A-Z]{1,2})(\d)([A-Z]{1,3})(/P)?$")


def _parts(call):
    match = _PARTS.match(call)
    assert match, call
    return match.group(1), match.group(3)


@pytest.mark.parametrize("prefix, suffix, issued", [
    ("AA", "IQY", False), ("AA", "IQ", True), ("AA", "I", True), ("AL", "ABC", False), ("AK", "AB", True),
    ("AF", "EMA", True), ("NA", "ABC", False), ("NF", "EMA", True), ("NC", "AB", True), ("KA", "ABC", True),
    ("WD", "XYZ", True), ("N", "ABC", True), ("W", "AB", True), ("K", "A", True), ("K", "X", False),
    ("DL", "ABC", True), ("JA", "X", True)])
def test_the_fccs_forms(prefix, suffix, issued):
    # 47 CFR 97.3(a)(11) as the engine's us_form reads it: AA-AL and NA-NZ take 1 or 2 letters (FEMA's ?F#EMA aside), a
    # 1x1 never ends in X; prefixes outside the US series are not judged.
    assert us_form_issued(prefix, suffix) == issued


def _draws(draw, seed, count):
    """count calls drawn twice from one seed, without and with issued_only, and whether the generators' states agreed
    after every draw."""
    a, b = np.random.default_rng(seed), np.random.default_rng(seed)
    pairs, same_state = [], True
    for _ in range(count):
        pairs.append((draw(a, False), draw(b, True)))
        same_state &= a.bit_generator.state == b.bit_generator.state
    return pairs, same_state


@pytest.mark.parametrize("which", ["messages.callsign", "generate.random_callsign"])
def test_drawn_us_calls_are_issued_forms_from_the_same_draws(which):
    from kz4ap_synth.generate import random_callsign

    draw = callsign if which == "messages.callsign" else random_callsign
    pairs, same_state = _draws(draw, 11, 20000)
    # The fix draws nothing more or less: every later draw of a seed is unchanged.
    assert same_state
    changed = 0
    for old, new in pairs:
        prefix, suffix = _parts(new)
        assert us_form_issued(prefix, suffix), new
        old_prefix, old_suffix = _parts(old)
        assert old_prefix == prefix and old[len(prefix)] == new[len(prefix)] and old.endswith("/P") == new.endswith("/P")
        if us_form_issued(old_prefix, old_suffix):
            assert new == old
        else:
            changed += 1
            assert suffix == issued_suffix(old_prefix, old_suffix)
            assert suffix == old_suffix[:2] or (old_suffix, suffix) == ("X", "Y")
    # The old draws did give forms never issued (AA3IQY, AB7YDF, NA1ABC, K1X), so the test bites.
    assert changed > 0


_ULS = Path(os.environ.get("KZ4AP_ULS_EVER", Path(__file__).resolve().parents[2] / "build" / "uls" / "ever.txt"))


@pytest.mark.skipif(not _ULS.exists(), reason="the FCC's list of calls ever issued (build/uls/ever.txt) is not here")
def test_the_rule_matches_the_fccs_file():
    # Every two-letter US form the generator can draw: issued by the rule exactly when the FCC's HD.dat holds calls of
    # it (FEMA's AF#EMA and NF#EMA left out, as the rule names them).
    from kz4ap_synth.generate import CALL_PREFIXES

    seen = set()
    for word in _ULS.read_text(encoding="ascii", errors="replace").split():
        match = _PARTS.match(word)
        if match and match.group(3) != "EMA":
            seen.add((match.group(1), len(match.group(3))))
    prefixes = {p for p in (*US_PREFIXES_2, *CALL_PREFIXES) if len(p) == 2 and p[0] in "AKNW"}
    assert prefixes
    for prefix in sorted(prefixes):
        for length in (1, 2, 3):
            assert us_form_issued(prefix, "B" * length) == ((prefix, length) in seen), (prefix, length)


def test_the_same_seed_gives_the_same_text():
    assert _qso(3, chat_rounds=1) == _qso(3, chat_rounds=1)
    assert _qso(3) != _qso(4)
    assert random_text(np.random.default_rng(5), 50) == random_text(np.random.default_rng(5), 50)


def test_every_symbol_can_be_keyed():
    texts = [o.text for o in _qso(6, chat_rounds=2)]
    rng = np.random.default_rng(7)
    texts += [cq_call(rng, "K1ABC"), random_text(rng, 300)]
    texts += [contest_exchange(rng, "K1ABC", "W9XYZ") for _ in range(50)]
    for text in texts:
        for word in text.split():
            assert all(s in CODES for s in symbols(word)), word


def test_overs_alternate_starting_with_the_cq():
    overs = _qso(8, chat_rounds=2)
    assert len(overs) == 8 + 2 * 2
    assert [o.sender for o in overs] == [0, 1] * 6
    assert _words(overs[0])[:2] == ["CQ", "CQ"]
    assert _words(overs[0])[-1] == "K"


def test_prosigns_sit_where_operators_send_them():
    overs = _qso(9, chat_rounds=1)
    for over in overs[1:-2]:
        assert _words(over)[-1] in ("<AR>", "<KN>")
    for over in overs[-2:]:
        assert _words(over)[-1] == "<SK>"
    assert all("<SK>" not in _words(o) for o in overs[:-2])
    for over in overs:
        words = _words(over)
        bt = [i for i, w in enumerate(words) if w == "<BT>"]
        assert all(0 < i < len(words) - 1 for i in bt)            # never first or last
        assert all(b - a > 1 for a, b in zip(bt, bt[1:]))          # never two in a row


def test_a_ragchew_carries_the_usual_content_and_abbreviations():
    rng = np.random.default_rng(10)
    a, b = random_operator(rng), random_operator(rng)
    text = " ".join(o.text for o in ragchew(rng, a, b))
    words = set(text.split())
    for abbreviation in ("FB", "OM", "TNX", "UR", "HR", "ES", "WX", "RIG", "ANT", "PWR", "73", "GL", "RST",
                         "NAME", "QTH"):
        assert abbreviation in words, abbreviation
    assert "HPE CUAGN" in text
    for fact in (a.call, b.call, a.name, b.name, a.qth, b.qth, a.rig, b.rig, a.antenna, b.antenna,
                 f"{a.power_w}W", f"{b.power_w}W"):
        assert fact in text, fact


def test_contest_exchanges_include_cq_reports_and_tu():
    rng = np.random.default_rng(11)
    texts = [contest_exchange(rng, "K1ABC", "W9XYZ") for _ in range(200)]
    assert any(t.startswith("CQ TEST K1ABC") for t in texts)
    assert any(t.startswith("W9XYZ 5NN ") for t in texts)
    assert "TU K1ABC" in texts


def test_random_text_follows_ve3nea_statistics():
    words = random_text(np.random.default_rng(12), 20000).split()
    p = np.array(VE3NEA_WORD_LENGTH_PROBS) / sum(VE3NEA_WORD_LENGTH_PROBS)
    lengths = np.array([len(symbols(w)) for w in words])
    assert np.mean(lengths) == pytest.approx(np.sum(np.arange(len(p)) * p), abs=0.05)  # 3.06 characters
    chars = [s for w in words for s in symbols(w)]
    total = sum(VE3NEA_CHAR_WEIGHTS.values())
    for c in ("E", "T", "N", "<BT>", "/"):
        assert chars.count(c) / len(chars) == pytest.approx(VE3NEA_CHAR_WEIGHTS[c] / total, abs=0.004), c
    assert min(lengths) >= 1 and max(lengths) <= 16
