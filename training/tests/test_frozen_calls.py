"""The frozen suites keep the call draws they were generated with; D1b's copies take the issued-only draw.

The hashes below are of every signal's text in order (each QSO's text holds both calls), computed at main e48a4c3, before the
issued-only draw existed: a change that reaches these suites' draws (removing a freeze, a new draw) fails here."""

import hashlib
import re

from kz4ap_synth.generate import RISE_S
from kz4ap_synth.messages import us_form_issued
from kz4ap_synth.suites import d1b_qso_suite, dev2_suite, full_suite

FULL_3_TEXTS = "083abed96c8d475d5d3fb2dcdaeb7c1d0cbbe45ad08ff16a77434a93fe768434"
DEV2_QSOS_3_TEXTS = "57e150b670b8b2d585d4e268c1e0c79871fbd9e0ba53a0b88a801376b3974853"
D1B_CHANGED = {"G2-qso-c01-0-s2": "AC8BFY", "G2-qso-c08-0-s2": "AB7YDF", "H2-qso-c02-0-s1": "AE7TEX",
               "H2-qso-c04-0-s2": "AB6FTV"}
_CALL = re.compile(r"^([A-Z]{1,2})\d([A-Z]{1,3})$")


def _texts_hash(recs):
    return hashlib.sha256("\n".join(s.text for r in recs for s in r.specs).encode()).hexdigest()


def _calls(rec):
    return [sender.call.removesuffix("/P") for s in rec.specs for sender in s.senders]


def test_the_milestone1_suite_keeps_its_draws():
    assert _texts_hash(full_suite(3)) == FULL_3_TEXTS


def test_dev2_keeps_its_draws():
    # DEV2 stays as generated (the coordinator's ruling, 2026-11-28): its QSOs keep the calls never issued.
    recs = dev2_suite(3, groups=["G2", "H2"])
    assert _texts_hash(recs) == DEV2_QSOS_3_TEXTS
    by_name = {r.name: r for r in recs}
    for name, call in D1B_CHANGED.items():
        assert call in _calls(by_name[name])


def test_d1bs_qsos_draw_issued_forms_and_otherwise_dev2s():
    d1b = d1b_qso_suite(2)
    dev2 = {r.name: r for r in dev2_suite(2, groups=["G2", "H2"])}
    assert sorted(r.name for r in d1b) == sorted(dev2)
    changed = set()
    for rec in d1b:
        for call in _calls(rec):
            match = _CALL.match(call)
            assert match and us_form_issued(match.group(1), match.group(2)), call
        assert all(s.edge_s == RISE_S and s.edge_placement == "inside" for s in rec.specs)  # the first generation's edges
        old = dev2[rec.name]
        if [s.text for s in rec.specs] != [s.text for s in old.specs]:
            changed.add(rec.name)
            assert D1B_CHANGED[rec.name][:-1] in _calls(rec)
    assert changed == set(D1B_CHANGED)
