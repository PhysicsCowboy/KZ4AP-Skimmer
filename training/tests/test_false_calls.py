"""D1a's false-call judges: their parts, the combination rule, the labels' split and places, the calibration's intervals and the
shares. Every call and text here is made up (W1ABC-like forms); no decoded on-air text."""

import pytest

from kz4ap_proto import false_calls as F
from kz4ap_proto import rbn_judge as RJ


def test_transmissions_split_on_gaps():
    assert F.transmissions([]) == 0
    assert F.transmissions([0.0, 2.0, 5.0]) == 1                  # one CQ: readings a few s apart
    assert F.transmissions([0.0, 2.0, 20.0, 21.0, 40.0]) == 3
    assert F.transmissions([40.0, 0.0, 20.0]) == 3                # order does not matter


def test_truncation_and_related():
    assert F.truncation_of("KX9XJ", "KX9XJQ")
    assert F.truncation_of("N0Z", "N0ZTA")                        # two characters
    assert not F.truncation_of("N0Z", "N0ZTAB")                   # three: too far
    assert F.truncation_of("X9XJQ", "KX9XJQ")                     # cut at the front
    assert not F.truncation_of("KX9XJQ", "KX9XJ")
    assert F.related("W1ABD", "W1ABC") and F.related("KX9XJ", "KX9XJQ") and not F.related("W1ABC", "K2XYZ")


def test_word_forms_strip_cw_words():
    assert "W1ABC" in F.word_forms("DEW1ABC")
    assert "W1ABC" in F.word_forms("W1ABCK")
    assert "W1ABC" in F.word_forms("CQW1ABCTU")
    assert "W1AB" not in F.word_forms("W1ABC")


def test_deepcw_ruling():
    assert F.deepcw_ruling("W9XQZ", ["CQ CQ DE W9 XQZ W9XQZ K"]) == (F.REAL, "W9XQZ")
    assert F.deepcw_ruling("W9XQZ", ["EE DEW9XQZ E"]) == (F.REAL, "DEW9XQZ")
    assert F.deepcw_ruling("KX9XJ", ["CQ KX9XJQ KX9XJQ"]) == (F.FALSE, "KX9XJQ")   # a truncation of what DeepCW read
    assert F.deepcw_ruling("W1ABD", ["DE W1ABC K"]) == (F.FALSE, "W1ABC")
    assert F.deepcw_ruling("W1ABC", ["5?TT.E/9Q."]) == ("", "")
    assert F.deepcw_ruling("W1ABC", ["W1ABD", "W1ABC"]) == (F.REAL, "W1ABC")       # real anywhere wins
    assert F.deepcw_ruling("K7QXW", ["K7 Q X W K 7 Q"]) == (F.REAL, "K7 Q X W")      # spaced apart, joined
    assert F.deepcw_ruling("K7QXL", ["TTE DE K7 QXL EE"]) == (F.REAL, "K7 QXL")
    assert F.deepcw_ruling("K7QXW", ["K 7 Q"]) == ("", "")                           # joins never make a false ruling


def _rulings(**kw):
    r = {j: "" for j in F.JUDGES}
    r.update(kw)
    return r


def test_combine_order():
    assert F.combine(_rulings()) == ""
    assert F.combine(_rulings(rbn=F.REAL, neighbor=F.FALSE)) == F.REAL          # the RBN first
    assert F.combine(_rulings(neighbor=F.FALSE, others=F.REAL)) == F.FALSE      # then a bust's evidence
    assert F.combine(_rulings(fcc=F.FALSE, deepcw=F.REAL)) == F.FALSE
    assert F.combine(_rulings(deepcw=F.FALSE, others=F.REAL)) == F.REAL         # real evidence over DeepCW's contrary word
    assert F.combine(_rulings(deepcw=F.FALSE)) == F.FALSE
    assert F.combine(_rulings(repeats=F.REAL)) == ""                            # repeats alone rule nothing


