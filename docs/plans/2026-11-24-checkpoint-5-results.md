# Checkpoint 5: the scoreboard for decoder milestone D (2026-11-24 to 26)

## Summary

**Milestone D is not met.** All of it was measured on main 34c4ab7, the decoder unchanged. D's tests are main's (`2026-11-24-where-we-stand.md`, as revised with the owner).

| D's test | Ours | CW Skimmer 2.1 | Verdict |
|---|---|---|---|
| D1a: confirmed calls in total, at least CW Skimmer's (23 real recordings, both without a call list) | 1 442 | 1 214 | **met** (119%) |
| D1a: on each recording, at least 90% of its confirmed calls | 3 recordings below: 22 of 25, 12 of 14, 24 of 27 | | **not met** |
| D1a: likely-false calls in total, at most CW Skimmer's (main's definition) | 611 | 217 | **not met** (2.8 times) |
| D1b: true calls, at least CW Skimmer's (generated sets, known truth, both without a call list) | 1 053 of 1 216 | 972 | **met** in total; 4 of 8 sets not |
| D1b: false calls, at most its count | 6 | 2 | **not met**; 4 of 8 sets not |
| D2: CER with spaces on W1AW, 5 to 35 WPM (thresholds to be set now) | 0.4 to 1.0% at 15 to 35 WPM; 4.3 to 12.8% at 5 to 13 WPM | | options below |
| D3: pooled CER on the owner's ear clips, at most 2% (batches 1 and 2 and the ear06 neighbor; main names batch 1 alone, 4.2%) | 3.2% | | **not met** |
| D3: lower CER than DeepCW and nn-morse on each kind | fist, fade: yes; weak: 13.3% against DeepCW's 12.5% | | **not met** (weak) |

- Likely false counted over unconfirmed calls only: 610 against 212. The difference is the never-issued calls the RBN confirmed:
  - ours, WB2PJ (38 skimmers);
  - CW Skimmer's five, WB4EXS, KA2MLV, WA5DT, WB2PJ and KP3UK, four of them likely shared busts (D1a below).
- With CW Skimmer's default list, D1b reads 1 053 against 973 true calls and 6 against 9 false: both met in total.
- How the decoder works now is in `docs/signal-processing.md`; it is unchanged from main 34c4ab7.
- Timebox: D's review with the owner is due on 2026-12-15 if it is not met by then.

**What changed since checkpoint 4.**
- *The call stage:* joined words read as a segmentation; the ITU and FCC call forms; bars for short and unusual forms; "TU" run onto a call read as a stripped reading.
- *The decoder:* the channel's echo tail; a keying weight; an impulse blanker; the error sign <HH>; BK written as BK; a two-scale track judge.
- *Elsewhere:* decoded files kept whole. Two CPU experiments were reverted (negative results).
- *The measurement changed most of all.* CW Skimmer reads a default call list (MASTER.DTA) whenever its ini names none, and the coordinating session had not carried that into the replay method (C1 below). D1a as the owner agreed it ("both programs without a call list") needed every replay redone with the list off.
  - Without its list CW Skimmer confirms fewer calls (1 214 against 1 322) and reports far fewer likely-false ones (212 against 714, unconfirmed only).
  - The drop is its one-copy rule for listed calls: a listed call is spotted on one copy, an unlisted one needs two. Of the 521 likely-false calls that vanish without the list, 518 are in the list it read (measured by the re-review from the committed tables and the two lists).

**The largest gaps, and the next accuracy work they point to.**
- *The order is judgment.* The criterion: how many of D's tests a cause reaches, and how well its mechanism is known.
1. **Word spaces.** Measured in two tests, with a known mechanism.
   - In D1a, 53 of the 98 confirmed calls we miss are read but joined to a neighbor or split by a word space. Without the 14 likely shared busts, it is 45 of 84.
   - In D2, at 13 WPM and below on ordinary nights, 214 of 290 edits (73.8%) are word spaces. Most are added in runs (129); 64 are lost, 63 of them in one passage. W1AW sends those speeds with Farnsworth spacing.
   - Next: the decoder's spacing on real senders, the runs of split letters, and the passage that lost every space. A branch now in review, `farnsworth-1`, reduces the slow-speed space errors; its numbers are not yet reviewed.
2. **Likely-false calls (D1a).** 611 against 217.
   - *Measured:* of our 599 misreadings, 360 are US-form, and 96.4% of those are issued licenses (340 active, 7 expired). A one-edit garble of a confirmed US call is an issued license only about 38% of the time (`docs/signal-processing.md`, A.12). CW Skimmer's US-form misreadings are 98.7% issued.
   - *Open:* our misreadings may be real stations the RBN never spotted (it spots only stations calling CQ), or busts that land on real calls. So raising the call stage's bars could cost real calls.
   - Next: tell these apart before changing a bar: the FCC file, MASTER.SCP and the owner's ear on a sample.
3. **Weak signals (D3).** The weak clips read 13.3% against DeepCW's 12.5%, a difference of one edit in 120 characters. One clip, ear06-weak, holds 16 of our 26 edits.
4. **D3 pooled.** 3.2% against 2%. D3 is scored without spaces, so word spaces add nothing to it; ear06-weak alone is 16 of the 26 edits.
- **Also next:** the generator emits 18 calls of a form the FCC never issues (AA–AL with a three-letter suffix). They should be removed from `training/kz4ap_synth` and D1b re-scored.

