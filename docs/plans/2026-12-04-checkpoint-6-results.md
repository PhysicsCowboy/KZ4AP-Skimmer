# Checkpoint 6: the scoreboard for decoder milestone D (2026-12-04)

## Summary

**Milestone D is not met.** All of it is main 34b1744: decoded afresh at that commit, or replayed from logs whose call lists the
fresh decodes reproduce byte for byte. D1a fails at every strictness: from S = 3.5 points our false calls are at most CW
Skimmer's by every test but one, but 19 of 25 recordings fall under 90% of its confirmed calls and our first reports come a
median 20.2 s after its first spots. D2 is met; D1b and D3 miss by little. Revised after review: D1a holds the plan's 25
recordings, false shares are shown in both forms, the confirmed-call tests apply the late rule.

| D's test (D1a: 25 recordings) | Ours | CW Skimmer 2.1 | Verdict |
|---|---|---|---|
| D1a false calls: CQ calls judged false; the false shares (all and CQ calls, both forms, raw and corrected) | from S = 3.5 all at most its but the corrected share of all calls, unjudged left out (5.20% at 3.5, 4.61% at best) | 3; 3.18% for that share | that share at no S; the rest from 3.5 |
| D1a at S = 3.5: confirmed calls, late rule (without) | 1 074 (1 350) | 1 003 (1 287) | **met** |
| D1a at S = 3.5: recordings under 90% of its confirmed, late rule (without) | 19 (14) of 25 | | **not met** (from S = 2.5 on) |
| D1a: median first report − its first spot ≤ 0 s | +20.2 s at 3.5; +6.8 s at the default, 2 | | **not met** at any S |
| Held out (10) at S = 3.5: confirmed, late rule (without); CQ judged false; under 90%; median | 547 (650); 4; 8 (5) of 10; +17.3 s | 460 (593); 1 | **not met** |
| D1b: true calls ≥ its (1 216 generated stations) | 1 091 at S = 2; 941 at 3.5 | 977 | met at S ≤ 3 |
| D1b: false calls ≤ its | 6 at S = 2; 2 at 2.5 and 3 | 3 | **not met** at the default |
| D2: CER ≤ its in each speed group and bulletin, with and without spaces (W1AW) | pooled ordinary 1.38% / 1.22% | 10.48% / 2.90% | **met**, all 38 cells |
| D3: CER without spaces ≤ its and VE3NEA's DeepCW's, each kind of ear clip | weak: 6 of 120 | 5 (DeepCW 15) | **not met** (one edit) |

**CPU**, fresh `kz4ap-calls` decodes (`cpu.csv`; Linux build server, Xeon, 10 cores, one thread a process), ms per
channel-second (bar: at most 40, about 8 the goal): D1a's 23, decoded five at once, decoder 7.24, process 8.10; its two W1AW
spans, decoded later two at once, 8.81, 9.45; held out 6.66, 7.53. Checkpoint 5: 6.11, 7.66. Measured since, each on its own
branch's recordings: `slow-weak-1` 6.40 to 7.57 (four real recordings), `farnsworth-1` +6.8%, `weak-fist-1` +1.7%; `cpu-3` and
`cpu-4` lowered it. D's review with the owner is due on 2026-12-15.

## Terms

- **Strictness S** (points): the call stage's report bar (a whole-word reading 1 point, stripped 0.5, joined 0.75), 1.5 to 5 in
  steps of 0.5, default 2 (a placeholder until the owner chooses). *Matched strictness* (owner, 2026-12-04): D1a is judged at
  an S where our false calls are at most CW Skimmer's.
- **Verdicts** (`training/kz4ap_proto/false_calls.py`), per call (a base call on one recording), program and S: *confirmed*
  (the RBN, Reverse Beacon Network, spotted it in the recording's window); *real-other* (VE3NEA's DeepCW reads it, the other
  program reports it, another station sends it, or MASTER.SCP, the contesters' call list, holds it at 5 characters or more); *false* (a US call the FCC license file says was never issued, a bust of a better-supported neighbor, or, with no
  evidence for it, DeepCW reading another call); *unjudged*. **False share** (design §3.1), *left out*: false ÷ judged;
  *counted as false*: (false + unjudged) ÷ calls; *raw* as judged, *corrected* for the judges' error on the owner's ear labels
  (95% band). *CQ*: our calls with the list's CQ flag, CW Skimmer's spots tagged CQ.