def test_combine_fcc_guard(monkeypatch):
    # an active license with other real evidence is not overruled by a neighbor; without that evidence it is
    assert F.combine(_rulings(neighbor=F.FALSE, others=F.REAL, fcc_active="1")) == F.REAL
    assert F.combine(_rulings(neighbor=F.FALSE, fcc_active="1")) == F.FALSE
    monkeypatch.setattr(F, "NEIGHBOR_FCC_GUARD", False)
    assert F.combine(_rulings(neighbor=F.FALSE, others=F.REAL, fcc_active="1")) == F.FALSE


def test_busts_and_coincidence():
    b = F.busts_of("K1AB")
    assert "K1AC" in b and "K1ABC" in b and "K1A" in b and "K1AB" not in b
    assert all(F.base_call(x) == x for x in b)
    hits, total = F.coincidence({"K1AB", "K1AC", "W9ZZZ"})
    assert hits == 2 and total > 100                              # K1AB <-> K1AC, both ways


def test_clopper_pearson():
    lo, hi = F.clopper_pearson(0, 15)
    assert lo == 0.0 and hi == pytest.approx(0.2180, abs=1e-3)    # 1 - 0.025^(1/15)
    lo, hi = F.clopper_pearson(5, 10)
    assert lo == pytest.approx(0.1871, abs=1e-3) and hi == pytest.approx(0.8129, abs=1e-3)
    assert F.clopper_pearson(0, 0) == (0.0, 1.0)


def test_cws_spots_and_readings(tmp_path):
    spots = tmp_path / "spots.txt"
    spots.write_text("11:18:10.1 Welcome\n"
                     "11:18:23.6 DX de -#:            5.5  W9XQZ          49 dB  29 WPM  DE            0000Z\n"
                     "11:18:34.5 DX de -#:           -2.2  K8QQJ/P        26 dB  39 WPM  CQ            0000Z\n"
                     "11:18:40.0 DX de -#:           -2.2  K8QQJ          26 dB  39 WPM                0000Z\n", encoding="latin-1")
    s = F.read_cws_spots(spots, open_local_s=11 * 3600 + 18 * 60 + 10.0, from_s=100.0)
    assert [(x.base, round(x.t_s, 1), x.freq_hz, x.tag) for x in s] == [
        ("W9XQZ", 113.6, 5500.0, "DE"), ("K8QQJ", 124.5, -2200.0, "CQ"), ("K8QQJ", 130.0, -2200.0, "")]
    rd = tmp_path / "r.csv"
    rd.write_text("call,how,role,doubled,start_s,end_s,freq_hz,margin_nats,qso_frame,cq,de\n"
                  "W9XQZ,whole,sender,1,9.5,11,5507,-1,1,1,1\nT5QQ,whole,unknown,0,1,2,6600,-1,0,0,0\n"
                  "5NN,whole,unknown,0,3,4,1,-1,0,0,0\n", encoding="utf-8")
    r = F.read_readings(rd, from_s=10.0)
    assert [(x.base, x.start_s, x.role, x.cq) for x in r] == [("T5QQ", 11.0, "unknown", False), ("W9XQZ", 19.5, "sender", True)]
    import csv
    with rd.open(encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f))
    assert all(None not in row for row in rows)  # no value beyond the header's columns
    assert (rows[0]["cq"], rows[0]["de"]) == ("1", "1")


def _ev(**kw):
    base = dict(recording="R", program="ours", call="W1ABC", place_hz=0.0, rbn_class="unspotted", us_license="active", in_scp=False,
                other_program=False, readings=[], at_place=[], named_near=0, other_track=0, tx_at_place=0)
    base.update(kw)
    return F.Evidence(**base)


def test_judge_all():
    j = F.judge_all(_ev(rbn_class="rbn_window", us_license="never", in_scp=True, tx_at_place=2, named_near=1, other_program=True))
    assert j == dict(rbn=F.REAL, others=F.REAL, repeats=F.REAL, fcc=F.FALSE, neighbor="", deepcw="", scp=F.REAL, other_program=F.REAL,
                     fcc_active="")
    assert F.judge_all(_ev(call="HQ9X", in_scp=True))["scp"] == ""          # under SCP_MIN_CHARS: no ruling
    assert F.judge_all(_ev(neighbor="W1ABD (RBN-confirmed)"))["neighbor"] == F.FALSE
    assert F.judge_all(_ev())["fcc_active"] == "1"


