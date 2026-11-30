"""The plain decoder on receiver audio (rx-audio-2; docs/plans/2026-11-29-rx-audio-2.md): runs the app's plain decoder window
offscreen on each recording of a kz4ap_synth.receiver set, as the owner uses it (one automatic pane at the pitch), and scores
the pane's text against the whole QSO with the bench's own scorer (kz4ap-bench --score-decoded), so a turnover the pane misses
counts as the other station's text deleted.

    python -m kz4ap_proto.rx_audio run --suite DIR --app PATH/kz4ap-skimmer --bench PATH/kz4ap-bench --out DIR [--jobs N] [--only RE]
    python -m kz4ap_proto.rx_audio table --out DIR --csv FILE      (the per-signal score table, rounded per CLAUDE.md)
    python -m kz4ap_proto.rx_audio summary --csv FILE [--csv FILE ...] (CER by condition, from the rounded tables)

No sound device is listed or opened: the WAV stand-in (--fake-audio-input) is the window's only device, and the recording is
played from the file at full speed (--speed max).
"""

from __future__ import annotations

import argparse
import csv
import json
import os
import re
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

PANE = re.compile(r"^pane 1: (?P<hz>[-\d.]+) Hz audio, (?P<wpm>[\d.]+) WPM: (?P<text>.*)$")
ROW = re.compile(r"^row \d+ (?:\(ended\) )?(?P<hz>[-\d.]+) Hz audio(?:, [\d.]+ WPM)?: (?P<text>.*)$")


def _report_value(lines, key: str):
    for line in lines:
        if line.startswith(key + ": "):
            return line[len(key) + 2:].strip()
    return None


def run_one(rec: dict, suite: Path, app: Path, bench: Path, out: Path, app_args: tuple = (), first_over: bool = True) -> dict:
    """The app's report on one recording, the pane's text scored; written to out/<name>.result.json. A stereo recording's channel
    (the manifest's "channel", left or right) is passed as --audio-channel."""
    if rec.get("channel") in ("left", "right"):
        app_args = (*app_args, "--audio-channel", rec["channel"])
    wav = suite / rec["wav"]
    report = out / f"{rec['name']}.report.txt"
    env = {**os.environ, "QT_QPA_PLATFORM": "offscreen"}
    cmd = [str(app), "--plain", "--fake-audio-input", str(wav), "--no-settings", "--speed", "max", "--threads", "1",
           "--report", str(report), "--quit-at-end", "-platform", "offscreen", *app_args, str(wav)]
    done = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if done.returncode != 0 or not report.exists():
        raise RuntimeError(f"{rec['name']}: the app failed ({done.returncode}):\n{done.stderr[-2000:]}")
    lines = report.read_text(encoding="utf-8").splitlines()
    pane = next((m for m in map(PANE.match, lines) if m), None)
    text = pane["text"] if pane else ""
    decoded = out / f"{rec['name']}.decoded.json"
    decoded.write_text(json.dumps({"front_end": "plain-pane", "recording": rec["name"], "texts": [text]}) + "\n",
                       encoding="utf-8")
    scored = out / f"{rec['name']}.scored.json"
    done = subprocess.run([str(bench), "--labels", str(suite / rec["labels"]), "--score-decoded", str(decoded), "--json",
                           str(scored)], capture_output=True, text=True)
    if done.returncode != 0:
        raise RuntimeError(f"{rec['name']}: kz4ap-bench --score-decoded failed:\n{done.stderr[-2000:]}")
    signal = json.loads(scored.read_text(encoding="utf-8"))["score"]["signals"][0]
    result = {"name": rec["name"], "pane_wpm": float(pane["wpm"]) if pane else 0.0, "pane_hz": float(pane["hz"]) if pane else None,
              "symbols": signal["symbols"], "edits": signal["edits"], "chars": signal["chars"],
              "char_edits": signal["char_edits"],
              "cpu_ms_per_channel_s": _report_value(lines, "pipeline_cpu_ms_per_channel_s"),
              "channel_seconds": _report_value(lines, "channel_seconds"), "stream_s": _report_value(lines, "stream_s")}
    if first_over:  # word-gap-2: --no-first-over skips the second run (its fields then stay blank in the table)
        result.update(_first_over(rec, suite, app, bench, out, app_args, env))
    (out / f"{rec['name']}.result.json").write_text(json.dumps(result) + "\n", encoding="utf-8")
    return result


