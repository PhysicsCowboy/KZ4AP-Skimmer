# Checkpoint 6: the scoreboard for decoder milestone D (2026-12-04)

## Summary

**Milestone D is not met.** All of it is main 34b1744: decoded afresh at that commit, or replayed from logs whose call lists the
fresh decodes reproduce byte for byte. D1a fails at every strictness: where our false calls are at most CW Skimmer's (S = 3.5
points), 12 of 23 recordings fall under 90% of its confirmed calls and our first reports come a median 19.7 s after its first
spots. D2 is met; D1b and D3 miss by little.

| D's test | Ours | CW Skimmer 2.1 | Verdict |
|---|---|---|---|
| D1a: an S where our false calls ≤ CW Skimmer's (23 recordings) | CQ calls judged false ≤ 3 from S = 3; raw false share ≤ 1.59% from 3.5; corrected share at no S | 3; 1.59%; 3.11% | S = 3.5, two measures of three |
| D1a at S = 3.5: confirmed calls | 1 288 | 1 214 | **met** |
| D1a at S = 3.5: each recording ≥ 90% of its confirmed | 12 of 23 below | | **not met** |
| D1a: median first report − its first spot ≤ 0 s | +19.7 s at 3.5; +6.2 s at the default, 2 | | **not met** at any S |
| D1a held out (10) at S = 3.5 | 650; 4 CQ judged false; 5 of 10 below 90%; +17.3 s | 593; 1 | **not met** |
| D1b: true calls ≥ its (1 216 generated stations) | 1 091 at S = 2; 941 at 3.5 | 977 | met at S ≤ 3 |
| D1b: false calls ≤ its | 6 at S = 2; 2 at 2.5 and 3 | 3 | **not met** at the default |
| D2: CER ≤ its in each speed group and bulletin, with and without spaces (W1AW) | pooled ordinary 1.38% / 1.22% | 10.48% / 2.90% | **met**, all 38 cells |
| D3: CER without spaces ≤ its and VE3NEA's DeepCW's, each kind of ear clip | weak: 6 of 120 | 5 (DeepCW 15) | **not met** (one edit) |

CPU, D1a's real recordings: decoder 7.24, process 8.10 ms per channel-second (bar: at most 40 required, about 8 the goal). D's
review with the owner is due on 2026-12-15.

## Terms

- **Strictness S** (points): the call stage's report bar, an app setting since `strictness-1`; a whole-word reading is 1 point,
  stripped 0.5, joined 0.75; default 2, 1.5 to 5 in steps of 0.5. *Matched strictness* (owner, 2026-12-04): D1a is judged at an
  S where our false calls are at most CW Skimmer's.
- **Verdicts** (`training/kz4ap_proto/false_calls.py`): *confirmed* (the RBN, Reverse Beacon Network, spotted it in the
  recording's window), *real-other* (other judges: VE3NEA's DeepCW, the other program, MASTER.SCP, the FCC file), *false*,
  *unjudged*. **False share**: false ÷ judged; *corrected* for the judges' error measured on the owner's ear labels (95% band).
- **Latency**: our first showing minus CW Skimmer's first spot, on calls both report. **Lost**: a real call shown over 60 s
  after its first spot or our default's first showing, or never (reports are final: nothing leaves the list).
- **Sets**: *D1a*, checkpoint 5's 23 real recordings (without the two W1AW nights, as since `false-calls-1`); *held out*, 10
  recordings of 2026-12-01 to 03. CW Skimmer replayed all with no call list.

## D1a: the strictness curve

Data: `d1a-calls.csv` (per call and recording: both verdicts, CW Skimmer's first spot and CQ tag, our first showing and CQ flag
at each S; every count below is recomputed from it), `d1a-shares.csv` (false shares and bands), `d1a-recordings.csv`.