def _reading(base, t, f, role="unknown"):
    return F.Reading(base, base, "whole", role, t, t + 1.0, f, False)


def test_evidence_neighbor_and_places():
    rs = [_reading("KX9XJ", 10, 100), _reading("KX9XJQ", 30, 102), _reading("KX9XJQ", 60, 101), _reading("KX9XJQ", 90, 100),
          _reading("KX9XJQ", 300, 400, "named")]
    idx = F.RecordingIndex(rs)
    row = dict(recording="R", call="KX9XJ", ours_freq_hz="100", rbn_class="unspotted", us_license="never", in_scp="0", ours="1")
    ev = F.evidence(row, "ours", idx, set(), [], reported={"KX9XJ", "KX9XJQ"})
    assert ev.tx_at_place == 1 and ev.neighbor.startswith("KX9XJQ")
    # a neighbor must be a reported call (or the RBN's): read but never reported, it rules nothing
    assert F.evidence(row, "ours", idx, set(), [], reported={"KX9XJ"}).neighbor == ""
    assert F.evidence(row, "ours", idx, {"KX9XJQ"}, [], reported={"KX9XJ"}).neighbor == "KX9XJQ (RBN-confirmed)"
    # the longer call is not ruled a bust of its own truncation; the named reading 300 Hz away is another station sending it
    row2 = dict(row, call="KX9XJQ", us_license="")
    ev2 = F.evidence(row2, "ours", idx, {"KX9XJ"}, [], reported={"KX9XJ", "KX9XJQ"})
    assert ev2.neighbor == "" and ev2.tx_at_place == 3 and ev2.named_near == 1
    # judged at a labeled clip's place instead of the list's
    ev3 = F.evidence(row2, "ours", idx, set(), [], place_hz=400.0)
    assert ev3.place_hz == 400.0 and ev3.tx_at_place == 0 and len(ev3.at_place) == 1


def test_support_leaves_named_out(monkeypatch):
    idx = F.RecordingIndex([_reading("W1ABC", 0, 100, "named"), _reading("W1ABC", 30, 100), _reading("W1ABC", 60, 100, "named")])
    assert idx.support("W1ABC", 100.0) == 1
    monkeypatch.setattr(F, "NEIGHBOR_SUPPORT_NAMED", True)
    assert idx.support("W1ABC", 100.0) == 3


def test_others_modes(monkeypatch):
    rs = [_reading("W1ABC", 10, 100), _reading("W1ABC", 50, 200), _reading("W1ABC", 90, 250, "sender")]
    idx = F.RecordingIndex(rs)
    row = dict(recording="R", call="W1ABC", ours_freq_hz="100", rbn_class="unspotted", us_license="", in_scp="0", ours="1")
    counts = {}
    for mode in ("any", "framed", "not_own", "named"):
        monkeypatch.setattr(F, "OTHERS_MODE", mode)
        counts[mode] = F.evidence(row, "ours", idx, set(), []).other_track
    assert counts == dict(any=2, framed=1, not_own=0, named=0)


def test_cws_place():
    rs = [_reading("W1ABC", 0, 5530.0), _reading("W1ABC", 9, 5534.0), _reading("W1ABC", 20, 7000.0)]
    assert F.cws_place([5500.0, 5600.0], rs) == 5532.0               # spots' median 5550 Hz, snapped to our two readings near it
    assert F.cws_place([9000.0], rs) == 9000.0                       # none within CWS_SNAP_HZ: as spotted


