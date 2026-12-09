# Where the project stands, and a milestone for the decoder (2026-11-24)

**Why.** On 2026-11-24 the owner asked me to step back: "look at the entire project, thinking about where we were,
where we've come, and where we still want to go". He also asked for a decoder milestone: "or we'll just keep chasing
smaller and smaller incremental gains (I'm not saying these small gains aren't worthwhile, just that at some point I'd
like to pursue them in parallel with other improvements to the app which have nothing to do with decoding accuracy)".

**Where we started** (design, 2026-09-25). The project is an open-source CW decoder, skimmer and skimmer server. The order of work after the
first pipeline was:
1. decoder robustness;
2. the live display;
3. receiver-audio input;
4. callsign matching;
5. a telnet spot server.

The design names three decoder modes: classical, neural and hybrid. GUI work was later put after the decoder's quality
(owner, 2026-11-19; backlog section 4).

**Where we are** (main 34c4ab7):
- **Decoder.** A probabilistic decoder that works sample by sample is the default.
  - The owner's ear clips: 21 errors in 517 characters (batch 1) and 3 in 270 (batch 2). These are on the oracle path,
    scored by the scratch scorer `score_ear3` with its `<HH>` rule (decision log, `track-judge-1`).
  - The auroral clips (W1AW at 35 WPM, 80 m, 2026-11-19), no-space CER on the 38 s cuts: 0.080 and 0.065, against
    VE3NEA's DeepCW's 0.398 and 0.338 (decision log, `track-judge-1`; backlog, "auroral").
- **Skimmer.** The live app runs on the SDR.
  - The four 2017 recordings: 200 RBN-confirmed calls against CW Skimmer 2.1's 206; on W3OA, 45 against 57
    (checkpoint 4).
  - The seven spare recordings of 2026-11-17: 159 against 187 at 98efb9f. The calls we lost were mostly joined across
    word spaces (plan `2026-11-18-word-spaces.md`). Later branches changed this; it has not been measured whole since.
- **CPU.** Generated set 3.6 to 3.8 ms per channel-second (Linux, 1 thread). Real recordings 5.0 to 11.9 ms per
  channel-second, at or over the 8 ms goal. The 40 ms requirement is met.
- **Not built:** receiver-audio input and the plain decoder's own window; the telnet spot server; the neural and hybrid
  modes (outside neural decoders are benchmarks only).

**Where we drifted.**
1. Callsign matching took checkpoints 3 and 4 before receiver-audio input, which the order put first.
2. Recent branches were chosen from the previous branch's leftovers, not against the gap to CW Skimmer.
3. I took stations within 20 Hz of another as a target (decision log, 2026-11-24).

**Decided.**
- **The plain decoder on receiver audio waits for the owner**, about a week (owner, 2026-11-24). It needs his hands: the
  sound card connected to the radio, a proper antenna, and a good portion of the band tuned.
- **Neural and hybrid modes come after the first release** (owner's suggestion, 2026-11-24; written into the design with
  D, below).
- **CPU is parked at the goal.** The backlog lists masking the FT8 frequencies, untried. It would hide any CW sent there,
  so it would be an option for the owner.