| S, D1a (20.95 h) | Shown | Confirmed | False | Corrected share | CQ calls, judged false | < 90% | Latency median, 90th pct., s | Real lost (confirmed) |
|---|---|---|---|---|---|---|---|---|
| CW Skimmer | 1 957 | 1 214 | 29 | 3.11% (1.34–6.85) | 688, 3 | | | |
| 1.5 | 3 631 | 1 548 | 209 | 7.63% (3.26–13.26) | 858, 15 | 0 | +2.9, +22.3 | 218 (122) |
| **2** | 3 197 | 1 513 | 136 | 6.36% (2.78–11.37) | 846, 12 | 0 | +6.2, +40.8 | 283 (153) |
| 2.5 | 2 517 | 1 396 | 51 | 4.66% (1.93–9.85) | 796, 4 | 5 | +10.1, +147.8 | 1 377 (588) |
| 3 | 2 391 | 1 364 | 44 | 4.47% (1.81–9.68) | 789, 3 | 6 | +11.4, +166.6 | 1 598 (670) |
| **3.5** | 2 103 | 1 288 | 29 | 5.27% (1.73–10.89) | 750, 2 | 12 | +19.7, +246.8 | 2 056 (923) |
| 4 | 2 013 | 1 261 | 25 | 6.32% (1.93–11.95) | 742, 2 | 14 | +21.3, +264.6 | 2 144 (967) |
| 5 | 1 755 | 1 190 | 17 | 7.39% (2.38–12.75) | 708, 2 | 18 | +36.9, +338.1 | 2 451 (1 169) |

| S, held out (10.00 h) | CW Skimmer | 2 | 3 | 3.5 | 4 | 5 |
|---|---|---|---|---|---|---|
| Confirmed | 593 | 745 | 690 | 650 | 640 | 608 |
| CQ judged false | 1 | 13 | 6 | 4 | 2 | 2 |
| Corrected share | 3.71% | 7.27% | 5.08% | 5.44% | 6.10% | 6.39% |
| Recordings < 90% | | 0 | 1 | 5 | 7 | 8 |
| Latency median, s | | +2.7 | +8.6 | +17.3 | +19.5 | +29.9 |

**Matched settings.** CQ calls judged false reach CW Skimmer's 3 at S = 3 and fall to 2 from 3.5, where the corrected CQ share
(0.26%) and the raw share of all calls (1.43%) are also at or below its (0.42%, 1.59%). The corrected share of all calls never is:
it is lowest at S = 3 and rises again, because the calls left to DeepCW alone, whose ear-label error is high (9 of 23 false),
weigh more as confirmed calls thin out; its band minus CW Skimmer's includes 0 at every S. Held out, its one CQ false call is
never matched.