def test_pick_and_clip_jobs():
    assert F.pick([1, 2], 3) == [1, 2]
    assert F.pick(list(range(10)), 3) == [0, 5, 9]
    rs = [_reading("W1ABC", t, 1000.0 + 0.5 * i) for i, t in enumerate((100.0, 102.0, 200.0, 300.0, 400.0))]
    jobs = F.clip_jobs(_ev(at_place=rs, place_hz=1000.0))
    assert [j["t0_s"] for j in jobs] == [100.0 - F.CLIP_BEFORE_S, 300.0 - F.CLIP_BEFORE_S, 400.0 - F.CLIP_BEFORE_S]
    assert [j["freq_hz"] for j in jobs] == [1000.0, 1001.5, 1002.0]           # each clip one reading's time and frequency
    spot = F.clip_jobs(_ev(place_hz=500.0, cws_times=[50.0, 52.0, 900.0]))
    assert len(spot) == F.SPOT_TIMES_PER_CALL * len(F.SPOT_OFFSETS_HZ) and {j["basis"] for j in spot} == {"spot"}
    assert sorted({j["freq_hz"] for j in spot}) == [460.0, 500.0, 540.0]
    assert F.clip_jobs(_ev()) == [] and F.clip_jobs(_ev(), fallback_s=40.0)[0]["basis"] == "list"


def test_population(tmp_path):
    rbn = tmp_path / "day.csv"
    rbn.write_text("callsign,de_pfx,de_cont,freq,band,dx,dx_pfx,dx_cont,mode,db,date,speed,tx_mode\n"
                   "W3XX,K,NA,7030.0,40m,K1AB,K,NA,CQ,10,2026-11-17 12:31:00,25,CW\n"
                   "N2XX,K,NA,7031.0,40m,K1AB,K,NA,CQ,10,2026-11-17 12:32:00,25,CW\n"
                   "N2XX,K,NA,7031.0,40m,W2XY,K,NA,CQ,10,2026-11-17 18:00:00,25,CW\n", encoding="utf-8")
    ours = tmp_path / "ours.csv"
    ours.write_text("call,base,freq_hz,freq_khz,first_s,reported_s,last_s,count,points,known,heard,framed,first_utc,last_utc,cq,de\n"
                    "K1AB,K1AB,0.0,,5.0,6,7,3,3,0,1,1,,,1,0\nW2XY,W2XY,500.0,,8.0,9,9,2,2,0,1,1,,,0,0\n"
                    "Q9Q,Q9Q,1.0,,1,1,1,1,1,0,1,1,,,0,0\n", encoding="utf-8")
    spots = tmp_path / "spots.txt"
    spots.write_text("12:30:10.0 DX de -#:            0.0  K1AB           49 dB  29 WPM  CQ            0000Z\n"
                     "12:30:20.0 DX de -#:            9.9  K3ZZ           20 dB  29 WPM                0000Z\n", encoding="latin-1")
    rec = F.Recording("R", "d1a23", str(rbn), RJ.Window(RJ.parse_utc("2026-11-17 12:30:00"), 600.0, 7030.0), str(ours), str(spots),
                      12 * 3600 + 30 * 60.0, 0.0)
    pop = F.population([rec], {"K1AB": "active"}, set())
    by = {r["call"]: r for r in pop}
    assert set(by) == {"K1AB", "W2XY", "K3ZZ", "Q9Q"}
    assert (by["K1AB"]["rbn_class"], by["K1AB"]["rbn_skimmers"], by["K1AB"]["ours_cq"], by["K1AB"]["cwskimmer_cq"]) == ("rbn_window", 2, 1, 1)
    assert by["W2XY"]["rbn_class"] == "rbn_day" and by["K3ZZ"]["rbn_class"] == "unspotted"
    assert by["K3ZZ"]["us_license"] == "never" and by["K3ZZ"]["cws_freq_hz"] == "9900.0" and by["K3ZZ"]["cws_first_s"] == "20.0"


def _label(clip, program, call, truth, clip_hz="100.0", half="75", set_="B", source="ear", split="dev"):
    return dict(clip=clip, set=set_, program=program, recording="R", call=call, verdict="x", truth=truth, source=source, answering="",
                split=split, key_s="10", key_freq_hz=clip_hz, b_source="set B", clip_t0_s="8.0", clip_t1_s="26.0", clip_hz=clip_hz,
                clip_half_hz=half, restored="")


