# KZ4AP Skimmer — Design

- **Author:** KZ4AP
- **Date:** 2026-09-25
- **Status:** Draft for review
- **Revised 2026-09-27:** owner's decisions on the development order after
  milestone 1 (§3.1), a live single-band operator view first with
  multi-band RBN spotting not a current goal (§2, §3), a receiver-audio
  input (§3.3), and the relationship to manta (§3.2). Also revised
  2026-09-27: §5 rewritten to record the research-backed decoder plan
  (`docs/research/decoder-survey.md`): the development order inside the
  decoder-robustness milestone, morseformer and nn-morse as benchmark-only
  reference decoders, and the rule that the benchmark decides.

## 1. Purpose

KZ4AP Skimmer is an open-source alternative to Afreet Software's CW Skimmer
and CW Skimmer Server. Those programs decode many Morse (CW) signals at
once from a software-defined radio (SDR), pull the callsigns out of what they
hear, and report them as "spots" to the operator, to logging programs, and to
the Reverse Beacon Network (RBN).

The project serves four goals, all of which matter:

1. **Own it.** A skimmer that can be run, read, and fixed by anyone, on more
   than one operating system.
2. **Feed the Reverse Beacon Network.** Eventually run unattended as a
   headless skimmer server that uploads spots. (Not a current goal; see
   §3 and §3.2.)
3. **Push decoding forward.** Use modern machine-learning methods alongside
   classical signal processing, and measure which works better.
4. **Community.** Something other hams will adopt, contribute to, and learn
   from.

## 2. Decisions