**What fails at S = 3.5**: 12 of 23 recordings under 90% (worst: 30 m 2026-11-17, 2 of 5; 40 m 2026-11-23 15:00Z, 18 of 27; the
owner's, 15 of 20), latency +19.7 s, 2 056 real calls lost. At the default we are over 60 s later than CW Skimmer on 8.6% of
shared calls, it than us on 33.1%.

**Findings.**
1. *Measured.* No S meets D1a; CW Skimmer's fewer false calls fit a stricter bar (fewer calls, later), not better reading.
2. *Measured* (`latency-1`). At S = 3 the 10 s settle wait and the holds are about 11 s of the +11.4 s median.
3. *Inferred from timing.* Our passing reading is usually our third copy, ending about when CW Skimmer spots the call: the rest
   is likely busted copies.

## D1b: the generated sets

`gen-calls-2`'s 46 sets, decoded at 34b1744, replayed at each S; CW Skimmer's no-list replays (`d1b-calls.csv`).

| S | 1.5 | **2** | 2.5 | 3 | **3.5** | 4 | 5 | CW Skimmer |
|---|---|---|---|---|---|---|---|---|
| True / false | 1 098 / 10 | 1 091 / 6 | 1 019 / 2 | 1 017 / 2 | 941 / 0 | 938 / 0 | 886 / 0 | 977 / 3 |

At the default: DL3N and UA0HM, as at `gen-calls-2`, and PA8PG, N6RFD, PA7K (H2) and A4J (G2), formerly shown and withdrawn,
now final. Both tests pass at S = 2.5 and 3; at 3.5 the true calls fall under CW Skimmer's.

## D2: W1AW

Our oracle-path decode at 34b1744 (the decoder changed: `farnsworth-1`, `weak-fist-1`, `slow-weak-1`, `word-gap-2`), checkpoint
5's scorers; CW Skimmer's text by screen OCR over the same windows; DeepCW from `d3-ext-1` (`d2-passages.csv`). CER with / without
spaces, ordinary nights:

| WPM (passages) | Ours | CW Skimmer | VE3NEA's DeepCW | e04's DeepCW, narrow |
|---|---|---|---|---|
| 5 (2) | 9.29 / 7.16% | 71.64 / 11.67% | 63.97 / 5.04% | 41.94 / 8.99% |
| 7.5 (2) | 3.75 / 3.70% | 32.85 / 4.59% | 63.54 / 3.53% | 18.01 / 3.53% |
| 10 (4) | 1.87 / 1.80% | 7.84 / 3.73% | 44.67 / 1.65% | 5.23 / 2.20% |
| 13 (4) | 1.90 / 1.52% | 7.84 / 3.53% | 7.29 / 1.82% | 2.60 / 2.13% |
| 15 (4) | 1.02 / 0.99% | 6.98 / 3.54% | 0.85 / 0.83% | 1.45 / 1.46% |
| 20 to 35 (8) | 0.34–0.54 / 0.30–0.57% | 5.37–7.14 / 0.94–2.13% | 1.17–1.68 / 1.21–1.75% | 1.23–2.14 / 1.08–1.94% |
| **Pooled** | **1.38 / 1.22%** (187 / 13 558; 136 / 11 177) | 10.48 / 2.90% | 12.46 / 1.66% | 4.39 / 2.02% |

- *Auroral night* (2026-11-19): ours 0.44 to 6.20% with spaces by speed, CW Skimmer 7.72 to 17.64%. *Bulletins*: ours 0.34, 1.19,
  2.33%, CW Skimmer 6.35, 6.39, 9.86%.
- *Since checkpoint 5*: pooled 352 to 187 edits with spaces, 134 to 136 without; 5 WPM worse (20 to 43), all on the faded 40 m
  passage of 2026-11-24 (`slow-weak-1`).
- *DeepCW, a goal*: VE3NEA's has fewer edits in seven of 38 cells (5 to 15 WPM without spaces, 15 WPM with, 13 WPM auroral).
  e04's narrow model costs 7.6 ms per channel-second (one thread).

## D3: the owner's ear clips

The 19 clips with 60 s of lead-in, oracle path, characters inside the clip's window, CER without spaces (`score_ear3`); a clip
never locked counts every character missed (CW Skimmer, ear09). Edits (`d3-clips.csv`):

| Kind (characters) | Ours | CW Skimmer | VE3NEA's DeepCW | e04's DeepCW, narrow |
|---|---|---|---|---|
| Control (168) | 0 | 0 | 3 | 5 |
| Fade (231) | 2 | 8 | 13 | 9 |
| Fist (268) | 3 | 41 | 35 | 6 |
| **Weak (120)** | **6** | **5** | 15 | 14 |
| Pooled (787) | 11 (1.40%) | 54 (6.86%) | 66 (8.39%) | 34 (4.32%) |

As at `slow-weak-1` (main fda101f). All six weak edits are ear06's run-together letters (gaps 1.05 to 1.17 dots inside his
element gaps' 0.94 to 1.17): no timing change can part them (`weak-d3-1`); CW Skimmer shares four.

## CPU

Fresh decodes, `kz4ap-calls`, the Linux build server (Xeon, 10 cores), one thread a process, five at once beside another
session's two or three replays (`cpu.csv`), ms per channel-second:
- D1a's 23 (5 132 476 channel-seconds): decoder 7.24, process 8.10 (checkpoint 5: 6.11, 7.66 over 4 454 266; tracks live
  longer since `slow-weak-1`). Held out: 6.66, 7.53. The process is 0.10 ms over the goal on D1a.