def test_subjects_and_joined():
    pop = [dict(recording="R", call="W1ABC", ours=1, cwskimmer=0, ours_cq=0, cwskimmer_cq=0, rbn_class="unspotted", us_license="active",
                in_scp=0, ours_freq_hz="100.0")]
    labels = [_label("B001", "ours", "W1ABC", F.REAL, clip_hz="900.0"), _label("B002", "cwskimmer", "K2XYZ", F.FALSE)]
    subs = F.subjects(pop, labels, {"W1ABC": "active"}, set())
    assert [(s["program"], s["subject"], s["listed"], s["place_hz"]) for s in subs] == [
        ("ours", "pop", True, None), ("ours", "B001", True, 900.0), ("cwskimmer", "B002", False, 100.0)]
    assert subs[2]["row"]["us_license"] == "never" and subs[1]["row"]["ours_first_s"] == "17.0"   # the clip's middle
    judged = [dict(recording="R", program="ours", call="W1ABC", subject="pop", combined=F.REAL),
              dict(recording="R", program="ours", call="W1ABC", subject="B001", combined=""),
              dict(recording="R", program="cwskimmer", call="K2XYZ", subject="pop", combined=F.FALSE)]
    rows = F.joined(judged, labels + [_label("B003", "ours", "W1ABC", "")])
    assert [(r["label_clip"], r["subject"], r["combined"]) for r in rows] == [("B001", "B001", ""), ("B002", "pop", F.FALSE)]
    assert F.subject_key("R", "ours", "W1ABC", "B001") == "R|ours|W1ABC@B001" and F.job_id("R", "ours", "W1ABC", 2) == "R|ours|W1ABC|2"


def test_carries_and_known_truths():
    real_far = _label("B001", "ours", "W1ABC", F.REAL, clip_hz="5000.0")
    false_far = _label("B002", "ours", "W1ABC", F.FALSE, clip_hz="5000.0")
    false_near = _label("B003", "ours", "W1ABC", F.FALSE, clip_hz="140.0")
    assert F.carries(real_far, 100.0)                     # a real verdict carries whatever the place
    assert not F.carries(false_far, 100.0)                # a false one only within half the clip's band (75 Hz)
    assert F.carries(false_near, 100.0) and not F.carries(false_near, None)
    rows = [dict(recording="R", program="ours", call="W1ABC", listed="1", pop_place_hz="100.0",
                 **{"label_" + k: v for k, v in lab.items()}) for lab in (false_near, real_far)]
    assert F.known_truths(rows) == {("R", "ours", "W1ABC"): F.REAL}     # real wins


def test_place_labels_restores_in_place_text():
    labels = [dict(_label("B013", "ours", "K2XYZ", F.FALSE, source="text"), verdict="bust"),
              dict(_label("B014", "ours", "K3XYZ", F.REAL, source="text"), verdict="real_text")]
    kb = {c: dict(start_s="100.0", freq_offset_hz="500.0", seconds="12") for c in ("B013", "B014")}
    out = F.place_labels(labels, {}, kb, {}, {"B013": dict(refined_offset_hz="497.0")}, {}, {"B013": dict(verdict="none_text")},
                         {"B013": dict(placement="in place"), "B014": dict(placement="ii: frequency from a later reading elsewhere")})
    assert (out[0]["verdict"], out[0]["truth"], out[0]["source"], out[0]["clip_hz"]) == ("none_text", F.FALSE, "ear", "497.0")
    assert (out[0]["clip_t0_s"], out[0]["clip_t1_s"], out[0]["clip_half_hz"]) == ("98.0", "116.0", "75")
    assert out[1]["source"] == "text" and out[1]["verdict"] == "real_text"


def _judged(program, cq, combined, rbn="", n=1, deepcw="", others=""):
    return [dict(recording="R", program=program, call=f"{program}{cq}{combined}{rbn}{deepcw}{i}", in_population="1", cq=str(cq),
                 combined=combined, combined_noop=combined, j_rbn=rbn, j_deepcw=deepcw, j_others=others, j_scp="", j_other_program="",
                 rbn_class="rbn_window" if rbn else "unspotted") for i in range(n)]


