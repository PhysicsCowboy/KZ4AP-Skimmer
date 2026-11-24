# Where the project stands, and a milestone for the decoder (2026-11-24)

**Why.** On 2026-11-24 the owner asked me to step back: "look at the entire project, thinking about where we were,
where we've come, and where we still want to go". He also asked for a milestone for the decoder: "or we'll just keep
chasing smaller and smaller incremental gains... at some point I'd like to pursue them in parallel with other
improvements to the app which have nothing to do with decoding accuracy".

**Where we started** (design, 2026-09-25). The project is an open alternative to CW Skimmer. Its order of work after the
first decoding pipeline was: decoder robustness, the live display, receiver-audio input, callsign matching, and a telnet
spot server. The design names three decoder modes: classical, neural and hybrid. GUI work was then put after the
decoder's quality (owner; backlog section 3, 2026-11-19).

**Where we are** (main 34c4ab7, 2026-11-24; the figures come from the sources named):
- **Decoder.** A probabilistic decoder that works sample by sample is the default.
  - The owner's ear clips: 21 errors in 517 characters in batch 1 and 3 in 270 in batch 2. These are the scratch scorer's
    W1AW rules, from decision-log line `bk-text-1`.
  - The auroral clips: no-space CER 0.15 and 0.08 on whole tracks, against DeepCW's 0.40 and 0.34 (backlog, "auroral").
- **Skimmer.** The live app runs on the SDR, with a waterfall, a track list and a call list.
  - The four public 2017 recordings: 200 RBN-confirmed calls against CW Skimmer 2.1's 206. W3OA is still behind, 45
    against 57 (checkpoint 4).
  - The seven spare recordings of 2026-11-17: 159 against 187 at 98efb9f. The calls we lost were mostly joined across
    word spaces (plan `2026-11-18-word-spaces.md`; later branches changed this, not yet measured whole).
- **CPU.** Generated set 3.6 to 3.8 ms per channel-second (Linux, 1 thread). Real recordings about 5 to 12, at the 8 ms
  goal. Live app 7 to 10. The 40 ms requirement is met with room.
- **Not built:** receiver-audio input and the plain decoder's own window; the telnet spot server; the neural and hybrid
  modes (outside neural decoders are benchmarks only).

**Where we drifted.**
1. Callsign matching took two checkpoints and about twenty branches before receiver-audio input, which the order put
   first.
2. Recent branches were mostly chosen from the previous branch's leftovers, not against the measured gap to CW Skimmer
   or the owner's stated priorities.
3. One test statistic was taken as a target: missed stations within 20 Hz of another. A station's keying at 25 WPM
   spreads over about ±1/(48 ms) ≈ ±21 Hz, and CW Skimmer's decoders are about 50 Hz wide (RBN, secondhand). Within about
   20 to 30 Hz no skimmer is known to copy, so that class is not a target.

**Decided.**
- **The plain decoder on receiver audio waits** until the owner is available, about a week (owner, 2026-11-24). It needs his
  hands: the sound card connected to the radio, a proper antenna, and a good portion of the band tuned.
- **Neural and hybrid modes come after the first release** (owner's suggestion, 2026-11-24; to be written into the
  design with the milestone below).
- **CPU is parked at the goal.** Masking the FT8 frequencies is an option for the owner to decide later (backlog).

**Proposed for the owner's approval: decoder milestone D.** It is a change to the goals, so it goes into the design once
approved. When D is met, decoder work goes on in parallel with app work: GUI improvements, the telnet spot server and
receiver audio. It no longer holds them back. Checkpoint 5 measures each item. Any item already met there counts as met.
- **D1, skimmer: CW Skimmer parity.** The recordings are those CW Skimmer has replayed: the four of 2017, the owner's of
  2026-11-04, the spare radio's, and the new hours.
  - RBN-window-confirmed calls in total at least CW Skimmer 2.1's, with no call list for either.
  - No recording below 90% of its count.
  - Unconfirmed calls in total at most 1.1 times its count.
- **D2, plain text: W1AW.** Its published texts give an exact reference: the bulletins at 18 WPM are posted on arrl.org.
  The practice texts come from QST and are not posted, so they count only where a text can be had.
  - On the strong W1AW signals of the spare radio's hours: CER at most 1% at 10 to 25 WPM and at most 3% at 30 to 35 WPM.
- **D3, plain text: the owner's ear.**
  - Pooled CER over all ear clips no worse than at checkpoint 5.
  - Better than the best outside decoder on each kind of difficulty: fist, fading and weak.
- **Timebox.** If D is not met by 2026-12-15, the owner and I review it then, rather than keep chasing it.

**Next, in order.**
1. Checkpoint 5: one scoreboard for D, with CW Skimmer replays of the new hours (the K3 off, as the owner set on
   2026-11-18).
2. Accuracy work picked by the largest gap D shows. The likely candidates are word spaces on real senders, fading, and
   the carrier defect (a station 60 Hz from an 8 dB stronger carrier reads nothing: our noise estimate, not physics).
3. App work in parallel once D is met. Receiver audio when the owner is free.