## What changed since checkpoint 5 (34c4ab7 to 34b1744), and how the decoder works now

- **The bar**: false calls by calibrated judges (`judges-1`), every call ever shown, matched strictness; D2 and D3 against CW
  Skimmer and DeepCW (owner, 2026-11-27 and 12-04). **Generator**: issued US forms only (`gen-calls-2`).
- **Merged**: decoder `weak-fist-1`, `slow-weak-1`, `farnsworth-1`, `word-gap-2`, `rx-audio-2`, `cpu-3`, `cpu-4`; call stage
  `short-busts-1`, `-2`, `cq-flag-1`, `calls-trunc-1`, `calls-elem-1`, `cq-false-1`, `-2`, `call-prune-1`, `-2`,
  `final-reports-1`, `strictness-1`; app: listening, the telnet spot server, the Windows package, live receiver audio. **Kept
  off main** (reasons in the decision log): `weak-d3-2`, `nonmorse-1`, `weak-gap-1`, `neighbor-bust-1`, `posterior-1`,
  `false-calls-2`, `latency-1`, `decoder-ends-1`, the rest of `cpu-4`.
- **How it works** (`docs/signal-processing.md`, 8e and 11, brought up to date here): the segmental decoder scores each sample
  against one shared level belief (fading and steady regimes), searches Morse stories with loose and precise fists and Farnsworth
  stretches, and publishes with corrections; word spaces are decided again for the text shown. The call stage reads the search's
  spacing, holds a passing call for its next copy or a rival's next over, reports at S and never withdraws.

## What comes next

The plan's "Next" (`2026-11-24-where-we-stand.md`, 2026-12-04): (a) **latency done properly**: read early only once the right
context has ended, keep early roles provisional, score place and role; (b) **per-copy accuracy on calls, measured first**: on
calls both programs report, the share of our copies read exactly, by level and speed; if the gap is the decoder's on weak or fast
calls, bringing the neural or hybrid mode forward goes to the owner. For the owner, one at a time: (1) the default strictness,
from the curve (2 until he chooses); (2) the push, after he has tried the app.

## Tests, trying it, data

- **Byte identity**: the 33 recordings decoded afresh at 34b1744 and replayed at each S give strictness-1's measured lists and
  row events byte for byte (462 files).
- **Tests at 34b1744**: Linux ctest 1 320 of 1 320 (20 skip themselves), pytest 450 passed, 1 skipped. Windows at Idle under the CPU cap: ctest 1 385 of 1 385 (20 skip themselves); pytest
  449 passed, 1 skipped, 1 failed once (`test_run_suite_without_the_new_options_runs_one_at_a_time_into_the_decoders_folder`, a
  timing test: its stand-in runs' start and end times coincided under load) and passed 3 of 3 alone.
- **Trying it**: double-click `build\cp6\try\open-my-recording.cmd` (git-ignored; its own copy of the app and settings, spot
  server and Listen off): his 40 m recording of 2026-11-04, with the new Strictness box. Checked offscreen: 44 calls, the same as
  Linux `kz4ap-calls` and the curve at S = 2.
- **Data**, `docs/plans/data/2026-12-04-checkpoint-6/`: `d1a-calls.csv`, `d1a-shares.csv`, `d1a-recordings.csv`, `d1b-calls.csv`,
  `d2-passages.csv`, `d3-clips.csv`, `cpu.csv`; no decoded text. Corrected shares need the owner's ear labels (git-ignored).