def test_shares_counts_and_band():
    judged = (_judged("ours", 1, F.REAL, F.REAL, 90) + _judged("ours", 1, F.FALSE, n=5) + _judged("ours", 1, "", n=5)
              + _judged("cwskimmer", 0, F.REAL, n=10, others=F.REAL))
    # labels: ours's judged-false cell 4 false of 4, unjudged 1 of 2; CW Skimmer's real cell 0 of 10
    k = {("ours", "cq", F.FALSE): [4, 4], ("ours", "cq", "none"): [1, 2], ("cwskimmer", "not_cq", F.REAL): [0, 10]}
    out = {(r["program"], r["part"]): r for r in F.shares(judged, k, p_coincide=0.0, draws=2000)}
    o = out[("ours", "rbn")]
    assert (o["calls"], o["judged_real"], o["judged_real_rbn"], o["judged_false"], o["unjudged"]) == (100, 90, 90, 5, 5)
    assert o["share_out"] == f"{5 / 95:.4f}" and o["share_in"] == f"{10 / 100:.4f}"
    lo, hi = map(float, o["share_out_95"].split("-"))
    assert lo < 5 / 95 <= hi + 1e-4 and hi <= 5 / 95 + 1e-4               # at most 5 false among the judged, at p_coincide 0
    c = out[("cwskimmer", "user")]
    assert (c["calls"], c["judged_real"], c["judged_false"], c["unjudged"]) == (10, 10, 0, 0)
    assert float(c["share_out_95"].split("-")[1]) > 0.0                     # 0 of 10 still leaves an upper band
    d = out[("ours-cwskimmer", "user")]
    assert d["share_out"] == f"{float(out[('ours', 'user')]['share_out']) - float(c['share_out']):.4f}"
    # a known false call counts at its truth, whatever its cell's rate
    known = {(r["recording"], r["program"], r["call"]): F.FALSE for r in judged if r["program"] == "cwskimmer"}
    kc = {(r["program"], r["part"]): r for r in F.shares(judged, k, 0.0, draws=200, known=known)}[("cwskimmer", "user")]
    assert kc["share_out_corrected"] == "1.0000" and kc["known_truths"] == 10


def test_fallback_draws_are_shared():
    # both programs alike, with labels only for a third cell: every draw falls back on the same labels, so the difference is 0 exactly
    judged = _judged("ours", 0, F.REAL, n=20, others=F.REAL) + _judged("cwskimmer", 0, F.REAL, n=20, others=F.REAL)
    k = {("ours", "cq", F.REAL): [3, 10]}
    out = {(r["program"], r["part"]): r for r in F.shares(judged, k, 0.0, draws=500)}
    assert F.rate_counts(k, ("ours", "not_cq", F.REAL)) == (3, 10, "all strata")
    assert out[("ours-cwskimmer", "user")]["share_out_95"] == "0.0000-0.0000"
    assert out[("ours", "user")]["share_out_95"] != "0.0000-0.0000"


def test_dcw_only_cell(monkeypatch):
    r = dict(combined=F.REAL, combined_noop=F.REAL, j_rbn="", j_deepcw=F.REAL, j_others="", j_scp="", j_other_program=F.REAL)
    assert F.cell(r) == F.REAL and F.cell(r, "combined_noop") == "real_dcw"   # without the other program, DeepCW alone
    monkeypatch.setattr(F, "DCW_ONLY_CELL", False)
    assert F.cell(r, "combined_noop") == F.REAL


def test_rate_labels_by_stratum(monkeypatch):
    rows = [dict(label_source="ear", listed="1", label_set=s, cq=cq, n=f"{s}{cq}") for s in "AB" for cq in "01"]
    assert sorted(r["n"] for r in F.rate_labels(rows)) == ["A1", "B0"]          # CQ calls by set A's labels, the rest by set B's
    monkeypatch.setattr(F, "WEIGHTING", "census_b")
    assert sorted(r["n"] for r in F.rate_labels(rows)) == ["B0", "B1"]
    monkeypatch.setattr(F, "WEIGHTING", "pooled")
    assert len(F.rate_labels(rows + [dict(label_source="text", listed="1", label_set="B", cq="0", n="t")])) == 4