- **Late rule** (coordinator, 2026-12-04; 60 s a heuristic): a confirmed call counts for a program only if it first showed it at
  most 60 s after the other program, or the other never did. **Latency**: our first showing minus CW Skimmer's first spot, on
  calls both show; medians exact, 90th percentile the sorted list's element ⌊0.9 n⌋ from 0.
- **Sets**: *D1a*, the plan's: checkpoint 5's 23 real recordings and the two W1AW-night spans (40 m 2026-11-24, 2 830 s; 80 m
  2026-11-25, 2 540 s), 22.44 h; *held out*, 10 recordings of 2026-12-01 to 03, 10.00 h. CW Skimmer replayed all with no list.
- **CER**: edits ÷ reference characters. **Oracle path**: the decoder given each station's true frequency and times. **Screen
  OCR**: CW Skimmer's text read off its window. **G2, H2**: generated whole-QSO sets, both stations on one track, on two.
  **e04's narrow**: deepcw.cc's smaller model. **`score_ear3`**: the W1AW scorer, where a reference `<HH>` matches any run of
  dit-only characters of 5 dits or more (owner, 2026-11-22). **ARLP**: the ARRL's propagation bulletin.

## D1a: the strictness curve

Counts, raw shares and times from `d1a-calls.csv` (each S's own verdicts), corrected shares and 95% bands from `d1a-shares.csv`
(its counts equal the per-call table's). False calls, D1a (22.44 h), shares in %; CQ: calls, false, unjudged.

| S, points | Calls | False, unjudged | All, left out: raw, corrected | All, counted as false: raw, corrected | CQ calls | CQ left out: raw, corr. | CQ counted false: raw, corr. |
|---|---|---|---|---|---|---|---|
| CW Skimmer | 2 101 | 31, 147 | 1.59, 3.18 (1.33–6.98) | 8.47, 9.95 (8.24–13.49) | 718, 3, 0 | 0.42, 0.41 | 0.42, 0.41 |
| 1.5 | 3 933 | 231, 453 | 6.64, 8.44 (4.14–13.76) | 17.39, 18.99 (15.18–23.69) | 902, 17, 8 | 1.90, 2.19 | 2.77, 3.05 |
| **2** | 3 448 | 149, 275 | 4.70, 6.84 (3.41–11.57) | 12.30, 14.27 (11.11–18.63) | 890, 14, 6 | 1.58, 1.95 | 2.25, 2.61 |
| 2.5 | 2 685 | 58, 123 | 2.26, 4.85 (2.30–9.78) | 6.74, 9.21 (6.78–13.91) | 838, 5, 5 | 0.60, 0.82 | 1.19, 1.41 |
| 3 | 2 543 | 50, 108 | 2.05, 4.61 (2.14–9.56) | 6.21, 8.66 (6.30–13.40) | 830, 3, 3 | 0.36, 0.58 | 0.72, 0.94 |
| **3.5** | 2 214 | 32, 74 | 1.50, 5.20 (1.75–10.57) | 4.79, 8.37 (5.03–13.56) | 785, 2, 1 | 0.26, 0.25 | 0.38, 0.38 |
| 4 | 2 114 | 27, 70 | 1.32, 6.21 (1.92–11.58) | 4.59, 9.31 (5.17–14.51) | 774, 2, 1 | 0.26, 0.26 | 0.39, 0.39 |
| 5 | 1 841 | 17, 42 | 0.94, 7.15 (2.27–12.01) | 3.20, 9.27 (4.49–14.02) | 740, 2, 1 | 0.27, 0.28 | 0.41, 0.41 |

Confirmed (ours / CW Skimmer's with the late rule; without it, its 1 287 at every S) and timing, D1a:

| S, points | Confirmed, late rule (without) | Recordings < 90%, late rule (without) | Latency median, 90th pct., s |
|---|---|---|---|
| 1.5 | 1 568 / 875 (1 641) | 0 (0) | +3.7, +24.3 |
| **2** | 1 512 / 889 (1 605) | 0 (0) | +6.8, +46.2 |
| 2.5 | 1 298 / 957 (1 475) | 9 (5) | +10.6, +150.7 |
| 3 | 1 249 / 974 (1 440) | 12 (6) | +11.6, +168.8 |
| **3.5** | 1 074 / 1 003 (1 350) | 19 (14) | +20.2, +245.1 |
| 4 | 1 035 / 1 012 (1 319) | 19 (16) | +21.7, +261.8 |
| 5 | 875 / 1 056 (1 247) | 21 (20) | +38.6, +341.2 |

Held out (10.00 h), same measures:

| S, points | CW Skimmer | 2 | 3 | 3.5 | 4 | 5 |
|---|---|---|---|---|---|---|
| Confirmed, late rule (without) | (593) | 710 / 403 (745) | 622 / 437 (690) | 547 / 460 (650) | 533 / 464 (640) | 457 / 481 (608) |
| CQ judged false | 1 | 13 | 6 | 4 | 2 | 2 |
| All, left out: raw, corrected % | 2.78, 3.71 | 6.54, 7.97 | 2.94, 5.22 | 2.29, 5.36 | 2.05, 6.02 | 1.21, 6.32 |
| All, counted as false: raw, corrected % | 7.81, 8.68 | 13.17, 14.49 | 6.97, 9.15 | 5.62, 8.59 | 5.42, 9.26 | 3.66, 8.64 |
| Recordings < 90%, late rule (without) | | 2 (0) | 5 (1) | 8 (5) | 8 (7) | 8 (8) |
| Latency median, s | | +2.7 | +8.6 | +17.3 | +19.55 | +29.85 |

Pooled, all 35 recordings at S = 3.5: confirmed 1 621 against 1 463 with the late rule (2 000 against 1 880 without), CQ calls
judged false 6 against 4 (matched first at S = 4, 4 against 4), 27 (19) of 35 under 90%, latency +19.4 s.

**Matched settings.** S = 3.5 is the lowest S where our CQ calls judged false and every share but one are at most CW Skimmer's;
the corrected share of all calls, unjudged left out, is above its 3.18% at every S, though the difference's 95% band includes 0.
Held out, its one CQ call judged false is never matched. Worst recordings at 3.5 (late rule): 30 m 2026-11-17 15:29Z, 0 of 5;
40 m 2026-11-23 15:00Z, 9 of 27; the 80 m W1AW span, 9 of 18; 20 m 2026-11-17 14:00Z, 12 of 23. At the default we are over 60 s
later on 9.0% of the calls both show, it on 32.5%.

**Findings.**
1. *Measured.* No S meets D1a: at S ≤ 2 no recording falls under 90%, but every false-call test fails; from 2.5 on, recordings
   fall under 90%; the median latency is above 0 s at every S.
2. *Measured* (`latency-1`, the 23 recordings; git-ignored `build/lat-1/lat-a3.csv` on the build server): at S = 3 the median
   per call of the decoder's delay, the 10 s settle wait and the holds together is 10.8 s; the latency's median there, +11.4 s.
3. *Inferred from timing.* Our passing reading is usually our third copy, ending about when CW Skimmer spots the call.

*Conjecture*, untested: part of CW Skimmer's lead on false calls is a stricter bar (2 101 calls to our 3 448 at the default);
next step (b) measures how much is reading.

## D1b: the generated sets

`gen-calls-2`'s 46 sets (1 216 stations), decoded at 34b1744, replayed at each S; CW Skimmer's no-list replays (`d1b-calls.csv`).
*Crowded*: within 30 Hz of another station.

| S, points | 1.5 | **2** | 2.5 | 3 | **3.5** | 4 | 5 | CW Skimmer |
|---|---|---|---|---|---|---|---|---|
| True / false, all | 1 098 / 10 | 1 091 / 6 | 1 019 / 2 | 1 017 / 2 | 941 / 0 | 938 / 0 | 886 / 0 | 977 / 3 |
| Isolated (886 stations) | 843 / 10 | 838 / 6 | 795 / 2 | 793 / 2 | 749 / 0 | 747 / 0 | 708 / 0 | 792 / 3 |
| Crowded (330 stations) | 255 / 0 | 253 / 0 | 224 / 0 | 224 / 0 | 192 / 0 | 191 / 0 | 178 / 0 | 185 / 0 |

Both tests pass at S = 2.5 and 3, overall and isolated. The default's six false calls: DL3N, UA0HM, and PA8PG, N6RFD, PA7K (H2)
and A4J (G2), formerly withdrawn.

## D2: W1AW

Our oracle-path decode at 34b1744, checkpoint 5's scorers; CW Skimmer by screen OCR over the same windows; DeepCW from `d3-ext-1`
(`d2-passages.csv`). CER with / without spaces, ordinary nights:

| WPM (passages) | Ours | CW Skimmer | VE3NEA's DeepCW | e04's DeepCW, narrow |
|---|---|---|---|---|
| 5 (2) | 9.29 / 7.16% | 71.64 / 11.67% | 63.97 / 5.04% | 41.94 / 8.99% |
| 7.5 (2) | 3.75 / 3.70% | 32.85 / 4.59% | 63.54 / 3.53% | 18.01 / 3.53% |
| 10 (4) | 1.87 / 1.80% | 7.84 / 3.73% | 44.67 / 1.65% | 5.23 / 2.20% |
| 13 (4) | 1.90 / 1.52% | 7.84 / 3.53% | 7.29 / 1.82% | 2.60 / 2.13% |
| 15 (4) | 1.02 / 0.99% | 6.98 / 3.54% | 0.85 / 0.83% | 1.45 / 1.46% |
| 20 to 35 (8) | 0.34–0.54 / 0.30–0.57% | 5.37–7.14 / 0.94–2.13% | 1.17–1.68 / 1.21–1.75% | 1.23–2.14 / 1.08–1.94% |
| **Pooled** | **1.38 / 1.22%** (187 / 13 558; 136 / 11 177) | 10.48 / 2.90% | 12.46 / 1.66% | 4.39 / 2.02% |

- *Auroral night* (2026-11-19), with spaces: ours 0.44 to 6.20% by speed, CW Skimmer 7.72 to 17.64%. *Bulletins* (ARLP): ours
  0.34, 1.19, 2.33%, CW Skimmer 6.35, 6.39, 9.86%.
- *Since checkpoint 5*: 352 to 187 edits with spaces, 134 to 136 without; 5 WPM 20 to 43, the faded 40 m passage of 2026-11-24.
- *DeepCW, a goal*: VE3NEA's has fewer edits than ours in seven of 38 cells: without spaces at 5, 7.5, 10 and 15 WPM, with
  spaces at 15 WPM, and 13 WPM auroral both ways; e04's narrow in one (7.5 WPM without spaces, 20 against 21). e04's narrow CPU:
  7.6 ms per channel-second over its 30 D2 decodes (11 208 s; one thread, four decoders at once, the Linux build server; the
  server's git-ignored `build/d3-ext-1/d2-e04-narrow.log`).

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

All six weak edits are ear06's run-together letters (gaps 1.05 to 1.17 dots, within his element gaps' 0.94 to 1.17; `weak-d3-1`).

## What changed since checkpoint 5 (34c4ab7 to 34b1744), and how the decoder works now

- **The bar**: false calls by calibrated judges (`judges-1`), every call ever shown, matched strictness; D2 and D3 against CW
  Skimmer and DeepCW (owner, 2026-11-27 to 12-04). **Generator**: issued US forms only (`gen-calls-2`).
- **Merged**: decoder `weak-fist-1`, `slow-weak-1`, `farnsworth-1`, `word-gap-2`, `rx-audio-2`, `cpu-3`, `cpu-4`; eleven
  call-stage branches, `final-reports-1` and `strictness-1` the last; the app's listening, spot server, Windows package and live
  receiver audio. Nine branches kept off main (decision log).
- **How it works** (`docs/signal-processing.md`, 8e and 11, brought up to date here): the segmental decoder scores each sample
  against one level belief (fading and steady regimes), searches Morse stories with loose and precise fists and Farnsworth
  stretches; word spaces are decided again for the text shown. The call stage holds a passing call for its next copy or a rival's
  next over, reports at S and never withdraws.

## What comes next

The plan's "Next" (`2026-11-24-where-we-stand.md`): (a) **latency done properly**: read early only once the right context has
ended, roles provisional, place and role scored; (b) **per-copy accuracy on calls**: on calls both programs report, the share of
our copies read exactly, by level and speed; if the decoder loses on weak or fast calls, the neural or hybrid mode goes to the
owner. For the owner, one at a time: (1) the default strictness, from the curve; (2) the push, after he has tried the app.

## Tests, trying it, data

- **Byte identity**: the 33 recordings decoded afresh and replayed at each S give strictness-1's lists and row events byte for
  byte (462 files); the W1AW spans, decoded afresh, went through the same judges.
- **Tests**: Linux ctest 1 320 of 1 320 (20 skip themselves), pytest 450 passed and 1 skipped, at e52e1ab (the commit after it changes only this line). Windows at Idle under the CPU cap, at 80d9cb9: ctest 1 384 of
  1 385; the failure, a timing test on a WAV stand-in (`WindowInputs.ASoundCardThatGoesQuiet...`), passed 3 of 3 alone.
- **Trying it**: double-click `build\cp6\try\open-my-recording.cmd` (git-ignored; its own app, recording and settings; spot
  server and Listen off): his 40 m recording of 2026-11-04. Its exact command offscreen: 44 calls, the curve's at S = 2.
- **Data**: `docs/plans/data/2026-12-04-checkpoint-6/`, seven tables, no decoded text; corrected shares need the owner's ear
  labels (git-ignored).