def _first_over(rec: dict, suite: Path, app: Path, bench: Path, out: Path, app_args: tuple, env: dict) -> dict:
    """The first over alone: the app stopped 3 s after the first over's last key-up (--quit-at), before any turnover, and the text
    of its row at the caller scored against the first over's text only: the decoder's text, which no move of the pane enters."""
    wav = suite / rec["wav"]
    lab = json.loads((suite / rec["labels"]).read_text(encoding="utf-8"))
    first = lab["signals"][0]["transmissions"][0]
    report = out / f"{rec['name']}.first.report.txt"
    cmd = [str(app), "--plain", "--fake-audio-input", str(wav), "--no-settings", "--speed", "max", "--threads", "1",
           "--report", str(report), "--quit-at", f"{first['end_s'] + 3.0:.3f}", "-platform", "offscreen", *app_args, str(wav)]
    done = subprocess.run(cmd, capture_output=True, text=True, env=env)
    if done.returncode != 0 or not report.exists():
        raise RuntimeError(f"{rec['name']}: the app failed on the first over ({done.returncode}):\n{done.stderr[-2000:]}")
    return _score_first_over(rec, suite, bench, out)


def _score_first_over(rec: dict, suite: Path, bench: Path, out: Path) -> dict:
    """The first over's score from the first-over run's report (_first_over)."""
    lab = json.loads((suite / rec["labels"]).read_text(encoding="utf-8"))
    first = lab["signals"][0]["transmissions"][0]
    report = out / f"{rec['name']}.first.report.txt"
    # The decoder's own text at the caller, not the pane's: the row with the most text within 60 Hz of the caller's frequency
    # (the pane can lag its rows by a refresh at --quit-at, and its rules are what this measure leaves out).
    caller = lab["signals"][0]["freq_offset_hz"]
    best = ""
    for line in report.read_text(encoding="utf-8").splitlines():
        m = ROW.match(line)
        if m and abs(float(m["hz"]) - caller) <= 60.0 and len(m["text"]) > len(best):
            best = m["text"]
    signal = {k: v for k, v in lab["signals"][0].items() if k != "transmissions"}
    signal["text"] = first["text"]
    labels = out / f"{rec['name']}.first.labels.json"
    labels.write_text(json.dumps({**lab, "signals": [signal]}) + "\n", encoding="utf-8")
    decoded = out / f"{rec['name']}.first.decoded.json"
    decoded.write_text(json.dumps({"front_end": "plain-row", "recording": rec["name"], "texts": [best]})
                       + "\n", encoding="utf-8")
    scored = out / f"{rec['name']}.first.scored.json"
    done = subprocess.run([str(bench), "--labels", str(labels), "--score-decoded", str(decoded), "--json", str(scored)],
                          capture_output=True, text=True)
    if done.returncode != 0:
        raise RuntimeError(f"{rec['name']}: kz4ap-bench --score-decoded failed on the first over:\n{done.stderr[-2000:]}")
    sig = json.loads(scored.read_text(encoding="utf-8"))["score"]["signals"][0]
    return {"first_over_symbols": sig["symbols"], "first_over_edits": sig["edits"]}


def rescore_first(suite: Path, bench: Path, out: Path) -> None:
    """The first over scored again from the reports already made (after a change of _score_first_over's method)."""
    manifest = json.loads((suite / "manifest.json").read_text(encoding="utf-8"))
    for rec in manifest["recordings"]:
        path = out / f"{rec['name']}.result.json"
        if not path.exists() or not (out / f"{rec['name']}.first.report.txt").exists():
            continue
        result = json.loads(path.read_text(encoding="utf-8"))
        result.update(_score_first_over(rec, suite, bench, out))
        path.write_text(json.dumps(result) + "\n", encoding="utf-8")