def test_rate_counts_fallbacks():
    k = {("ours", "cq", F.REAL): [1, 4], ("cwskimmer", "cq", F.REAL): [0, 6], ("ours", "not_cq", F.FALSE): [3, 3]}
    assert F.rate_counts(k, ("ours", "cq", F.REAL)) == (1, 4, "own")
    assert F.rate_counts(k, ("ours", "not_cq", F.REAL)) == (1, 10, "all strata")
    assert F.rate_counts(k, ("cwskimmer", "not_cq", F.FALSE)) == (3, 3, "both programs")


def test_labels_split_and_truth(tmp_path):
    a = tmp_path / "A.csv"
    rows = [f"A{i:03d},ours,test,K{i}AB,unknown,{'real' if i % 3 else 'bust_other'},0,500 Hz," for i in range(1, 13)]
    a.write_text("clip,program,kind,call,class,ear_verdict,answering_station,copy_filter,owner_copy\n" + "\n".join(rows) + "\n"
                 "A013,ours,test,K9Q,unknown,not_copyable,0,150 Hz,??\n", encoding="utf-8")
    ka = tmp_path / "ka.csv"
    ka.write_text("clip,recording,program,stratum,kind,call,class,time_basis,report_s,start_s,seconds,freq_offset_hz,rf_khz,seed\n"
                  + "".join(f"A{i:03d},R,ours,cq,test,K{i}AB,unknown,x,10.0,7.0,12,-100.0,7000,s\n" for i in range(1, 14)), encoding="utf-8")
    b = tmp_path / "B.csv"
    b.write_text("clip,program,stratum,call,verdict,source\nB001,cwskimmer,neither,M9Q,none_fsk,set B\n"
                 "B002,ours,neither,W9QKX,real_text,our text\n", encoding="utf-8")
    kb = tmp_path / "kb.csv"
    kb.write_text("clip,recording,program,stratum,kind,call,class,time_basis,report_s,start_s,seconds,freq_offset_hz,rf_khz,seed\n"
                  "B001,R,cwskimmer,neither,test,M9Q,unknown,x,5.0,2.0,12,300.0,7000,s\n"
                  "B002,R,ours,neither,test,W9QKX,unknown,x,6.0,3.0,12,400.0,7000,s\n", encoding="utf-8")
    labels = F.read_labels(a, b, ka, kb)
    by = {r["clip"]: r for r in labels}
    assert by["A003"]["truth"] == F.FALSE and by["A001"]["truth"] == F.REAL and by["A013"]["truth"] == ""
    assert by["B001"]["truth"] == F.FALSE and by["B002"]["source"] == "text" and by["B001"]["key_freq_hz"] == "300.0"
    reals = [r for r in labels if r["set"] == "A" and r["truth"] == F.REAL]
    assert sum(r["split"] == "held" for r in reals) == len(reals) // 2          # half of each group held out
    assert [r["split"] for r in F.read_labels(a, b, ka, kb)] == [r["split"] for r in labels]   # the same split every time
    w = F.clip_window(by["A013"], dict(start_s="7.0", seconds="12", freq_offset_hz="-100.0"), 150.0, None, None)
    assert w == (5.0, 23.0, -100.0, 75.0)                                       # the narrow recut, 2 s earlier, 18 s


def test_confusion():
    rows = ([dict(label_truth=F.REAL, combined=F.REAL)] * 8 + [dict(label_truth=F.FALSE, combined=F.REAL)] * 2
            + [dict(label_truth=F.FALSE, combined=F.FALSE)] * 3 + [dict(label_truth=F.REAL, combined="")])
    c = F.confusion(rows, "combined")
    assert (c["real_real"], c["false_real"], c["false_false"], c["real_none"], c["rules_on"]) == (8, 2, 3, 1, 13)
    assert c["err_real"] == "2/10" and c["err_false"] == "0/3" and c["rules_on_share"] == f"{13 / 14:.3f}"