**What comes next for the owner, one decision at a time:**
- **(1) D2's thresholds.** The options are below, each from the measured values.
- **(2) The push, after he has tried the app.** The double-click is below.

## Terms

- **Call stage.** A *reading* is one occurrence of a call-shaped word in our decoded text. *Points* are the stage's evidence for a call, summed over its readings: a whole word counts more than one joined to a neighbor or stripped of a letter (values in `docs/signal-processing.md`, section 11). The *bar* is the points a call needs before it is listed (2 for most forms; heuristic). *Held by a variant*: a near-identical call nearby holds the place. *Pruned*: dropped from the candidates over time.
- **RBN and the judge.** *RBN*: the Reverse Beacon Network, public spots from CW Skimmers, of stations calling CQ only. *The judge* (`training/kz4ap_proto/rbn_judge.py`) sorts each reported call:
  - *confirmed*: spotted in the recording's UTC window and 192 kHz span;
  - else *day*: spotted that day;
  - else *misread*: one edit from a call spotted that day;
  - else *unknown*.
  *Never issued*: a US-form call the FCC database (HD.dat of 2026-11-15) never issued. *Likely false* (main's D1a): misread, or never issued in any class: 611 against 217. Counted over unconfirmed calls only, as the per-recording table below does, it is 610 against 212.
- **CW Skimmer's settings.**
  - *MASTER.DTA*: CW Skimmer's call list. *DtaFile*: its ini setting naming the list; empty means the default list in Afreet's Reference folder.
  - *Normal validation*: its middle level of call checking.
  - *Adaptive count*: its option to vary its number of decoders with the CPU available. Off in every replay here, at 500 decoders.
  - *Quiet*: a replay starts only when total desktop CPU has stayed under 25% for 60 s (heuristic). The live decode-only logger, the app decoding the spare SDR on the desktop around the clock, is counted in that CPU.
- **Recordings.**
  - *Tuning*: a kept default was chosen or accepted on the recording. Fourteen recordings:
    - W3OA and KC2LRC-1;
    - KC2LRC-2 and N2GZ, held out by `call-2` (the call stage's list rules, 2026-11-04) but accepted on since;
    - the ten hours of 2026-11-17 and 11-18.
  - *Held out once*: the two 2026-11-19 hours.
    - First checked once by `calls-list-1` (the list-only call forms, 2026-11-21).
    - Used since: `call-short-1` (the short-call bars, 2026-11-20) drew its 1x1 rule from them, and `calls-form-3` (each call form's own bar, 2026-11-22) checked them again. So they are not independent.
  - *New*: the six since 2026-11-22.
  - *CWT*: the CWops weekly mini-test, the 2026-11-18 1254Z and 1855Z hours.
- **D1b's sets.** *Strong pairs*: two stations close in frequency and level. *Crowded band*: 300 stations in 192 kHz. *G2* and *H2*: QSOs between two stations, on one track and two. *Isolated*: no other station within 30 Hz (heuristic, main's).
- **Text scoring.**
  - *CER*: edits over reference symbols, pooled; *with spaces* a word space is a symbol, *without* both sides' spaces are removed (VE3NEA's measure: Alex Shovkoplyas, CW Skimmer's author).
  - *Oracle path*: the decoder is told the station's frequency.
  - *f_D*: the Doppler spread, 2σ of a Gaussian fit to the carrier's correlation, from `kz4ap-fading` (our C++ tool).
  - *ARLP046 and ARLP047*: ARRL's propagation bulletins of 2026-11-13 and 11-20. *SPCL CW05*: ARRL's special bulletin of 2026-11-23.
  - *KE3Z*: Jon Bloom, whose Farnsworth timing (QST, 1990) gives t_a = (60 c − 37.2 s) / (s c) seconds per word for characters at c WPM and text at s WPM, a letter gap of 3 t_a / 19 and a word gap of 7 t_a / 19.
  - *call-form-1* (2026-11-19): the call grammar's ITU and FCC forms.

## D1a: real recordings, both without a call list

**C1, a correction.** CW Skimmer reads `%APPDATA%\Afreet\Reference\MASTER.DTA` when `DtaFile` is empty. Every replay ini had it empty, so every earlier replay had a list: the 2018 file before 2026-11-21, and the 2026 file since. The coordinating session replaced it on 2026-11-21 with the owner's approval ("Yes replace CW Skimmer's MASTER.DTA") and logged no decision for it; the 2018 file is kept beside it as MASTER.DTA.2018-08-22.bak. Checkpoint 4's "its own MASTER.DTA" was right, and this record's first draft was wrong to "correct" it.
- This was the coordinating session's error. It logged nothing, and it did not carry the change into the replay method. Its own summary and this checkpoint's brief both said CW Skimmer had "no list". The replacement is logged now (decision log, 2026-11-21, recorded 2026-11-26).
- *Which default list each with-list figure used*: the 2018 file on the 17 recordings replayed 2026-11-04 to 11-19; the 2026 file on the six new recordings and all 46 generated files. A CW Skimmer user as shipped has the 2018 file.

**The reruns without the list.**
- *Method*: each replay's ini points `DtaFile` at `build\cp5\nolist\none.dta`, a well-formed list with no call (1 370 empty offsets, 5 480 bytes). The Reference folder was not touched.
- *Verified on the probe recording* `build\cws-probe-1\wav\a1.wav`:
  - The six listed calls sent once were spotted 0 of 6 with this file, against 6 of 6 with the default list (2026-11-21).
  - The listed calls sent two or three times were spotted 12 of 12, one copy later than with the list, exactly as unlisted calls are.
- *A file that does not work*: a 0-byte file stops CW Skimmer with "Range check error".
- *The replays*: all 23 rerun, quiet-gated, from 2026-11-25 06:35Z to 04:09Z the next day.
  - Desktop CPU during them, per replay: median 12.4 to 24.6%, peak 70.4%; 517 of the 2 560 samples were over 25% (`cws-replays.csv`).
  - The 2017 and owner's files are CW Skimmer's own copies, rebuilt with `kz4ap-resample` as on 2026-11-04: N2GZ +32 dB to 16 bits, and the owner's file resampled to 192 kHz and un-mirrored. The exact commands are in `build\cp5\cwswav\README.txt` (git-ignored).
- *Ours*: `kz4ap-calls`, one thread, no list, Linux machine.

Cells: calls, confirmed, unconfirmed (day / misread / unknown); likely false among the unconfirmed (data in `d1a-summary.csv`, a row per call in `d1a-calls.csv`).

| Recording | Role | CW Skimmer, no list | Ours | Ours / its confirmed | With its default list (2018 file to 11-19, 2026 file after): confirmed, likely false |
|---|---|---|---|---|---|
| Owner's 40 m 2026-11-04 | owner's | 27, 20, 7 (3 / 1 / 3); 1 | 43, 22, 21 (11 / 3 / 7); 3 | 110% | 20, 3 |
| W3OA 2017 | tuning | 66, 45, 21 (15 / 3 / 3); 3 | 92, 45, 47 (22 / 14 / 11); 14 | 100% | 57, 15 |
| KC2LRC-1 2017 | tuning | 66, 40, 26 (14 / 3 / 9); 3 | 122, 47, 75 (38 / 13 / 24); 13 | 118% | 45, 8 |
| KC2LRC-2 2017 | tuning | 55, 38, 17 (7 / 3 / 7); 3 | 89, 49, 40 (22 / 7 / 11); 8 | 129% | 49, 12 |
| N2GZ 2017 | tuning | 81, 47, 34 (18 / 8 / 8); 8 | 108, 59, 49 (22 / 16 / 11); 16 | 126% | 55, 18 |
| 15 m 11-17 1700Z | tuning | 13, 7, 6 (4 / 1 / 1); 1 | 16, 10, 6 (4 / 1 / 1); 1 | 143% | 9, 3 |
| 20 m 11-17 1400Z | tuning | 37, 25, 12 (5 / 3 / 4); 3 | 44, 22, 22 (6 / 6 / 10); 6 | **88%** | 28, 14 |
| 20 m 11-17 1900Z | tuning | 98, 46, 52 (15 / 15 / 22); 15 | 120, 47, 73 (22 / 24 / 27); 24 | 102% | 49, 41 |
| 30 m 11-17 1529Z | tuning | 8, 5, 3 (2 / 1 / 0); 1 | 10, 5, 5 (1 / 2 / 2); 2 | 100% | 6, 4 |
| 40 m 11-17 1230Z | tuning | 91, 50, 41 (12 / 12 / 17); 12 | 162, 50, 112 (28 / 38 / 46); 40 | 100% | 51, 39 |
| 40 m 11-17 2229Z | tuning | 43, 27, 16 (6 / 4 / 6); 4 | 43, 27, 16 (6 / 4 / 6); 4 | 100% | 27, 26 |
| 80 m 11-17 1013Z | tuning | 24, 16, 8 (3 / 4 / 1); 4 | 27, 17, 10 (3 / 4 / 3); 4 | 106% | 17, 7 |
| 80 m 11-18 0059Z | tuning | 40, 16, 24 (8 / 5 / 11); 5 | 68, 18, 50 (15 / 14 / 21); 14 | 112% | 16, 32 |
| 40 m 11-18 1254Z, CWT | tuning | 266, 190, 76 (27 / 29 / 20); 30 | 471, 229, 242 (72 / 98 / 72); 100 | 121% | 196, 74 |
| 20 m 11-18 1855Z, CWT | tuning | 354, 248, 106 (37 / 27 / 42); 27 | 647, 333, 314 (92 / 132 / 90); 134 | 134% | 262, 65 |
| 80 m 11-19 0255Z | held out | 214, 126, 88 (23 / 31 / 34); 32 | 334, 151, 183 (53 / 74 / 56); 75 | 120% | 138, 66 |
| 40 m 11-19 0654Z | held out | 86, 71, 15 (4 / 8 / 3); 8 | 154, 110, 44 (13 / 21 / 10); 23 | 155% | 86, 28 |
| 40 m 11-22 1600Z | new | 31, 14, 17 (10 / 2 / 5); 2 | 44, 12, 32 (14 / 7 / 11); 7 | **86%** | 14, 10 |
| 80 m 11-23 1053Z | new | 39, 23, 16 (11 / 3 / 2); 3 | 56, 28, 28 (18 / 7 / 3); 8 | 122% | 27, 33 |
| 40 m 11-23 1500Z | new | 45, 27, 18 (4 / 10 / 4); 11 | 67, 24, 43 (17 / 15 / 11); 15 | **89%** | 29, 33 |
| 40 m 11-23 2100Z | new | 111, 65, 46 (18 / 13 / 15); 13 | 146, 66, 80 (28 / 28 / 24); 28 | 102% | 69, 52 |
| 80 m 11-24 0000Z | new | 77, 34, 43 (20 / 9 / 14); 9 | 156, 37, 119 (29 / 53 / 37); 53 | 109% | 35, 88 |
| 20 m 11-24 1700Z | new | 85, 34, 51 (13 / 14 / 24); 14 | 90, 34, 56 (18 / 18 / 20); 18 | 100% | 37, 43 |
| **All 23** | | **1 957, 1 214, 743 (279 / 209 / 255); 212** | **3 109, 1 442, 1 667 (554 / 599 / 514); 610** | **119%** | **1 322, 714** |

**By group** (CW Skimmer no list against ours):

| Group | Confirmed | Likely false |
|---|---|---|
| Tuning (14) | 800 against 958 | 119 against 380 |
| Held out once (2) | 197 against 261 | 40 against 98 |
| New (6) | 197 against 201 | 52 against 129 |
| Without the two CWT hours (21) | 776 against 880 | 155 against 376 |

Confirmed by two or more RBN skimmers: ours 1 208, CW Skimmer 1 080.

**Load.**
- *The first replays of this checkpoint ran under load*, and three were set aside.
- *Who loaded them*:
  - The first, 40 m 11-22, was started by this checkpoint at 11:18Z, before its quiet queue existed. It ran beside this checkpoint's own transfers: seven recordings uploaded, 22.8 GB, 11:21 to 11:44Z, and the QSO sets fetched, 3.8 GB, 11:52 to 11:57Z.
  - It also ran beside the coordinating session's offline W1AW decode, 11:30 to 12:30Z: median 50% of desktop CPU.
  - The second, 80 m 11-23 1053Z, ran 12:19 to 12:21Z under the same decode, and ended when I closed CW Skimmer to stop the run.
  - My stop did not take, and the script went on to 40 m 11-23 1500Z. That replay ran 12:22 to 12:56Z under the decode for 8 min, then under this checkpoint's own Windows build and tests (12:31 to 12:49Z). That was my error.
- *Two sensitivity pairs*, both runs with the default list:
  - 40 m 11-22: 55 and 54 calls, 14 and 14 confirmed. The difference is AA0YY, spotted by the RBN that day but not in the window, read only under load.
  - 40 m 11-23 1500Z's first 33 min (median 51%, peak 80%): the same 56 calls as the quiet run over the same minutes.
  - Data in `cws-loaded-calls.csv`.
- *Facts from the re-review:*
  - Real time held in all 69 no-list replays: each spot's audio minute against its arrival.
  - The two H2 files replayed without the list under load gave the same calls as their quiet replays.
  - The contest's one changed true call, EA3W, is either the list's doing or the load's (that no-list replay was loaded).
  - CW Skimmer's own CPU per second of audio rose 1.5 to 2.8 times in 11 no-list replays, against the same files' with-list replays, without the desktop's load figure showing it. They cluster in two stretches of the night; contention or clock changes, not the list, is the likely cause (conjecture).
- *So load moves CW Skimmer's results by at most one unconfirmed call here.* Conjectured: because its decoder count is fixed with the adaptive count off.

**Where the calls we miss were lost** (`d1a-missed.csv`; the word-spaces plan's table, extended). These are the 98 calls the RBN confirmed and CW Skimmer reported without its list, but we did not.
- *Search* (heuristics): our decoded text on every track within 150 Hz of CW Skimmer's spots, from 600 s before its first spot to 300 s after its last.
- *Control*: the same search for 1 018 calls absent from each recording (other recordings' missed calls at a random place). It matched 2 edits 4.0% of the time, 1 edit 0.1%, joined 0.1%, and whole or split never. So the 2-edit class is weak evidence.
  - The control's limit: some of its searches find no decoded text at all and read "never". The real search sits on a station with text, so the chance rate it faces is above 4.0%, by an amount not measured.
- *Busts* (heuristic rule: never issued; or one edit from a confirmed call that at least three times as many RBN skimmers spotted; or X and a confirmed call, "TU" run on): 14 of the 98 are likely shared busts, the RBN's and CW Skimmer's alike:
  - 4 never issued: KA2MLV (we read KA2MLH), WA5DT, KP3UK and WB4EXS.
  - XW3RJ twice: "TU W3RJ" run together; we reported W3RJ.
  - 8 one edit from a confirmed call that 11 to 82 times as many skimmers spotted, among them F6HK for F6HKA, W5FM for W5FMH, W6SE for W6S and EA1EY for EA1EYL. We reported 7 of those 8 calls, all but EA1EYL, which is itself one of the missed calls.

| Where lost | All 98 | Without the 14 busts | Examples of our text (detector SNR dB re its floor per 5.86 Hz bin; speed) |
|---|---|---|---|
| Joined to a neighboring word | 28 | 22 | KG5GG: "KG5GGIKG6GGIKG5GGIK" (12.9 dB, 18.0 WPM) |
| Split by a word space | 25 | 23 | N4E: "DE N 4 E A R N 4 E A R" (30.5 dB, 18.6 WPM) |
| 1 edit | 8 | 8 | VE4GH: "WE4GH", V (...-) read as W (.--) |
| 2 edits | 11 | 10 | K5TRB: "HTRB" |
| Whole, under the 2-point bar | 11 | 9 | K9OZ: "HW? K9OZ DE K8 BZ K", 1 point (41.1 dB) |
| Whole, held by a variant or a form's higher bar | 7 | 4 | |
| Whole, pruned | 2 | 2 | WK0B: "KU3S DE WK0B" |
| Never in a track's text | 6 | 6 | |

- *Edits*: of the 18 left, 13 drop or add a letter (a piece of a call beside junk or a space), 2 add or drop an element, 1 reads a letter space, 2 are other.
- *W3OA's six*: KQ2M joined ("PKQ2M"), W0OPW split ("W 0 OPW"), N0AIS two edits, VE3KP one edit ("WE3KPA"), W5FM held (a likely bust), N4KGL never read.

## D1b: the generated sets against their truth

*Method*: CW Skimmer was replayed quiet on checkpoint 4's sets, first with its default list, the 2026 file (`d1b-summary-withlist.csv`, `d1b-calls-withlist.csv`), then without it (`d1b-summary.csv`, `d1b-calls.csv`). Both tables carry each reported call's frequency.
- The files are not converted. The strong pairs are 96 kHz and G2 and H2 48 kHz; the ini's input rate is set to each file's rate, a rate CW Skimmer's help lists for playback.
- The replays' telnet login prompt had been read as the false call KZ4AP in every file (C2). `calls_score` now skips a session's own lines; there is a test.
- Cells: true / false calls; then the isolated stations' true / false.

| Set (stations) | Ours | CW Skimmer | Isolated: ours | Isolated: CW Skimmer | Verdict |
|---|---|---|---|---|---|
| Contest (280) | 202 / 1 | 183 / 3 | 115 / 1 of 145 | 110 / 2 | met |
| Contest, fresh seed (280) | 220 / 0 | 201 / 1 | 141 / 0 of 165 | 134 / 0 | met |
| Strong pairs (48) | 41 / 1 | 46 / 0 | the same, all isolated | | not met: true, false |
| Strong pairs, fresh seed (48) | 39 / 0 | 46 / 0 | the same | | not met: true |
| Crowded band (300) | 297 / 1 | 300 / 0 | the same | | not met: true, false |
| 100 stations (100) | 98 / 0 | 99 / 1 | the same | | not met: true |
| G2 QSOs, one track (80, two seeds) | 78 / 2 | 45 / 2 | none isolated | | met |
| H2 QSOs, two tracks (80) | 78 / 1 | 53 / 2 | 78 / 1 of 80 | 53 / 2 | met |
| **Total (1 216)** | **1 053 / 6** | **973 / 9** | 809 / 4 of 886 | 788 / 5 | **met in total** |

- *Impossible calls*: the truth holds 18 calls of a form the FCC never issues (A, a letter A to L, a digit, three letters). The FCC file holds none, but FEMA's AF0EMA to AF9EMA. We report none of them by design (call-form-1's grammar), CW Skimmer 10. Without them the crowded band ties (297 against 297) and the 100 stations pass (98 against 97). This is a generator defect.
- *G2 and H2*: each file holds two QSOs, four stations. In H2, 9 of CW Skimmer's 53 true calls are reported more than 100 Hz from their station (heuristic radius): it puts the called station's call on the caller's track.
- *Since checkpoint 4* (`d1b-since-ckpt4.csv`): our true calls went from 1 077 to 1 053 and false from 3 to 6. The 27 lost:
  - 16 AA–AL calls with a three-letter suffix (call-form-1, by design);
  - 8 three-character calls in the contests (call-short-1's 3-point bar, by design);
  - W7XW read W7XM, the last W (.--) read as M (--);
  - EA7W read EAQW twice, 7 (--...) read as Q (--.-);
  - PY8OXR read whole once, under the bar.
  Gained: F2D, K1EOK, PY9HA.

**D1b with CW Skimmer's list off** (`d1b-summary.csv`, `d1b-calls.csv`). These are the same 46 files, replayed from 2026-11-26 04:31 to 12:18Z with `DtaFile` at the empty list. D1b's tests are judged on these runs, as D1a's are.

Each replay started quiet. Three then ran at a median 44 to 52% of desktop CPU, under other sessions' jobs: the contest and two H2 files (`cws-replays.csv`). The two loaded-against-quiet pairs above changed one unconfirmed call between them, so I did not rerun these.

| Set (stations) | Ours | CW Skimmer, no list | Isolated: ours | Isolated: CW Skimmer | Verdict |
|---|---|---|---|---|---|
| Contest (280) | 202 / 1 | 182 / 0 | 115 / 1 of 145 | 109 / 0 | not met: false |
| Contest, fresh seed (280) | 220 / 0 | 201 / 0 | 141 / 0 of 165 | 134 / 0 | met |
| Strong pairs (48) | 41 / 1 | 46 / 0 | the same | | not met: true, false |
| Strong pairs, fresh seed (48) | 39 / 0 | 46 / 0 | the same | | not met: true |
| Crowded band (300) | 297 / 1 | 300 / 0 | the same | | not met: true, false |
| 100 stations (100) | 98 / 0 | 99 / 0 | the same | | not met: true |
| G2 QSOs (80) | 78 / 2 | 45 / 0 | none isolated | | not met: false |
| H2 QSOs (80) | 78 / 1 | 53 / 2 | 78 / 1 of 80 | 53 / 2 | met |
| **Total (1 216)** | **1 053 / 6** | **972 / 2** | 809 / 4 of 886 | 787 / 2 | **true met, false not met** |

- *Without the impossible calls*: true calls are 1 053 against 962.
- *What the list did*:
  - On true calls, it added EA3W in the contest and G0K in the fresh seed, and turned the true KB7L into the false MB7L in the fresh seed: net +1.
  - On false calls, net +7: 4 in the two contests, G2's 2 and the 100 stations' 1.
  - EA3W's loss without the list may be the load's instead (that replay was loaded).
- *Our six false calls*:
  - Three are impossible-form truth calls cut to a legal form: AA8I from AA8IUD (crowded band), AC8BF from AC8BFY and B7YDF from AB7YDF (both G2). They would not exist without the generator's defect.
  - The other three are JA3XI (contest), OH2OK (strong pairs) and PA8PG (H2).

## D2: W1AW on the oracle path

*Method*: CER with spaces, oracle path, each passage's span, against W1AW's text (`d2-scores.csv`, `d2-qst-scores.csv`; each edit's evidence in `d2-edits.csv` and `d2-qst-edits.csv`, counts and single characters only).
- *References*:
  - The bulletins: ARLP047's web edition; ARLP046 from W1AW's own propagation archive.
  - The five practice sessions: the QST texts the owner downloaded (Oct 2024 pp 50-53; Nov 2024 pp 32-36, 42-44, 52-54, 56-58). ARRL's copyright; they stay git-ignored in `build\`, and only scores are committed.
- *Reading rules* (read off W1AW's sending and applied mechanically): a hyphen is DASH; an apostrophe or a parenthesis is a space; quotes, colons, semicolons, "!" and dashes are not sent; a bulletin's paragraphs are <BT>; W1AW's mid-bulletin "<AS> QST DE W1AW" is taken out.
- *QST extraction*: plain text in pdfminer's reading order (pdfminer is a PDF text library).
  - Its lost ligatures are restored from the glyph's width: an i, l or f over 1.6 times its usual width is fi, fl or ff (heuristic; an fi is about 2.3 times an i).
- *Alignment*: each passage is aligned whole to its article with free ends, and with jumps anywhere at a cost of 10 edits (heuristic), not counted as edits, so the extraction's box order is not scored.
  - In 31 passages it jumped 13 times.
  - Each jump falls where the decode runs on: the silence there is at most 1.6 times the passage's median word gap (`d2-qst-jumps.csv`).
  - The jumps skip text W1AW did not send then.

**W1AW's keying** (`d2-keying.csv`, from our decode's character times).
- At 15 WPM and below, characters are at 13.6 to 15.0 WPM (dit 80 to 88 ms).
  - The letter and word gaps lie within 2.3% of KE3Z's Farnsworth timing at 15 WPM characters on ordinary nights, and 0.9 to 3.3% below it on the auroral night.
  - One row is not a measurement: 80 m 11-24 at 7.5 WPM decoded only 4 word gaps, having lost its spaces.
  - That is ARRL's stated practice: "Speeds 15 WPM and below, the character speed is 15 WPM Farnsworth" (arrl.org/code-practice-files).
- At 20 WPM and above the gaps are standard: within 4% on ordinary nights. On the auroral night the 30 and 35 WPM letter gaps read 9.2 and 9.7% short.

| WPM | Ordinary nights: CER with spaces | Without | Auroral night (2026-11-19): with spaces |
|---|---|---|---|
| 5 | 20 / 463 = 4.32% (2 passages) | 4.77% | |
| 7.5 | 89 / 694 = 12.82% (2) | 2.82% | |
| 10 | 88 / 1 561 = 5.64% (4) | 2.11% | 7 / 311 = 2.25% |
| 13 | 93 / 2 003 = 4.64% (4) | 1.34% | 14 / 397 = 3.53% |
| 15 | 22 / 2 344 = 0.94% (4) | 0.88% | 3 / 458 = 0.66% |
| 18, bulletins | 20 / 3 520 = 0.57% (ARLP047, 40 m 11-23 0.47%, 80 m 11-24 0.77%) | 0.62% | ARLP046 26 / 1 329 = 1.96% |
| 20 | 12 / 1 194 = 1.01% (2) | 1.01% | 14 / 601 = 2.33% |
| 25 | 6 / 1 473 = 0.41% (2) | 0.41% | 20 / 755 = 2.65% |
| 30 | 10 / 1 787 = 0.56% (2) | 0.61% | 25 / 906 = 2.76% |
| 35 | 12 / 2 055 = 0.58% (2) | 0.59% | 63 / 1 032 = 6.10% |

- The owner's ear copy of two 31 s spans of the auroral 35 WPM passage reads 5.5% with spaces, 6.7% without. His copy has wildcards and free gaps, so it is not comparable with the W1AW-text figures; the QST text above supersedes it.
- The worst single passages on ordinary nights:
  - 13 WPM on 80 m 11-25: 18.8% with spaces, 1.3% without.
  - 7.5 WPM on 80 m 11-24: 18.5% with, 0.36% without.
  - 10 WPM on 40 m 11-24: 12.9% with, 1.7% without.
- Some passages at the same speed read 0.5%: 13 WPM on 80 m 11-24 reads 0.48%.

**Causes of the edits.**
- *Word-space edits* are counted apart: added, lost, or traded for a letter.
- *Every other edit* takes the first rule that holds (heuristics, on `kz4ap-fading`'s readings over 3 s around it):
  - *neighbor*: another track 20 to 150 Hz away keyed within 2 s;
  - *noise burst*: the noise at least 3 dB above the passage's;
  - *deep fade*: the key-down level at least 6 dB below the passage's median;
  - *fast fade*: f_D at least 5 Hz (a 3 s fit, noisy);
  - else *mark or gap misread*.

| Passages | Space added | Space lost | Space for a letter | Deep fade | Fast fade | Noise burst | Neighbor | Mark or gap |
|---|---|---|---|---|---|---|---|---|
| Ordinary, 5 to 13 WPM (290 edits) | 129 | 64 | 21 | 14 | 5 | 9 | 3 | 45 |
| Ordinary, 15 to 35 WPM and the bulletins (82) | 9 | 2 | 4 | 13 | 10 | 0 | 0 | 44 |
| Auroral, every speed and ARLP046 (172) | 6 | 5 | 0 | 12 | 110 | 2 | 33 | 4 |

- At 13 WPM and below the word-space edits are mostly *added*, in runs where the decode splits every letter:
  - 67 at 13 WPM on 80 m 11-25 ("S A S M A L L P A R T"; 69 counting spaces traded for letters);
  - 51 at 10 WPM on 40 m 11-24.
  - 63 of the 64 lost spaces are in one passage, 7.5 WPM on 80 m 11-24; the 64th is at 13 WPM on 40 m 11-23.
- Conjectured: why our spacing flips within a passage under Farnsworth gaps. The 5 WPM passages, with the longest gaps, kept their spaces.
- The auroral night's neighbor edits (22 at 35 WPM) may be copies of W1AW's own Doppler-spread signal; not checked.
- Unscored: SPCL CW05, whose text is not posted.

**Options for D2's thresholds.**
- *How the options pool*: CER with spaces on ordinary nights, judged at each speed, pooled over that speed's passages (the table above). The bulletins at 18 WPM count as one more speed.
- *The auroral night* is left out of (a) to (c). That is *judgment*. Its *measured* basis: f_D 6.4 to 10.0 Hz across its passages, against 3.0 to 4.7 Hz on the other two 80 m nights (`passage_fd_hz` in `d2-qst-edits.csv` and `d2-edits.csv`). Option (d) judges it.
- *Characters fail too*: two slow 40 m passages fail on characters, not only on spacing. 40 m 11-24 reads 7.59% at 5 WPM and 7.18% at 7.5 WPM; 12 of 18 and 14 of 25 of their edits are not spaces, and without spaces they read 8.16% and 5.21%.
- **(a) Today's level held at 15 to 35 WPM, a lower bar below.** At most 1.5% at each speed from 15 to 35 WPM, met now.
  - The 1.5% is *judgment*: the worst single passage there measures 1.29% (20 WPM, 80 m 11-25), rounded up to the next half percent.
  - At most 5% at each speed from 5 to 13 WPM, not met now: 7.5 WPM reads 12.8% and 10 WPM 5.6%.
  - The 5% is *judgment*: the passages with two space edits or fewer read 0.48 to 2.97%, and those with runs of space errors up to 18.8%.
- **(b) One bar at every speed.** At most 1.5% at each speed from 5 to 35 WPM (*judgment*, as in (a)). Met at 15 to 35 WPM; not met at 5 to 13 WPM.
  - Fixing spacing alone would not meet it. With every word-space edit left out, 5, 7.5, 10 and 13 WPM would read 3.0, 2.2, 1.7 and 1.0% (*derived*: 14, 15, 26 and 21 non-space edits over 463, 694, 1 561 and 2 003 symbols), three of them above 1.5%.
- **(c) Characters and spacing judged apart.**
  - At most 1.5% without spaces at every speed (*judgment*). Measured 0.41 to 1.01% at 15 to 35 WPM and 1.3 to 4.8% at 5 to 13 WPM; not met at 5 to 10 WPM.
  - Plus a word-space error rate at 5 to 13 WPM (edits on spaces over reference spaces) of at most 2% (*judgment*). Measured 214 over 853 reference spaces = 25% (*derived*); not met.
- **(d) As one of (a) to (c), with the auroral night judged too.** Under (a)'s 1.5% at 15 to 35 WPM, the night fails at 20 to 35 WPM (2.3 to 6.1%) and on ARLP046 (1.96%). It passes at 15 WPM (0.66%). Below that, against (a)'s 5%, it reads 2.2 to 3.5%.

## D3: the owner's ear clips

*Method*: oracle path, `score_ear3` with its <HH> rule (no-space CER).
- Main's definition names `build/ear-1/copy.txt`, which holds batch 1 only. This record scores batches 1 and 2 and the ear06 neighbor (`build\cp5\ear\copy.txt`).
- Batch 1 alone reads 23 of 554 = 4.2%; not met either way.
- Per clip in `d3-ear-clips.csv`.

| Kind (characters) | Ours | DeepCW | nn-morse | ggmorse |
|---|---|---|---|---|
| Fist (268) | 5, 1.9% | 34, 12.7% | 41, 15.3% | 127, 47.4% |
| Fading (231) | 3, 1.3% | 11, 4.8% | 46, 19.9% | 25, 10.8% |
| Weak (120) | 16, 13.3% | **15, 12.5%** | 26, 21.7% | 17, 14.2% |
| Control (168) | 0, 0% | 3, 1.8% | 1, 0.6% | 5, 3.0% |
| ear06 neighbor (37) | 2, 5.4% | 5, 13.5% | 26, 70.3% | 7, 18.9% |
| **Pooled (824)** | **26, 3.2%** | 68, 8.3% | 140, 17.0% | 181, 22.0% |

ear06-weak holds 16 of our 26 edits; the owner marks it weak, a very irregular fist and fading at once.

## CPU, real recordings

*Method*: `kz4ap-calls`, the Linux machine, one thread a process, five at once (`cpu.csv`). Units are ms per channel-second against the bar of at most 40 required and about 8 the goal.
- Pooled over the 23 recordings (4 454 266 channel-seconds): process 7.66, decoder 6.11.
- By recording: process 6.47 to 12.31, decoder 4.78 to 7.99.
- The 12.31 is the 15 m hour at 5.2 channels on average. Its non-decoder CPU, 116.1 s over 3 600 s of stream, is 32 ms per second of stream, which is 6.2 ms per channel-second at 5.2 channels (*derived*).

## Findings

1. **Measured.** Without its list CW Skimmer reports 1 957 calls, 1 214 confirmed and 217 likely false (main's definition). We report 3 109, 1 442 and 611. We confirm more on 15 recordings, as many on 5, and fewer on 3, all three below 90%.
2. **Measured.** CW Skimmer's default lists change its counts by +108 confirmed and +502 likely false (unconfirmed-only form) over the 23 recordings. These are the 2018 file on 17 recordings and the 2026 file on 6.
   - The +502 is net: 521 likely-false calls vanish without the list, 518 of them listed calls and 440 seen on a single spot line, and 19 appear.
   - A CW Skimmer user with those lists sees 1 322 confirmed and 714 likely false.
3. **Measured.** Word spaces are the largest single cause of the calls we miss: 45 of 84 after the likely busts. They also cause most D2 edits at 13 WPM and below, where 214 of 290 edits on ordinary nights (73.8%) are word spaces.
4. **Measured.** W1AW keys 15 WPM characters with Farnsworth gaps at 15 WPM and below, as ARRL states. Our decoder keeps those spaces in some passages and loses or adds them in runs in others. Conjectured: why it flips.
5. **Measured.** On true calls the generated contests and QSO sets favor us, and the strong pairs (41 and 39 against 46) do not. The crowded band and 100 stations differ only by the generator's impossible calls. On false calls, CW Skimmer without its list reports 2 to our 6, and three of ours come from the impossible calls.
6. **Measured.** Load changed CW Skimmer's result by one unconfirmed call in two loaded-against-quiet pairs.

## Tests, trying it, data

- **Tests** at 79e9002, the last commit that changed code (`calls_score`'s fix, main's docs merged); the commits after it change docs and data only, and the re-review reran Windows at 87aae03 with the same results:
  - Linux: ctest 1 084 of 1 084 without failure (19 skip themselves), pytest 391 passed.
  - Windows: ctest 1 118 of 1 118 without failure (19 skipped), pytest 391 passed.
- **`docs/signal-processing.md`.** Spot-checked against main's code and matching, not re-reviewed. Its account of `calls_score`'s reader (A.12) is updated to the fix.
- **Trying it.** The owner's double-click is `build\cp5\try\open-my-recording.cmd` (git-ignored, main 34c4ab7's code). Checked offscreen on his 2026-11-04 file: 43 calls, as `kz4ap-calls`.
- **Data**, in `docs/plans/data/2026-11-24-checkpoint-5/`:
  - D1a: `d1a-summary.csv` and `d1a-calls.csv` (CW Skimmer with no list), with `d1a-summary-withlist.csv` and `d1a-calls-withlist.csv` (its default list), and `d1a-windows.csv`.
  - D1a's missed calls: `d1a-missed.csv` (the 98, with flags) and `d1a-missed-control.csv`. Neither carries decoded free text: the record's quoted examples come from the git-ignored diagnosis in `build\cp5\diag\`.
  - D1b: `d1b-summary.csv` and `d1b-calls.csv` (CW Skimmer with no list), with `d1b-summary-withlist.csv` and `d1b-calls-withlist.csv` (its default list), and `d1b-since-ckpt4.csv`.
  - D2: `d2-scores.csv`, `d2-edits.csv`, `d2-qst-scores.csv`, `d2-qst-edits.csv`, `d2-qst-jumps.csv`, `d2-keying.csv`.
  - D3: `d3-ear-clips.csv`.
  - CPU and load: `cpu.csv`, `cws-replays.csv`, `cws-loaded-calls.csv`.
- **Units in the tables.**
  - `window_level_db`, `window_keydown_db` and `passage_level_db` are dB re `kz4ap-fading`'s noise estimate N. That is the lowest fifth of its block powers in its 200 Hz-cutoff channel, −1.69 dB re the noise's mean (`docs/signal-processing.md`, A.14).
  - `det_snr_db` is dB re the detector's floor per 5.86 Hz bin.
  - `cws_db` is CW Skimmer's own SNR, its reference undocumented.
- **To rerun:**
  - `kz4ap-calls` and `kz4ap-bench` at 34c4ab7;
  - `rbn_judge` with `d1a-windows.csv`'s windows, the RBN's public day files and the FCC's HD.dat;
  - CW Skimmer's replay outputs in `build\cwskimmer-replay\out\`, `out-spare\`, `out-spare-loaded\`, `out-gen\`, `out-nolist\` and `out-gen-nolist\`;
  - the scratch scorers in `build\cp5\`.
  All of these are git-ignored.