def run(suite: Path, app: Path, bench: Path, out: Path, jobs: int = 1, only: str | None = None, app_args: tuple = (),
        first_over: bool = True) -> None:
    out.mkdir(parents=True, exist_ok=True)
    manifest = json.loads((suite / "manifest.json").read_text(encoding="utf-8"))
    recs = [r for r in manifest["recordings"] if only is None or re.search(only, r["name"])]
    recs = [r for r in recs if (suite / r["wav"]).exists()]
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for r in pool.map(lambda rec: run_one(rec, suite, app, bench, out, app_args, first_over), recs):
            print(f"{r['name']}: CER {r['edits'] / max(1, r['symbols']):.3f} ({r['edits']} of {r['symbols']}), "
                  f"{r['pane_wpm']:.1f} WPM shown")


FIELDS = ["build", "name", "filter", "cw_width_hz", "agc", "agc_decay_s", "s500_db", "s500_cell", "caller_wpm", "answer_wpm",
          "caller_keying", "answer_keying", "answer_offset_hz", "answer_relative_db", "last_sender_wpm", "pane_wpm",
          "sidetone", "line_dbfs", "channel", "symbols", "edits", "cer", "chars", "char_edits", "first_over_symbols",
          "first_over_edits", "cpu_ms_per_channel_s",
          "channel_seconds"]