**Decoder milestone D** (the owner agreed D1, D3 and D2's span on 2026-11-24, and D2's bar, D1a's false-call test and D3's bar on 2026-11-27; D is in the design, §3.1, since 2026-11-27). It
supplements the design's order of work, which stands: D is the end point that milestone's first step, decoder robustness,
lacked. When D is met, decoder work goes
on in parallel with app work (GUI improvements, the telnet spot server). The thresholds were set before checkpoint 5
measured anything. Any that prove trivially met or out of reach go back to the owner.
- **D1a, skimmer: CW Skimmer parity.** The set is every real recording CW Skimmer 2.1 has replayed, listed in checkpoint 5 (23):
  the four of 2017, the owner's of 2026-11-04, and the spare radio's of 2026-11-17 on; plus the two W1AW nights of
  2026-11-24 and 25, replayed with no list for D2 (decision log, 2026-11-27).
  - Both programs run with no call list, judged by `rbn_judge.py` (the RBN spots in the recording's UTC window and span).
  - A floor only. RBN spots come from CW Skimmers, and only from stations calling CQ, so a confirmed call can show that
    we read what CW Skimmer reads, never more (owner, 2026-11-24).
  - In total, confirmed calls at least CW Skimmer's. On each recording, at least 90% of its count.
  - **Compared at matched strictness (owner, 2026-12-04).** CW Skimmer reports fewer calls, some later, with fewer false;
    matching its false calls may need a stricter report bar than ours. So every D1a test is made at a strictness setting
    of ours (the call stage's report bar, a setting in the app) at which our false calls are at most CW Skimmer's; at
    that setting our confirmed calls must be at least CW Skimmer's, and our first reports no later (median of ours minus
    CW Skimmer's first spot, on the calls both report, at most 0 s). Every call ever shown counts. The app's default
    strictness is the owner's choice, made from the measured settings.
  - **False calls (the owner, 2026-11-27, replacing a count of likely-false calls).** The first test counted
    likely-false calls: unconfirmed, and either a US-form call the FCC database says was never issued or one edit from
    a call the RBN spotted that day. It failed (ours 518, CW Skimmer's 217), but most such calls belong to stations the
    RBN never spots because they do not call CQ. The test now has two parts.
    - **Calls heard calling CQ: the RBN judges.** Among the calls each program heard calling CQ (CW Skimmer: any spot
      tagged CQ; ours: a CQ flag being added to the call list, branch `cq-flag-1`, reported with its definition and
      each program's count of confirmed CQ calls), our RBN-unconfirmed calls are at most CW Skimmer's. **Replaced (owner,
      2026-12-04):** our CQ calls judged false (RBN, then DeepCW, FCC and the other judges) are at most CW Skimmer's.
      The RBN-unconfirmed count also counted real stations whose CQ tag CW Skimmer did not give (at 5 points, 10 of our
      13 were judged real, 6 of them reported by CW Skimmer without a CQ tag), and CW Skimmer's own count is small by
      construction, since the RBN is built from CW Skimmers' CQ spots. The RBN is built
      from CW Skimmers' CQ spots, so it is close to complete here: of CW Skimmer's 688 CQ-tagged no-list calls on these
      recordings, 683 are confirmed (scratch count, 2026-11-27).
    - **The rest: the owner's ear, in batches (the owner's ruling on my proposal, 2026-11-27).** For the calls not heard calling CQ, the owner
      copies clips of randomly drawn unconfirmed calls, in batches of 100 split between the programs in proportion to
      their counts of such calls (about 2:1 toward ours), and within each program in proportion to its DE-tagged and
      untagged calls (CW Skimmer: its spot tag DE; ours: a DE flag beside the CQ flag, the call read as the sender after
      DE). The clips (about 8 s each at the time and frequency of the call's first report) are mixed so he does not know
      which program reported which. He writes the call he hears, or none; a call is false when he writes none or a
      different call.
      - Estimate: in each stratum of N unconfirmed calls with n copied and a share p̂ found false, false calls N·p̂, with
        variance N²·(1−n/N)·p̃(1−p̃)/(n−1), the standard estimate for sampling without replacement, where p̃ = p̂
        except in a stratum with no false calls or all false, where p̃ = (x + 0.5)/(n + 1) for x false of n so that the
        stratum's variance is not zero (heuristic); a program's estimate and variance are the sums over its strata. The test is
        on D = ours − CW Skimmer's: ours passes if D ≤ 0.
      - Stopping: batches until the 95% interval on D (D ± 1.96 standard errors) excludes 0, or until 400 clips (about
        55 min of audio), when the point estimate decides. He may stop after any batch. Expected total 200 to 400 clips. Fifty clips per program, the
        first proposal, would leave about ±220 calls on D (both shares 0.3, ours about 1 600 calls, CW Skimmer's 738),
        against an expected gap of about 160 (capture–recapture: how often each program's misreadings were also reported by the other gives the share each
        misses, so the misreadings estimated for each, 233 against about 71; decision log, 2026-11-26). Checking the
        interval after every batch raises the chance of a wrong stop above 5% (heuristic stopping rule, accepted).
- **D1b, skimmer: truth not from CW Skimmer.** The generated call sets, with known truth, replayed by both programs, if CW
  Skimmer accepts the files. If it does not, D1 rests on D1a alone, and that goes to the owner.
  - True calls at least CW Skimmer's.
  - False calls at most its count.
  - Stations within 30 Hz of another are scored apart (heuristic: about the ±21 Hz a 25 WPM keying spreads over, plus margin).
- **D2, plain text: W1AW, 5 to 35 WPM.** The measure is CER with spaces, on the oracle path, over each passage's span,
  against W1AW's text.
  - The texts: the bulletins at 18 WPM, posted on arrl.org. The practice sessions use QST texts; the owner, an ARRL
    member, will choose and get them with us after the recordings (owner, 2026-11-24).
  - **The bar (owner, 2026-11-27, option a): CW Skimmer parity.** Our CER at or below CW Skimmer 2.1's in every speed
    group (passages pooled by speed, ordinary and auroral nights apart) and on every bulletin, both with and without
    spaces. CW Skimmer's text is read off its decoder panel by screen OCR (`build/cws-text-1/`), replayed from the same
    recordings and scored with the same scorers and passage windows as DeepCW (`build/d2-ext-1/`). DeepCW is reported
    beside us at each checkpoint as a goal, not a bar. This replaces the first proposal's 1% and 3% (judgment).
    "DeepCW" in this plan is VE3NEA's (github.com/VE3NEA/DeepCW).
  - **e04's DeepCW** (deepcw.cc; a separate, larger audio decoder, not a skimmer) is reported beside us in D2 and D3 as
    a goal with its measured CPU per channel-second, not a bar (the owner, 2026-11-27, option a: e04's DeepCW "is not an
    entirely fair comparison if it is much slower than our own decoder"; github.com/e04/web-deep-cw-decoder).
  - Met on 2026-11-27 by checkpoint 5's decodes: pooled over ordinary nights, CER with spaces 2.59% against CW
    Skimmer's 10.48%, without spaces 1.20% against 2.90%; every group and bulletin at or below CW Skimmer's
    (`build/cws-text-1/full/scores/summary.txt`). DeepCW is below us in five cells: without spaces at 10 WPM (21 against 27
    edits in about 1 280 characters), 15 WPM (16 against 17) and 13 WPM on the auroral night (10 against 12); with spaces
    at 15 WPM (20 against 22 edits in 2 344 characters) and 13 WPM on the auroral night (12 against 14 in 397).
- **D3, plain text: the owner's ear.** The ear clips in `build/ear-1/copy.txt` (ear01 to ear12) and `build/ear-2/copy.txt`
  (ear13 to ear20): 19 scored, all on-air CW from the spare radio's recordings of 2026-11-17 to 11-22 (QSOs, CQs, a
  POTA exchange), none W1AW; ear04 not copyable. Oracle path, `score_ear3` with its `<HH>` rule; CER without spaces
  (my choice, as the checkpoint-5 scores were kept).
  - **The bar (the owner's ruling, 2026-11-27, with parts on my proposal; replacing a pooled CER of at most 2%, which he called misguided: an absolute rate
    measures the clips' difficulty as much as the decoder).** On each kind of clip (control, fade, fist, weak, by the
    clip's name), our CER at or below that of CW Skimmer 2.1 and DeepCW (VE3NEA's). Each decoder gets the same 60 s of
    lead-in from the source recording, and only the text it gives over the clip's window, by its character times, is
    scored ("way B" in `build/cws-text-1/`; the lead-in for us was the owner's request, for DeepCW my
    proposal, approved). A clip a decoder never locks on counts as every character missed (mine). Every decoder is
    scored this way only (the owner, 2026-11-27). nn-morse is dropped from D3 and from our reports (the owner,
    2026-11-27): with the lead-in it read 23.4% against 14.5% on the clips alone, probably because it scales its whole input by
    the loudest sample.
- **Timebox.** If D is not met by 2026-12-15, the owner and I review it then.

**Next, in order.**
1. Checkpoint 5: one scoreboard for D, with CW Skimmer replays of the new hours (the K3 is off, owner, 2026-11-18).
2. Accuracy work picked by the largest gap D shows. The likely candidates are word spaces on real senders, fading, and
   the carrier defect: a station 60 Hz from a carrier 8 dB stronger (re the station) reads nothing, because of our
   noise estimate, not physics.
   - **Added 2026-12-04, after checkpoint 5's call-stage branches** (false-calls-1 and 2, posterior-1, latency-1,
     decoder-ends-1: none reached V > 0 by more than a point or two). D1a fails at matched strictness on the per-recording
     90% test and on latency, and our corrected false share is above CW Skimmer's at every strictness.
     - **(a) Latency, done properly.** At 3 points the settle wait and holds are about 11 s of the +11.4 s median. Read
       early only once the right context has ended, keep early roles provisional, and score place and role as well as the
       call (latency-1's review). With no wait at all we would be only 0.2 s ahead, so this is necessary, not sufficient.
     - **(b) Per-copy accuracy on calls.** At 3 points our passing reading is usually our third copy, which ends about
       when CW Skimmer spots the call (inference from timing). So the remaining gap is likely busted copies, not copies
       waited for. First measure it: on calls both programs report, the share of our copies read exactly, by level and
       speed. If the gap is the decoder's on weak or fast calls, bringing the neural or hybrid mode forward from after the
       first release goes to the owner.
3. App work in parallel once D is met. Receiver audio when the owner is free.
