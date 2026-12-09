# What the SDRplay API's sample numbers did on the first radio run, and what a trace would show (sample-count-2)

Working plan, one page.

## The run

The run was the coordinating session's, on the spare RSP1A: 80 m at 192 kHz, 32 min, main 7c3389d, fills on. The report is
`build/livelog/80m_20261209_0527Z_3550kHz-report.txt` (git-ignored).

The rate plan: ADC 3.072 MHz, the API's decimation by 16, zero IF.

- **Samples received.** 369 029 745 = 1 922.03 s, against 1 922.69 s of process wall time. The process starts before the
  stream, so at most 0.66 s was lost.
- **Blocks.** Every block held 63 samples: 369 029 745 = 63 × 5 857 615 exactly. 63 is 1 008 ADC samples over 16; an RSP1A
  USB packet carries 1 008 samples.
- **Steps that did not follow on: 29 of 5 857 614.** That is 22 skips (973 829 samples, 5.07 s, all filled), 6 steps back and
  1 before trust.
- **(a) The start.** The first skip came after block 53, five more after every 26 or 27 blocks (8.5 to 8.9 ms of stream). Each
  was 842 to 867 samples, which is not a whole number of blocks (842 / 63 = 13.4). In all, 5 078 samples (26.4 ms) in the first
  0.06 s of stream.
- **(b) 869 to 898 s.** Five skips of exactly 193 536 samples, which is 3 072 blocks, 1.008 s. Also skips of 63, 126, 189 and
  252 samples (1 to 4 blocks), and 5 steps back among them. A sixth step back came alone at 1 403 s.

## The test that separates the hypotheses

The trace (`--radio-trace FILE`) gives three clocks for every block:

- Q: the performance counter.
- D: the samples delivered, the sum of `num_samples`.
- N: `first_sample_num`.

Over a stretch, a real loss of d samples shows as N − N₀ = 192 000 (Q − Q₀) while D falls d behind both. A numbering artifact
shows the other way: D tracks Q at 192 kHz while N runs ahead and comes back.

## Hypotheses, and what the trace would show under each

1. **A real start-up loss (a).** The API or its USB transfers drop data while streaming starts, and N counts every sample the
   ADC made.
   - Trace: over the first 0.1 s, D falls 5 078 samples (26 ms) behind 192 kHz × Q.
   - Trace: the callbacks bunch, with intervals much shorter or longer than 63 / 192 kHz = 0.33 ms.
   - Trace: the change flags are 0.
2. **Start-up settling counted but not delivered (a).** The decimator's filters, or the gain or frequency first applied,
   discard output while N still counts it.
   - Trace: `fs_changed`, `gr_changed` or `rf_changed` set, or `gain_change` events, at or just before the jumps.
   - Trace: D tracks Q, unless the discarded time is real (then as in 1).
   - Trace: an `update` row from the program (a gain set after start) just before.
3. **N is a slot in the API's ring of 3 072 USB packets (b).** 3 072 × 1 008 ADC samples is 1.008 s. When reader and writer
   disagree about a lap, N jumps by one ring length and later steps back.
   - Trace: each +193 536 is paired with a step back of about the same size within seconds.
   - Trace: N's net advance over the cluster equals D's.
   - Trace: Q is regular, with no stall.
4. **Packets reordered or repeated (b, the 1 to 4 block skips).** These are USB retries or the API's queue.
   - Trace: forward jumps of 63 k paired with steps back of 63 k.
   - Trace, if reordered: each N in the cluster appears exactly once.
   - Trace, if repeated: an N appears twice; D then runs ahead of Q, and the samples repeat (visible in a recording made at the
     same time).
5. **The API re-initializes without the reset flag (b, and the lone step back at 1 403 s).** This could follow an overload
   acknowledgment (our `update overload_ack`), a USB re-sync or a device event.
   - Trace: `event` or `update` rows just before.
   - Trace: N after the step back restarts near 0 or at a round value.
   - Trace: possibly a pause in Q.
6. **A host stall (b).** Our process or the system stops servicing the callback thread for about 1 s. The API drops, or
   buffers and catches up.
   - Trace: a gap in Q of the order of the jump before it, then a burst of callbacks.
   - Trace: D behind Q by the loss if dropped, or even with Q if buffered (then the jump is in N only, as in 3).

## Run

Run the trace for an hour at 192 kHz, about 0.55 GB, alongside `--report` and a recording if the disk allows:

```
kz4ap-skimmer --radio --sdrplay-serial ... --radio-trace FILE --report REPORT
```

`radio_trace_lost_rows` must be 0.

Then compute Q, D and N around every row whose step N − (N_prev + 63) is not 0.

The specification (v3.15, sections 2.10.2 and 3.21) defines none of this. The header gives `firstSampleNum`, `grChanged`,
`rfChanged`, `fsChanged` and `numSamples` only.

## What the trace showed (build/trace-1, 1 800 s, sample-count-3)

- Hypothesis 5 is refuted for the lone step back: it is a 28-bit wrap (268 435 420 + 63 − 2^28 = 27, at 1 398.44 s), with no
  event and no gap in Q.
- (a) recurred: 8 skips (621, then 842 or 843 after every 26 blocks) within the first 192 blocks, with all flags 0. Q cannot
  settle hypotheses 1 and 2: the first transfer has no earlier one to compare with, and burst times jitter by ±16 ms.
- (b) did not recur, so hypotheses 3, 4 and 6 were not tested. D tracked Q at −4.26 ppm all run, with the 60 s median latency
  within ±1.6 ms.
- What was done: the clock check (D against Q) finds losses; N only corroborates, modulo 2^28, with the first 192 blocks passed
  over (docs/decision-log.md, 2026-12-09, sample-count-3).