| Topic | Decision | Why |
|---|---|---|
| First release | A native desktop app with a live, single-band, waterfall-style operator view (like CW Skimmer), delivered as a sequence of milestones (§3.1). Multi-band RBN spotting is not a current goal. | The operator-facing skimmer is what the author wants to use first. |
| Development order after milestone 1 | (1) decoder robustness; (2) GUI and live display, with listening to the selected signal (owner, 2026-11-28); (3) receiver-audio input; (4) callsign matching; (5) telnet spot server for local logging programs. RBN upload: maybe later (§3.1) | The owner wants decoded text displayed well before busted-callsign handling. |
| Platforms | Windows and Linux (macOS likely follows cheaply) | Cross-platform from day one is far cheaper than porting later. |
| Language and GUI | C++20 with Qt 6 | The most proven cross-platform path for radio desktop apps (e.g. gqrx). |
| Engine / GUI split | The engine is a C++ library with **no Qt dependency** | Makes the later headless server a small step instead of a rewrite. |
| License | GPL-3.0-or-later (owner, 2026-11-18), plus an additional permission (linking exception) for closed-source radio driver libraries of any radio | Keeps the project and its forks open, matches ham-SDR norms, and its permission covers proprietary driver libraries such as the SDRplay API. |
| Radio input, first release | SDRplay via SDRplay API 3.x, and playback of I/Q recording files | The author's hardware; recording playback makes decoding testable and lets people try the app without an SDRplay. |
| Receiver-audio input | Directly after the live display (owner's decision, 2026-09-27): a receiver's audio output into a sound card, decoded through the same detector, channelizer and decoders (§3.3) | Lets the decoder copy whatever the operator is listening to on his own receiver; it needs the live-input plumbing the live display brings. |
| Relationship to manta | Evaluate manta (HagaleTechnologies/manta) and consider integrating parts of it into the decoder and any later RBN server; later decide between building KZ4AP's own RBN server and contributing to manta (§3.2) | manta may serve the same purpose in a more collaborative spirit, and its MIT-or-Apache-2.0 license lets KZ4AP reuse its code (§3.2). |
| Decoder | Three user-selectable modes: Classical, Neural, Hybrid (see §5); Neural and Hybrid after the first release (§3.1) | Lets users trade CPU for accuracy, and lets the benchmark decide what works. |
| Names | Display name "KZ4AP Skimmer"; GitHub repository `KZ4AP-Skimmer`; program file name `kz4ap-skimmer` | Identifiers cannot contain spaces; lowercase-hyphenated is the Linux convention for program names. |
| Hosting | GitHub, repository owned by the PhysicsCowboy account | Free automated builds on Windows and Linux (§8); personal ownership. |
| Research on CW Skimmer | Only where needed to interoperate: the telnet spot line format and the standard data files (`MASTER.SCP`, `cty.dat`) | We are not cloning CW Skimmer screen-for-screen; a full functional spec of it would cost weeks and describe behavior we may not copy. |

Defaults recorded without debate (open to change): CMake as the build
system; ONNX Runtime to run the neural model inside the engine; PyTorch for
training; GoogleTest for C++ tests; pytest for Python tests.

## 3. Scope

### First release

The emphasis is a live, single-band, waterfall-style operator view, like CW
Skimmer's; multi-band spotting for the Reverse Beacon Network (RBN) is not a
current goal. The first release is reached through the milestones of §3.1,
in that order; the letters below name features, not their order.

- **A. Core skimming.** Waterfall over the full SDR span (default 192 kHz,
  configurable); many decoders running at once; decoded text for the
  selected signal.
- **C1. Listening.** Audio of the selected signal, live, through the local
  sound card, the signal picked by a click (owner, 2026-11-28: "put the
  playing selected station into this release"; moved from the next release).
  A clip saved to a file for the user to open does not meet it (owner,
  2026-11-18). Built in the live-display milestone (§3.1, item 2).
- **G. Receiver-audio input** (§3.3). Comes directly after the live display,
  which provides the live-input plumbing it needs, and before callsign
  matching.
- **B. Callsign extraction.** Callsigns pulled from decoded text and
  validated (rules still open, see §6); spot list and band map.
- **D. Telnet spot server.** Spots served in DX-cluster format so local
  logging and contest programs can use them (not an RBN feed). Under the
  order of §3.1 it now comes after callsign matching, as the last milestone
  of the first release. (The letter is unrelated to decoder milestone D,
  §3.1.)

### Next release

- **C2. Tuning.** Click-to-tune via radio control (OmniRig on Windows,
  Hamlib on Linux). (Listening, C1, moved into the first release on
  2026-11-28.)

### Later, optional

- **E.** Recording I/Q to file from inside the app (playback is already in
  the first release).
- **F.** Uploading spots to the Reverse Beacon Network: maybe, later. It may
  instead come through manta (§3.2).
- A headless server build of the engine (enabled by the engine/GUI split).
  Whether KZ4AP builds its own RBN server or contributes to manta is decided
  later (§3.2).
- More radio sources (SoapySDR, sound-card I/Q, others) behind the same
  source interface.

### Not planned

- A browser-based user interface. It was considered and rejected in favor of
  a native app; the engine/GUI split keeps it possible later.

### 3.1 Development order

Milestone 1 (the decoding pipeline and benchmark,
`docs/plans/2026-09-25-milestone-1-decoding-pipeline.md`) is built. After it,
in this order (owner's decision, 2026-09-27):

1. **Decoder robustness**, measured on the benchmark (`docs/backlog.md`):
   the decoder plan and its internal order are in §5.
2. **GUI and live display** (A and C1): live input, waterfall, decoded text
   for the selected signal, and its audio through the sound card.
3. **Receiver-audio input** (G, §3.3), directly after the live display.
4. **Callsign matching** (B, §6). Decoded text is to be displayed well
   before busted-callsign handling is designed.
5. **Telnet spot server** (D), for local logging programs, not the RBN.

RBN upload (F) may follow later; whether it is KZ4AP's own server or a
contribution to manta is decided later (§3.2).

**Decoder milestone D** (owner, 2026-11-24 and 2026-11-27) ends step 1's
open-ended robustness work. When D is met, decoder work continues alongside
app work. Each checkpoint measures it; the current scores are in the
checkpoint records.

- **D1a, skimmer, real recordings:** every real recording CW Skimmer 2.1 has
  replayed. Both programs run with no call list.
  - Confirmed calls, judged by the RBN, are at least CW Skimmer's in total
    and at least 90% of its count on each recording.
  - False calls are judged by evidence, not by RBN confirmation (owner,
    2026-11-28): automatic judges (a second decoder, other stations sending
    the call, the station's own repeats, the FCC license file) calibrated
    against the owner's existing ear copy of sampled clips, their error
    stated with every count; his ear only on clips he offers to copy.
  - A program's **false share** is its false calls divided by its calls,
    pooled over the D1a recordings: 1 − precision. A call is one callsign
    reported on one recording. Calls no judge can rule on are taken both
    ways, and both shares are reported for both programs (owner,
    2026-11-28): counted as false, and left out of both counts; their
    number is stated. Which of the two decides the RBN and individual-user
    parts below is not yet set; both are shown at each checkpoint.
  - **RBN part:** on calls tagged as calling CQ, by the keywords the RBN
    spots on (the set to be documented from the RBN's published rules), our
    false share is at most CW Skimmer's.
  - **Individual-user part:** on all calls the program reports, our false
    share is at most CW Skimmer's, and the confirmed-call rule above holds.
- **D1b, skimmer, generated sets with known truth:** true calls at least CW
  Skimmer's, false calls at most its count.
- **D2, plain text, W1AW at 5 to 35 WPM:** CER at or below CW Skimmer's in
  every speed group and bulletin, with and without spaces.
- **D3, plain text, the owner's ear clips:** on each kind of clip, CER at or
  below that of CW Skimmer and VE3NEA's DeepCW, each decoder given the same
  60 s of lead-in from the source recording.
- **Timebox:** if D is not met by 2026-12-15, the owner reviews it with the
  developer.

**Neural and Hybrid modes (§5.1) come after the first release** (owner,
2026-11-24).

### 3.2 Relationship to manta

manta (github.com/HagaleTechnologies/manta; `docs/research/manta-notes.md`)
is a headless Rust CW skimmer daemon with callsign validation, a DX-cluster
telnet server and an RBN uplink client, but no waterfall or operator view.
The plan (owner's decision, 2026-09-27):

- **Evaluate** manta, and consider integrating parts of it into KZ4AP's
  decoder and into any later RBN server.
- **Later, decide** between building KZ4AP's own RBN server and contributing
  to manta instead, which might serve the same purpose in a more
  collaborative spirit.
- **Owner's idea:** if KZ4AP's decoder outperforms manta's on manta's own
  tests (its real-recording oracle and golden vectors), a merge or a fork
  could produce the RBN tool.

**License facts** (not legal advice). manta is licensed MIT OR Apache-2.0,
at the recipient's option. So:

- KZ4AP (GPL-3.0) may copy or port manta code, keeping its copyright and
  license notices.
- Contributing KZ4AP code upstream to manta would require the owner, as
  copyright holder of his own code, to license that code under MIT or
  Apache-2.0.
- A GPL-3.0 fork of manta is allowed.

### 3.3 Receiver-audio input

A source that takes a ham receiver's audio output into a sound card, so the
decoder can copy whatever the operator is listening to on his own receiver.

- **Signal.** A real-valued signal x(t), sampled at the sound card's rate
  f_a (typically 48 kHz), spanning the receiver's audio passband (typically
  about 300–3000 Hz, depending on the receiver's filter). The engine forms
  the analytic (complex) signal internally, by a Hilbert transform or by
  complex mixing to 0 Hz with low-pass filtering, and treats it as a narrow
  span, so the same detector, channelizer and decoders apply. At a complex
  rate of 48 kHz the FFT-size rule of `docs/signal-processing.md` §2 gives
  N = 2048 and 23.4 Hz bins, and the channel rate stays 1500 samples/s.
- **The receiver shapes what the decoder sees.** Its automatic gain control
  (AGC) changes the gain between and during elements, so key-up and key-down
  levels are not those at the antenna; its filters narrow and color the
  noise, so the noise is not white across the span, and the detector's
  noise floor must be estimated inside the passband, not across the
  otherwise empty bins; and its beat-frequency oscillator (BFO) sets the
  audio tone, so a station's audio frequency is its offset from the dial
  frequency plus the BFO/tone offset (sign set by the sideband). Converting
  to RF frequency needs the dial frequency and sideband.
- **SNR is not comparable.** An SNR measured on receiver audio, after the
  receiver's AGC and filters, is not directly comparable with one measured
  from an SDR I/Q stream, even when both are stated in the same bandwidth
  (e.g. dB SNR in 500 Hz). Reported values must say which input they came
  from.
- **Units.** dBFS on this input is relative to the sound card's full scale,
  which bears no fixed relation to the SDR input's full scale.

## 4. Architecture

```
 SDRplay / I/Q file ──► Source ──► Channelizer ──┬──► Spectrum ──────────────► Waterfall (Qt)
                                                 │
                                                 └──► Signal detector
                                                         │ one channel per CW signal
                                                         ▼
                                                     Decoders
                                         (Classical | Neural | Hybrid)
                                                         │
                                                         ▼
                                                 Callsign search  ◄── callsign data (§6)
                                                         │
                                                         ▼
                                                    Event bus ──► Spot list / band map (Qt)
                                                              ──► Telnet server
                                                              ──► Benchmark scorer
```

The repository has four parts:

| Directory | What it is | Depends on |
|---|---|---|
| `engine/` | C++ library: source, channelizer, signal detector, decoders, callsign search, event bus, telnet server | ONNX Runtime; SDRplay API loaded at runtime only |
| `app/` | Qt desktop app; displays and configures what the engine does | `engine/`, Qt 6 |
| `bench/` | Command-line tool that runs the engine over I/Q recordings and scores the spots against known answers | `engine/` |
| `training/` | Python: synthetic Morse generator, neural-decoder training, export to ONNX | PyTorch; never part of the app build |

The app ships only the exported model file, not the training code.

### 4.1 Data flow inside the engine

1. **Source.** The SDRplay API delivers I/Q sample blocks on its own thread.
   The source copies them into a lock-free ring buffer and returns at once,
   so the driver is never blocked. The file source feeds the same buffer,
   either at real-time pace or as fast as possible (benchmark mode).
2. **Channelizer** (one DSP thread). A sliding FFT over the sample stream
   produces (a) spectrum frames for the waterfall and (b) a narrow baseband
   stream for each tracked signal, by fast convolution.
3. **Signal detector.** Watches the spectrum for CW carriers and maintains a
   list of **tracks** (frequency, SNR, start time). A track is born when a
   signal persists and dies when it goes quiet, with hysteresis. The number
   of tracks is capped (configurable).

   **Amendment (2026-10-19, owner).** When the new Classical decoder
   (§5.2, step 3, amendment of 2026-10-19) runs behind the live detector,
   channels open and close as decided on 2026-10-16 (design notes,
   "Opening and closing channels"): a channel opens on a threshold set from
   a chosen false-channel rate against a local noise floor; the decoder
   confirms it, and closes it once no Morse hypothesis has led for a hold
   time; and every opening replays the last few seconds of the spectrum, so
   that the decoder hears the transmission from its start. Until then the
   detector works as described above.
4. **Decoders** (worker thread pool). Each track's stream goes to the decoder
   for the selected mode. Every decoder returns the same **decode result**:
   text with a probability for each character, element timing, speed, and an
   overall confidence. (No pitch: the track already knows the signal's
   frequency.)
5. **Callsign search.** Keeps a running text buffer per track, extracts
   callsign candidates, scores them against callsign data and message
   patterns, and emits a spot only when the evidence clears a threshold. The
   same call on the same frequency is not re-spotted within a set time.
   Its matching rules are an open design topic (§6).
6. **Event bus.** Publishes three kinds of event: **spectrum frames**,
   **decoded text**, and **spots**, plus **status events** (§7).
   Subscribers are the Qt app (via Qt's cross-thread signals), the telnet
   server, and the benchmark scorer. The engine does not know who is
   listening.

**Determinism requirement.** In benchmark mode, the same recording with the
same settings must always produce the same spots; otherwise score
comparisons are meaningless. Benchmark mode runs threads in a fixed order and
seeds any randomness.

## 5. Decoders

All decoders sit behind one decoder interface and return the decode result
described in §4.1. The user chooses the mode in the app; the first release
has Classical only (§3.1). The evidence behind
this section is in `docs/research/decoder-survey.md` (section "Rank the
candidates by evidence per CPU cycle"); the work items are in
`docs/backlog.md`, section 1.

Symbols and conventions used below:

- T: dit duration, s; T = 1.2/w for a speed of w WPM (PARIS timing), so
  T = 48 ms at 25 WPM and 60 ms at 20 WPM.
- Δf: offset of a station's carrier from its channel's center, Hz.
- B: noise bandwidth of a filter, Hz.
- S₅₀₀: the project's SNR convention, key-on (key-down) carrier power over
  noise power in a 500 Hz bandwidth, dB. Every SNR in this section and in
  benchmark results uses it unless another reference is named.
- CER: character error rate, the Levenshtein edit distance between decoded
  and reference text divided by the reference length (dimensionless).
- Losses of signal power in dB are relative to the same station exactly
  centered in its channel.

### 5.1 Modes (decided)

| Mode | How it works | CPU cost |
|---|---|---|
| **Classical** | Statistical decoding: an explicit-duration (semi-Markov) hidden Markov model (HMM), searched by Viterbi beam search, finds the most probable story of what was sent (text, timing, speed, signal level) given timing statistics and a prior over likely text. One fixed filter per channel (76 Hz noise bandwidth, matched to a 100 WPM dot) feeds an envelope sampled every 2.667 ms; each hypothesis predicts that envelope from the marks it claims and tracks its own signal level (§5.2, step 3, amendments of 2026-10-19 and 2026-10-25). Same family as CW Skimmer's Bayesian decoder and Bell 1977. | Target 2–3 million floating-point operations per channel-second for typical signals. Estimated 10–25 million at the ceiling on the number of hypotheses, which quiet channels at S₅₀₀ 0 dB and below also reach until they close (design notes, topic 5, items 5 and 6). Not yet measured. (Amended 2026-10-19.) |
| **Neural** | A small streaming neural network reads a narrow spectrogram strip for each track and outputs characters directly. It is trained with CTC (connectionist temporal classification), the standard speech-recognition technique for learning to output text from audio without hand-aligned labels. | Highest (estimated 15–20 million multiply-accumulates (MAC) per channel-second; not yet measured) |
| **Hybrid** | A cascade: Classical decodes every track; only results whose confidence falls below a threshold are re-decoded by the neural network. | Between the two, depending on how many tracks are handed over |

**Hybrid depends on trustworthy confidence.** If the Classical decoder is
confidently wrong, the network never sees the signal. The benchmark measures
how well Classical confidence predicts correctness.

The current hard-decision decoder (threshold keying, then element timing;
`docs/signal-processing.md`, section 8) stays in the code as the
**baseline** that every new decoder is measured against.

### 5.2 Development order (decided)

**Amendment (2026-10-30, owner).** The Classical (Bayesian) decoder comes first,
and the neural decoder may follow it. The live app is built alongside the
decoder rather than after it. The bar: at most 40 ms of CPU per channel-second
(100 signals at half of an 8-core desktop's capacity), about 8 ms the goal, and
about as many callsigns copied as CW Skimmer on a real recording. How the decoder
works is no longer specified here: `docs/signal-processing.md` describes it,
and the steps below are history. Since 2026-11-27, decoder milestone D (§3.1)
sets when app work runs alongside the decoder: once D is met.

Inside the decoder-robustness milestone (§3.1, item 1), in this order,
following the survey's ranking. Steps 2 (Neural) and 4 (Hybrids) come after
the first release (§3.1).

1. **Front end: dit-matched filter and soft likelihoods.** A complex filter
   matched to the current dit estimate (B ≈ 1/T, about 21 Hz at 25 WPM)
   runs *before* envelope detection, and the envelope is turned into a
   log-likelihood ratio from Rician (key down) versus Rayleigh (key up)
   densities.
   - **Prerequisite: precise frequency re-centering** of each channel, with
     drift tracking. Correlating a tone offset by Δf against a template of
     duration T scales its amplitude by |sinc(Δf·T)|. Today's FFT-bin
     rounding leaves Δf up to ±11.7 Hz, which through a filter with
     B ≈ 1/T costs up to 5.1 dB of signal power at 25 WPM and 8.8 dB at
     20 WPM. The target is a small fraction of 1/T (for example ±2 Hz, a
     0.2 dB loss at 20 WPM).
   - **Two stages:** the shared FFT channelizer stays fixed and wide enough
     for the fastest code; the narrow filter is a per-station second stage
     at 1500 samples/s (backlog, "Channel filtering, two stages").
   - **Correlated samples:** successive samples of the narrow-filtered
     envelope are strongly correlated, so per-sample likelihoods must be
     scaled down, or decimated to about one sample per 1/B, before a
     sequence decoder sums them.

   The front end is useful on its own, in front of the baseline, and it is
   the input to the Classical HMM (step 3) and the hybrids (step 4).

   **Amendment (2026-09-30, owner).** The single dit-matched filter whose
   length follows the decoder's own speed estimate (built in milestone 2
   part 1) is replaced by a bank of fixed-length matched filters with a
   loop-free speed estimate (a periodicity estimate plus per-branch duration
   fits) and branch selection by self-consistency, with the decoded text's
   log-probability as a tie-breaker; the engine's text output gains
   corrections reaching back up to 20 s. Design:
   `docs/design/2026-09-30-filter-bank-speed-estimator-design.md`.

   **Amendment (2026-10-19, owner).** The new Classical decoder (step 3,
   amendment of 2026-10-19) does not use this front end (the dit-matched
   filter and its likelihoods). It sums the channel's signal coherently over
   blocks of each mark, so its re-centering target is set by the block
   length T, not ±2 Hz: a residual offset Δf costs under 1 dB of signal
   power while Δf·T ≤ 0.26 (over a 100 ms block, 1 Hz costs 0.14 dB and
   2 Hz 0.6 dB; derived). One frequency tracker per channel, using none of
   the decoder's decisions, provides it. It is built and measured with the
   first prototype (review 1, K13; design notes, topic 4, item 8).

   **Amendment (2026-10-25, owner).** The amendment of 2026-10-19 above is
   superseded. The new decoder sums nothing coherently and has no frequency
   tracker of its own: the channelizer follows the detector's frequency for
   the track (the shared FFT's nearest bin, then a fine shift), and the
   decoder reads a fixed 76 Hz filter, which loses 0.5 dB at 15 Hz off and
   1.42 dB at 25 Hz (dB relative to 0 Hz). Chirp beyond about ±25 Hz is a
   known limitation. Design: `docs/design/2026-10-09-new-decoder-design-notes.md`,
   "Detection, amplitude, frequency and the mark's shape", parts 1, 2 and
   10 (plan D16–D17).
2. **Neural: a small streaming CNN+LSTM+CTC network** (a convolutional
   front end, then a long short-term memory recurrent layer, trained with
   CTC) following VE3NEA's DeepCW recipe. DeepCW is MIT-licensed, so the
   project may start from his code, with attribution. The network is
   trained in Python (PyTorch) on the project's own signal generator,
   exported to ONNX, and run in the engine with ONNX Runtime; the app ships
   only the exported model file.
3. **Classical: an explicit-duration (semi-Markov) HMM with beam search,**
   in the style of Bell 1977: Kalman tracking of the key-down amplitude and
   discrete speed states. It starts from Bell 1977's parameters and the
   lessons of manta's `hsmm` decoder (backlog, "Top priority", option 3).

   **Amendment (2026-10-07, owner).** Step 3 starts now, ahead of step 2,
   by following an established algorithm rather than extending the filter
   bank's own back end (`docs/research/2026-10-07-decoder-chain-audit.md`):
   - **First, a faithful port of manta's `hsmm` decoder** (an explicit-
     duration HMM with token passing and a beam), from its Rust code into
     the C++ engine (owner: no Python prototype), keeping manta's MIT/Apache
     copyright and license notice on the ported files (owner's approval,
     2026-10-07). Faithful as Plan A was to the prototype: the port is
     checked against manta's own behavior before anything is changed.
   - **Then measured changes, one at a time,** each with its rule written
     before its run: re-seeding candidates at several speeds after a silence
     and periodically (for speed jumps and new overs); the filter bank's
     matched likelihoods in place of manta's single short filter (each
     candidate reads the branch matched to its own speed); Bell-style Kalman
     tracking of the amplitude per candidate.
   - **The filter-bank decoder is frozen** at its current defaults as the
     reference; the remaining stage-2 tasks of Plan B pause, except the
     frequency tracker (B8) and strong neighbors (B10), which matter for any
     decoder. The comparison uses the jittered development set, by the
     owner's priorities: noise across speeds (A2), speed changes (D2), overs
     and first words (G2, H2), then poor fists and Farnsworth (C2, I2).

   **Amendment (2026-10-07, later, owner): Bell 1977 instead of manta.**
   manta's `hsmm` was studied in its code
   (`docs/research/2026-10-07-manta-hsmm-study.md`) and dropped: in pure
   noise about 195 false characters per minute, phantom characters in
   pauses, whole slow messages lost after a silent lead-in, and no
   per-candidate amplitude or speed jumps at overs. The skeleton is **Bell
   1977** (`docs/research/bell-1977-notes.md`), whose model already carries
   what the owner's priorities need: a Kalman amplitude per candidate whose
   uncertainty grows in gaps and may jump after a pause, and speed changes
   at element boundaries sized to the boundary (up to ±20 WPM after a
   pause).
   - **Stage 1, Bell as published,** in C++, including his input (the
     envelope of a 100 Hz filter sampled every 5 ms, emulated from our
     channel). Faithfulness is checked by unit tests of his formulas and
     tables, and by reproducing his published simulation results under his
     conditions with our generator.
   - **Stage 2, measured modernizations one at a time,** each with its rule
     written before its run: the filter bank's matched likelihoods (each
     candidate reading the branch matched to its speed), the speed range
     extended to the owner's 8–80 WPM and beyond, efficiency (merging
     identical candidates), a text model, Farnsworth gap timing.
   - The rest of the earlier amendment stands: the bank decoder frozen as the
     reference; Plan B paused except B8 and B10; judged on the jittered
     development set by the owner's priorities. The manta port is dropped,
     and with it the license question it raised.

   **Amendment (2026-10-19, owner): a new decoder in Bell's structure.**
   Stage 1 compiled Bell's printed program and ran it under his published
   conditions. It did not reproduce his tables and decoded worse than the
   project's existing decoders, so it was dropped as a benchmark (owner,
   2026-10-09; `docs/plans/2026-10-07-bell-stage-1-results.md`). Stage 2 is
   replaced by a new decoder that keeps Bell's structure (many competing
   hypotheses about what was sent, scored as the signal arrives) and
   redesigns every part against standard practice. The design, with each
   decision and its evidence, is
   `docs/design/2026-10-09-new-decoder-design-notes.md`; it was checked by
   `docs/research/2026-10-14-new-decoder-review-1.md` and
   `docs/research/2026-10-14-standard-practice-check/`. In brief:
   - **Search:** an explicit-duration (semi-Markov) model searched by
     Viterbi beam search, with a minimum beam width that keeps newborn
     hypotheses alive, and a ceiling on the number of hypotheses set by CPU.
   - **Observation:** no filter bank and no speed-matched filter. Each
     hypothesis sums the channel's 2 ms pieces over the marks it claims, in
     blocks shorter than the fading's coherence time, and scores them as a
     carrier of unknown phase in noise. The noise level comes from the
     signal detector's spectrum around the station.
   - **Level:** a Kalman filter per hypothesis. Each newborn starts from a
     prior flat in dB of S₅₀₀.
   - **Timing:** speed on 32 values 10% apart (5.2–100 WPM) and a
     Farnsworth factor on 23 values (1–8.14), each fixed within a
     hypothesis. Changes of speed, factor or station are followed by fresh
     starts, and new overs by births from silence, at rates counted from
     traffic. The fist model is fixed, with its numbers measured on real
     keying.
   - **Text:** the first prototype has no text model. Kinds of words
     (callsigns, fixed tokens, numbers, plain language, a catch-all) are
     then added one at a time, each measured.

   This replaces the Bell-style description above. The Kalman amplitude per
   hypothesis stays. Each candidate reading the filter-bank branch matched
   to its speed goes, and so do speed changes at element boundaries of up
   to ±20 WPM after a pause (review 1, K12). The comparison stands as
   amended on 2026-10-07: the bank decoder frozen as the reference, the
   jittered development set, and the owner's priorities. The one exception
   is the Farnsworth group's signals above a factor of 8, about a fifth of
   I2, which are outside the new decoder's range. Every comparison on I2
   leaves them out on both sides and lists them separately (design notes,
   topic 2, item 3). Building starts once this amendment and the first
   prototype's plan are approved.

   **Amendment (2026-10-25, owner).** Three bullets of the amendment of
   2026-10-19 change:
   - **Observation:** each hypothesis no longer sums the channel's 2 ms
     pieces in blocks as a carrier of unknown phase. The channel passes one
     fixed 76 Hz filter matched to a 100 WPM dot; its envelope, sampled
     every 2.667 ms, is scored against each hypothesis's predicted envelope
     (its claimed marks, smeared by the filter) by the Rician density of a
     carrier in noise, with a systematic term for the model's own mismatch.
     The noise level still comes from the signal detector's spectrum around
     the station.
   - **Level:** the Kalman filter per hypothesis stays; its prediction
     drifts toward the station's long-run amplitude, learned from the
     hypothesis's own samples since its over began, at a fading rate fixed
     at 2 Hz. Each newborn still starts from a prior flat in dB of S₅₀₀.
   - **Timing:** the Farnsworth factor was removed from the first prototype
     on 2026-10-21; the speed grid stands.

   Standard practice for this chain: every working Morse decoder found
   detects noncoherently behind a 30–100 Hz filter and tracks the amplitude
   (`docs/research/2026-10-22-cw-detection-standard-practice.md`). Design
   and evidence: the design notes' section named in step 1's amendment of
   2026-10-25 (plan D15–D17).
4. **Hybrids,** once both 2 and 3 exist.

**Training data** for the neural decoder is generated synthetically in
unlimited quantity: Morse with varied speeds, sloppy "fist" timing, fading
(QSB), noise, and interfering signals.

### 5.3 Reference decoders (decided: benchmark only)

- **morseformer** (sderhy; Apache-2.0 for code and weights) runs in the
  benchmark as a ready-trained neural reference. It is not a shipped mode
  unless that is decided later on benchmark evidence: it costs about
  2.1 GMAC (10⁹ multiply-accumulates) per channel-second, roughly 100–140×
  the Neural mode's estimate, does not stream, and lags the audio by up to 4 s.
- **nn-morse** (pd0wm; MIT) is an optional no-convolution baseline, useful
  only if retrained on the project's generator.

### 5.4 The benchmark decides

**No decoder replaces the baseline unless it beats the baseline on the
benchmark.** What is decided above is the order of work and the three
user-facing modes; how well each performs, and whether any candidate below
ships at all, is left to the benchmark.

- **Synthetic scenarios** (survey, last table; backlog, "Benchmark
  scenarios to add first"): VE3NEA's fading and keying grid, reproduced as
  an external anchor; speed changes; interference; tuning error; strong
  signals (up to S₅₀₀ = 60 dB); stations that stop and pause; tune-up
  carriers; crowded bands; separate scoring of each transmission's first
  word.
- **Real recordings,** scored with manta's oracle method: for each RBN spot
  by a reference skimmer, decode a window of our own I/Q recording at the
  spotted frequency and time, bypassing the detector, and score whether the
  call appears (backlog, "Real-recording scoring: manta's oracle").
- **Metrics:** CER, with each prosign counted as one symbol and word spaces
  scored separately from characters; S₅₀₀ as generated; and CPU time per
  channel-second on a desktop and on the Linux machine (amended
  2026-10-26, owner: a Raspberry Pi is not a target).

**Benchmark candidates, not shipped.** Each would need a change to this
spec to enter the app:

- *Neural emissions into the HMM* (the survey's alternative hybrid): the
  network's per-frame key-on probabilities replace the front end's
  likelihoods as the Classical HMM's emission probabilities.
- *Neural rescorer:* Classical proposes its top readings and the network
  picks or corrects one. Costs nearly as much CPU as Neural, and cannot
  recover a reading Classical never proposed.
- *Conditioned neural decoder:* the network also receives the Classical
  decoder's speed estimate, timings, and candidate text. Costs more than
  Neural alone; its one plausible advantage is long-range timing context
  across a whole transmission.

The rescorer and the conditioned decoder can be proposed only if the
benchmark shows a real gain over Neural alone.

## 6. Callsign matching — open design topic

This step turns decoded text (e.g. `CQ CQ DE K1ABC K1ABC K`) into spots and
is the main defense against busted callsigns. It will be designed together
in a later session. The candidates on the table:

**Callsign references**
- Callsign structure rules (prefix, digit, suffix; `/P`, `/M`, `/QRP`,
  `DL/K1ABC`). No data file needed.
- `cty.dat` from country-files.com: prefix → DXCC entity, zones, continent.
- `MASTER.SCP` from supercheckpartial.com: tens of thousands of calls active
  in contests.
- Calls recently spotted by this skimmer. **Never the Reverse Beacon
  Network** (owner, 2026-10-14): once this skimmer feeds RBN, matching
  against RBN would let our own misread calls confirm themselves.
- National licensing databases (e.g. the FCC's US list); probably later, if
  ever.

**Message patterns**
- CQ indicators: `CQ`, `CQ TEST`, `TEST`, `QRZ`, and in contests a bare
  callsign repeated between contacts.
- Structure: `DE`, end-of-message signals (`K`, `KN`, `BK`, `SK`), `5NN`,
  `TU`.
- Beacons: the NCDXF beacon network, `VVV DE …`, repeated IDs.

**Undecided:** how strictly `MASTER.SCP` is applied (soft prior, hard
filter, or not at all); which other references are used; how the station
calling CQ is told apart from stations answering it; spot types (CQ, DX,
BEACON); and the evidence thresholds for spotting. The rest of the design
depends only on callsign search existing as a step, not on these answers.

## 7. Error handling

The engine never crashes the app. Failures inside the engine become
**status events** on the event bus; the app shows them as a banner and a
status-bar indicator, and the telnet server logs them.

- **SDRplay problems** (service not running, device unplugged, ADC overload):
  overload is reported and acknowledged back to the API as it requires; on
  device loss the engine retries with increasing delay, keeping existing
  spots.
- **Falling behind real time:** on ring-buffer overflow, drop samples and
  **mark the gap** so decoders reset cleanly instead of producing garbage.
  If the backlog persists, shed load: first raise the Hybrid hand-over
  threshold, then drop the weakest tracks. Report overload and CPU use.
  Benchmark mode never drops samples; the file source waits instead.
- **Data files:** a missing or malformed callsign data file produces a
  warning and the engine runs without it, spotting less confidently. A
  missing or incompatible neural model disables Neural and Hybrid; Classical
  still works.
- **Telnet:** each client has a bounded send queue; a client that falls too
  far behind is disconnected rather than stalling the others. Failure to
  bind the port is a status event, not a fatal error.

New failure cases found during the build follow the same pattern.

## 8. Testing

1. **Unit tests** (GoogleTest) for each engine module in isolation, e.g.
   a pure tone lands in the right channelizer bin; a keyed signal creates and
   ends a track; Morse timing rules; telnet spot-line formatting.
2. **Benchmark as the acceptance test.** `bench/` runs the whole engine over
   labeled recordings and reports:
   - **Callsign recall:** share of callsigns present that were spotted.
   - **Busted-spot rate:** share of spots with the wrong callsign (the
     number users care about most).
   - **Character error rate** of decoded text.
   - **Time to spot** after a station starts sending.
   - **Real-time factor and CPU per signal**, for each decoder mode.
   - **Classical confidence calibration** (§5), which the Hybrid mode
     depends on.
3. **Benchmark recordings**, in two tiers:
   - **Synthetic**, graded by difficulty (SNR, speed, fist, fading, crowding,
     interference), each generated with known answers.
   - **Real** recordings from the author's SDRplay, labeled by hand or
     approximately from Reverse Beacon Network spots.
   192 kHz I/Q is about 2.7 GB per hour, so only short clips go in git.
4. **Automated build on GitHub (continuous integration).** GitHub Actions
   starts fresh Windows and Linux machines on every push, builds the
   project, and runs the unit tests and a small benchmark subset. A change
   fails if the busted-spot rate or recall is worse than the stored
   **baseline** (the scores of the last known-good version), or if two runs
   over the same recording produce different spots.
5. **Hardware and interface testing by hand.** The automated build machines
   have no SDRplay, so SDRplay support is loaded at runtime and everything
   else builds and tests without the SDRplay API installed. Live-radio and
   user-interface testing follow a written checklist before each release.
6. **Training pipeline checks** (pytest): the synthetic generator's labels
   match its audio, and an exported ONNX model produces the same outputs in
   C++ as in PyTorch.

## 9. Open questions

1. Callsign-matching rules (§6).
2. *Resolved 2026-11-18:* GPL-3.0-or-later (owner). The linking exception was
   widened the same day from SDR driver libraries to any radio's driver
   library, with no maker named (owner's approved wording:
   `LICENSE-EXCEPTION.md`).
3. The SDRplay API's license terms. *Partly resolved 2026-11-18:* it is not
   distributed with the app (owner); users install it themselves, for
   example with SDRplay's own software. Still open:
   whether it may be installed on the automated build machines (§8.5 assumes
   not).
4. Where the full recording corpus is stored, since it is too large for git.
5. How real recordings get their known answers (hand labeling, RBN spots, or
   both).
6. Whether the Neural decoder can keep up on the CPU with hundreds of tracks
   at once; the benchmark will answer this.
7. Whether KZ4AP builds its own RBN server or contributes to manta, and
   whether a merge or fork follows (§3.2).
8. *Resolved 2026-09-27:* the receiver-audio input (§3.3) comes directly
   after the live display, before callsign matching (§3.1).