def table(suite: Path, out: Path, csv_path: Path, build: str = "", append: bool = False) -> None:
    """One row per recording: its conditions (from the labels' design), the pane's edits and symbols, the CER, the speed
    shown at the end and the last over's sender's speed. Rounded: speeds 0.01 WPM, S500 0.01 dB, Hz 0.1, s 0.001, CER
    0.0001, CPU 0.01 ms per channel-second; counts integers. The CER is computed from the rounded counts."""
    manifest = json.loads((suite / "manifest.json").read_text(encoding="utf-8"))
    rows = []
    for rec in manifest["recordings"]:
        result_path = out / f"{rec['name']}.result.json"
        if not result_path.exists():
            continue
        r = json.loads(result_path.read_text(encoding="utf-8"))
        lab = json.loads((suite / rec["labels"]).read_text(encoding="utf-8"))
        sig = lab["signals"][0]
        design = sig["design"]
        rx = lab["receiver"]
        senders = {t["sender_index"]: t for t in sig["transmissions"]}
        # RX3: the second sender is the operator (his sidetone), absent from the reference when there is none; the stations'
        # own values then come from the labels' senders
        second = senders.get(1) or {"wpm": sig["senders"][1]["wpm"], "offset_hz": sig["senders"][1]["offset_hz"],
                                    "relative_db": sig["senders"][1]["relative_db"]}
        side = lab.get("sidetone")
        cpu = r["cpu_ms_per_channel_s"]
        rows.append({
            "build": build, "name": rec["name"], "filter": rx["filter_kind"] + ("" if rx.get("order", 4) == 4 else "-slow"),
            "cw_width_hz": round(rx["bandwidth_hz"], 1) if rx["filter_kind"] == "cw" else "",
            "agc": rx["agc"], "agc_decay_s": round(rx["decay_s"], 3) if rx["agc"] != "off" else "",
            "s500_db": round(sig["snr_db"], 2), "s500_cell": design["s500_db"]["cell"],
            "caller_wpm": round(senders[0]["wpm"], 2), "answer_wpm": round(second["wpm"], 2),
            "caller_keying": design["keying"], "answer_keying": design.get("answer_keying", design.get("operator_keying")),
            "answer_offset_hz": round(second["offset_hz"], 1), "answer_relative_db": round(second["relative_db"], 2),
            "sidetone": f"{side['mode']} {side['level_db']:.2f}" if side else "", "line_dbfs": lab.get("line_dbfs", ""),
            "channel": lab.get("channel", "mono"),
            "last_sender_wpm": round(sig["transmissions"][-1]["wpm"], 2), "pane_wpm": round(r["pane_wpm"], 2),
            "symbols": int(r["symbols"]), "edits": int(r["edits"]),
            "cer": round(int(r["edits"]) / max(1, int(r["symbols"])), 4),
            "chars": int(r["chars"]), "char_edits": int(r["char_edits"]),
            "first_over_symbols": int(r["first_over_symbols"]) if "first_over_symbols" in r else "",
            "first_over_edits": int(r["first_over_edits"]) if "first_over_edits" in r else "",
            "cpu_ms_per_channel_s": round(float(cpu), 2) if cpu not in (None, "none") else "",
            "channel_seconds": round(float(r["channel_seconds"]), 1) if r["channel_seconds"] else ""})
    csv_path.parent.mkdir(parents=True, exist_ok=True)
    adding = append and csv_path.exists()
    with open(csv_path, "a" if adding else "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=FIELDS, lineterminator="\n")
        if not adding:
            w.writeheader()
        w.writerows(rows)
    print(f"{csv_path}: {len(rows)} rows")


def read_table(path: Path) -> list[dict]:
    with open(path, newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def pooled(rows) -> tuple[int, int, float | None]:
    """(edits, symbols, pooled CER = edits / symbols) of rows."""
    e = sum(int(r["edits"]) for r in rows)
    s = sum(int(r["symbols"]) for r in rows)
    return e, s, (e / s if s else None)


def speed_ok(rows, factor: float = 1.25) -> tuple[int, int]:
    """Recordings whose shown speed at the end lies within a factor of the last over's sender's speed, and all."""
    ok = sum(1 for r in rows if float(r["pane_wpm"]) > 0 and
             1 / factor <= float(r["pane_wpm"]) / float(r["last_sender_wpm"]) <= factor)
    return ok, len(rows)


def summary(paths: list[Path]) -> None:
    for path in paths:
        every = read_table(path)
        for build in sorted({r.get("build", "") for r in every}):
            _summary_of([r for r in every if r.get("build", "") == build], f"{path.name} {build}".strip())


def _summary_of(rows, title: str) -> None:
    print(f"{title}:")
    for key in (("filter", "agc"), ("s500_cell",)):
        groups: dict = {}
        for r in rows:
            groups.setdefault(tuple(r[k] for k in key), []).append(r)
        for g in sorted(groups, key=lambda t: tuple(int(x) if x.isdigit() else x for x in t)):
            e, s, cer = pooled(groups[g])
            ok, n = speed_ok(groups[g])
            print(f"  {'/'.join(key)} {'/'.join(g)}: CER {cer:.4f} ({e} of {s} symbols, {n} QSOs); speed within 1.25x {ok}/{n}")
    e, s, cer = pooled(rows)
    ok, n = speed_ok(rows)
    print(f"  all: CER {cer:.4f} ({e} of {s}); speed within 1.25x {ok}/{n}")


def main(argv=None) -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("run")
    p.add_argument("--suite", type=Path, required=True)
    p.add_argument("--app", type=Path, required=True)
    p.add_argument("--bench", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--jobs", type=int, default=1)
    p.add_argument("--only")
    p.add_argument("--app-arg", action="append", default=[], help="an option passed to the app (repeatable), e.g. --no-turnover")
    p.add_argument("--no-first-over", action="store_true", help="score the whole QSO only (no run stopped after the first over)")
    t = sub.add_parser("table")
    t.add_argument("--suite", type=Path, required=True)
    t.add_argument("--out", type=Path, required=True)
    t.add_argument("--csv", type=Path, required=True)
    t.add_argument("--build", default="", help="the build's name, written in the table's first column")
    t.add_argument("--append", action="store_true", help="add the rows to an existing table")
    rf = sub.add_parser("rescore-first")
    rf.add_argument("--suite", type=Path, required=True)
    rf.add_argument("--bench", type=Path, required=True)
    rf.add_argument("--out", type=Path, required=True)
    s = sub.add_parser("summary")
    s.add_argument("--csv", type=Path, action="append", required=True)
    args = parser.parse_args(argv)
    if args.command == "run":
        run(args.suite, args.app, args.bench, args.out, args.jobs, args.only, tuple(args.app_arg), not args.no_first_over)
    elif args.command == "rescore-first":
        rescore_first(args.suite, args.bench, args.out)
    elif args.command == "table":
        table(args.suite, args.out, args.csv, args.build, args.append)
    else:
        summary(args.csv)


if __name__ == "__main__":
    main()
