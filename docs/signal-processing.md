# Signal Processing Pipeline

How KZ4AP Skimmer turns I/Q samples into Morse text: the stages before the decoders (1–7) and, in full, the segmental
decoder (8e), its live operation (10), the callsign stage (11), listening (12) and the viterbi decoder with the model the
two share (8d); other chains in short summaries. Each value carries its unit and class: **derived**, **measured**,
**heuristic** ("chosen by measurement" where a test set picked among candidates), **placeholder**, **owner** (his
decision) or **sourced** (a named publication).

The **appendix** holds each rule's exact form, derivations, provenance, limitations, the parameters (A.10) and the tests'
definitions (A.11); results are in `docs/plans/`, choices in `docs/decision-log.md`. Updated at checkpoints.
Numbers are for 192 kHz input unless stated.

## 0. Units and symbols

Nothing is calibrated to volts or dBm. Amplitudes are in **FS** (full
scale: the WAV's integers scaled to [−1, 1)), powers in **FS²**, and
absolute levels in **dBFS** (dB relative to 1 FS²; a complex tone of
amplitude 1 FS reads 0 dBFS). A signal-to-noise ratio always names its
noise bandwidth, e.g. "dB SNR in 500 Hz". Log-likelihoods
are in nats (natural logarithms); a *neper* is a natural logarithm of an amplitude ratio. Time constants are in seconds, or
dits where stated.

| Symbol | Meaning | Default |
|---|---|---|
| fs | input rate | 192 000 complex samples/s |
| N | FFT size (number of bins) | 8192 |
| Δf | bin width, fs/N | 23.44 Hz |
| hop | the step between FFTs, N/2 samples | 4096 samples = 21.33 ms |
| r | the rate of one station's channel, fs/128 | 1500 samples/s |
| dit | 1.2 s / WPM (the PARIS convention) | 48 ms at 25 WPM |
| S₅₀₀ | key-down carrier power over the noise power in 500 Hz | |
| N₀ | density of the noise, FS²/Hz: σ² / fs for white noise of σ² FS² per sample | |
| Δ | the envelope sample interval of viterbi and segmental, 4/r | 2.667 ms |
| σ_y² | noise power at their front filter's output, N₀ × 74.50 Hz | FS² |

## Overview

```
I/Q (fs) ─┬─► spectrum analyzer ─┬─► signal detector ─► tracks (frequency, SNR)
          │                      └─► hiss estimator (viterbi, segmental) ─► N₀
          │                                              │ open / close
          │                                              ▼ channels
          ├─► listening ─► audio (12)
          └─► channelizer ─────────────────────► one stream per station, 1500 samples/s
                                                         │
                                                         ▼
                                                decoder per channel ─► text
                                 (segmental in the app; Matched; Envelope; bank; viterbi)
                                                         │
                                                         ▼
                                                callsign stage ─► list of calls
```

Input (1): band or receiver audio; stations become *tracks* (4, 6), each a channel (7) and a decoder (8).

## 1. Input

A stereo WAV, I left, Q right: b-bit integers (b = 16, 24, 32) over
2^(b−1), in [−1, 1) FS, or 32-bit floats. Outside the bench
other rates go exactly to the largest decoder rate below (250 to
192 kHz: × 96/125, flat to ±86 kHz); `--mirror` conjugates a mirrored receiver's samples. Frequencies are offsets (Hz) from the center, a label only (A.1).
Tools: `kz4ap-listen` (A.13), `kz4ap-fading` (A.14).

**Receiver audio** (a one-channel WAV, `--audio`, or live from a sound card; A.1). One channel, resampled to
48 kHz (derived: the decoders' lowest rate), is filtered to its analytic signal, h(t) = w(t)[sinc t + j(1 − cos πt)/(πt)]
(Kaiser): a cos 2πft becomes a e^(j2πft). Frequencies are audio tones (Hz); a
full-scale sine reads 0 dBFS. Stations are sought in **100–3000 Hz** (heuristic); the receiver's filter is learned (8d).
With dial F and pitch p (600 Hz, heuristic), RF = F + (f − p) on the upper sideband;
on the lower, the signal conjugated, F − (f − p). SNRs are receiver-audio values (A.1).

## 2. The FFT size N and bin width Δf

N is the largest power of two that keeps the bins at least 20 Hz wide:
8192 at 192 kHz: Δf = 23.44 Hz, a transform 42.7 ms.
Heuristic: stations tens of Hz apart separate; a keyed signal's energy
falls in one to three bins to about 40 WPM (derived; A.2).

## 3. Hops and 50% overlap

Hops of N/2 samples; each FFT covers the newest two, and the Hann windows (section 4) add to a constant (derived; A.3).

## 4. Spectrum analyzer

Each hop's FFT (section 3) is Hann-windowed; bin k's power, a complex tone of amplitude A on a bin reading A² FS², is

  P[k] = |X[k]|² / (Σw)²  (FS²),

with Σw = N/2 the window's sum. White noise of σ² FS² per sample reads as
the noise in one *equivalent noise bandwidth* (ENBW), 1.5 bins = 35.2 Hz
(derived).

**Impulse blanker** (segmental path): a noise blanker blind to carriers (as SM5BSZ's Linrad) testing across frequency. Bins whose
1 s average stands **6 dB** over their 12 kHz subband's lower quartile, ±2 bins, are dropped; the rest of each subband (16 at
192 kHz) is inverted to |y|², and per channel sample u_s = mean |y|²/ν_s − 1, ν_s the 1 s median of the frames' median |y|²/ln 2
(derived). A pulse: the lower quartile of u_s **≥ 1**, the upper **≤ 4×** it (flat; clicks fall as 1/f²); u, their median, is its
power re the noise (0 past **0.2 s** of a run). Segmental adds P = N₀B Σ_d G²[d] u(n − d) (G² the filters' |g|², derived) to
σ² where P ≥ σ². Heuristics by measurement (A.4).

## 5. What "SNR" means here

**S₅₀₀** is the key-down carrier power over the noise power in 500 Hz, CW
Skimmer's and the Reverse Beacon Network's convention. A bin's noise bandwidth B is one ENBW, 35.2 Hz
(8.79 Hz on the detector's fine bins), so a carrier reads
**11.5 dB** (17.6 dB) higher as an SNR per bin than as S₅₀₀ (derived, white
noise; a keyed signal less, A.5). Spots (A.16): 10 log₁₀(10^(L/10) − 1) + 10 log₁₀(B/500 Hz) + 4.05 dB (measured), L the bin's SNR (A.5).

## 6. Signal detector

The segmental path's (the app's) detector; the
other decoders keep their own (A.6). Values heuristic unless marked.

**DC blocker.** Each sample less a one-pole average of the samples, τ = 10 s:
a notch at 0 Hz, −3 dB re the passband at ±0.016 Hz (derived), which the
channels read too. From the 64th exact zero (0 + 0j) in a row, a sample passes as 0
and leaves the average: filler, such as a radio's for skipped samples (section 10).
Shorter runs and isolated zeros, common in 16-bit recordings, are signal.

**Its own spectrum.** The detector reads a spectrum four times finer than
the band's (section 4): Hann-windowed FFTs of 4N points, bins of
**Δf_d = 5.86 Hz**, a window of 170.7 ms, a frame every 85.3 ms.

**Averaging and floor.** Each bin's power has a one-pole
average, **τ = 1 s**, in linear power. The floor is the median of all
averaged bins, every second frame; receiver audio: max(L(k), ½S(k)) per bin (8d), ÷4.

**Finding a station.** A bin is a candidate when its average stands
**7 dB** above the floor (dB SNR per fine bin), is the highest within
±12 Hz (the main lobe's half width), and passes three tests (prominence
chosen by measurement):
- *prominence:* where a higher bin lies within ±150 Hz, the lowest bin
  between them is 6 dB below the candidate;
- *keying sidebands:* a keyed carrier's spectrum is symmetric about it
  (derived): a peak whose mirror about a bin 10 dB above it, within
  ±150 Hz, stands within 3 dB as high is a sideband;
- *local floor:* 7 dB above the lower quartile of the bins within ±1 kHz,
  which a wide signal's peaks are not.

It must be a candidate in every frame, moving at most 6 Hz a frame, for
**0.5 s** before a track is born; nothing is detected in the first second.
A peak within **D = 30 Hz** of a track belongs to it. Its frequency: a
parabola through the peak bin and its neighbors (dB).

**Following a station.** Each frame a track moves to the strongest
qualifying peak within 12 Hz, or stays. It does not move to a peak within D of an older track; of two that
close the younger dies. So a station 30 Hz or more from another has its
own channel, and an answering station closer shares one. A track stays
active while its level, the highest bin within ±6 Hz, is at most 3 dB
below the threshold, and dies after **10 s** inactive. At most **400**
tracks; a stronger newcomer replaces the weakest. Receiver audio: a peak within D **6 dB** over the track's level takes it
(turnover; heuristic). A variant, off: no track within
30 Hz × 10^((ΔL − 12 dB)/20) of one ΔL dB stronger (A.6).

**Copies of a neighbor.** A channel ±150 Hz wide prints a strong neighbor's
text when its own station is silent: a second row of one station. Once a second each track
W is compared with each older, proven track S within 150 Hz and **15 dB**
or more above it at the detector. e is a decoder's mean envelope power at
its leading filter per 21.33 ms block (FS²), x the last **6 s** of it less
its 0.5 s moving mean: ρ = Σx_W x_S / √(Σx_W² Σx_S²), β = Σx_W x_S / Σx_S².
W is S's copy, retired with its place open, when ρ ≥ **0.5**,
β ≤ 1 and W's own power (ē_W − E)/E, E = β ē_S + σ_W² (leak and hiss), is
at most **0.25** (chosen by measurement; the forms derived, A.6).

**A neighbor's text.** A track not a copy still prints a neighbor's over
between its own (a caller's, its runner's exchange). Each symbol of W's but a word
space is compared with each track S within 150 Hz, over its span and **0.5 s**
either side, x, ρ, β, own as above: it is S's (`heard_from`) when ρ ≥ 0.5,
Σx_S² > Σx_W² (S hears it louder; of several, the loudest) and own ≤ **0.5** (chosen
by measurement; 0.5 s, ρ heuristics). A stretch of such symbols leaves W's row
only where S's row holds it whole within 25 ms (section 10).

**Oracle mode** (benchmark) skips the detector: a channel at each labeled frequency (A.6).

## 7. Channelizer: one stream per station

For each track the channelizer shifts the station to 0 Hz, low-pass filters and keeps one
sample in 128 (in effect: below): its decoder's stream, **r = 1500 samples/s**.

- **Center.** The track's birth frequency rounded to a bin (±11.7 Hz), fixed
  and no replay, for Envelope, Matched and the bank.
- **Filter.** A linear-phase low-pass of 4097 taps (21.3 ms; the longest
  the shared FFT allows, derived), cut off at **±150 Hz** (−6 dB relative to
  the passband; heuristic, sized for keying up to about 60 WPM). Noise bandwidth 252 Hz,
  delay 10.7 ms.
- **Computation.** One FFT per hop serves all channels (overlap-save, A.7).

**Following the detector (viterbi and segmental only).** The channel follows f_det, the detector's frequency for the track
(oracle: the label's), so its station sits near 0 Hz (owner): each 32-sample block, cut at bin f_bin, is mixed by a
phase-continuous oscillator at −(f_det − f_bin), f_det held over the block; when f_det is over half a bin (11.72 Hz) from f_bin,
the channel moves to the nearest bin from the next block on, the phase kept continuous (derived). A 1 Hz/s drift is followed
about 1.0 Hz behind (A.7).

## 8. The decoders

The bench's `--decoder NAME` picks one: **Matched** its default (owner), segmental the app's. *Envelope*, the
baseline, keys a smoothed magnitude against thresholds; it and Matched share a back end that reads key times into
characters by dits (A.8).

## 8b. Matched decoder (the bench's default)

Re-centered ±12 Hz; a moving average 0.8 dit long, a Rician log-likelihood, keyed at ±1 nat (heuristics); the shared back end (A.8b).

## 8c. Bank decoder (selectable; frozen as the reference)

32 moving averages, each a *branch* keying its own text; the best published (A.8c).

## 8d. The story model and the viterbi decoder (selectable)

**One model, two decoders.** `viterbi` (`FrontEnd::Viterbi`) and
`segmental` (section 8e) share a channel, a
filter, a generative model of Morse and a score per sample. They differ at
the carrier's amplitude, which sets their cost. A *mark* is key-down, a *gap*
key-up, an *element* either; an *over* is one continuous transmission; a
*story* is one account of the channel since it opened: silence, or an over
at a speed, at a node of the Morse tree, with its own text.

**N₀, the hiss.** Each bin's power is averaged as the detector does (one-pole,
1 s; heuristic). Of the 171 bins within ±1 992 Hz of the channel the 43rd
smallest, the 25th percentile (placeholders), is divided by its bias on noise,
β (0.288 after one frame, 0.927 in steady state; derived), and by one bin's
ENBW, 35.16 Hz (derived). A frame of exact zeros is not counted. The engine
gives N₀ before each channel block; while N₀ = 0 samples are skipped.

*Receiver audio:* per bin, S(k) tracks the **10%** quantile over time of
the frame power p, ln S += η(q − [p < S]), τ **10 s** (Stahl 2000), held through silence, restarted on a shape change; L(k) = S̃(k) · median over R(k) of a(j)/S(j) ÷ β₅₀,
S̃ S's median over ±2 bins, a the 1 s average (N₀'s 64 ms), R(k) the bins within ±500 Hz and ±10 dB of S̃(k), β₅₀ derived; N₀ = L/ENBW
(heuristics; A.8d).

**Front filter and envelope samples.** The followed channel stream (section 7)
passes a 25-tap filter, y[n] = Σ h[i−12] x[n−i], matched to a 100 WPM dot:
12 ms with raised-cosine edges of 2.5 ms 10–90% rise, 4.235 ms long (owner;
taps derived), unity gain at 0 Hz, delay 8.000 ms. Every 4th channel sample
gives e_k = |y| (FS), one per Δ = 2.667 ms (owner). On noise, σ_y² = N₀ ×
74.50 Hz, and neighboring samples correlate at ρ₁…₅ = 0.878, 0.626, 0.367,
0.138, 0.014 (derived from the taps).

**The template.** A story claims each edge at the first sample at or after it.
After a key-down claimed at sample i, sample i + j holds s_j of the amplitude:
under 8.3 × 10⁻⁴ through j = 4, then 0.051, 0.213, 0.433, 0.659, 0.866, 0.983
(j = 5 … 10), 1.0023 at j = 11, exactly 1 from j = 16 (derived from both
filters, averaged over where the edge falls within Δ). A key-up gives 1 − s_j.
v_j is the mean-square spread about s_j over that position and over transmitter
rise times uniform on 0.8–4.7 ms (ARRL Lab's range; owner; derived).

**A sample's score.** A carrier of amplitude a under template s explains e
against noise alone by the Rician log-likelihood ratio (standard):

  Λ(a; e, s) = z²(1 − 1/v) − r²/v − ln v + ln I₀(2rz/v)  (nats),
  z = e/σ_y, r = |s|a/σ_y, v = V/σ_y², V = σ_y² + a²(f²s² + v_j).

f, the *systematic floor*, is a relative amplitude error for what the model
omits (chirp, ripple, flutter), added in quadrature to the noise (heuristic).
Correlated noise is counted once by tempering the evidence with w = 1/(1 +
2Σρ_m) = 0.1987 (derived); the prior is not tempered. A sample with s = 0
scores 0 nats, whatever it holds.

**The prior.** A story's ln P adds, in nats:

- *Silence:* ln(1 − P) per sample and ln P = −8.92 at a birth, P = 0.05 s⁻¹ ×
  Δ = 1.333 × 10⁻⁴ (placeholder).
- *Speed:* dots T_s = 12 ms × 1.1^s, s = 0 … 31, 100 to 5.2 WPM (owner), each
  taken at ln(1/32) = −3.466 at an over's first mark's end. Viterbi's spacing is
  standard (owner); segmental adds weights and stretches (8e).
- *Lengths:* log-normal about 1, 3, 1, 3 and 7 dots (dot, dash, element gap,
  letter gap, word gap), σ = 0.3 in ln(length), rounded to whole samples
  (placeholders, ITU ratios). An element that continues pays ln S(τ), the log of
  surviving τ samples; one that ends pays ln P(τ).
- *Text:* a path in the tree of 62 symbols. A symbol costs ln(1/p): ln 62 =
  4.127 at its start, ln p + ln 62 at its end. p is its share of VE3NEA's on-air
  counts, floored at 0.002 before normalizing (the table sourced; the floor
  heuristic; `symbol_prior_on_air` off gives 1/62).
- *After a symbol:* letter gap 0.396, word gap 1.161, over's end 4.296, from
  1/3.06 that a letter ends its word (VE3NEA) and 1/24 that a word ends its over
  (development set; placeholders).
- *Rescue:* at a letter's start the sender may take a new speed, with
  probability ε = 10⁻³ (−6.908; placeholder); the text goes on.

The search is MAP over stories; viterbi publishes when the channel ends.

**Viterbi's amplitude and search.** Each story holds its own Gaussian amplitude, scored by
quadrature per sample; segmental removes that cost. Appendix: A.8d.

## 8e. Segmental decoder (the app's default)

**The idea.** All stories on a channel share one belief over the level, so a
sample's evidence no longer depends on the story, and a story is touched only
to offer its ends. For a sample of a claimed mark or edge,

  score_k(story) = ln Σ_l P̂_t(k)(l) exp(wΛ(a_l; e_k, s_k(story))),

0 for key-up; P̂ is a belief per frame t, not per story. Prior and Λ are section
8d's, with f = 0.1 (chosen by measurement). `--decoder segmental`.

**Two streams.** A channel runs stages 1 to 6 at *filter scales* m = 1, 3
(heuristic by measurement), one *stream* each; no story crosses between streams,
and stage 7 chooses whose text goes out (why: A.8e). Scale m multiplies by m
the filter's dot, Δ and the fastest dot; the slowest stays within a step:

| m | Filter dot | Taps | σ_y²/N₀ | Δ | Speeds |
|---|---|---|---|---|---|
| 1 | 12 ms | 25 | 74.50 Hz | 2.667 ms | 32, to 100 WPM |
| 3 | 36 ms | 67 | 26.0 Hz | 8 ms | 20, to 33 WPM |

Taps and bandwidths derived; m = 2 selectable; edges at m = 3 E = T/4 = 9 ms (heuristic). Below, m = 1's values; others: A.8e.

**Stage 1: channel, filter, samples.** As section 8d.

**Stage 2: the channel's floor.** A key-up sample scores 0 at whatever noise it is told; told 4.8 dB or more below the channel's
real floor, a story earns by bridging gaps (measured). So, per sample,

  σ² = max(N₀ B, 10^(0.3) L, Q₀.₁₀(e²) / 0.10536 × 10^(−0.3)) (FS²), B = 74.50 Hz,

Q₀.₁₀ the 10th percentile of every 4th sample's e² (10.67 ms, ρ₄ = 0.14) over the
last 5 s, retaken every 96 ms, first used 1.056 s in. On noise e² is exponential,
so 0.10536 = −ln 0.9 is derived; the −3 dB margin (re the floor as estimated),
quantile, window, stride, refresh and start are heuristics. A pulse adds its power P where P ≥ σ² (section 4).

*A neighbor's leak* in the wanted station's gaps would score as keying, so σ² is also at least +3 dB re

  L = Σ_k (P_k / 1.5) |H_ch(kΔf)|² |H_f(kΔf)|² (FS²),

its peak over 0.2 s (9 blocks), per stream; P_k the spectrum's bins |k| = 3 to 14 (70.3 to
328.1 Hz), each live block, not in a replay. 1.5 (a tone over its Hann bins) and the responses are
derived; +3 dB re the leak and 0.2 s by measurement; 60 Hz, 320 Hz heuristics. A strong station's own keying, spread by the
analyzer, reads as such a leak (noise only, stage 3); a variant subtracts it (A.8e).

*The channel's tail.* Incoherent scattered power follows a mark's fall. From runs with median M ≥ +20 dB re F (memory 200 runs),
the tail m samples after a fall is g_m min(M̄, 4a²), g_m = Σ(e² − F)/ΣM, M̄ the runs' M over 20 runs, 4a² 6 dB above the belief's
level; on if its mean at m = 11 is ≥ −15 dB re the mark, from the 33rd run (heuristics; A.8e, A.10). A variant, off: g_m a².

**Stage 3: the level filter.** A hidden Markov model over key (up, down) × level:

- *Grid:* −6 to +84 dB S₅₀₀ re the floor F = max(N₀B, channel floor), 1.5 dB steps, 61 levels
  (heuristic), a_l²/F = S₅₀₀ × 500 Hz / 74.50 Hz (derived). A leak floor above F is noise only: σ² is
  taken at F × 10^(0.15d), d whole steps (nearest, at most 40), level l scored as l − d, and below −6 dB
  S₅₀₀ re σ² as −6 (heuristic).
- *Key:* flips with 30 s⁻¹ × Δ = 0.08 per sample (chosen by measurement), with no timing.
- *Level:* constant over a frame of 8 samples, 21.33 ms (heuristic). Between
  frames ln a walks, in the *fading* regime with variance 4.8² nepers²/s × 21.33 ms = (0.70 nepers)²
  (chosen by measurement), as 25 passes of (p, 1 − 2p, p), p = 0.3296, ends reflecting, in the *steady* regime at 0.3
  nepers/√s (one pass, p = 0.0322); and jumps anywhere with probability 0.05 s⁻¹ ×
  21.33 ms = 1.07 × 10⁻³ (heuristic). A variant, off, widens the fading walk with the level (A.8e).
- *Regime:* part of the state, changing at 1 s⁻¹ either way, (1 − e^(−2 × 1 s⁻¹ × 21.33 ms))/2 =
  0.0209 a frame (derived), starting even; rate, walk: heuristics by measurement (A.8e).
  A variant, off: the judge reads fading-only evidence.
- *Emission:* key-up 1; key-down exp(x_k(l)), x_k(l) = wΛ(a_l; e_k, 1), with f′² =
  f² + (0.1727 nepers)²/12, f′ = 0.1117: the second term is the grid's own variance
  (derived).
- *Belief:* the forward message runs every sample; the backward message, from flat,
  over the last 16 frames every 8. P̂_t(l) ∝ Σ_r (forward into frame t)_r × (backward
  into t's end)_r, key summed out of each: extrinsic of the frame's own 8 samples. Commit lag 170.7 to 338.7 ms.
- *Walk set by the Doppler spread:* f_D = 2σ_D from the noise-corrected correlation of the widest stream's complex y inside marks,
  |ρ(21.33 ms)| = exp(−2π²σ_D²τ²) (Gaussian spectrum; derived; memory 100 runs). From 3 Hz (back under 2.5 Hz), on runs at +10 dB
  S₅₀₀ or more past two checks against a neighbor's beat, the fading regime walks 1.4 f_D nepers/√s (4.8 to 20) over 10.67 ms frames
  (8 ms at m = 3; 21.33 ms with a tail); heuristics by measurement (A.8e). A variant, off, holds 21.33 ms until the tail is decided.

**Stage 4: evidence and running sums.** Each committed sample yields L1_k =
ln Σ_l P̂(l) exp(x_k(l)), over levels with P̂ ≥ 10⁻⁴ (heuristic), and, for the
template's values m = 5 … 10, R_k[m] and F_k[m]: the same with s_m and with
1 − s_m, and v_m, over at most 8 groups of levels (heuristic). Then C[m] =
Σ_(k<m) L1_k, rise(i) = Σ_m R_(i+m)[m], fall(j) = Σ_m F_(j+m)[m], and a mark from i
to j scores

  rise(i) + C[j+5] − C[i+11] + fall(j) (nats).

The template is taken as 0 below m = 5 and 1 from m = 11 (derived approximation; A.8e). It holds for elements of at least 6 samples (16 ms,
a dot at 75 WPM), whose windows do not overlap. With a tail, ρ_q = g_(11+q) min(M̄, 4a²)/σ²: the fall's window takes noise σ²(1 + ρ₀) in whole grid steps (an approximation), and each sample yields, for a fall claimed at k − 11 − q, T_k[q] = w(z²ρ_q/(1 + ρ_q) − ln(1 + ρ_q)): noise
plus a zero-mean Gaussian of the tail's power (derived).

**Stage 5: the search.** Boundary j is searched once evidence through j + 16
exists. An open element holds a *base*:

- A mark at speed s from node n, started at i: base = (score at i) + rise(i) −
  C[i+11]. At j it offers to end as dot and dash, into a gap at the child node:
  base + C[j+5] + fall(j) + ln P_label(s, j − i).
- A gap: base = the score at its start. It offers an element gap (a mark at the
  same node), a letter gap and a word gap (a mark at the root, paying the
  letter's end, the next one's start and the gap's cost). With a tail of n positions a gap from i to j adds Σ T[q], q < min(n,
  j − i − 6), before the next rise's window; its reach likewise.
- Offers merge by (j, speed, node, kind), the best kept (exact: the next element depends on nothing else).
- Lengths end within e^(±4σ) of the median (heuristic).
- *Fist:* `s` is (speed, weight w, precision, stretch g), from the over's first mark. A mark lasts wT_s longer, the gap after it wT_s
  shorter (a keyer's weight): w = 0, 0.2, 0.4 dots, ln 0.99 for 0, else −5.3 nats, w ≠ 0 at g = 1 only. At w = 0 a *precise* twin
  (every g, ln 0.5 each) gives marks and element gaps σ = 0.1 (tail 0.1 at 0.3), none once a channel tail shows. Letter and word
  gaps' medians 3gT_s, 7gT_s (Farnsworth; ARRL's rule): g = 1.61ⁿ, n ≤ 6, gT_s ≤ 0.7 s, ln 0.998 for g = 1, else −8.0 nats.
  A letter or word gap may move a stretched story's g a step (−5.0 nats) where that explains it 1+ nat better: spacing
  changed mid-over (W1AW). Variants: medians moved, all stretches weighted, letter gaps unweighted, changes from g = 1.
  Heuristics by measurement (A.8e).

*Short elements.* Below 6 samples two edges overlap. The whole element is then scored with its pair's template, s_m − s_(m−L)
(a gap: 1 minus that), variance v_m + v_(m−L) − 2c[m][m−L] (derived), only when a story can end one.

*Pruning.* Stories are compared on their reach through H = j + 16. To its base
and its survival so far, a gap adds max(0, max_d [rise(j+d) + C[H+1] − C[j+d+11]])
and a mark max(C[H+1], max_d [C[j+d+5] + fall(j+d)]), d from max(1, 6 − age) to 6.
Beam 15 nats; ceiling 1 500 elements (a variant, off: lower on unproven tracks), a stretched fist's ranked +4 nats; no element opens in a state
(kind, fist, node) where one opened within T_s/8 stands as high. All heuristics by measurement (A.8e).

**Stage 6: over's tail, births, rescue.** An over's end at j costs the letter's
end and 4.296 nats and reaches the no-signal story at j + 6 (j + n + 6, n the fall's tail positions, adding all n), paying ln(1 − P)
a sample, so that a birth's rise window cannot overlap the fall's or the tail's. A birth opens a mark of
open speed; its end offers every speed at ln(1/32). A rescue opens the same from
the best story starting a letter there, at ln ε for ln(1 − ε), text kept. If nothing stands, the no-signal story restarts at the best score and text.

**Stage 7: text.** Every 0.25 s the best story's last 64 symbols are
compared with what went out (heuristics): new symbols, or a correction; an open letter
waits. At the channel's end, the whole text. Probability 1 per character (a
placeholder; a variant, off, keeps the merges' runners-up's margins: A.8e).

*Speed*: the median speed of the last 16 letters (A.9b).

*Error sign* (slow dits): 5–16 E's in one word, gaps and marks even, mean gap 1.5–4, mean mark 0.5–2.5 sender's dots, go out as
`<HH>` once followed (heuristics; variant: from 4; A.8e).

*Word spaces*, decided again for the text shown (the call stage, spots and judge read the search's): x = ln(gap/T) between
letters, T the median own dot of the 16 letters around. On the last 64 boundaries EM fits letter and word classes
(μ_W − μ_L ~ N(ln 7/3, 0.3²), σ 0.25 at 4 pseudo-gaps in 0.1–0.5); a dynamic program maximizes
Σ_spaces Δμ(2x − μ_L − μ_W)/(2σ²) + 0.5 Σ ln P(symbol | 4 before), P an order-5 character model of on-air text. Over ends stay
spaces; under 12 boundaries the search's go out; each update decides from 12 letters back (heuristics by measurement;
`word_space_mode` 0 off; variants off: bonuses for the search's spaces, guards near digits and calls; A.8e).

*Which stream.* The largest S − F since 1.5 s leads (S its best story's score, F a free on-off key's at 5 switches/s); a narrower one needs half the widest's symbols or 100 nats, and 120 nats more; from 10 s one ineligible or 30 nats behind is dropped (heuristics; A.8e).

Scores are MAP, not probabilities (A.8e, "What a score is").

## 9. Timing and latency

| Stage | Delay |
|---|---|
| Processing block (hop) | 21.33 ms |
| Detection | nothing in the first 1 s; then about 0.5–1.5 s for a new station |
| Channel filter | 10.7 ms |
| Viterbi | the whole text when the channel ends; front filter 8.000 ms |
| Segmental | text every 0.25 s, corrected as it firms up; evidence lag ≤ 0.387 s (m = 1), 0.46 s (m = 3); final error rate about 0.75 s behind (measured, m = 1; A.8e) |
| Track removal | about 6–7 s for the average to decay (S₅₀₀ = 20 dB), plus the 10 s timeout |

Other decoders: A.9.

## 10. Live operation

The app runs segmental on the detector's path (others keep theirs). Values heuristic unless marked; A.9b.

**Pipeline.** A source fills a ring of ≥ 4 s, emptied at once on overflow. One thread runs spectrum, detector and
blocks; `worker_threads` run the channels, the output independent of their number (A.9b).

**Radio losses:** samples delivered against the performance counter; reported about 60 s late, over 16 ms (6 ms where
the radio's numbers agree); not filled (A.9b).

**Replay.** A new channel's decoder first reads the last 2 s of blocks (94), then goes live; at most 100 replays
start per second of stream, none under a track budget (A.9b).

**Judge,** each second of stream, on each filter scale's evidence over W = 12 s: best story's score S, a free
key's F (two-state chain, 5 switches/s):
R = (ΔS − max(0, ΔF)) / W (nats/s), E = ΔS / W, on the scale of largest R (heuristic; A.9b). Text sums ln(q/p) against the on-air prior p,
floored at −12 nats: *tiny* (q fitted to real junk) and *garbage* (q = 1/62); *proven*: tiny has
reached −6 nats and garbage never +6. Rules in order: from 4 s, R < 3 nats/s and tiny ≥ +8 nats or
garbage ≥ +6 nats: retire; from 12 s, R < −8 nats/s and (unproven, or E ≥ 1 000 nats/s with −R > 0.1%
of E): retire; unproven with R < 3 nats/s: retire if under 5 nats/s over 8 s, or at 14 s; proven: under
1 nat/s over 30 s retires, its place left open (A.9b). A copy (section 6) retires first, its place left open.

**Holds.** A place retired by the first three rules (±D) closes 8 s, doubling to 120 s on repeats; 4 retirements within
750 Hz in 60 s close ±750 Hz from 30 s; a first retirement leaves it open (A.9b).

**List.** A row is listed once proven; a new track within 30 Hz of a row ended under 60 s ago
continues it. Rows keep about 4 000 symbols (`--decoded` all), less a listed neighbor's copies (section 6; A.9b).

**Overload.** Over 1 s behind, the tracks with least evidence close, ¾ (at least 8) staying; a radio silent 5 s is
flagged (A.9b).

## 11. Callsign stage

`CallSearch` reads any decoder's text; values heuristic unless marked (A.12, A.10).

**Words.** Each second, text 10 s old (rereads 200 s back). Words end at a space, prosign, BK or punctuation;
neighbors' symbols count; `$` also V U (0.5).

**Readings.** Form (RR 19.68; sourced): an allocated prefix of 1–2 characters (3DA0: 3), a digit, 1–4 letters (US: 1–3),
or a letter-digit prefix and letters (C6AGU). 1 point: a word alone or glued to a keyword or itself; 0.75: short words
joined, the longest (but for added K, R), not periodic; 0.5: a stray E, T, I before, E, T, K after, or an X before (TU run
on); beside a longer copy, as it. A Viterbi cuts unsplit words: a call needs a repeat, DE before, or DE after and K; a last E, I, K unplaced: both
(0.5).

**Role.** Before DE or 5NN: *named*. After DE, CQ (and an event word), TEST, or before K: *signed*. Else *bare*.

**Evidence.** Readings overlapping within 300 Hz are one; points add band-wide over 30 min, a transmission once, none
where a variant holds it. Reported at S points, a named word too; listed, 1 framed (signed, named), else 2.
ETISHANMU5: S whole words (listed 2). Unlisted, bare (signed), ≥ S: 1x1 3 (2); cut number 5 (2); four letters after the digit, lone
prefix digit, two digits (W100AW), 5NN word (DJ5NN), dit run (E5E) 4 (3; variant: list only), whole or glued only (dit
runs, tiny pieces: whole only); keyword+5NN (UR5NN) signed. Half toward the
bars within 10 Hz (measured) and 120 s of a reported container (DL3I; WB4HR at an end), unless
reported signed. Listed calls skip bars. Unlisted under 12.5 nats as noise text (Σ(e ln 2 + 1.41) over
elements e: E5E 9.08; in-sample), and dit runs: one place, never pooled.

**Variants.** A call one edit from, prefix or extension of a better-supported call within 150 Hz is held; two
edits (4+ characters; K1T, K1BX) need over twice the points. A call plus a tail (not only K or R; E, T, I inside its word, at 1.5:1), or
whose Morse elements hold the call's cut inside a letter (W5E in W5WMQ; measured), holds it
on its carrier, read there as often as it alone (derived, q = s; variant pairs: own ratio too), 1.5 points (heuristic); ties: the earlier
(within 1 s the later). Listed calls weigh triple; five forms hold nothing
unreported. A word joined to the next (K4VR T) counts for the longer given 1.5 points besides (variants: always, neither). Variants: `$` also S X; a
call one Morse element from one read 15 times as often at 8 places held band-wide (A.12).

**Final reports** (owner). Nothing reported leaves; a beaten call stays, marked lost. A passing call is held, reported
if it passes again, the longer of 2 × its reading's length if under S points at its place (its next copy) and 20 s if a longer call one
reading stronger on its carrier would hold it (heuristics, measured).

**Strictness** S, 1.5–5 points (default 3: owner, 2026-12-05): general bars S, unlisted ≥ S, listed ≤ S.

**List.** A row per base call, where last signed, else bare, else named; *signed*, *CQ*, *DE* if a reading was so (CQ or
TEST ≤ 10 word spaces before, no call just before; DE before). Its reading spans show as one word.

## 12. Listening

Listen plays the followed signal (A.15; heuristics unless marked).
**Chain:** mix f + C − p to 0 Hz; decimate to 6 kHz; A.13's filter, **B = 200 Hz** (≤ 2.5p); AGC;
interpolate to the device's rate; v Re(z e^(j2πCt)), **p = 600 Hz**, C = max(p, 0.7B) (derived: no fold), v −10 dB re the AGC's
level. **AGC:** the peak of |z| (τ 1 ms, look-ahead 5 ms, hang 0.5 s, then −17.4 dB/s) sets the gain to 0.5 FS, capped to put
noise 20 dB under it. Clipped at 0.9 FS. **Latency** 133 ms (file); **CPU** 4.9 ms per s of stream. The plain decoder plays
**receiver audio** as recorded, and **Back 10 s** rereads (A.15).

# A. Appendix: derivations, provenance, limitations, parameters, definitions

Reference material, organized by the body's sections. Under each section:
**derivations** (the arguments that justify a value or a form, complete),
**provenance** (for each measured or heuristic value: what set it, under
which conditions, where its results are, and when it stays valid), and
**limitations** (known limitations and defects as stated, not fixed).
A.10 is the full parameter table, A.11 the definitions used in tests and
the benchmark. Results, measurement narratives, port checks and test
evidence are in the results records named at the top of this document
("2a record", "stage-1 record", "Plan A record", "Plan B record" below);
passages moved there from this document on 2026-10-05 are in each record's
section titled "Moved from signal-processing.md, 2026-10-05".

## A.0 Units and symbols

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

Nothing is calibrated to volts or dBm. Linear amplitude is in **FS** (full
scale: the WAV's b-bit integers divided by 2^(b−1)), power in **FS²**,
absolute levels in **dBFS** (dB relative to 1 FS²; a complex tone of
amplitude 1 FS reads 0 dBFS). An SNR always names its noise bandwidth (dB
SNR in 500 Hz; dB SNR per bin = in 35.2 Hz). A dB value that is neither
names its reference ("relative to the passband"). Log-likelihoods are in
nats. Time constants are in s, or in dits where the text says so.

| Symbol | Meaning | Default |
|---|---|---|
| fs | input rate, complex samples/s | 192 000 samples/s |
| N | FFT size (= bins) | 8192 |
| Δf | bin width fs/N | 23.44 Hz |
| hop | N/2 samples; t_hop = hop/fs | 4096; 21.33 ms |
| r | channel (decoder) rate fs/128 | 1500 samples/s |
| dit | 1.2 s / WPM (PARIS) | 48 ms at 25 WPM |
| S₅₀₀ | key-down carrier power over noise power in 500 Hz | |


**Units, in full.** The engine has no physical calibration: nothing
relates its numbers to volts or dBm at the antenna.

- **FS (full scale):** linear amplitude unit. The input WAV holds b-bit
  integers (b = 16, 24 or 32); the engine divides them by 2^(b−1), so I and Q
  each lie in [−1, 1 − 2^(1−b)] FS: 1 FS itself is just beyond the largest
  positive value the file can hold. A 32-bit float WAV is taken as stored,
  in FS, and may exceed 1. The WAV is the SDR software's output, not raw
  ADC counts, and the gain from the antenna to it is unknown.
- **FS²:** power unit (squared amplitude, e.g. |x|² of one complex sample).
- **dBFS:** power in dB relative to 1 FS². 0 dBFS is the power of a complex
  tone of amplitude 1 FS (|x| = 1 at every sample). All absolute dB levels in
  the engine (spectrum frames, averages, the noise floor) are dBFS.
- **dB SNR:** a power ratio, which only means something with the bandwidth
  the noise was measured in; this document always states it (section 5).
- dB values that are neither (a filter's response, a window's sidelobes) name
  their reference: "relative to the passband" or "relative to the main lobe".

**Symbols.** Each is also defined where it first matters.

| Symbol | Meaning | Default value |
|---|---|---|
| fs | input sample rate (complex samples per second) | 192 000 Hz |
| N | FFT size: samples per transform, and number of frequency bins | 8192 |
| Δf | bin width, fs / N | 23.4 Hz |
| hop | samples between successive transforms, N/2 | 4096 |
| t_hop | hop duration, hop / fs, s | 21.3 ms |
| n | sample index within one transform, 0 … N−1 | |
| k | bin index | |
| w[n] | spectrum window (periodic Hann), ½ − ½·cos(2πn/N) | |
| Σw | sum of w[n] over the transform: N/2 (window's coherent gain × N) | 4096 |
| Σw² | sum of w[n]² over the transform: 3N/8 | 3072 |
| ENBW | equivalent noise bandwidth of one bin, N·Σw²/(Σw)² bins | 1.5 bins = 35.2 Hz |
| σ² | noise power per complex sample, FS² (σ: its RMS amplitude, FS) | synthetic recordings: σ = 0.02 FS |
| A | amplitude of a complex tone, FS | |
| τ | time constant of a first-order (exponential) filter, s | |
| α | per-update weight of such a filter, 1 − exp(−Δt/τ), where Δt is the time between updates, s | |
| T_avg | averaging time of the detector's power average, s | τ = 1 s (exponential) |
| T_el | duration of one Morse element (mark), s | dit = 48 ms at 25 WPM |
| B, B₁, B₂ | a bandwidth, Hz (noise bandwidth for SNR; filter width in 0.44/B) | |
| R | a station's averaged SNR per bin as a linear power ratio (dimensionless) | |
| H(f) | channel filter's frequency response at offset f (dimensionless, 1 at 0 Hz) | |
| y[n] | channel output sample, complex, FS | |
| e[n] | Envelope decoder's smoothed envelope, FS | |
| M, S | Envelope decoder's mark and space levels, FS | |
| channel_bins | FFT bins kept per station channel | 64 |
| D | decimation factor, N / channel_bins | 128 |
| r | channel (decoder input) sample rate, fs / D | 1500 Hz |
| dit | duration of one Morse dit, 1.2 s / WPM (PARIS timing) | 48 ms at 25 WPM |
| j | exponent in "48 kHz × 2^j" (j = 0, 1, 2, …): the rates 48, 96, 192, 384, 768 kHz | |
| K | Matched filter (boxcar) length, round(β·dit·r), samples | 58 at 25 WPM |
| β | matched-filter length as a fraction of the dit | 0.8 |
| v[n] | matched-filter output, complex, FS | |
| σ_v, s | noise RMS per real component of v (the complex noise power of v is 2σ_v²), and v's key-down amplitude, FS | |
| x, a | normalized envelope \|v\|/σ_v and amplitude s/σ_v (dimensionless) | |
| Λ | log-likelihood ratio, key-down over key-up: −a²/2 + ln I₀(a·x), nats | |
| g, p | posterior log-odds Λ + ln(P₁/P₀), nats, and the posterior probability of key-down, 0…1 | |
| P₁ | prior probability of key-down | 0.44 |
| f_off | a station's (carrier's) offset from its channel's center, Hz | |
| f̂ | frequency tracker's estimate of f_off, and the NCO frequency, Hz | |
| f_a | the tracker's anchor: where the station is, as the detector says (its frequency for the track minus the channel center), Hz | |
| τ_L | lag of the frequency discriminator, s, rounded to whole samples; unambiguous range ±1/(2τ_L) | τ_L = 8/r = 5.333 ms (±93.75 Hz) |
| τ_f | time constant of the frequency average, s of key-down weight 1 | 0.5 s |
| D_ch | channel distance: a detector track follows its own peak within D_ch of its current frequency, and a new peak within D_ch of a track belongs to it (Matched path, `Attribution::Distance`), Hz | 47 Hz |
| f_sep | separation of two stations' carriers (for example an answering station's offset from the caller), Hz | |

**Dit-like quantities** (moved from the body on 2026-10-08). Several
dit-like quantities appear in the bank decoder (section 8c, A.8c); they are
different things:

| Symbol | What it is |
|---|---|
| dit | the generic dit of a speed, 1.2 s / WPM |
| d_k | branch k's nominal dit, fixed: L_k / 0.8 (12 ms on branch 1 to 230 ms on branch 32) |
| T | the dit a branch has fitted to its own marks and spaces (the duration fit) |
| τ_c | a candidate dit tried by the periodicity estimator (303 values, 12 to 242 ms) |
| T_P | the periodicity estimator's result: the best confident candidate |

## A.1 Input

### Exact form

`WavIqReader` (`engine/src/wav_reader.cpp`) reads RIFF/WAVE with 2 channels:
format tag 1 (integer PCM) of 16, 24 or 32 bits, tag 3 (IEEE float) of 32
bits, or tag 0xFFFE (WAVE_FORMAT_EXTENSIBLE) whose sub-format GUID begins
with 1 or 3. The block align must be 2·b/8 bytes. Integers are little-endian
two's complement; a 24-bit value is placed in the top three bytes of a
32-bit word and shifted back arithmetically, then every integer is scaled by
2^−(b−1). The extensible header's valid-bits field is not used, since valid
bits are left-justified in the container. The data chunk's length is cut to
what the file holds.

**The center and the time.** The center is `--center-khz` if given (the app
and `kz4ap-calls`), else the header's `auxi` chunk, else the file name; the
`auxi` start time, when present, dates the call list (`first_utc`,
`last_utc`) and the app's report (`stream_start_utc`, with `center_from`).
Nothing else in a header is used (the converter's rate, an IF, a DC
offset).

**The `auxi` chunk** (SpectraVue's and HDSDR's form, which CWSL_File
writes; at most 4 096 bytes, a longer one is skipped):
bytes 0–15 the start and 16–31 the stop, each a SYSTEMTIME (eight
little-endian 16-bit words: year, month, day of week, day, hour, minute,
second, ms), and bytes 32–35 the center frequency, an unsigned 32-bit Hz. A
time is taken only if its fields form a date (year 1980–2200, month 1–12,
day 1–31, hour ≤ 23, minute ≤ 59, second ≤ 60, ms ≤ 999), and a center
only if it is not 0. The times are taken as UTC, which is what SpectraVue,
HDSDR and CWSL_File write (they fill it from the system's UTC clock); a
writer that wrote local time would shift every UTC time by its offset, and
the file cannot show that. The stream's start is the header's start plus
the stream's first sample / fs, at the nominal fs: no clock drift is
modeled (W3OA's 2017 file: stop − start = 899.912 s of clock against
900.608 s of samples, 0.08% apart).

**Mirroring** (`RecordingOptions::mirror`; the app's and `kz4ap-calls`' `--mirror`, `kz4ap-resample`'s too): every sample
is conjugated, x → x*, so a signal the file holds at offset +f is read at −f and its true frequency is the center − f. For an
SDR on a transceiver's IF output, whose spectrum is inverted: the owner's 2026-11-04 recording (an RSP1A on the K3's 8.215 MHz
IF) holds the FT8 tones of 7 074–7 077 kHz at 6 963–6 965.4 kHz as labeled (measured by the coordinating session).

**Resampling** (`RationalResampler`, `RecordingReader`). A file whose rate is not 48 000 × 2^k samples/s (k = 0–4: the rates at
which a channel's rate, fs × 64/N (1/128 of fs at 192 kHz), holds a whole number of segmental's samples) and is above 48 kHz is resampled to the largest of
those below it (`decoder_rate_for`); below 48 kHz it is left for the decoder to refuse. The ratio is the rates' reduced
fraction L/M (96/125 for 250 to 192 kHz; L, M ≤ 4 096, else refused), so the rate is exact. The filter is a windowed sinc at
fs_up = L·fs_in whose stopband starts at half the lower rate (96 kHz at 192 kHz: the output's Nyquist, standard anti-alias
practice, so that nothing beyond it folds into the band), over a transition Δf = (10/192) × the lower rate (10 kHz at
192 kHz) below it: cut at −6 dB at 0.5 × the lower rate − Δf/2 (91 kHz). Kaiser window of β = 0.1102 (A − 8.7) = 8.078 for a
design value A = 82 dB re the passband, and length N − 1 = (A − 7.95) / (2.285 · 2π Δf / fs_up), both Kaiser's estimates (sourced: J. F. Kaiser, Proc. IEEE ISCAS 1974; Oppenheim
and Schafer round 7.95 to 8); padded to K·L taps, K = 129 per phase at 96/125. Output n takes input base ⌊nM/L⌋ and phase p = nM mod L:
y[n] = Σ_k h[p + kL] x[base − k], k = 0 … K − 1. Each phase is scaled to sum 1, so a constant goes through unchanged. Group
delay (N − 1) / (2 fs_up) = 257.979 µs (49.53 output samples) at 96/125, not removed (derived). The pass band runs to
96 − 10 = **86 kHz** (derived from the design); measured at 96/125 with 0.5 FS tones (2026-11-04, the desktop): −0.0007 to
+0.0006 dB re input for |f| ≤ 86 kHz, within 0.01 dB re input to 86.4 kHz; −0.34 dB re input at 88 kHz, −6.02 dB at 91 kHz,
−44.3 dB at 95 kHz. An input component at f, 96 ≤ |f| ≤ 125 kHz, appears at f ∓ 192 kHz, at the band's opposite edge, at most
−82.0 dB re input (25 Hz steps; a design value of 80 dB gave −79.8 dB, which Kaiser's estimate falls short by, hence 82). So
86–96 kHz each side is attenuated, by the transition, and holds nothing folded from beyond Nyquist above −82 dB re input.
That is not nothing: a station beyond ±96 kHz at about +80 dB S500 or more still makes a ghost call at the opposite edge
(measured, review 9: listed at +80 dB S500 at +96.35 kHz, not at +75 dB; the strongest key-down peaks measured on three real
files were +40 to +53 dB S500, a margin of about 27 dB). Tests:
21 tones from −86 to +86 kHz within 0.005 dB peak to peak, each with the stated delay (rms error under 10⁻³ FS at 0.5 FS);
88, −91 and 95 kHz at the levels above within 0.1 dB; every tone at 96 ≤ |f| ≤ 125 kHz in 0.5 kHz steps, +100 kHz among them,
below −80 dB re input; 129 taps per phase and the delay; output identical however the input is split; a seek gives the same
samples as reading through. 80 dB and Δf: heuristics (80 dB is 18 to 45 dB above 16-bit quantization noise, which is 98.1 dB below a full-scale tone over 250 kHz and 125.1 dB in 500 Hz; derived). Δf was chosen against CPU, measured on the desktop
(one core, 20 s of noise at 250 kHz in blocks of 4 096, best of 5, three runs): Δf = 10 kHz, 129 taps per phase, 20.1 to
23.0 ms per s of stream; 20 kHz, 65 taps, pass band to 76 kHz, 11.9 to 13.7 ms; 5 kHz, 258 taps, to 91 kHz, 38.7 to 41.9 ms;
the filter before, 63 taps, 12.0 to 14.0 ms. 10 kHz keeps the pass band where it was for about 8 ms more per s of stream, a
per-stream cost, not per channel. Input before the file's start counts as zero; the output ends with the last sample its
input completes (`outputs_for`).

**The center from the file name** (`center_hz_from_file_name`), used when
neither `--center-khz` nor the header gives one: the name's extension of 1–4
letters is dropped and the rest split into words at `_`, `-` and spaces.
First, two adjacent words `<low>` and `<high><unit>` (unit Hz, kHz or MHz,
any case) are the span's edges when high − low is between 0.8·fs and
1.001·fs; the center is their mean (`N2GZ_wideband_7000_7192kHz_…`:
7 096 kHz). Otherwise the first word `<f><unit>` whose value is not fs
itself (`KC2LRC_…_14091kHz`, `kz4ap_7030.000kHz_192kHz_…`). The 0.8 is a
heuristic: W3OA's name gives 6 995–7 177 kHz, 182 kHz, at fs = 192 kHz.
The center from a name is only as good as the name: on N2GZ's file the
call list stands +0.131 kHz above N2GZ's own RBN spots (median of 28
calls), on W3OA's (header center 7 086.101 kHz) +0.215 kHz above the North
American skimmers' median (47 calls), on KC2LRC's −0.02 kHz (50 and 49 calls);
measured on the 2017 recordings, cause of the first two not traced (a
nominal center, a receiver's clock about 30 ppm off; conjecture). No
decision depends on it: the center only labels.

### Receiver audio (`audio_input.hpp`, `RecordingReader`, `bench/src/audio_options.hpp`)

A receiver's audio output, as a sound card records it, decoded by the same chain: the plain decoder's input (owner,
2026-11-19: "paired with audiocard decoding instead of SDR"), and the skimmer's too, like CW Skimmer's "3-kHz Radio" receiver
(an ordinary radio's audio, CW mode, at least 2 kHz wide, AGC off; owner, 2026-11-19). From a file, or live from a sound card
(`receiver_audio_source.hpp`; step 9 below), the same chain on the same samples.

**Exact form, in order.**
1. **Which files.** `RecordingInput::Auto` (the default) reads a one-channel WAV as receiver audio and a two-channel one as
   I/Q; `RecordingInput::Audio` (`--audio`, `--audio-channel N`) reads channel N (0 the first) of any file as audio.
   `WavAudioReader` takes the forms and scaling of `WavIqReader` (integers over 2^(b−1), floats as stored), any number of
   channels, block align = channels × b/8.
2. **Resampling.** Unless f_a = 48 000 samples/s, `RationalResampler(f_a, 48 000)` as above, on the real samples (as complex
   with zero imaginary parts; real taps keep them zero): stopband from half the lower rate, transition (10/192) f_a below it
   (417 Hz at 8 kHz: passband to 3 583 Hz; 625 Hz at 12 kHz: to 5 375 Hz; 2 297 Hz at 44.1 kHz). 100 taps per phase at 8, 12
   and 44.1 kHz (ratios 6/1, 4/1, 160/147). Its delay d_r = (n − 1)/(2M) output samples for n = taps × L taps in all (299.5 at
   8 kHz).
3. **Analytic filter** (`analytic_filter_taps`), at fs = 48 000 samples/s: the ideal response 2 for 0 < f < fs/2 and 0 for
   −fs/2 < f < 0 has the impulse response h(t) = sinc t + j(1 − cos πt)/(πt), t in samples (derived: the real part a delay,
   the imaginary part its Hilbert transform, 2/(πt) at odd t, 0 at even). Taps m = 0 … 2D + 1 at t = m − c, c = D + μ,
   windowed by Kaiser's w(t) = I₀(β√(1 − (t/(D + 1))²))/I₀(β), β = 0.1102 (A − 8.7) = 8.078 for A = 82 dB re the passband,
   D = ⌈L_K/2⌉ with Kaiser's length L_K = (A − 7.95)/(2.285 · 2π Δ/fs) = 1 237.8 for transitions Δ = **200 Hz**: D = 619,
   **1 240 taps**. μ = ⌈d_r⌉ − d_r carries the resampler's fraction of a sample (0.5 at 8 and 12 kHz, 0 at 48 kHz), so that
   the whole delay, d_r + c = ⌈d_r⌉ + D samples, is whole and is dropped: output k stands for the audio's time k / 48 000 s
   exactly (derived; measured within 4 × 10⁻⁷ rad of a tone's phase at 100 Hz to 2.9 kHz). Applied by overlap-save with
   FFTs of 4 096 points, 2 857 new samples a block (60 ms; heuristic, the smallest power of two at least three times the taps).
   Output count ⌈n_a × 48 000 / f_a⌉ for n_a audio samples; the audio after its end counts as zero.
4. **Lower sideband** (`--sideband lsb`, `RecordingOptions::mirror` on audio): the output conjugated, a tone at f read at −f.
5. **The engine** at 48 000 complex samples/s, as for I/Q: N = 2 048, Δf = 23.44 Hz, r = 1 500 samples/s (sections 2, 7).
6. **The range searched** (`EngineConfig::passband_lo_hz`, `passband_hi_hz`, `ReceiverTuning`'s, named for the receiver's
   passband before 2026-11-29; default **100–3000 Hz**, `kAudioPassbandLoHz`/`HiHz`; the bench's and `kz4ap-calls`'
   `--passband-hz LO,HI` overrides it, the app has no such setting and ignores an old `--passband-hz`; on the lower sideband −HI to
   −LO). `band_bins` takes the bins whose centers lie within it; the detector's candidates and followed peaks lie among them and
   its local floor (the lower quartile within ±1 kHz) is clipped to them; the hiss estimator's profile (A.8d) is kept over them.
   With `EngineConfig::receiver_audio` (every receiver-audio tool sets it; viterbi and segmental only) the floor is the profile's
   (A.8d) and the detector takes, per detector bin i, max(L(k), c S(k))/4 at band bin k = N/2 + round((i − 2N)/4), clamped to
   the band (a bin beside a custom band's edge reads the edge's; `receiver_detector_floor`) (step 6b);
   without it the floor is the median of the range's bins, as before 2026-11-29 (the Matched, Envelope and bank decoders on audio).
   Both 0 (I/Q): the whole span and none of this (bit for bit).
6b. **The detector on receiver audio.** c S(k) min(1, ρ), c = **0.5** (`own_factor`; heuristic), ρ = ξ L(k)/S̃(k) the noise now re the profile (so a gain step down or a hold leaves no own floor over the noise), the bin's own floor. A steady tone (a
   sound card's or a receiver's own: the K3 recording's 1, 2 and 3 kHz) has S at its own power and stands 1/c = 3 dB over it,
   under the 7 dB threshold: no track, at once for a tone present from the start (the profile's start quantile, A.8d), after
   ln(0.40 p/S)/(η q) frames for one that starts later (about 56 s at 20 dB over the noise; derived). A keyed station's S is
   −ln(1 − q/f) × the noise's mean for a key-up share f (derived), so c S stays under L while f ≥ 0.12 and the floor is L:
   keyed stations lose nothing (measured: c S at a 50% keyed carrier −9.5 dB re the noise, within 1 dB of the derived;
   `ReceiverProfile.TheOwnFloorStopsASteadyToneAndCostsAKeyedStationNothing`). The first form, max(L, S/ξ), raised a keyed
   station's floor by 10 log₁₀(ξ′/ξ) = 3.3 dB at f = 0.5 (1.7–4.4 dB over f = 0.7–0.4; derived), its threshold with it. A turnover
   (`DetectorConfig::turnover_jump_db`, **6 dB**, set with `receiver_audio`): a track moves to the strongest qualifying peak
   within D (30 Hz) once it stands 6 dB above the track's own level (the highest bin within ±6 Hz of it), beyond the 12 Hz it
   follows otherwise, so that a QSO's answering station 12–30 Hz off is decoded at the channel's center; 6 dB: heuristic, the
   silent station's 1 s average falls 6 dB in 6 dB / (4.343 dB per τ) × 1 s = 1.38 s (derived) while the other's rises.
7. **Frequencies.** The engine's are audio tone frequencies f, Hz (−f on the lower sideband). With the dial frequency F
   (`--dial-khz`) and the pitch p (`--pitch-hz`, default 600 Hz), the center the call list adds (`CallRow::freq_hz` + center)
   is F − p on the upper sideband and F + p on the lower, so that **RF = F + (f − p)** (upper) and **RF = F − (f − p)**
   (lower) (derived: on the upper sideband the audio rises with RF and a station at F is heard at p). Without F the list's
   kHz column is empty and its Hz are audio frequencies. `--center-khz` and `--mirror` are refused for audio (they name I/Q's).
   `kz4ap-calls --replay` takes the center from the log's `"input"` line and refuses these options; `kz4ap-bench` reports audio
   Hz only, refuses `--dial-khz` and `--pitch-hz`, and on `--sideband lsb` negates the labels' frequencies, offsets and drifts.
8. **Levels.** A real tone a cos 2πft (power a²/2 FS²) becomes a complex tone of amplitude a, a² FS² in its bin: a
   full-scale sine reads 0 dBFS re the sound card's full scale (derived). Real noise of variance σ² FS² per sample, white
   to f_a/2, has the one-sided density 2σ²/f_a and the analytic signal N₀ = 4σ²/f_a FS²/Hz in the band, so S₅₀₀ = a²/(N₀ ·
   500 Hz), the usual real-signal SNR in 500 Hz (derived). These are receiver-audio values: after the receiver's gain, filter
   and any AGC, not comparable with SDR I/Q's even in the same bandwidth. The bench tools say so (kz4ap-calls on stderr and as an
   `"input"` line in `--log`; kz4ap-bench as `"input"` in its result file), as do the app's report (`receiver_snr`) and the plain
   decoder's status line.
9. **Live, from a sound card** (`AudioCapture`, `ReceiverAudioSource`; the app's `SoundCardInput`). The device's callback (on the GUI's
   thread, where Qt's Windows source polls the device from a timer) converts each delivery of interleaved frames to mono, FS (`PcmToMono`: integers over 2^(b−1), 8-bit offset by 128, floats as they are; one
   channel, or the mean of all), and pushes it into a lock-free ring of at least **4 s** of audio (`AudioCapture::kRingS`; rounded
   up to a power of two: 2^18 samples, 5.46 s, at 48 kHz). Audio that does not fit is lost and counted; the reader then empties the
   ring, so the stream has one gap of about the ring's length and then clean audio (an overrun, counted once), as the SDR's ring
   does (A.9b). The pipeline's reads take at most 0.1 s of audio each, run steps 2–4 on it, and wait in steps of 2 ms when the
   ring is empty. Since AudioAnalytic's output does not depend on how its input is split, the live source gives the file reader's
   samples for the same audio, bit for bit (tested at 8, 44.1 and 48 kHz, both sidebands, 10.7 ms pieces). The stream's start is
   the system clock at the first delivery, less its length (LiveStart, A.9b). The device: opened only by its exact name (two of
   one name told apart by " #k" in the system's order; none by default), in its own preferred format if the engine takes its rate (8 to 192 kHz with a reduced ratio to 48 kHz of terms
   at most 4 096: `receiver_audio_rate_ok`), else 48 or 44.1 kHz in 16-bit integers or 32-bit floats, each with its preferred channels, then two if it has them, then one;
   its own buffer aimed at **1 s** (`SoundCardInput::kDeviceBufferS`; Qt 6.8.3 hands WASAPI a duration in µs where it reads 100 ns
   units, so ten times the bytes are asked for; the granted size is read back and shown, s). Qt reads the device when its buffer is
   half full, so the GUI's thread may stall about half the buffer without a loss. A clock check counts what Qt cannot (`DeliveryClock`): from the
   first delivery, the shortfall s = t − n/f_a, t the wall-clock time since that delivery (s), n the samples received since it,
   f_a the card's nominal rate (samples/s). A loss is a jump: s rising by more than half the granted buffer + 0.25 s within 10 s,
   warned of until 10 s pass with no other, its size added to the total lost (reported). A card's clock off its nominal rate makes s
   drift slowly, no loss: its rate against the computer's clock, ppm, the least-squares slope of s (jumps taken out) after 60 s, is
   reported, never warned of; 5 s of exact zeros warn (a muted or privacy-blocked input). A device that stops ends the stream as failed, after the
   audio it delivered has been read (the failure is looked at before the ring), with its reason; one that delivers nothing for
   5 s is reported, as the radio is (`DeliveryWatch`); Qt's error after the start (an unplugged device) is looked at every 0.25 s. A window runs one input at
   a time, the newest replacing the one before; separate windows run separate inputs at once (the SDR beside receiver audio, or
   several receiver-audio inputs), each input with its own backend object, capture ring and engine.
10. **The plain decoder's window** (`plain_decoder.hpp`): the engine as above; a waterfall of the range searched ±100 Hz (`kPassbandMarginHz`),
   bins in audio order on either sideband (the skimmer's window shows the same on receiver audio, in the engine's order, so that RF
   rises to the right; display only); one to three text panes (`kMaxPlainPanes`), each a SignalFollow; the first, on
   automatic, follows the live row nearest the pitch (p, or −p on the lower sideband) within **250 Hz** (`kNearPitchHz`), and moves
   to another if that one is nearer the pitch by more than **50 Hz** (`kSwitchMarginHz`), if its own has ended or left the
   250 Hz, or at a turnover (`turnover_pick`): another live row within the 250 Hz with **4** characters of its own (not word
   spaces, not `heard_from` a neighbor) that started after the followed signal was last heard, and within **60 Hz** of it
   (`kTurnoverChars`, `kTurnoverHz`; heuristics: a QSO's other station is a few to tens of Hz off; one farther off is another
   conversation). An automatic move to a signal more than 60 Hz from the followed one starts the pane afresh.
   On automatic a move within 60 Hz keeps the text shown (`SignalFollow::follow_on`), and the new row adds only its symbols that ended after
   the followed signal was last heard (and after the last it gave before), so a stretch shown once is not shown again from a
   neighbor's channel. The waterfall's automatic floor is 5 dB below the rows' 90th percentile (`kReceiverAudioQuantile`), the
   filter's noise when the filter fills a tenth of the view or more (heuristic). **Record receiver audio** (`MonoWavRecorder`):
   the card's mono audio before resampling (`PcmToMono`'s output, `SoundCardInput::set_tap`), 16-bit PCM at the card's rate,
   rounded and clipped at full scale, the header rewritten every 0.5 s of audio; refused while no sound card runs.

**Provenance.** 48 kHz: derived (the decoders' lowest rate, `decoder_rate_for`; no audio rate needs more). The Hilbert
filter form: standard (the FIR Hilbert transformer, Oppenheim and Schafer; sourced); chosen over mixing the passband's center
to 0 Hz and low-passing (the same filter, shifted) because it leaves frequencies as audio tones. Δ = 200 Hz: heuristic, below
any receiver's audio passband (which starts at 200 Hz or more). A = 82 dB re the passband: as the resampler's (heuristic). Measured
(`AudioAnalytic.ARealToneBecomesItsAnalyticSignal`, 2026-11-19, at 8, 12, 44.1 and 48 kHz): gain within 0.0007 dB re the input
from 100 Hz to 2.9 kHz, the image at −f at most −84.1 dB re the tone at 100 Hz and −95 dB re the tone from 300 Hz. The range
searched, 100–3000 Hz: heuristic (from the analytic filter's flat edge to the top of a typical SSB receiver's audio; until
2026-11-29 it was 300–3000 Hz and also the receiver's passband, whose median floor held only while the filter covered more than
half of it; derived for a median). The pitch default 600 Hz: heuristic, a common CW pitch. Live
(`rx-audio-1`, 2026-11-29): the 4 s ring and its emptying on overflow, heuristics as the SDR's (A.9b); 0.1 s a read and the
1 s device buffer (so that a GUI stall of about 0.5 s loses nothing), heuristics, the unit error and the half-full reads read in Qt 6.8.3's
`qwindowsaudiosource.cpp` (lines 268, 284, 167–171) by the review and checked; the clock check's half buffer + 0.25 s, 10 s and 60 s
(coordinator, 2026-11-29: a cumulative allowance false-alarmed on a slow card, about 8 h at 250 ppm slow), the 5 s of zeros and the 0.25 s error check, heuristics; the GUI's thread for the
device, because Qt 6.8.3's Windows source polls IAudioCaptureClient from a QTimer on its own thread and its COM set-up belongs to
the device list's thread, and nothing in Qt's documentation says it may be driven from another (decision log, 2026-11-29); the device's preferred format first,
standard practice for a shared-mode device (no conversion by the system); the exact name and no default, the SDR's serial rule
(A.9b) applied to sound devices. The plain decoder's 3 panes (the owner's "one or a very small number"), 250 Hz (half a 500 Hz
CW filter's width), 50 Hz and 100 Hz: heuristics.

**Limitations.**
- Without `receiver_audio` (the Matched, Envelope and bank decoders on audio) a filter narrower than half the range searched (a
  300 Hz CW filter in 100–3000 Hz) leaves the median and the hiss percentile in the near-silence: the floor reads tens of dB low
  (the owner's first K3 test, 2026-11-29: garbage text, tracks at the sound card's 1, 2 and 3 kHz tones; rx-audio-2).
- AGC (gain changing within and between elements) is followed through a 64 ms average of the noise beside the station (A.8d,
  stage 6): within that the decoder's N₀ lags the AGC (2 ms attack on the generated audio; on the K3, the noise beside the
  stations 7.7 dB lower in key-down at +8 dB S₅₀₀ and back about 150 ms after a key-up, measured), so a key-up's first tens
  of ms are told a lower noise than the recovered one.
- A carrier's sideband whose mirror falls outside the range searched passes the sideband test (section 6).
- Live: tried only with stand-ins for a sound card (a WAV file played by a timer, a device that fails); no sound device has been
  opened or listed yet (that needs the owner's say). The sound card's own buffer overflowing (the GUI's thread late by more than
  about half the buffer as granted) is not counted by Qt (no check of WASAPI's discontinuity flag): only the clock check shows it,
  as a jump (one smaller than half the buffer + 0.25 s goes unseen), and only the ring's overruns are counted as such. GUI-thread stalls measured: parsing a
  360 kB MASTER.SCP added under 20 ms to the program's start (three runs); the call stage's refresh and painting were not measured.
  A device literally named like a generated name ("X #1" beside two devices named X) leaves that name picking neither. Stream time counts samples, so after a gap a character's UTC is early by it.
- The plain decoder on a file reads one channel: Both reads the left; a channel the file lacks (Right on a mono file) its first,
  the status line saying so.
- A " #k" picks the k-th device of a shared name as the system lists them now: if the list's order changes, another one.
- Resampling costs about 3.5 ms per s of stream at 8, 12 and 44.1 kHz (the resampler on complex samples with zero imaginary
  parts); at 48 kHz none. The analytic filter, with the file's reading, about 1.85 ms per s of stream (measured, the desktop,
  one thread, 60 s of noise). One channel's whole cost, against the bar (at most 40 ms per channel-second required, about 8 ms
  the goal): about 10 to 13 ms per channel-second at 48 kHz and about 12 to 17 ms at 8, 12 and 44.1 kHz, of which the fixed
  per-stream part is 6.19 ms per s of stream at 48 kHz and 9.6 to 10.0 ms at the resampled rates and the track's own 2.5 to
  6.8 ms (measured, the desktop, one thread: four 60 s clips at 12 kHz and the review's runs, 2026-11-19). Within the
  requirement, above the goal: at one channel the per-stream stages (spectrum about 3.1 ms, the source, the channelizer's FFT
  about 1.05 ms) outweigh the decoder.
- Live (measured 2026-11-29, the desktop, one thread, at Idle priority under the agents' CPU cap; `ReceiverAudioCpu.MsPerSecondOfStream`,
  labeled measurement): the source alone (resampling and the analytic filter, fed 10 ms deliveries) 5.2 ms per s of stream at 8, 12
  and 44.1 kHz and 1.7 ms at 48 kHz (best of 3, 60 s of noise); the whole pipeline over the stream runner on 60 s receiver-audio
  clips at 12 kHz (`kz4ap-listen --filter-center-hz`, from a real 40 m recording) 10.7 ms per s of stream with 2 tracks (9.7 ms per
  channel-second) and 36.0 ms with 7 tracks (11.3 ms per channel-second), on generated audio with one station 13.0 ms; one run
  each. The plain decoder in the app on the WAV stand-in playing the 2-track clip (`rx-audio-7026kHz-12k.wav`, the
  `kz4ap-listen` clip of 7 026.015 kHz above) at real time, 4 worker threads: 16.4 ms per s of stream (15.2 ms per
  channel-second) over 58 s, the first seconds' replays included. Within the bar's requirement (40 ms per channel-second), above
  its goal (about 8 ms).

## A.2 The FFT size N and bin width Δf

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

N is the largest power of two with fs/N ≥ 20 Hz: 8192 at 192 kHz,
Δf = 23.44 Hz, each transform 42.7 ms long. Heuristic; the real parameter
is "bins about 23 Hz wide" (the 20 Hz threshold only reproduces it at
48 kHz × 2^j rates).

In random keying about 44% of the key-down power (the key-down fraction) is a
pure carrier line, always in one bin; the rest is keying sidebands whose
main lobe spreads over about ±1/dit: ±21 Hz at 25 WPM, ±33 Hz at 40 WPM,
±50 Hz at 60 WPM (derived). The occupied bandwidth by the ham rule of thumb
(about 4 × WPM in Hz) is wider.


**N at each rate** (`choose_fft_size`, engine.cpp):

| fs | N | Δf | transform length N/fs | hop (N/2) |
|---|---|---|---|---|
| 44.1 kHz | 2048 | 21.5 Hz | 46.4 ms | 23.2 ms |
| 48 kHz | 2048 | 23.4 Hz | 42.7 ms | 21.3 ms |
| 96 kHz | 4096 | 23.4 Hz | 42.7 ms | 21.3 ms |
| 192 kHz | 8192 | 23.4 Hz | 42.7 ms | 21.3 ms |
| 768 kHz | 32768 | 23.4 Hz | 42.7 ms | 21.3 ms |

**Provenance (heuristic; the 20 Hz is not the real parameter).** N = 8192
at 192 kHz (Δf = 23.4 Hz) was the original first guess, never measured.
When the engine was made to choose N from the sample rate, the "≥ 20 Hz"
rule was written only to reproduce that 23.4 Hz at other rates. Because N
moves in factors of two, any threshold between 11.7 Hz and 23.4 Hz gives
the same N at 48 kHz × 2^j; 20 Hz is just a number in that range. (At
rates that aren't 48 kHz × 2^j the threshold does matter: at 44.1 kHz it
gives 21.5 Hz bins.) The idea behind ~23 Hz: narrow enough to separate
stations a few tens of Hz apart and keep noise per bin low, wide enough
that a keyed CW signal's energy (tens of Hz wide at contest speeds) falls
in one to three bins. Not measured against alternatives (backlog: "Choose
the FFT bin width and channel filter by measurement").

## A.3 Hops and 50% overlap

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

The hop is N/2 (50% overlap), a standard choice: periodic Hann windows
shifted by N/2 sum to a constant (derived), and the channelizer's filter
length N/2 + 1 follows from this hop (derived, section 7).


**Derivations.** Both FFTs advance by N/2 samples (21.3 ms): each
transform uses the newest hop of samples plus the one before it. After the
first, there is exactly one spectrum FFT and one channelizer FFT per hop.
(The spectrum analyzer's first transform comes when N samples have
arrived, i.e. after two hops; the channelizer starts after one hop with
N/2 samples of zeros as history.)

- **Spectrum:** periodic Hann windows shifted by N/2 add up to a constant
  (w[n] + w[n + N/2] = 1), so across frames every input sample is weighted
  equally. N/2 is the *largest* hop with that property; smaller hops such
  as N/4 (75% overlap) have it too, at twice the computation. Successive
  frames at 50% are nearly independent for noise: the correlation of the
  noise power in a bin between neighboring frames is
  (Σ w[n]·w[n+N/2] / Σw²)² = (1/6)² ≈ 3%, the sum running over the
  overlapping half, n = 0 … N/2 − 1.
- **Channelizer:** it shares the spectrum's hop so the two stay in
  lockstep. Given that hop, the filter length follows: overlap-save fast
  convolution with an L-tap filter needs L − 1 samples of history in front
  of each block of new samples. With N-point transforms and N/2 new
  samples per hop, the history is N/2 samples, which allows at most
  L = N/2 + 1 taps. That is why the channel filter is exactly N/2 + 1 taps
  long.

**Provenance.** 50% overlap: standard choice; what follows from it is
derived.

## A.4 Spectrum analyzer

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

Every hop, P[k] = |X[k]|²/(Σw)², X[k] = Σₙ w[n]·x[n]·e^(−j2πkn/N),
w[n] = ½ − ½·cos(2πn/N) (periodic Hann), Σw = N/2, Σw² = 3N/8, stored as
10·log₁₀ P[k] dBFS. A tone of amplitude A FS on a bin reads A² FS²; white
noise of σ² FS² per sample reads σ²·1.5/N = (σ²/fs)·ENBW, with the
equivalent noise bandwidth ENBW = N·Σw²/(Σw)² = 1.5 bins = 35.2 Hz
(derived). Hann is a standard choice: highest sidelobe 31 dB below the
main lobe; a tone midway between bins reads 1.42 dB below its on-bin
value (scalloping, derived).


**Derivations.**

- Bins are stored lowest frequency first: stored bin i is at (i − N/2)·Δf.
- **A tone.** A complex tone of amplitude A FS exactly on a bin gives
  |X[k]| = A·Σw, so P[k] = A², i.e. 20·log₁₀A dBFS. Dividing by (Σw)²
  corrects for the window's coherent gain. A tone of amplitude 0.0102 FS
  (the synthetic 20 dB SNR (500 Hz) signal of section 5) reads −39.8 dBFS
  key-down.
- **Noise.** White noise of σ² FS² per sample gives an average |X[k]|² of
  σ²·Σw², so P_noise = σ²·Σw²/(Σw)² = σ²·1.5/N = (σ²/fs)·ENBW: the noise
  power spectral density σ²/fs (FS²/Hz) times the bin's equivalent noise
  bandwidth, ENBW = N·Σw²/(Σw)² = 1.5 bins = 35.2 Hz. With σ = 0.02 FS at
  192 kHz: σ² = −34.0 dBFS total, σ²/fs = −86.8 dBFS per Hz, and each bin
  reads −71.4 dBFS.
- **Why the ENBW is 1.5 bins.** The window tapers the ends of each
  transform, which broadens every bin's frequency response: a bin collects
  noise from 1.5 bins' worth of bandwidth instead of 1. A rectangular
  window would give exactly 1.0 bin, i.e. 1.8 dB less noise power per bin
  (a ratio of 1.5), but its sidelobes are only 13 dB below the main lobe,
  so a strong station leaks into bins far away. Hann's highest sidelobe is
  31 dB below the main lobe and falls off quickly.
- **Spreading.** The Hann window spreads even a pure tone over several
  bins: its main lobe is 4 bins wide (±2 bins), and a tone halfway between
  two bins shows up in both, each 1.42 dB below the on-bin value
  (scalloping). A keyed signal spreads further, by its keying sidebands.

**Provenance.** Hann: standard choice, not compared with other windows
here.

**Limitations.** None known here. Each frame carries its power both in dB re
1 FS² (`power_db`, for the display) and in FS² (`power_fs2`, since 3f99f4f),
so the detector averages linear power without undoing a logarithm; the
segmental path's detector builds its own analyzer without decibels, so its
frames carry `power_fs2` only (e766e64).

### Impulse blanker (segmental path; `impulse_blanker.hpp`, `EngineConfig::impulse`)

**Exact form.** On the segmental path, after the DC blocker, for the band's frame of every hop (window [E − N, E), E the input sample
past it; N = 8 192 at 192 kHz):

1. *Occupied bins.* A[k] ← A[k] + α(P[k] − A[k]), α = 1 − e^(−hop/1 s), A set to the first frame's P. The band's bins (receiver audio:
   the passband's) are cut from the lowest into subbands of B bins, B the power of two nearest 12 kHz / Δf (512 at 192, 96 and 48 kHz:
   16, 8 and 4 subbands; bins left over at the top are not read). In each, bin k is occupied when A[k] ≥ 10^(0.6) × the subband's
   lower quartile of A, and so are the bins within ±2 of it.
2. *The quiet signal.* Per subband, Y[q] = X[k₀ + q] for a quiet bin, 0 for an occupied one (X the analyzer's unnormalized FFT,
   `SpectrumAnalyzer::last_bins`), y = IFFT_B(Y): y[m] is the subband's windowed quiet signal at input sample E − N + m N/B, up to a
   phase. For m in [B/4, 3B/4), the window's central half (w ≥ 0.5), r[m] = |y[m]|²/w(mN/B)². A subband counts when a quarter of its
   bins or more are quiet.
3. *Its noise.* μ_s = median of r over the central half / ln 2 / Q_s (Q_s its quiet bins); ν_s = Q_s × the median of μ_s over the
   subband's last 47 counted frames (1 s), this one's included, each subband with its own ring (a frame where it was too crowded to
   count adds nothing); a subband is read once 24 are held (0.5 s). |y|² of noise is proportional to Q_s (derived for contiguous occupied bins; with scattered occupancy within about 11% on average and ±20% across the central half, computed by the review), so a frame with
   more or fewer bins occupied reads its noise the same.
4. *The excess.* For channel sample c (input [128c, 128c + 128) at 192 kHz; 8 values of r each), u_s(c) = mean r / ν_s − 1, over the
   counted subbands (at least 4). With Q₁ and Q₃ the lower and upper quartiles of the u_s (sorted ascending, 0-based, the
   ⌊(n − 1)/4⌋-th from either end): a pulse when Q₁ ≥ 1 and Q₃ ≤ 4 Q₁; then u(c) = their median, else 0. From the 301st channel
   sample (0.2 s) of a run of pulses on, u = 0 until the run ends. The central half [E − 3N/4, E − N/4) is 32 channel samples; frames
   tile the stream, so u is known through channel sample E/128 − 17 after the frame ending at E. The series is kept for
   `replay_s` + 1 s.
5. *The decoder* (`SegmentalDecoder::push_sample`). For a stream's envelope sample at channel sample n, X = Σ_(d ≥ 14) G²[d] u(n − d),
   G²[d] = Σ g(L)² over the input lags L with ⌈L/D⌉ = d, normalized to sum 1, g(L) = Σ_i h_f[i] g_c[L − D i] the cascade of the
   front filter h_f (at the channel rate) and the channel filter g_c (D = 128 input samples a channel sample); d < 14 holds under
   10⁻⁴ of it and is not read. P = X × N₀ σ_y²/N₀ (FS²). Where P ≥ σ² (`threshold_db` 0 dB re σ²; σ² = max(floor, leak floor) as
   stage 2): σ² + P is the sample's noise, its floor unchanged; the tail's estimator reads e² as the floor and the Doppler
   estimator y as 0. A sample whose X needs
   channel samples the series does not yet hold waits, with its own block's N₀ and leak floor, for the next block (at the widest
   filter only in a channel's first block: from the second on its block's last sample, n = 32b + 28, needs n − 14 ≤ 32b + 15,
   which the series holds). Off (`ImpulseBlankerConfig::on` false, the bench's `impulse_mode=0`): no blanker; the decoder is the
   one before.

**Derivations.**
- *Scale.* Complex white noise of σ_w² FS² per input sample gives E|y[m]|² = N Q σ_w² w² (Q the quiet bins): r/ν reads power re the
  subband's noise whatever Q. A pulse white over the band adds the same share in every subband, so u(c) estimates its mean power per
  input sample over the slice re σ_w².
- *Through the filters.* A pulse white over the band, of power π(t) per input sample, gives at the front filter's output
  E|y|² = Σ_L g(L)² π(t − L) (each input sample's contribution uncorrelated; exact for one impulse), and white noise gives
  σ_y² = σ_w² Σ g² = N₀ × 74.50 Hz. Hence P/σ_y² = Σ_d G²[d] u(n − d) when the slice's π is constant over its 128 samples. The
  shares are a flat top 21 to 36 channel samples back (the 12 ms dot with its edges), centered 28.5 channel samples back (10.67 ms
  channel delay + 8 ms front delay = 18.67 ms; test `ResponseSharesSumToOneAndCarryTheFiltersNoise`).
- *The pulse as noise* is the pulse taken as what it is in the channel, a zero-mean complex Gaussian of power P beside the noise: key-up's e² is
  then exponential of mean σ² + P, and key-down's Rician about the carrier with that noise. Where P ≫ σ² a gap's sample says nothing
  for a mark, and a mark of a² ≫ σ² + P still reads as one.
- *Noise alone* reads u_s of mean 0 and sd 1/√8 = 0.35 a slice, so Q₁ ≥ 1 needs 13 of 16 subbands each 2.8 sd up at once: never
  (test `NoiseAloneNeverFires`, 12 s, 0 firings).
- *Flatness.* For 16 subbands of 8 complex samples' mean each, Q₃/Q₁ is 1.7 at the median and 2.6 at its 99th percentile (4 samples, a
  pulse filling half a slice: 2.2 and 3.9), by simulation of the Gamma's order statistics. A sampled step of amplitude A (hard keying) has
  |X(f)|² = A²/(4 sin²(πf/fs)) per sample² (≈ A²fs²/(4π²f²) near the carrier, flattening to A²/4 half the band away): a +60 dB
  S₅₀₀ carrier's edge puts u ≈ 1.9 × 10¹⁰ Hz² / f² in a subband f away near it (192 kHz, σ = 0.02 FS), about 4 at 72 kHz, so its
  clicks stand at the gate over most of the band, but with Q₃/Q₁ about 5 to 7 (estimated from that profile for a carrier 30 kHz
  from the center): not flat. At +70 dB S₅₀₀ they stand about +10 dB re the noise across the whole band, and an edge's slice now
  and then reads flat enough to pass (1 of 98 edges in the test): a real broadband click then. Tests
  `AStrongStationsHardKeyingAndRiseDoNotFire` (+60 dB S₅₀₀ 0 firings, +70 dB S₅₀₀ at most 3; the station's own text the same either
  way), `ACrowdedBandOfAHundredCarriersNeverFires` (100 carriers +5 to +45 dB S₅₀₀, half keyed in step).

**Provenance.** Standard practice: a receiver's noise blanker gates the IF where its amplitude exceeds a multiple of its average, with
hang and delay times; on a wideband receiver strong carriers trigger it, and SM5BSZ's Linrad takes the strong signals out before its
blanker looks for a pulse; impulsive atmospheric noise is characterized by its departure from Gaussian statistics over the band
(ITU-R P.372's V_d). Here the test is across frequency instead of on amplitude, and the decoder is told the pulse's power instead of the
IF being gated. The subband width, the 6 dB and ±2 bins (the latter Hann's main lobe, derived), the quarter of bins, the 1 s average and
memory, the 0.5 s warm-up, the gate 1, the ratio 4, the 0.2 s and the 0 dB: heuristics, chosen on the owner's ear clips
(`build/tb-1/ear/`, git-ignored): blanker off 56 edits in 517 characters; with the first detector (the median alone, no warm-up),
the threshold at −10, 0, +3, +6 dB re σ² 46, 46, 49, 49 edits, at gate 3 48. ν the 47 frames' median,
this frame's among them, not the larger of this frame's value and that median as first built: ear02-control's crash lasts about 30 ms,
u 10 to 100 in all 16 subbands, and with the larger it read 1 (the prediction 8.7 against the channel's 54 to 77 re σ²; with the
median, 48). Q₁ and the ratio added for the strong station's clicks (+60 dB
S₅₀₀ fired 98 channel samples in 12 s on the median alone). Final (0 dB, gate 1, Q₁ and ratio 4): 45 edits; with the owner's
later rule for a short error sign and main 5783cad merged, 31 to 21, and on his second batch, held out (nothing chosen on it), 8 to
3 edits in 270 characters (`docs/decision-log.md`, 2026-11-22, with the W1AW clips, DEV2 and the calls). A variant that scored the
samples a pulse reaches as unknown (0 nats key-down and key-up alike) measured worse (ear batch 1, 27 against 21 errors; weak
stations under real crashes, 284 against 116 edits of 2 886) and was removed on the owner's instruction (2026-11-23).

**Limitations.**
- The pulse is taken as flat over the band: a crash stronger near the channel than across the band is under-read there (ear02's 48
  re σ² against 54 to 77 measured). The subbands at the receiver's band edges read lower (their noise 15 dB down on the 192 kHz
  recordings) but count as the others.
- On a band of heavy atmospherics it fires often: on the ten 2026-11 recordings from 1.7 firings a minute (15 m, 0.000% of the
  decoders' widest-filter samples reached) to 1 858 (80 m, 7.7%), 40 m 200 to 1 080 (0.9 to 2.6%); on the 2017 recordings 3 to
  25 a minute (under 0.1%); on the owner's clips 0 to 1 845 a minute, up to 8.6% (`docs/decision-log.md`, 2026-11-22). That is
  noise taken as noise. On the generated sets (DEV2, VE3NEA's conditions), which hold
  no crash, it fires on a single channel sample now and then (DEV2: 191 and 212 times in 708 recordings a seed) and reaches no
  decoder sample: their texts are main's.
- A pulse is read from a slice's 8 subband samples per subband; one shorter than a slice is read at its mean over the slice, and the
  median of 16 skewed values reads a 1 ms crash 0.6 to 0.9 of its power (test `FindsACrashWhereItIsAndAsStrongAsItIs`).
- Receiver audio's 2.7 kHz passband holds no subband: no blanker there. At 48 kHz I/Q, 4 subbands: the quartiles are the 1st and 4th.
- A run longer than 0.2 s is cut there: a long crash's rest, and the first 0.5 s of a lasting rise in the noise, are not blanked or
  are blanked as a pulse respectively.
- The first 0.5 s of a stream reads no pulse.

## A.5 What "SNR" means here

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

S₅₀₀ is the key-down carrier power over the noise power in 500 Hz (the CW
Skimmer / RBN convention; synthetic recordings use σ = 0.02 FS of complex
white noise, so the noise power in 500 Hz is σ²·500 Hz/fs). The detector
works per bin, in the 35.2 Hz ENBW: SNR per bin = SNR in 500 Hz
+ 10·log₁₀(500/35.2) = **+11.5 dB** for a signal inside both bandwidths
(derived, white noise). A track's SNR is an averaged power, so it lies
below the key-down SNR per bin by about the duty cycle (−3 dB relative to
the key-down power at 50% key-down), lower still by the keying sidebands
outside the peak bin and by up to 1.42 dB of scalloping.

With a key-down fraction D, the averaged power is a carrier line of D² of the
key-down power, always in the peak bin, plus keying sidebands of D − D²,
spread over about ±1/dit, so less of them fall in the bin the faster the
keying. At D = 0.44 the track reads between about 3.6 dB (slow keying: all
sidebands in the bin) and 7.1 dB (very fast: the carrier line only) below
the key-down SNR per bin (derived), plus up to 1.42 dB if the tone sits
between bins.


**Derivations.** White noise power grows in proportion to bandwidth, so
for the same signal SNR(B₁) = SNR(B₂) + 10·log₁₀(B₂/B₁) (white noise,
signal inside both bandwidths). Conversion, 500 Hz → per bin:
+10·log₁₀(500/35.2) = +11.5 dB. Example: the engine tests' 20 dB SNR
(500 Hz) signal is 31.5 dB SNR per bin key-down, and its averaged track
SNR is about 27 dB per bin (keying duty cycle a little under 50% including
the text's word spaces, plus the keying sidebands that fall outside the
peak bin).

- **Detector (tracks, `Track::snr_db`):** per bin, in the Hann ENBW of
  35.2 Hz. It is the averaged power (section 6), so it is the key-down
  power times the keying duty cycle: about 3 dB below key-down for a signal
  on half the time (10·log₁₀ 0.5 = −3.0 dB). It drops by more than the duty
  cycle alone because keying spreads the signal: at 25 WPM a dit (48 ms) is
  about as long as one Hann frame (42.7 ms), so the keying sidebands put
  part of the power outside the 35 Hz ENBW of the peak bin. It is also
  reduced by up to 1.42 dB when the station sits between bins.

**Provenance (the 500 Hz convention).** One convention, not a universal
standard (WSJT-X reports SNR in 2500 Hz, C/N₀ uses 1 Hz), but the one CW
Skimmer and the Reverse Beacon Network (RBN) use. Per its author's
description, CW Skimmer takes the signal through a 50 Hz filter, discards
key-up and transition samples, and estimates key-down power under a
Rayleigh fading model; it divides that by the noise density × a nominal
rectangular 500 Hz, with the noise density estimated from the flat part of
the whole receiver span (`docs/research/decoder-survey.md`, "One SNR
yardstick"). For clean, non-fading signals our synthetic SNR is the same
quantity.

**Limitations.** How each side *estimates* signal and noise from real
audio differs, and matching them remains a calibration item (backlog).

## A.6 Signal detector

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

All neighborhoods are stated in Hz and converted to bins at the point of
use with lround(Hz/Δf): 47 Hz → 2 bins, 23 Hz → 1 bin at 23.44 Hz.

Receiver audio (A.1, "Receiver audio", step 6): with a passband (`DetectorConfig::band_lo_hz`, `band_hi_hz`, from
`EngineConfig::passband_lo_hz`) the floor's median, the candidates, the followed peaks and the local floor read only the bins
whose centers lie within it; everything below holds within it. Without one (I/Q), the whole span.

- **Averaging.** Per bin, in linear power (FS²), one update per frame:
  P̄ ← P̄ + a·(P − P̄), a = max(α, 1/m), α = 1 − exp(−t_hop/τ) = 0.0211,
  τ = **1 s** (heuristic), m the frame count (a plain running mean for the
  first ~47 frames). Same noise variance as a ~94-frame boxcar (derived).
  Bins are never merged. Then everything is in dB.
- **Noise floor.** The median of the averaged spectrum over all N bins,
  every frame, one number for the whole span (heuristic).
- **New tracks.** A bin is a candidate if its average is ≥ **6 dB** above
  the floor (dB SNR per bin) and it is the maximum within **±47 Hz** (ties
  to the lower bin). It must be seen in every frame, moving ≤ 23 Hz per
  frame, for **0.5 s**; nothing is detected in the first 1 s. A peak whose
  interpolated frequency is within the **channel distance D_ch = 47 Hz** of
  an existing track's current frequency belongs to that track. All
  heuristic.
- **Frequency.** Parabolic interpolation in dB over the peak bin and its
  neighbors, offset clamped to ±½ bin.
- **Following (default path).** Every frame, before its level is read,
  each track moves to the strongest bin that is a peak by the birth rule,
  ≥ 3 dB above the floor, with interpolated frequency within D_ch of the
  track's current frequency; with none, it holds. So one track follows a
  drifting station, or moves to an answering station within 47 Hz. D_ch
  ≈ the Hann main lobe's half-width 2/(42.7 ms) = 46.9 Hz; heuristic (owner,
  2026-09-29).
- **Existing tracks.** Level = maximum over ±23 Hz of the track's current
  peak bin; active while ≥ **3 dB** above the floor (dB SNR per bin,
  6 dB minus 3 dB of hysteresis); dies after **10 s** inactive. Heuristic.
- **Cap.** At most **400** tracks (`DetectorConfig::max_tracks`); a stronger new candidate replaces the
  weakest (heuristic, a CPU guard).
- **Envelope path** (with the Envelope decoder): frequency fixed at
  birth; a peak less than 3 bins (70 Hz) from a track's bin belongs to it.
- **Oracle mode** (benchmark only) bypasses the detector and opens a
  channel at each labeled frequency, rounded to the nearest bin, for the
  whole recording.


**Derivations.**

- **dB and linear.** The detector converts each bin back to linear power
  (FS²), averages in linear, and converts the average to dB. Averaging
  noise power in dB would bias it about 2.5 dB low (the mean of the
  logarithm of exponentially distributed power is 2.51 dB below the
  logarithm of its mean). Everything after averaging is done in dB, which
  is correct for each use: thresholds are ratios to the floor, so comparing
  dB differences is the same as comparing linear ratios; the median is
  unchanged by any monotonic transform, so the median of dB values is the
  dB of the median; parabolic peak interpolation works better on log
  power: the Hann main lobe is closer to a parabola in dB than in linear
  power.
- **Why average, and how much.** A keyed signal is on only about half the
  time; averaged over many elements it looks like a steady carrier about
  3 dB below its key-down power, so detection doesn't depend on catching it
  key-down. A single frame's noise power in a bin is exponentially
  distributed (standard deviation equal to its mean). An exponential
  average has the same noise variance as a plain (boxcar) mean over
  (2 − α)/α ≈ 2τ/t_hop ≈ 94 frames (2 s), cutting the relative fluctuation
  to about 1/√94 ≈ 10% (≈ ±0.45 dB). Even the largest of 8192 such bins
  stays well under the 6 dB detection threshold (roughly 4 standard
  deviations, 1.5 dB above the mean noise power), so noise alone almost
  never creates a track. The cost is latency: a new station takes about
  0.5–1.5 s to become a track (averaging plus the 0.5 s persistence), and a
  track outlives its station by several seconds while its average decays.
- **How long the average takes to forget a station.** After a station
  stops, its contribution to P̄ decays as exp(−t/τ). The track stays alive
  while its level is ≥ 3 dB above the floor, i.e. until the leftover
  signal power falls to about the noise power. Starting from an averaged
  SNR per bin of R (a linear power ratio), that takes about t = τ·ln R: for
  27 dB SNR per bin (R = 500), 6.2 τ = 6.2 s. (A straight dB slope of
  4.34 dB per τ gives (27 − 3)/4.34 = 5.5 τ, but that ignores the noise
  added to the leftover signal.)
- **The floor's bias.** For averaged noise the median is essentially the
  mean: the averaged power is close to Gaussian, and a simulation of this
  filter on exponential noise puts its median 0.02 dB below its mean (less
  than 0.1 dB). For a single, unaveraged frame the median of exponentially
  distributed noise power is ln 2 = 0.69 of its mean, 1.6 dB low; that is
  not the case here. Signals occupy far fewer than half the bins, so they
  don't move the median.
- **Why neighboring bins come up at all.** Averaging is per bin and never
  merges bins. Neighbors enter only the decision "is this a new station?"
  (the ±47 Hz peak rule on both paths; then the attribution rule, which
  differs by path: the 3-bin rule on the Envelope path,
  `Attribution::Bins`, and the channel distance D_ch = 47 Hz between
  interpolated frequencies on the default Matched path,
  `Attribution::Distance`), the level of an existing track (its bin ±1)
  and, on the Matched path only, which peak a track follows. These rules
  undo spreading: one station puts power in 2–4 adjacent bins because of
  the Hann window's main lobe, its position between bins, and its keying
  sidebands. Without them, one station would become several tracks. Larger
  bins instead would be worse on two counts: noise per bin grows in
  proportion to bin width (a 3× wider bin gives 10·log₁₀3 = 4.8 dB lower
  SNR per bin for the same signal), and two stations closer than a bin
  could no longer be told apart.
- **Hz to bins.** The rules are stated in Hz (`DetectorConfig`
  `peak_radius_hz`, `candidate_step_hz`, `level_radius_hz`) and converted
  at the point of use with `std::lround(Hz / Δf)`, so a different bin width
  keeps their width in Hz (the 3-bin rule of `Attribution::Bins` is still
  counted in bins): 47 Hz rounds to 2 bins and 23 Hz to 1 bin for bin
  widths from 18.8 to 31.3 Hz, which covers every usual rate (8, 11.025,
  32, 44.1, 48, 96, 192 and 768 kHz give 20–31.25 Hz bins with
  `choose_fft_size`), so the Envelope path stays bit-identical to milestone
  1 there; at rates whose bins are wider than 31.3 Hz (for example
  33–40.9 kHz) the peak neighborhood rounds to 1 bin (nothing rejects such
  a rate).
- **Drift on the Envelope path** (frequency fixed at birth): the track's
  level is taken over ±1 bin, so a drift of up to about ±1.5 bins (±35 Hz)
  costs at most 1.42 dB of level (scalloping). Beyond that the loss grows
  fast (from the Hann response, for a steady tone): 6 dB at ±2 bins
  (±47 Hz), 15 dB at ±2.5 bins (±59 Hz). Whether the track survives depends
  on how far above the 3 dB keep-alive level the station was. Once the peak
  is 3 or more bins (≥ 70 Hz) from the track's bin, it can also be born as
  a second track. The channel filter is flat (within 0.01 dB) to ±30 Hz and
  only 1.2 dB down at ±100 Hz (measured, A.7), so the decoder would
  tolerate more drift than the track does.
- **Drift on the Matched path.** Each track follows its own spectral peak,
  so a drifting station keeps one track and its level is read where it now
  is; the decoder re-centers within ±12 Hz of the track's frequency
  (section 7), and the engine reports the channel center plus the
  decoder's estimate. The channel itself does not move; the decoder's NCO
  covers ±75 Hz around it. A 1 s average of a ramp lags ḟ·1 s.
- **Why D_ch = 47 Hz.** About the half-width of the detector's Hann main
  lobe, 2/T_w for its 42.7 ms window (46.9 Hz); a peak closer than that to
  a station can be that station's own spread. Stated in Hz, it does not
  change with the FFT size. One distance decides, on the Matched path,
  which station each channel follows; the detector alone decides:
  (1) following, (2) attribution (one peak farther than D_ch can become a
  track of its own), (3) the channel's tracker fine-tunes within ±12 Hz of
  the detector's frequency for its track, which the engine passes before
  every channel block. So in a QSO turnover within D_ch, when the
  detector's peak moves to the answering station, the decoder's anchor and
  NCO move there, and back; the channel itself (its center, the bin
  nearest the track's birth frequency) does not move. Channels are never
  merged.
- **The cap's scale.** The physical ceiling is set by the attribution
  rule, about fs / D_ch = 192 000 Hz / 47 Hz ≈ 4090 tracks at 192 kHz on
  the default Matched path, and fs / 70.3 Hz ≈ 2730 with the Envelope
  path's 3-bin rule (3 × 23.4 Hz); a busy contest can put more than 100
  stations in 192 kHz.

**Provenance.**

- τ = 1 s: heuristic, a round number that seemed a sensible compromise. It
  *should* be derived from three requirements: a false-alarm rate (how
  often the largest of N noise bins crosses the threshold), an averaging
  time covering several characters at the slowest speed of interest (so
  the duty cycle averages out), and acceptable detection latency (backlog,
  with a comparison against a boxcar mean). The decay time was measured
  once, while writing the engine test `EventsFollowTrackLifecycle`
  (recorded in a comment there, not asserted by any test): a 20 dB SNR
  (500 Hz) station's track died 7.8 s after its last mark with a 1 s
  timeout, i.e. about 6.8 s of decay.
- The thresholds (6 dB, 3 dB), the ±47 Hz and ±23 Hz neighborhoods, the
  23 Hz candidate step, the 0.5 s persistence, the 1 s detection warm-up
  and the 10 s timeout: heuristic. The milestone-1 rule (a peak less than
  3 bins, 70 Hz, from a track's bin) is still selectable
  (`Attribution::Bins`) and is what the Envelope path (`--decoder
  envelope`) uses.
- Frequency accuracy: measured, a station at +1000.0 Hz is reported at
  +999.8 Hz (typically accurate to a few Hz).
- Only slow drift is in scope (owner, 2026-09-29): simulated at 1 Hz/s, one
  track, the reported frequency 1.49–1.63 Hz behind the carrier and the
  track's own 0.94–1.23 Hz behind (the 1 s average's lag ḟ·1 s, derived).
- D_ch = 47 Hz: heuristic (`EngineConfig::channel_distance_hz`; owner
  decisions 2026-09-29, "option 1"). Simulated (plan
  `docs/plans/2026-09-27-milestone-2a-benchmark-and-front-end.md`,
  2026-09-29; A at S₅₀₀ = 15 dB, 25 WPM; B answering at 18 WPM, its level
  in dB re A's key-down power; 30 seeds each): within D_ch (0–40 Hz) at
  −6 dB or stronger, A's channel followed B, decoded it and came back, with
  one channel; 60–200 Hz away B had its own channel, decoded in 30 of 30
  from −6 dB up; channels were never merged. The suite's view of it: 2a
  record, section 8.3 (group H).
- The cap of 400 (`DetectorConfig::max_tracks`, a config parameter not yet
  exposed to users): heuristic, A.9b.

**Limitations.**

- **The floor is global:** one number for the whole span. Fine for the
  flat synthetic noise, but a real SDR's passband is not flat (it rolls off
  toward the band edges), and there is often a spike at 0 Hz (DC offset).
  Where the local noise is above the median, noise crosses the threshold
  more easily (false tracks); where it is below, weak stations are harder
  to detect and their SNR reads low. A local floor now also guards a new track on the segmental path (A.9b). The backlog has a local floor as a
  candidate.
- **Pauses and track lifetime, by accident, not design.** A station that
  pauses keeps its track while the pause is shorter than the average's
  decay time plus the 10 s timeout: roughly 16–17 s for a 20 dB SNR
  (500 Hz) station, longer for stronger ones. Neither number was chosen
  with pauses in mind. Within that time the same track, channel and
  decoder continue, so the decoder keeps its speed estimate. After a
  longer pause the track has died; when the station resumes it becomes a
  new track with a new decoder, which starts again from 25 WPM.
- **Retune delay.** The detector's peak moves to an answering station only
  when its 1 s power average overtakes the first station's decaying one:
  1.3–1.8 s into B's over at 10–25 Hz, 2.3 s at 40 Hz and −10 dB
  (simulated; 2.6 s after A's last mark derived at −10 dB). It matters only
  when the answering station is on a different frequency from the one the
  channel is tuned to (a station that pauses and resumes on its own
  frequency loses nothing). Median characters of B lost at the start of its
  over: 0 at 10 Hz; at 25, 40 and 50 Hz, 1, 3 and 3 at −10 dB, 0, 1 and 2
  at −6 dB, 0 at 0 and +6 dB (simulated).
- **A neighbor 60–70 Hz away at A's level or stronger** leaks through the
  matched filter's first sidelobe (−18.7 dB relative to a centered station
  at 60 Hz and K = 58; −19.6 dB at 70 Hz through the 16 ms acquisition
  filter; derived), is keyed in fragments and corrupts the speed estimate:
  A's next over exact in 6 and 0 of 30 at 60 Hz, 0 and +6 dB (its last
  three words intact in 26 and 30; simulated). The fix belongs in the
  filter's design.
- **Oracle mode** (benchmark only) has no detector, so the anchor is fixed
  at the labeled frequency the oracle channel was opened for, and the
  tracker covers ±12 Hz around it: a station that drifts more than 12 Hz
  from its label, or a QSO's answering station more than 12 Hz from the
  label, cannot be followed there; the benchmark marks such oracle rows as
  not meaningful for the Matched decoder (A.11).
- **Two tracks can converge on one peak (possible; derived from the code,
  not observed).** Following (`SignalDetector::follow_peaks`) moves each
  track to the strongest qualifying peak within D_ch of its own frequency
  without checking whether another track already holds that peak, and
  channels are never merged. Two tracks born just over D_ch apart (for
  example stations at the crowded group's 50 Hz spacing) could both move
  onto one station's peak if the other station falls silent and its
  track's frequency lies within D_ch of that peak (a keyed station's
  interpolated frequency moves from frame to frame; by how much has not
  been measured); they would then follow the same station, with two
  decoders printing the same text, until one dies. No benchmark run has
  been checked for it: the crowded group's Matched runs report 0 false
  tracks (all 12 recordings, 3 seeds), but that count would not show it,
  since each converged track was matched to its own label by its birth
  frequency, the only frequency the results record. Group H's drawn QSO at
  53.9 Hz may be a case (A.11, "QSO regimes"). Backlog: "Tracks converging
  on one peak".

**Oracle mode and recorded channels (benchmark tooling).**
`EngineConfig::oracle_frequencies_hz` (`kz4ap-bench --oracle`) bypasses the
detector: a channel is opened at each given frequency, rounded to the
nearest FFT bin, from the first sample, and stays open to the end. It
measures the decoder apart from detection, including below the detector's
threshold (roughly S₅₀₀ = 0 dB for a keyed station), and leaves the station
up to ±½ bin (±11.7 Hz) off its channel's center, the worst case for
frequency re-centering. Normal operation never uses it. `kz4ap-bench
--record-channels DIR` (with `--oracle`) copies each oracle channel's
stream to a file through `Engine::set_channel_tap`, as the channelizer
delivers it and before the decoder sees it; the tap only observes (the
decoded text is the same with or without it, tested). Without `--oracle`,
`--record-channels` records every channel the detector opens, from its
first block to its track's death, with the detector's frequency for the
track at every block (`ChannelBlock::anchor_hz`, the value the engine
already hands the decoder as its anchor before each block: the labeled
frequency in oracle mode; with `--decoder matched` and no oracle, the
detector's current frequency for the track; with the Envelope decoder and
no oracle, which never updates it, the track's birth frequency). Benchmark
tooling only; it changes no signal processing. File formats: A.11,
"Recorded channel streams".

### The segmental path's detector (`apply_path_defaults`)

**Exact form.** `apply_path_defaults(EngineConfig&)` sets, for `FrontEnd::Segmental`, the values below; the engine applies it
unless `EngineConfig::as_given` (a benchmark variant: `kz4ap-bench` and `kz4ap-calls` take `--detector NAME=VALUE`, applied over
it). On every path it sets `attribution_distance_hz` = `channel_distance_hz` first.

- **DC blocker** (`EngineConfig::dc_block_s` = 10 s; `Engine::process_hop`, before the spectrum and the channelizer): d starts at
  0 FS; per sample d ← d + α(x − d), y = x − d, α = 1 − exp(−1/(τ fs)), in double precision. From the K-th sample of a run of consecutive x = 0 + 0j
  exactly on, K = `kFillRunSamples` = 64 (types.hpp), y = 0 and d is unchanged; the run's first K − 1 samples, and every shorter
  run, pass as any sample (y = −d) (since `sample-count-1`: a radio's filler for skipped samples is missing data, and so reaches
  the spectrum, the hiss estimate and the channels as exact zeros; A.9b, "Gaps in the radio's stream"). It runs in oracle mode too: oracle
  channels read the blocked input.
- **The detector's spectrum** (`DetectorConfig::fft_factor` = 4): a second `SpectrumAnalyzer(fs, 4N, 2N, decibels = false)`,
  fed every hop, not made in oracle mode; the detector reads its frames only (`power_fs2`), the band's frames going to the hiss,
  the leak floor and the display as before. Its frames come every 4th hop.
- **Neighborhoods:** `peak_radius_hz` 12 (2 bins), `level_radius_hz` 6 (1 bin), `candidate_step_hz` 6 (1 bin),
  `follow_radius_hz` 12 (a track's peak within 12 Hz of its frequency, a drift of up to 140 Hz/s; 0 elsewhere, meaning D), `attribution_distance_hz`
  D = 30 Hz (a new peak within D of a track belongs to it; one track per peak within D; holds of radius D).
- **Threshold** 7 dB over the band's median, the local floor's test the same 7 dB; hysteresis 3 dB. `floor_every_frames` 2.
- **Prominence** (`prominence_db` 6, `prominence_radius_hz` 150; `SignalDetector::is_peak`): for each side, walking out from
  bin i up to 150 Hz, the lowest average so far, L; at the first bin above P_i, the peak fails if P_i < 10^0.6 L. No higher bin
  within the radius: no condition from that side.
- **Sidebands** (`sideband_db` 10, `sideband_mirror_db` 3, `sideband_radius_hz` 150): for each side, c = the highest bin within
  150 Hz; if P_c ≥ 10 P_i (10 dB), m = 2c − i and M = max(P_{m−1}, P_m, P_{m+1}); the peak fails if M ≥ 10^−0.3 P_i. Both
  tests apply to new peaks and to the peaks a track follows.
- **DC guard** `dc_guard_hz` 0 (none).
- **First retirement open** (`EngineConfig::first_retirement_open` 2; `SignalDetector::retire`'s `first_open`): the first
  retirement within D of a place, among holds not forgotten (120 s open), records the place with no hold and counts toward no
  region; the next one there closes it as a first hold (8 s, doubling).

**Derivations.**

- **The blocker's response.** H(z) = (1 − α)(1 − z⁻¹) / (1 − (1 − α) z⁻¹). For f ≪ fs, |H|² = f² / (f² + f_c²), f_c =
  α fs / 2π = 1 / (2π τ) = 0.0159 Hz at τ = 10 s (α = 5.2 × 10⁻⁷ at 192 kHz); at fs/2, |H| = 2(1 − α)/(2 − α) = 1 − α/2.
- **What it does to a keyed station near 0 Hz.** A station of key-down amplitude A, keyed a fraction m of the time, at f: the
  average d holds its carrier line m A attenuated by 1/√(1 + (2π f τ)²), and y = x − d leaves that much in its key-ups and takes
  it from its marks. At τ = 1 s that is −16 dB re m A at 1 Hz and −1.4 dB at 0.1 Hz; at τ = 10 s, −36 dB at 1 Hz and −16 dB at
  0.1 Hz. So the band a blocker spoils shrinks as 1/τ, and a radio's offset takes about τ to leave (a change in it likewise).
  Started at the first hop's mean, the noise of that mean (σ/√(N/2), 6 × 10⁻⁴ FS at 48 kHz) stays at 0 Hz for about τ, 20 dB
  below a station of +10 dB S500: hence the start at 0.
- **The fine spectrum.** Bins fs/4N = 5.86 Hz at every usual rate (N scales with fs, A.2); window 4N/fs = 170.7 ms; hop 85.3 ms;
  ENBW 1.5 bins = 8.79 Hz; the main lobe's half width 2 bins = 11.7 Hz, hence the peak radius. α_d = 1 − exp(−85.3 ms / 1 s) =
  0.0818, a boxcar of (2 − α_d)/α_d = 23.4 frames, a plain running mean for the first 1/α_d = 12 frames (1 s). White noise's averaged power then has a relative standard deviation of about
  1/√23.4 = 0.21 (Hann frames overlapping by half are nearly uncorrelated in power), against 0.10 on the band's bins: the 7 dB
  threshold, 5.0 times the mean, stands about 19 standard deviations above it, so flat white noise alone does not cross it.
- **Why the band's bins hid a neighbor.** Hann's response at x bins, (sin πx / πx)² / (1 − x²)², at 60 Hz (2.56 bins) from a
  neighbor 10 dB stronger: the bin between them, 13 Hz (0.55 bins) from it, reads it −1.8 dB re its peak, 8 dB above the station's own
  peak (derived); with the peak radius of ±47 Hz the station is never a local maximum.
- **Sideband symmetry.** A keyed carrier is A(t) cos(2π f_c t + φ) with A real; its power spectrum is |Â(f − f_c)|² +
  |Â(−f − f_c)|², and |Â(−ν)|² = |Â(ν)|² for a real A: symmetric about f_c. A train of dots, period 2T, is a square wave whose
  Fourier series holds the odd harmonics k/(2T), amplitude ∝ 1/k: lines at ±(2j + 1)/(2T) (41 and 69 Hz at 33 WPM), which on the
  fine bins stand clear of the carrier's lobe. Chirp (a frequency step at key-down) breaks the symmetry.

**Provenance.** Decision log, 2026-11-04. Measured on the Linux machine, the detector's path, against `main`'s detector:
review 5's pairs (wanted +10 to +40 dB S500, neighbor 40 to 300 Hz, −10 to +10 dB re wanted), review 7's stress cells, E2 of
DEV2 seeds 1 and 2, det-1's own cells (a carrier or a keyed neighbor there first, 20 to 150 Hz, −10 to +20 dB re wanted;
jittered grid), the contest and band recordings, and real30 and live2.

- Factor 4: tried 1, 4 and 8. 8 (2.93 Hz bins, 341 ms) opened 4 times the tracks on real30 and lost true calls on the contest
  (213 against 219). Heuristic, chosen by measurement.
- 12, 6, 6 Hz: heuristics, not varied; the 12 Hz peak radius from the main lobe's 11.7 Hz half width (derived), the 6 Hz
  level radius and candidate step half of it.
- D = 30 Hz: tried 47, 30 and 20 Hz. 20 Hz read the same within 0.005 on the pairs and E2 and opened 10% more tracks on real30.
  Heuristic.
- Follow radius 12 Hz: the peak radius; one setting, not varied apart from D. Heuristic.
- Threshold 7 dB: tried 6, 7, 8 dB; the test sets read the same at all three; real30 opened 2 325, 1 711 and 1 492 tracks (no
  first-open rule). Heuristic. A keyed carrier at 22 WPM, +10 dB S500, read 15.7 to 17.3 dB per band bin and 20.9 to 23.2 dB per
  fine bin over 8 to 16 s (measured; dB re the band's median), so 7 dB on fine bins is the more sensitive threshold.
- Prominence 6 dB over 150 Hz: tried 6 and 8 dB, radii 47 and 150 Hz. Heuristic. A neighbor's sideband pair measured 3.6 to
  4.5 dB of prominence, a station 60 Hz beside a neighbor 10 dB stronger 9.8 dB.
- Sideband 10 dB, mirror 3 dB, 150 Hz: one setting. Without it, strong stations at 26 to 36 WPM opened tracks in pairs at
  ±50 to ±75 Hz: on the contest of 280 stations about 70 such tracks, 354 in all; on the band of 100, 207 tracks. The variant
  with it (and with D = 30 Hz and the follow radius) opened 312 and 100.
- First retirement open: tried none, quiet only and any. Quiet only read the slice as none did; any, against quiet only on the
  whole detector's path of seeds 1 and 2: A2 −0.0010, B2 −0.0013 (95% intervals clear of 0), no group worse, for 27% more
  channel-seconds on real30 and 48% on live2 than none.
- DC blocker 10 s, starting at 0: tried 1, 10 and 30 s, and the first hop's mean as the start. At 1 s F2 on the oracle path read
  0.1027 against `main`'s 0.0895 (its station starting at 0 Hz and drifting: 57 edits of 99 against 0), with the first hop's start
  0.1018 at 10 s and 0.1081 at 30 s; started at 0, 0.0898 at 10 s and 0.0894 at 30 s, the detector's path 0.0888 and 0.0885.
  On real30, tracks within 100 Hz of the center held 783, 950 and 1 400 channel-seconds at 1, 10 and 30 s. Heuristic, chosen by
  measurement. With no DC guard the stations the test set places near 0 Hz read as on the oracle path (E2's index 8: 0 to 285
  edits, the oracle's 0 to 293).
- `floor_every_frames` 2: heuristic, for CPU.

**Limitations.**

- **CPU:** the second analyzer and the detector on 4 times the bins, and more tracks (below). Measured on the Linux machine,
  one thread each, `main` beside `det-1`: per channel-second real30 6.04 to 6.37 ms, live2 6.60 to 6.97 ms, the contest 3.05
  to 3.12 ms; fixed cost on real30 13.3 to 20.7 ms per s of stream (spectrum 6.1 to 11.7, detector 1.9 to 2.9); all CPU per
  s of stream real30 73 to 121 ms, live2 294 to 603 ms, the contest 252 to 282 ms.
- **More tracks on real recordings.** real30's tracks 1 159 to 2 225 and channel-seconds 21 671 to 34 249, live2's 241 to 473
  and 2 758 to 5 363: the finer bins see weak signals and spurs the decoder cannot read, a retired place's second chance opens
  another, and each costs a track until the judge retires it.
- Stations closer than D = 30 Hz share a channel, as before at 47 Hz. At 20 to 45 Hz the decoder reads a station badly beside an
  equal or stronger neighbor even when told its frequency.
- Beside a keyed neighbor 20 dB or more stronger at 60 Hz (on the test set's cells; about 30 dB in review 8's single case, A.8e)
  the neighbor's skirt fills the valley and the station fails the prominence test.
- The sideband test can delay or block a real station whose mirror image about a much stronger station holds another station
  at about its level. Measured (review 8, 48 kHz): W1AW at 1 000 Hz and VE3XYZ at 1 300 Hz, both +15 dB S500, either side of
  K9ZZ at 1 150 Hz, +12 dB re them: VE3XYZ's track was born at 8.3 s, against 1.7 s with the test off or with VE3XYZ at
  1 330 Hz, and its first "CQ DE VE3XYZ" was lost; 100 Hz either side of a neighbor +15 dB re them, neither got a track in 24 s
  (both read junk there without the test). How often a band holds that geometry is not measured.
- A chirping strong station's sidebands are not symmetric and may open tracks; the generator has no chirp.
- The blocker spoils a keyed station within about 0.02 to 0.1 Hz of 0 Hz (review 8: text lost after about 10 s at 0 Hz, partly at
  0.02 Hz, whole from 0.1 Hz), and a radio's offset, or a change in it, takes about 10 s to
  leave: a strong one opens a short track at the center at the start. Without the guard, real30's raised noise within about
  ±100 Hz of its center (about +3 dB, measured) opens short tracks there that the judge retires (64 tracks, 950 channel-seconds
  in 30 min).

### Copies of a neighbor (segmental path; `Engine::is_copy`, `keying_coherence.hpp`)

**Exact form.** `apply_path_defaults` sets `EngineConfig::copy_window_s` = 6 s for `FrontEnd::Segmental`; the test runs only on the
detector's path with `judge_tracks`, never in oracle mode.

- **What each channel keeps.** After each live block (21.33 ms: 32 channel samples at 1 500 samples/s; not a replay's),
  `SegmentalDecoder::block_envelope_fs2` is the mean of e_k² over that block's envelope samples at the leading stream (8 at m = 1,
  Δ = 2.667 ms), FS², and `block_noise_fs2` that stream's hiss, N₀ × σ_y²/N₀ (74.50 Hz at m = 1, 26.0 Hz at m = 3), FS², without
  the leak floor. The engine keeps the last n = round(6 s / 21.33 ms) = 281 values (`EnvelopeHistory`, numbered by the block's
  place in the stream; a block missed starts it again) and the latest hiss σ_W².
- **When.** At each channel's once-a-second verdict, before the judge's (`judge_channels`).
- **Against what.** Each other channel S with: a lower track id (older; `copy_older_only`), `TrackJudge::proven`
  (`copy_source_proven`), |f_S − f_W| ≤ 150 Hz (`copy_radius_hz`, the detector's frequencies), L_S − L_W ≥ 15 dB
  (`copy_level_db`, the detector's levels, dB re its floor per fine bin), and both histories full and ending at this block.
- **The test.** x = e less the mean of m = round(0.5 s / 21.33 ms) = 23 blocks around it (centered, slid inward at the window's ends;
  `copy_detrend_s`); ē the plain means over the window.

  ρ = Σx_W x_S / √(Σx_W² Σx_S²),  β = Σx_W x_S / Σx_S²,  own = (ē_W − E) / E,  E = β ē_S + σ_W².

  W is S's copy when ρ ≥ 0.5 (`copy_rho`), β ≤ 1 (`copy_gain_max`) and own ≤ 0.25 (`copy_own_snr_max`; negative turns the
  condition off). An unknown hiss (σ_W² not yet positive) is never a copy.
- **Then.** W retires as `TrackEnd::Copy`, hold 0 s: `SignalDetector::retire` keeps no record, and a peak there may open a track at
  once. Its text stays in its row; a row not yet shown is dropped, as a merged one's, unless it holds text not heard from a
  neighbor (`TrackTable`; "A neighbor's text", below).

**Derivations.**

- **A copy's ρ.** W's channel hears S through g = |H_ch(Δf)|² |H_f(Δf)|², the channel and front filters at the offset Δf. Its
  envelope power per sample is |√(g P) k + n|², k ∈ {0, 1} S's key (key-down a fraction d of the time), n complex Gaussian of power
  σ²: E[e² | k] = g P k + σ², Var[e² | k] = σ⁴ + 2 g P k σ². With S = g P / σ² (the copy's key-down SNR at W's filter), S's
  envelope taken as its key and q independent noise values averaged in a block:

  ρ = S √(d (1 − d)) / √(S² d (1 − d) + (1 + 2 S d) / q),  = S / (S + 2) at d = ½, q = 1:

  0.33 at S = 0 dB, 0.5 at +3 dB, 0.83 at +10 dB (derived; the unit test checks −6 to +10 dB within 0.02). A block averages 8
  samples of a filter about 4.5 samples long at m = 1, so q is about 2 (an estimate), which raises ρ at a given S.
- **An independent station's ρ.** Mean 0, standard deviation 1/√N for N independent values (derived; the unit test, 300 and 3 000
  values, within 15%). For keyed signals N is about the number of elements in the window (an estimate): PARIS is 50 dots long and holds 28
  elements, so about 70 in 6 s at 25 WPM, 1/√N = 0.12, and ρ = 0.5 stands about 4.2 standard deviations above it.
- **The high-pass.** Callers who start together after a CQ share a step. With the plain mean, two independent keys silent for
  5 s of 8 and then keyed at d = ½ give ρ = (3/8 × ¼ − (3/16)²) / (3/8 × ½ − (3/16)²) = 0.385 (derived); less the 0.5 s moving
  mean only the blocks within about ±0.25 s of the step keep it (unit test: under 0.15).
- **β ≤ 1.** For a copy β = g, and g ≤ 1 since the two channels' filters are alike and S sits at its own channel's center, where
  they are flat (derived). A strong channel whose station is silent hears the weaker W at g′; read the other way, W on S, that is a
  gain of 1/g′ > 1.
- **own.** For a copy ē_W = g ē_S + σ_W² in the linear model, so own = 0 at any SNR (derived; exactly −β σ_S² / E, since ē_S holds S's own hiss σ_S², slightly negative and negligible for a
  strong S); a station of W's own adds its mean
  power, and own is its SNR against the leak and hiss together.

**Provenance.** Decision log, 2026-11-15. Measured on the Linux machine against `main` (a34069e), scratch tables in `build/det2`,
not committed.

- **The cause** (the owner's recording of 2026-11-04, `--mirror`, its tracks 7, 533 and 645, at 9 847, 9 897 and 9 790 Hz from the
  center): track 7 is K4TZ, a CWT runner, 39.2 dB re the floor per fine bin. Over 12 to 87 s, K4TZ alone, its averaged spectrum
  stands −19.2, −21.7, −23.1 dB re its peak at −41, −47, −53 Hz and −21.4, −22.7, −23.8 dB at +41, +47, +53 Hz (symmetric within
  1.3 dB), −24.2 and −23.2 dB at ±70 Hz: a skirt with no peak, which neither the prominence nor the sideband test lets through.
  Track 533 opened at 90.1 s on a caller, its place then 39.6 dB re the floor, 0.8 dB above K4TZ's (K4TZ silent): a real
  station, by the prominence and sideband tests rightly. Track 645 opened at 136.1 s 22.3 dB re the floor, 10.3 dB below K4TZ's
  place and 22.2 dB below the caller's 95 Hz away: the sideband test takes the highest bin within 150 Hz, the caller's, as the
  carrier, whose mirror is empty, so a sideband of K4TZ's or a weak caller passes. Neither was a second chance (no retirement
  within 200 Hz before them). Both then lived to 242 s on the judge's Morse, since their 150 Hz channels and the 12 ms filter
  (its first null at about 83 Hz) hear K4TZ and every caller 40 to 110 Hz away: the same text three times. CW Skimmer spots K5SJC at
  7035.0 kHz calling CQ; at 7029.8 kHz it was, by conjecture, one of K4TZ's callers.
- **Rules tried in order.** ρ alone (≥ 0.5, older only): it retired a real caller keying under a neighbor 8 dB stronger (the unit
  test's pile-up: ρ 0.5 to 0.6, β 0.1) and, on the slice, the pairs went 0.150 to 0.166, E2 0.533 to 0.582, the contest 220 to
  219 true calls. β ≤ 1 alone did not help (β 0.1 there: the leak is real, at about −9 dB re the caller's own channel). The own
  power: on a never-retiring traced run (ρ ≥ 1), 1 666 decisions on copies (the ghost cells below: B silent during A's over) and
  4 302 on stations keying (pairs, stress cells, E2 seeds 1–2, det-1's cells), own's quantiles at ρ ≥ 0.5 were for copies 5%
  −0.02, 50% 0.09, 95% 0.65, and for keying stations 5% 0.15, 50% 0.49: the copies' upper tail is the model's own mismatch (the two
  channels' leading filters differ, so W is not quite a scaled copy of S block by block), largest at high SNR. Of the keying
  stations' would-be retirements, nearly all stood 5 to 25 dB below a neighbor 20 to 60 Hz away; 15 dB removes them all but in
  det-1's cells (0.35% of decisions, against 10.8% at 6 dB, own 0.25) and keeps 74% of the copies' decisions. The source
  proven: det-1's carrier cells (a steady carrier 20 to 30 Hz from a station, there first) read 0.601 to 0.623 without it: a track
  on the carrier, 26 Hz from the station, hears the station's keying, and the only track reading the station, 42 Hz the other side,
  was retired as its copy. Older only: without it (an earlier form, ρ alone) a runner's track (W8CAR, the owner's file) was
  retired as the copy of a louder caller's during the caller's over, and W8CAR got no new track for 70 s, its peak failing the
  prominence test beside the caller's lingering average, while the caller's track read W8CAR's CQs.
- **Values.** own 0.5, 0.25, 0.15 and 0.1: the ghost cells' copied share of A's over 2.0%, 2.6%, 6.0% and 10.8% (the last without
  the source and level conditions); the contest's true calls 219 and 233 (two seeds) at 0.5, 221 and 236 at 0.25, 221 and 237 at
  0.15, against 220 and 236 on `main`. 0.25: heuristic, chosen by measurement. Level 6, 12, 15 dB at own 0.5: det-1's cell of a
  keyed neighbor there first (45 to 60 Hz, 10 to 20 dB re wanted) 0.681 on `main`, 0.945, 0.945, 0.687; 15 dB: heuristic, chosen
  by measurement. ρ 0.3 to 0.7 retire nearly the same decisions once own and the level apply (heuristic). 6 s, 0.5 s, 150 Hz and
  the hold of 0 s: heuristics, not varied; 150 Hz the channel's half width at −6 dB re the passband; no hold since a QSO partner
  answers within a second or two of the end of the over its track was retired in.
- **Simpler rules, measured as baselines** (the owner's question, 2026-11-15): a spacing of 47 or 60 Hz between tracks in place of
  30 Hz (`attribution_distance_hz`), and a level-scaled exclusion (`skirt_exclusion_db` 12 dB, `skirt_exclusion_hz` 30 Hz,
  below). Against the copy test: the spacing loses answering stations (ghost cells: B's call read in 46 and 36 of 60 QSOs at 47
  and 60 Hz, 60 with the test) and real calls (47 Hz: the contest's true calls 220 to 219, f11's 42 to 41, W5XX on N2GZ, all
  confirmed or true; 60 Hz: the contest's 220 to 218 and 236 to 234, w11's 40 to 38, IK6QOP on real30 and N4ZZ on the owner's
  file, confirmed); the exclusion retires the runner's own track while its caller sends (A's track in 59 of 60 QSOs) and loses
  true calls on the contest (220 to 218, 236 to 230) and K4RUM (confirmed) on KC2LRC-2. Neither is kept; both are variants, off.
- **The level-scaled exclusion's form** (`DetectorConfig::skirt_exclusion_db`, off): no track, new or standing, within
  d(ΔL) = 30 Hz × 10^((ΔL − 12 dB)/20) of a track ΔL dB stronger, at most 150 Hz. The 6 dB per doubling of the distance is a keyed
  carrier's 1/f² skirt in power (derived for hard keying), measured on K4TZ's: −18 dB re its peak at 30 Hz, −24 dB at 60, −29 dB at
  100; 12 dB is that skirt at 30 Hz less a 6 dB margin, as the prominence test's (heuristic).

**Limitations.**

- A copy prints for the window, 6 s, after it starts (and its track's replay of 2 s) before it retires: its first words stay in
  its row. A copy whose place is still a peak opens again and retires again 6.5 s later.
- Copies with own above 0.25 stay longer: in the ghost cells 2 of 60 QSOs kept over 10% of A's over, both weak: A at 5.6 and
  10.0 dB S500, the copy at +8.3 and +2.5 dB SNR at B's filter (β −2.8 and −11.5 dB re A's own channel); the first was retired
  after 14% of the over, the second never. At low SNR the noise's share of a copy's mean power makes own uncertain.
- A copy is retired only as an older track's; a runner's track still prints a louder caller's over (the owner's file: K4TZ's
  track reads its callers), though symbol by symbol it is now given to the caller's track once that is proven ("A neighbor's text").
- A station 15 dB or more below an older, proven neighbor within 150 Hz, keying under its leak with little power of its own, is
  retired as its copy (on the slice, det-1's cells only, 45 to 60 Hz, 15 to 25 dB below, where it reads CER 0.7 to 1.0
  anyway); its place stays open.
- CPU (the Linux machine, one thread, `main` and `det-2` side by side): per channel-second +0.01 to +0.16 ms (real30 6.60 to
  6.62 ms, the owner's file 6.29 to 6.45 ms, process CPU), per second of stream −4% to +3% (real30 0.126 to 0.129 CPU-s, the
  owner's file 0.390 to 0.380): the test is about 281 products per pair a second; the copies' channel-seconds it saves pay for it.
- A copy is a second reading of its source's text, through another filter: on KC2LRC-2 a copy 48 Hz from N4BP was the only track
  to read N4BP's "KI4MZC 5NN", and KI4MZC (spotted by the RBN that day, outside the recording's window) is not listed with the test.
- Until it retires, a copy's text is now mostly given to its source (below, "A neighbor's text"), so its row shows little of it.

### A neighbor's text (segmental path; `Engine::attribute`, `DecodedSymbol::heard_from`)

**Exact form.** `apply_path_defaults` sets `EngineConfig::attribute_pad_s` = 0.5 s for `FrontEnd::Segmental`; it runs only on the
detector's path with `judge_tracks`, never in oracle mode.

- **What each channel keeps.** `Channel::heard`, an `EnvelopeHistory` of round(30 s / 21.33 ms) + 1 = 1 407 values
  (`attribute_history_s` 30 s), the copy test's e (FS², one a block at the leading stream), pushed after every live block and after
  each block of the channel's replay, numbered by the block's place in the stream, so that a replay's symbols have their blocks.
- **When.** In `Engine::publish_update`, on the engine's thread after every channel's block, before the text event goes out: every
  symbol of the update's `chars` and of each correction's `chars`, a correction's re-sent symbols again.
- **Against what.** Each other open channel S with |f_S − f_W| ≤ 150 Hz (`attribute_radius_hz`, the detector's frequencies) whose
  history holds the window; proven or not (`attribute_source_proven` false; true, a variant, asks `TrackJudge::proven`).
- **The window.** The blocks b, 21.33 ms each, with ⌊(start_s − 0.5 s)/21.33 ms⌋ ≤ b ≤ ⌊(end_s + 0.5 s)/21.33 ms⌋, clipped to
  those W holds (the newest is the current block); nothing is attributed with fewer than round(0.5 s / 21.33 ms) = 23 blocks
  (`attribute_min_s`), and a word space never is.
- **The test.** `keying_coherence` over the window, as the copy test's (the high-pass's 23 blocks included): ρ, β, ē_W, ē_S, and the
  keying powers K_W and K_S, the mean of x² (FS⁴). S owns the symbol when ρ ≥ 0.5 (`attribute_rho`), K_W < K_S and own = (ē_W −
  E) / E ≤ 0.5 (`attribute_own_max`; negative turns the condition off), E = β ē_S + σ_W², σ_W² W's latest hiss; of several, the one of
  largest K_S. An unknown hiss attributes nothing.
- **Then.** `DecodedSymbol::heard_from` = S's track id; else 0. Neither the decoder nor the judge reads it.
- **The list** (`TrackTable`) keeps every symbol with its times, its `heard_from`, and whether it is left out. A *stretch* is a run of
  consecutive symbols with a `heard_from`, no word space among them; it is left out whole when every symbol of it has a twin in the
  listed row that holds the named track (`shown_by`: the same text, start and end each within `kTwinS` 0.025 s, the twin not left out
  itself), else not at all (`refresh`). It is decided again when the row's text changes, when a row is listed (`now_listed`, every row),
  and when a listed track's text comes, for the rows within 300 Hz and 30 s of it (`kRecheckHz`, `kRecheckS`). A row shows the rest, one
  word space for each stretch left out (none at the start, none beside a space), and a hidden row is listed on `text_evidence` of what
  it would show. A hidden row that ends as `Copy` waits, as a `Faded` one does, when a symbol other than a word
  space has `heard_from` 0; with none it goes at once, as before.
- **The callsign stage** reads every symbol, whatever `heard_from` says (review 18; a variant that skipped a neighbor's whole words was
  removed in `call-prune-1`, A.12). The list does not ask whole words (below, provenance).

**Derivations.**

- **Louder at its own channel.** A keyed station of key-down power P heard by a channel at power gain g = |H_ch(Δf)|² |H_f(Δf)|²
  (Δf its offset from the channel's center), keyed a fraction d of the time, with complex Gaussian hiss of power σ² at the filter's
  output: the envelope power e (FS², section 6) has, per value, variance g²P² d(1 − d) + σ⁴ + 2gPσ² d (derived, as the keying-power unit test's
  comment has it). The key term and the cross term 2gPσ²d both grow with g, and σ⁴ does not depend on it, so at equal hiss and the
  same leading filter K is monotone in g and K_S > K_W ⇔ g_S > g_W (derived; the moving mean takes about the same share from both). A
  channel's g falls with the offset while it lies in the front filter's main lobe (the 12 ms filter's first null is about 83 Hz out;
  beyond it, and between channels whose hiss or leading filter differ, the equivalence can fail): K_S > K_W says the station is nearer
  S's center. Then β = ρ √(K_W / K_S) < ρ ≤ 1: the copy test's β ≤ 1 follows. Of several channels that pass, the one of largest K_S is
  the one centered nearest the station, its own (derived, as above), when that one passes the test at all (below, Limitations).
- **Antisymmetric.** Read from S's side the condition is K_S < K_W: over one window, of two channels at most one gives the stretch to
  the other (derived). Two decoders' symbols of one keying lie within a few ms of each other, so their windows nearly coincide.
- **own** as the copy test's: about 0 while W's own station is silent, at any SNR (derived); a station of W's own adds its SNR against
  leak and hiss. Over a symbol's window, not 6 s, the filters' mismatch spreads it more (A.6, copies' provenance), hence a looser bound, 0.5 set by measurement.

**Provenance.** Decision log, 2026-11-17. The measure is *text shown twice* (A.11): over pairs of proven tracks, symbols printed by
both at the same times, counted shown when the list's rule above leaves neither out. Runs of `kz4ap-calls`, one thread each, ten at
once, on the Linux machine (c18c087, the five real recordings and the generated call sets; scratch tables in its `build/copy2`, not
committed), and on the desktop (the owner's file, and the app on it).

- **The cause** (the owner's file, the copy test on): the app's row at +9 885 Hz from the center, four tracks of K4TZ's callers
  (536, 601, 643, 652, each retired as a copy within 5.6 to 12.3 s), read "E4TID KK4E KK4RE TOM 1 N3 KK4E DON 3654 KK4ETUK4TZ K8WWS
  K: TZ VE3NE VE3NE TOM 1993 N93 LALI 128 TU K4TZ CQ C": the callers' own calls and exchanges, and K4TZ's "TOM 1993" and "TU K4TZ CQ"
  38 to 50 Hz away. K4TZ's own row (track 7) read the callers' "KK4E DON 3654", "VE3NE", "LALI 128" in turn.
- **Standard practice.** Crosstalk detection in multichannel meeting recordings: a stretch on one channel is another talker's when
  the two channels' signals correlate there and the other channel holds it louder (Pfau, Ellis and Stolcke 2001, ICSI meeting
  recorder; Wrigley, Brown, Wan and Renals 2005, IEEE Trans. Speech and Audio Processing). Here the copy test's ρ and own power on a
  symbol's stretch, and K_S > K_W as "louder". CW Skimmer's own rule for this is not documented (not verified).
- **own 0.25, 0.5, 1.0** (the owner's file, sources proven, every attributed symbol counted hidden, the first form): shown twice 747
  (off) to 228, 179, 142; tracks showing it 8 times or more 49 to 15, 7, 3. At 1.0 W4RN's own call ("W 4") was hidden, no other row
  showing it. 0.5: heuristic, chosen by measurement.
- **The twin, and stretches whole.** In the first form every attributed symbol was left out and skipped. On the strong pairs' fresh
  seed that lost UA8B (a true call): its own track, 11 dB re the floor per fine bin, read "CQ CQ DE UA8B UA8B NR 339 339 K" cleanly,
  and its symbols were given to a track 38 Hz away that heard its keying more strongly (K_S > K_W) and read it as junk beside a
  stronger neighbor ("CQ CQLQA8BKA8/NA,63 353 K", its BK run together, then written <BK>): a second reading better than the source's. A stretch is now left out (and skipped, in the stage's
  variant) only where the source holds every symbol of it; UA8B came back. Twins' offsets (the owner's file, symbols attributed with a same-text symbol on
  the source within 1 s): 83% within 10 ms, 86% within 25 ms, 88% within 50 ms (measured); 25 ms is the duplicate rule's (heuristic).
- **Sources any, not only proven.** With the twin rule a source's text must be the same to leave a stretch out, and the list asks the
  source's row to be listed: the owner's file's shown twice 233 with proven sources only, 178 with any (both with the choice by
  highest ρ below; 179 by largest K_S). Any: heuristic, chosen by measurement.
- **The loudest owns it.** Of the first form's choice by highest ρ, a caller 57 Hz below K4TZ on the owner's file (track 655) had
  K4TZ's "TU K4TZ CQ" given to another caller's track, 95 Hz from it, which heard K4TZ too; by largest K_S it goes to K4TZ's, which
  holds it, and the row reads "3 LALI P K".
- **The default, the five real recordings, off to on** (6dd5c49; the engine's text and attributions as at c18c087): shown twice 747 to
  181 (owner), 611 to 193 (W3OA), 556 to 153 (KC2LRC-1), 331 to 102 (KC2LRC-2), 924 to 285 (N2GZ), 68% to 76% fewer; tracks showing it
  8 times or more 49 to 10, 40 to 16, 42 to 7, 28 to 5, 56 to 27. Symbols left out on proven tracks 526, 415, 403, 229, 638, none with
  no shown twin. **What the measure does not see** (A.11): symbols given to a proven neighbor and still shown, on proven tracks,
  301 of 827 (owner), 1 044 of 1 459, 333 of 736, 288 of 517, 819 of 1 457; of them 172, 754, 193, 148, 479 have no symbol of the same
  text on the neighbor within 1 s: the neighbor's keying read otherwise on the weaker row, still shown there. The headline is exact
  twins, not every trace of a neighbor the owner may see. The owner's +9 885 Hz row in the app (desktop): "E4TID KK4E N3 KK4E DON
  3654 K K: VE3NE N93 LALI 128".
- **Stretches, not whole words, in the list:** asking a left-out stretch to be whole words (as the stage's variant does) leaves more
  shown twice: 181 to 265 (owner), 193 to 218, 153 to 163, 102 to 121, 285 to 320. The list keeps stretches (chosen by measurement);
  fragments such as "K K:" stay where part of a word is the neighbor's.
- **Counts reconciled** (review 18's independent count: 181, 526 left out, 0 with no shown twin): c18c087's figures (179, 529, 2)
  came from a measure that did not ask the twin on the source's row not to be left out itself, as `shown_by` does; with that
  condition they are the review's. The review's 171 against 172 (owner) symbols with no same-text symbol within 1 s, and 748 / 191 /
  475 against 754 / 193 / 479 elsewhere, differ at that window's edges (not traced further).
- **Calls** (the RBN judge, A.12): with the stage reading every symbol (the default since review 18) every reported call and every
  field of it is the same with attribution on and off: the owner's file 41 / 21 / 20 (calls / confirmed / unconfirmed), the four 2017
  recordings 417 / 200 / 217, the generated sets 1 077 true and 3 false calls. The stage's skip, a variant, changed fields (A.12); its
  first form also changed five calls, none confirmed (W3OA N4I gone; KC2LRC-2 W6YX, spotted that day, gone and K5X come; N2GZ K4T for
  K4N).
- **0.5 s, ρ 0.5, 23 blocks, 30 s:** heuristics, not varied; ρ the copy test's; 30 s past the decoder's corrections' reach, 20 s.

**Limitations.**

- Per symbol: a word can be split, part shown and part left out (K4TZ's row on the owner's file: "4" and "VE" of the callers'
  KK4E and VE3NE).
- A stretch the source reads otherwise stays on both rows, read two ways; a stretch whose source's row is never listed stays too.
- The loudest passing neighbor is not always the station's own: in a unit scene (a runner, callers 30 and 60 Hz above, tried for
  review 18) the 60 Hz track's copy of the runner went mostly to the 30 Hz track: the runner's track did not pass the test there, or
  did not hold the window (not traced). The list then leaves it out where
  that track's row holds it, so the text shows on the runner's row and on the nearer copy's.
- A correction re-sent after the source's channel closed is not attributed again: what it re-sends shows on W's row.
- The judge (section 10), the callsign stage by default and the benchmark's scores read every symbol: the test set's scores and the
  call list do not change by construction.
- CPU (the Linux machine, one thread, ten runs at once, off and on side by side, process CPU, user and system): 1 475.84 to
  1 469.31 CPU-s over the five recordings' 240 768 channel-seconds, 6.130 to 6.103 ms per channel-second, each recording within
  ±1.3% (owner 6.45 to 6.48 ms, N2GZ 6.47 to 6.39 ms): a symbol's test is about 60 products per neighbor, 2 to 3 symbols a second.
  The app on the owner's file (desktop, 3 threads, full speed): 6.40 to 6.38 ms per channel-second.
## A.7 Channelizer

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

For each track: a channel centered on f_c, the track's birth frequency
rounded to the nearest bin (so the station is within ±11.7 Hz of 0 Hz in
the channel); in effect (1) mix down by e^(−j2πf_c t), (2) low-pass,
(3) decimate by D. The channel opens when the track is born and closes
when it dies; the decoder never sees signal from before the birth. The
channel of Envelope, Matched and the bank does not move; those of viterbi and
segmental follow the detector (below).

- **Decimation.** D = N/64 = **128**, r = fs/D = **1500 samples/s** at
  every 48 kHz × 2^j rate (1378 samples/s at 44.1 kHz). channel_bins = 64
  is heuristic within derived bounds (r/2 above the filter's stopband edge;
  1/r = 0.67 ms ≪ a 20 ms dit at 60 WPM).
- **Computation** (overlap-save): one unwindowed N-point FFT per hop shared
  by all channels; per channel, the 64 bins around f_c times the filter's
  response, a 64-point inverse FFT, the last 32 samples kept (32 samples =
  21.33 ms per hop per channel), and a phase correction for continuity.
  Equal to steps (1)–(3) up to rounding (derived).
- **Channel filter.** Blackman-windowed sinc, linear phase, N/2 + 1 = 4097
  taps (21.3 ms; the most overlap-save allows with an N/2 history, derived),
  unity gain at 0 Hz; standard choice. Cutoff **±150 Hz** at −6 dB relative
  to the passband (heuristic, sized for ~60 WPM keying). Within 0.015 dB
  of the passband to ~39 Hz, ≥ 74 dB below the passband from ~279 Hz; noise
  bandwidth ∫|H|²df = **252 Hz**; group delay 10.7 ms. The constructor
  requires r/2 ≥ cutoff + ½·5.5·fs/taps (derived).
- **Residual offset.** Up to ±11.7 Hz, inside the flat passband. Envelope
  ignores it (magnitude only); Matched re-centers it (below); the bank mixes
  by the detector's frequency (section 8c).

#### Frequency re-centering (Matched decoder only)

`FrequencyTracker`, per channel at r, ahead of the matched filter.

- **NCO:** u[n] = y[n]·e^(−jφ[n]), φ advancing 2π·f̂/r per sample; f̂
  starts at the detector's residual (track frequency − f_c) and is clamped
  to ±75 Hz (heuristic; the channel filter is 0.34 dB down relative to the
  passband there).
- **Discriminator:** on the matched filter's output v,
  z = v[n]·conj(v[n − τ_L r]) rotated by e^(j2πf̂τ_L), so its phase measures
  the station's offset directly (no loop to stabilize, derived);
  τ_L = 8/r = 5.333 ms, unambiguous range ±1/(2τ_L) = ±93.75 Hz (derived;
  the lag heuristic).
- **Average:** Z̄ ← Z̄ + α·p·(z_rot − Z̄), α = 1 − e^(−1/(τ_f r)),
  τ_f = **0.5 s** of key-down weight (p is Matched's posterior, so key-up
  leaves it unchanged). Every 32 samples f̂ ← arg Z̄/(2πτ_L) if the
  average's weight is ≥ 0.6 and |Z̄| > 0.3 × the same average of |z|.
  Heuristic.
- **Fine-tuning around the anchor:** the anchor f_a = detector frequency −
  f_c is set by the engine before every block; an estimate is accepted
  only within **±12 Hz** of f_a, otherwise the average is emptied and f̂
  returns to f_a; if f_a moves more than 12 Hz from f̂, f̂ jumps to it
  (heuristic, owner). The detector decides which station; the tracker only
  fine-tunes.

#### Following the detector (viterbi and segmental only)

`ChannelFollower` (`engine/include/kz4ap/channel_follower.hpp`), one per channel of `FrontEnd::Viterbi` and `FrontEnd::Segmental`, driven by the
engine (`Engine::process_hop`). The other decoders' channels are not followed (plan O2, the coordinator's ruling: the
bank stays the frozen reference, whose replay decodes fixed-bin channel streams; Matched is left as it is), and their
channel streams are bit-identical to the fixed-bin channelizer's (tested, `Engine.OtherDecodersChannelsAreUnchanged`).

- **The detector's frequency f_det** (Hz from the span's center), per channel block of 32 samples starting at
  t₀ = first index / r: on the detector path the detector's track frequency after the hop's frame (the track's own,
  section 6); in oracle mode the label's (plan O3): `EngineConfig::oracle_frequency_tracks[i]`, a list of segments
  (start_s, frequency_hz, drift_hz_per_s, drift_origin_s), f_det = frequency_hz + drift_hz_per_s·(t₀ − drift_origin_s)
  of the last segment with start_s ≤ t₀; without a track, the constant `oracle_frequencies_hz[i]`. f_det is held over
  the block (21.33 ms, the detector's own update interval). The bench gives a single station one segment from 0 s (its
  label's freq_offset_hz at its start_s and its drift from there, the generator's angle 2πft + πḟ(t − start_s)²), and a
  QSO label one segment per transmission from its start_s (the first from 0 s) at freq_offset_hz + the sender's
  offset_hz with the QSO's drift from the QSO's start_s, held through the silence after each over; a per-station label
  of a drifting QSO is refused (its start_s is not the QSO's).
- **Order, per block.** (1) The block, cut at bin c (center f_bin = c·Δf), is shifted (below) with f_det; (2) the coarse
  rule picks the bin for the next block (`Channelizer::set_center_bin`, applied when the next block starts); (3) the tap
  and the decoder receive the shifted block; the decoder's N₀ is read at c; the track's reported frequency is f_det. An
  oracle channel opens at the bin nearest f_det(0).
- **Coarse rule** (`bin_for`): keep c while |f_det − f_bin| ≤ Δf/2 = 11.71875 Hz (Δf = 23.4375 Hz at 48 and 192 kHz;
  derived: within half a bin c is the nearest bin), else the bin nearest f_det (`hz_to_bin`, ties away from zero). No
  hysteresis.
- **Fine shift** (`shift`): y′_n = y_n·e^(−j2πφ_n), φ advancing by (f_det − f_bin)/r cycles per sample (kept in [0, 1)),
  the phasor computed from φ at each sample (cos and sin, so nothing accumulates from sample to sample); one complex
  multiplication per sample.
- **Phase rule at a move.** When f_bin changes from f₁ to f₂ at a block starting at t₀, φ ← φ + (f₁ − f₂)(t₀ − D_g)
  cycles, D_g = (N/2)/2/fs = 1/(4Δf) = 10.667 ms, the channel filter's group delay. Then the total demodulating phase
  seen by the station, 2πf_bin(t − D_g) + 2πφ, is continuous, and between moves it advances by 2πf_det/r per sample.


**Derivations.**

- **Steps.** For a station at center frequency f_c (the track frequency
  rounded to the nearest bin, so within ±½Δf = ±11.7 Hz of it): (1) mix
  down (complex, I/Q) by exp(−j2π·f_c·t), a complex frequency shift, not
  an audio demodulation: the result is still complex I/Q, centered on the
  station; (2) low-pass filter (the channel filter); (3) keep every D-th
  sample. So the channel filter is applied after the shift and before
  decimation, and the decoder receives the filtered stream.
- **Decimation.** D = N / channel_bins = 8192 / 64 = 128 (N = 2048, D = 32
  at 44.1 kHz, r = 1378 samples/s). Its purpose is computational: the
  decoder handles 128× fewer samples, and in overlap-save producing the
  decimated output directly (a 64-point inverse FFT instead of an
  8192-point one) is also cheaper than producing the full rate. It loses
  nothing because the filtered signal has no significant content outside
  the output band: a complex stream at r samples/s represents
  −r/2 … +r/2 = ±750 Hz without folding negative onto positive
  frequencies, and the filter's stopband begins at about ±280 Hz. The
  bounds on channel_bins: r/2 must be at least the filter's stopband edge,
  cutoff + ½·transition width (150 + 129 = 279 Hz with the 258 Hz
  estimate; the code enforces this, below); timing resolution 1/r =
  0.67 ms must be far below the shortest element, a 20 ms dit at 60 WPM;
  channel_bins must be even and divide N (the code rejects anything else).
  64 bins satisfies these with a wide margin.
- **Overlap-save.** One N-point FFT per hop, shared by all channels
  (unwindowed; the N/2 earlier samples of history provide the overlap).
  For each channel, take the 64 FFT bins centered on f_c, multiply by the
  filter's frequency response, and inverse-FFT those 64 bins: selecting
  bins around f_c is the frequency shift; the multiplication is the
  filter; using 64 bins instead of N is the decimation. Keep the last 32
  of the 64 output samples (the rest are corrupted by circular
  wrap-around), then correct a phase term so each channel's phase is
  continuous from block to block. The cost is one large FFT per hop plus
  one 64-point inverse FFT per station, instead of a mixer and filter per
  station per input sample. The result is identical to steps 1–3 up to
  floating-point rounding and the filter response beyond ±750 Hz, which is
  discarded (verified by the unit tests and an independent hand derivation
  in review).
- **The filter's response in frequency** (measured with steady tones
  through the Channelizer, relative to the 0 Hz response; the same values
  follow from the tap formula directly, computed independently in review):

  | offset | 0–30 Hz | 50 Hz | 75 Hz | 100 Hz | 125 Hz | 150 Hz | 200 Hz | 250 Hz | 280 Hz | 290–400 Hz |
  |---|---|---|---|---|---|---|---|---|---|---|
  | response | 0.00 dB | −0.05 dB | −0.34 dB | −1.17 dB | −2.93 dB | −6.02 dB | −18.0 dB | −43.9 dB | −75.5 dB | −79 to −84 dB |

- **Transition band (computed from the taps).** By the Blackman window's
  own criteria, the passband (response within 0.0017 of 1, i.e. 0.015 dB)
  runs to about 39 Hz, and the stopband (at least 74 dB below the
  passband) starts at about 279 Hz: a transition band about 240 Hz wide.
  The usual Blackman estimate, 5.5 / (filter length in seconds) =
  5.5 / 21.3 ms = 258 Hz, is slightly wider, so it is a safe bound. The
  code uses that estimate as ±129 Hz around the cutoff; it puts the
  stopband edge at 150 + 129 = 279 Hz, which matches the computed edge.
  (The computed passband edge sits at 150 − 111 Hz, so the band is not
  exactly symmetric about the cutoff.) The noise bandwidth, ∫|H(f)|² df
  over all f, computed from the taps, is 252 Hz: the bandwidth of the
  noise the decoder sees.
- **Aliasing check.** The channel keeps only bins within r/2 = ±750 Hz of
  its center, so the filter's whole transition band must fit inside that.
  The constructor requires r/2 ≥ cutoff + ½ · 5.5 / (taps / fs)
  (5.5 / (taps / fs) is the Blackman transition width), and throws
  otherwise. With the defaults that allows cutoffs up to about 621 Hz. (It
  used to check only cutoff < r/2, but the cutoff is the −6 dB point, not
  the stopband edge: a 700 Hz cutoff passed that check with its stopband
  starting near 829 Hz.)
- **The filter in time: one dit through it** (a 25 WPM dit, a 48 ms burst
  of carrier, measured by pushing a hard-keyed carrier through the
  Channelizer and measuring |y|). The impulse response lasts
  (N/2 + 1)/fs = 21.3 ms (32 output samples), shorter than the dit. The
  whole dit comes out 10.7 ms late (group delay, (taps − 1)/2 / fs):
  measured 10.66 ms at both the leading and trailing half-amplitude points.
  Because the filter is linear-phase, this is a pure shift: every
  frequency is delayed equally, so the pulse is not smeared asymmetrically,
  and its width at half amplitude comes out exactly 48.0 ms. Decoded
  timestamps include the delay. Each edge rises from 10% to 90% of the
  amplitude in 3.1 ms (measured 3.14 ms; the rule of thumb 0.44/B with
  B = 150 Hz estimates 2.9 ms). The edges ring by about 5% of the amplitude
  on each side of the edge (measured peak 1.052 A after the edge; the
  filter's symmetry puts the same ripple before it): the price of the
  fairly sharp cutoff, small next to the Envelope decoder's thresholds
  (40–60% of the way from space to mark level). What limits timing on the
  Envelope path is its smoothing (section 8): a first-order filter with
  τ = ¼ dit (12 ms at 25 WPM), whose 10–90% rise time is τ·ln 9 ≈ 26 ms,
  eight times the channel filter's.
- **Scaling with fs.** The cutoff is set in Hz and the filter length
  N/2 + 1 scales with fs (N ∝ fs), so the filter's response in Hz is the
  same at every 48 kHz × 2^j rate. (At 44.1 kHz the filter is 23.2 ms long
  and its transition band about 237 Hz.)
- **The cost of a residual offset.** A filter matched to an element of
  duration T_el (noise bandwidth exactly 1/T_el for a rectangular element)
  scales a tone offset by f_off (Hz) by |sinc(f_off·T_el)| in amplitude,
  sinc(x) = sin(πx)/(πx) (from Proakis & Salehi, *Digital Communications*,
  5th ed., eq. 4.5–28; `docs/research/proakis-ook-notes.md`, section 2.7).
  At ±11.7 Hz a dit-matched filter would lose 5.1 dB at 25 WPM and 8.8 dB
  at 20 WPM (signal power, relative to a centered station). So a narrow
  filter needs each station re-centered to a fraction of a bin first: the
  Matched path does this with its tracker ahead of its dit-matched filter;
  the Envelope path does not re-center, which is harmless only because the
  channel filter is wide; the planned narrow second-stage filter would
  need the same re-centering in front of it.

**Derivations: frequency re-centering (Matched).**

- **NCO.** φ runs on through every change of f̂ (the tracker's updates,
  `set_anchor` jumps, `reacquire`); only `reset` sets it to 0. The engine
  starts each new track's NCO at the detector's residual, track frequency
  minus channel center (in oracle mode, 0 Hz: the channel sits on the bin
  nearest the labeled frequency and the tracker must find the rest; its
  anchor is the labeled frequency itself, so it fine-tunes within ±12 Hz
  of the label). Beyond ±75 Hz the channel itself would have to move,
  which the code does not do.
- **Discriminator.** On the narrow-filtered, re-centered stream v[n], the
  product z = v[n]·conj(v[n − τ_L·r]) has phase 2π·(f_off − f̂)·τ_L for a
  station at f_off. Rotating it by e^(j2π·f̂·τ_L) makes it a measurement of
  f_off itself, so the average does not depend on the NCO and there is no
  loop to stabilize (to first order: v averages samples mixed under the
  last K/32 NCO settings while each product is rotated by the current f̂, a
  small coupling while f̂ moves, harmless because τ_f·r = 750 samples is
  much longer than K/2). The lag is configured as 5.33 ms and rounded to
  whole samples, τ_L = 8/r = 5.333 ms, which gives an unambiguous range of
  ±1/(2τ_L) = ±93.75 Hz; it is converted to samples from the physical
  value. The NCO range (±75 Hz) and the fine-tuning range (±12 Hz) must
  both lie below it; the constructor rejects a configuration where they do
  not.
- **Average.** Weighted by p, the Matched decoder's key-down probability,
  so key-up and pauses leave it unchanged; f̂ is updated every 32 samples
  (21.3 ms) once the average holds weight 0.6 or more and is coherent
  (|Z̄| > 0.3 × the same average of |z|; strictly greater).
- **Fine-tuning around the detector's frequency.** The tracker does not
  decide which station it follows. Its anchor f_a is set by its owner
  (`set_anchor`); the anchor never follows the tracker's own estimates.
  The ±12 Hz must exceed the detector's interpolation error (0.2 Hz
  measured, clamped to ±11.7 Hz) and stay well below the 47 Hz channel
  distance. When f_a moves more than 12 Hz from f̂ (the detector's track
  moved to another station's peak in a QSO turnover, or drifted), f̂ jumps
  to f_a and the average restarts. So the channel's station is followed
  through slow drift as far as the detector's peak goes, and a station
  more than 12 Hz from the detector's frequency can never pull the tracker
  toward it (as long as the owner keeps the anchor there). How far the
  detector's peak lags a ramp of ḟ Hz/s: its 1 s power average lags by
  ḟ·1 s (exact for the power-weighted centroid of the averaged spectrum);
  the interpolated peak equals the centroid when ḟ·1 s is small compared
  with the Hann kernel's width (about one bin, 23.4 Hz), which holds at
  1 Hz/s. A non-finite anchor, or a non-finite value given to `reset`, is
  ignored (the previous state is kept); a non-finite initial offset is
  rejected by the constructor.
- **Fresh average after a jump.** After a `set_anchor` jump or a
  rejection, f̂ changes at once, but the next τ_L·r + K − 1 products still
  contain samples of v that were mixed at the old f̂ (the boxcar spans K
  samples and the product reaches back τ_L·r = 8 samples), so their
  measurement of f_off is wrong by up to the size of the jump, and they
  bias the fresh average slightly. Their share of the average when it
  first reaches the 0.6 gate weight (an upper bound: weight 1, all of
  those products counted as fully stale) is
  (1 − e^(−m/(τ_f·r)))·e^(−(n₆ − m)/(τ_f·r))/0.6 with m = τ_L·r + K − 1
  and n₆ = τ_f·r·ln 2.5 = 687 samples: 2.8% at K = 24 (60 WPM), 6.0% at
  K = 58 (25 WPM) and 32% at K = 288 (5 WPM), decaying with τ_f
  afterward. The classical decoder does not hold off the average for
  those samples; the bias is bounded by these figures and has not been
  measured.
- **Expected accuracy.** About 0.5 Hz RMS at S₅₀₀ = 0 dB and 0.9 Hz at
  S₅₀₀ = −5 dB, 25 WPM (an upper bound), valid once a station has been
  acquired, which needs S₅₀₀ ≥ −2.5 dB at any speed (A.8b, "Squelch"); a
  linear drift of ḟ Hz/s is followed with a lag of about ḟ·τ_f/P₁ (1.1 Hz
  at 1 Hz/s, P₁ = 0.44). Target (spec §5.2): within ±2 Hz, a loss of
  0.2 dB relative to a centered station at 20 WPM through a filter of
  length T.
- **Re-acquisition.** After a silence (A.8) the decoder calls
  `reacquire()`: the average starts afresh (weight 0) from the last f̂, so
  the next station, if it is within ±12 Hz of the anchor, is found within
  about 0.5 s of key-down weight (the average needs weight 0.6); one
  farther away is reached when the detector moves the anchor.

**Derivations: following the detector (viterbi and segmental).**

- **Why D_g in the phase rule.** The channelizer demodulates before it filters: channel sample j (input sample
  n = j·D) is Σ_l h[l]·x[n − l]·e^(−j2πc(n − l)/N) (from the per-block re-reference of the inverse FFT's mixer to the
  stream's start). For a station narrow against the passband, and exactly for a steady tone through the symmetric
  filter, this is |H|·x(n − D_g)·e^(−j2πc(n − D_g)/N): the station's phase in the channel is its input phase at
  n − D_g, demodulated at that instant. Keeping 2πf_bin(t − D_g) + 2πφ continuous at a move keeps the station's phase
  continuous. Without D_g the phase would step by (f₁ − f₂)·D_g = (bins moved)/4 cycles, a quarter turn per bin
  (derived; tested: removing D_g makes `ChannelFollower.PhaseIsContinuousAcrossABinMove` fail by 1.5708 rad at each
  move).
- **The phase the hold leaves** (derived). f_det changes only when the detector's frame does: every block (21.33 ms) on
  the band's spectrum, every 85.3 ms on segmental's path, its own spectrum's frame. With f_det held for a hold of
  length T_h, a drift ḟ leaves a residual rising from 0 to ḟ·T_h: at 1 Hz/s, 0.0213 Hz over 21.33 ms (a phase of
  πḟT_h² = 1.43 × 10⁻³ rad per hold) and 0.085 Hz over 85.3 ms (0.023 rad per hold), always of one sign; scatter of
  0.2 Hz in f_det steps the phase by 2π·0.2 Hz·T_h, 0.027 rad over 21.33 ms. Both are the detector's frequency doing its job, not a defect of the shift, so the tests compare
  with an independent reference (the input delayed by D_g, demodulated by the running sum of the held f_det) and
  find the output within about 10⁻⁶ rad of it at every sample, at 48 and 192 kHz, through two moves and through a station
  parked 0.00125 Hz beyond a bin boundary that moves the channel on 1 380 of 2 812 blocks (measured, the tests'
  recorded worst error, 7.3 × 10⁻⁷ rad at 48 kHz and 6.5 × 10⁻⁷ rad at 192 kHz for the parked station; limit
  0.01 rad).
- **Response** (derived from the detector's one-pole power average, τ = 1 s, section 6; design Part 1, plan D17).
  A ramp of ḟ Hz/s is followed ḟ·τ behind (exact for the power-weighted centroid of the averaged spectrum, A.6): 1.0 Hz
  at 1 Hz/s. The stage-1 simulation through the whole engine (A.6) found the track's own frequency, which the follower
  uses, 0.94 to 1.23 Hz behind, and the Matched path's reported frequency 1.49 to 1.63 Hz behind (measured). The
  design's earlier 1.1 to 1.6 Hz were Matched-path figures (its tracker's derived lag ḟ·τ_f/P₁ = 1.1 Hz, and its
  measured end-to-end lag up to 1.6 Hz), which the follower does not go through. An equally strong answering station,
  starting as the first stops, overtakes the
  first station's decaying average when 1 − e^(−t/τ) = e^(−t/τ), at t = τ·ln 2 = 0.69 s (derived), "about 0.7 s".
- **Cost.** One complex multiplication and one cos/sin pair per channel sample, 1 500 per channel-second, and a
  compare per block (derived); not measured.

**Limitations: following the detector.**

- The coarse rule has no hysteresis: a station parked on a bin boundary moves the channel on 1 380 of 2 812 blocks,
  49% (measured above; about half, as derived for f_det scattered symmetrically about the boundary). The moves are phase-continuous, and such a station lies 11.7 Hz from either bin, inside the channel
  filter's passband (flat to 0.015 dB relative to 0 Hz out to about 39 Hz), so the decoder sees nothing of them.
- On the detector path the station is off-center by the detector's error (section 6). Viterbi and segmental sum
  coherently only over their 25-tap front filter: a residual δ costs a 12 ms pulse about sinc²(δ × 12 ms) (A.7, "The
  cost of a residual offset"), 0.002 dB of signal power at the derived 1.0 Hz lag behind a 1 Hz/s drift and 0.30 dB at
  half a bin, 12 Hz (derived, the pulse taken as rectangular). The first prototype's 390 ms blocks, which felt 2.3 dB at
  that lag, are gone.
- `--record-channels` stops the run when a channel's center moves; a followed channel's recorded center is its f_det,
  so only a constant oracle frequency records.

**Provenance.**

- The Blackman-windowed sinc: standard choice. Its length: derived (A.3).
  channel_bins = 64: heuristic within the derived bounds above.
- **Cutoff ±150 Hz (heuristic).** Sized for fast code, about 60 WPM: 20 ms
  dits need several keying harmonics (tens of Hz each) to keep their
  edges. The principle that *should* set it is speed: for detecting an
  element of duration T_el, a filter matched to it has a noise bandwidth
  of 1/T_el (exact for a rectangular element; proakis-ook-notes.md section
  2.7); for timing its edges, somewhat wider. A fixed ±150 Hz (252 Hz
  noise bandwidth) is about 4× wider than the ±30 Hz that the backlog
  roughly estimates is enough at 15 WPM (an estimate, not measured), so
  slow stations get about 6 dB more noise than they need. This stage-1
  filter is meant to stay fixed and wide; narrowing per station is planned
  as a second stage at 1500 samples/s (backlog: "Channel filtering, two
  stages").
- The tracker's lag value, NCO range (±75 Hz, where the channel filter is
  0.34 dB down relative to the passband), τ_f = 0.5 s, the gates (0.6,
  0.3) and the fine-tuning range ±12 Hz (owner decisions 2026-09-29,
  option 1): heuristic.
- **Accuracy.** Initial error of the detector's residual: about 0.2 Hz
  measured for a clean station. Simulated (the whole chain: NCO, K = 58
  boxcar, posterior weights, 60 s of PARIS, 4 seeds; plan review,
  2026-09-27): 0.08, 0.27 and 0.55 Hz RMS at S₅₀₀ = +10, 0 and −5 dB; in
  simulation 50% of marks were keyed near S₅₀₀ = −1.8 dB at 25 WPM; a
  1 Hz/s drift lagged 1.49–1.63 Hz at the end of the last mark through the
  whole engine (simulated). On the benchmark (group F, oracle channels,
  stations 0 to 11.7 Hz from the bin center; A.11, "Frequency error") the
  median error was 0.11 Hz at S₅₀₀ = 5 dB and 0.13 Hz at 0 dB, within the
  ±2 Hz target at every signal, against the Envelope path's 5.9 Hz (bin
  rounding): the re-centering's accuracy is **measured**; its parameters
  stay heuristic. Results: 2a record, section 3.4, and section 8.1 (moved
  from this document).

## A.8 Classical decoder (Envelope and the shared back end)

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

#### Which decoder runs

There are five decoders. `ClassicalDecoderConfig::front_end` (a code
identifier) selects one, and `kz4ap-bench --decoder envelope|matched|bank|viterbi|segmental`
sets it from the bench (`--front-end` is the option's old name, kept as an
alias); `FrontEnd::Viterbi` is called the new decoder in older text. **Matched
is the bench's default** (owner, 2026-09-29; the app's is segmental, A.9b); Envelope
also switches the detector to the Envelope path's rules; the bank is
selectable, not the default (owner decision D1), and so are viterbi (the first
prototype's plan) and segmental (`docs/decision-log.md`, 2026-10-30). The bank, viterbi and segmental use the default
path's detector and channelizer unchanged. Envelope and Matched share the
classical decoder's back end (steps 6–10 below).

#### Envelope (not the default)

The milestone-1 hard-decision baseline (heuristic throughout, not derived
from theory).

1. |y[n]| (FS), non-coherent; no BFO anywhere.
2. Smoothing: e[n] = e[n−1] + α_s(|y[n]| − e[n−1]), α_s = 1 − e^(−1/(τ_s r)),
   τ_s = ¼ dit at the current speed estimate (12 ms at 25 WPM).
3. Warm-up: for one dit at 25 WPM (48 ms) e is the running mean of |y|,
   both levels are set to it, nothing is keyed.
4. Mark level M and space level S: asymmetric one-pole followers,
   τ_fast = 4 ms toward a new extreme, τ_slow = 3 s back.
5. Key down when e > S + 0.6(M − S), up when e < S + 0.4(M − S); squelch:
   no keying unless M ≥ 3·S and M > S.

#### Shared back end (Envelope and Matched)

6. Marks shorter than 0.3 dit are ignored; key-up dropouts shorter than
   0.3 dit are merged into the mark.
7. Element: P(dah) = logistic((ln(d/dit) − ln 2)/0.08), boundary at 2 dits.
8. A space > 2 dits ends the character; > 5 dits also emits a word space.
9. Symbols from the 62-symbol table; ≥ 8 dits read `<HH>`, an unknown
   pattern `*`; probability = product of element confidences.
10. Speed, re-estimated after every mark from the last **24 marks**: sorted
    and split at the largest neighbor ratio (if ≥ 1.8); if dah/dit is in
    3.0–3.85, dit = (mean dah − mean dit)/2 (cancels edge shortening;
    measured), else the mean of the dits and a third of each dah; marks
    > 0.96 s excluded; clamped to 5–60 WPM; starts at 25 WPM. Heuristic
    apart from the measured ratio band.


Input: the station's complex stream y[n] at r = 1500 samples/s. Output:
symbols (characters, `<XX>` prosign tokens, BK run together, word spaces), each with a
probability and start/end times.

**What it is.** A hard-decision baseline: it decides key-down or key-up
sample by sample against thresholds, then classifies each timed element,
then looks the pattern up. Its design comes from general familiarity with
simple CW decoders; it was not derived from theory or compared with
alternatives. It does not do what the design spec asks of the classical
decoder, finding "the most probable character sequence given timing
statistics and a prior over likely text"; the bank decoder (section 8c),
developed as its probabilistic successor, is frozen at its current
defaults as the reference (design spec §5.2, amendment of 2026-10-07).

**Matched in the classical decoder.** `Matched` replaces steps 1–5 with
section 7's re-centering and A.8b's matched filter and likelihood:
the key goes down when the posterior log-odds g exceeds +1 nat and up when
it falls below −1 nat, and never goes down while a < a_min(K). Steps 6–10
are the same in both. In `Matched` mode the filter follows the speed
estimate once its window holds 8 marks, and every decode result reports
the tracker's frequency estimate.

**Derivations.**

- **Envelope detection (step 1).** Non-coherent AM detection: it needs no
  carrier recovery, and the carrier phase and, with the current wide
  channel filter, the residual frequency offset don't matter (A.7). There
  is no audio tone (BFO) anywhere in the decoding path.
- **Level followers (step 4).** M ← M + α_M·(e − M), α_M = α_fast if e > M,
  else α_slow; S ← S + α_S·(e − S), α_S = α_fast if e < S, else α_slow;
  α = 1 − exp(−1/(τ·r)): τ_fast = 4 ms gives α_fast ≈ 0.154 and
  τ_slow = 3 s gives α_slow ≈ 2.2×10⁻⁴ at r = 1500 Hz. The smoothing's τ_s
  is never less than one sample and adapts as the speed estimate changes.
  The warm-up is 72 samples.
- **The thresholds against theory (qualitative only).** For a hard on/off
  decision the optimum threshold is where the prior-weighted Rayleigh
  (key-up) and Rician (key-down) envelope densities cross. It is not at 50%
  of the way from the key-up level to the key-down level, and it moves
  with SNR (`docs/research/proakis-ook-notes.md`, section 2.3; derived
  there from Proakis & Salehi). The notes' figure of about 44–45% (equal
  priors, E/N₀ = 10–14 dB re 1, key-on energy per element over one-sided
  noise density) is for an envelope taken after a filter matched to the
  element, and it does not carry over to this decoder quantitatively: here
  the envelope is formed after the 252 Hz channel filter, where the SNR is
  far lower, and only then smoothed. The one-pole smoother with τ_s = ¼ dit
  has a noise bandwidth of 1/(4τ_s) = 1/dit on the (real, one-sided)
  envelope, but smoothing after detection does not give the envelope
  statistics that filtering before detection would. So the 40% and 60%
  thresholds are not shown to be near the optimum; that would need a
  measurement.
- **Squelch (step 5).** No keying (and any mark ends) unless M ≥ 3·S and
  M > S. The factor 3 is a 9.5 dB amplitude ratio (20·log₁₀3). After a
  station stops, the envelope drops to the noise level and M relaxes toward
  it with τ_slow = 3 s: its excess over the noise falls to 5% in
  3τ_slow ≈ 9 s. Until M falls below 3·S the squelch stays open, with the
  keying threshold sinking toward the noise.
- **Element classification (step 7).** The element's confidence is the
  probability of the chosen class. Gaps (step 8): nominal 1, 3 and 7 dits.
- **Symbols (step 9).** The 62-symbol table: 26 letters, 10 digits, 14
  punctuation marks, 11 prosigns and BK run together (the abbreviation, written BK); eight or more dits is the error prosign
  `<HH>`.
- **Speed (step 10).** If the dah/dit ratio is between 3.0 and 3.85,
  dit = (mean dah − mean dit)/2, which cancels the constant shortening
  every mark gets from the keying edges. Otherwise dit = the mean of the
  dits and one third of each dah; ratios above 3.85 are taken as the
  sender's weighting (hand-sent four-dit dahs measure 3.95–4.32). If there
  is no split (all marks alike), they are taken as all dits or, if longer
  than 2 current dits on average, all dahs. Marks longer than 0.96 s (a
  four-dit dah at 5 WPM) are excluded, as carriers rather than Morse
  elements. The result is clamped to 5–60 WPM.
- **Why 24 marks.** The window must contain both dits and dahs for the
  split to work, and more marks reduce the estimate's random error (as
  1/√(number of marks)). Plain text averages about 3 marks per character
  (PARIS: 14 marks in 5 characters), so 24 marks is about 8 characters,
  spanning about 4 s at 25 WPM. The cost is lag: the estimate reflects the
  window's middle, about 2 s back at 25 WPM, so a speed change takes a few
  seconds to follow.
- **The growth bound (Matched).** While the filter follows, each mark may
  raise the dit estimate by at most ×1.25: it stops a runaway after a
  sudden speed change, and a real slowdown takes ln(ratio)/ln 1.25 marks
  to follow (5 marks from 35 to 12 WPM). The same bound holds for the
  filter's own dit from its first follow step after an acquisition or
  re-acquisition: it grows from the 20 ms acquisition dit by at most ×1.25
  per mark, because the estimate at that step may rest on up to 7
  unbounded marks (in simulation a truncated first mark gave a 110 ms
  estimate, the filter jumped from K = 24 to 146 samples and ran away).
- **Once per physical mark.** The bound is applied in `update_speed()`, at
  every key-up counted for speed. Each key-up counted for speed saves the
  state its update starts from (the dit estimate, the filter's dit and
  length, the count of marks since the last re-acquisition, the speed
  window), and a dropout merge (step 6) that re-opens that element
  restores it, so the re-measured mark gets one update, bounded once. The
  widened filter can still re-open the mark it was widened at; each
  re-open is merged and undone, and it stops about (T_v,new − T_v,old)/2
  after the first key-up (T_v the filter's duration), at most
  0.125·T_v,old = 0.1 of the old dit, since T_v,new ≤ 1.25·T_v,old (for a
  boxcar and a strong signal: its falling edge passes half amplitude half
  the length change later; an upper bound, the ±1 nat hysteresis ends it
  slightly earlier), for example 4.8 ms at 25 WPM (T_v,old = 38.7 ms): the
  mark is timed through the new filter, up to that much longer, and grows
  the estimate at most ×1.25. The dit estimate needs ln 2/ln 1.25 = 3.1
  marks to double. The Envelope path's merge pops the mark from the window
  and keeps the updated estimate, as in milestone 1; it has no growth
  bound.
- **Marks whose start was not observed (Matched).** Keying is possible on a
  sample where the Matched decoder is ready (its 0.32 s warm-up is over)
  and the squelch is open (a ≥ a_min). A key-down counts as observed only
  if, since the last sample on which keying was impossible, the decoder saw
  a keyable sample with the key up and g < −1 nat (the key-up threshold):
  evidence that the carrier was off before the mark began. Otherwise the
  carrier may have been up before the key-down, while keying was
  impossible or while g sat between −1 and +1 nat, so the mark's duration
  may be a fragment's. Such a mark is decoded but not counted for speed: it
  does not enter the speed window or count toward the 8 marks before the
  filter follows. Every key-up by the log-odds sets the evidence, so in
  steady keying every mark counts; a dropout merge keeps the merged mark's
  flag. (Rule derived from what the decoder can observe; no new parameter:
  its threshold is the key-up hysteresis, −1 nat.) It applies after the
  warm-up (a channel opening mid-mark); to the first mark of a channel
  that opens in noise (after the warm-up, a ≈ 1.6 in noise alone, below
  a_min = 3: ŝ² = 2σ²·ln 10 − 2σ² from the warm-up's percentiles); after a
  re-acquisition (ŝ restarts at 0, so a = 0 < a_min); and wherever else the
  squelch closes and re-opens (the floor's stuck-low restart of ŝ, ŝ
  decaying or σ̂ rising at a weak station). In the last three the squelch
  re-opens on the sample after the next mark lifts ŝ past a_min (ŝ is
  updated after the squelch is decided), and that mark's keyed start is off
  in either direction: early at high S₅₀₀, where the squelch opens on the
  filter's rising ramp with â well below the true a, and late at low S₅₀₀.
  Each such channel or over loses one mark of speed evidence; the filter
  follows after 9 physical marks there.
- **Envelope's warm-up and a mark in progress.** The warm-up (one dit at
  25 WPM, 48 ms) sets both levels to the mean envelope, so a mark in
  progress when it ends keeps M < 3·S and is not keyed, unless it began
  late enough that the mean S = f·A (A the carrier's envelope, f the
  fraction of the warm-up the mark filled) is below A/3. Then the squelch
  opens when the smoothed envelope reaches 3fA, τ_s·ln((1 − f)/(1 − 3f))
  plus about 4 ms of attack after the warm-up ends (τ_s = 0.25 × 48 ms =
  12 ms): at f ≈ 0.28 about 22 ms, so a 48 ms dit is timed at about 19 ms,
  short enough to form a dit cluster of its own.
- **Re-acquisition (Matched).** Once the key has been up for
  max(0.5 s, 12 dits), the Matched decoder assumes the next station may be
  a different one (a QSO turnover): A.8b's filter returns to the
  60 WPM width and its amplitude estimate restarts, A.7's frequency
  average restarts from the last estimate, the speed window of step 10 is
  set aside and a new one starts (so the next station's marks are not
  mixed with this one's), and the filter follows the speed again after 8
  new marks; if nothing is keyed within 2 s, the set-aside speed window
  comes back and the filter returns to the width it had (a weak station
  that pauses is then not held at the acquisition floor). The decoder does
  not decide which station it follows: its frequency tracker fine-tunes
  within ±12 Hz of the anchor its caller gives it
  (`Decoder::set_frequency_anchor_hz`), so on its own it follows only a
  station within ±12 Hz of that anchor; a station farther away is followed
  only when the caller moves the anchor to it: the engine sets the anchor
  to the detector's frequency for the track, so a station answering within
  47 Hz is followed once the detector's track moves to it (with the retune
  delay of A.6), and one farther away gets its own track.

**Provenance.**

- Envelope: steps 2–5 heuristic. The warm-up: measured, without it noise at
  the start keyed as one 1.4 s mark. τ_slow = 3 s and the squelch factor 3:
  estimated, then confirmed by tests; in noise alone M/S measures about
  1.45; the squelch's ~6 dB SNR (500 Hz) sensitivity limit is an estimate,
  not measured. The 3.0–3.85 ratio band: measured (it fixed 45 WPM reading
  as 51). 24 marks, the glitch limit, the dit/dah boundary and its width:
  heuristic; the 2- and 5-dit gap thresholds: heuristic (the conventional
  midpoints between the nominal 1, 3 and 7 dits).
- Matched in the classical decoder: the ±1 nat hysteresis, the 8 marks
  before following and the re-acquisition times heuristic; the ×1.25
  growth bound heuristic (owner decisions 2026-09-29, option 1), applied
  per physical mark since milestone 2a's Task 15; the rule for marks whose
  start was not observed derived (Task 16). The history and measurements
  of both fixes: 2a record, sections 3.7–3.8 and 8.2.
- Re-acquisition: simulated at decoder level (an earlier tracker design
  whose estimate never left 0.2 Hz of the first station in these runs;
  levels in dB re the first station's key-down power; 100 seeds each): a
  station answering 50 Hz away at −10 dB (not keyed), 70 Hz away at −6 dB,
  or 100 Hz away at −6 or +10 dB left the first station's next over intact
  in 99–100 of 100.

**Limitations.**

- The Envelope squelch means weak signals are not decoded at all, roughly
  below 6 dB SNR (500 Hz) (an estimate). After a station stops, the window
  in which M has not yet fallen below 3·S is when stray `E`s are decoded
  (backlog).
- Envelope's first timed mark after a channel opens can be short by up to
  most of a dit, and a fragment can happen, rarely, in a window of opening
  phase a few ms wide (derived above, not measured; a stated limit, not
  fixed).
- **A mark whose key-up the squelch forces.** The end of a mark has no
  observed-start rule: a key-up forced by the squelch closing (for example
  the floor's stuck-low restart of ŝ in the middle of a mark) still counts
  the mark for speed, with a truncated duration (derived from the code, not
  observed; backlog, "A mark whose key-up the squelch forces").
- **Slow stations at start-up (12 WPM).** The first characters of a slow
  station often read as a string of T's (inferred from step 10, not
  instrumented): a window of whole dits alone is longer on average than
  twice the initial 48 ms dit whenever the station is slower than 12.5 WPM
  (dit > 96 ms, derived), so it is taken as all dahs and the estimate falls
  to a third of a dit until the first dah enters the window. Measured in
  the 2a record, section 3.8 (regression R2).
- **The "all alike" branch** of step 10 averages a two-cluster window
  whenever one mark sits between the clusters (2a record, section 3.8,
  regression R1; the start-up runaway chain, 2a record section 8.3,
  "Limits measured"). Merged elements at low S₅₀₀ through the 16 ms
  acquisition filter are not addressed.
- Re-acquisition: a neighbor 60–70 Hz away at the first station's level or
  stronger leaks through the filter's first sidelobe (−18.7 dB relative to
  a centered station at 60 Hz and K = 58, derived) and can be keyed in
  fragments that corrupt the speed estimate (simulated). After a silence
  in noise alone, noise was keyed as a stray character in about 1% of
  cases (4 of 400; simulated), because ŝ restarts from its first few noise
  samples.

## A.8b Matched decoder

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

Per channel at r, in order: the tracker's NCO (section 7), a dit-matched
boxcar, the envelope likelihood, keying on the posterior log-odds, then
steps 6–10.

- **Filter.** Unity-gain boxcar of K = round(β·dit·r) samples, β = 0.8
  (the boxcar shape is the matched filter of a rectangular element,
  derived; β heuristic, 0.97 dB of output SNR below the full-length matched
  filter, derived). Noise bandwidth r/K: 25.9 Hz at 25 WPM (K = 58),
  9.9 dB below the noise power the 252 Hz channel filter passes (derived).
  K starts at the 60 WPM width (16 ms, K = 24) and is clamped to 24–288
  samples (16–192 ms, 60–5 WPM). When K changes, σ̂_v² is scaled by
  K_old/K_new (derived for white noise).
- **Following speed.** The filter follows the decoder's dit once the speed
  window holds 8 marks; the dit it uses grows at most ×1.25 per physical
  mark, from the 20 ms acquisition dit (heuristic, owner). A mark whose
  start was not observed (no keyable key-up sample with g < −1 nat since
  keying last became impossible) is decoded but not counted for speed
  (derived rule, no new parameter).
- **Likelihood.** Λ = −a²/2 + ln I₀(a·x) nats, x = |v|/σ̂_v,
  a = ŝ/σ̂_v (Rician over Rayleigh, derived; σ_v the noise RMS per real
  component, FS); g = Λ + ln(P₁/P₀), P₁ = **0.44** (PARIS keys down 22 of
  50 dit units; derived); p = 1/(1 + e^(−g)). For noise flat across the
  filter a² = 2·S₅₀₀·(500 Hz)·K/r (S₅₀₀ linear; derived): a = 6.2 at
  S₅₀₀ = 0 dB and 25 WPM.
- **Amplitude** (heuristic running EM): ŝ² ← max(0, ŝ² + p·max(α_a, 1/W_a)·(|v|² − 2σ̂_v² − ŝ²)),
  τ_a = **0.5 s** of key-down weight (the Rician mean square is 2σ_v² + s²).
- **Noise** (three-tap guard; heuristic form, derived correction): taps
  v[n], v[n−K], v[n−2K] share no inputs. If |v[n−K]|²/(2σ̂_v²) < κ = 1.75
  and both neighbors < κ_n = 4, σ̂_v² ← σ̂_v² + max(α_n, 1/W_n)·(|v[n−K]|²/(2m(κ)) − σ̂_v²),
  τ_n = **2 s** of updates; m(κ) = 1 − κe^(−κ)/(1 − e^(−κ)) = 0.632 is the
  mean of a unit exponential truncated at κ (derived). It never reads p,
  g or ŝ; in noise alone ρ = σ̂_v²/σ_v² = 1 is its only stable point
  (derived).
- **Floor** (heuristic; its bound derived): every K samples, the 10th
  percentile Q of the last 64 values of |v|² taken K apart gives
  F = Q/(2·(−ln(1 − 0.1/c))·2.5), c = 0.25; if σ̂_v² < F, σ̂_v² ← F and
  W_n is capped at 16 samples (10.67 ms); ŝ restarts only if F > 4·σ̂_v².
- **Warm-up** (heuristic): the first 0.32 s collect |v|² at K = 24; then
  σ̂_v² = Q₀.₂/(2·(−ln 0.8)) (derived for noise), ŝ² = max(0, Q₀.₉ − 2σ̂_v²),
  each counted as 0.1 × the warm-up's sample count.
- **Squelch.** p = 0 while a < a_min = 3·(T_v/16 ms)^(1/4), T_v = K/r: the
  scaling keeps noise's pass rate the same at every K (derived), the 3 is
  heuristic. A station is acquired at K = 24, so the acquisition floor is
  S₅₀₀ = −2.5 dB at every speed (derived): a lower bound on sensitivity,
  not the decoder's working sensitivity.
- **Keying.** Down when g > +1 nat, up when g < −1 nat (heuristic
  hysteresis); never down while squelched or warming up.
- **Re-acquisition** (heuristic): after the key has been up for
  max(0.5 s, 12 dits), K returns to 24, ŝ² restarts, the frequency average
  restarts, and the speed window is set aside; if nothing is keyed within
  2 s, the old window and width come back (the amplitude and frequency
  estimates stay restarted).


`MatchedFrontEnd` (matched_front_end.cpp; the class name is a code
identifier) runs per station at r = 1500 samples/s inside the decoder, on
the re-centered stream u[n], before any envelope is taken.

**Derivations.**

- **Filter.** A boxcar of duration T is the matched filter of a
  rectangular element of duration T, with noise bandwidth exactly 1/T
  (Proakis §4.2–2; proakis-ook-notes.md §2.7). β = 0.8 costs 0.97 dB of
  output SNR below the matched filter, in exchange for staying shorter
  than an element space when the speed estimate is up to 25% slow. The
  noise bandwidth is r/K: 25.9 Hz at 25 WPM (K = 58),
  10·log₁₀(252/25.9) = 9.9 dB less noise than the channel filter passes.
  K at 60 WPM is 24 (62.5 Hz). The clamp is computed from durations:
  β·1.2 s/60 = 16 ms (K = 24) and β·1.2 s/5 = 192 ms (K = 288); a dit that
  is not finite or not positive is ignored. A `set_dit` during the warm-up
  takes effect when the warm-up ends, and restarts ŝ.
- **The rescale at a change of K.** σ̂_v² ← σ̂_v²·K_old/K_new (white noise at
  r). The channel filter removes the boxcar's sidelobes beyond ±150 Hz,
  keeping about 0.92 of the boxcar's noise power at K = 24 and 0.965 at
  K = 58, so the rescale and the a² formula are off by 0.36 dB at K = 24
  and 0.15 dB at K = 58, dB relative to the true noise power. The last
  2K + 1 values of |v|² that the noise guard compares and the floor's
  samples are rescaled by the same factor.
- **Re-acquisition.** `reacquire()`: K returns to 24 (60 WPM, main lobe
  ±62.5 Hz), ŝ² and its weight return to 0, and σ̂_v² is kept (rescaled);
  if nothing is keyed within 2 s the width returns to what it was. Without
  it the filter stays at the last station's width (±21–26 Hz main lobe,
  nulls near 25 and 50 Hz) and ŝ at its level, and a station answering
  there, or 6 dB weaker (re the first station's key-down power), is never
  keyed (simulated). After it, a station f_sep away loses
  |sinc(f_sep·24/1500 s)|² at K = 24 (−2.4 dB relative to a centered
  station at 25 Hz) and must pass the acquisition squelch, so it needs
  about S₅₀₀ ≥ 0 dB at 25 Hz. The first mark after it, keyed when it lifts
  ŝ past the squelch (early on its ramp at high S₅₀₀, late at low S₅₀₀),
  is not counted for speed (A.8).
- **Likelihood** (Proakis eq. 4.5–21). The Bessel function I₀ is what
  remains of the Rician density once the carrier's unknown phase is
  averaged out. ln I₀ from Abramowitz & Stegun 9.8.1–9.8.2 without
  overflow. P₁ = 0.44: PARIS keys down 22 of 50 dit units. For noise flat
  across the filter, a² = 2·S₅₀₀·(500 Hz)·K/r, S₅₀₀ as a linear ratio:
  a = 6.2 at S₅₀₀ = 0 dB and 25 WPM.
- **Amplitude's ramp bias.** Samples on the filter's ramps bias ŝ low: 0.79
  of s for dits alone (noise-free trapezoid at K = 58). The decision point
  near ŝ/2 then lengthens each mark (about 7 ms at 25 WPM, simulated).
- **The noise guard.** Three taps K apart, v[n], v[n−K] and v[n−2K],
  share no inputs, so in white noise they are independent. A mark or a
  filter ramp within K of the middle tap lifts some tap above the guards
  (at S₅₀₀ = 60 dB by orders of magnitude). In noise, η = |v|²/(2σ_v²) is
  exponential with mean 1 (Proakis eq. 2.3–43), and the accepted middle
  tap is η truncated at κ, with mean m(κ) = 1 − κ·e^(−κ)/(1 − e^(−κ)) =
  0.632 at κ = 1.75, which the update divides out. The estimate never
  reads p, g or ŝ. With ρ = σ̂_v²/σ_v², in noise alone its only stable
  fixed point is ρ = 1: the map ρ ↦ m(κρ)/m(κ) has slope
  κ·m′(κ)/m(κ) = 0.651 < 1 at ρ = 1 and slope κ/(2m(κ)) > 1 near 0, so
  ρ = 0 is an unstable fixed point and it cannot settle low. Its climb
  back from a low ρ is slow: at ρ it accepts a fraction
  (1 − e^(−κρ))(1 − e^(−κ_n ρ))² of the samples, so from ρ = 0.25 (a rise
  in the noise of 6 dB relative to the previous noise power) the expected
  return to ρ = 0.9 takes about 43 s (by integrating
  dρ/dt = (m(κρ)/m(κ) − ρ)·acceptance(ρ)/τ_n); the relaxed neighbor guard
  κ_n = 4 cuts it from 98 s (κ_n = κ) to 43 s.
- **The floor's bound.** In noise Q is 2σ_v²·(−ln 0.9); with a station
  leaving a clean fraction of at least c of those samples, Q is at most
  noise's (0.1/c)-quantile, so F ≤ σ_v²/2.5, and the factor 2.5 covers the
  sampling spread of a 64-sample quantile (heuristic). In noise
  F = 0.0825·σ_v², so the floor acts when σ̂_v < 0.29·σ_v and restarts ŝ
  when σ̂_v < 0.14·σ_v. This removes the stuck-low state (a start or a
  noise rise that leaves σ̂_v that low) and bounds large rises.
- **Why c = 0.25 (inputs derived, rounding heuristic).** A sample is clean
  when its K-sample window lies inside a space, so a gap of g dits leaves
  g − β dits clean; continuous text at K = 0.8·dit leaves 0.29–0.33 of the
  samples clean (PARIS 0.33, a CQ call 0.29, a contest exchange and a
  pangram 0.31; computed from the keyed envelopes), and 0.24–0.28 with the
  speed estimate 25% slow (K = one dit); c = 0.25 rounds the lower end
  down.
- **The floor's lift.** If σ̂_v² falls below F, σ̂_v² ← F and the noise
  weight W_n drops to at most the number of samples in 10.67 ms (16 at
  r = 1500 samples/s), so the next updates count for more; ŝ restarts only
  if F > 4·σ̂_v², the stuck-low case in which the low σ̂_v has let ŝ grow on
  noise. A smaller lift is the quantile's spread or a second station, and
  restarting ŝ there refit it from a few samples on a filter ramp and
  merged dits.
- **Warm-up.** 0.32 s is 20 filter lengths at K = 24, about 20 independent
  samples. σ̂_v² = (20th percentile)/(2·(−ln 0.8)) is derived for noise
  alone. A mark in progress when the warm-up ends is decoded but not
  counted for speed (A.8).
- **Squelch.** T_v = K/r and 16 ms the acquisition filter's (K = 24 at
  r = 1500 samples/s, so a_min = 3·(K/24)^(1/4) there). In noise alone â²
  is a p-weighted mean over about τ_a·r/K independent samples, so its
  spread grows as √K, and a_min ∝ T_v^(1/4) keeps the chance that noise
  alone passes the squelch the same at every K (Gaussian approximation); a
  flat a_min = 3 would pass noise more often at long K. With
  a² = 2·S₅₀₀·(500 Hz)·K/r the squelch is S₅₀₀ = −2.5 dB at K = 24 (any
  speed), −4.4 dB at K = 58 (25 WPM), −6.0 dB at K = 120 (12 WPM), −7.9 dB
  at K = 288 (5 WPM), and up to 1.4 dB higher with ŝ's ramp bias
  (ŝ = 0.85·s: 20·log₁₀(1/0.85) = 1.4 dB). A station is first keyed at the
  acquisition width, so the sensitivity floor for acquiring one is
  S₅₀₀ = −2.5 dB at every speed; the lower figures hold only for a station
  already acquired and narrowed to. In noise alone, with σ̂_v correct, the
  amplitude update multiplies ŝ² by about e^(−P₁) = 0.64 per τ_a of
  key-down weight W_a (to first order in a²:
  E[p·(|v|² − 2σ_v² − ŝ²)] ≈ −P₁²·ŝ², and W_a grows by P₁ per sample); in
  wall-clock time, with p ≈ P₁, that is e^(−P₁²) = 0.82 per 0.5 s. So a
  decays toward 0; this holds only because σ̂_v does not depend on a.
- **Correlated samples.** Successive outputs of a K-sample boxcar share
  inputs; their noise autocorrelation is triangular and sums to K. Each
  `FrontEndSample` carries weight 1/K, the factor a sequence decoder may
  apply to Λ before summing over samples, keeping the 0.67 ms timing
  resolution. Scaling a nonlinear per-sample LLR by the correlation length
  is an approximation (the sufficient statistic for one element is one
  matched-filter sample) (heuristic). The classical decoder keys from g
  sample by sample and does not sum, so it ignores the weight.

**Provenance** (the design simulations are in the milestone-2a plan,
`docs/plans/2026-09-27-milestone-2a-benchmark-and-front-end.md`, and its
reviews; benchmark results in the 2a record, section 3, and section 8.3).

- β = 0.8, the 60 WPM start, the follow rule, τ_a, τ_n, κ, κ_n, the
  floor's 10th percentile, 64 samples, 2.5, the lift's 10.67 ms and 4×,
  the warm-up's 0.32 s and weight 0.1, the squelch's 3 and the ±1 nat
  hysteresis: heuristic. The shapes (boxcar, Rician/Rayleigh LLR), P₁,
  m(κ), the warm-up scale, the floor's bound and the squelch's scaling:
  derived.
- **The amplitude's ramp bias:** 0.85–0.88 of s for PARIS at 25 WPM, S₅₀₀
  0–60 dB (simulated); marks lengthened about 7 ms at 25 WPM (3.5 ms per
  edge, simulated).
- **The noise guard** replaces a guard on the posterior, which selected
  quiet stretches, biased σ̂_v low and in noise alone settled at
  σ̂_v = 0.53–0.57·σ_v in 7 of 10 seeds, keying noise (plan review
  2026-09-27; simulated). With the floor and warm-up (simulated, numpy
  seeds, final check 2026-09-28): noise alone (40 seeds × 120 s) σ̂_v/σ_v
  has mean 1.00 and standard deviation 0.020 at K = 24 and 0.032 at
  K = 58 (0.080 at K = 288, 20 seeds, re-review), with no signal flag;
  with continuous PARIS σ̂_v is 0.98–1.06·σ_v at S₅₀₀ 0–60 dB and 25 WPM
  (0.90–1.11·σ_v at 12 WPM), and the leak of weak marks lifts it to
  1.16–1.23·σ_v at S₅₀₀ = −5 dB and 1.22–1.30·σ_v at S₅₀₀ = −8 dB
  (25 WPM); after a rise in the noise of 6 dB relative to the previous
  noise power the last signal flag came at most 16 s later and σ̂_v
  returned to 0.9·σ_v within 24–41 s at K = 24 (40 seeds), 25–51 s at
  K = 58 and 24–56 s at K = 288 (20 seeds each), in line with the derived
  43 s.
- **The floor:** an earlier c = 0.4 was above continuous PARIS's 0.34 and
  made the floor lift routinely under strong text (final check
  2026-09-28); simulated: 38 edits in 7140 characters at S₅₀₀ = 60 dB
  with c = 0.4 and every lift restarting ŝ, 0 now; a neighbor 100 Hz away
  keying at the same time, +10 dB re the wanted station's key-down power,
  garbled the wanted station in 12 of 100 seeds, 2 now. After a rise of
  10 or 20 dB relative to the previous noise power it lifted in every seed
  and σ̂_v was back within 0.9·σ_v in 11–38 s (20 seeds, K = 24).
- **The warm-up:** the earlier 5th percentile of 0.2 s, about 12
  independent samples at K = 24 and 1 at K = 288, often started σ̂_v at
  0.2–0.5·σ_v.
- **The squelch:** in simulation (continuous PARIS, 10 seeds) 0%, 3%, 45%
  and 80% of marks were keyed at S₅₀₀ = −4, −3, −2 and −1 dB at 25 WPM,
  and 19%, 33% and 95% at S₅₀₀ = −4, −3 and −2 dB at 12 WPM, so 50% is
  reached near S₅₀₀ = −1.8 dB and −2.6 dB. On the benchmark's group A
  (filler text) CER 0.10 is reached at S₅₀₀ = −0.2, 1.1 and 2.9 dB at 12,
  25 and 40 WPM, above this expectation (2a record, section 3.2). The
  squelch value stays heuristic.

**Limitations.**

- **Floor coverage.** Solid digits ("0000 9999", clean fraction 0.18) and
  two stations keying at once are not covered by c = 0.25. The floor does
  not act after a rise of 6 dB relative to the previous noise power, whose
  recovery is the guard's climb (about 43 s, derived); during the climb
  noise can be flagged as signal for up to about 16 s (simulated).
- **Tune-up carriers of 1 s or more** break Matched when the channel opens
  during the carrier (likely mechanism, from the code, not instrumented: a
  warm-up that sees only carrier sets σ̂_v² from the carrier's own power,
  and a carrier longer than the floor's window, 64 samples K apart, 1.02 s
  at K = 24, lifts the floor to the carrier's level; with σ̂_v² near the
  station's power, a = ŝ/σ̂_v stays below the squelch, and the station's
  own marks pass the noise guard and hold σ̂_v up). Measurements: 2a
  record, section 8.3, "Limits measured".
- **High S₅₀₀ with random keying timing.** Matched's marks are about 7 ms
  longer at 25 WPM (the ramp bias) and a positive imbalance lengthens them
  further, shortening the element spaces the character decisions rest on;
  that this causes Matched's loss there is a hypothesis, not measured (2a
  record, section 3.7).
- **A channel that opens mid-transmission:** the first word, sent partly
  before the opening, is lost or shortened (replay, backlog "Wrong or
  missing first characters"). Measurements: 2a record, section 8.3.
- **The fresh-average bias** after a jump of the tracker (A.7) is bounded,
  not measured.

## A.8c Bank decoder

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

Instead of one boxcar following an estimated speed, 32 boxcars run at
once, one per speed; each branch keys, times, fits and spells its own
text, and a selector publishes one branch's text, with corrections. It is
the C++ port of the stage-1 Python prototype (`training/kz4ap_proto`,
removed on 2026-10-07; `engine/tests/data/bank/README.md` says where its
last version is), in `engine/src/bank/` and `engine/src/bank_decoder.cpp`.
"prototype" in this section means that removed code.

**Input: anchor mixing (no tracker).** Each channel block y (FS) is mixed
by the anchor Δ = f_det − f_c (Hz; the detector's current frequency for
the track minus the channel center; in oracle mode the label's frequency,
without its drift): u[n] = y[n]·e^(−jφ[n]), φ[n] = 2π·(Σ_{m≤n}Δ[m] − Δ[n])/r,
phase-continuous across anchor changes (derived: the prototype's
`anchored_baseband`). The residual offset stays in u; branch k attenuates
it by |H_k(f)|² below.

**The bank: ladder and filters.**

- L_k = L_1·ρ^(k−1), L_1 = β·1.2 s/100 = 9.6 ms, ρ = 1.1, β = 0.8 dit;
  K = ⌈ln(L_max/L_1)/ln ρ − 10⁻⁹⌉ = 32 branches with L_max = 192 ms (5 WPM),
  so 9.6 ms to 184.3 ms (WPM range and ρ owner; β heuristic).
- Branch k: causal unity-gain boxcar of N_k = round(L_k·r) samples (14 to
  276 at 1500 samples/s), v_k[m] = (1/N_k)·Σu[m−N_k+1 … m], zeros before
  the stream; power response |H_k(f)|² = (sin(πfN_k/r)/(N_k sin(πf/r)))²
  (1 at 0 Hz). |v_k|² (FS²) is stored rounded to float32, as the prototype
  stores it. The keyer uses the realized length N_k/r.
- Envelope likelihood as Matched's: Λ = −a²/2 + ln I₀(a·x) nats,
  p = logistic(g), g clipped to ±50 nats (numerical choice).

**Block cadence and order.** Everything advances once per block of
B = round(block_s·r) = **32 samples** (block_s = 32/1500 s = 21.33 ms,
heuristic: the engine's channel block). Within a block [n0, n1),
t = n1/r: (1) noise update, σ²_v,k read; (2) the keyer keys the block
(with the amplitude at the block's start), then updates the amplitudes;
(3) branch 1's posterior goes to the periodicity estimate; T_P, when
confident, becomes the fits' prior (weight 1); (4) per branch, in ladder
order: key changes become marks and spaces, a new over may start, or an
unknown-amplitude over start may be re-keyed or time out; (5) if branch 1
keyed up in the block, selection runs (one instant per branch-1 key-up);
(6) the selected branch's new characters are published.

#### Noise (bank decoder)

The keyer needs σ²_v,k (FS², per real component) for every branch. The
default method ("spectrum"; its choice measured, prototype E10) takes the
**level** from branch 1's three-tap guard and the **ratios** between
branches from one noise spectrum of u.

- **Three-tap level (branch 1).** Matched's guard (κ = 1.75, κ_n = 4,
  m(κ) = 0.632), per block: with c accepted middle taps of mean μ (FS²),
  σ² ← max(σ² + s·(μ/(2m(κ)) − σ²), 10⁻²⁰ FS²), s = max(1 − (1−α)^c, c/W),
  α = 1 − e^(−1/(τ_n r)), τ_n = 2 s, W the count of accepted taps (starting
  at 48). Taps count only from 2N_k samples after the stream's start.
  Heuristic (Matched's values); m(κ) derived; the 10⁻²⁰ FS² (−200 dBFS)
  floor numerical.
- **Warm-up.** Until 0.32 s (480 samples) of non-zero input,
  σ² = max(Q₀.₂/(2·(−ln 0.8)), 10⁻²⁰ FS²), Q₀.₂ the 20% quantile (numpy
  "linear") of |v_k|² so far (scale derived). Matched's floor lift is not
  part of the bank.
- **Spectrum shape.** u is cut into non-overlapping segments of M = 256
  samples (T_seg = 170.7 ms, bins 5.86 Hz). **Mask:** sample u[i] is left
  out if any |v_1[j]|², j from i − R to i + N_1 − 1 + R, is
  ≥ κ_n·2σ²_v,1, with the guard margin g = 0.5·L_1 = **4.8 ms**
  (R = 7 samples; heuristic, its class seconds tied to branch 1's filter,
  owner); a segment enters only if ≥ 50% of it is kept (heuristic).
  Periodogram I_m = |DFT(u·w)_m|²/Σw², w = periodic Hann × mask;
  S ← S + max(β, 1/n_seg)·(I − S), β = 1 − e^(−T_seg/τ_n) = 0.0818.
- **Branch variances.** S̃ = S smoothed over ±25 Hz (±4 bins; heuristic);
  W_k[m] = the mean of |H_k|² over 16 points across bin m;
  σ²_v,k = σ²_v,1 · [(W_k·S̃)/b_k] / [(W_1·S̃)/b_1]. Before any segment has
  entered, σ²_v,k = σ²_v,1·N_1/N_k (exact for white noise, derived).
- **Mask bias b_k.** The mask removes mostly low-frequency power, so the
  masked spectrum reads each branch low by a factor b_k = 0.8381 (k = 1)
  … 0.7812 (k = 32), dimensionless; **measured** in white noise (200
  seeds), valid only for the defaults at 1500 samples/s.
- **Exact zeros are missing data** (derived): an input sample exactly 0 FS
  enters no warm-up, count or history; taps count from 2N_k samples after
  the last zero; a zero sample is left out of the spectrum's mask. Until
  the first non-zero sample σ² is unknown and the channel keys, observes
  and publishes nothing.
- **Stuck-level recovery** (heuristic): if branch 1 has accepted no tap
  for 8 s (= 4τ_n) of non-zero input, every branch's σ² is set again by
  the warm-up rule over its last 0.32 s of non-zero input. Seconds, not
  dits, because noise has no keying speed.
- **Locked-level recovery** (heuristic; never fired on 120 s of noise): a
  channel opened during a long mark takes the station for noise, and every
  mark then passes the guard, so the stuck-level rule never fires. When the
  last 0.32 s's 20% quantile reads over 10 dB under the level, the level is
  set again the same way.
- Variants, not the default: "spectrum-level" takes the level from the
  spectrum as well, σ²_v,k = 0.5·(W_k·S̃)/(M·b_k); "branch" runs the
  three-tap estimate on every branch.

#### Keying time constants (bank decoder)

The re-key wait is **0.8 s of keyed time** and the time-out **2 s** of
channel time from the amplitude becoming unknown, on every branch (stage
1's values, the default again since Plan B's B4g; class: seconds, stage
1's measured 0.8 s (E9b); owner, 2026-10-06; `rekey_after_s`,
`rekey_timeout_s`, both required positive). The periodicity windows are
in seconds, **5 and 10 s** for every candidate (class 2: latency after a
change; owner, 2026-10-06; values placeholder; stage 1's 2 s window
dropped by the owner, 2026-10-07, see "Periodicity" below). Plan B's
variants were removed on 2026-10-07 ("Keying time constants" below).

#### Keying (bank decoder)

All 32 branches are keyed per block, from |v_k|² and σ²_v,k.

- a_k = √(ŝ_k²/σ²_v,k), x = √(|v_k|²/σ²_v,k);
  g = Λ(x, a_k) + ln(P₁/(1 − P₁)), P₁ = 0.44 (−0.2412 nats; derived).
- **Squelch:** open while a_k ≥ a_min,k = 3·(L_k/16 ms)^(1/4): 2.622 at
  k = 1 to 5.525 at k = 32 (scaling derived, 3 heuristic). The posterior
  sent to periodicity is p where open, 0 where closed.
- **Full-LLR keying (amplitude known):** down where open and g > h, up
  where closed or g < −h, else unchanged; h = **1 nat** (heuristic).
- **Unknown-amplitude test (at an over's start):** down at x > x_on,k, up
  at x < x_off = √(−2 ln 0.3) = 1.552 (noise alone exceeds it 30% of the
  time; heuristic release probability). x_on,k = 4.6428 (k = 1) … 4.2036
  (k = 32), **measured** for 0.01 false marks/s per branch in
  channel-shaped noise (the target heuristic). Marks keyed this way are
  provisional (up to L_k too long, derived).
- **Amplitude, known** (online EM, one step per block): w = Σp,
  m = Σp|v_k|²/w, W ← W + w, ŝ² ← max(0, ŝ² + s·(m − 2σ²_v,k − ŝ²)),
  s = min(1, max(1 − (1−α)^w, w/W)), α = 1 − e^(−1/(τ_a r)) = 1.332·10⁻³
  per sample, τ_a = 0.5 s of key-down weight (heuristic).
- **Amplitude, unknown (seed):** keyed samples are kept (at most the last
  4·W_min of keyed time; heuristic); ŝ² = max(0, Q₀.₉ − 2σ²_v,k), the
  90% quantile because the ramps pull the mean down (heuristic). Ready to
  re-key once W ≥ W_min = 0.8 s of keyed time.

#### Duration fit (bank decoder)

Each branch fits its marks and spaces (s; densities in ln d).

- **Parameters** θ = (T, w, qT, T_g): dit, weighting (how much every mark
  is lengthened and every space shortened, e.g. by a transmitter's keying
  or by the filter), dah, gap timebase (equal to T in standard spacing;
  T_g > T for Farnsworth spacing).
- **Classes**, log-normal around medians: dit T + w, dah qT + w; element
  space T − w, character gap 3T_g − w, word gap 7T_g − w;
  ln d ~ N(ln μ_c, s_c²), s_c² = σ_ln² + σ_t²/μ_c², σ_ln = 0.15 (marks),
  0.25 (spaces) (heuristic). A class with μ_c ≤ 0 is dropped.
- **Priors** (derived from VE3NEA's character and word-length tables):
  marks dit 0.5716, dah 0.4284; spaces element 0.6467, character 0.2379,
  word 0.1154; each × (1 − ε).
- **Outlier:** ε = 0.05, log-uniform on 1 ms–10 s (−5.216 nats in ln d);
  durations clamped to that range (heuristic).
- **Timing resolution:** σ_t² = 2(L_k/max(a, 1))² + 2/(12r²) s² (two edges,
  each a boxcar ramp moved by noise, plus sampling; derived, first order).
- **Per observation:** ℓ_c = ln((1−ε)P_c) − ½z²/s_c² − ½ln s_c² − ln√(2π),
  z = ln d − ln μ_c; ℓ_total = log-sum-exp over the observation's classes
  and the outlier.
- **Grid and memory:** T from 12 ms in 1% steps to 242.2 ms (303 points;
  step placeholder); q ∈ {3, 4, 5}; w/T ∈ {−0.4, 0, 0.4, 0.8};
  T_g/T ∈ {1, 1.59, 2.52, 4, 6.35} (grids measured, E5). Two tables hold
  every grid point's log-likelihood (marks over (T, q, w), spaces over
  (T, w, T_g)); each observation multiplies them by λ = e^(−1/48)
  (N_mem = 48 marks and spaces, measured) and adds its own. The last 192
  observations are kept for refinement (the rest weighs e^(−4) = 1.8%,
  derived).
- **Maximum:** the score over (T, w) is the best q of the mark table plus
  the best T_g of the space table, minus π(ln T − ln T_P)²/(2σ_P²),
  σ_P = 0.1 (heuristic), when a confident T_P exists (weight π = 1).
- **Refinement:** 2 Gauss–Newton steps in ln d with responsibilities held
  per step, damping of 0.2T per parameter, clipping (w ∈ [−0.6, 1.2]T,
  qT ∈ [2, 6]T, T_g ∈ [0.8, 10]T); kept only if the weighted
  log-likelihood on the retained history does not drop (heuristic).
- **Quality** Q = Σλ^age ℓ_total / Σλ^age, nats per element. A mark is a
  dah if ℓ_dah > ℓ_dit; a space takes its likeliest class.
- **Fast evaluation:** the likelihood over the grid is the decoder's main
  cost. ℓ_total is computed in one pass as
  m + ln(1 + Σe^(x−m)) (terms more than 40 nats below the largest m left
  out), with SLEEF's vectorized exp and ln (stated bound 1 ulp); this
  changes ℓ_total only in its last bits (bounds derived in A.8c).

#### Periodicity (bank decoder)

A coarse speed T_P from branch 1's keying, independent of the fits; it
feeds the fits' prior (so that they find the right speed quickly) and
selection's fallback (when no fit is yet trustworthy), and never itself.

- **Input:** branch 1's squelched posterior p, averaged in pairs to
  r_P = 750 samples/s; recomputed every 0.25 s (heuristic).
- **Candidates:** the fit's T grid (303 points τ_c, 12–242.2 ms), all
  judged over the same two windows of W = 5 and 10 s
  (`periodicity_windows_s`; 5 and 10 s since 2026-10-07, stage 1's 2, 5
  and 10 s by `--set`),
  N = max(16, round(W r_P)) = 3750 and 7500 samples of the most
  recent p; a window that is not yet full gives no estimate.
- **Autocorrelation:** x = p − mean(p), biased normalized
  ρ[τ] = Σx[m]x[m+τ]/Σx² (by FFT, as the prototype).
- **Comb on Π = 2T** (owner, E1; 2T because consecutive edges T apart have
  opposite signs, derived): tooth(c) = mean ρ over c ± 0.075Π; score =
  mean over k = 1…4 of tooth(kΠ) − ½(tooth((k−½)Π) + tooth((k+½)Π)),
  dimensionless (teeth and width placeholders, E3), with T = τ_c. A
  candidate counts only if 9.15τ_c ≤ (N − 1)/2, i.e. τ_c ≤ W/18.3 (derived):
  every candidate in the 5 and 10 s windows (273 and 546 ms; a 2 s window,
  stage 1's, reaches 109 ms, 11 WPM).
- **T_P:** per window the best candidate; T_P is the shortest window's
  estimate whose score is ≥ **0.03** (placeholder); else none.
- Removed (2026-10-07): windows in dits per candidate, N_w·τ_c (Plan B,
  B4a; Plan B record, section 6).
- Removed (2026-10-07): one window per row following the selected
  branch's fitted dit, N_w·T̂ (Plan B, B4a-C; Plan B record, section 6.6).

#### Text model and branch selection (bank decoder)

- **Text model:** unigram ln(w/2688) nats per character over VE3NEA's
  41-symbol table (derived); valid codes missing from it −5.817 nats, `*`
  −13.816 nats (heuristic). A branch's text score is the mean over its
  last **10** characters (placeholder), word spaces not counted.
- **Eligibility:** |ln(L_k/(0.8T_k))| ≤ ln 1.1 (one ladder step), with fit
  memory ≥ 8 elements (heuristic): the branch's fitted dit matches its own
  filter, so it is decoding at its own speed.
- **Best branch:** among eligible branches, those within ε_Q = 0.05 nats
  per element of the best quality Q tie (placeholder); if all tied
  branches have text, only those within 0.1 nats per character of the
  likeliest text stay tied (heuristic); the longest tied branch wins
  (better SNR). With none eligible: the likeliest text if it leads by
  ≥ 1.0 nats per character, else the branch with L_k nearest 0.8T_P, else
  branch 1.
- **Switching:** to avoid flicker, the published branch changes only after
  the same other branch has been best for **M = 4** consecutive instants,
  all eligible or all fallback picks (placeholder).

#### Channel decoder (bank decoder)

- **Marks and spaces:** a key change at sample n is at n/r − (N_k − 1)/(2r)
  s (group delay removed), with variance σ_t². Durations keyed by the
  known-amplitude test enter the branch's fit (re-maximized with the T_P
  prior); provisional ones enter none. Classification by the current fit;
  a character gap ends a character, a word gap adds a word space.
- **New over:** an *over* is one station's turn to transmit (from radio
  practice); a long enough silence ends it, because the next transmission
  may come from another station, at another speed and level. When the key
  has been up longer than T_new = max(0.5 s, 12·T_g) since the branch's
  last key-up (2.88 s without a fit; 0.576 s at 25 WPM; placeholders), the
  branch ends its character, keeps its fit as the previous over's, starts
  a fresh fit, decodes with the previous fit until the re-key, and its
  amplitude becomes unknown.
- **Clocks** (stage 1's rule): the time-out's count and the stretch start
  where the amplitude became unknown; a cleared time-out restarts only the
  count.
- Removed (2026-10-07): the clocks started at the first provisional mark,
  with the stretch's lead 7·d_k, and a cleared time-out moving the stretch
  (Plan B, B4d; Plan B record, section 10).
- **Re-key:** once the over has a mark and **0.8 s of keyed time**
  (`rekey_after_s`), the stretch (from its start, ≤ 20 s back) is keyed again
  with the full LLR at each candidate amplitude (the seed, and the previous
  over's if any); each candidate's marks and spaces go into a fresh fit and
  into the previous fit continued; the candidate whose fit explains the
  stretch best (mean log-likelihood per element) wins, its characters
  replace the stretch's (reason "rekey") and the keyer switches to the full
  LLR (candidate choice heuristic).
- **Time-out:** if the wait is not reached within **2 s** of channel time
  from the count's start (`rekey_timeout_s`), the stretch is re-keyed at
  the previous over's amplitude if that keys anything (reason "timeout");
  otherwise its provisional characters are deleted and the count
  restarts. This removes noise keyed after the last over.
- **Fresh fit against the previous:** the fresh fit replaces the continued
  one only with ≥ 8 of the over's marks and spaces (placeholder) and a
  log-likelihood gain > ½·4·ln n nats on them (BIC form, derived; k = 4
  heuristic); the competition ends after 192 observations.
- **Switch replacement:** on a switch, the new branch's characters replace
  the published ones from the start of its character containing the time
  its eligible run began (a fallback pick: from the switch's time).
- **Corrections:** a replacement from time f at time t cuts at
  c = max(f, t − 20 s) by overlap: a published character is kept if it
  starts before t − 20 s or ends before c. It is recorded only if the text
  changes. Nothing older than **20 s** (owner) is ever changed.
- **End of stream:** the last partial block is processed, every open
  character ended and published.

#### The bank decoder behind the engine

Each call returns the characters appended since the last call, then the
corrections in order: `from_index`, the bank's characters from it on, the
time, the reason ("switch", "rekey", "timeout" or "resync") and the reach
(≤ 20 s, except a resync). A consumer appends, then applies each
correction by keeping the first `from_index` characters and appending its
characters; the result equals the bank's text after every call (derived;
a "resync" correction repairs any difference). The *final text* has every
correction applied, the *immediate text* none. Speed and confidence stay 0
(`DecodeUpdate::wpm` and `confidence`: `BankDecoder` never sets them, so the events carry 0 WPM, though each
branch fits a dit) and per-character probability is 1: placeholders.

**Cost.** Memory is about 8.3–13.6 MB per channel (derived from the
allocated arrays; chiefly the 21.1 s window of |v_k|² and the fits). CPU
is 28.85 ms per channel-second at the defaults (measured: run `d5-bank` on
the development set, the replay tool with 10 threads on the Linux machine;
development-set results record, section 6), against about 0.6 ms for
Matched (0.61 ms of process CPU through the engine on 26 check runs;
milestone 2c bank results record, section 4.6). The figure of about 42 ms
cited before (41.98 ms, run `bank-b4g`, Plan B results record, section 13)
was measured on the old development set, with the 2 s periodicity window
that task D5 later dropped; on the current set that configuration takes
30.35 ms (development-set results record, section 6), so the material
accounts for most of the difference.


Code: the branch filters and the envelope likelihood
(`engine/src/bank/filters.cpp`), the noise estimates (`noise.cpp`), the
keying (`keying.cpp`), the duration fit
(`fit.cpp`, `vecmath*.cpp`), the periodicity estimate (`periodicity.cpp`),
the text model and branch selection (`selection.cpp`), the channel decoder
(`channel.cpp`), and the engine's `BankDecoder` (`engine/src/bank_decoder.cpp`;
`kz4ap-bench --decoder bank`). The replay tool `kz4ap-bank-replay` (bench)
runs it on recorded channel streams. Each module is a port of the stage-1
prototype's module of the same name (`training/kz4ap_proto`, removed),
checked against the prototype's golden values (relative 10⁻⁹; discrete
outputs exactly), which stay in `engine/tests/data/bank/`; the port checks
are in the Plan A record, section 6.1. Status labels below are as the
prototype's `params.py` marked them, updated by Plan B.

### The bank in outline (moved from the body, 2026-10-31)

The reading account the body held while the bank was the chain under development. Its section 8c is now a summary.

**The idea.** Matched's filter has to know the speed to be the right
length, and the speed comes from what the filter decodes: a feedback loop
that can lock onto a wrong speed. The bank removes the loop. It runs
**32 filters at once**, one per speed from 100 down to 5 WPM; each
*branch* decodes its own text with no knowledge of the others' text, and
a selector publishes one branch's text. It is frozen at its current
defaults as the reference for new decoders (design spec §5.2).

**Input.** The channel stream is shifted by the detector's current
frequency (the anchor) so the station sits near 0 Hz; there is no separate
tracker. Whatever offset remains, each branch's filter attenuates it.

**The branches.** Branch k is a moving average of length

  L_k = 9.6 ms × 1.1^(k−1),  k = 1 … 32  (9.6 ms to 184 ms),

each 10% longer than the last (the ratio and speed range owner; the
filter as 0.8 of a dit heuristic, as in Matched). Each is realized as
N_k = round(L_k·r) samples at the channel rate r, 14 to 276 (derived), so
branch 1 is 9.33 ms long. Each branch's *nominal dit* is d_k = L_k/0.8: 12 ms
(100 WPM) on branch 1, 50 ms on branch 16 (24 WPM), 230 ms (5.2 WPM) on
branch 32.

**The likelihood.** Each branch gives every output sample v the
log-likelihood ratio of key-down against key-up: how much more likely the
observed |v| is with a carrier plus noise (Rician) than with noise alone
(Rayleigh),

  Λ = −a²/2 + ln I₀(a·x)  (nats),  x = |v|/σ_k,  a = ŝ/σ_k,

with σ_k the branch's noise per real component, ŝ its *amplitude* (its
estimate of the station's key-down carrier amplitude) and I₀ the modified
Bessel function of order 0 (the form derived). In white noise
a² = 2·S₅₀₀·(500 Hz)·L_k, S₅₀₀ as a linear ratio (derived). A longer branch
passes less noise, so a slow station gets a cleaner signal on its own
branch: the branch's own SNR, a²/2, is S₅₀₀ + 6.8 dB on branch 1, + 12.8 dB
for a 25 WPM filter (38.4 ms, between branches 15 and 16) and + 19.6 dB on
branch 32, each in dB SNR in that branch's own noise bandwidth, with the
nominal L_k. Adding the prior log-odds of key-down gives the log-odds
g = Λ + ln(0.44/0.56), in nats (PARIS keys down 22 of every 50 dit units; derived),
and the probability of key-down is p = 1/(1 + e^(−g)).

#### Noise, in outline

Every branch needs its own noise level σ²_k. The noise in the channel is
not white: the 252 Hz channel filter shapes it, and interference adds
color. So σ²_k does not simply scale as 1/L_k; each branch's noise is the
noise spectrum S(f) weighted by that branch's filter, ∫ S(f)·|H_k(f)|² df.
The bank therefore takes the **level** from branch 1 and the **ratios**
between branches from a measured noise spectrum (the method chosen by
measurement in the stage-1 prototype).

- **Level.** Branch 1 runs Matched's *three-tap guard* (without Matched's
  floor lift): of three outputs N_1 = 14 samples (9.33 ms) apart, which
  share no input samples, the middle one is taken as noise if it is small
  (|v_1|²/2σ²_1 below κ = 1.75) and both neighbors are below 4 (heuristic
  values). Accepting only small samples biases the average low by a known
  factor, m(κ) = 0.632, the mean of an exponential truncated at κ, which
  the update divides out (derived). Memory 2 s (heuristic). For the first
  0.32 s of non-zero input, a warm-up sets the level from the 20% quantile
  of the output power (the duration heuristic, the scaling derived for
  noise).
- **Spectrum.** The channel stream is cut into segments of 171 ms
  (5.86 Hz bins). Samples near any output of branch 1 stronger than
  4 × its noise power (|v_1|²/2σ²_1 ≥ 4, the guard's neighbor threshold)
  are left out, with a margin of **4.8 ms** on each side (half of branch
  1's nominal length, 9.6 ms; heuristic, owner); a segment counts only if
  at least half of it is left (heuristic). This is a level test on branch
  1's output, not its keying: no keying decision feeds the noise estimate.
  The kept segments build an averaged spectrum (2 s memory), smoothed over
  ±25 Hz (heuristic).
- **Ratios.** Branch k's noise is branch 1's level times
  ∫ S·|H_k|² df / ∫ S·|H_1|² df, S that spectrum. Leaving out samples near
  signals removes mostly low-frequency power, which the long branches
  weight most, so the masked spectrum reads each branch's noise slightly
  low; a factor per branch, 0.84 (branch 1) to 0.78 (branch 32), corrects
  it (measured in white noise, 200 seeds; valid only for these defaults).
- **Exact zeros** are missing data: a receiver's output always carries
  noise, so a run of exact zeros is padding or a dead channel, not a
  measurement (derived). Until the first non-zero sample the channel
  decodes nothing.
- **Recovery.** If branch 1 accepts nothing for **8 s** (4 × the 2 s
  memory; heuristic), as after a sudden large rise of the noise, which
  would leave the estimate stuck low, every branch's noise is
  re-initialized from its recent input; in seconds, not dits, because
  noise has no keying speed.

Two other noise methods remain selectable, not the default:
"spectrum-level" takes the level from the spectrum as well, and "branch"
runs the three-tap guard on every branch.

#### The back end, in outline

Everything advances in blocks of 32 samples (21.33 ms; heuristic). While a
branch knows the station's amplitude, it keys every sample with the
log-odds g, ±1 nat of hysteresis (heuristic) and a squelch. At the
stream's start and at each new *over* (one station's turn to transmit,
which a long enough silence ends) the amplitude is unknown: the branch
keys with a plain threshold on x until 0.8 s of keyed time (measured) lets
it seed the amplitude and key that stretch again with the likelihood. A
2 s time-out (heuristic) re-keys at the previous over's amplitude or
deletes the provisional characters, removing noise keyed after a station
stops. Each branch fits the station's timing (dit, dah/dit ratio,
weighting, gap timebase) to its own marks and spaces, helped by a coarse
speed from the rhythm of branch 1's keying. A selector publishes the text
of a branch whose fitted dit matches its own filter and whose fit explains
its intervals best, and corrects published text up to 20 s back (owner).
The bank costs 28.85 ms of CPU per channel-second at its defaults on the
development set (measured on the Linux machine: the development-set results
record, section 6, run `d5-bank`), against about 0.6 ms for Matched in
another run (milestone 2c bank results record, section 4.6). Exact form:
appendix A.8c, "Block cadence and order" and the sections "Keying time
constants" to "The bank decoder behind the engine".


### The bank: ladder, filters, likelihood

**Derivations.**

- **Ladder.** L_k = L_1 · ρ^(k−1), L_1 = β · 1.2 s / WPM_max, ρ = 1.1
  (dimensionless ratio of neighboring branches). With β = 0.8 dit and
  WPM_max = 100 words/min, L_1 = 0.8 · 1.2 s / 100 = 9.6 ms. The ladder
  stops at the first branch within one step of the optimum for
  WPM_min = 5 words/min, L_max = β · 1.2 s / WPM_min = 192 ms: the count is
  K = ⌈ln(L_max / L_1) / ln ρ − 10⁻⁹⌉ = 32, giving L_32 = 184.3 ms. One dit
  lasts 1.2 s / WPM, so each branch is the matched length β·dit of one
  speed.
- **Boxcar.** N_k = max(1, round(L_k · r)) samples (ties to even), the
  point where seconds become samples; at 2000 samples/s the same durations
  give 19 to 369 samples. It is computed as a running cumulative sum c
  (complex, summed in order from the stream's start),
  v_k[m] = (c[m+1] − c[max(m+1−N_k, 0)]) · (1/N_k): numpy divides a complex
  array by N_k + 0j by multiplying both parts by 1/N_k, which can differ
  from dividing by N_k in the last bit, so the port multiplies too. The
  first N_k − 1 outputs ramp up (zeros before the stream). |v_k| is
  computed as numpy computes it for complex128 (its vectorized loop): the
  larger of |Re|, |Im| times √(fma(ρ, ρ, 1)), ρ = smaller / larger (0 for
  0). The channel decoder stores |v_k|² rounded to float32, and every later
  stage reads those rounded values (FS²).
- **Envelope likelihood.** x = |v_k| / σ_v (σ_v in FS, the noise's
  per-component scale), a = ŝ / σ_v; Λ = −a²/2 + ln I₀(a·x) nats (Proakis &
  Salehi, eq. 4.5-21; the same expression as Matched). ln I₀ is the
  logarithm of the Abramowitz & Stegun polynomial approximations: 9.8.1 for
  z < 3.75 (I₀ itself, published error bound |ε| < 1.6 · 10⁻⁷) and 9.8.2 for
  z ≥ 3.75 (the scaled form √z · e⁻ᶻ · I₀(z), bound |ε| < 1.9 · 10⁻⁷); the
  bounds are the published ones, not re-measured here. The bank calls the
  same functions Matched uses (`kz4ap::log_bessel_i0`,
  `kz4ap::envelope_llr`, in `matched_front_end.cpp`). g is clipped to
  ±50 nats so that exp never overflows.

**Provenance.** WPM_min = 5 and WPM_max = 100 words/min and ρ = 1.1: owner;
β = 0.8 dit heuristic (the matched shape is derived, the fraction is not);
the logistic clip (±50 nats) and the 10⁻⁹ guard in the branch count:
numerical choices, not tuned.

### Noise

The estimate advances once per block of round(block_s · r) samples
(32 at r = 1500 samples/s), before that block is keyed. The three-tap
guard judges the block's samples against σ² as it stood at the block's
start; the spectrum's mask uses σ²_v,1 after that update. The inputs are u
(FS) and the branches' float32-rounded |v_k|² (FS²).

**Derivations.**

- **Three-tap level.** For each sample n of the block with n − n_s ≥ 2N_k,
  where n_s is the stream's first sample or, after an exact-zero input
  sample, the sample after the latest one, the middle tap |v_k[n−N_k]|² is
  accepted if it is below κ · 2σ² and both neighbors, |v_k[n]|² and
  |v_k[n−2N_k]|², are below κ_n · 2σ² (taps N_k apart share no inputs, so
  in white noise they are independent). W starts at 0.1 × the warm-up's
  sample count (48 at 1500 samples/s). m(κ) = 0.632 at κ = 1.75 is the mean
  of an exponential variable with mean 1 truncated at κ (in Gaussian noise
  |v|²/(2σ_v²) is exponential with mean 1; A.8b). A block in which no branch
  accepts a tap changes nothing, not even W. The floor of 10⁻²⁰ FS²
  (−200 dBFS) keeps x = |v|/σ_v finite on noise-free input.
- **Warm-up.** Up to and including the first block with which the non-zero
  input samples reach round(0.32 s · r) (480 at 1500 samples/s), σ² is
  recomputed each block holding such samples from the 20% quantile of
  |v_k|² over every non-zero input sample so far, kept by the estimator
  itself, by numpy's default ("linear", Hyndman & Fan type 7) definition,
  ported exactly (`bank::quantile_linear`). In Gaussian noise the 20%
  quantile of |v|² is 2σ_v²·(−ln 0.8), so in noise alone the estimate is
  consistent: it converges to σ_v² as the warm-up grows. Over the 480
  correlated samples of the warm-up it is not exactly unbiased (not
  computed).
- **Spectrum segments.** M = max(16, round(T_seg · r)) samples from sample
  0 (T_seg = 256/1500 s; M = 256 at 1500 samples/s, bins r/M = 5.86 Hz). A
  segment starting at sample s is examined in the first block whose end n₁
  satisfies s + M + N_1 − 1 + R ≤ n₁, R = round(g · r) samples (g = 4.8 ms:
  R = round(7.2) = 7 samples, 4.67 ms, at 1500 samples/s), because its mask
  needs |v_1|² that far ahead. Segments examined before the three-tap
  warm-up has ended are discarded. Sample u[i] feeds v_1[i … i + N_1 − 1],
  hence the mask's reach. The shape S starts at the first accepted
  periodogram. I_m is in FS² per bin; its mean over the M bins is the
  power per sample. The DFT is the engine's pocketfft in double precision
  (`detail::fft_forward` for `std::complex<double>`, `engine/src/fft.hpp`):
  unnormalized, bin m at m/M cycles per sample, m = 0 … M−1, the same
  definition and order as `numpy.fft.fft`.
- **What the mask removes.** Next to a mark the mask leaves out N_1 − 1 + R
  samples on each side where |v_1|² reaches the flag level as soon as the
  boxcar overlaps the mark (a strong station): 2 · (13 + 7) = 40 samples
  (26.7 ms) per gap at 1500 samples/s, 2 · (13 + 30) = 86 samples (57.3 ms)
  with stage 1's 20 ms margin. (The stage-2 spec's "20 ms before, 20 ms plus
  L_1 after", about 50 ms, counts L_1 once.) The clean fraction while a
  station sends PARIS at S₅₀₀ = 20 dB, from a noise-free model of this rule
  (the bench's keying with 5 ms edges, the flag level at the true σ²_v,1):
  35.9% at 40 words/min, 43.3% at 25 and 49.5% at 12 (stage 1's margin:
  20.5%, 26.8% and 40.8%; the spec's 21%, 28% and 42%), before the
  segments' 50% rule; the same model gives 2.07, 2.53 and 0.82 accepted
  segments per second (1.91, 1.69 and 0.59 at 20 ms).
- **Smoothing and branch weights.** A circular moving mean over 2h + 1
  bins, h = round(25 Hz · M / r) = 4 bins (±23.4 Hz at 1500 samples/s).
  W_k[m] (dimensionless) is the mean of |H_k(f)|² over 16 equally spaced
  frequencies across bin m (offsets ((j + ½)/16 − ½)·r/M, j = 0 … 15,
  around the bin's center as `numpy.fft.fftfreq` places it, so bins above
  M/2 are the negative frequencies).
- **Per-branch variances.** Variant (b) ("spectrum-level"): the complex
  power of v_k is (1/M)·Σ_m I_m W_k[m], half of it per real component.
  Before any segment has entered, σ²_v,k = σ²_v,1 · N_1/N_k, exact for
  white noise (Parseval).
- **Why the mask bias does not cancel.** The mask leaves out mostly
  low-frequency power (the station is near 0 Hz), so the masked spectrum
  reads each branch's noise low by a factor that differs per branch, and so
  does not cancel in the ratio. b_k = (σ²_v,k from the masked, smoothed
  spectrum) / (true σ²_v,k), the segment-weighted mean over the noise
  streams.
- **Exact zeros are missing data.** A receiver's output carries noise, so a
  run of input samples that are exactly 0 FS (both components; a
  zero-padded recording, a dead channel) is padding, not a measurement of
  the noise. An exact-zero input sample enters neither the three-tap
  warm-up nor the recovery's history or count, so a block whose input
  samples are all exactly 0 FS changes nothing in the three-tap estimate
  (not the warm-up, not σ², not W, not the recovery's count), and in a
  block that is only partly zero only the non-zero samples count: the
  warm-up runs on the first 0.32 s of non-zero input samples. A tap counts
  only from 2N_k samples after the sample following the latest exact zero:
  its middle and newest taps then hold no zero, and its oldest tap's boxcar
  may reach back into the zeros, exactly as at a stream's start. So a
  single isolated exact zero at sample z blocks branch k's taps at z and at
  the 2N_k samples after it (a tap at i counts only if i − z > 2N_k):
  2N_k + 1 samples in all, 29 (19.3 ms) for branch 1 (N_1 = 14) and 553
  (369 ms) for branch 32 (N_32 = 276). Until the first non-zero sample σ²
  is unknown (NaN), as before a stream's first block. In the spectrum, a
  segment whose samples are all exact zeros is not offered, and in any
  other segment each exact-zero sample is left out of the mask as a flagged
  sample is: a segment straddling the edge of a run of zeros is measured on
  its non-zero part (Σw² counts only those samples, so its level is not
  read low), it needs 50% non-zero, unflagged samples to enter, and an
  all-zero periodogram, hence a 0/0 ratio, cannot occur. Without exact
  zeros every one of these rules gives the prototype's arithmetic
  unchanged.
- **Why a stuck level needs a recovery.** On exact zeros the prototype's
  warm-up set σ² = 10⁻²⁰ FS² and, once noise arrived, no tap passed the
  guard again (acceptance (1 − e^(−κρ))(1 − e^(−κ_n ρ))², about 10⁻⁵⁴ per
  tap at ρ = σ̂²/σ² = 10⁻²⁰/0.036). The same lock-up follows any rise of
  the true noise level by a large factor faster than the estimate follows
  (at 60 dB, ρ = 10⁻⁶ and the acceptance is about 10⁻¹⁷ per tap), for
  example a band change or a receiver gain step. Hence the recovery: if
  branch 1 has accepted no middle tap for `noise_stuck_s` = 8 s (= 4 τ_n) of
  non-zero input, every branch's σ² is set again by the warm-up rule over
  that branch's last 0.32 s of non-zero input (a ring of 480 |v_k|² values
  per branch), W is kept and the update resumes; the firings are counted
  (`recoveries()`, written per channel to the replay tool's decoded files
  as `noise_recoveries`, with `noise_zero_blocks`).
- **Why the recovery is gated on branch 1** (for every method; the
  controller's ruling, option (A)). Branch 1 is the shortest boxcar
  (N_1 = 14 samples at 1500 samples/s). A tap at n reads v[n], v[n − N] and
  v[n − 2N], whose boxcars span the 3N_k samples n − 3N_k + 1 … n, so it
  lies entirely in noise when 3N_1 = 42 samples (28.0 ms) are free of the
  station; a character space, 3 dits = 3.6/WPM s, is 54 samples (36 ms)
  even at max_wpm = 100 words/min, so branch 1 sees noise in every
  character space at every speed of the ladder (assuming rectangular
  keying: the margin at 100 words/min is only 12 samples, 8 ms, which the
  keying's rise and fall and the channel filter's tails eat into; element
  spaces, 1 dit, suffice up to 1.2 · r/42 = 42.9 words/min). A long branch
  does not: branch 32 (N_32 = 276 samples) needs 3N_32 = 828 samples
  (0.552 s) free of the station, longer than a word space (7 dits =
  8.4/WPM s) above about 15.2 words/min, so during continuous keying faster
  than that it accepts no tap at all. For "spectrum" and "spectrum-level"
  only branch 1 has a three-tap estimate, so the gate is their only form.
- **Recovery after a noise rise.** The recovery fires at the first block
  end at or after the rise + 8 s, its 0.32 s window then holds only the new
  noise, and every branch restarts from a 480-sample warm-up estimate of
  the new level. From above (ρ > 1) every tap is accepted and the excess
  decays as e^(−t/τ_n), so within a factor 2 of the new σ²_v,k from the
  rise + 8 s + 0.32 s + 2 τ_n (12.32 s) on, given a warm-up estimate at
  most 1 + e² = 8.4 times too high; from below (ρ < 1) the guard truncates
  and the rise is slower and not exponential, so no time is derived for
  it. Variant (b)'s shape follows after branch 1 recovers, with β per
  segment: τ_n ln 2 = 1.39 s to half the new level.
- **A continuous carrier longer than 8 s** also triggers the recovery: the
  level is then set to the carrier's (an estimate cannot tell a carrier
  from noise by tap acceptance alone) and decays back with τ_n once the
  carrier stops. For a 10 s carrier A² = 10⁴/N_1 FS² (40 dB above branch
  1's noise power 1/N_1 FS² per complex sample, white noise of 1 FS²; ρ in
  units of the noise's σ²_v,1): at the recovery ρ = 2·10⁴ ·
  q/(2·(−ln 0.8)), q = 0.988 (the 20% quantile of |A + n|² is about
  A²(1 − 2·0.8416·σ_v,1/A)), 46.5 dB relative to the noise; for the
  remaining 2 s of carrier every tap is accepted and ρ decays with τ_n
  toward 2·10⁴/(2 m(κ)), so at the carrier's end ρ = 2.63·10⁴ (44.2 dB
  relative to the noise); then ρ decays at 10·log₁₀(e)/τ_n = 2.17 dB
  (relative to the noise) per s toward 1/m(κ) = 1.58 (conservative:
  truncation lowers the target near ρ = 1) and reaches 2 after
  τ_n ln((26 290 − 1.58)/(2 − 1.58)) = 22.1 s. Branch k of the "branch"
  fallback starts higher by N_k/N_1 and takes τ_n ln(N_k/N_1) longer
  (28.0 s for k = 32). For the spectrum methods' branches 2 to 32 the
  factor 2 by max_k t_k + 0.25 s = 28.3 s is a measured margin, not
  derived: the shape takes the carrier's segments after branch 1 recovers
  and their excess decays with τ_n from at most A²/(2σ²_v,k) (a bound on
  that factor alone), but the level and the shape's ratio each within 2
  bound their product only within 4. Measured checks of all three cases:
  Plan B record, section 5.

**Provenance.**

- κ = 1.75, κ_n = 4, τ_n = 2 s and the 0.32 s warm-up: Matched's
  (milestone 2; heuristic); m(κ) and the 2·(−ln 0.8) warm-up scale
  derived. Matched's floor lift is not part of the prototype and is not
  ported.
- T_seg, the ±25 Hz smoothing and the 50% clean fraction: heuristic. The 16
  points per bin and the 10⁻²⁰ FS² floor: numerical choices.
- **The guard margin g = 4.8 ms** (`guard_margin_s`; Plan B, B4b; stage-2
  spec section 3.3, owner 2026-10-03; stage 1: 20 ms): g = 0.5 · L_1, L_1
  = 0.8 dits at 100 words/min = 9.6 ms, branch 1's nominal length. The
  margin covers what the flag misses next to a mark (keying edges, the
  parts of a mark's rise and fall below the flag level): properties of
  branch 1's filter and of the transmitter, not of the station's speed, so
  its class is seconds tied to L_1, not dits. The value is heuristic. It
  was measured on the development set with stage 1's time constants in
  seconds (re-key wait 0.8 s, time-out 2 s, windows 2, 5 and 10 s), the
  owner's instruction (2026-10-04), so that its effect is separate from
  B4a's dits; accepted segments while a station sends and the development
  set: Plan B record, sections 7.2 and 7.3.
- **The noise method** "spectrum" (variant (a)): measured, prototype E10
  (stage-1 record, section 3.1).
- **The mask bias b_k** (`BankConfig::mask_bias`, 0.8381 at k = 1 …
  0.7812 at k = 32, at the 4.8 ms margin): measured (Plan B, B4b, white
  noise, 200 seeds; adopted by B4d, the owner's decision of 2026-10-06;
  Plan B record, sections 7.1 and 10) by stage 1's Task 5 method on the C++
  estimate (`kz4ap-noise-mask white`): white noise of 1 FS² per complex
  sample from `std::mt19937_64` and Box–Muller, seeds 1001–1200, 60 s
  each, rounded to complex64 (the engine's sample type), the mean over the
  seeds rounded to four decimals; per-seed scatter 1.9% (k = 1) to 3.2%
  (k = 32), so the mean carries a standard error of about 0.14% to 0.23%
  (scatter / √200, derived); 69 166 of 70 000 segments accepted, kept
  fraction 0.828. Method checks: on stage 1's own Task 5 noise (numpy's
  `default_rng`, seeds 101–110) the same estimate at 20 ms gives stage 1's
  table to 4.9 · 10⁻⁵ (largest difference), and on seed 101 at 4.8 ms its
  masked branch powers equal the prototype's to a relative 1.3 · 10⁻¹⁵ with
  equal segment counts; at 20 ms the 200-seed source gives 0.8405 to
  0.7849, within 0.5% of stage 1's table, so the two noise sources agree.
  B4b first adopted a ten-seed table on stage 1's noise (0.8281 to 0.7713),
  1.2% to 1.5% below the 200-seed values at every branch: mostly the
  sampling error of ten seeds (one sign at every branch because the
  branches see the same noise); the margin's own effect is about −0.3% to
  −0.5% (measured). In the default (variant (a)) only b_k / b_1 enters,
  and the change of table moves branch k's σ²_v,k relative to branch 1's by
  at most 0.25% (0.011 dB relative to the earlier ratio, derived).
  Stage 1's table
  (20 ms margin; 0.8370 to 0.7852) is kept as `kStage1MaskBias` for the
  golden tests. **Valid only** for the default ladder, T_seg, smoothing,
  guard margin, clean fraction, κ_n and three-tap settings at
  1500 samples/s, in white noise; not re-measured at other rates.
- Exact zeros as missing data: derived (Plan B, B3). The recovery after 8 s
  (4 τ_n) of branch 1 accepting no tap: heuristic (Plan B, B3), seconds
  because the noise process has no keying speed; the gate on branch 1
  derived for rectangular keying; the fact relied on is measured: the
  development set's 525 channels never fire it. A per-branch rule (the
  brief's first form) fired on the noise golden stream (20 s, 25 words/min
  keying from 1.0 s) in the "branch" fallback after 8 s and set the long
  branches to the station's power, 3 to 4 orders of magnitude above the
  noise (measured), which the gate prevents. History and tests: Plan B
  record, sections 5 and 9.1.

**Limitations.**

- In channel-shaped noise stage 1's mask-bias ratios were 2.9% (k = 1) to
  5.9% (k = 32) higher (measured in the prototype at 20 ms; not re-measured
  at 4.8 ms), so the estimate is about that much low there.
- A carrier longer than 8 s sets the level to the carrier's (above); the
  recovery cannot tell a carrier from noise.

### Keying time constants

Stage 1's re-key settings in seconds, the same for every branch (Plan B,
B4g; owner, 2026-10-06, option a′), and the periodicity windows in seconds
for every candidate (owner, 2026-10-06 and 2026-10-07). The keyer, the
channel and the periodicity estimator turn the seconds into samples where
they use them.

| Setting (`BankConfig` field) | Value | Class | Status |
|---|---|---|---|
| Re-key wait and time-out (`rekey_after_s`, `rekey_timeout_s`) | W_min = 0.8 s of keyed (key-down) time and the time-out 2 s of channel time from the amplitude becoming unknown, every branch; the seed's memory 4 · 0.8 s = 3.2 s of keyed time (4800 samples); both must be positive (0, which once selected the variants in dits, is refused) | seconds (stage 1's measured 0.8 s, E9b) | the wait measured (E9b, 0.8 s adopted over 0.4 s and 0.2 s at 25 words/min); the time-out heuristic (stage 1); the default again since B4g |
| Periodicity windows (`periodicity_windows_s`) | 5 and 10 s, the same for every candidate; stage 1's 2, 5 and 10 s until 2026-10-07 | (2) seconds: a latency after a change (a stream's start, a new over, a speed change), felt in seconds; the reach limit τ_c ≤ W/18.3 (4.4 and 2.2 words/min; 11 words/min for a 2 s window) is physics any rule must wait for (owner, 2026-10-06) | placeholder: stage 1's values (E1) less the 2 s window, dropped on a measured failure below 10 words/min (owner, 2026-10-07; "Periodicity" below) |

**Derivations.** Branch 1's settings feed the periodicity estimate: its
input p is branch 1's squelched posterior, which depends on branch 1's
amplitude, seeded and re-keyed after its wait (0.8 s of keyed time) and
its time-out (2 s); so the re-key settings change the periodicity
estimate's input as well as the keying.

**Removed variants** (off by default since B4g; removed on 2026-10-07,
when the bank was frozen as the reference; measured on the development set
of 21 test cases):

- The wait and time-out in each branch's nominal dit, W_min,k = 16.7·d_k
  and 2.5·W_min,k (B4a): Plan B record, section 6.
- The re-key clocks started at the first provisional mark, the stretch's
  lead 7·d_k, and a cleared time-out moving the stretch (B4d): Plan B
  record, section 10.
- The wait counted in marks, 8 provisional marks with a 7 s time-out
  (B4e): Plan B record, section 11.
- The two guards on the counted marks, filter full and length ≥ L_k (B4f):
  Plan B record, section 12.

The default's own run, `bank-b4g` against `bank-b3b`, is in section 13.

**Provenance.** The owner's decision of 2026-10-06, option a′ (Plan B,
B4g): stage 1's re-key settings are the default again; the stage-2 spec is
not edited. Plan B's variants were removed with the owner's approval of
2026-10-07 (design spec section 5.2, the amendments of 2026-10-07: the
bank frozen as the reference).

**Limitations.** After a station stops, its branch's false characters
(provisional keying of noise) can stay published up to the time-out, 2 s,
inside the 20 s correction reach. The default keeps stage 1's known
losses: the time-out in seconds counts from the amplitude becoming
unknown, and the stretch reaches back to it (B4a's re-key trace; Plan B
record, section 6.5).

### Keying

Every branch is keyed separately, all 32 once per block, in this order: the
noise estimate is updated, then the block is keyed with the amplitude as it
stood at the block's start, then the amplitude is updated from the block.
The inputs are |v_k|² (FS², float32-rounded, widened exactly to double) and
σ²_v,k (FS², per real component); the keyer rounds nothing. The lengths L_k
it uses are the realized ones, N_k / r (s).

**Derivations.**

- **Posterior.** The posterior that leaves the keyer (for the periodicity
  estimate) is p where the squelch is open and 0 where it is closed; the
  amplitude update uses p before the squelch.
- **Squelch.** a_min,k = 3 · (L_k / 16 ms)^(1/4): 2.622 at L_1 =
  14/1500 s = 9.33 ms to 5.525 at L_32 = 276/1500 s = 184 ms. In noise
  alone ŝ² is a mean over about τ_a / L_k independent samples, so its
  spread grows as √L_k and a_min as L_k^(1/4) (milestone 2's principle with
  each branch's own σ_v).
- **Full-LLR keying.** Up wins if both conditions hold (they cannot both
  hold for h > 0). The prototype's vectorized hysteresis (the last event at
  or before each sample) is ported as a per-sample loop with the same state
  at every sample (`bank::hysteresis`).
- **Unknown-amplitude test.** While branch k's amplitude is unknown (from
  the stream's start, and from each `start_over` until
  `finish_over_start`), the key is a threshold test on x alone.
  x_off = √(−2 ln 0.3) = 1.552: noise alone (Rayleigh, P(x > X) =
  e^(−X²/2)) is above it 30% of the time. Without calibrated values the
  nominal x_on,k = √(−2 ln min(0.5, R_fa · L_k)) is used (4.308 at k = 1 …
  3.549 at k = 32; heuristic: the envelope's upcrossings make it key 7–10×
  more than R_fa); the clamp at 0.5 is a numerical guard
  (x_on ≥ √(2 ln 2) = 1.177), never active at the defaults. Marks keyed
  this way are provisional: the test keys down when x rises past x_on and
  up when it falls below x_off, low on the boxcar's ramps, so noise-free a
  rectangular mark of length d ≥ L_k measures
  d + L_k · (1 − (x_on + x_off)/a), up to L_k longer at high SNR, and
  noise delays the key-up (a space little longer than L_k can close up;
  measured in the prototype).
- **Amplitude, known (online EM).** m = Σ p·|v_k|² / max(w, 10⁻³⁰⁰);
  the update runs only if w > 0; s = min(1, max(1 − (1 − α)^w,
  w / max(W, 10⁻³⁰⁰))). The Rician mean square is 2σ² + s² (milestone 2's
  estimator, as Matched's). The sums are computed in numpy's pairwise
  order (`np.sum` along a row; numpy's `pairwise_sum` ported in
  keying.cpp), the same mathematical sum.
- **Amplitude, unknown (seed).** While unknown, w = 0 (no EM step) and only
  keyed samples count: each block's keyed |v_k|² are appended to a memory
  of at most the most recent round(4 · W_min · r) samples (4800 samples,
  3.2 s, on every branch at W_min = 0.8 s, as in stage 1), W grows by the number keyed, and Q₀.₉ is
  numpy's "linear" quantile (since Plan B's B4f computed by selecting the
  two order statistics it needs, `std::nth_element`, instead of sorting:
  the same value bit for bit, tested). The 90% quantile, not the mean, because the
  mean is pulled down by the boxcar's ramps, which the test keys.
- **Re-key bookkeeping.** `ready_to_rekey`: unknown and W ≥ W_min · r
  samples of keyed time (1200 samples at 0.8 s and 1500 samples/s, not
  rounded). The keyer reads W_min (`rekey_after_s`, s) from the
  configuration. `start_over(k)` keeps an established ŝ² as the
  fallback (`prev_amp2`; NaN while there is none), then sets ŝ² = 0,
  W = 0, empties the memory and marks k unknown.
  `finish_over_start(k, ŝ², key)` installs the re-keying's winning ŝ²
  (FS²), empties the memory, marks k known and sets its key state to the
  re-keyed stretch's last; W keeps the keyed-sample count (≥ W_min when
  called once ready), so the first EM steps after the switch move ŝ² by at
  most w / W rather than replacing it. The channel calls them after each
  block's step, branch by branch: (1) `start_over(k)` when a new over is
  due (the key is up and more than T_new = max(0.5 s, 12 · T_g) has passed
  since branch k's last key-up in this over; none yet: not due; T_g the
  current fit's, or 1.2 s / 5 = 0.24 s without a fit), whether or not the
  amplitude is known; otherwise, while k is unknown: (2)
  `finish_over_start(k, …)` after the stretch is re-keyed, once the over
  has a mark and W ≥ W_min (candidates: ŝ² and, if finite, `prev_amp2`);
  or, if not, once the time-out has passed since its count started (the
  amplitude becoming unknown, the stream's start or a `start_over` of a
  known branch, or the last time-out; a new over of a still-unknown branch
  does not reset it), (3) `finish_over_start(k, …)` with `prev_amp2` if it
  is finite and keys at least one sample of the stretch, and otherwise (4)
  `start_over(k)` again, which keeps k unknown so the keyed time counts
  afresh from then on.
- **Re-keying a stretch (`rekey`).** The stored |v_k|² of a stretch are
  keyed again from key up with the full LLR at fixed σ²_v,k and ŝ²
  (a = √(max(ŝ², 0) / σ²_v,k)), the same g, h = 1 nat and squelch.
- **Edges.** `edges` lists, per branch, (sample index, key state after it)
  at every change of key state against the state before the block: the
  marks and spaces the timing stage reads.
- **Exact zeros.** The keyer never sees a NaN σ²: while the noise estimate
  has none (only exact zeros so far) the channel does not call it. A run
  of exact zeros after the first estimate is keyed with σ² as it stood
  before the run (the noise estimate holds it): |v|² = 0 FS² gives x = 0,
  which keys nothing.

**Provenance.** P₁ = 0.44 derived (PARIS: key-down 22 of 50 dit units);
τ_a = 0.5 s heuristic (a heuristic running form of an EM update); h = 1 nat
heuristic; the squelch's 3 at 16 ms heuristic, its L^(1/4) scaling derived;
R_fa = 0.01 /s a heuristic target kept by E9b; the release probability 0.3
heuristic; the wait W_min = 0.8 s of keyed time measured (E9b, at 25
words/min, adopted over 0.4 s and 0.2 s; stage-1 record, section 3.9; the
default again since Plan B's B4g); the seed's memory of 4 × W_min and the
90% quantile heuristic; the 0.5
clamp and the 10⁻³⁰⁰ guards numerical choices. **x_on,k** (4.6428 at k = 1
… 4.2036 at k = 32, `BankConfig::x_on_values`): measured, prototype
experiment E9a (stage-1 record, section 3.9): channel-shaped noise, about
20 noise key-downs per branch in 2000 s, at a target R_fa = 0.01 false
marks/s per branch; not monotone in k (sampling scatter). **Valid** for
the 129-tap channel filter's noise shape, the default ladder at
1500 samples/s, and x measured with the exact σ²_v,k.

**Limitations.** The decoder divides by its estimated σ²_v,k, whose
white-noise mask bias is 2.9–5.9% off in channel-shaped noise: a 5% low σ²
raises x by about 2.5% and the false key-down rate by about 1.6×
(estimated in the prototype, not measured).

### Duration fit

`DurationFit`, `class_priors`, `resolution_var_s2`, `class_logliks`,
`observations_loglik`, `classify_mark`, `classify_space`. Durations in s,
variances in s², log-likelihoods in nats; densities in ln(duration).

**Derivations.**

- **Dropped classes.** A class whose median is not positive (the element
  space when w ≥ T) is dropped without renormalizing the others' priors
  (the prototype's ruling: a penalty of about ln(1 − 0.647) = −1.04 nats
  per space on a reading with no element spaces).
- **Class priors** (from VE3NEA's CW character frequencies and word-length
  table, `kz4ap_synth.messages`): per character its dits and dahs, its
  elements minus one element spaces, a character gap after every character
  but a word's last ((L − 1)/L per character) and a word gap per word
  (1/L), L = 3.062 characters the mean word length.
- **Outlier class.** Density ε / ln(10 s / 1 ms) in ln d, a log-density of
  −5.216 nats; every duration is clamped to [1 ms, 10 s] before it is
  scored, so the density is proper. A duration ≤ 0 s is an error in
  `class_logliks`, `observations_loglik` and the classifiers
  (`std::invalid_argument`, the prototype's ValueError); `DurationFit::add`
  ignores it.
- **Timing resolution.** An edge through a boxcar of length L_k is a ramp
  of slope ŝ/L_k, so noise of RMS σ_v moves its crossing by L_k / a
  (a = ŝ / σ_v); a duration has two edges; sampling at r adds 1/(12 r²) per
  edge (first order, high SNR; a floored at 1). σ_t² is turned into ln
  units to first order (σ_t²/μ_c²).
- **Combining classes.** ℓ_c is −∞ for the other kind of interval (a mark
  is never a space). The reference form (the prototype's) combines the
  classes in class order with logaddexp and then with the outlier:
  ln(e^x + e^y) = max(x, y) + log1p(exp(−|x − y|)), and x + ln 2 where
  x = y (numpy's formula; both −∞ gives −∞).
- **Evaluation, exact steps (Plan B, B2(a)).** Three restructurings that
  change no bit of any result (from IEEE arithmetic; tested bit for bit
  against a frozen copy of the earlier code). (1) Only the classes of the
  observation's kind are evaluated (2 for a mark, 3 for a space): the
  other kind's −∞ terms entered the logaddexp chain only as
  logaddexp(x, −∞) = x + log1p(0) = x, and the refinement only as
  responsibilities exp(−∞ − ℓ_total) = 0, whose products add ±0 to sums
  that are never −0. (2) logaddexp returns max(x, y) without calling exp
  and log1p when |x − y| ≥ (58 − k) ln 2 nats, k the binary exponent of
  max(x, y) (2^k ≤ |max| < 2^(k+1), k ≥ −1000): then exp(−|x − y|) ≤
  2^(k−58), less than a sixteenth of half the spacing of the doubles next
  to max(x, y), so numpy's formula rounds to max(x, y) exactly (the proof,
  with the libm error allowance, is in `fit.cpp` at `lae`). With the
  outlier's −5.216 nats as the larger term (k = 2) the threshold is
  38.8 nats. (Since the near-exact step below, the fit's own evaluation no
  longer calls logaddexp; the function keeps the skip.) (3) The best-fit
  search evaluates the retained history's terms 3 times instead of 5 (with
  2 refinement steps): the grid point's terms are the refinement's
  starting terms and the refined point's are its last, so they are reused
  for the acceptance test and the quality.
- **Evaluation, near-exact step (Plan B, B2(a)).** ℓ_total =
  m + ln(1 + Σ e^(x − m)), m the largest of the terms of the observation's
  kind and the outlier's −5.216 nats (the first largest; the outlier where
  a class only ties it), the sum over the other terms (one exp per term
  that is not the largest and one ln, instead of one exp and one log1p per
  term). The sum starts at the largest term's 1 and the others are added
  after it in class order, the outlier last. Terms more than 40 nats below
  m are left out, which changes no bit: every partial sum is ≥ 1, where
  the doubles are at least 2^−52 apart, and a left-out term is below
  e^−40 (1 + 2^−52) < 4.3 · 10⁻¹⁸ < 2^−53, so adding it would round back to
  the same partial sum. The ln is skipped where the sum is exactly 1. In
  the grid's log-likelihood a class whose term cannot come within 41 nats
  of the outlier's is left out before its ln s_c² is computed: s_c² ≥
  σ_ln², so ℓ_c ≤ ln((1 − ε) P_c) − ½ z²/s_c² − ½ ln σ_ln² − ln √(2π), a
  bound with no logarithm of the observation (1 nat of the 41 covers
  rounding); the result is the same bit for bit as with the term
  evaluated. The one-pass sum itself changes the last bits of ℓ_total; the
  per-class ℓ_c, s_c² and the classifications do not change. A NaN term
  gives NaN, otherwise a +∞ term gives +∞ (as the chain); a class term is
  never +∞ while σ_ln > 0.
- **The one-pass sum's bound against the logaddexp chain.** Each ℓ_total
  (the grid's and `class_logliks`') lies within 30 · 2^−52 · (|ℓ_total| +
  2 nats) of the chain's (a count of at most 15 roundings per evaluation,
  each within one unit in the last place, on quantities of magnitude
  ≤ |ℓ_total| + 2 nats), and the weighted log-likelihood at a fixed θ
  within Σ λ^age |Δℓ_total| plus each side's rounding of numpy's pairwise
  sum, (⌈n/8⌉ + ⌈log₂ n⌉ + 4) · 2^−53 · Σ |λ^age ℓ_total|, and of the
  prior's addition. This bound comes within 1% of the measured difference
  where one observation's difference dominates (a short history, or one
  term much larger than the others), because its first term is then the
  difference itself: derived and holding by construction, not fitted, and
  tight there.
- **SLEEF's exp and ln (Plan B, B2(b)).** The fit's exp and ln are SLEEF
  3.9.0's vectorized functions (`_u10`: a stated error bound of 1.0 unit
  in the last place) instead of the C library's: every ln s_c² of a class
  term (on the grid and on the retained history), the one-pass sum's
  e^(x − m) and its ln, and the refinement's responsibilities
  e^(ℓ_c − ℓ_total). They are evaluated on arrays: the grid's points in
  blocks of 256 (per block every class term's s_c², then all their ln
  together, then the terms, then every e^(x − m) of the block, then every
  ln of a sum), the retained history's observations all at once. Per value
  the operations and their order are unchanged; only exp and ln are
  SLEEF's. (A term already known to be −∞, with its median not positive or
  below the bound above, gets no ln s_c².) The implementation is chosen
  once at run time (`engine/src/bank/vecmath.cpp`): SLEEF's "finz"
  functions (with fused multiply-add) on AVX-512F, 8 doubles per call, or
  on AVX2 with FMA, 4 doubles; on a processor without them its "cinz"
  functions (no FMA) on AVX-512F, AVX or SSE2 (8, 4 or 2 doubles). SLEEF
  states that each family gives the same bits with every instruction set;
  so the fit's values are the same on every processor with AVX2 and FMA
  (most Intel Core processors since Haswell, 2013, and AMD since
  Excavator, 2015; not every Pentium, Celeron or Atom-class one), and a
  processor without them gives other last bits. Each instruction set's
  code is compiled in its own file for that set alone (on MSVC the AVX-512
  file as SLEEF compiles its own: AVX2 code generation, AVX-512F
  intrinsics), and each runs only where the processor reports the
  extensions its file may use, so the program runs on every x86-64
  processor (by construction and by the symbol check of the Plan B record,
  section 4.1, not by a run on a processor without AVX). The environment
  variable `KZ4AP_FIT_MATH` (`cinz`, `finz` or a full name) restricts the
  choice, for the tests and for one development-set replay only.
- **SLEEF's bound.** Against the one-pass code with the C library's exp and
  ln, each ℓ_total lies within 1.001 · 2^−52 · (5 |ℓ_total| + 14.3 +
  |ln σ_ln²|) nats (18.1 nats for the constant with σ_ln = 0.15;
  7.4 · 10⁻¹⁵ nats at ℓ_total = −3 nats), and the weighted log-likelihood
  at a fixed θ within the bound above from those totals' differences.
  Derivation (in `fit_test.cpp`, `sleef_bound`), with every exp and ln
  within 1 ulp of the exact value (SLEEF's stated bound; assumed, not
  proven, of the C libraries): the difference is each side's evaluation
  error of its own terms plus the exact log-sum-exp's change between the
  two sides' terms. Each side's one-pass evaluation errs by at most
  4.44 · 2^−52 + 2^−53 |ℓ_total| (the sum S ∈ [1, 4] off by at most
  3.05 · 2^−52 relative after ≤ 3 subtractions, exps and additions; its ln
  by 2^−52 ln 4 more; the final addition). The log-sum-exp moves by the
  responsibility-weighted mean of the terms' changes, Σ p_c |Δx_c| with
  Σ p_c ≤ 1; a term x = (a − ½ ln s²) − ln √(2π) changes by at most
  2^−52 (|ln s²| + 2|x| + 1), as the two ln s² differ by at most 2 ulp, and
  |ln s²| ≤ 2|x| + |ln σ_ln²| (ln((1 − ε) P_c) < 0 and z²/s² ≥ 0, else
  s² ≥ σ_ln²); with p |x − ℓ_total| = p |ln p| ≤ 1/e per class this gives
  2^−52 (4 |ℓ_total| + 5.42 + |ln σ_ln²|). The factor 1.001 covers the
  second-order terms. Against the logaddexp chain each ℓ_total lies within
  the sum of the two bounds.
- **Grid sizes and memory.** T on a log grid from 1.2 s / 100 = 12 ms in
  steps of 1% (×1.01) up to the first point ≥ 1.2 s / 5 = 240 ms: 303
  points, 12 ms to 242.2 ms. Marks over (T, q, w), 303 × 3 × 4 = 3636
  points; spaces over (T, w, T_g), 303 × 4 × 5 = 6060 points.
  λ = e^(−1/N_mem) = 0.97938, so the tables hold the exponentially weighted
  log-likelihood exactly (untruncated memory). The memory's weight is
  W ← λW + 1 elements. The last ⌈4 N_mem⌉ = 192 observations are retained
  for the refinement, its acceptance test and the quality, with weights
  λ^age (age 0 the newest); the tail left out weighs λ^192 = e^(−4) = 1.8%
  of the total.
- **Grid maximum.** The first maximum in (T, w) order is taken, then the
  first best q and T_g there: θ_grid = (T, (w/T)·T, q·T, (T_g/T)·T).
- **Refinement.** From θ_grid, EM-style: the class responsibilities of the
  current point are held fixed per step. Residual ln d − ln μ_c, Jacobian
  DESIGN_c / μ_c (1/s), weights λ^age · responsibility / s_c²; the T_P
  prior as one more residual ln T_P − ln T with weight π / σ_P²; damping
  toward the current point with standard deviation 0.2 T per parameter
  (1/(0.2 T)² on the diagonal), which keeps unobserved classes where they
  are. The 4 × 4 system is solved by LU with partial pivoting. After each
  step T is floored at 0.1 ms and the others clipped.
- **Acceptance and quality.** The refined point is kept only if its
  weighted log-likelihood on the retained history, Σ λ^age ℓ_total, plus
  the prior term, is at least the grid point's; otherwise θ_grid is kept.
  `best` returns T, q, w, T_g, Q and W; nothing before the first
  observation. A space is the class among element, character and word with
  the largest ℓ (the first on a tie). `observations_loglik` is the mean of
  ℓ_total over a set of observations, nats per element.

**Provenance.** N_mem = 48 measured (E4: adopted over 24 and 12; stage-1
record, section 3.7); the q, w/T and T_g/T grids measured (E5, the
"coarse" variant adopted; stage-1 record, section 3.8); the T step of 1% a
placeholder kept by E5; σ_ln = 0.15 (marks) and 0.25 (spaces), ε = 0.05,
the outlier range 1 ms–10 s, σ_P = 0.1 in ln T, 2 refinement steps, the
damping 0.2 T and the clipping bounds heuristic; the class priors, σ_t² and
the 1.8% tail derived; the 0.1 ms floor on T a numerical choice; the 40-nat
leave-out and the logaddexp skip threshold derived; the order of the
SLEEF implementations measured, not derived (the 2-double SSE2 cinz
functions are slower than the C library's ln and made the decoder slower
on both machines; the cinz AVX and AVX-512 versions made it faster on the
Linux machine only, the FMA versions on both; Plan B record, section 4);
the block of 256 a heuristic (25 856 B of stack scratch per call, no
measured effect claimed). Measured differences against the bounds, the
bit-for-bit checks and the cost: Plan B record, sections 3, 4 and 9.4.

**Limitations.** The fit's last bits depend on the processor's instruction
sets (AVX2 with FMA or not). The prototype's strict expected failure,
Farnsworth T_g with the E5 grids, holds in the port: T = 66.72 ms,
T_g = 192.2 ms against 207.0 ms.

### Periodicity

`t_grid`, `_normalized_acf`, `comb_estimate`, `Periodicity`. Only the comb
on the dit-plus-space period Π = 2T is ported: the prototype's default and
the owner's choice (E1). The prototype's other two methods (a sign-weighted
comb on the edges of p, and a fit to the nulls of p's spectrum) were not
adopted and are not ported; any other `periodicity_method` is an error
(`std::invalid_argument`).

**Derivations.**

- **Input.** p is averaged down by factor = max(1, round(r / 750
  samples/s)) samples (ties to even): 2 at r = 1500 samples/s (at
  2000 samples/s factor 3, r_P = 666.7 samples/s). Each averaged sample is
  the mean of factor consecutive samples of p; a remainder shorter than
  factor waits for the next block. A buffer keeps the last N_max averaged
  samples, the longest window (7500 samples, 10 s, at 750 samples/s, by
  default).
- **Windows and updates (stage 1's rule; 2 s dropped 2026-10-07).**
  The estimate uses only recent p, because the station changes (a stream
  starts, an over begins, the speed changes): a short window follows a
  change quickly, a long one is steadier. Two windows W = 5 and
  10 s shared by every candidate: N = max(16, round(W · r_P)) = 3750 and
  7500 samples, each the most recent N samples, each computed by one FFT
  (stage 1's 2 s window, 1500 samples, by `--set
  periodicity_windows_s=[2,5,10]`).
  The estimate is recomputed once round(0.25 s · r) samples of p (375 at
  1500 samples/s) have arrived since the last recomputation; between
  recomputations the last result stands. A window the buffer does not yet
  fill gives no estimate (score 0).
- **Autocorrelation.** Over one window's N samples, x = p − mean(p) and
  ρ[τ] = Σ_{m=0}^{N−1−τ} x[m] x[m+τ] / Σ_m x[m]², τ = 0 … N − 1
  (dimensionless; 1 at τ = 0); by FFT zero-padded to the smallest power of
  two ≥ 2N (so the circular correlation equals the linear one): 8192 and
  16 384 points by default (4096 for a 2 s window). No estimate when N < 16 or Σ x² ≤ 10⁻¹² · N (p does not
  vary; for instance all zero while the squelch is closed).
- Removed (2026-10-07): windows per candidate, N_w · τ_c, computed by
  sliding sums of lagged products (Plan B, B4a; Plan B record, sections 6
  and 9.5).
- **Candidates.** The duration fit's grid; the 1.01 is written into
  `t_grid` itself, not read from `t_grid_step`.
- **Comb.** For each candidate T, Π = 2T, in samples Π · r_P. A tooth at
  lag c is the mean of ρ over the lags ⌊c − 0.075 Π⌋ … ⌈c + 0.075 Π⌉ (±15%
  of T), clipped to 0 … N − 1; teeth at 2T, 4T, 6T and 8T, negative teeth
  halfway between. **Why 2T and not T:** Morse keying is not periodic, but
  it lives on a grid of dits, and consecutive keying edges T apart have
  opposite signs, so p's structure repeats at 2T; its autocorrelation is
  low at odd and high at even multiples of T, and a comb with teeth at
  multiples of T would peak at 2T (the comb was corrected to Π = 2T on
  2026-09-30, spec 4.4). **Score values.** The score is dimensionless and
  bounded by 2 in magnitude (an unbroken string of dits scores about 1.5).
  For random machine-keyed text the true dit scores about 0.31–0.37 and its
  alias at three times it about 0.18–0.24 (derived from the keying's
  autocorrelation as measured on noise-free keying:
  `docs/research/2026-10-05-periodicity-windows-and-rekey-analysis.md`,
  §2).
- **Reach.** A candidate counts only if its outermost lag,
  (4 + ½ + 0.075) Π = 9.15 T, is at most (N − 1)/2 samples. With the
  default fixed windows this caps T at (N − 1) / (18.3 r_P) ≈ W / 18.3:
  273 ms (4.4 words/min) in 5 s and 546 ms (2.2 words/min) in 10 s, so
  every candidate of the grid (≤ 242.2 ms) is within reach of both default
  windows (stage 1's 2 s window: 109 ms, 11 words/min); a window whose
  true T is beyond its cap still returns its best candidate within reach
  (often an alias at a fraction of T, or a candidate that is not
  confident). The estimate is the candidate with the largest
  score (the first on a tie; none if a score is NaN); none if no candidate
  is within reach.
- **Taper.** The biased estimate tapers each tooth by about (1 − τ/N), so
  a tooth's contrast shrinks with its lag. With the default fixed windows
  it depends on speed: at the 8T tooth 1 − 8 T/W, 0.92 at 25 words/min
  (T = 48 ms) in the 5 s window (0.81 in a 2 s window), about 0.62 for
  5 words/min (8T = 1.92 s) in the 5 s window; it lowers long-T scores in short windows relative to
  short-T ones.
- **T_P.** At each recomputation the windows are estimated shortest first;
  T_P is the estimate of the shortest window whose score is ≥ 0.03, the
  confidence is that score, and the window (s, N / r_P) is reported with
  it. If no window is confident, T_P is none and
  the confidence is max(0, every window's score). T_P never feeds back into
  its own estimate (spec 4.4).

Removed (2026-10-07): one window per row following the selected branch's
eligible fitted dit, N_w · T̂, which fed back from selection to T_P (Plan
B, B4a-C; Plan B record, sections 6.6, 6.6.1 and 9.5).

**Provenance.** The method (the comb on Π = 2T): owner (E1; stage-1
record, section 3.2). The windows for every candidate: stage 1's 2, 5
and 10 s, a placeholder (E2; stage-1 record, section 3.3), class (2)
seconds, a latency after a change (the owner's decision of 2026-10-06,
after B4a's windows in dits raised the paired CER and the aliases near
3 T₀; stage-2 spec, decision record section 6; Plan B record, sections 6
and 10); the 2 s window dropped by the owner on 2026-10-07 (decision
record section 7), leaving 5 and 10 s.

**Why the 2 s window was dropped** (measured on the development set's
pilot, speed cell 8–10 words/min, by tracing the decoder; development-set
results record, section 6). A window W scores only T ≤ W/18.3, 109 ms at
2 s, so for a station slower than about 10 words/min the 2 s window's best
candidate within reach is an alias, most often near T₀/3, scoring 0.035 to
0.052 (median 0.041), just above the 0.03 threshold. The rule "the
shortest confident window gives T_P" then let it replace the 5 s window's
correct estimate (score 0.2 to 0.36) in about one update in five, and
while it stood the T_P prior (σ_P = 0.1 in ln T) pulled the fits to
T ≈ 0.51 T₀: ½ (ln 3 / 0.1)² = 60 nats at T = T₀ against 9 nats at
T = 0.51 T₀ (derived), more than the likelihood the fit loses (measured
outcome). An element space then read as a character gap ("S" as "EEE").
Between 10 and 11 words/min the 2 s window's top candidate within reach
(108 ms, 0.91 to 0.97 T₀) still won and did little harm. The 5 and 10 s
windows reach every candidate, so the failure cannot arise from the reach;
an alias of the 5 s window can still win when it is the shortest
confident one. The
confidence threshold 0.03: a placeholder (E1, set with the fixed windows;
re-measured with the windows in dits by Plan B's B4a and kept, Plan B
record, section 6.4). The 4 teeth
and their half-width 0.075 Π: a placeholder (E3; stage-1 record, section
3.4), not measured for the comb on 2T. The update interval 0.25 s and the
averaged rate 750 samples/s: heuristic. Π = 2T, the reach caps and the
taper's size: derived. The reach rule and the biased estimate: heuristic
(the unbiased estimate is noisier at long lags). The 1% grid step: the
duration fit's (a placeholder kept by E5). The 10⁻¹² · N variance floor and the 16-sample
minimum: numerical choices.

**Limitations.** A window scores only once full, so at a stream's start
there is no T_P for the first 5 s (2 s with stage 1's windows), and after
a speed change the 5 s window is the quickest to follow it (derived); the
fits meanwhile run without the prior or under the previous T_P. The rule
still takes the shortest confident window regardless of a longer window's
higher score. The prototype's strict expected
failure (Farnsworth 18/10 words/min, where the comb locks near the gap
timebase) holds in the port.

### Text model and branch selection

`decode_pattern`, `TextModel`, `BranchView`, `Selector` (`selection.cpp`;
the prototype's `text.py` and `select.py`). Every branch decodes its own text; selection chooses the
branch whose text is published (spec 4.6).

**Derivations.**

- **Characters.** A character's dot/dash pattern becomes its symbol by the
  code table of `kz4ap::morse` (identical to `kz4ap_synth.morse`): eight or
  more dits read "<HH>", a pattern with no code "*".
- **Text model.** VE3NEA's CW character frequencies (`kz4ap_synth.messages`,
  MIT; 41 symbols, weights summing to 2688): ln(w / 2688) for a symbol in
  their table (E: ln(321/2688) = −2.125 nats); a valid code missing from it
  (prosigns other than <BT>, rarer punctuation) gets their rarest
  character's, ln(8/2688) = −5.817 nats; "*" and anything else
  ln(10⁻⁶) = −13.816 nats. A branch's text score is the mean over its
  characters, nats per character, word spaces left out (none without
  characters). The window is applied by the channel decoder when it builds
  the views; the module scores the characters it is given, newest first,
  as the prototype sums them (the mean uses Python's compensated float
  sum, as the prototype's `sum` does).
- **Eligibility.** ln 1.1 = 0.0953 (one ladder step); also T_k > 0 s.
- **Best branch.** A branch with no text yet is not read as infinitely
  unlikely: the text step is then skipped. A fallback pick by T_P: the
  branch whose length is nearest 0.8 T_P in ln L (the first on a tie), only
  when T_P is confident.
- **Switching.** A run of one kind (eligible or fallback) does not complete
  a run of the other. One update may stand for several instants (the
  caller counts them); an update with no instant changes nothing, not even
  the eligibility times. For each branch the stream time (s) at which its
  current eligible run began is kept (none while it is not eligible); the
  channel decoder uses it to decide how far back a switch replaces
  published text.

**Provenance.** M = 4 a placeholder kept by E6 (stage-1 record, section
3.11); ε_Q = 0.05 nats per element and the text window of 10 characters
placeholders kept by E8 (section 3.12); the eligibility tolerance ln 1.1,
the minimum fit weight of 8 elements, the text tie of 0.1 nats per
character, the text separation of 1.0 nats per character and the
log-probabilities given to codes missing from the table and to "*"
heuristic; the character probabilities derived from VE3NEA's table.

### Channel decoder

`Output`, `Branch`, `ChannelDecoder.run` as the streaming `BankChannel`. It
decodes one station's baseband stream u (station at 0 Hz, FS, r samples/s).

**Derivations.**

- **Blocks.** B = max(1, round(block_s · r)) samples (43 at
  2000 samples/s, 21.5 ms). Input may arrive in pieces of any length
  (`push`): a block is processed as soon as its last sample has arrived,
  and the remainder waits; at the end (`finish`) the remainder is
  processed as one shorter block, as the prototype's last block, and the
  result does not depend on how the stream was split. As each sample
  arrives, every branch's |v_k|² is computed from the running cumulative
  sum and stored rounded to float32, as a 4-byte float.
- **Marks, spaces and characters.** A mark is key-down to key-up, a space
  key-up to key-down, each with the timing variance σ_t² of the branch at
  its amplitude a_k. A duration > 0 s enters the branch's fit unless it was
  keyed by the unknown-amplitude test (provisional: lengthened by up to
  L_k). Nothing is classified while the branch has no fit. A word gap adds
  a word space " " at the character's end time.
- **New over.** The branch keeps its fit as the previous over's if it has
  observations and none is kept yet; its amplitude becomes unknown for the
  keyer's unknown-amplitude test from the next block. T_new without a fit:
  T_g = 1.2 s / 5 = 240 ms, so T_new = 2.88 s; at 25 words/min,
  T_g = 48 ms, T_new = 0.576 s.
- **The stretch and the time-out's count.** The stretch a re-key keys
  again starts where the amplitude became unknown (≤ 20 s back), and the
  time-out counts from there (stage 1's rule). A new over started while
  the amplitude is still unknown moves neither.
- Removed (2026-10-07): the count started at the branch's first
  provisional mark, the stretch's lead 7 · d_k before it, and a cleared
  time-out moving the stretch (Plan B, B4d; Plan B record, section 10; the
  re-key trace behind it: `docs/research/
  2026-10-05-periodicity-windows-and-rekey-analysis.md` §3.2).
- **Re-key.** The stretch is keyed again at each candidate amplitude: the
  seed s² and, if there is one, the previous over's s² (FS²). For each,
  the stretch's marks and spaces go into a fresh fit and into a copy of
  the previous over's fit continued; the fresh fit is taken only if it
  wins (below), else the continued one decodes and the fresh one stays its
  rival. The candidate whose taken fit has the best mean log-likelihood
  per element (nats; the first on a tie) wins: its fit and amplitude are
  kept, the stretch's characters are decoded again with it, and the keyer
  switches to the full LLR at that amplitude. The re-keyed characters
  replace the published ones from the stretch's start if the branch is the
  selected one.
- **Wait.** The re-key comes once the over has a mark and W ≥ W_min =
  0.8 s of keyed time (1200 samples at 1500 samples/s).
- Removed (2026-10-07): the wait counted in provisional marks, 8 with a
  7 s time-out (Plan B, B4e; Plan B record, section 11), and its two guards
  on the counted marks (B4f; section 12).
- **Time-out.** 2 s for every branch (3000 samples at 1500 samples/s),
  rounded to whole samples, counted as above. When nothing in the
  stretch is keyed, its provisional characters are deleted (a correction
  if the branch is selected), the amplitude stays unknown, and the count
  restarts at once.
- **Fresh fit against the previous.** The penalty ½ · k · ln n nats, k = 4
  (the fitted T, w, q, T_g), n the number of the over's (re-keyed or later)
  marks and spaces: 4.16 nats at n = 8, 4.97 at 12 (BIC, n independent
  observations). After the re-key the rival keeps learning from every later
  mark and space and is tested again at each; the competition ends when the
  rival has seen the fit memory's retained length, ⌈4 · 48⌉ = 192 marks and
  spaces (the previous over's memory then weighs e⁻⁴ = 1.8%).
- **Over starts.** Recorded (s, on the selected branch's time base) once
  its re-key keyed at least one mark and the branch is the selected one; a
  silence followed only by noise records none.
- **Switching.** The new branch's characters replace the published ones
  from the start of its character that contains (or follows) the time at
  which its current eligible run began, on its own time base.
- **Published text and corrections.** New characters of the selected
  branch are appended when they start after the last published one. A
  replacement cuts at c = max(f, t − 20 s) and works on overlap, not on
  start times alone: a published character is kept if it starts before
  t − 20 s or ends before c, the others are replaced; a new character is
  taken only if it starts at or after both c and the end of the last kept
  character (different branches time one character a few ms apart, and
  cutting on start times published one character twice). A correction is
  recorded only if the replaced text differs: (t, the first replaced
  character's start or c, the reach t − that start ≤ 20 s, old text, new
  text, reason), the number of characters kept (`from_index`, the
  prototype's len(kept)) and the first position whose character's text
  changed (`first_changed_index`). The engine's index-based correction
  starts at the smaller of the two: the kept characters are not always a
  prefix of the list.
- **End of stream.** `finish` ends every branch's open character (no word
  space); a stream cut mid-character publishes the elements completed so
  far as a character (C, −·−·, cut during its third element, reads N, −·),
  and no correction refers past the end.
- **Exact zeros.** While the noise estimate has no first estimate (only
  exact zeros so far) a block is not keyed, nothing enters the periodicity
  or the branches, nothing is published, and every branch's clocks (over
  start, start of the unknown amplitude and of the stretch, re-key
  time-out) restart at the
  block's end: the first block with other input finds the channel as a
  stream's first block does (its noise estimate taken from that block's
  non-zero samples only). A stream that starts with 1 s of exact zeros and
  then a station therefore decodes as the station alone: the same text and
  characters, times shifted by 1 s (the block grid moves by 4 samples
  relative to the station, 1500 samples being 46.875 blocks).
- **Memory (derived from the arrays the code allocates, not measured).**
  The channel keeps a window of u and of |v_k|² (FS²) back to the earliest
  sample a later block can read: the re-key's 20 s plus the noise
  estimates' look-back (3 N_max, a segment with its mask's reach, the
  warm-up) and 2 blocks, 31 642 samples (21.1 s) at 1500 samples/s (31 688
  with stage 1's 20 ms guard margin); its storage holds up to 2 s more
  (34 675 samples) and is moved forward when full (a bound chosen for the
  port, not a tuned value). The |v_k|² values are stored as 4-byte floats,
  which is lossless (they are float32-rounded when computed); every read
  converts them to double exactly (Plan B, B1). Per channel at
  1500 samples/s: the |v_k|² window 32 × 34 675 × 4 B = 4.4 MB; the u
  window 34 675 × 16 B = 0.55 MB; the cumulative-sum ring 277 × 16 B =
  4.4 kB; per duration fit its two tables (3636 + 6060) × 8 B = 77.6 kB
  and its retained history (≤ 192 marks and spaces, 24 B each, 4.6 kB),
  82.2 kB. Each branch holds one to three fits (the decoding fit, the
  previous over's, the rival), so the fits take 32 × 82.2 kB = 2.6 MB to
  96 × 82.2 kB = 7.9 MB, and a channel 7.6 MB to 12.9 MB in all, plus small
  per-character and per-record lists. The periodicity estimate (its
  longest window, 10 s) keeps its buffer of averaged p,
  7500 × 8 B = 60 kB, and about 0.6 MB of FFT work arrays during a
  recomputation; so a channel 8.3 MB to 13.6 MB in all. The noise estimate keeps its own last 480 |v_k|² of non-zero
  input per three-tap branch for the warm-up and the recovery: 1 × 480 ×
  8 B = 3.8 kB with the default "spectrum" method (branch 1 only), 32 ×
  480 × 8 B = 123 kB with "branch"; the window's look-back still counts the
  warm-up, which the estimate no longer reads from the window (kept: a
  bound, and the stated sizes stay). The fit's grid constants (ln μ, 1/μ²,
  a validity flag per class and grid point: 432.7 kB with the defaults) are
  immutable and held once per process per configuration: every fit built
  from a configuration with the same values of the fields they read
  (`min_wpm`, `max_wpm`, `t_grid_step`, the q, w and T_g grids,
  `outlier_prior`, `outlier_range_s`, `sigma_ln_mark`, `sigma_ln_space`,
  `fit_memory`, `prior_sigma_ln`, `refine_iterations`; compared bit for
  bit) shares one copy, which is freed when no fit uses it. Sample indices
  are 64-bit throughout (the noise estimates included: tested with indices
  past 2³¹, as after 16.6 days at 1500 samples/s).

**Provenance.** block_s heuristic (the engine's channel block); T_new's
0.5 s and 12 T_g placeholders kept by E7 (stage-1 record, section 3.10);
the re-key wait 0.8 s measured (E9b) and time-out 2 s heuristic
(stage 1's; the default again since B4g, owner, 2026-10-06, option a′);
the fresh fit's 8 marks and spaces a placeholder (heuristic); the ½ k ln n
penalty's form derived (BIC, n independent observations), its use with k
counting only the fresh fit's parameters heuristic; the end of the
competition at 4 N_mem derived from the memory's weight; the 20 s
correction reach an owner decision; the overlap cut and the choice of the
re-key's candidate amplitudes heuristic; the window kept in memory a bound
of the port, not a parameter. Memory and CPU measurements (B1, B4a, the
cost of each step): Plan B record, sections 2, 3.4, 4.4, 6.3 and 9.6.

**Limitations.** The measured memory per channel after B1 lies 1.7 MB above
the derived upper end; the cause is conjectured, not traced (Plan B record,
section 9.6). With stage 1's clocks the time-out counts,
and the re-keyed stretch reaches back, from where the amplitude became
unknown, so the re-key can key the noise before a weak station (the loss
stated under "Keying time constants" above).

### The bank decoder behind the engine

`BankDecoder`, one `BankChannel` per channel, selected by `FrontEnd::Bank`
(a code identifier; `kz4ap-bench --decoder bank`).

**Derivations.**

- **Channels.** The engine opens and closes channels exactly as on the
  Matched path: the detector with distance attribution (each track follows
  its own peak within D_ch = 47 Hz), the channelizer's ±150 Hz channels at
  r = 1500 samples/s. Before every channel block (32 samples, 21.33 ms) the
  engine gives the decoder its anchor Δ = f_det − f_c, Hz (the channel's
  center is its FFT bin's center). In oracle mode f_det is the label's
  frequency, fixed for the whole recording: the label's drift is not
  followed.
- **Anchor mixing (order of operations).** Each block y (channelizer
  output, FS, single precision, widened to double) is mixed by the anchor
  in force for it; S[n] = Σ_{m ≤ n} Δ[m] (Hz, summed in order from the
  channel's first sample, in double precision), so φ[0] = 0 and the phase
  advances 2π Δ / r per sample, continuous across blocks and across anchor
  changes. This is the prototype's `streams.anchored_baseband` with the
  same order of operations (the cumulative sum, minus the sample's own Δ,
  times 2π, divided by r; cos(−φ) and sin(−φ); the complex product written
  out as numpy computes it), so the engine saw the same u as the prototype
  run on recorded detector channels, up to libm's last-bit rounding of cos
  and sin.
- **The residual through a branch.** The bank has no frequency tracker: the
  residual (the station's frequency minus f_det) stays in u, where the
  branch boxcars attenuate it by |H(f)|². For a boxcar of 58 samples
  (38.7 ms, 0.8 dit at 25 words/min; the ladder's neighbors are 36.4 and
  40.1 ms) that is −0.54 dB relative to 0 Hz at a 5 Hz residual, −2.25 dB
  at 10 Hz, −3.33 dB at 12 Hz and −11.4 dB at 20 Hz, with the first null at
  r / N = 25.9 Hz (from the formula; the decoding effect is not measured
  here). With the label's drift not followed in oracle mode, the residual
  grows by 1 or 2 Hz per second of the signal at 1 or 2 Hz/s and passes the
  25.9 Hz null of a 25 words/min branch after 25.9 s or 12.9 s.
- **Blocks.** The decoder pushes a call's samples to the bank one bank
  block at a time (the engine's 32-sample channel blocks are normally one
  bank block each; a call with more samples is cut at the bank's block
  boundaries). A bank block's last step publishes the selected branch's new
  characters, so after each block the characters it appended are the last
  ones of the bank's list (`Output::appended()` counts them).
- **Events.** Each call returns a `DecodeUpdate` (and the engine a
  `DecodedTextEvent`, published when it has characters or corrections):
  `chars`, the characters appended since the last call, in order; and
  `corrections`, one `TextCorrection` per correction the bank recorded
  since then, in order: `from_index` (the smaller of the number of the
  channel's characters the bank kept and the first position whose
  character's text the correction changed, clipped to the list's current
  length), `chars` (the bank's characters from `from_index` on, as they
  stand at the end of the call, kept ones included), `t_s` (when it was
  made, s), `reason` ("switch", "rekey" or "timeout") and `reach_s` (the
  bank's reach: `t_s` minus the start of the first replaced character, s,
  at most 20 s). A "resync" correction is the exception: its `t_s` is the
  end of the call's processed blocks, and its `reach_s` is `t_s` minus the
  start of the first character at which the consumer's list differs from
  the bank's (0 when only the list's length differs). That reach is not
  bounded by the 20 s correction reach: the character can be a kept one
  that a same-text replacement moved, and a kept character is one that
  starts more than 20 s before the replacement or ends before its cut, so
  nothing in the code bounds how far back it starts. All times are stream
  times: the bank's times (counted from the channel's first sample, the
  branch's group delay removed) plus the first block's start time, s. The
  event's frequency is the anchor (center plus Δ: the detector's
  frequency, or the label in oracle mode). The bank publishes no speed or
  confidence (both 0 in its events) and no per-character probability (1).
  Envelope's and Matched's updates always carry no corrections.
- **The consumer's rule, and its proof.** A consumer keeps one character
  list per channel: it appends an event's `chars`, then applies its
  corrections in order, each keeping the first min(`from_index`, length)
  characters and appending its `chars`. The list's text then equals the
  bank's after every call. The bank's list changes only by appends and by
  replacements, and a replacement that changes the list's text either
  records a correction or, when the replaced and the new text are equal but
  overlapping characters change places, does not. *Changes with a
  correction:* let g be the smallest `from_index` of the call's
  corrections; no character's text below g changed during the call
  (`from_index` is never past the first position whose text changed), and
  any position between the consumer's previous length and g was filled by
  an append, in order, so after the appends the consumer's first g
  characters are the bank's; the correction at g replaces everything after
  them by the bank's tail, the ones before it only touched positions at or
  after their own index (≥ g), and the ones after it (index ≥ g) put back
  the bank's tail again. *Changes without a correction:* the `BankDecoder`
  applies every update to a copy of the consumer's list exactly as the
  rule above does, and at the end of the call compares it with the bank's
  list from the lowest position that any of the call's text changes
  touched (`Output::replace_from` records every change of the list's text
  in `text_changes()`, with a correction or without one); if they differ
  there or later (or in length), it sends a "resync" correction from the
  first differing position with the bank's characters from there on, after
  which the copy, and so the consumer's list, is the bank's. Below that
  position no replacement of the call changed a text, so the argument of
  the first case holds there. The *final text* is that list's text, every
  correction applied; the *immediate text* is every appended character in
  order, corrections ignored (what a reader would have seen live). A
  replacement whose text is unchanged is not a correction (the prototype
  records none) but can re-time characters; the consumer keeps the times
  first published, so its texts are exact and its character times can
  differ from the bank's final ones by that re-timing (up to 5.0 ms on the
  speed-turnover golden stream, measured).
- **Why `from_index` is a minimum.** `Output::replace_from` keeps every
  character that starts more than 20 s before the correction or ends before
  the cut, and the prototype's `from_index` is the number kept. When two
  characters overlap in time (copies of one character timed a few ms apart
  by two branches), a kept one can follow a replaced one in the list, so
  the kept characters are not a prefix, and a consumer keeping the first
  `from_index` would keep the replaced character and drop the kept one.
  Hence the event's `from_index` = min(`from_index`,
  `first_changed_index`), its `chars` the bank's characters from there on,
  kept ones included, and the resync check. (The defect this fixed, found
  by the first full-suite run: Plan A record, sections 4.4 and 6.2.)

**Provenance.** The anchor mixing is the prototype's (`anchored_baseband`,
derived: the detector's frequency is where option 1 says the station is);
the oracle anchor without drift is Plan A's choice, not tuned. The event
format, the consumer's rule and the immediate text are this port's
interface choices (owner decision D1 for `--decoder`); probability 1,
speed 0 and confidence 0 are placeholders for values the bank does not
produce. A resync is measured never to occur on the suite (0 of 31 205
corrections; Plan A record, section 4.5). Cost through the engine and the
bank against Matched and Envelope: Plan A record, sections 3, 4 and 6.5;
the current cost after Plan B: Plan B record. Bench outputs for the bank:
A.11, "Bank corrections in the bench".

**Limitations.** No frequency tracker: in oracle mode the label's drift is
not followed, so the suite marks a bank row of an oracle recording "not
meaningful (oracle anchor)" when some label's sound gets more than 12 Hz
from its labeled frequency (for the bank a heuristic limit: a 58-sample
branch, 0.8 dit at 25 words/min, is −3.33 dB relative to 0 Hz at 12 Hz).

## A.8d The story model and the viterbi decoder

### Exact form

The viterbi decoder of section 8d as the code implements it (`engine/src/viterbi_decoder.cpp`, `engine/src/viterbi/`,
`engine/src/engine.cpp`). The headers (`engine/include/kz4ap/viterbi_decoder.hpp` and `engine/include/kz4ap/viterbi/`:
`config.hpp`, `front_filter.hpp`, `mark_template.hpp`, `observation.hpp`, `systematic.hpp`, `amplitude.hpp`,
`long_run.hpp`, `newborn.hpp`, `fist.hpp`, `morse_tree.hpp`, `symbol_prior.hpp`, `search.hpp`, `hiss.hpp`) keep the full
design records, with each measurement at its source and the test that holds it. The first prototype, which summed
2 ms pieces into coherent blocks with a common C² in its systematic term and a flat prior read from tables
(`docs/plans/2026-10-20-new-decoder-prototype-1.md`), is gone from the code; this document described it until commit
d78d45f. The older plans and design notes stay as history; where they and this section differ, this section describes
the code.

**In the engine** (`FrontEnd::Viterbi`). At construction the engine builds:
- one `HissEstimator` for the span (`EngineConfig::viterbi`'s `hiss_*` fields), which reads every spectrum frame before
  the frame is published, in oracle mode too, where the detector does not run;
- one set of shared parts (`make_viterbi_shared`, `ViterbiShared`), all from the channelizer's own taps: the front
  filter's taps, its output noise (σ_y²/N₀, ρ_m, w), the template's tables, the default Ω̄ table and the newborn's
  tables;
- per channel (`open_channel`), a `ViterbiDecoder` with `EngineConfig::viterbi`, or, for oracle channel i when
  `EngineConfig::viterbi_genie` is not empty, `with_genie(viterbi, viterbi_genie[i])` (the true fading spread and fist;
  the carrier is no genie value), and a `ChannelFollower` (A.7, "Following the detector").

Before every channel block (32 samples) the engine shifts the block to the detector's frequency and re-bins the channel
from the next block on (A.7), calls `set_noise_density_fs2_per_hz(N₀)`, N₀ being the hiss estimator's density at the bin
c the block was cut at (the frame's bin c + N/2), then `process(block, t₀)`, t₀ = (the block's first sample index) / r.
It sets no anchor, and the decoder reports no frequency (the track's is f_det).

**In the decoder.** The decoder reads its channel as received: no frequency tracker, no oscillator (owner, 2026-10-23,
plan D17). `EnvelopeSampler` keeps the filter's history across blocks. Each envelope sample k (channel sample of absolute
index 4k, t_k = 4k/r, one expression, never a running sum) goes to `Search::step(e_k, t_k, N₀)` if N₀ > 0, and is
skipped otherwise. So if N₀ falls to 0 and returns mid-stream the search sees the stream spliced (tested,
`ViterbiDecoder.ANoiseDensityOfZeroMidStreamSplicesTheStream`). The engine holds N₀ through frames of exact zeros (the
hiss estimator, below). A block must start within half a sample of where the previous one ended; the output does not
depend on how the stream is split into blocks. `process` returns nothing; `flush` returns the best story's whole text
once, each character's probability 1, speed and confidence 0 (placeholders). The decoder builds the evidence's tables and
the fist's table when it is made, so that no block stalls on them. The channel rate must make Δ a whole number of channel
samples: 4 at r = 1 500 samples/s; the shared parts refuse it otherwise, as at 44.1 and 88.2 kHz (r = 1 378.125 samples/s).

**The hiss estimator** (N the FFT size, frames every N/2 samples, Δf = fs/N):
1. reading to power: p = 10^(P/10) FS² per bin; a reading P ≤ −199.99 dBFS is an exact zero, p = 0;
2. a frame with p = 0 in every bin is not counted; the n-th counted frame moves every bin's average by a_n = max(α, 1/n),
   α = 1 − e^(−(N/2)/(fs·τ)), τ = 1 s (α = 0.021107 at the engine's hop of 21.33 ms: a plain mean through n = 47);
3. of the bins within W = ⌊2 000 Hz / Δf⌋ = 85 of the center (clipped at the span's edges), the one of rank
   ⌈0.25 × their count⌉ from the smallest: the 43rd of 171;
4. the bias: A_n = (1 − a_n)²A_(n−1) + a_n², C_n = (1 − a_n)²C_(n−1) + (1 − a_n)a_n a_(n−1), v_n = A_n + 2C_n/36,
   k = 1/v_n, β = Q(k, 0.25)/k, Q the Gamma distribution's quantile (shape k, scale 1);
5. N₀ = (the selected average / β) / (1.5 Δf); 0 before a frame is counted and where the selected average is 0.

**The front filter** (`front_filter_taps`; `front_filter_taps_any_width` is the same taps at any T, for segmental's scales, without the check that viterbi's fixed constants need: at 1 500 samples/s, 25 taps). p(t) = c(t)(1 − c(t − T)), c(x) = ½ − ½cos(π clip(x/E, 0, 1)), T = 12 ms,
E = 2.5 ms / 0.590334 = 4.2349 ms (0.590334 = (π − 2 acos 0.8)/π, a raised cosine's 10–90% time over its length);
h[j] = p(t_c + j/r) / Σp, j = −12 … 12, t_c = (T + E)/2 = 8.12 ms. y[n] = Σ_(i=0…24) h[i−12] x[n−i], read at every channel
sample whose absolute index is a multiple of 4; e_k = |y|. Zero history before the first sample.

**The output noise** (`output_noise`). R_c[d] = N₀ fs Σ_n g[n] g[n + dD], R_y[l] = Σ_a Σ_b h[a]h[b] R_c[|l + a − b|],
σ_y² = R_y[0], ρ_m = R_y[4m]/R_y[0], m = 0 … 6. On the default chain σ_y²/N₀ = 74.50 Hz, ρ₁…₆ = 0.8776, 0.6256, 0.3666,
0.1380, 0.0138, −0.0052, w_strong = 1/(1 + 2Σρ_m) = 0.1987; the correlation beyond lag 6 is taken as 0.

**The template** (`make_template_tables`). S(τ), the response of both filters to a raised-cosine key-down of 10–90% rise
2.5 ms; s_j the mean of S(jΔ + u) over the offset u from the keyed edge to the claimed sample, on the input-rate grid of
[0, Δ); j = 0 at the first sample at or after the keyed edge. s_0 … s_11 = 0.00000, 0.00001, 0.00016, −0.00064, −0.00080
(the channel filter's precursor), 0.0505, 0.2126, 0.4334, 0.6590, 0.8661, 0.9825, 1.0023; within 10⁻⁴ of 1 after, exactly
1 from j = 16. Half amplitude 20.78 ms after key-down. v_j = mean over rise times r and u of (S_r(jΔ + u) − s_j)², 79 rise
times uniform on 0.8–4.7 ms, each aligned at its half-amplitude point; c[a][b] = mean over r of (m(a, r) − s_a)(m(b, r) −
s_b), m(j, r) the mean over u of S_r(jΔ + u). A story's template is the superposition of its edges, s = (key down before
them) + Σ_e σ_e s_(age_e), σ_e = ±1, over its claimed edges of the last 16 samples (`EdgeHistory`), and v = Σ_e v_(age_e) +
2Σ_(e<e′) σ_e σ_e′ c[age_e][age_e′]. It assumes the carrier's phase continuous across a key-up, which matters only for a
gap shorter than the response, above about 67 WPM.

**The score** (`story_evidence`, `sample_evidence`). V = σ_y² + (μ′² + P′)(f²s² + v), fixed before the sample and never
divided by w, f = `systematic_floor` = 0.02. score = ln ∫₀^∞ exp(wΛ(a)) N(a; μ′, P′) da − ln Φ(μ′/√P′), the prior truncated
to a ≥ 0, Λ against the reference p₀(e | σ_y²) shared by every story: score = [the integral with Λ₀ = −b² + ln I₀(2bz′), b =
|s|a/√V, z′ = e/√V] + w[e²/σ_y² − e²/V − ln(V/σ_y²)] (derived). The integral: adaptive Gauss–Hermite of order 5 about the
integrand's mode (Newton's method from the previous sample's mode, bisection as a safeguard), nodes of the Gaussian
truncated at 0 where b̂ < 8.5σ̂, and exact tables J_w(y, κ′) where the prior is broad (y ≤ 4, κ′ ≤ 2; 5 nodes of w). s = 0
scores exactly 0. ln I₀ by Abramowitz and Stegun 9.8.1 and 9.8.2, in the log.

**The amplitude** (`predict_amplitude_at_level`, `FadingTables`). From (μ, P, t_m), lag ℓ = k − t_m samples: ρ =
exp(−π²f_D²(ℓΔ)²/2); ρ_a = (π/4)(₂F₁(−½, −½; 1; ρ²) − 1)/(1 − π/4); ā = 0.886√Ω̄; μ′ = ρ_a μ + (1 − ρ_a)ā; P′ = ρ_a²P +
½(1 − ρ²)Ω̄, the second term times m = 1 + (M − 1)x/(1 + x), x = Ω̄/(X₀σ_y²), at ℓ = 1 only. f_D = `genie_fading_spread_hz`
where set, else `fading_spread_hz` = 2 Hz. The posterior's mean and variance become (μ, P), t_m = k, and its mode Newton's
next start, only where |s| ≥ `amplitude_update_min_template` = 0.01; below it the sample is scored and the lag runs on.

**The long-run power** (`LongRun`, `OmegaBarTable`). Ω̂ = Σs_k²(e_k² − σ_y²)/Σs_k⁴ over the samples with s ≠ 0 since the
sums restarted (compensated sums). ν = (ΣW_i)²/Σ_iΣ_j W_iW_j e^(−π²f_D²(t_i−t_j)²), W_i = Σs⁴ over bin i of 16 samples
(42.67 ms) on the channel's common grid, cross terms over the 10 bins before (426.7 ms). Ω̄ = the mean of the inverse gamma
of shape ν and scale νΩ̂₊, truncated to −15 … +85 dB S₅₀₀, read from a compiled table (97 × 534 nodes, 0.42 MB, within
0.055% of the closed form on its test points; other bounds load a generated table).

**The newborn** (`NewbornIntegral`). A newborn from silence holds log beliefs F_i on 128 points even in u = ln a over its
prior, flat from −15 to +85 dB S₅₀₀ (bounds in FS fixed from N₀ at its birth), h = 0.0906 nepers; its score at k is ln Z_k −
ln Z_(k−1), Z the trapezoid sum. Each scored sample adds w l(a_i) with V(a_i) = σ_y² + a_i²(f²s² + v), by table reads
(softplus, G(ln x) = ln I₀(x) − x + ½ ln x). The live range [lo, hi] only shrinks: an end point more than 160 nats below the
largest is dropped. Every 8 scored samples (21.33 ms) a three-point diffusion step of ε = 8 × ½(1 − ρ(Δ)²)/(2h²) = 0.0684
at 2 Hz, in ⌈ε/¼⌉ substeps, reflecting at the grid's ends. It hands over to N(μ, P), μ = e^(û + σ_u²/2), P =
μ²(e^(σ_u²) − 1), when σ_u < 0.1 nepers or at the 15th sample after its first mark's claimed key-up. A rescue is no newborn
of this kind: it opens the speed only, and keeps its parent's edges, amplitude and long-run sums.

**Timing** (`Fist`). Speed s: dot T_s = 12.0 ms × 1.1^s, s = 0 … 31; standard spacing. A kind's length is D = shift + M·e^(σN)
samples, N standard normal, M = median_dots × T_s / Δ, shift 0 at the defaults; rounded to the nearest sample, at least
one: P(1) = F(3/2), P(τ) = F(τ + ½) − F(τ − ½), S(1) = 1, S(τ) = 1 − F(τ − ½), F the distribution function of D; in the
log, from a table of ln Φ_c (z from −8 to 40 in steps of 0.001, linear interpolation; direct outside it).

**Text** (`MorseTree`, `on_air_log_prior`). The tree of the 62 patterns of `kz4ap::morse` (26 letters, 10 digits, 14
punctuation marks, 11 prosigns, BK run together); a mark that leaves the tree is not created (eight dots is `<HH>`; nine leave the tree). A
letter costs ln(1/62) at its start and ln p + ln 62 at its end, so ln(1/p) in all, with

  p(symbol) = max(count/2 688, 0.002) / Σ (the same over the tree's 62 symbols) = max(…) / 1.042.

The counts are VE3NEA's (`VE3NEA_CHAR_WEIGHTS`, checked against the generator's copy by `training/tests/test_messages.py`).
The 21 symbols the table lacks, `<AR>`, `<KN>`, `<SK>` among them, stand at the floor: 6.256 nats, 2.129 above flat. The
table's rarest, J and 6, count 8, cost 5.858 nats, untouched by the floor. `symbol_prior_on_air` = false pays the flat 1/62:
ln p + ln 62 is then 0. After a mark at node v: an element gap where v has children (0 nats); where v holds a symbol, a
letter gap (−ln(1 − p_w) = 0.396 nats), a word gap (−ln(p_w(1 − q)) = 1.161 nats) and the over's end (−ln(p_w q) = 4.296
nats, taken at the mark's end as a step to no signal), p_w = 1/3.06, q = 1/24, each with the letter's end. A word space
joins the text at a word gap, and before a new over's first letter when the text is not empty.

**The search,** per sample as it arrives (`search.hpp` has every rule):
1. at the channel's first sample, one story: no signal, score 0, no text;
2. every story takes its template from its edge history after this sample's claim, and, if s ≠ 0, scores the sample by its
   integral or amplitude and adds it to its long-run sums. Every phase scores so: a mark; a gap within 16 samples of its
   key-up; the no-signal story within 16 samples of an over's end (its clock, 1 … 17, keeps stories with different key-ups
   apart until their templates agree). A mark also ends as a dot and a dash where the tree continues, each a gap at the
   child node, and, where the child holds a symbol, an over's end into no signal; a gap also ends as each kind its node
   allows, each a mark at the next sample (a letter or word gap pays the letter's end, the next letter's start and ln(1 − ε)
   for not restarting); no signal pays ln(1 − P), P = 0.05 s⁻¹ × Δ = 1.333 × 10⁻⁴. Each successor claims its edge at the next
   sample;
3. births: from the continuing no-signal story, a newborn at ln P + ln(1/62) (−8.923 − 4.127 nats) with a new integral and
   empty sums; where a letter starts, one rescue from the best letter-starting successor, created or not, at ln ε (−6.908
   nats) instead of ln(1 − ε), its text and level kept, its speed open. A newborn's first mark keeps the best over the
   speeds and labels of ln(1/32) + ln S and ends into every speed and label;
4. successors created at one sample merge on the key, the better kept, of equal scores the earlier created. The key is the
   state (activity, key, τ, speed or open, node) plus the claimed edges of the last `merge_edge_history_samples` = 12
   samples, 0 merging on the state alone. A rescue and a newborn from silence each have their own key (`kRescueKeyBit`), so
   two live stories may share a state. At most one quiet no-signal story;
5. those more than 40 nats behind the best are dropped, then all but the best 1 700 (ties: the key, then creation order); a
   successor already beyond the beam is not created, except a birth (exact: the beam would drop it);
6. scores are held relative to the best.

**Variants that are not the default** (library code, no default path runs them): Bell's decay (`predict_amplitude_bell`), the
noise in Ω̄'s likelihood (`NoiseVarianceSums`, `OmegaBarVariantTable`); `--genie fist|fading` gives an oracle channel the
truth; `symbol_prior_on_air` off.

### The hiss estimator (viterbi and segmental)

**Derivations.**
- **Its average** is the detector's (section 6), with α = 1 − e^(−hop/τ) per frame.
- **The bias.** A bin of the Hann-windowed transform of white noise is a complex Gaussian, so its frame power is
  exponential. The periodic Hann window at a hop of N/2 gives successive frames' amplitudes the correlation
  Σw[m]w[m + N/2]/Σw² = (N/16)/(3N/8) = 1/6, and their powers 1/36; frames two hops apart share no samples. The average's
  relative variance is Σw_i² + 2·(1/36)·Σw_i w_(i+1) (the recursion above). Taking the average as Gamma distributed with
  that variance (an approximation, ours), the 25th percentile reads low by β: ln(4/3) = 0.2877 after one frame (an
  exponential), 0.7667 after 10, 0.8953 after 47, 0.92658 in steady state (k = 88.92). Checked by simulation on real
  analyzer frames (20 000 frames of white noise, every disjoint window of 171 bins): the 43rd smallest over the mean bin
  exceeds β by +0.96% after 1 frame, +0.23% after 5, +0.03% after 10, −0.06% after 47 and −0.07% in steady state
  (measured; `Hiss.BiasMatchesSimulation`); at one frame the order statistic of 171 bins sits +0.34% above the population
  quantile and the neighboring bins' correlation (4/9 in power) adds about +0.6%.
- **Per hertz.** One bin of the Hann window has the equivalent noise bandwidth N·Σw²/(Σw)² = 1.5 bins = 35.16 Hz at the
  engine's bins (section 4).
- **A band** (`HissEstimator::set_band`, A.1): the percentile's neighborhood is also clipped to the band's bins; a channel
  whose neighborhood lies wholly outside it reads the band's bins (`RecordingReaderAudio.TheHissInThePassbandIsTheReceiversNoise`).
  Receiver audio (rx-audio-2) no longer relies on this but on the profile below: a CW filter narrower than half the band
  leaves the percentile in the near-silence beside it, tens of dB low (`ReceiverProfile.ReadsTheNoiseInsideANarrowFilter`:
  below 10⁻³ of the filter's noise for a 300 Hz filter 70 dB above its surroundings).
- **The receiver profile** (`set_receiver_profile`, `EngineConfig::receiver_audio`; body section 8d), in order, per frame
  that is not all exact zeros, over the band's bins:
  1. Frame n's average a(k) as stage 2 (one-pole, 1 s).
  2. S(k): for n ≤ ⌈1/α⌉ = 48 (the running mean's frames, 1.02 s), S = ξ a, ξ = −ln(1 − q) = 0.10536 at q = 0.10 (derived: an
     exponential's q-quantile over its mean); at n = 48, S = the empirical q-quantile of those 48 frames (the ⌈q n⌉ = 5th
     smallest), so that a steady tone present from the start has S at its power at once. Then, on the frame power p, S ← S e^(η_n q) if p ≥ S, else S e^(−η_n (1 − q)),
     floored at 10⁻³⁰ FS², with η_n = η max(1, (τ/hop)/n), η = hop / (τ ξ e^(−ξ)) = 0.0225 nepers per frame at τ = 10 s
     (derived: the expected step's slope at the quantile is η p(S) S = η ξ e^(−ξ) per neper of error for an exponential, so
     the relaxation time is τ; the 1/n gain is Robbins and Monro's (1951) decreasing step, standard for stochastic
     approximation of a quantile, as in quantile-based noise estimation, Stahl, Fischer and Bippus, ICASSP 2000). In steady
     state on noise the jitter of ln S is about √(η q (1 − q) / (2 ξ e^(−ξ))) = 0.10 nepers (0.45 dB; derived, linearized).
     The step falls fast (η(1 − q) a frame below S) and rises slowly (η q), so a keyed station's bin, key-up at least 10%
     of its frames, keeps the noise of its key-ups, high by its key-down share: with key-up frames a share f, S is
     −ln(1 − q/f) times the noise's mean, 0.223 at f = 0.5 (derived; tested).
     *Shape and scale.* What the profile learns is the receiver's filter, its *shape*; a change of *scale* (AF or RF gain, an
     attenuator, an AGC) moves the whole filter's noise at once, which L follows by itself (stage 5's ratio) and the own floor
     with it (it is scaled by ρ = ξ L/S̃ when the noise is below the profile, A.1 step 6b). Three cases are told apart:
     - *1b, silence* (the receiver muted, transmitting, off, a cable out): a frame whose band power is **10 dB** (`silence_db`)
       under the profile's noise (Σ S_n/ξ) and in which no bin stands **10 dB** (`silence_contrast_db`) over the card's floor
       (the band's lowest noise, the 10th percentile of S_n/ξ over the band): the whole band near the card's floor, in the filter
       and out alike. Everything holds then, and through the frames within **0.5 s** (`bridge_s`) after such a frame: a sidetone
       keyed into the muted audio (semi break-in) holds through its key-downs, bridged by its key-ups (0.5 s is longer than a
       dash at 7.2 WPM), so it is not learned. At most **120 s** (`hold_s`) in all. On the receiver's noise the band's sum is a
       Gamma variate of shape at least the filter's bins, whose chance to fall 10 dB under its mean is about 10⁻⁸ a frame
       (derived), so noise is never silence.
     - *1c, a station's own bins*: a bin keyed with a key-up share f has its 10% quantile at −ln(1 − q/f) times the noise's mean,
       3.3 dB high at f = 0.5 (derived), and the Hann main lobe puts one station in 3–4 bins, so S̃ at a station read its noise
       high, and N₀ and the detector's floor with it. Each bin therefore also tracks S_n, the same quantile (same update, same
       steps) over its key-up frames only, a frame over **50 S_n** being a station's key-down (noise alone exceeds 50 S_n = 5.27 ×
       its mean with chance e^(−5.27) = 0.0051; derived), and h, its share of such frames (step max(hop/τ, 1/n)). Stages 2–5 read
       S_n; a bin with h over **0.15** (30 × noise's chance; a noise bin reaches it only with S_n 4.4 dB low, derived) is left out
       of the neighbors R(k), other than k itself, while 3 or more others remain; the own floor reads S. 50, 0.15, 3: heuristics.
       This was part of the regression on SSB against main (review of `rx-audio-2`): two stations 31 Hz apart read the first's
       L 2.0–3.7 dB high (measured on RX2-s1-c2-ssb-off-r0: −56.6 to −54.8 against the noise's −58.5 dB re 1 FS² per bin; main's
       passband median −59.05, 0.55 dB low). Weak keyed energy under 50 S_n (a partner's keying sidelobes 30–50 Hz off) still
       counts as key-up and lifts S_n there a little; see the limitation in the results note on silent tracks fading.
     - *1d, a shape change* (a new filter, a radio come on): each bin's share of frames under its S, averaged over **1 s**
       (`mismatch_s`), is q on its own noise; under **0.02** or over **0.8** the bin is mismatched. On noise the share's standard
       deviation is √(q(1 − q) α/2) = 0.031 (derived), so 0.02 and 0.8 are 2.6 and 23 deviations away, and over 124 bins a
       few cross 0.02 at any time. The profile therefore starts afresh (the 48-frame start and the 1/n schedule again) only when
       **4** or more bins (`mismatch_bins`) lie in runs of **4** or more adjacent bins mismatched the same way (94 Hz, about the
       narrowest CW filter; heuristic) and that has held for **1 s** (`mismatch_s`) on end (a tone's bins turn tonal, below,
       within 1.6 s of its onset, as fast as its far leakage takes a share under 0.02; heuristic). Two things never count:
       - *a station's bins.* A bin is *tonal* when its power's moments over 1 s give M₂/M₁² under **1.4**: on noise
         (exponential) the ratio is 2, a steady tone 1, a tone keyed down a share h of the frames 1/h, a tone T over noise N
         1 + N²/(T + N)² (derived); 1.4 lies between (heuristic). A bin k is a *station's* when tonal or lifted by a tonal bin
         j's leakage by **0.05** of its noise (S_n/ξ) or more: by M₁(j) |W(d − ½)|²/|W(½)|², d = |k − j|, where
         |W(δ)|² = sin²(πδ)/(π²δ²(1 − δ²)²) is the band spectrum's Hann window's exact power response δ bins off a tone
         (derived), the tone taken half a bin from j toward k (the worst case): 1 beside j, 0.040 at d = 2, 0.14/(d − ½)⁶ for
         large d. A lift of 0.1 N already takes a bin's share under
         0.02 (P(0.1 + E < ξ) ≈ 0.005 for E exponential, derived); 0.05 is a margin of 2 (heuristic). Over a filter 70 dB
         above its surroundings a 20 dB tone's leakage stands over the card's floor 30 bins away (derived), so no fixed
         main-lobe margin does. A station's bin not itself keyed (h ≤ 0.15, lifted in every frame) holds S_n, so its
         leakage is not learned as noise; R(k) leaves out tonal bins and those lifted by **0.25** of their noise or more
         (1 dB; heuristic), k itself too, while 3 or more remain.
       - *pumped frames.* The median over the passband's bins that are not tonal (S_n/ξ over 10 × the card's floor) of
         p/S_n, divided by ln 2/ξ = 6.58 (its value on noise, derived), is the frame's gain; under **¼** (−6 dB re the
         profile; heuristic) the frame is pumped (an AGC pumped by a strong station, the receiver muted in a QSK key-down).
         Within **0.5 s** (`bridge_s`) of a frame that was not, it is learned into neither S nor S_n nor the shares: a scale
         that comes and goes with keying. A drop that lasts (a gain step down, SSB to a CW filter) is learned after 0.5 s.
       Before these rules (second review of `rx-audio-2`) a tune carrier at 20, 40 and 60 dB per bin restarted the profile and
       lifted N₀ by about +8, +25 and +45 dB, a station keyed 90% at 40 dB by +25 dB, AGC pumping and QSK sidetones by +8 to
       +40 dB for 1.2–2.4 s (the reviewer's figures; the test below read +8.1, +26.5, +46.3 and +26.3 dB before the fix, measured). Restarts are
       counted (`profile_restarts`).
     Measured (`ReceiverProfile` tests; a keyed station, a 300 Hz filter 70 dB over its surroundings unless stated): silence of
     20 s and 60 s: N₀ within 1 dB and the floor within 2 dB 1.5 s after the return; semi break-in with a sidetone 40 dB over the
     noise, 15 s and 60 s: within 2 dB 1.5 s after reception resumes; QSK, 20 s: within 2 dB after 4 s; a filter switched SSB
     300–2700 Hz ↔ 100 Hz or 200 Hz, both ways: within 2 dB after 8 s (1.5 s to see it, 1 s to start, the rest the fresh
     quantile's scatter); gain steps of ±20 dB: within 2 dB after 6 s (the detector's 1 s average keeps 100 e^(−6) = +1 dB of a
     20 dB step down; derived); a radio silent for 15 s at the start, then on: within 2 dB after 6 s. The first silence rule
     (the band 10 dB under its noise, held 120 s) froze the profile on a filter change (N₀ about 69 dB low for 20–60 s) and kept
     the own floor 11 dB over the noise for 119 s after a gain step down (review of `rx-audio-2`). Strong signals
     (`StrongSignalsAreNoShapeChange`, the tone half a bin off a bin's center, from 10 s to 25 s): tune carriers at 20, 40
     and 60 dB, a station keyed 90% at 40 dB, AGC pumping 26 dB with 80 ms recovery under a 40 dB station keyed 50% and 90%,
     QSK sidetones at 40 and 60 dB with the receiver muted 70 dB: no restart on seeds 61–70; N₀ at the tone's bin within a
     mean of 1.5 dB and a 95th percentile of 4 dB of the noise where the noise can be seen (the carriers at 20 and 40 dB, the
     dashes, the AGC's key-ups from 0.15 s), and in every case from 1 s after the tone ends. At 60 dB the carrier's leakage
     stands over the noise across the 300 Hz filter (+1.5 dB at its edges, derived) and N₀ reads it; through QSK and the 40 ms
     key-ups of the AGC's dashes N₀'s 64 ms average holds the key-downs. *Limitation:* a QSK sidetone 60 dB over the noise with
     90% dashes restarts nothing, but its leakage fills the 300 Hz filter and N₀ at its bin reads high in the 40 ms key-ups
     (the third review's figures: up to +33 dB, over 6 dB high for 13 s per 60 s of key-up time). Capping a
     keyed bin's level at +6 dB re its key-up noise bounded it (under 8 dB from 3 s on, seeds 61–70) but cost the silence group
     0.104 → 0.121 and RX3 0.111 → 0.135 (0.123 and 0.123 with the cap on N₀ alone; the results note), so it is not used. Values:
     heuristics.
  3. S̃(k): the median of S over k ± 2 bins clipped to the band (an odd count's middle, an even count's upper middle).
  4. R(k): the band's bins within ±⌊500 Hz/Δf⌋ = ±21 bins of k whose S(j) lies in [S̃(k)/10, 10 S̃(k)] (k itself always,
     unless a station's by 1d), keyed bins and 1d's stations left out while 3 or more remain.
  5. L(k) = S̃(k) × (the value of rank ⌈|R|/2⌉ of a(j)/S(j) over R) / β₅₀, β₅₀ = Q(K, 0.5)/K, K the average's Gamma shape of
     stage 4 (β₅₀ → 0.9963 in steady state; derived as β at p = 0.5). The detector's floor: max(L(k), c S(k)), c = 0.5 (A.1, step 6b).
  6. N₀ = L_f(c)/ENBW at the channel's bin c (the band's nearest bin for a channel outside it), L_f as L but with a(j) a
     one-pole average of τ_f = **64 ms** (`level_s`, three hops; step max(α_f, 1/n), α_f = 1 − e^(−hop/τ_f) = 0.283) and its
     own β₅₀ (shape K_f = 5.8 in steady state, β₅₀ ≈ 0.94; derived as stage 4): an AGC lowers the filter's noise with the
     signal inside a key-down and raises it again in the gaps, and N₀ follows within about 64 ms. With N₀ read from the 1 s
     average instead, a station 7 dB S₅₀₀ in a 283 Hz filter behind a fast AGC (compressed about 7 dB) read as if 7 dB weaker:
     its first over 88 s long gave 37 characters, the pane's CER 0.49; with 64 ms, 0.21 (generated set, rx-audio-2, measured).
     64 ms: heuristic (a 15 WPM dot is 80 ms; the median of a 13-bin R over 3-hop averages scatters about ±0.6 dB, derived
     for independent bins).
  Why the ratio: an AGC scales the whole filter's noise at once, and a filter's shape scales each bin by its own constant;
  a(j)/S(j) removes the shape, the median over R(k) the stations' few bins, and S̃(k) carries the level back to k. The
  profile's time quantile is an AGC-depressed noise on a strong station's bins as on their neighbors', so the shape holds
  under AGC (measured below). **Measured** (`ReceiverProfile` tests, synthetic frames): a 300 Hz filter 70 dB above its
  surroundings with a keyed carrier 20 dB over its noise per bin: N₀ at the carrier within 1 dB of the filter's noise after
  12 s, the near-silence beside it within 1 dB of its own; an AGC that halves the filter's noise (−3 dB) is followed within
  1 dB 4 s later. On the generated receiver-audio set and the owner's K3 recording: docs/plans/2026-11-29-rx-audio-2.md.
  **Values:** q = 10%, τ = 10 s, ±2 bins, ±500 Hz, ±10 dB: heuristics (q as stage 2 of the segmental floor; ±500 Hz holds a
  500 Hz CW filter; ±10 dB keeps the filter's skirt out of its top). **Limitations:** a carrier keyed more than 90% of the
  time (a tune-up, a long dash run) lifts its own S over about τ; a station on a filter's steep skirt reads the median of
  a sloped R(k); two stations within ±2 bins of each other in a 200 Hz filter can lift S̃ (N₀ reads high, a weak signal
  read worse, never garbage from a low floor).
- **Exact zeros** are missing data, as the bank treats them (A.8c): a receiver's output always carries noise, so a frame
  of exact zeros is padding or a dead channel. The −200 dBFS of an exact zero follows from the analyzer's 10·log₁₀(power +
  10⁻²⁰).

**Provenance.** τ = 1 s: heuristic (the detector's). ±2 000 Hz and the 25th percentile: placeholders, heuristic (design
notes, topic 3, item 3). The hop: the engine's. The 0.01 dB margin above −200 dBFS: heuristic (it need only exceed the
float rounding of that reading and stay far below any recording's noise per bin, about −130 dBFS for 16-bit samples at
2 048 bins). Accuracy on the generator's noise (σ = 0.02 FS; 8 realizations of 100 channels; `Hiss.MeasuresTheGeneratorsNoise`):
the mean estimate within 0.25% of σ²/fs at every second from 1 to 6 s, at 48 and 192 kHz; the rms deviation 2.0% and
2.1% at 1 s and 1.3% to 1.5% from 2 s on (measured).

**Limitations.**
- **Stations in the neighborhood lift it:** a keyed carrier at +30 dB S₅₀₀ lifts the bins out to about ±280 Hz, and
  four such stations within ±2 kHz, one per kHz, make the estimate read 7.2% high on average over 8 noise realizations
  (4.7% to 11.2%; the plan asked at most 5%; `Hiss.ToleratesNeighbors`, a strict expected failure); one station adds
  0.6% and two 2.5% (measured). It depends on the density of stations, the share of the bins they lift, not on the
  neighborhood's width (owner, 2026-10-20); the rank is the lever, left at its placeholder until real recordings set it.
- A floor that is not flat across the neighborhood reads at its lower quartile, not its mean; a burst of interference
  lifts every bin for about τ.
- It is noisy at first: one estimate's relative standard deviation is 17.7% after 1 frame, 6.7% after 5, 4.6% after 10
  and 2.0% after 47 (scratch measurement on real frames, not in a test).
- The rank r of c bins sits on average at r/(c + 1) of their distribution, the 25% that β assumes only when c leaves 3
  over a multiple of 4, as 171 does (clipped neighborhoods at the span's edges, and 185 bins at 44.1 kHz or 129 at 32 kHz,
  do not): at most 0.19% in steady state for 86 to 171 bins (scratch), not corrected.
- After a run of exact zeros, the first counted frame can straddle the data's start and read part of a window's power;
  the plain mean carries it with weight 1/n, so the estimate reads low for the first fraction of a second.

### Model and amplitude (viterbi decoder)

**Derivations.**
- **Λ** is the log-likelihood ratio of a carrier of known amplitude and unknown phase against noise alone (Proakis and
  Salehi, §4.5-1), with the carrier's systematic variance in V: the full density p(e | a, V) is scored against the reference
  p₀(e | σ_y²) every story shares, not against noise at V (D23). ln I₀ is within 4.8 × 10⁻⁷ nats.
- **w** is the composite likelihood's magnitude adjustment for a statistic linear in the noise: correlated samples at
  ρ_m count as w of a sample each. The limit for a statistic quadratic in the noise, 1/(1 + 2Σρ_m²) = 0.2754, is computed
  and not read; one constant serves every story (D23).
- **The prediction's m.** n predictions at lag 1 add nQ, Q = ½(1 − ρ(Δ)²)Ω̄, where the true variance over n lags grows as
  n²Q (Gaussian correlation near lag 0; derived; 15.4 times too little at n = 16). A fixed multiplier costs at low level on
  steady signals (measured), so m grows with Ω̄/σ_y².
- **The update's threshold.** s₀ … s₄ are at most 8.3 × 10⁻⁴ in size and the fall's tail is as small from j = 11, so such a
  sample carries no information on a; each such update reset the lag t_m.
- **The on-air prior's reach.** A flat 1/62 makes two letters cost ln 62 + 0.396 = 4.52 nats more than one merged symbol,
  so a gap reads as a letter gap only above 2.51 dots (derived), and a fifth of a paddle's letter gaps fall below that
  (measured; `symbol_prior.hpp`).
- **The merge key's edges.** A one-sample shift of an edge has 0.0% of its evidence at an age of 4 samples, 69% at 8 and
  99.8% at 10 (derived): merging on the state alone chooses by the fist's prior before the evidence between two edges exists.
- **The misfit cost:** a length k times its median costs (ln k)²/(2σ²) = (ln k)²/0.18 nats more than a perfect one: 2.7 nats
  at 2×, 6.7 at 3×, 10.7 at 4× (derived).

**Provenance.** The channel rate's Δ, the front filter's dot and edges, the rise range and f_D: owner (2026-10-22 and
2026-10-23, D16 and D17). f = 0.02: placeholder. M = 16, X₀ = 42: heuristics, chosen on one review's slices and possibly
fitted to them; above +30 dB S₅₀₀ no constant is right (`docs/decision-log.md`, 2026-10-30). |s| ≥ 0.01: heuristic. The merge
key's 12 samples: heuristic chosen by measurement (the same log). The speeds (12.0 ms × 1.1^s, 32): owner. Standard spacing
only: owner (2026-10-21, D14). The medians 1, 3, 1, 3 and 7 dots: placeholders (the ITU sending standard's ratios, ITU-R
M.1677-1, not a measurement of senders). σ = 0.3 in ln(length): placeholder. No heavy tail until measured on real keying:
owner (D5). The speed's prior 1/32: owner (flat). p_w = 1/3.06: VE3NEA's mean word length in CW Skimmer's decodes; q = 1/24:
the development set's own count; placeholders until recounted on real traffic. The symbol counts: sourced (VE3NEA). The
floor 0.002: a heuristic in the middle of a flat range (0.001 to 0.004 read callsign text alike; the same log). The over rate
0.05 s⁻¹ and ε = 10⁻³: placeholders. The level's range −15 to +85 dB S₅₀₀: placeholder. The newborn's 128 points: heuristic
with a derived bound and a measured check (D22); 160 nats: heuristic, about twice the deepest revival measured on correctly
timed stories, 67.9 nats; 21.33 ms: heuristic chosen by measurement (D24). Beam 40 nats and ceiling 1 700: placeholders.

**Limitations.**
- **Shared with segmental** (A.8e, "Limitations"): close neighbors, impulses in the hiss, the symbol
  prior's agreement with the generator. Worse here than there: Farnsworth spacing, which viterbi does not model (letter gaps at 3 dots of the story's speed; a letter gap stretched F times costs (ln F)²/0.18 nats of misfit, 24.0 nats at F = 8, derived, and reads as a word gap where that costs less; every letter is right, with a word space after each; `Search.FarnsworthTextIsRight` and `ViterbiDecoder.FarnsworthSpacingAtTheSlowestSpeed` are strict expected failures; `docs/backlog.md`, "Farnsworth spacing in the new decoder"); no neighbor rejection, one filter width only; no text until the channel ends; N₀ is the hiss alone, with no
  channel floor, so it fails at a floor raised around the channel or behind a receiver's passband, as section 8e's stage 2 explains (finding F1 of the
  independent review of commit 5aeb081, not fixed in viterbi); f = 0.02 is too small for flutter and ripple at strong levels, so CER rises with the level
  (review F5, not fixed in viterbi).
- **Amplitude above +30 dB S₅₀₀:** under fading no constant m is right (above); a rate-adaptive variance is the next step
  if viterbi is pursued.
- **A sudden large rise after a short pause** can add a letter (the update's threshold; `docs/decision-log.md`, 2026-10-30,
  not explained).
- **A late claim on the newborn's grid:** the live range lowers a story that claims its key-down 2 or more samples late at
  strong levels. Correctly timed claims stay within 8.3 × 10⁻⁴ nats per sample (`newborn.hpp`).
- **Short overs' margins.** A short over can read as one longer symbol with the same marks at a slower speed, its letter
  gaps taken for element gaps. At exact timing (derived; the sender's speed on the grid; not run through the decoder for
  every case), comparing the correct reading's extra prior cost with the merged reading's misfit, at the grid's best k:

  | Over against merged symbol | Merged reading's misfit, nats | Margin, flat 1/62 prior, nats | Margin, on-air prior, nats |
  |---|---|---|---|
  | "TEST" against "-" | [8(ln k)² + 3(ln(3/k))²]/0.18 = 14.64 at k = 1.1³ | +1.07 | +9.73 |
  | "TU" against "X" | [6(ln k)² + (ln(3/k))²]/0.18 = 5.79 at k = 1.1² | +1.27 | +4.26 |
  | "EE" against "I" | fist's own ln P at 25 WPM | −0.06 | +2.80 |
  | "EEE" against "S" | the same | −1.05 | +3.57 |
  | "EEEE" against "H" | the same | −2.07 | +5.36 |

  A positive margin favors the correct reading. The extra prior cost is the letters' −ln p less the merged symbol's −ln p,
  plus 0.396 nats per letter gap: 13.57 and 4.91 nats for "TEST", 4.52 and 1.53 for "TU", 4.52 and 1.66 for "EE", 9.05 and
  4.42 for "EEE", 13.57 and 6.13 for "EEEE" (flat, on-air). The flat margins for the repeated dots came from the fist's own
  ln P with the first prototype's 2 ms rounding and the on-air column adds the change of prior to them, not recomputed at
  2.667 ms; at 25 WPM, between two speeds of the grid, the flat margins for "TEST" and "TU" were 1.00 and 1.16 nats. The
  margins grow under the on-air prior because common letters cost less and the merged symbols more, the rare ones standing
  at or near the floor; a text unlike the table's gains less. `ViterbiDecoder.OneWordOversDecodeExactly` holds "TEST" and "TU".
  Segmental has the same prior.
- `<HH>` is exactly eight dots: nine or more leave the tree.
- **The statistics** (`ViterbiConfig::stats`) grow with the channel's time: for bench recordings.

### Viterbi's amplitude and search, in outline (moved from the body, 2026-10-31)

**Viterbi's amplitude: per story** (f = 0.02, a placeholder). Each story holds
N(μ, P) in FS. Predicted across a lag of ℓ samples, with ρ = exp(−π²f_D²(ℓΔ)²/2),
f_D = 2 Hz (owner), ρ_a the Rayleigh envelope's correlation for ρ (derived) and
Ω̄ the story's long-run power:

  μ′ = ρ_a μ + (1 − ρ_a)·0.886√Ω̄,  P′ = ρ_a²P + ½(1 − ρ²)Ω̄ · m.

m = 1 except at ℓ = 1, where m = 1 + 15x/(1 + x), x = Ω̄/(42σ_y²), halfway at
+8.0 dB S₅₀₀ (heuristic): inside a mark n predictions add nQ where the true
variance grows as n²Q (derived). V is fixed before the sample, with a² → μ′² + P′. Then

  score_k = ln ∫ exp(wΛ) N(a; μ′, P′) da

by Gauss–Hermite quadrature of order 5 at the integrand's mode, and the moment-matched
posterior becomes the amplitude, only where |s| ≥ 0.01 (heuristic: below it a
sample says nothing of a; it is still scored). This is a sequential filter on the
story's own past. A newborn's first mark integrates a level flat in ln a over
−15 to +85 dB S₅₀₀ on 128 points (placeholder range) and hands over to N(μ, P) at
a spread below 0.1 nepers, or 15 samples after its first key-up.

**Viterbi's search.** Every sample, every story scores it and offers its ends.
Successors merge on (activity, key, samples in element, speed, node) plus their
claimed edges of the last 12 samples (chosen by measurement), since an edge
shows only 5 to 10 samples later; a rescue has its own key bit, its level and a
newborn's flat prior being incomparable at birth. Beam 40 nats, ceiling 1 700
stories (placeholders). Its cost is the amplitude integral per story per sample,
which segmental removes.

### The viterbi decoder behind the engine

`ViterbiShared` holds what every decoder of a configuration on one channel filter shares, through `std::shared_ptr`.
`make_viterbi_shared` is its only maker, so every part comes from the channelizer's taps; a decoder refuses shared parts built
for another channel rate, sample interval, front filter, rise, level range or grid. An oracle channel's frequency is the
label's, given as segments (`EngineConfig::oracle_frequency_tracks`, `OracleSegment`: from start_s, frequency_hz +
drift_hz_per_s·(t − drift_origin_s), Hz from the span's center), which the channel follows (A.7): the bench gives a single
station one segment and a QSO label one per transmission at its sender's offset. An oracle channel opens at the stream's
start, so its first block (21.33 ms) comes before the first spectrum frame, N₀ = 0, and it is not searched; a detector
channel opens after frames have been counted, with N₀ set.

**Cost.** The amplitude integral per story per sample, over up to 1 700 stories; figures in `docs/decision-log.md`,
2026-10-30, and the results records. The required bar is at most 40 ms per channel-second, which viterbi does not meet.

## A.8e Segmental decoder

### Exact form

The segmental decoder of section 8e as the code implements it: `engine/src/segmental_decoder.cpp`,
`engine/src/segmental/evidence.cpp`, `engine/src/segmental/search.cpp`; headers `engine/include/kz4ap/segmental_decoder.hpp`
and `engine/include/kz4ap/segmental/` (`config.hpp`, `evidence.hpp`, `fast_math.hpp`, `search.hpp`). It reads the viterbi decoder's fist, tree,
symbol prior and over model from `SegmentalConfig::model`, a `ViterbiConfig` made by `fast_form_model()`, with
`systematic_floor` 0.1 in place of 0.02.

**In the engine** (`FrontEnd::Segmental`). The channel is as for viterbi: a `ChannelFollower`, N₀ from one `HissEstimator`
built from `SegmentalConfig::model`'s `hiss_*` fields, set before each block. `SegmentalShared` holds, per channel filter, a
`SegmentalParts` for the widest filter and one per narrower scale (`narrower`): the front filter's taps, output noise, template tables, `LevelTables` and `ModelTables`. `viterbi_genie` is refused; `--genie` and
`--stats` belong to `--decoder viterbi`; `stats()` reads the widest stream.

**Everything below runs once per stream** (`SegmentalDecoder::Stream`), at that stream's `at_filter_scale` configuration (section "Filter scales" below); the formulas are written at m = 1.

**Per envelope sample** (`SegmentalDecoder::process`). With N₀ = 0 the sample is skipped: nothing is pushed, the stream is
spliced, and `Search::note_sample_time` records the time of the next. Otherwise, in order:
F = `ChannelFloor::sigma2(e_k, N₀ × 74.50 Hz)`, σ² = max(F, the stream's leak floor); on the widest stream
`DopplerEstimator::push(y_k, F)` (a run's end may set every stream's walk); `EchoEstimator::push(e_k², F)` (a new shape to
`LevelEvidence::set_echo`); `LevelEvidence::push(e_k, σ², F)`, `Search::advance()` (text-fast-1: below, "The channel's tail").

**The channel's floor** (`ChannelFloor`). A count of samples runs from the first pushed; from the 64th sample of a run of e = 0 exactly on (`kFillRunSamples`: a radio's filler, A.9b), a sample is not counted and gives F as it stands; shorter runs count as any sample. Every 4th sample (stride, 10.67 ms)
e² enters a ring of ⌊5 s / 10.67 ms⌋ = 468 values. At every 36th sample (refresh, 96 ms), once ⌊1 s / 10.67 ms⌋ = 93 values are
held, the value of rank ⌊0.10 × held⌋ from the smallest (`nth_element`) times 10^(−0.3) / 0.10536 = 4.757 becomes the floor; so
first at sample 396, 1.056 s. σ² = max(hiss, floor), floor 0 before that. `channel_floor_window_s` = 0 leaves it out.

**The level's tables** (`LevelTables`). levels = 1 + round((84 − (−6)) / 1.5) = 61 (at most 256), S₅₀₀ in dB at level l; r² =
10^(S₅₀₀/10) × 500 Hz / 74.50 Hz. A term at template value s and spread v_m: v = 1 + r²(f′²s² + v_m), held as floats 1/v,
−s²r²/v − ln v, 2|s|r/v, with f′² = f² + `level_grid_in_v` × step²/12, step = 1.5/20 × ln 10 = 0.17269 nepers, step²/12 =
0.002485 nepers². A value is x − wz² = w(−z²/v + (−s²r²/v − ln v) + ln I₀(2|s|r z/v)), z = e/σ. Three term sets: plain (s = 1, v_m
= 0); rise and fall at m = 5 … 10 (s_m and 1 − s_m, v_m); short elements (below). Each set holds D = ⌊60 dB / 1.5 dB⌋ = 40 table levels
below the grid (`level_noise_above_floor_max_db`), for σ² above the floor: table index i is level i − D re σ², and with
`level_noise_bottom` 1 every index below D holds the bottom's term, −6 dB S₅₀₀ re σ² (`level_on_floor` 0: D = 0).

**The level on the floor** (`LevelEvidence::push(e, σ², F)`, text-level-1). The grid's levels are re F, the channel's floor
max(hiss, channel floor). With σ² > F, s = 10 log₁₀(σ²/F) / 1.5 dB, unrounded. If s < D, d = round(s), the nearest whole step
(`lround`, a half away from 0), and σ² is taken as F × 10^(1.5 d / 10), within ±0.75 dB re σ² itself, so up to 0.75 dB below the
leak floor 10^(0.3) L when that sets σ² (Limitations, "σ² rounded to the nearest step"); s in [D − 0.5, D) gives d = D with σ² still
rounded, to F × 10⁶ (60 dB re F). If s ≥ D, d = D and σ² is taken as it is (the grid then re σ² less 60 dB). z = e/σ, and grid
level l is scored with the tables' level l − d (the plain terms in `push`, the rise, fall and short terms by the shift kept per
sample in the ring and the `SampleContext`). So a step in σ² changes the noise each level is scored at and not the levels; the
forward and backward messages run over the same grid. With `level_on_floor` 0 the floor is σ² itself, d = 0, as before.

**The forward message** (`LevelEvidence::push`), α over (key up or down) × level (× regime with the steady regime: below), flat at the start. Per sample: x_k(l) = wz² +
(float held value); top = max(0, max_l x_k(l)); new up = (0.92 up + 0.08 down)·e^(−top), new down = (0.92 down + 0.08 up)·e^(x_k(l)
− top); scaled to sum 1. If the total is not finite and positive, α starts over flat (the guard of review F6). The key's step
comes first, then the sample. At each frame's end, every 4th sample at m = 1 (text-fast-1: frames and blocks, below), `end_frame`,
at a block's end (every 8th sample while the walk is slow), steps the level on each key state (below), and stores entering(t + 1) =
α_up + α_down, by level.

**The level's step** (`step_level`). `walk_passes` = ⌈(4.8² × 21.33 ms) / (2 step²) / 0.33⌉ = 25 passes of (p, 1 − 2p, p), p =
8.2406/25 = 0.3296, the end values reflected; then x_l ← (1 − jump) x_l + jump × mean over l, jump = 1.0667 × 10⁻³. The step
is symmetric, so the backward message takes the same.

**The level-dependent walk** (text-level-1; a variant, off: `level_walk_high_nepers_per_sqrt_s` 0). With W_h =
`level_walk_high_nepers_per_sqrt_s` > 0, `LevelTables` builds an n × n kernel K[to][from], n = 61, in place of the passes
(`walk_kernel`). For the grid's level `from`, at L = −6 + 1.5 × from dB S₅₀₀ re F (re σ² with `level_on_floor` 0): t = clamp((L −
L₁) / (L₂ − L₁), 0, 1), L₁ = `level_walk_rise_from_db_s500` (+20 dB S₅₀₀), L₂ = `level_walk_rise_to_db_s500` (+40 dB S₅₀₀); the
walk W = W₀ + t (W_h − W₀) nepers per √s, W₀ = `level_walk_nepers_per_sqrt_s` (4.8); in grid steps σ_s = W √T_f / 0.17269 nepers,
T_f the stream's frame (21.33 ms at m = 1: 4.06 steps at W₀, 8.46 at 10 nepers per √s). Column `from` holds exp(−½ ((i − from) /
σ_s)²) for every whole i from −4n to 4n, each i folded into 0 … n − 1 by reflection about the ends (i < 0 → −1 − i, i ≥ n → 2n − 1
− i, repeated: the passes' reflection), normalized to sum 1. The step (`LevelEvidence::step_level`) is x′ = J K x forward and x′ =
Kᵀ J x backward, J the jump's (1 − jump) I + jump/n, symmetric, so the backward step is the forward's transpose; K's columns sum to
1 and its rows need not, so the order matters (review of text-level-1: Kᵀ came before J), where the passes' K is symmetric, its rows
summing to 1, and commutes with J. Below L₁ the kernel is a sampled Gaussian of the passes' variance, 16.48 steps², not the passes
themselves: the two differ by at most 1.4 × 10⁻³ in a column whose peak is 0.098 (measured; test
`LevelEvidence.TheLevelDependentWalksKernelIsNormalizedMatchesThePassesAndStepsBackByItsTranspose`). Cost per step n² = 3 721
multiply-adds against the passes' 25 × 3 × 61 = 4 575 (derived), not vectorized alike.

**The steady regime** (slow-weak-1; `level_steady_walk_nepers_per_sqrt_s` 0.3, `level_regime_switch_per_s` 1; 0 leaves it out).
The forward and backward messages are over (regime, key, level), laid out regime by regime (`alpha_`, `beta_`: regime 0, the
fading one, key up then key down by level; then regime 1, the steady one), `entering_` and `beta_block_` by regime. Per sample,
each level's key-down factor e^(x_k(l) − top) is computed once and both regimes take it (the emission does not depend on the
regime); the key steps within each regime as before; the scale is over all four parts. At a block's end
(`LevelEvidence::step_message`), forward: each regime's walk, the fading one as before (passes, the Doppler's matrices or the
level-dependent kernel), the steady one as three-tap passes of p = W_s² T / (2 step²) / passes, W_s = 0.3 nepers/√s, step =
0.17269 nepers, over T = 21.33 ms (kinds 1 and 3) or one frame of 10.67 ms (kind 2): 0.0322, one pass (0.0161 over a frame);
each regime's jump as the walk's kind; then the mixing M, x₀′ = (1 − q)x₀ + q x₁ and x₁′ = (1 − q)x₁ + q x₀ for every
(key, level), q = (1 − e^(−2rT))/2 = 0.0209 over 21.33 ms at r = 1 s⁻¹ (0.0106 over a frame; derived: the symmetric two-state
chain's transition over T). M is symmetric, so backward is x′ = Dᵀ M x, the mixing first (test
`LevelEvidence.TheSteadyRegimesStepKeepsTheMassAndStepsBackByItsTranspose`). Both regimes start at ½. The belief a frame reads is
P̂_t(l) ∝ Σ_r entering_r(block's first frame)(l) × β_r(block's end)(l): the regime is summed out, and nothing after the level
filter sees it. `steady_probability()` reads the forward message's share in regime 1 (tests). With one regime every operation is
the code's before, in the same order.

**The judge on the fading regime's evidence** (a variant, off: `judge_fading_only` 1; review of slow-weak-1). With two regimes, each
committed frame also gets the fading regime's belief alone, P̂⁰_t(l) ∝ entering₀(l) × β₀(l), and each of its samples L1⁰ =
ln Σ_l P̂⁰(l) e^(x(l)) over levels with P̂⁰ ≥ 10⁻⁴ (`LevelEvidence::fading_l1`); a second free key (5 switches/s, as the first) runs
on L1⁰ (`Stream::free_key_fading`), F⁰. `keying_evidence()` then reports, for every view, F⁰ as the free key and S − (F − F⁰) as the
Morse story: the regime's surplus on the channel, as a free key measures it, taken off the story's score. An approximation (the
story's own path is not re-scored, and the surplus a free key gains is not the story's); the text is unchanged (checked on DEV2
recordings: identical), only the track judge reads it.

**The backward message and commit** (`LevelEvidence::commit`), written in 21.33 ms frames as while the walk is slow (in the code's
10.67 ms frames twice the counts, and each block's first frame's entering and its end's β; below). When frames ended − next
uncommitted ≥ 16: β starts flat at the last ended frame's end. For t from last down to the next uncommitted: where t is to be
committed (the first 8), P̂_t(l) ∝ entering(t)(l) × (β_up(l) + β_down(l)), normalized; then β passes back through t's samples, last first (seen up = up·e^(−top),
seen down = down·e^(x − top), new up = 0.92 seen up + 0.08 seen down, new down likewise, scaled to sum 1), then the level's step.
So the first frame of a commit reads 15 frames ahead and its last 8, plus its own within-frame position: sample latency 64 to
127 samples. The ring holds 18 frames (36 of 10.67 ms). `finish` ends a partial frame, commits all with the look-ahead there is, and pushes 17
samples of zero evidence.

**Committing a frame** (`commit_frame`). Levels with P̂ ≥ 10⁻⁴ are active, unnormalized (at most 256). They are grouped in
order into at most 8 groups of ⌈count/8⌉ neighbors, each at the rounded probability-weighted mean level and with the group's
total probability. For each sample: L1_k = wz² + top + ln Σ_active P̂(l)e^(x(l) − top), top the largest active x − wz²; 0 with
no active level. For m = 5 … 10, R_k[m − 5] and F_k[m − 5] likewise over the groups with the rise and fall terms. The sample's
z, group levels and probabilities are kept in a ring of 1 024 for short elements.

**The running sums** (`RunningSums`). C[k + 1] = C[k] + L1_k, double, never reduced. rise(i) and fall(j) accumulate from their
windows, whole once sample i + 10 is pushed. Rings of 8 192 samples, 21.8 s against the longest element's 5.35 s.

**Duration tables** (`ModelTables`). lo = max(1, ⌊M·e^(−4σ)⌋), hi = max(lo, ⌈M·e^(4σ)⌉) per kind and fist, ln P(τ) the fist's, not
renormalized over the cut. Longest: a dash at the slowest speed 2.296 s, a word gap 15.27 s (gT_s = 657 ms, the largest 12 ms × 1.1^k ≤ 0.7 s; derived), against the rings' 21.8 s. mark_survival(s, τ) = max(ln S_dot,
ln S_dash), by speed; gap_survival(fist, τ) = max(ln S_element at T_s, ln S_letter at gT_s − 0.396, ln S_word at gT_s − 1.161), by fist; a length past a table reads its last entry. Below, "s" in a gap's or mark's state is the fist.

**One boundary** (`Search::Impl::boundary`), j from 0 as soon as committed ≥ j + 17:
1. **Reach**, once: for d = 6 down to 1, gap_reach_from[d] = max(0, rise(j+d) + C[j+17] − C[j+d+11], gap_reach_from[d+1]) and
   mark_reach_from[d] = max(C[j+17], C[j+d+5] + fall(j+d), mark_reach_from[d+1]).
2. **Open elements**, each of age L = j − start:
   - gap at (s, n): partial = base + gap_survival(s, L) + gap_reach_from[max(1, 6 − L)]. ended = base, plus correction(gap, L, j) if L < 6.
     Where n has children and L is in the element gap's range: offer ended + ln P_element(s, L) to the mark table at (s, n).
     Where n holds a symbol: letter = ended + (ln p + ln 62) − ln 62 + ln(1 − ε); offer letter − 0.396 + ln P_letter(s, L) and letter −
     1.161 + ln P_word(s, L) to the mark table at (s, root).
   - mark at (s, n), base as in section 8e: partial = base + mark_reach_from[max(1, 6 − L)] + mark_survival(s, L). ended = base + C[j+5] +
     fall(j), plus correction(mark, L, j) if L < 6 and L is at least the dot's lo. For each label with a child and L in range: offer
     ended + ln P_label(s, L) to the gap table at (s, child).
   - open mark (a birth's or a rescue's): the same over every speed, with ln(1/32) added; partial uses the best speed's survival + ln(1/32).
3. **No signal:** silent += ln(1 − P), alive unless dropped.
4. **Best** of the partials, the no-signal story + gap_reach_from[1], each gap offer + gap_reach_from[6], each mark offer + rise(j) −
   C[j+11] + mark_reach_from[6]. A tail due now merges with the no-signal story, the better kept. The best over's end is taken among gap
   offers at nodes with a symbol: score = offer + (ln p + ln 62) − 4.296; it enters the best at + gap_reach_from[6]. floor = best − 15.
5. **Open** what is inside the beam: gaps with base = offer; marks with base = offer + rise(j) − C[j+11]; either is passed over if the last one opened in its state (kind, fist, node), within ⌊0.125 T_s / Δ⌋ samples, has a base at least as high, and otherwise becomes that last one; one rescue, from the best
   mark offer at the root: base = offer − ln(1 − ε) + ln ε + rise(j) − C[j+11], open speed, if with ln(1/32) it is inside the beam; one birth
   from the no-signal story, if inside the beam: base = silent + ln P − ln 62 + ln(1 − ε) + rise(j) − C[j+11]. (The ln(1 − ε), 10⁻³ nats, is a difference from
   viterbi's birth, which pays ln P − ln 62.) The over's end goes to the tail due at j + 6, score + 6 ln(1 − P), with its symbol in the text.
6. **Prune:** drop a partial below the floor and an element at its longest length (gap: gap_hi(s); mark: mark_hi(s); open: the
   slowest speed's mark_hi); keep the best 1 500 (ties by index, gaps before marks; a story of a stretched fist, g > 1, ranked 4 nats above its partial score). The no-signal story leaves below the floor. If no story, no live
   element and no waiting tail remain, it restarts at `best` with the text of the best element dropped at this boundary.

**Short elements** (`LevelTables::short_score`, `correction`). For length L = 1 … 5, position q = 0 … L + 5 at sample i + 5 + q, m = 5 + q:
shape = s(m) − s(m − L), s(j) = 0 below 0 and 1 from 16; template |shape| for a mark, |1 − shape| for a gap; v = v(m) + v(m − L) −
2c[m][m − L] where both are below 16, floored at 0. correction(mark) = whole − [rise(i) + C[j+5] − C[i+11] + fall(j)], correction(gap) =
whole − fall(i) − rise(j), i = j − L, cached per boundary by kind and length (ln(1/32) and ln P are the caller's). A mark below the dot's lo has
no offer and takes none.

**Text** (`viterbi::SharedText`). Letters and word spaces in a chain shared between stories, held by reference counts. A birth's
text takes a word space before its letter if not empty. `flush` runs `finish`, then `advance`, then `best_text`: best of the no-signal
story, waiting tails, and each live element (gap: base + gap_survival; mark: base + C[j+11] + mark_survival; open: base + C[j+11] +
ln(1/32)); a winning gap at a node holding a symbol appends that symbol. Probability 1, speed 0, confidence 0: placeholders.
`DecodeUpdate` from `process` is empty.

**Bench.** `--decoder segmental`; `--set` as A.11 ("Bench settings"). Oracle channels follow the label's frequency, as viterbi's.

### What a score is (moved from the body, 2026-11-17)

The prior is a real generative model and the search a MAP
search under it. The likelihood is a stated approximation, and scores are not
probabilities: (1) *Empirical Bayes:* P̂ is a posterior under an auxiliary model
(a key with no timing), not under the search's fist and text. (2) *Data used
twice:* a sample's neighbors shape P̂ and each is scored again, so Σ L1 is a
composite likelihood, a product of conditionals, not a chain rule; the frame
leaves out 8 samples, and noise correlated over 5 leaks at its edges. (3)
*Marginals per sample:* ln Σ_l per sample, where one amplitude over a mark would
be ln Σ_l Π_k; a broad belief understates a consistent mark. (4) *No charge for
the level:* a new over pays nothing for it, and nothing charges a drop inside a
mark.

### Filter scales and fists (segmental)

**Why two** (moved from the body, 2026-11-22). A front filter matched to 12 ms leaves a neighbor within about 60 Hz in the wanted
station's gaps.

**The scale** (`at_filter_scale(config, m)`, m ≥ 1 and whole; m = 1 returns the configuration as is). Sample interval, the filter's dot `front_dot_s` and the fastest dot `dot_min_ms` × m; `speed_count` − round(ln m / ln 1.1): 25 and 20 speeds at m = 2 and 3, so the slowest dot is 236 and 220 ms against 230 ms (derived). Frame = ⌈21.33 ms / (Δm)⌉ samples: 4 samples (21.33 ms) at m = 2, 3 samples (24 ms) at m = 3. Look-ahead and commit: the nearest whole frames to 170.67 ms: 8 frames (170.67 ms), 7 frames (168 ms). The floor's stride and refresh × m (21.33 ms and 192 ms; 32 ms and 288 ms). Ceiling `filter_scale_ceiling`, 300. Everything else as configured: beam 15 nats, f, the walk in nepers per √s, the key's 30 s⁻¹ (0.16 and 0.24 per sample). A sample is committed 32 to 63 samples after it arrives at m = 2 (170.7 to 336 ms), 21 to 41 at m = 3 (168 to 328 ms); with the search's 17 samples the evidence lags at most 0.43 s and 0.46 s (derived).

**The tables' channel** (`segmental_tables_channel`). `output_noise` and `make_template_tables` are computed on the channel filter at 48 kHz, whatever the input rate, when the rate is a whole multiple k of 48 kHz and `fft_size` is a multiple of 64 k: rate / k, `fft_size` / k. The filter's length in s, its cutoff and the channel's rate do not depend on the input rate (derived: N goes with the rate), so only the positions averaged over differ. At the full rate the template's work goes as m × rate², 80 rises × 16 × 4m × decimation positions × a length proportional to the rate (derived): 16.0 s to 18.0 s for {1, 2, 3} at 768 kHz on the desktop, on the pipeline's thread, with the radio running, against a ring of 5.46 s (measured). On the stand-in 0.08 to 0.10 s at every rate (measured). Agreement with the full rate, by test: s_j within 1e-3 (at most 7.6e-4 measured), half point within 10 µs, σ_y²/N₀ and w within 1e-4 of themselves. A 48 kHz input is unchanged.

**Filter and template.** A narrower filter's pulse is a dot T with raised-cosine edges of full length E = `front_taper_ratio` × T, 0.25: 6 and 9 ms at T = 24 and 36 ms; the widest keeps the chain's 4.235 ms. Taps by `front_filter_taps_any_width`: 2⌊(T + E) × 1 500 /s / 2⌋ + 1 = 45 and 67, delay 14.67 and 22 ms (derived). The output noise and w come from `output_noise` on the same chain, with neighbors every 4m channel samples: σ_y²/N₀ = 38.87 and 26.01 Hz, w = 0.2073 and 0.2081 at m = 2 and 3 (derived). The template is that of the chain with `template_delay_s` of zeros before the channel taps: half of a step's response lies at 12.79 ms + (T + E)/2 after the edge, 7.84 samples at m = 1; a narrower filter's lies earlier in samples, so the delay, rounded to whole samples, keeps it there: 3 samples (16 ms) at m = 2, 3 samples (24 ms) at m = 3, the half point at 7.41 samples (derived; s_j = 0.096, 0.311, 0.533, 0.756, 0.952, 1.000 at j = 5 … 10, m = 3). So a story claims its edges that much early, which only the symbols' times read, and the evidence's window m = 5 … 10 stays valid (`FilterScale.ItsEdgesLieInTheEvidencesWindow`).

**Why E = T/4.** The pulse's spectrum is that of a boxcar T times that of the edge: H(f) = sinc(fT) × cos(π f E) / (1 − (2 f E)²) (derived). The first factor sets the main lobe and the nulls at k/T, 27.8 Hz apart at T = 36 ms; the second is about 1 for f ≪ 1/(2E) and falls as 1/f² past it, its first zero at 3/(2E): 354 Hz at E = 4.235 ms, 167 Hz at E = 9 ms. So a neighbor 60 to 200 Hz away meets a smaller sidelobe, and the main lobe, which passes the wanted station, barely moves. Taps alone, dB re 0 Hz, E = 4.235 ms to 9 ms (derived, computed): 40 Hz −13.5 to −14.3; 60 Hz −23.5 to −25.4; 80 Hz −28.8 to −32.3; 100 Hz −23.0 to −28.9; 120 Hz −26.3 to −35.7; 150 Hz −28.5 to −47.8; 200 Hz −38.2 to −55.1. The noise bandwidth falls 26.96 to 26.04 Hz and the 10–90% rise of the pulse's integral stays at 0.8 T = 28.8 ms (derived). A smaller leak lowers the leak floor with it, so a wanted station stands higher above σ², its stream's S − F grows faster and earns the 120 nats of the lead (mechanism traced at +15 dB S₅₀₀ with a neighbor at +12 dB re wanted at 80 Hz, review 7: each stream's floor 3.6 × 10⁻⁵ to 7 × 10⁻⁵ FS² where its noise is 2.3 × 10⁻⁷ and 6.2 × 10⁻⁷ FS²). The size of the effect, and 0.25, are measured, not derived: a heuristic the test set chose, the middle of a plateau from 3/16 to 5/16 (pairs and lists: A.8e's provenance; 3/8 costs from +30 dB S₅₀₀ and 1/2 much, the conjecture being that the longer pulse outruns the evidence's 6-sample edge window). The template delay's move from 32 to 24 ms does almost none of it (measured): with the delay crossed over, the pairs read as their E does, to 0.002 on the oracle path and 0.012 on the detector's, and `w11`'s and `f11`'s lists are the same; one stress cell, 100 Hz at +10 dB re wanted, reads 0.398 to 0.271 with the delay alone and 0.008 with the edges. m = 1's E/T is 0.353, the owner's filter (D17), left alone.

**Fists** (`ModelTables`). For speed s, weight w in `fist_weights_dots` (0, 0.2, 0.4 dots; 0 first) and n = 0 … `gap_stretches` − 1: the fist (s, w, g = 1.1^(5n)), while n = 0 or 12 ms × 1.1^(s + 5n) ≤ `gap_unit_max_s`, 0.7 s; a weight other than 0 at n = 0 only unless `fist_weight_stretched`. So 420, 308 and 236 fists at m = 1, 2, 3 with the precise fist (below; 242, 179 and 138 without it, 178, 129 and 98 without weights either; 534, 387 and 294 with weights at every stretch, no precise fist; derived; at most 65 534, an element's fist being 16 bits). The fists run by speed, then weight (the precise fist last), then stretch; a (speed, weight) or (speed, precise) is a *group*. With T_s in samples, a fist's lengths are the viterbi fist's (A.8d) with its shifts plus +w T_s for dots and dashes and −w T_s for element gaps, and for letter and word gaps too with `fist_weight_letter_gaps` (on): D = shift + M e^(σN). So a dot's median is (1 + w)T_s, a dash's (3 + w)T_s, an element gap's (1 − w)T_s, a letter gap's (3g − w)T_s. A variant, `fist_weight_scaled` (off), moves the medians instead, D = M′e^(σN) with M′ = (1 + w), (3 + w), (1 − w), (3g − w), (7g − w) dots × T_s and the shifts as configured, so the spread in ln(length) is about the weighted median. A short element gap L then sits at z = ln(L / ((1 − w)T_s)) / σ, where the shifted form puts it at z = ln((L + wT_s) / T_s) / σ: a gap of 0.3T_s at w = +0.4 is −2.3σ scaled and −1.2σ shifted (−4.0σ at w = 0; derived). A letter or word gap at fist (s, w, g) reads the tables of speed s + 5n, whose dot is gT_s, with its shift (or, scaled, its median moved) by −w/g of that dot, so −wT_s at every stretch (a Fist per weight and stretch; before the review of text-weight-1 the shift was −w of the stepped dot, −wgT_s, in `fist_weight_stretched`, which the default does not use); marks and element gaps read those of s. A mark's survival and longest length are its group's; a birth's first mark may last the longest mark of any group. At most 255 tree nodes. A birth's or rescue's mark, on ending, offers every group's g = 1 fist at ln(1/speeds) + ln(1 − π) + ln π(w) + ln P_label, ln π(0) = ln(1 − π_w) and ln π(w) = ln(π_w/2) otherwise (π_w = `fist_weight_prior`, 0.01): w = 0's at once, the other weights' only if inside the beam of the best so far; and the same ends at g > 1, at ln(π/6) in place of ln(1 − π), only if inside it too. A group with no other stretch (a weight at g = 1 only) takes g = 1 for certain and does not pay ln(1 − π). Either test leaves what opens unchanged (a skipped end could only have opened below the beam) and saves the bookkeeping on noise; an over's end has no beam, so a weight's skipped end stays a candidate for it, the best two kept for the margins (a stretch's skipped end never wins it, its g = 1 end standing 8 nats higher). π = `gap_stretch_prior`. Merging is on (j, fist, node, kind). The over's end ends the fist.

**A change of spacing** (farnsworth-1; `gap_stretch_change_prior` p = 0.0067, `gap_stretch_change_min_gain_nats` 1 nat, `gap_stretch_change_from_plain` off, `gap_stretch_change_plain_min_z` z = 2). Each stretched fist (g > 1) has neighbors, the fists one stretch below (g = 1 included) and above in the same group (same speed and weight; none past the group's ends; none at all with p = 0), held in its `ModelTables::ChangeRow` (only the range the loop tests, `change_lo` and `change_hi`, in its `FistRow`); with `gap_stretch_change_from_plain` on, a g = 1 fist has its neighbor above too. A gap at fist f whose node holds a symbol offers, besides its own letter and word ends, the same ends read at each neighbor f′'s letter and word tables (its range and ln P), at ln p more: an offer into f′'s mark slot at the root, kind letter or word, so the next mark opens at f′ (a mark takes its fist from its slot, which until this change was always its parent gap's). The *local test*: a neighbor's end (ln P with the kind's cost, the change's cost aside) is offered only where the story has a letter or word end of its own at that length, and only if it stands at least 1 nat above the story's best of them (before the review of farnsworth-1 a length with no end of its own passed whatever the gain, a step down at element-gap lengths, 0.56g to 0.90g T_s, among them). It runs in a function of its own (`offer_changes`, not inlined), called from the gap loop only inside the story's own letter-or-word branch and a range test (`FistRow::change_lo`, `change_hi`: where the neighbors' and the story's own letter or word gaps both can end), so the loop is main's but for that test; an exact bound per fist (its neighbors' best end at any length, `change_peak`) returns at once where the story's own end stands above it less 1 nat. Offers are counted (`SearchStats::changes_offered`). So a stretch changes within an over, one step a gap, where a gap argues for it, where before only an over's end, which a story 15 nats behind on a continuous sender never reaches, could change it. A gap's longest length is its own (a change ends only where the story's own gaps can), and its survival the best of its own kinds' and its neighbors' letter and word gaps' less the change's cost, so that pruning stays optimistic; that bound can move the beam and the ceiling's ranking, so the change on and never taken is not quite the change off. The no-change term ln(1 − 2p), at most −0.013 nats a gap, is left out, so a score is not a normalized probability here either. *The variant from g = 1* (`gap_stretch_change_from_plain` on): the step up from g = 1 is offered only at a gap of at least ⌈7 T_s e^(zσ)⌉ samples, σ = 0.3 the word gap's (12.8 dots at z = 2), and costs min(ln p, ln(π/6) − ln(1 − π)) = −8.0 nats, the stretch's charge at birth: at ln p alone a stretched sender's story born at g = 1 and stepping up at its first long gap paid 3 nats less than one born stretched, and read that sender's first gaps at standard spacing ("C Q DE W1AW" for "CQ DE W1AW" at 25 WPM characters on a gap unit of 1.89 dots; `SegmentalSearch.ReadsFarnsworthSpacingAsLettersAndWords`). Between stretches a step costs ln p.

**A precise fist** (weak-fist-1; `fist_precise_sigma` σ_p = 0.1, `fist_precise_tail` η = 0.1, `fist_precise_prior` π_p = 0.5, `fist_precise_stretched` on, `fist_precise_under_tail` off; `ModelTables`, `Search::Impl::boundary`). After each speed's weight groups one more group, weight 0 at every stretch as weight 0's, whose Fist (A.8d) takes σ_p in place of the model's σ = 0.3 for dots, dashes and element gaps, the lengths a keyer times; letter and word gaps read weight 0's tables, the operator's. With η > 0 those three kinds' ln P is ln((1 − η) P_p(L) + η P_0.3(L)), P_p and P_0.3 the two log-normals' probabilities of L samples, over the loose fist's range (median × e^(±4 × 0.3)), and the mark's and gap's survivals are mixed alike: an ε-contaminated log-normal (Huber 1964), the contamination a fade, a noise burst or the operator moving an edge. So the precise fist's tables are as long as the loose fist's. *Prior:* weight 0's 1 − π_w splits into (1 − π_w)(1 − π_p) for the loose fist and (1 − π_w)π_p for the precise one, ln 0.495 and ln 0.495 = −0.70 nats each at the defaults, once per over; a precise end, as a weight's, is offered at a birth or a rescue only inside the beam of the best so far. *Under the channel's tail:* once `RunningSums::tail_length(j)` > 0 at any boundary j a stream has searched (the channel's tail on, section 8e stage 2; sticky to the stream's end), a birth or a rescue offers no precise fist, its loose weight-0 ends taking back −ln(1 − π_p) = 0.69 nats (so there the prior is main's), and a precise story's letter and word ends go into its loose twin's slot (`FistRow::twin`: weight 0, the same speed and stretch, the model's σ), so it goes on loose from its next letter; its letter and word gaps are the twin's own, so the gap's survival bound holds. *The boundary* (derived: where an element gap's and a letter gap's densities in ln(length) cross, medians 1 and 3 dots, the letter gap at σ 0.3, the gap costs and the text aside): √3 = 1.73 dots under the loose fist, 1.36 under a pure precise one (η = 0), 1.44 at η = 0.1, 1.52 at 0.2. *η sets the boundary:* at 1.44 dots the tail term η P_0.3 outweighs the precise term (1 − η) P_p about 14 to 1, so the crossing is the tail's log-normal against the letter gap's, ln L = (ln²3 + 2σ² ln η)/(2 ln 3), L = 1.434 dots at η = 0.1 and σ = 0.3 (derived); σ_p moves it by about 0.01 dot, and the σ_p sweep below (run at η = 0) does not choose it. A mark 1.3 times its median costs 2.9 nats more than at its median under the precise fist at η = 0.1 (3.4 at η = 0), 0.38 under the loose one (derived). Every other part of the search is as without it; `fist_precise_sigma` 0 gives main's fists and texts (tests).

**The choice** (`SegmentalDecoder::choose_leader`, at each 0.25 s comparison and at `flush`, where no stream is dropped). `now` is the channel's age: the stream time less that of its first sample, a replay's included, so that a channel that opens late gets the same 1.5 s and 10 s as one at the stream's start (`FilterScale.TheChoiceRunsOnTheChannelsAgeNotTheStreams`). At the first call with now ≥ `filter_scale_start_s` each stream's S − F and symbol count are taken as zero points. Then, with `symbols` and S − F since then: eligible(i) = i is the widest, or symbols(i) ≥ `filter_scale_min_symbols` × symbols(widest), or S − F(i) ≥ `filter_scale_enough_nats`. A leader not eligible gives way to the widest. top = the leader's S − F; in scale order, an eligible stream above top + `filter_scale_switch_nats` becomes leader and sets top. If the leader changed, its whole text is compared. Then, from `filter_scale_drop_after_s` (a negative time never drops), a stream that is neither the widest nor the leader leaves if not eligible or below top − `filter_scale_drop_margin_nats`. `keying_evidence` gives each stream's own S and F (a dropped one's NaN), so the judge takes each stream's R over the window from that stream's own values and then compares the streams' R (A.9b, "Judge"); its text sums read what was published, the leader's. A speed reported is the leader's.

**Derivations.** g's range: ARRL's standard spreads the added time over the 19 gap units of PARIS, so g = T_g / T_s, and letter and word gaps stretch alike (QEX, April 1990; the generator's). 33 WPM characters at 5 WPM overall give T_g = (60/5 − 31 × 36.4 ms)/19 = 572 ms, g = 15.7. A gap half a step off (1.61^½) is 0.24 nepers, 0.8 of the fist's σ, about 0.3 nats per gap. The weight is a keyer's (K1EL's keyers and microHAM's WinKey manuals: a weight in percent, the same at every speed, so a fixed share of the dot; a separate keying compensation adds a fixed time in ms to every mark; the dash-to-dot ratio, 2 to 4, is a third setting) and VE3NEA's imbalance (his DeepCW generator, and ours: N(0, (0.1 dot)²) added to every mark and taken from every space). Bell (1977) and manta's HSMM, the explicit-duration decoders of the survey, model neither; Bell names estimating the dash/dot and space ratios per channel as open. A weight off by δ dots costs a dot (ln(1 − δ))²/(2σ²) nats and an element gap (ln(1 + δ))²/(2σ²) against the true weight's fit, at σ = 0.3: 0.062 and 0.051 nats at δ = 0.1, half the step of 0.2; a dash or letter gap a ninth of that (derived). With w the gap's boundary between element and letter gap, where their log-normals (medians 1 and 3 dots, one σ, the gap costs aside) cross, lies at L = √3 − w dots: 1.73 at w = 0, 1.93 at −0.2, 1.33 at +0.4 (derived). VE3NEA's paddle draws letter gaps of median 3.0 dots and σ 0.2: below 1.93 dots 1.4% of them, below 1.73 dots 0.3% (derived), the conjectured mechanism of −0.2's cost on paddle (Provenance). Taking the fist at the first mark's end, in the state, rather than a value learned per track, lets the traceback correct the first letters' spaces. S − F is the evidence for Morse's timing and text over no timing on what that filter passes; S alone favors the widest filter, which earns on the neighbor too. The Bayes-factor reading of S − F: both are scores on the same evidence stream, one under Morse's timing and text, one under a key with no timing; between filters, whose data differ, it is a heuristic, and so said.

**Provenance.** All in `docs/decision-log.md`, 2026-10-31; results in the results records.
- Scales {1, 3}: heuristic by measurement on the whole test set, seeds 1 and 2: against {1, 2, 3} E2 reads 0.575 against 0.562 and 0.694 against 0.677, the other groups within 0.001, on the detector's path E2 better, for 28% less CPU. Before the leak floor (all of this bullet's values). Scale 2 alone has a null at 1/(24 ms) = 41.7 Hz (derived): a steady carrier 40 Hz off at 0 dB re wanted reads 0.000 with it and 0.975 to 0.983 without, on the oracle path only (with the leak floor on the final code, 0.321 with it); at 35, 45 and 50 Hz neither reads, and on the detector's path neither reads at any of 25 to 60 Hz (measured; the results record). Width 6 (13.6 Hz) reads E2 better and fading and the second QSO group worse, for about 1.9 ms per channel-second more, narrow enough for a detector's frequency error to matter; 4 did not earn its place.
- π = 0.002: heuristic by measurement on seed 1 with the widest filter alone; 0.01 and 0.0004 read fists or Farnsworth worse, and it pays for CPU on near-threshold channels (values in the log).
- The change of spacing (farnsworth-1; `docs/decision-log.md`, 2026-11-25). *Cause:* W1AW's practice at 15 WPM and below sends characters at 15 WPM with longer gaps (ARRL's Farnsworth timing): the dit read off our decodes is 80.0 to 88.0 ms at every speed, the letter gaps 3.8 to 17.8 dots of it and the word gaps 8.9 to 41.6 dots, g = 1.26 to 5.93 by the letter gaps and the same to 0.03 by the word gaps (measured; checkpoint 5's decodes). The stretch grid holds them, but a story kept its stretch through the over, and W1AW changes its spacing without pausing: on 80 m 2026-11-24 the 7.5 WPM passage was read at the 5 WPM passage's stretch, losing all 63 word spaces (gaps 22.9 to 23.3 dots, every decoded space 36.4 dots or more); on 80 m 2026-11-25 W1AW's letter gaps moved from about 340 to 555 ms within the 13 WPM passage and the story at g = 1 added 67 spaces (gaps 6.2 to 6.6 dots); on 40 m 2026-11-24 the 10 WPM passage added 51 (6.7 dots). These three passages hold 181 of the 193 space edits at 13 WPM and below (129 added, 64 lost). *Measured* (checkpoint 5's QST scorer, CER with spaces, oracle path, over the 5 to 13 WPM passages unless said; the 80 m session of 2026-11-24 the tuning set; the 40 m session of 2026-11-24 meant to be held out, but the local test's 1 nat was chosen with it in view, below, so it is not): p = 0.05, 0.0067, 0.000335 with every change offered and from g = 1 read the tuning set 1.01%, 1.25%, 1.25% against main's 4.99%, but cost DEV2 seed 1's slice's hand fists and QSOs word spaces (CER with spaces: C2 0.0690, 0.0683, 0.0659 against 0.0627; G2 0.0675, 0.0660, 0.0620 against 0.0552; H2 0.0746, 0.0737, 0.0684 against 0.0562), 1 728 of C2's 1 763 more space edits at 0.0067 in VE3NEA's hand style, whose letter gaps (e^1.5 = 4.48 dots) and word gaps (e^2 = 7.39 dots) sit between g = 1 and 1.61, so a story steps up and reads its word gaps as letter gaps. From g = 1 gated at z = 2 and at the birth's charge, DEV2 read as main or better (110 514 edits against 110 745) and W1AW's 2026-11-25 13 WPM passage was read (73 edits to 4; z = 3 left it), but on seven real recordings the call stage reported 5 more likely-false calls (143 against 138; FCC never issued or one edit from a spotted call), the same 280 RBN-confirmed calls (AE0YM and W2OZB lost, K4KFB and K1ESE gained) and decoder CPU +16% (7.05 to 8.18 ms per channel-second): not taken, a variant. From stretched stories only, every change offered: DEV2 +15 edits, the calls 243 and 86 likely false against 243 and 85 on six of the recordings, decoder CPU +10.4% on three; with the local test at 1 nat the same W1AW to the edit and +7.1% (both before the review's fix); at 2 nats 40 m 2026-11-24's 10 WPM passage was lost (6.89%). p = 0.0067 was taken before the gate and the test existed: 0.05 read the tuning set 4 edits better (one passage, 80 m 10 WPM) and DEV2's slice worse (0.1333 against 0.1328), 0.000335 tied 0.0067 there and cost the same CPU (+10.1% against +10.4%); the 40 m session's scores were seen alongside each, and the local test's 1 nat was chosen against it (2 nats lost its 10 WPM passage), so it is not held out. With the defaults: the 80 m session 1.25% (main 4.99%; 3.87% to 1.25% over 5 to 15 WPM), the 40 m session 3.98% (6.95%; 5.04% to 2.97% over 5 to 15 WPM), each gain resting mostly on one passage (80 m 7.5 WPM 64 to 1 edits, 40 m 10 WPM 62 to 13; 40 m 7.5 WPM 25 to 24, every other passage the same edits), so the evidence is that it reads the two passages it was built on, with no independent session yet; the 10 and 13 WPM passages of the two fast sessions 6.57% (6.57%; 80 m 2026-11-25's 13 WPM passage, 73 edits, needs the change from g = 1), every 15 to 35 WPM passage, the 18 WPM bulletins and the auroral hour's ARLP046 and 35 WPM clip spans the same edits as main; DEV2 seed 1's slice 110 756 edits against main's 110 745 (CER with spaces 0.1300 both, without 0.1167 against 0.1168; 37 of its signals read otherwise, every group within 0.0001); the 21 ear clips' texts identical to main's (26 edits of 824, score_ear3); on seven real recordings (kz4ap-calls, no list, judged by rbn_judge.py against RBN) 280 RBN-confirmed calls as main (AE0YM lost, K4KFB gained, on 20 m 2026-11-17), 427 unconfirmed against 429, 141 likely false against 138, with churn among the unconfirmed (decision log); decoder CPU 7.52 against 7.04 ms per channel-second, +6.8% (process 8.57 against 8.07, +6.2%), on those recordings (1 169 977 channel-seconds, real, the Linux machine, one thread a process, main and the branch side by side, 8 processes; the call lists the same as before the side table, byte for byte; main's runs 1 176 455 channel-seconds). Against the bar (at most 40 ms required, about 8 ms the goal) the decoder is under the goal and the process over it (main's 8.07 too). Before the review's fix (a change offered only where the story has an end of its own) the same W1AW, DEV2 and ear-clip readings, 425 unconfirmed and 138 likely false. *CPU, split* (review of farnsworth-1; seven real recordings side by side, decoder ms per channel-second, before the side table): main 7.06, the branch at p = 0 7.23 (+2.4%; the call lists main's byte for byte), at a gain no gap reaches 7.35 (no change offered, counted), the default 7.53; with the side table (`ChangeRow`) on three of them main 6.92, p = 0 7.03, never taken 7.18, the default 7.37. The numbers by passage and group are in `docs/decision-log.md`.
- The weights (text-weight-1; `docs/decision-log.md`, 2026-11-22). The diagnosis: on the owner's hand-copied clip ear11 (a hand sender, dits 120.6 ms, dashes 287.2 ms, element gaps 42.0 ms by geometric mean, a fit of T = 81.3 ms and w = +0.48 dot) the weightless decoder took T_s = 55.1 ms and read 27 of 35 dits as dashes, the MAP reading of its own model. With the weights the owner's eleven scored clips read 34 edits in 517 characters against 56 (ear11 21 to 0, ear09 3 to 2, the rest the same), and his two W1AW clips, scored on their span, against main f98013a (whose tail model reads them better): 14 to 11 edits of 88 (clip03) and 8 to 8 of 77 (clip11) as 38 s cuts, 13 to 11 and 6 to 3 as whole tracks (against 725e803's decoder, before the tail model, 25 to 10, 12 to 11, 21 to 15, 12 to 7). The grid {0, 0.2, 0.4} dots is a heuristic chosen by measurement: the step's cost is derived (above); +0.4 is where ear06 and ear09 read best at a fixed weight (ear11 reads exactly from +0.2 to +0.6); −0.2 read VE3NEA's hand style on DEV2's C2 better and his paddle worse (C2 paddle 0.0404 to 0.0438 and 0.0443 to 0.0472 on seeds 1 and 2, hand 0.1868 to 0.1842 and 0.1838 to 0.1822, the group +0.0003 and +0.0004), and no clip needed it, so it is left out (a variant); −0.1 in its place the same trade (hand 0.1868 to 0.1811 and 0.1838 to 0.1805, paddle 0.0404 to 0.0430 and 0.0443 to 0.0471; the group 0.0627 to 0.0623 and 0.0623 to 0.0622). With {0, 0.2, 0.4} every style of C2 reads within 0.0002 of no weights on both seeds. CPU, paired on the Linux machine (each recording without weights and then with, in the same lane, oracle path, with main f98013a merged): C2 seed 1 3.150 to 3.276 ms per channel-second, a fifth of A2 seed 1 4.056 to 4.170, the decoder's share +0.11 to +0.13 ms per channel-second (measured); A2 there +0.0001 (0.0000 to +0.0001, 95% bootstrap). On a 2017 recording's whole detector path (KC2LRC-1, one thread, before the merge) 272.5 to 293.1 s of CPU and 298.6 to 365.9 MB at peak (measured). VE3NEA's conditions (our port of his generator, 24 WPM, no-space CER by cell, without weights and then with): paddle better at f_D 0.1 Hz from +17.78 dB S₅₀₀ (0.034, 0.017, 0.015, 0.017 to 0.031, 0.014, 0.010, 0.015 at +17.78, +27.78, +37.78, +57.78) and at 3 Hz (0.055 to 0.051 at +13.78, 0.020 to 0.017 at +27.78); hand at 0.1 Hz the same or better by 0.002; hand at 3 Hz worse from +17.78 dB S₅₀₀ (0.033, 0.023, 0.025, 0.024 to 0.034, 0.026, 0.029, 0.030); every cell below +13.78 within 0.005 (the hand at 3 Hz, +4.78 and +7.78, 0.003 and 0.005 better); in all, 152 926 to 152 655 edits of 517 608 characters. The scaled form (a variant) reads the clips the same (34 edits), the W1AW clips 12 and 7 edits as cuts with main f98013a's tail (11 and 8 shifted; before the tail 12 and 8 against 10 and 11, as whole tracks 16 and 5 against 15 and 7), C2's seed 1 and A2's slice as the shifted form to 0.0001, and VE3NEA's conditions a little better at the high levels (hand at 3 Hz +27.78, +37.78, +57.78 dB S₅₀₀ 0.024, 0.028, 0.028; paddle at 3 Hz 0.016, 0.016, 0.019; in all 152 511 edits). DEV2 whole, both seeds, oracle and detector's paths, signal by signal against main f98013a with 95% bootstrap intervals: no group's interval lies above 0 but G2's (+0.0001, +0.0000 to +0.0002 or +0.0004) and I2's on seed 2's detector path (+0.0001, +0.0000 to +0.0004); E2 +0.004 to +0.008 inside intervals of about ±0.02 (the same against 725e803; decision log). VE3NEA's conditions read the same against either main. The three replay sets (2026-11-17, 2026-11-18, 2017), without a list and with MASTER.SCP: no window-confirmed call lost, two gained (K4LRX, and TM0T with the list). The shifted form stays the default: it is the keyer's rule and the generator's, and it alone was measured on the whole set and the replay sets; the difference is within a few edits in a thousand (decision log). π_w = 0.01: 0.002, 0.01, 0.05 read the clips alike but ear09, one edit worse at 0.002; heuristic. Weights at g = 1 only: they read the clips and C2 as weights at every stretch did, for 242 fists in place of 534. Letter gaps shifted: the keyer's and the generator's rule; off (with −0.2 in the grid) read C2's hand style no better than no weights, and the clips alike. The best fixed weight per clip is not reached: ear06 reads 16 edits as without weights (6 at a fixed +0.4) at every π_w tried up to 0.2, and ear09 2 (0 at a fixed +0.4), so there a weightless reading scores higher under the model. (Answered by the precise fist, below: ear06's sender is not weighted; +0.4 moved the element/letter-gap boundary.)
- The precise fist (weak-fist-1; `docs/decision-log.md`, 2026-11-27). *The diagnosis* (the owner's clip ear06, weak, "a very poor fist" in his words, and fading at once, 16 of the 24 edits main read in the 787 characters of his 20 scored clips, scored by score_ear3's rules, the ear06 neighbor aside): on our decode's own edges (an element trace of the best story, a diagnostic build) his dots last 48 ms, his dashes 139 ms and his element gaps 48 ms, each within 0.06 to 0.12 in ln(length), so no weight (a fit of the letters' durations: dot 48.2 ms, element gap 47.8 ms); his letter gaps run 1.4 to 4.7 dots, median 2.6 (sd 0.21 in ln), and his word gaps 4 to 6 dots. Main read 14 of the 16 edits as letters merged across a short letter gap read as an element gap: AI as L (gap 1.87 dots), TS as B (1.76), NI as B (2.11), ME as G (1.93), AS as `<AS>` (1.40), and TH as 6 twice (1.11 and 1.23 dots, below any timing boundary); the other two, EVERY as ECRY, are not timing (a misread mark there, not traced further). The fixed weight of +0.4 read 6 edits only by moving the boundary to 1.33 dots; it scored 167 nats below the weightless reading on his marks and element gaps, which are not weighted, so the default rightly took w = 0. On the 21 clips (the trace again) the keyboard and paddle senders' dots, dashes and element gaps measure 0.01 to 0.13 in ln(length), the hand senders' 0.04 to 0.30 (dashes and element gaps up to 0.3), and the letter gaps 0.16 to 0.36 (two keyboard senders' 0.01): the model's single σ = 0.3 is the hand senders'. A single σ of 0.15 for the three kinds (`fist_sigmas`) read ear06 at 8 edits and lost the hand clips (ear01 0 to 7, ear05 0 to 15, ear07 1 to 5); so a second fist, as VE3NEA's styles (computer and paddle 0.016 to 0.05, hand 0.15 to 0.3). *Measured* (oracle path, one thread; the clips by score_ear3, W1AW by checkpoint 5's scorers, DEV2 by the bench's CER). σ_p on the clips (π_p 0.5, pure, every stretch; edits of 787): 0.05 17, 0.07 15, 0.08 13, 0.1 13, 0.12 18, 0.15 19 (ear06 6 from 0.05 to 0.1, 8 from 0.12); π_p 0.1, 0.5, 0.9 alike (13 to 14). At g = 1 only (`fist_precise_stretched` off) W1AW's Farnsworth passages read letter gaps as word spaces (+25 to +315 spaces on eight passages), the precise story at g = 1 outscoring the loose stretched one. Pure (η = 0), a precise story broke in the auroral night's fading (f_D 6 to 10 Hz) and went on at g = 1 by a rescue: W1AW's 10 WPM passage there +76 spaces; η = 0.05 +57, η = 0.1 and 0.2 +0 (the clips 12, 14 and 18 edits); a mid-over switch to the loose twin at ln p (0.0067, 0.05) the clips alike and that passage +29 either way, not kept; precision for element gaps alone the clips 17 to 20 edits, not kept. With σ_p 0.1, η 0.1, π_p 0.5 and no tail rule, a weaker station after a strong one with a tail read its first words as rows of E and T (CER up to 0.59; `SegmentalTail`'s tests) at every π_p from 0.02 to 0.5, and one caller of 12 between a run station's turns, the tail model's expected scatter shortening his marks by 20 to 30 ms (traced): the tail rule (off where the tail is on at the moment: one caller still lost; sticky: none) is a heuristic by measurement. *η with the tail rule* (the review of weak-fist-1; the defaults otherwise): η = 0, 0.05, 0.1 read the ear clips 13, 12, 14 edits of 787 (ear06 6, 6, 8), W1AW's ordinary nights with spaces 348, 244, 228 edits (main 239) and without 123, 127, 125, the auroral night as main at each (its tail on), DEV2 seed 1's slice 97 355, 96 981, 97 443 edits (main 110 756): the tail rule does not make η unneeded, a pure precise story still breaking on the ordinary 40 m Farnsworth passages (13 WPM of 2026-11-23 +38 spaces, 10 WPM of 2026-11-24 +67); 0.1 kept, the one of the three that reads W1AW with spaces better than main. *With the defaults*, against main caba136 (counts of edits over reference symbols; the ear clips and W1AW are tuning material, not held out: they chose σ_p, η and the tail rule, and ear06 is the diagnosis clip): the ear clips 24 to 14 of 787 (1.78%; fist 5 to 3 of 268, fading 3 to 3 of 231, weak 16 to 8 of 120, control 0 of 168; DeepCW 34, 11, 15 and 3, nn-morse 41, 46, 26 and 1); ear06 16 to 8 (H`<AS>` and THE as 6E twice remain, and ECRY), ear09 2 to 0; the ear06 neighbor 2 of 37 both. W1AW (D2), ordinary nights pooled, CER with spaces 239 of 13 574 to 228 of 13 572 reference symbols (1.76% to 1.68%; the passages' alignment takes 2 053 at 35 WPM where main's takes 2 055), without 134 of 11 183 to 125 of 11 182 (1.20% to 1.12%), worse at 5 WPM (20 to 23 and 18 to 19), 13 WPM (93 to 94) and 25 WPM (6 to 8 and 5 to 7), better at 7.5, 10, 20, 30 and 35 WPM, every group below CW Skimmer 2.1's; the auroral night the same edits as main in every group (its tail on: loose throughout); the bulletins 46 to 45 with spaces, 43 both without; the clip03 and clip11 cuts and spans the same. DEV2 seed 1's slice (292 recordings; seen while choosing σ_p and η, not held out) 110 756 to 97 443 edits of 851 996 (CER 0.1300 to 0.1144; without spaces 0.1167 to 0.1000): A2 0.2219 to 0.1927, B2 0.2357 to 0.2114, C2 0.0628 to 0.0503, E2 0.4625 to 0.4286, F2 0.0237 to 0.0069, G2 0.0552 to 0.0497, H2 0.0562 to 0.0547, I2 0.0172 to 0.0162, S2 0.2359 to 0.2385 (+178 edits of 67 030, the one group worse), D2 0. DEV2 whole (708 recordings a seed, seed 2 never run before): seed 1 394 870 to 348 171 edits of 2 100 133 (CER 0.1880 to 0.1658; without spaces 0.1849 to 0.1619), seed 2 396 712 to 349 692 of 2 099 722 (0.1889 to 0.1665; 0.1859 to 0.1627); every group the same or better on both seeds but S2 (+178 and +62 edits of 67 030 and 67 094), E2 on seed 1 (+7 of 8 996; seed 2 5 540 to 5 112) and I2 on seed 2 with spaces (1 508 to 1 677 of 86 226, all spaces: without them 285 to 86). D1b's 46 generated call sets (kz4ap-calls, no list, detector path, one thread): true calls 1 053 to 1 070 of 1 216 stations (contest 202 to 207 and 220 to 226, strong pairs 41 to 43 and 39 to 43, crowded band 297 both, 100 stations 98 both, the 40 G2 and H2 QSO sets 156 both), false calls 6 to 4; CW Skimmer without its list 972 and 2. Real recordings (four of 2026-11-17, 11-22 and 11-24, the first a tuning set for calls; kz4ap-calls, no list, the Linux machine, one thread a process, main and the branch side by side, 8 processes; 401 979 and 408 577 channel-seconds): decoder CPU 6.15 to 6.26 ms per channel-second (+1.7%), process 7.74 to 7.83 (+1.2%), against the bar of at most 40 required and about 8 the goal, on 1.6% more channel-seconds (its tracks live longer); peak memory 299 to 433 MB on main against 433 to 566 MB (+28% to +45%), about 1.3 MB more a long-lived track (derived; Limitations, "Memory"), so about +0.65 GB at 500 tracks; judged by rbn_judge.py, RBN-confirmed calls 85 to 94 and likely-false calls 33 to 29 (CW Skimmer without its list 89 and 23), 200 to 212 calls in all.
- 1.5 s: heuristic: N₀ reading low in the first second gave one stream 100 000 nats, before the channel floor is in (1.056 s).
- The whole track rather than a window: a 30 s window read the QSO groups worse, the whole text being published and the last 30 s one station.
- 0.5 of the symbols, 100 nats (eligibility; the drop's margin is another number): heuristics. Where a narrow filter reads next to nothing S and F are both about 0, which beats a weak station's often negative S − F at the widest; the second route is for a widest filter misled into over twice the symbols by a neighbor.
- E = T/4: heuristic by measurement (`Why E = T/4` above). Before and after, measured side by side on two seeds' whole set and on the recordings, oracle and detector's path. The pairs (a wanted station at one level, a neighbor 40 to 300 Hz away at −10, 0, +10 dB re wanted), +10, +15, +20, +25, +30, +35, +40 dB S₅₀₀, oracle: 0.090, 0.128, 0.124, 0.176, 0.163, 0.157, 0.138 to 0.068, 0.103, 0.100, 0.119, 0.138, 0.136, 0.137; detector's path: 0.180, 0.209, 0.214, 0.249, 0.240, 0.259, 0.232 to 0.169, 0.182, 0.181, 0.239, 0.231, 0.238, 0.233. `w11` 39 to 40 true calls of 48, 0 to 1 false; `f11` 36 to 40, 0 false; `real30`, `live2`, `live3`, `w12`, `band100` the same rows; the contest 219 true both, 7 to 6 false. Whole set, signal by signal, change in CER with a 95% interval by bootstrap: A2 −0.0005 (−0.0008 to −0.0001), B2 +0.0006 (0.0000 to +0.0013), I2 +0.0005 (+0.0002 to +0.0009), S2 −0.0008 (−0.0017 to +0.0001), the others none shown. E2 oracle 0.4867 to 0.5029 and 0.6580 to 0.6421 on seeds 1 and 2, detector's path 0.6759 to 0.6766 and 0.7696 to 0.7731, each inside its interval. CPU none shown: 3.459 to 3.463 and 3.431 to 3.429 ms per channel-second on the whole set, 6.13 to 6.18 on `real30`.
- 120 nats: heuristic by measurement: on a clean weak station a narrower filter can stand a few tens of nats above the widest and read a little worse; the neighbors' cells stand above it.
- 10 s of age, 30 nats, the ceiling of 300: heuristics that buy CPU. 30 and 100 nats read alike to 0.001 on the test set's seeds 1 and 2, and 30 costs about 10% less there (measured by the fourth review). 5 s reads E2 worse (0.575 against 0.562, three filters). The age and not the stream's time: on the stream's clock a late channel dropped its narrower filters at a median age of 2.07 s, E2 late on the detector's path reading no better than the widest alone (0.719 both). a beam of 12 nats at the narrower filters would save more and costs a close neighbor's text, so the beam stays 15 nats.

### Channel floor (segmental)

**Derivations.** For noise alone a sample of envelope e has e² exponential of mean σ_y² (a complex Gaussian's power), so its
quantile q is −ln(1 − q)σ_y²; −ln 0.9 = 0.10536 (derived). The stride of 4 samples leaves neighbors at ρ₄ = 0.14 in amplitude,
about independent. The max with the hiss keeps the bias low on a clean channel: on white noise the floor reads about 3 dB below
the hiss by its margin, so the hiss rules and the decoder is unchanged (derived; the margin's effect measured).

**Provenance.** The margin −3 dB (re the floor as estimated), the 5 s window, the quantile 0.10, the stride, the 96 ms refresh and the 1 s
start: heuristics. −1.5 dB costs about 1 dB of sensitivity and −3 dB nothing measurable (`docs/decision-log.md`, 2026-10-31; review F1).

### Level filter (segmental)

**Derivations.**
- **a_l²/σ²:** S₅₀₀ is a² over N₀ × 500 Hz and σ² = N₀ × 74.50 Hz on noise, so a²/σ² = S₅₀₀ × 500/74.50 = 6.711 S₅₀₀ (derived).
- **The key's memory.** With a key independent from sample to sample, a low level gains ln(1/(1 − π)) nats per sample of a gap over the true level,
  and the belief leaves the true level in every long gap (measured in stage 1: CER above 1 at +20 dB S₅₀₀), so the key has a switch rate.
- **The grid's variance.** A level is off by up to half a step, uniformly: variance step²/12 in nepers². Without it, above about +30 dB S₅₀₀ a
  plain sample pays for the step while a sample in an edge's window, with its wider V, pays less, so cutting marks gains (measured: +40 dB S₅₀₀
  read all dots at a beam of 60 nats). f′² = 0.01 + 0.002485 = 0.012485, f′ = 0.1117; at f = 0.02, f′ = 0.0537.
- **Cost of an error at strong levels.** A relative amplitude error δ costs about wδ²/f′² nats per sample, and key-down on nothing about w/f′² = 15.9
  nats per sample (at f = 0.02, 68.9; derived). So f sets how large a dip is read through rather than read as a gap. The rise of CER with the level on VE3NEA's fading conditions (hand, f_D 0.1 Hz: 0.013 at +37.78 dB S₅₀₀, 0.112 at +57.78 dB S₅₀₀) was suspected to be this cost and was not: it was the leak floor reading the station's own keying (text-level-1, "Why the level is on the floor" and "A neighbor's leak"). This cost is what stays: short deep fades read as gaps at f_D 3 Hz (Limitations).
- **The float fix (review F6, F8).** wz² passes 10⁹ nats above +80 dB S₅₀₀, where a float's step is tens of nats, beyond the beam. So `Term` holds 1/v
  and the float holds x less wz², small at the level that fits, and z, rise and fall are doubles. The forward message's top is taken from the stored
  float, as the backward's is, so that exp(x − top) cannot meet a positive rounding error (the cause of F6's infinity and then NaN). F6's guard stays.
- **Why the level is on the floor (text-level-1).** The cause of the rise of CER with the level on VE3NEA's conditions. On VE3NEA's benchmark conditions (our port of his generator, a +57.78 dB
  S₅₀₀ station 1.2 kHz from the next) the leak floor read the station's own keying (below, "A neighbor's leak"), up to 40 dB re the hiss,
  in 21.33 ms blocks held 0.2 s. On a grid re σ², a steady carrier's level then stepped by up to 30 dB re its level before the step
  inside a 264 ms dash (z² 30 dB to 60 dB re σ² and back at 2.133 s and 2.181 s; traced sample by sample), more than the walk's 6.1 dB
  re the level per frame (one standard deviation) can follow, and the
  search read the steps as edges: G as C, the dash split. On the floor the level stays where it is (test
  `LevelEvidence.NoiseAboveTheFloorLeavesTheCarriersLevelWhereItIs`). A level far below σ², which the grid re σ² could not hold,
  scores next to nothing on bare noise, so a story bridges a gap for nothing wherever a neighbor's leak raises σ²; scored as the bottom
  it costs what it did (with `level_noise_bottom` 0 and the leak bound on, a keyed neighbor +12 dB re wanted 100 Hz away and a weaker caller 60 Hz from a
  stronger read worse: `BenchRun.SegmentalReadsPastAStrongNeighborBehindTheNarrowerFiltersSidelobes`, `EngineCopies.TwoCallersKeyingAtOnceKeepTheirTracks`).
- **Walk against Doppler.** The Doppler's own rate at f_D = 3.5 Hz near the rms level is 1.4 nepers per √s (Butterworth; derived). The walk is larger
  because a random walk's variance grows as lag and a smooth level's as lag². Since text-fast-1 the walk and the frame follow the
  spread measured on the channel (below, "The channel's tail and the walk set by the Doppler spread").

**Provenance.** Grid range and step, frame, jump rate, look-ahead and commit: heuristics; CER does not change from 0.085 to 1.5 s of look-ahead, since the walk
forgets within about 0.1 s (measured). Walk 4.8 nepers per √s and key rate 30 s⁻¹: heuristics chosen by measurement; the walk trades fading against steady
signals and 4.8 sits at the fading end (`docs/decision-log.md`, 2026-10-30). f = 0.1: heuristic chosen by measurement (the log, 2026-10-31; 0.02 reads flutter badly at
strong levels, 0.2 costs the low group and fast speeds). The belief threshold 10⁻⁴ and the 8 groups: heuristics that bound the edges' cost when the belief is broad.
The level-dependent walk (a variant, off): +20 and +40 dB S₅₀₀ re F are heuristics, where the strong stations of VE3NEA's conditions
stand; W_h tried at 10 and 14 nepers per √s; not the default, pending its whole-set runs (measurements: decision log, 2026-11-21).
The steady regime (slow-weak-1; `docs/decision-log.md`, 2026-11-27). *The diagnosis:* on DEV2 seed 1's slice (292 recordings,
oracle path) A2 below 20 WPM read 0.02% CER without spaces at 2 dB S₅₀₀ and above and 45.0% below, every edit of those below
2 dB S₅₀₀ (−8 to −4.6 dB S₅₀₀; 45 of 208 signals read 3 characters or fewer, the no-signal story winning); by S₅₀₀ 5% at −2 dB S₅₀₀,
47% at −4 dB S₅₀₀, 93% at −6 dB S₅₀₀. Not the speed grid, element lengths, first words, word spaces or onsets: a slower walk alone mends
most of it. In energy per dot, E/N₀ = S₅₀₀ × 500 Hz × 1.2 s / WPM, the 50% point lay at about +12.5 dB on S2 (10 to 13 WPM) and
about +11.3 dB on A2 at all speeds, where e04 narrow's lay at about +8.8 dB and +9.6 dB (d3-ext-1, the same scorer): the decoder was
not invariant to the time base, since the walk of 4.8 nepers/√s holds a level for a fixed time, not a fixed number of dots, and
a slow weak sender's dots each carry the evidence of several frames. A walk of 1.2 or 0.3 nepers/√s for every channel read A2 below
20 WPM and 2 dB S₅₀₀ at 23.1% and 17.5%, S2 16.7% and 15.1% (from 24.0%), the slice 8.08% and 7.69% (from 10.00%), but B2 at
f_D ≥ 2 Hz 23.7% and 30.4% (from 20.8%): the walk's old trade between fading and steady signals, which a second regime takes
apart. With it (W_s 0.3, r 0.1 s⁻¹) A2 below 20 WPM and 2 dB S₅₀₀ read 17.5%, S2 15.1%, B2 18.0% (from 18.9%; at f_D ≥ 2 Hz 22.1%), the
slice 7.58%; r = 1 s⁻¹ 7.59%, B2 17.5% (at f_D ≥ 2 Hz 21.2%), E2 48.7% against 46.8% (1 377 symbols); W_s 0.15 read 18.2% against
0.3's 18.6% on 11 of the A2 recordings, not pursued. With the regime (r = 1 s⁻¹) the 50% point in E/N₀ per dot moves to about +10.5 dB on S2 and +10.3 dB on A2 (seed 1's slice, interpolated between bins 2 dB wide in E/N₀ per dot), against e04 narrow's +8.8 and +9.6 dB: e04 keeps about 1.7 dB on the slow senders near threshold. W_s and r are heuristics by measurement on tuning material. They are in seconds, not dits, for a stated physical reason: they describe the path's level (how fast fading changes a carrier's amplitude, a time scale set by the Doppler spread in Hz, whatever the sender's speed), as the fading walk and the Doppler's walk are; the values themselves are not derived from it; the held-out
runs are in the decision log. The look-ahead's measurement above was made with the walk alone and not repeated with the
regime, whose memory is seconds (an untested limit).

### Running sums, search and scores (segmental)

**Derivations.**
- **The windows.** s₄ = −8 × 10⁻⁴ and s₁₁ = 1.0023, so a claimed edge shows from sample 5 and is complete at 11; taking s as 0 and 1 outside is a derived
  approximation, no error seen to +60 dB S₅₀₀ (measured).
- **The merge.** Given the shared evidence and a next element of at least 6 samples, a story's future depends on its past only through (j, speed, node, kind), so
  merging on them at j is exact. Below 6 samples the score reads only the pair of edges, and the correction carries it. That three edges overlap, above 100 WPM, is not modeled.
- **The over's tail.** 6 samples separate a fall's window from a next rise's so each sample is counted once (test `SegmentalSearch.AWindowIsNeverCountedTwiceAcrossAnOversEnd`).
  An over cannot follow its end by under 16 ms, which no sender does.
- **The horizon.** Pruning on evidence through j + 10 alone dropped every gap one sample before its true rise once the level was high (stage 1: CER above 3 at +20 dB S₅₀₀): an
  element cannot be charged for an edge it has not claimed yet whose evidence stands inside the horizon. This is the viterbi review's merge finding in another form.
- **Why no newborn.** The backward message gives a new over its level, at 170.7 ms or more of look-ahead.

**Is the approximation defensible?** The four reasons of section 8e say what it is. Whether it serves is measured: `docs/decision-log.md` and the results records. The evidence's lag, not the
text's, is at most 0.387 s at m = 1: 0.34 s for the level and 17 samples for the search (derived). A publisher reading the best story at 0.75 s behind reads the final text's CER (measured; the log, 2026-10-31); the live publisher (A.9b) sends sooner and corrects.

**Arithmetic.** The level filter and the evidence take about 180 exp and 150 ln I₀ per sample, so these are plain tables and polynomials (`segmental/fast_math.hpp`), the same formulas on every compiler; the tables are filled at start from the C library and differ in low bits between MSVC and glibc, and `real30` and `live2` read the same text on both (measured): exp_neg(y), y ≤ 0, by a table of 2^(i/32) and a cubic, relative error 6 × 10⁻¹⁰ (r⁴/24, |r| ≤ ln 2 / 64; derived), 0 below −40 nats, under the rounding of a sum that holds a term of 1 (e⁻⁴⁰ = 4 × 10⁻¹⁸ against 2⁻⁵³; derived); log(x) by a table of 256 mantissas and a cubic, absolute error 4 × 10⁻¹² nats (derived); ln I₀(x) by linear interpolation at steps of 1/64 below 32, absolute error 1.6 × 10⁻⁵ nats (h²/8 × |f″|, |f″| ≤ 0.5; derived), and the asymptotic series to x⁻³ above. A float at 100 nats, how x_k(l) is held, has a step of 7.6 × 10⁻⁶ nats. On the oracle path of the slice of the test set every signal's text came out the same as with the C library's (6 154 of 6 154).

**The search's bookkeeping.** A fist's lengths stand in one row (`ModelTables::FistRow`); gaps and marks stand in two lists, since a mark's slot's parent is always a gap and a gap's a mark; a birth's ends are tabled by length; a slot is 16 bytes. These change nothing read: 6 154 of 6 154 signals the same. The ceiling's 1 500th score is found by a sampled bracket (64 sorted samples, ±6 places) and a partial sort of the few inside it, with a partial sort of all on a miss (0.05% of calls) or a NaN: the same value as a full partial sort (`cpu-3`); FFT plans are kept per thread and length; the level filter's exponentials and three-tap passes run two at a time (SSE2), the same operations in the same order, tested bit for bit (`cpu-3`, `cpu-4`). None changes a decoded symbol.

**An unproven track's ceiling (variant, off; `cpu-4`).** `unproven_ceiling` > 0 lowers the widest filter's ceiling to that many elements, and the narrower filters' to at most it, while the engine's track judge has not proven the track (`Decoder::set_track_proven`; detector's path only, an oracle channel is never judged). Why it exists: on real 40 m (600 s) 45% of the decoder's CPU went to tracks retired unproven, at 8.8 ms per channel-second against 6.1 for proven ones (Linux build server, one thread). Why off: at 300 the review measured 47 calls lost and 57 gained of D1a's 3 075 under flat totals, with later first reports (34 against 21 beyond 30 s): too much churn for 13% of the decoder's CPU.

**Provenance.** Beam 15 nats: a heuristic set by measurement (the log). `duration_z_max` = 4: heuristic. Ceiling 1 500, the stretched story's +4 nats, `open_spacing_dots` 0.125: heuristics chosen by measurement on a slice of the test set's seed 1 (a fifth of A2, all of C2, E2, I2) and on real 40 m, whose list held at 20 calls; settings tried and what they cost: `docs/decision-log.md`, 2026-11-01. The over's tail: 6 samples, the
windows' length. Everything shared with viterbi: A.8d.

### Limitations (segmental)

These are the model's and, except where said, the viterbi decoder's too. The white-noise test set shows few of them. Measurements: `docs/decision-log.md` and the results records.

- **Close neighbors.** The model has one station per stream, and the belief follows whichever carrier is up. A neighbor's mark in the wanted station's gap scores as key-down, and the same story bridges the gap. The narrower filters keep out a neighbor outside their band. The leak floor below keeps a neighbor's leak from scoring as keying once it stands above the hiss. What stays (levels in dB re the wanted station's key-down power; scores in the results records): a neighbor at or below the wanted station's level inside about 60 Hz, at every level; neighbors +10 dB re wanted at about 80 Hz (0.54, from 0.74), and +12 dB re wanted at 60 to 100 Hz in part, by cell; neighbors far stronger, as +44 dB re wanted 200 to 300 Hz away, and +20 dB re wanted at 150 Hz; a steady carrier +10 dB and stronger inside the channel, where the whole text is lost at every setting tried. A very strong neighbor at 250 Hz writes false dots, believed to be its key clicks (not isolated). On the detector's path the detector sets part of the limit. Since `det-1` a station 60 Hz from a keyed neighbor at +10 or +20 dB re wanted gets a track (at +20 dB its channel then reads the neighbor's text), where on 23.4 Hz bins, a peak the maximum within ±47 Hz, it got none (CER 1.000 with any filter). It still gets none 60 Hz from a neighbor at +30 dB re wanted, 100 Hz from +30 or +40 dB, and 150 Hz from +40 dB (at +30 dB, 150 Hz, it does): the neighbor's skirt and keying sidebands make it fail the prominence or sideband test (A.6, whose own limitation, on the test set's cells, puts the 60 Hz edge at +20 dB). Measured by review 8 on 48 kHz signals, wanted +15 dB S500, one case each. A neighbor 30 dB below the wanted station, 60 Hz away, can still fill its word gaps (K9ZZ at +45 dB S500 read "K9ZZQ9ZZ" for "K9ZZ K9ZZ", the same review). Untried: a second carrier in the level filter, the neighbor's beat in the complex samples, subtracting a neighbor's track. Viterbi, one width, is worse here.
- **Letter and word gaps stretch together** (segmental only). A stretch scales both by g, so their ratio is always 7/3. A sender whose ratio is another, as VE3NEA's hand style (letter gaps 4.48 dots, word gaps 7.39 dots, ratio 1.65), lies between stretches: at g = 1 his long letter gaps read as word spaces (C2's hand style holds 10 481 of DEV2 seed 1's slice's 13 523 C2 space edits on main), at g = 1.61 his word gaps as letter gaps. The change of spacing (A.8e, "Fists") is kept from g = 1 by default for this reason, not fixed. Letter and word gap units taken apart (the standard practice of estimating each gap class from its own durations) is the open fix (`docs/backlog.md`). So a story read at standard spacing at its over's start, or that steps down to it partway through, keeps it to the over's end: W1AW's 13 WPM passage of 2026-11-25 on 80 m, whose spacing moves from g = 1.3 to 2.2 within the passage, still adds 67 word spaces. The change also waits for a gap that argues for it by 1 nat: a letter gap read as a word gap at the old stretch is only about 0.8 nats worse, so the first word after a change may read letter by letter (`SegmentalSearch.FollowsASenderWhoChangesHisSpacingWithoutPausing`).
- **A neighbor after the drop.** A neighbor arriving after the narrower streams are dropped (from 10 s of age) is read at the widest filter alone, for the channel's life.
- **One stream's whole text.** Stories do not cross between streams (one sample of time mismatch is hundreds of nats at +20 dB S₅₀₀, so no joint search can prune across widths), and a QSO whose stations need different widths reads at the better over the whole track. A long track whose conditions change keeps its early leader unless another earns 120 nats more. Around 40 Hz at 0 dB re wanted a short text can fall either side.
- **A narrower filter off frequency.** The channel follows the detector's frequency, which may be up to half a bin off a station (A.7); no fine estimate corrects it, and a narrower filter pays more for it. Oracle scores do not show this.
- **Memory.** About 2.2 MB a track (measured, Linux: 658 MB at 300 tracks; 549 MB before `fast-4`; 459 MB without the spacing's tables, which a long-lived track touches nearly in full, about 0.7 MB). The margins' variant adds about 1 MB a track ("Margins" below). text-fast-1 adds 72 KB a stream (the tail's counts and wholes, 8 192 each), 152 KB more with a tail (the prefixes of 1 024 claims), 60 KB with the fast walk (its two matrices; derived). The weights (text-weight-1) add 104 fists to the 276 of the two streams, so the slot and spacing tables, which scale with the fists, by 38%: about 0.5 MB a long-lived track (derived from the spacing's 0.7 MB); weights at every stretch would add 552 fists, 5.3 times that. Measured: 298.6 to 365.9 MB at peak on a 2017 recording's detector path (KC2LRC-1, one thread). The precise fist (weak-fist-1) adds 276 fists more (178 + 98) to the 380, 73%: about 1.3 MB a long-lived track by the same reckoning; measured at peak on four real recordings of 2026-11-17 to 11-24 (kz4ap-calls, one thread, the Linux machine), 299 to 433 MB on main against 433 to 566 MB, +108 to +149 MB (+28% to +45%).
- **Impulses inflate the hiss.** The hiss averages each bin's power over time, so a burst counts by its mean, and N₀ reads high after it. Using the channel's floor alone would not save it: the hiss would stop reading high and every
  burst would become a mark, so the inflated hiss is hiding insertions. A blanker before the channelizer, then a median over time in the hiss, is the unverified fix.
- **A tune-up writes T's** (segmental only). Each element ends at its longest length, so a carrier held past 2.3 s (a dash at the slowest speed) ends every story's mark and writes a T about every 2.3 s (`search.cpp`, the prune by
  length). The channel's floor reduces this by reading a long carrier as noise.
- **A long carrier reads as noise** (segmental only). A key-down held over 90% of the 5 s window raises the floor to the carrier, and it fades from the text.
- **The first second has no floor.** Behind a receiver's filter a few false symbols appear before the floor is first in, at 1.056 s.
- **The weight is one number per over** (segmental only). A sender whose weight changes within an over pays a rescue. Negative weights (light keying) are not on the grid: such a sender is read at w = 0 or by a shorter dot (ear02, fitted at about −0.16 dot, reads as before); −0.2 read VE3NEA's hand style better and his paddle worse. The dash-to-dot ratio is not a parameter: a ratio other than 3 (VE3NEA's hand style, 4.5) is read through the weight and the σ alone. A weight gives a story more ways to fit, so on a well-sent signal near a gap's boundary a weighted reading can win where the weightless one was right (the paddle cost above).
- **The precise fist's narrower boundary** (segmental only; weak-fist-1). Under the precise fist an element gap of more than about 1.44 dots reads as a letter gap (1.73 under the loose one), so whatever moves an edge by a few tenths of a dot without a measured tail splits letters there: deep fast fading at high levels, or a weighted keyer (the precise fist is at weight 0 only; such a sender pays the misfit or is read loose). Letter gaps as short as an element gap are read by neither fist (ear06's THE as 6E at 1.1 to 1.2 dots; AS as `<AS>` at 1.40): only a text model above the letter could. A precise story broken by fading may go on at g = 1 by a rescue and read a Farnsworth sender's letter gaps as word spaces to the over's end (+57 to +76 spaces on W1AW's auroral 10 WPM passage with a tail of 0.05 or none; the tail of 0.1 and the tail rule hold it on the measured passages, not in general). The tail rule is sticky and per stream: a channel whose tail was once on reads loose to its end.
- **DEV2's S2 and I2 under the precise fist** (weak-fist-1). S2 (A2's cell-5 signals stretched to half speed, the energy per dot kept, so 3 dB lower in S₅₀₀) reads a little worse on both seeds (+178 and +62 edits of about 67 000) while the A2 signals it copies read better (at −5 and −4 dB S₅₀₀ in S2's terms, seed 1, S2 1 919 to 2 034 and 935 to 1 013 edits where its sources go 867 to 589 and 371 to 222): the gain near threshold does not carry over to the slower timeline. The widest stream alone shows it too (one signal 69 to 95 edits), and raising both ceilings changes nothing: *not explained*. Since slow-weak-1 the larger part of S2's loss is explained: with one walk the level filter held a level for a fixed time, not a fixed number of dots, so a sender at half the speed and the same energy per dot read worse (A.8e Provenance, the steady regime); S2 on seed 1's slice 24.0% to 15.1% CER without spaces. Whether the precise fist's small S2 cost has the same cause was not traced. I2 on seed 2 adds 169 space edits while its edits without spaces fall 285 to 86: on I2-farnsworth-o3-3-s2 (18.6 WPM characters, 12.2 WPM overall, g ≈ 2.4) three signals read every letter gap as a word space, the story precise at g = 1 for the whole track where main's is loose at g = 2.59 (traced); a beam of 25 nats or `gap_stretch_prior` 0.01 restores main's reading and the ceilings do not, so the precise story's stretched twin falls out of the 15-nat beam after its birth where the loose one does not; why is *not explained*.
- **The steady regime** (slow-weak-1). It holds a level for seconds, not a number of dots, so time-base invariance is only nearer: S2 still reads worse than the A2 signals it copies, and e04 narrow's 50% point near threshold still lies below ours (A.8e Provenance). Costs measured on seed 1's slice, by signal: I2 (Farnsworth) 0.16% to 0.51% CER without spaces, near threshold at about 30 WPM (2.7 to 3.8 dB S₅₀₀: two dots read as a dash, I as T, S as N), and its space edits up, signals whose letter gaps all read as word spaces (the precise fist's stretched twin lost, as under "DEV2's S2 and I2" above); E2 45.8% to 48.7% (1 377 symbols); B2 at f_D ≥ 2 Hz 20.8% to 21.2%. Held out on seed 2's slice: I2 0.13% to 0.38%, E2 76.6% to 84.7% (1 369 symbols), G2 0.28% to 0.62%; the neighbor cases of E2 were not traced. W1AW (D2), ordinary nights pooled, 248 to 267 edits with spaces, 144 to 159 without, nearly all in the faded 5 WPM passage of 2026-11-24 on 40 m (21 to 41: more garbles in its fade and a run of letter gaps read as word spaces), not traced further. At 3 Hz the steady regime with the jump explains a fading carrier at +10 dB S₅₀₀ about as well as the fading walk (0.997 steady, measured at r = 0.1 s⁻¹, not the default 1 s⁻¹) (`LevelEvidence.ASteadyCarrierIsTakenAsSteadyAndAFadingOneIsNot` uses 10 Hz). CPU: the level filter's per-sample and backward loops run twice (the emission once); on four real recordings (kz4ap-calls, the Linux machine, one thread a process) decoder 6.42 to 7.64 ms per channel-second, on 17% more channel-seconds, the tracks living longer (decision log), so the decoder's CPU per stream-hour rose 39%. *Tracks live longer* (the review of slow-weak-1; real recordings, kz4ap-calls, no list): quiet ends 14 731 to 13 623, text events +12.5%; matched by birth, tracks the walk alone retired as quiet or not Morse now live to fade or merge, writing noise-like text (O, 0, T, M runs on carriers near the center, as the receiver's DC spur), and on the generated contest the text a channel writes more than 10 s after its station's last burst, a neighbor 40 to 200 Hz away keying, rose 193 to 495 characters. On white noise alone the story earns nothing either way (an experiment: −2.5 to +1.7 nats per 8 s after a station stops, the quiet bar 40 nats). The judge's evidence is the story S and the free key F, both on the regime-summed belief, so the regime's sharper level makes a carrier's wander and a neighbor's leak earn as keying. The variant `judge_fading_only` (above) restores the quiet ends (14 807) and two thirds of the extra channel-seconds but few of the extra calls (decision log): the extra noise-like calls come mostly from text the walk alone also wrote, repeated more often. The look-ahead (16 frames) was not re-measured with it. The margins variant (off) was not re-examined: with the regime a strong station's letters stood at the ceiling 13 of 37 (`SegmentalMargins` runs with the walk alone). Four counterfactual tests (the impulse blanker's click train, the copies' own-power condition, the taper's control, the margins) no longer fail without their feature under the regime and are run with the walk alone.
- **Each stream keeps its own tail rule** (`Search::Impl::tail_seen`). A stream whose tail has been on gives its weight-0 loose births back −ln(1 − π_p) = 0.69 nats an over, so its S − F gains that much an over on a stream that has not; against the 120 nats a narrower stream must stand above the leader, that alone could change the leader after about 174 overs (derived; not tested).
- **Farnsworth spacing** is in the state (segmental only; viterbi: A.8d). A sender whose gaps change within an over pays a rescue, and a stretch costs 8.0 nats once per over, so a short Farnsworth over reads word spaces until that is earned back. Letter and word gaps stretch alike, by ARRL's rule; a sender who stretches only one pays the misfit on the other.
- **The symbol prior agrees with the generator.** The on-air table is the one the filler text is drawn from; p_w is that text's mean word length and q the development set's count. Any CER on this text is therefore an upper estimate of what the
  prior gives on the air. Real text will sit somewhere between. Both decoders read the same prior.
- **The whole text's readout is uncosted.** `best_text` walks the whole chain, at the channel's end, at a change of stream, and when more than 64 symbols came in one period. Text costs 40 bytes per symbol, 0.3 MB per hour of continuous sending, unbounded until the channel closes.
- **Short deep fades at high levels** (VE3NEA's conditions, f_D = 3 Hz). A fade to 20 to 30 dB below the mark's level (dB re its
  key-down power) lasting 10 to 20 ms inside a mark is, at +40 dB S₅₀₀ and above, cheaper as a short gap than as a mark: each fade
  sample pays the belief's distance (about 10 nats a sample when the fade stands 20 dB below the level the belief holds, dB re that
  level, the belief ±4.3 dB re its center), its frame's belief coming from its neighbors, while the gap's story pays its
  prior once and the short element's template dips as the fade does. A hand-keyed 7-dot dash reads as two dashes (T as M). A weight above 0 makes it more so: its element gap's median (1 − w)T_s, its length shifted down by wT_s, lets a short fade pass for an element gap (hand at 3 Hz from +17.78 dB S₅₀₀ +0.001 to +0.006 with the weights; measured by the review of text-weight-1: one mark read as two elements, single-character substitutions that split one mark into two elements, 395 to 514, and one character read as four or as two, +80 and +30). After
  text-level-1 CER on the port of his generator stood at 0.073 to 0.083 for hand and 0.045 to 0.052 for paddle from +17.78 to +57.78 dB
  S₅₀₀; with the walk set by the Doppler spread (text-fast-1) at 0.023 to 0.033 and 0.019 to 0.028 (DeepCW 0.075 to 0.039 and 0.070 to
  0.020). f = 0.2 about halved it there (two recordings of each style) but costs A2, B2, C2 and F2 (decision log, 2026-11-21); the
  envelope cannot tell the two apart, the phase can (a Rayleigh null turns the phase, a key-up does not). Backlog.
- **σ² rounded to the nearest step** (text-level-1). On the floor z is taken at F × 10^(1.5 d / 10), d the nearest whole step
  (exact form, "The level on the floor"), which stands up to 0.75 dB re σ² below σ² itself, so below the leak floor 10^(0.3) L when
  that sets σ²: a neighbor's leak is then scored against up to 0.75 dB less noise than the +3 dB re the leak asks for. On the 2017
  recording KC2LRC-2 the caller K4RUM, 73 Hz from a run station, loses its text there and with it its call (window-confirmed calls
  200 to 199; traced by the independent review). Two alternatives keep K4RUM, measured by that review: σ² rounded up (d = ⌈s⌉, never
  below σ²), and z taken at the true σ² with only the tables' shift rounded; both cost E2 more than the nearest does, +0.0078 and
  +0.0096 against main where the nearest costs +0.0044 (DEV2 seed 1, oracle path; decision log, 2026-11-21). So the nearest stays,
  one confirmed call of the 2017 set's 200 against E2. E2's cost against main is not explained by the rounding: neither alternative,
  each of which keeps z's noise at or above σ², reads it better, and its cause is not known. Finer shifts (between table rows, or
  0.5 dB sub-steps): backlog.
- **The level is not bound to a story.** Nothing charges a drop inside a mark, and a new over pays nothing for its level (section 8e). Near threshold this reads better than viterbi; viterbi reads a little better from about +2 to +5 dB S₅₀₀, at +20 dB S₅₀₀
  with f_D = 3.5 Hz, and from about 60 WPM up.
- **Three overlapping edges** (above 100 WPM) are not modeled; 95 WPM reads with a small error.
- **Long life.** Scores are absolute, in doubles, and C falls or rises without bound: at +60 dB S₅₀₀ a double's step reaches 0.1 nats after about 21 days of continuous sending (derived). Boundary stamps wrap at 2³⁰ − 1 boundaries, 33 days (derived).
- **Settings accepted and ignored.** The model's fields that segmental does not read (`level_min_db`, `level_max_db`, `quadrature_order`, the newborn's and the amplitude's).

**Fixed at this commit** (findings of the independent review of commit 5aeb081, numbered F1 to F10; `docs/decision-log.md`, 2026-10-31): F1 (the channel's floor), F5 (f = 0.1), F6 (one extreme sample deafening a channel), F8 (false letters above +80 dB S₅₀₀, the float fix).

### The channel's tail and the walk set by the Doppler spread (segmental; text-fast-1, text-tail-2)

**Exact form: the tail** (`EchoEstimator`, `LevelEvidence::set_echo`, `RunningSums::tail`). Per stream, each sample's e² and the floor
F (`ChannelFloor`, not the leak floor) go to the estimator before `LevelEvidence::push`. A run is the samples with e² > 10^(1.0) F
(`echo_run_db`), kept to 4 096 samples. At its end, if it holds at least ⌈32 ms / Δ⌉ samples (`echo_min_run_s`; 12 at m = 1) and
its median M is at least 10^(1.0) × the floor at its middle sample (`echo_level_min_db`), M̄ ← μM̄ + (1 − μ)M (FS², the first such
run's M to start; μ = e^(−1/20), `echo_level_runs`); if M is at least 10^(2.0) × that floor (`echo_min_db`), the profile starts at the run's last sample with e² ≥ M/4 and takes (e² − F)/M at that
sample and each later one until a sample starts the next run or span = 11 + P − h samples are taken, P = min(18, ⌊48 ms / Δ⌋)
positions (`echo_max_s`; 18 at m = 1, 6 at m = 3), h the last m with 1 − s_m ≥ 0.5 (7 at m = 1, 6 at m = 3; derived from the
template). Each closed profile enters, with memory λ = e^(−1/200) per run (`echo_memory_runs`) and for the positions it reached, the
sums S[q] ← λS + (e² − F)/M, N[q] ← λN + 1, and (text-tail-2) P[q] ← λP + (e² − F), Σ_M[q] ← λΣ_M + M. Once the memory's weight Σλⁱ
reaches 30 runs (`echo_min_runs`; at the 33rd strong run) the shape is made, and again at every 10th run after (echo_min_runs / 3):
A[q] = S[q]/N[q] where N[q] ≥ 10, else 0; on if A[11 − h] ≥ 10^(−1.5) (`echo_on_db`), for q = 0, 1, … while A[11 + q − h] ≥ 10^(−2.5)
(`echo_end_db`), at most P, the tail g_(11+q) = P[11 + q − h] / Σ_M[11 + q − h] (`echo_absolute` 1, the default), or A[11 + q − h]
(`echo_absolute` 0, text-fast-1's form); the fall window's six positions take g at 11 − h. A new shape goes to `set_echo` at once,
and M̄ to `LevelEvidence::set_echo_level` before every sample; `push` keeps M̄/σ² per sample, σ² as the sample's z is taken.
*Absolute* (the default): per sample k and group of levels i (the edges' 8 groups), the tail's level re σ² is L_i = min(M̄/σ²,
κ r_i²), r_i² = a_i²/σ² the group's own and κ = 10^(0.6) (`echo_level_margin_db` 6; 1 000 or more leaves the bound out), and ρ_q,i =
g_(11+q) L_i; in the fall's window d_i = the nearest whole number to 10 log₁₀(1 + ρ_0,i) / 1.5 dB (none for ρ₀ < 10^(0.075) − 1 =
0.1885), the plain fall table read at level l − shift − d_i (at most down to the table's first index, the grid's bottom re σ² with
`level_noise_bottom`) with z' = z 10^(−0.075 d_i), less w ln 10^(0.15 d_i); and T_k[q] = ln Σ_i p_i exp(w(z²ρ_q,i/(1 + ρ_q,i) − ln(1 +
ρ_q,i))) (without the bound one value, w(z²ρ_q/(1 + ρ_q) − ln(1 + ρ_q)), ρ_q = g_(11+q) M̄/σ²). *Proportional* (`echo_absolute` 0): per table level i (r_i² = a_i²/σ², the grid's index with the
tables' shift), the fall's terms `LevelTables::make_term`(r_i², 1 − s_m, f′², v_m + g₁₁) in place of the tables' fall terms, and
for each tail position q, ρ = g_(11+q) r_i², floats ρ/(1 + ρ) and ln(1 + ρ); `commit_frame` computes T_k[q] = ln Σ_groups
p_g exp(w(z² ρ_g/(1 + ρ_g) − ln(1 + ρ_g))) over the same 8 groups of levels as the edges. Either way `RunningSums::push` adds T_k[q]
to the prefix of the fall claimed at k − 11 − q at its q-th position (a claim whose earlier position was not pushed, after a shape
changed its length, takes no more) and keeps, per sample, the positions pushed with it. `tail(i, n)` reads the prefix (the last
1 024 claims) or, past the positions pushed, their whole (the last 8 192); `tail_length(i)` the positions pushed with sample i + 11
(text-tail-2). With the tail off nothing is pushed and every tail reads 0.

**Exact form: the tail in the search** (`search.cpp`). A gap that started at i, at boundary j, length L = j − i: ended (L ≥ 6) at
base + tail(i, L − 6); partial at base + survival + reach, the reach max(tail(i, L + 6), max over d of [gap_reach_at(d) + tail(i, L
+ d − 6)]), d from max(1, 6 − L) to 6 (going on through the horizon, or ending at j + d), or gap_reach_from + tail(i, filled) once L −
5 ≥ the positions filled; a gap that starts at j: gap_reach_new + (that reach at L = 0 less gap_reach_new). An over's end at j goes to
the no-signal story at j + D, D = max(6, n + 6), n = `tail_length(j)`, the tail positions of the fall claimed at j (text-tail-2;
before, those of the last sample pushed), paying D ln(1 − P), and there adds
tail(j, 18); two ends due at one boundary keep the better (both with their tails so far). The ring of over's ends has 25 places.

**Exact form: the walk** (`DopplerEstimator`, `SegmentalDecoder::update_walk`, `LevelEvidence::set_walk`). On the widest
stream only, each envelope sample's complex y and F: a run is |y|² > 10 F (`echo_run_db`), kept to 4 096 samples. At its end, M its
median |y|²; in each stretch of consecutive samples with |y|² ≥ M/10, from 3 samples inside each end (`doppler_end_guard_s` 8 ms),
every k with a partner 8 samples on gives, at each lag τ = 3 … 8 samples (8 to 21.33 ms at m = 1), C(τ) += y_(k+τ) y*_k − F ρ_n(τ),
P₀(τ) += |y_k|² − F, P₁(τ) += |y_(k+τ)|² − F, ρ_n the front filter's noise correlation (`OutputNoise::rho`: 0.367, 0.138, 0.014, 0 at 3
to 6 samples, 0 beyond; derived). If any pair, the estimator keeps each lag's C, P₀, P₁, the run's own |C(8)| summed, and the runs'
level 10 log₁₀(M / F at the run's middle), with memory e^(−1/100) per run (`doppler_memory_runs`); |ρ(τ)| = |C(τ)| / √(P₀P₁),
f_D = 2√(−ln |ρ(8)| / (2π²)) / 21.33 ms (0 at |ρ| ≥ 1), and the same from the runs' own |C(8)| summed in place of |C(8)|, f_D,runs.
At the end of every run it takes, once its weight reaches 20 runs (`doppler_min_runs`): fast if the level ≥ 18.3 dB re F
(`doppler_min_db`), f_D ≥ 3 Hz (`doppler_fast_hz`; 2.5 Hz, `doppler_slow_hz`, while fast), ln |ρ(8)| / ln |ρ(τ)| within 0.4 to 1.6
(`doppler_shape_lo`, `doppler_shape_hi`) times (8/τ)² at τ = 3 … 7, and f_D,runs ≥ 0.5 f_D (`doppler_min_runs_ratio`);
W = clamp(1.4 f_D, 4.8, 20) nepers/√s (`doppler_walk_per_hz`, `level_walk_nepers_per_sqrt_s`, `doppler_walk_max`, refused below
the walk). With the variant `doppler_hold_frames` 1 (off) the frames are short only once a stream's tail is decided (its first shape made)
or the runs' level is under `echo_min_db`. Every stream is told when the mode or the frames' decision changes, or when W differs by 0.5 or more from the W it was
told, which it then takes whole. (Before the review of text-fast-1 the run count's weight, converging to 100.5, stopped the updates
after about 3 250 runs; now each run taken is one.)

**Exact form: frames and blocks** (`LevelEvidence`). A frame is the largest whole share of level_frame_s's samples within
level_fast_frame_s (10.67 ms): 4 samples at m = 1, 1 sample (8 ms) at m = 3. Frames make blocks: slow_block = level_frame_s / frame (2
at m = 1, 3 at m = 3) while slow, and 1 while fast unless the stream's tail is on. The level is held over a block; at a block's end it
steps by the configured walk (kind 1: 25 three-tap passes, as before), by the fast walk over one frame (kind 2) or over level_frame_s
(kind 3), each a dense matrix K[to][from] of a Gaussian of W √(T) / 0.1727 grid steps, T the frame's or level_frame_s's length, folded
at both ends (the method of images) and normalized per column; the jump at 0.05 s⁻¹ × the block's length. A mode asked for takes
effect at the next block. Per frame the ring keeps its block's first frame and the step at its end; a frame's belief is (forward into its
block's first frame) × (backward into its block's end), its block's samples left out, as the 21.33 ms frame was. Look-ahead and commit
are the same in samples (16 and 16 frames of 4 samples). While slow the evidence is the old one to the bit (test
`LevelEvidence.ShortFramesJoinedIntoBlocksScoreAsTheLongFrame`).

**Derivations.**
- *The tail's likelihood.* A diffuse or scattered path, Rayleigh-faded and incoherent with the mark (measured on the clips: the
  coherence of y after the fall with y 2 ms before it is 0.94 at the fall, 0.24 at 10 ms), adds a zero-mean complex Gaussian of power
  g a² to the noise: the sample's density ratio against noise alone is (1/(1 + ρ)) e^(−z²/(1+ρ)) / e^(−z²), whose log is z²ρ/(1 + ρ) −
  ln(1 + ρ), tempered by w as every sample's (derived). In the fall's window the same power is noise added to the Rician term's variance.
- *An absolute tail* (text-tail-2). On the owner's clips the tail's power hardly follows the mark before it: gap power against the
  mark's level, 0.06 to 0.24 dB per dB (measured, `build/st-1/ana/tailfade.txt`, git-ignored), as a diffuse scatter whose paths fade
  apart from the direct one gives. So its power is taken as g M̄, M̄ a slow mark level, the same at every level of the belief within its
  bound (next item); the
  likelihood is the one above with ρ = g M̄/σ². For g, a tail of constant power T behind marks of varying M gives a mean of the ratios
  T·mean(1/M) ≥ T/mean(M) (Jensen), the faded marks' tails weighed up; the ratio of the means, ΣT/ΣM, is T re the mean mark, which
  M̄ ≈ mean(M) turns back into T (derived). In the fall's window the noise σ²(1 + ρ) is taken in whole grid steps as a σ² above the
  floor is: the Rician term at r'² = r²/(1 + ρ') and z' = z/√(1 + ρ'), less ln(1 + ρ'), is the density at noise σ²(1 + ρ') in z's
    units (derived); taking ρ' = 10^(0.15 d) − 1, within ±0.75 dB of 1 + ρ, for ρ is an approximation (heuristic), which leaves the
  fall's window without a tail for ρ₀ < 0.1885.
- *The tail is its station's* (review of text-tail-2). A scattered tail does not follow the direct path's fast fading, but it scales
  with the transmitter's power and path: the level it follows is the station's now keying, not the stream's. With M̄ the strong runs'
  alone (+20 dB re F, 30 runs), a weaker station after a strong one, or callers between a run station's turns, took the strong
  station's tail, 10 to 24 dB above their own marks, and their marks read as a dit and a tail: rows of E's (the review's channels,
  CER 0.62 to 4.96 and 0 to 2 of 4 calls; the proportional form 0 and 4 of 4). So M̄ follows every run from the run threshold, +10 dB
  re F, with a memory of 20 runs, and each level hypothesis takes the tail at most κ above its own a²: a fade of up to κ keeps the
  station's tail, a new station's first runs take at most κ g a² (heuristic; κ = 6 dB the largest that reads the review's channels as
  the proportional form does, 8 dB does not, by measurement).
- *Why the over's end takes the fall's tail* (text-tail-2). The wait n + 6 keeps the birth's rise window past the tail of the fall
  at j; n must be that fall's. At the stream's end every boundary not yet searched (the commit lag, 170.7 to 338.7 ms) is searched
  after the flush's 17 samples of no evidence, pushed with no tail, so n read from the last sample pushed was 0: a mark the end cut
  off read as a row of one-sample E's 16 to 19 ms apart, each birth's rise window reading the last fall's tail again (clip03 cut to
  38 s, 37.74 to 37.94 s: seven E's; traced, and the test `SegmentalTail.AMarkCutOffByTheStreamsEndIsNotReadAsARowOfDots`).
- *Why the tail is read after the run's last −6 dB sample.* That sample is where the filtered mark's amplitude falls through half,
  the template's 1 − s_m = 0.5 between m = 7 and 8 at m = 1, so m − h counts from the claim (derived, to a sample).
- *Why an over's end waits n + 6 samples.* A birth at b has its rise window from b + 5; the tail's last sample is j + 10 + n: b ≥ j +
  n + 6 keeps every sample counted once (derived). Without it the over's end counted the next birth's first samples twice, about
  w z² ≈ 1 300 nats each at +30 dB S₅₀₀, and the clips read a 1-sample E every 7 samples (traced, a diagnostic build).
- *Why the gap's reach takes the tail along each way.* The reach adds to a gap's score the evidence through the horizon it can still
  reach; taking the tail's best and the next rise's best apart counts the next mark's samples twice (as tail and as mark), raises the
  beam's floor and cut the right stories (the clips read E and word spaces; traced). Taken together, the bound is that of one story.
- *f_D from |ρ|.* For a Gaussian Doppler spectrum of standard deviation σ_D the complex gain's correlation is exp(−2π²σ_D²τ²); f_D =
  2σ_D is Watterson's and DeepCW's width (the generator's notes). The pairs stay inside a mark: across a fall into a tail, another
  path's sample follows the mark's and takes |ρ| down in proportion to τ (on the clips kz4ap-fading's ln |ρ| is a straight line in τ
  over every pair of a run, f_D 9.1 and 9.9 Hz by the Gaussian fit; inside the marks the estimator reads about 4.6 Hz).
- *A spread or a beat.* For a smooth Doppler spectrum −ln |ρ(τ)| ≈ 2π²σ_D²τ² while |ρ| is near 1, exactly for a Gaussian one, so
  ln |ρ(8)| / ln |ρ(τ)| = (8/τ)² at every lag. A neighbor of relative power r and offset Δf inside the filter makes |ρ(τ)| = |1 + r
  e^(j2πΔfτ)| / (1 + r), ln |ρ| ≈ r (cos 2πΔfτ − 1) for small r: one ratio, at τ = 4, is 2(1 + cos 8πΔfΔ) and repeats every 93.75 Hz
  (the review). At all five lags 3 … 7 at once, within 0.4 to 1.6 of (8/τ)², a beat of r = 10⁻⁴ to 1 passes only within about 28 Hz of
  the wanted station, from 20 to 300 Hz (derived, computed every 0.5 Hz; past 300 Hz the filters leave nothing; 375 Hz, the sample rate,
  aliases to 0). The noise's correlation at the short lags is taken out of C, or it would read as the signal's.
- *A spread or stations taking turns.* A constant offset δ turns every product of a run by 2πδτ and leaves |C|; but a channel that
  holds a run station and his callers a few Hz apart sums their runs' products at different turns, which cancel as a spread's do (a
  Gaussian shape, since the offsets' spread is). Each run's own |C| summed is blind to the offsets: a spread reads 0.62 to 0.79 of the
  vector sum's f_D at 3 to 30 Hz (measured, the test's runs: the run's own sum keeps the part of the fading's turn within a run),
  stations taking turns about 0.
- *The fast walk as a matrix.* The three-tap passes needed for W = 20 over 10.67 ms are ⌈W²T/(2 step²)/0.33⌉ = 217 a frame against
  61 × 61 for the matrix (derived): a Gaussian of W √(T)/step steps (12 at W = 20) folded at the ends, where the passes approach the
  same Gaussian (binomial) one.

**Provenance.** All in `docs/decision-log.md`, 2026-11-21 (`text-fast-1`) and 2026-11-22 (`text-tail-2`).
- `echo_absolute` 1 by measurement (text-tail-2, with the review's bound), no-space CER, the over's end fixed in both: the owner's clips
  scored on their span, cut to 38 s 0.261 and 0.156 to 0.159 and 0.104, whole tracks 0.239 and 0.156 to 0.148 and 0.078 (DeepCW 0.398
  and 0.338); the same recording's held-out 35 WPM passage (833 to 873 s and 911 to 1 043 s, 483 characters, the review's reference,
  typed with decodes in view) 0.199 to 0.108, its 12 WPM preamble (372 to 790 s) 0.048 to 0.050; the matched set with a tail
  (synth-tail-1's generator: −7 dB re the mark, τ 15 ms, f_D 8 Hz) 0.386, 0.374, 0.686, 1.462 to 0.302, 0.266, 0.350, 0.411 by f_D
  cell (0.7 to 1.4, 2.1 to 4.2, 7 to 14 Hz, and 21 to 42 Hz asked, which the generator's direct path realizes as about 18 to 25 Hz);
  the matched set without a tail the same to the symbol, VE3NEA's conditions the same in 39 of 40 cells (hand, f_D 3 Hz, +13.78 dB
  S₅₀₀: 947 to 952 edits of 13 054). Without the bound (M̄ of the strong runs over 30 runs) the clips read 0.102, 0.078, 0.080 and
  0.026 and the held-out passage 0.079, but the preamble 0.071 (dahs split into a dit, a tail and a dit: B as 5, U as V, a comma as
  PW) and the review's channels as rows of E's. On the tests' own channel (a −10 dB re the mark tail at 5 Hz, the direct path at
  f_D 0.3 and 1 Hz, four seeds) the unbounded and proportional forms read alike: 0.300 against 0.332 at 0.3 Hz, 0.332 against 0.315
  at 1 Hz (mean no-space CER, measured). The tail's presence and length are decided by the mean of the ratios in both forms, a
  heuristic chosen on one clip: with the ratio of means deciding, clip03's tail, about −15 dB re the mark, stood under `echo_on_db`
  until 18.9 s and clip03 read 0.511. `echo_level_runs` 20, `echo_level_min_db` +10 dB re F and `echo_level_margin_db` 6 dB: the margin the largest
  that reads the review's channels as the proportional form does (8 dB at 10 runs does not, nor 6 dB at 30 runs), the memory between
  10 runs, which lost WD2E (a window-confirmed call at the 2-point bar on the 2026-11-17 20 m replay; traced: kept at 20 and 30, and with
  the proportional form), and 30 runs, which reads one of the review's channels as E's; then measured on the clips and the held-out
  passage together (10 runs: cuts 0.159 and 0.117, whole 0.148 and 0.091, held out 0.112; 5 runs 0.170, 0.117, held out 0.120; a 3 dB
  margin 0.227, 0.130, held out 0.168; 20 runs at +20 dB re F 0.170, 0.104, held out 0.104). `echo_min_runs` 30 kept (by measurement, unbounded): fewer runs read a
  fresh track's first seconds better, the clips cut to 38 s 0.102 and 0.078 at 30, 0.080 and 0.065 at 20, 0.068 and 0.065 at 15 and
  10; but at 20 the 2026-11-17 20 m replay lost WD2E, a window-confirmed call at the 2-point bar, and at 15 DEV2's E2 (seed 1, oracle)
  read +0.0010 (+0.0001 to +0.0021, 95% bootstrap interval) re main.
- The tail's estimator (+10 dB re F, kz4ap-fading's run threshold; 32 ms; 200 and 30 runs), echo_on_db −15 dB re the mark, echo_end_db −25 dB re the mark,
  48 ms: heuristics. echo_min_db +20 dB re F by measurement: without it VE3NEA's clean stations at 12 to 15 dB re F read a tail of −7
  to −14 dB re the mark (a bias at the run threshold) and their CER rose (+1.78 dB S₅₀₀, f_D 3 Hz, hand: 0.705 to 0.739). On the
  matched fast-fading set (f_D 0.7 to 42 Hz requested, about 0.7 to 24 Hz realized: A.11, "Fading") no stream learned a tail.
- The tail's state in the level filter (a third key state between key-down and key-up, the tail's power at the level, geometric length):
  tried and taken out. With it the clips read 0.659 and 0.584, against 0.352 and 0.247 without; conjecture: under fast fading the tail
  state, tolerant of amplitude, explains a mark's samples at levels 14 dB above the mark, and the belief splits.
- The shape's band 0.4 to 1.6 and five lags: heuristic, from the derivation above (a Gaussian spread of 3 to 30 Hz reads 0.83 to 1.00 at
  every lag in the test's channel; measured). The runs' ratio 0.5: heuristic, between a spread's 0.62 to 0.79 and stations in turn's 0.
  Why: the fast walk lost WA2SCB (40 m 2026-11-17), KE3TW (20 m) and WB4OSS (40 m 2026-11-18) on run stations' channels; each came
  back with the walk off and not with the tail off (traced; decision log).
- 3 Hz, 2.5 Hz, 18.3 dB re F, 1.4 per Hz, 4.8 to 20 nepers/√s, 8 ms, 21.33 ms, 100 and 20 runs, −10 dB re the median: heuristics by
  measurement on the matched set, VE3NEA's conditions and DEV2 seed 1's slice (the log). The estimator reads a Gaussian spread of 3,
  5, 10, 20, 30 Hz at 2.9, 4.6, 8.8, 17.7, 24.9 Hz, a steady carrier at 0.07 Hz (the test's channel, +30 dB re F; measured).
- The long frame where a tail is modeled: by measurement on the clips (with the short frame 0.716 and 0.662, with the fast walk and
  the long frame 0.375 and 0.221, the tail alone 0.352 and 0.247); conjecture: a short frame lets the level follow the tail into the gaps.
- `doppler_hold_frames` off, by measurement (the review's suggestion, tried): on the clips cut to 38 s from a fresh track 0.386 and
  0.325 off, 0.386 and 0.377 on; the whole tracks 0.341 and 0.234 off, 0.341 and 0.221 on; the matched set within 0.001 in every cell.

**Limitations.**
- The tail is one shape per stream, for every fall: a channel whose tail changes faster than about 200 runs (40 s at 35 WPM) is read
    with the shape before; a track's first 32 strong runs are read without one (about 6 to 8 s at 35 WPM). Its absolute power follows
  M̄ over 20 runs (about 4 s at 35 WPM), bounded 6 dB above the belief's level: a fade of the direct path deeper than 6 dB takes the
  bounded tail, so the gain in deep fades is cut (the owner's clips: about half the unbounded form's; decision log); a tail that does
  follow the mark's fades (one delayed path fading with the direct one) is read up to 6 dB too strong in a fade. M̄ is the runs' median
  e², noise included. The residual of the review's case: a weaker station's first runs after a strong one take a tail up to 6 dB
  above their own level until M̄ follows them (about 20 runs), and one within 6 dB of the strong station takes up to the strong one's
    tail (the review's channels, 10 to 24 dB below, read as the proportional form). The evidence for the absolute form is one evening's
  recording; the re-review's channel, a tail at −5 dB re the mark behind a Rayleigh-faded direct path, reads 0.13 to 0.16 CER worse with
  it than with the proportional form, and the owner's ear clips from other days learn no tail at all.
- An absolute tail's power in the fall's window is taken in whole 1.5 dB steps (±0.75 dB). A station under +20 dB re F learns none, so a weak station's gaps still fill (the tail then under +5 dB re F).
- The tail's mean is read low by about 2 dB re the true tail's power: a Rayleigh tail's samples above −6 dB re the mark move the last −6 dB sample into it
  (test `EchoEstimator.LearnsATailAfterTheFallAndNoneWhereThereIsNone`: 0.06 for 0.1).
- The tail is not in the level filter, and not in the next mark's rise window: where a gap is shorter than the tail, the next rise
  reads the tail's last samples as its start.
- A tail longer than 48 ms is cut there; an over's end then waits at most 24 samples (64 ms) for a birth.
- Under a tail that fills its gaps the estimator's runs are whole letters, split at −10 dB re the median; a tail's peaks above that
  join a mark to the next (a steady carrier with a tail at −10 dB re the mark reads f_D 6.2 Hz in the test channel and takes the fast
  walk, its frame long).
- The fast walk's matrix in the backward message is the current W's, though a boundary's step was taken at an earlier W (W is told
  anew once it differs by 0.5 nepers/√s or more).
- A neighbor's beat inside the filter reads as spread (E2's unfaded stations 5 to 27 Hz); before the shape test it took the fast walk on
  16% (40 m) and 18% (20 m) of the 2026-11-18 CWT recordings' tracks and 1% to 7% of the 2026-11-17 ones' (traced), reading E2 better
  and losing confirmed calls (decision log). A beat within about 28 Hz, a spread whose spectrum is far from smooth, and stations in turn
  whose runs each fade fast still pass or fail the checks wrongly. The tail is on for 0% to 0.8% of those tracks (traced).
- P₀, P₁ and the noise term subtract F, and where the channel floor sets F (its percentile estimate × 10^(−0.3)) F stands up to 3 dB
  below the real noise N. That lowers |ρ| by a constant factor at every lag past the front filter's correlation, S/(S + N − F): a steady
  carrier at +18.3 dB re F, F = N/2, reads |ρ(21.33 ms)| = 0.9854, f_D about 2.6 Hz (derived). Its shape, ln |ρ| the same at every
  lag, is (τ/8)² of a spread's, 0.14 to 0.39 at 3 to 5 samples, outside the band, so the walk does not go fast on it; but a real
  spread at modest S/N on a raised floor carries the same constant and can be refused: the conservative direction.
- The fast walk leaves DEV2's other groups alone: DEV2 holds no fast-fading station above +10 dB S₅₀₀; cells of strong fast fading are in
  the backlog.

### A neighbor's leak (segmental)

**Why.** The failure with a close neighbor depends on the absolute level, not only on the level re wanted. The neighbor reaches the filter's output at L_n + 10 log₁₀(500 Hz / B) + H(f) dB re that filter's noise, L_n its level in dB S₅₀₀, B the filter's noise bandwidth, H(f) the chain's response in dB re 0 Hz (derived): at 100 Hz, −18.8 dB re 0 Hz at m = 1 and −30.1 dB re 0 Hz at m = 3. Before this floor, with a neighbor at 0 dB re wanted, 80 to 120 Hz away, CER was 0.000 at +10 dB S₅₀₀ and 0.86 to 1.54 at +30 dB S₅₀₀, and the older bank, whose decisions are relative to the track's own level, read such pairs better from about +20 dB S₅₀₀ (results record, `level-pairs.csv`). With σ² set by noise alone the leak is scored as key-down in the wanted station's gaps: section 8e's "no charge for the level" means nothing penalizes a low-level mark. The onset, where the wide filter's leak reaches about 0 to +10 dB re its noise, is a measured onset against a derived level.

**The form.** `SegmentalDecoder::set_band_spectrum`, per stream and block: L_m = Σ_k (P[c + k] / 1.5) |H_ch(kΔf)|² |H_f,m(kΔf)|² over both sides of the center bin c with k from ⌈60 Hz / Δf⌉ = 3 to ⌈320 Hz / Δf⌉ = 14 (70.3 to 328.1 Hz), the responses computed once from the taps (`SegmentalParts::leak_response`); σ² = max(N₀B_m, 10^(X/10) × max(L_m over the last 9 blocks, 0.192 s, the nearest to `leak_hold_s` 0.2 s at 21.33 ms a block), channel floor), X = +3 dB re the leak. P is the Hann-windowed spectrum's power: a tone of amplitude A reads A² in its bin and A²(1 + 2 × ¼) = 1.5 A² over its bins, so 1.5 counts it once (derived). H_ch is taken about the channel's center; the block is cut at a bin up to half a bin (11.7 Hz) from the detector's frequency, which the form ignores. c is the bin nearest the detector's frequency.

**On noise.** White noise reads P = 1.5 N₀Δf in a bin, so L_m averages N₀Δf Σ_k |H|², and 10^(0.3) L_m / (N₀B_m) is 0.068 at m = 1 and 0.030 at m = 3 (derived, the test `LeakFloor.WhiteNoiseStaysUnderTheHissOnAverage`). A peak over 0.2 s can stand above that average; on the test set it moved A2's edits by none of 151 629 (measured), so it is close to inert where no neighbor stands.

**The channel's own carrier** (text-level-1; a variant, `leak_own` 1; 0 by default). P₀ = the largest of the bins c − 1, c, c + 1 of each block, held as its
maximum over ⌊1 s / 21.33 ms⌉ = 47 blocks (`leak_own_hold_s`), and a bin k counts as max(0, P(c ± k) − ρ_k P₀). ρ_k
(`own_splatter_bound`, `SegmentalParts::leak_own_bound`) is computed at start: the periodic Hann window of the analyzer's N (2 048 at 48
kHz, 42.67 ms; the same in s at every rate), a tone at offsets δ = −0.5 … +0.5 bin from c (11), keyed on and off once with hard edges
anywhere in the window (edges every N/256 samples, every on-interval by partial sums), the most power at c ± k over the largest of the
three center bins at key-down for that δ: −10.6, −13.5, −15.6, −17.3, −18.8, −20.0, −21.1, −22.1, −22.9, −23.7, −24.4, −25.1 dB re
key-down at k = 3 … 14 (derived, computed; close to the step's 4/(πk)², −13.5 to −26.8 dB). A carrier keyed with soft edges puts less
there, so a channel's own keying never counts; a neighbor counts what stands above that bound (6 dB below the wanted station at 100 Hz
it keeps more than half; test `LeakFloor.TheChannelsOwnKeyedCarrierIsNotANeighbor`, through the analyzer). Why: on VE3NEA's conditions
the three +57.78 dB S₅₀₀ stations of one recording had σ² set by the leak 76% to 78% of the time; the leak floor 10^(0.3) L stood
at a median 19.5 to 28.8 dB re the hiss over all their samples, 21.7 to 31.3 dB re the hiss over those where it set σ², and up to
39.8 dB re the hiss (traced on the hand-keyed f_D 0.1 Hz recording); no neighbor stands within 320 Hz there, so it was their own keying, spread by the analyzer's 42.67 ms
window across the bins a block with an edge holds (a step in the window spreads as 1/k). With the level on the floor alone, such a σ²
still turned deep fades into gaps: a 352 ms dash at 3 Hz fading, its fade 33 dB re the hiss against a σ² 22.9 dB re the hiss, read
as two (T as M; traced). 1 s: heuristic, longer than a letter so that P₀ is the key-down power between edges; 0.2 s read the trace's
station 0.029 against 0.010. Why a variant: on the whole of VE3NEA's conditions, the level on the floor, the bound reads worse than
the own keying's leak left as noise (f_D 3 Hz, +57.78 dB S₅₀₀: paddle 0.064 against 0.052, hand 0.088 against 0.078; our port of
his generator; DEV2's E2, seed 1's slice, 0.5237 against 0.5072), the one traced fade notwithstanding. Measured, not understood
(conjecture: at strong levels a noise 25 to 30 dB under the carrier is a tolerance the model lacks under fast fading, below,
"Short deep fades").

**Provenance.** X by measurement on a slice of the test set, at a hold of 1 s (E2 0.504 at +3 dB, 0.573 at +6 dB, 0.690 at +10 dB, against 0.575 without; B2 rises from +6 dB; review 5, the results record). The hold, 0.2 s: a heuristic chosen by measurement, looking at E2 and the strong pairs, so not independent of them; seed 2 agrees. Against 1 s, the first try's value, never swept: E2 0.490 against 0.504, seed 2 0.651 against 0.673, a neighbor at least 6 dB re wanted at 60 to 120 Hz 0.129 against 0.283 (no floor reads 0.179); at 25 to 60 Hz 0.512 against 0.506; the contest's true calls 219 against 221. 0.1 s and 0.3 s read about the same as 0.2 s; X was not swept again at this hold, though X 0 dB gave the best pairs at 1 s (review 6). Why it helps (conjecture): in a neighbor's gaps there is no leak to excuse, so holding the floor over them only blinds the stream. 60 Hz: heuristic, past a Hann main lobe's 47 Hz. 320 Hz: heuristic; the response at 300 Hz is under −100 dB re 0 Hz (derived). Tried and refused: a floor at −15 dB re the channel's peak over 5 s or 1 s, which reads pairs better still but loses fading (B2 0.231 to 0.543); a Hann taper on the narrow filter, which undoes the gain. The value is set where E2 can see it, and E2 holds its wanted stations at 8 to 14 dB S₅₀₀; that the gain on the level pairs is the larger one is shown only by those pairs, not by any group of the test set (backlog).

**Limits.** Two systematic mismatches, derived for a steady tone (review 6; the floor over the tone's true leak at the output). Inside about 60 Hz the floor stands far under the leak, −21.6 dB re the true leak at 40 Hz and m = 1, since the bins read start at 70.3 Hz: that is why 40 Hz is not cured. Near a filter's null it stands far over the leak, +34.4 dB re the true leak at 83 Hz and m = 1 and +19.1 dB re the true leak at 55 Hz and m = 3, since the sum takes the response at each bin, not at the tone's frequency, and a Hann main lobe spreads a tone over 94 Hz: that is why a 55 Hz carrier reads worse with the floor. A replay's blocks have no spectrum of their past, so the first 2 s of a channel opened by the detector run without this floor. It also reads noise that the hiss does not see, beside the channel: with the channel floor off, a passband's edge and a raised noise read CER 0.05 to 0.41 by the leak floor alone (`BenchRunFloor`); both stay, since the channel floor covers what stands inside the channel. A neighbor +10 dB re wanted or more loses the wanted station inside 100 Hz: raising σ² removes the gaps' false marks, but the belief still follows the stronger carrier. The bins read include a wide or fast station's own far skirts; a station's own keying, spread by the analyzer's window, raised its own
floor up to 40 dB re the hiss at +57.78 dB S₅₀₀ (VE3NEA's conditions; not on the test set, which stops at +20 dB S₅₀₀); with the
level on the floor it is noise only (the variant `leak_own` 1 subtracts it, and then hides a neighbor weaker than ρ_k P₀, at 70 Hz
under 10.6 dB below the wanted station's key-down, for 1 s after the wanted station's last key-down). A neighbor's
leak that steps by more than 60 dB re the floor still moves the level by the excess.

### Margins (segmental)

**A variant, not the default** (`rival_margin_nats` R; 0 by default, review 10). At 0 no runner-up is kept, every symbol says probability
1 and no correction of reason `confidence` goes out: the decoder's events are int-1's. What follows holds at R > 0; R = 16 nats is what was
measured. R above 16.6 nats is refused: a float probability below 1 holds a margin of at most ln(2^24 − 1) = 16.64 nats, and past 17.33 nats
1 / (1 + e^−R) rounds to 1, which the callsign stage reads as unknown (derived).

**Exact form.** Each mark and gap slot keeps, beside its best offer, the best of the rest at that boundary, whatever it reads (a second
table of slots, valid at its own stamp). When an element opens from a slot whose runner-up scored within R of the winner, `note_rival`
compares the two stories' texts: the winner's as opened, the runner-up's as it would have been (its parent's text, then the letter it ended
and a word space where its end was a letter's or a word's; a birth's space first), each symbol with its start and end times. Both stand at
boundary j, so they are compared from there back by time. Two symbols *agree* if their text is the same and their starts and ends lie within
max(30 ms, half the shorter's length) of each other. Of two that do not, the one that ends later (by more than 2 ms, under a sample) is
unmatched: the winner's takes the deficit d = (winner's score) − (runner-up's) as its margin if lower; the runner-up's lowers the winner's
current symbol if that one ends no earlier than 2 ms before it begins (a word space or letter the winner has not: the symbol before it), and
the walk steps past it. After the first disagreement the walk stops at three agreeing pairs in a row; it stops at once at an entry both texts
share, and after 24 steps in all. The over's end does the same between the best over's end and the runner-up among the gap slots that can end
one. The margin is kept on the shared text's entry (`SharedText::lower_margin`), the least deficit seen, so a story inherits its past's
margins. An entry no rival reached reads R, through a float probability: 15.94 nats at R = 16 (1 / (1 + e^−16) rounds to 1 − 2^−23). A
symbol's probability is p = 1 / (1 + e^−m). Published, it goes out again as a correction (reason `confidence`, the same text) whenever
⌊2m⌋ changes (`SegmentalDecoder::confidence_level`, 0 to 127; 255 for p = 1), up or down: a rise comes when the best story becomes another
with the same text (W3OA 6 398 rises against 15 850 falls; review 10). Such a correction runs to the tail's end, so symbols never published
go out inside it rather than as new characters, and the bench's immediate text, which ignores corrections, misses them (W3OA 32 426
against 38 374 characters arriving as new). A letter still open at the channel's end reads 1.

**Derivation and provenance.** The soft-output Viterbi algorithm (Hagenauer and Hoeher, 1989) takes the reliability of a decision as the
least metric difference of a discarded path that disagrees with it. Here only one discarded story per slot is compared, the best of the
rest, and it often reads the winner's very text (the same letters with an element boundary a sample or two away), so nothing is recorded
while a lower rival that reads other letters is never compared. *Derived*: the form of the update. *Heuristics*: R = 16 nats, past the
15-nat beam; the match by time, its 30 ms and half-length tolerance, the 2 ms, the three agreeing pairs and the 24 steps; the half-nat
step of publication.

**Measured.** The text is the same with margins and without: every one of 28 228 scored signals of the development set's two seeds has the
same edits; every track's final text identical on the owner's file and the 2017 recordings; every call list on the generated recordings the
same (a row's frequency can move by up to 0.3 Hz, since events come at other moments). CPU at R = 16, one thread, 8 runs side by side on the
Linux machine: real30 6.69 to 7.02 ms per channel-second, live2 7.25 to 7.67, the contest 3.23 to 3.40, W3OA 6.07 to 6.52 (+5% to +7%).
Memory: the two runner-up tables, 16 B a slot each, about 1 MB more a track (live2, peak working set 335 to 430 MB at a mean of 87 tracks;
review 10). Corrections: W3OA 5 780 to 18 939, the event log 1.8 times as large; on clean generated signals more (the contest 8.2 times).

**Limitations.** One runner-up per slot overstates the margins: with the best four compared, 6 of W3OA's 1 347 whole or glued readings
reach 8 nats instead of 651 (review 10's experiment, at +28% CPU in its unoptimized form). A word space's published margin is mostly an
artifact of the walk: of the lowerings below 0.5 nat on the test's signal, 56% come from a rival with the same text whose space is a birth's,
of zero length, which `agree` does not match by its start, and 33% from a substitution of the next letter, after which the walk steps only
the winner and lowers the space both texts hold; 11% are a space in one text only (review 10). The genuine doubt is smaller than those
values suggest: at the sender's dot with no stretch a 7-dot gap scores about 3.2 nats more as a word gap than as a letter gap (lognormal
σ 0.3, medians 3 and 7 dots: (ln 7/3)² / (2 × 0.09) = 3.99 nats, less the costs, 1.161 − 0.396 nats; derived in review 10). An entry shared
by several stories takes the least deficit any of them saw, an underestimate for the best story. Births and rescues offer their first
mark's end at every fist, so stories at other speeds meet there; otherwise a rival at another speed meets the winner only at the over's
end. Scores are not probabilities (A.8e, "What a score is"), so p is a ranking, not calibrated. A margin is how close the decoder came to
another reading, not whether the station sent what it read: a call an operator sent wrong reads sure.

### Error sign (segmental; `segmental/error_sign.hpp`, error-sign-1)

**What it reads.** The owner, a fast-CW operator (2026-11-22), on a clip he copied by ear: "What the <HH> can sometimes be, instead
of 8 dits at the usual speed, is a number of dits (generally more than four) sent at a slower speed/spacing that the surrounding
text. The change in speed clues the listener in to the fact that this is a completely different thing from a character, that it
should indicate a correction instead." The search keeps one fist per over, so it reads such dits at the sender's speed and each gap
between them as a letter gap: a row of E's in one word. On his clip ear17 (18.6 WPM, a dot T = 64.5 ms) the row's five marks last 61
to 64 ms, the sender's own dot, and its gaps 171 to 211 ms, 2.65 to 3.27 T, where his letter gaps run 213 to 509 ms: it is the
spacing, the dits' rate, that is slow (a dit every 3.9 T, against 2 T inside a letter). The live corpus agrees (below): the rows
read as signs (40) have marks 0.73 to 1.25 T and gaps 2.2 to 3.7 T.

**Exact form.** On the story's symbols as the decoder publishes them (`raw_`, `published_`'s with their times), a *run* is a maximal sequence
of E's with no word space between (a symbol other than E ends it). The run of n E's, marks m_k = end − start and gaps
g_k = start_(k+1) − end_k (s), is read as `<HH>` when all of these hold:

- 5 ≤ n ≤ 16 (`error_sign_min_dits`, `error_sign_max_dits`);
- max g / min g ≤ 1.5 and max m / min m ≤ 2.0 (`error_sign_gap_ratio_max`, `error_sign_mark_ratio_max`);
- 1.5 T ≤ mean g ≤ 4 T and 0.5 T ≤ mean m ≤ 2.5 T (`error_sign_gap_min_dots` … `error_sign_mark_max_dots`), T the median of the
  own dots (duration over units, a dot 1, a dash 3, 1 between elements: `letter_dot_s`) of the last 16 letters shown before the run
  (`error_sign_context_letters`), word spaces, symbols with no code and earlier signs left out;
- at least 8 such letters (`error_sign_context_min_letters`), under half of them E, I or T (`error_sign_context_tiny_max`, 0.5).

The sign's start is the run's first mark's start, its end the last mark's end, its probability the run's least. A run at the end of
the list is decided only once a symbol follows it or the channel ends (`flush`): until then it goes out as E's. The shown list
(`shown_`) is what goes out and what `published_symbols` gives the judge; at each publication it is read again from the start of the
run of E's that reaches the first story symbol that changed (the symbol before that start is not an E, so it is a shown symbol of
its own and the shown list before it stands), and compared with what went out by text and margin level: new characters, or a
correction from the first that differs, of reason `story` when the story's text changed, `error sign` when only the reading did
(a run decided), `confidence` for a margin alone. The speed sent (A.9b) is still the story's letters', a sign's E's among them.
`error_sign_min_dits` = 0 sends the story's list as before, and every update is the same as before the rule.

**Latency.** A sign goes out when the first symbol after it is published: the decoder's test, 40 WPM, a word space and a letter
after the row, measured 0.552 s (18 dots) from the last dit's end to the correction; at the owner's 18.6 WPM that is about 1.2 s.

**Provenance.** All the rule's values are heuristics. n ≥ 5 is the owner's "generally more than four"; 4 is a variant
(`error_sign_min_dits=4`), heard on ear10 (four dits after a word space, which he copied as `<HH>`). n ≤ 16: twice the standard
sign's 8; past it rows were a periodic interference's (the corpus: 32 in a row). The ratios: on the live corpus of 2026-11-22 and 23
(`build/livelog`, 13 decoded files from 14 050 kHz, 7030 kHz and 3550 kHz, 11 491 tracks), 301 runs of 5 or more E's in one word, the
signs read by eye in text had gap ratios to 1.47 and mark ratios to 1.73 (a weak station's mark read short in a fade); 1.6 for the
marks left three such signs out, 2.0 reads them and still refuses a crash's ticks (2.3 and more). The mean gap's floor, 1.5 T, lies
below the geometric middle √3 = 1.7 T of the element gap's 1 and the letter gap's 3 (the owner's "clearly slower"; the search reads a
gap under about 2 T as an element gap in any case); its ceiling, 4 T, below the search's letter–word boundary √(3 × 7) = 4.6 T at
standard spacing (the owner's "shorter than a word space"); the corpus's signs read 2.2 to 3.7 T, and 4.2 to 4.9 T were ticks a
second apart (5 WPM junk) and a fast junk track. The marks' range keeps a dot of about the sender's (corpus 0.73 to 1.25 T) and
refuses a crash's ticks under half of it. The context: English text holds 0.29 of its letters as E, I and T (derived from letter
frequencies, E 0.127, T 0.091, I 0.070), the corpus's signs in text 0.06 to 0.44, junk tracks 0.5 to 1 (measured); 16 letters as
the decoder's speed (`kSpeedLetters`), 8 the fewest to take a median from.

**Measured** (the decision log, 2026-11-23, has the runs). The live corpus: 40 of the 301 runs read as signs, by eye 31 in readable
text (LARD `<HH>` LARGE, K9 VPM `<HH>` N9VPD), 6 in junk, 3 unclear; variant 4 reads 121 of 1 023 runs of 4 or more. The owner's ear
clips by score_ear3 without its `<HH>` rule: batch 2 8 to 3 edits of 270 (ear17 5 to 0), batch 1 24 of 517 unchanged (23 at variant 4,
ear10 1 to 0); with the rule, 21 and 3 unchanged. Every other text the same: the W1AW clips (no run of 4 or more), VE3NEA's 80
conditions (none read; variant 4 reads 11, all false), the 15 call-replay recordings' call lists (83 more `<HH>` in 15 recordings'
lists, every call the same; on ear06's detector path a neighbor 34 kHz from the clip's station, track 36, reads "W1EEEEE WJ8Y" as
"W1`<HH>` WJ8Y", a real sign: the owner copied that station by ear from a clip cut at 14 061.01 kHz, "EE WWJ8Y W1<HH> WJ8Y GA UR
5NN ...", and said (2026-11-23) "Yes, those dits were a correction to the callsign"; its context is exactly the 8-letter minimum,
and by score_ear3's rules the branch reads his 37 characters with 4 edits, all elsewhere (W(W)J8Y read WJOY, 5NN read 5ND, BK BK read
BKBD)). DEV2, both seeds: on the oracle path 7 signals read a sign their reference does not hold (of 7 runs read;
CER 0.1689 to 0.1691 on the 48 recordings that hold one), on the detector path 4 (0.1839 unchanged), every other signal the same; in 5 of
the 7 and all 4 the generator's random text itself holds the five E's, sent at standard spacing (gaps 2.9 to 3.1 T), timing the rule
cannot tell from the sign; the other 2 are one junk row at a signal's end, read on A2's two copies of one recording. Variant 4 reads 99 and 57 runs there.

**Limitations.** A row the search reads partly as I, S or H (gaps under about 2 T) is not read: only E's make a run. A row with one
stray E beside it in the same word fails the evenness test as a whole. A sign at the sender's own speed with fewer than 8 dits
is not read: ear07's six dits, H and I 112 ms apart (1.6 T), read HI, a real word. A row inside junk is read like one inside text
when the letters before it pass the context test (on the corpus, fast junk at dots of 21 to 28 ms); junk stays junk either way. Real
text with five or more E's in a row in one word, at standard spacing, is read as the sign: the dits' rate is a letter gap's either
way, and only the letters' improbability in text tells them apart (DEV2's random text holds such rows; English and the exchanges do
not). The sender's dot is read from the 16 letters shown before the row, whoever sent them: after a turnover in the same
track (the other station of a QSO, a previous over at another speed) it can be another sender's. The track judge
(`published_symbols`, A.6) reads a sign as one symbol it has no ratio for (its `unknown` ratios), where it read the run's E's as five
tiny pieces, so a junk track whose row is read reads a little less like junk.

### Word spaces (segmental; `segmental/word_space.hpp`, word-gap-2)

**Why.** The search scores letter and word gaps from one fist per over, log-normal about 3g and 7g dots at σ = 0.3 (A.8e, "Fists"),
so its boundary between them stands at a fixed ratio of the letter gap: at g = 1, 4.97 dots, where the two densities with the text's
costs (0.396 and 1.161 nats) cross (derived). A sender whose ratio of word gap to letter gap is not 7/3 loses spaces or gains them,
whatever the stretch. VE3NEA's hand style (letter gaps log-normal at 4.48 dots, σ 0.3; word gaps 7.39, σ 0.2) puts 36% of its
letter gaps above 4.97 dots (derived); the owner's K3 recording's two senders keep letter gaps of 2.2 to 7.4 dots and word gaps of
about 10 to 15 (measured on our decode), read as `H AM`, `SOUND ING`. Standard practice in threshold decoders is to estimate each
gap class from the sender's own durations; a listener also hears the words. The reader does both, after the search, on the list that
goes out: only spaces change, never a letter.

**Exact form.** Input: the list after the error sign (its symbols with their times). Letters are its symbols other than " ".
1. *Boundaries.* Between letters k − 1 and k, the gap d_k = start_k − end_(k−1) (s) and x_k = ln(max(d_k, 0.001T_k)/T_k), T_k the
   median of `letter_dot_s` (a letter's duration over its units: dot 1, dash 3, 1 between elements) over letters k − 8 … k + 7 that
   have one (`word_space_dot_letters` 16). A boundary holding one of the search's zero-length spaces (an over's end, a birth) is a
   space whatever else; one with no letter dot near it keeps the search's decision.
2. *The fit.* On the last `word_space_gap_memory` = 64 boundaries not forced: q₂₅ and q₈₅ their 25th and 85th percentiles; those with
   q₂₅ − 1.2 < x < max(q₂₅ + 0.847, q₈₅) + 1.2 enter (a pause inside an over, two letters run together, left out of the fit only).
   A two-class Gaussian mixture in x, letter (μ_L, σ_L) and word (μ_W, σ_W), share π of word gaps, is fitted by EM, 10 iterations
   (`word_space_em_iterations`), MAP: each σ² = (ν₀s₀² + Σ r(x − m)²)/(ν₀ + Σ r), s₀ = 0.25 (`word_space_sigma_prior`), ν₀ = 4
   pseudo-gaps (`..._sigma_prior_weight`), clamped to 0.1 … 0.5 (`..._sigma_min`, `..._sigma_max`); the means minimize
   a(μ_L − m_L)² + b(μ_W − m_W)² + c(μ_W − μ_L − d₀)², a = n_L/σ_L², b = n_W/σ_W², c = 1/0.3² (`..._ratio_prior_sigma`), d₀ = ln(7/3)
   = 0.847 (`..._ratio_prior`, ITU's ratio), solved in closed form, μ_W − μ_L at least ln 1.3 (`..._ratio_min`); π = (n_W + 8 ×
   0.25)/(n + 8) (`..._share_prior`, `..._share_prior_weight`; 0.25 about VE3NEA's 3.06 letters a word with the over's end). Two
   starts, (μ_L, μ_W) = (q₂₅, q₂₅ + 0.847) and, where q₈₅ is larger, (q₂₅, q₈₅); the higher log posterior (the mixture's likelihood
   plus the priors above as densities) is kept, since EM finds a local optimum (a sender with word gaps far out drew the first start
   to a word class holding his long letter gaps). The fit is scale-free: Farnsworth spacing stretches both classes and only their
   ratio has a prior. Fewer than `word_space_gap_min` = 12 boundaries fitted: the search's spaces go out.
3. *The gap's evidence.* With the pooled σ² = (n_Lσ_L² + n_Wσ_W²)/n, the linear discriminant
   LLR(x) = (μ_W − μ_L)(2x − μ_L − μ_W)/(2σ²) (nats, a space against none). Pooled so that LLR rises with x: a longer gap is never less
   a word space, which the two-variance ratio does not guarantee in the tails.
4. *The text's evidence.* A character model of order 5 over 64 symbols (`kLmAlphabet`: the space, A–Z, 0–9, the 14 punctuation marks
   of the Morse table, the 11 prosigns and BK each as one symbol, "*" for anything else), interpolated Kneser–Ney (absolute
   discounting, D = n₁/(n₁ + 2n₂) per order; Chen and Goodman 1998), n-grams with fewer raw counts than 3, 8, 16, 32 at orders 2 to 5
   dropped, written in backoff form (each kept n-gram's ln P, each kept context's backoff weight) in millinats: 65 986 rows
   (`word_lm_table.cpp`, generated by `kz4ap-word-lm`, 1.09 MB of source). Source: the project's live decode-only corpus (the
   segmental decoder's own text of on-air CW, hourly files on 80, 40 and 20 m, 2026-11-22 to 30; not committed), its tracks with at
   least 40 letters, E/I/T at most 0.4 of their letters, one-letter words at most 0.25 of their words and at most 0.1 of their gaps
   between 4 and 6 dots (so that a sender whose spaces the search misreads does not teach them): 7 045 tracks, 4.15 million symbols
   (8 428 tracks pass the filters, the count in `word_lm_table.cpp`'s header; the 1 383 in every 10th file are held out: 2.013 nats per symbol, and the model alone, given the true text before, right on 0.864 of 704 094
   letter boundaries).
5. *The decision.* Over the boundaries from the first one decided again to the list's end, a dynamic program over states = the last
   4 symbols out maximizes Σ_(spaces) LLR(x_k) + λ Σ ln P(s | the 4 symbols before), λ = 0.5 (`word_space_lm_weight`); its states
   merge on equal contexts, a beam of 20 nats and at most 64 states (heuristics past any one boundary's evidence). With λ = 0 the
   class prior replaces the model: + ln π for a space, + ln(1 − π) for none.
6. *In the decoder.* At each publication, from the first changed symbol of the reader's input, the list after the error sign, the reader goes back `word_space_lookback_letters`
   = 12 letters (the model looks back 4 symbols and words rarely run past 10 letters), fits again and decides those boundaries
   again; a space after the last letter goes out as the search has it. A changed space goes out as a correction with reason
   "word space". `word_space_mode` 0 sends the search's spaces, byte for byte as before (`SegmentalDecoder::show`).
7. *Who reads which list.* The decoder sends both: the shown list (`DecodeUpdate::chars`, `corrections`) and the list as the search spaced
   it (`search_chars`, `search_corrections`). The skimmer's track list, `--decoded`, the plain decoder's panes and the bench's text read
   the shown one; the call stage, the spots, the track judge (and the engine's notice of its corrections) and `kz4ap-calls --log` read
   the search's, and an event that changed only the shown spaces is no news to them, so the call lists are as without the reader by
   construction (the coordinator's ruling, `word-gap-2`: the reader moved five D1a recordings' lists, 337 RBN-confirmed calls to 336).
   A reported call is shown as one word by its reading spans instead (A.12, "Reported calls shown as words").
8. *Variants, off.* `word_space_search_bonus_nats` (nats added to a decision that agrees with the search's), `word_space_digit_guard_letters`
   and `word_space_digit_bonus_nats` (within so many letters of a digit the text model is not read and the search's decision gains the
   bonus), `word_space_call_guard` 1 (a word of the search's spacing with a call's form, `callsign::parse_call`, keeps that spacing
   inside it and at both its edges). Measured offline on the tuning material: a 1-nat search bonus cost about a fifth of G2's and H2's
   gain, the digit guard at 3 letters about a third; the call guard cost the gain about nothing (G2 0.0300/0.0308 to 0.0303/0.0303 CER
   with spaces) but leaves calls joined across spaces unfound, so the spans were chosen.

**Provenance.** λ = 0.5: on the tuning material (DEV2 seed 1's spacing groups, oracle path, the reader run offline on decodes made
with it off; the receiver set's seed 1), λ = 1 read the real-language QSOs (G2, H2) better than λ = 0 but cost C2's hand style (VE3NEA's
random letters, where the text holds nothing) more than 0 did; 0.5 read G2 and H2 best of 0, 0.3, 0.5, 0.7, 1, 2 and C2 within 0.004
of 0 (the results record). The model's size: 3, 8, 16, 32 against larger models (to 293 479 rows, 4.2 MB) and smaller (39 946,
order 4): the larger read the tuning material a little better (G2 0.0300 to 0.0281 at the largest), at four times the source; a
heuristic trade. The priors: d₀ is the ITU ratio; its σ 0.3 lets a hand sender's ln(7.39/4.48) = 0.50 stand at 1.2σ; σ 0.5 for
it, s₀, the memory of 32 or 128, σ_min 0.15 read the tuning material within 0.003 (heuristics). The rest are heuristics as stated.

**Limitations.** The model knows on-air text: on random letters (DEV2's C2, the generator's text) it costs a little against the gaps
alone, and a rare word, a name or a call it has not seen can be split where its letters run unlike text. The fit needs 12 boundaries
and follows a sender over about 64 boundaries (15 words): a new sender on the same track (a QSO's turnover on one track) is read for a
while with the old one's classes, and a passage whose spacing changes reads with a mixture of both until the memory turns over. A
boundary is settled once 12 letters follow its changes, so a correction later in the story is read again only that far back. The
letters are the search's: a space the search read where an element gap belonged (a letter split, "SOUND ING" read as "SOUNDI NG") is
a letter error the reader cannot mend. The dot T is a letter's own: a heavy weight or a hand sender's long dashes lift it alike for
both classes, which the fit absorbs, but a run of single letters (E, T) at a different weight moves it locally. The corpus is our own
decoder's text, so its spacing errors on clear senders are in the model (the gap filter keeps most of them out).

### The segmental decoder behind the engine

`SegmentalShared` is built once per engine and held by every channel's decoder. A decoder refuses shared parts built for another channel rate. `filter_scales` must start with 1 and rise; a scale below 1, a stretch count or step below 1, a prior outside [0, 1) (or 0 with stretches), a change of spacing's prior outside [0, 0.5), its gate or its local test's gain negative or not finite, and `gap_unit_max_s` not positive are refused. `ChannelFloor` is built once in `SegmentalShared`'s constructor only to check its settings, before a channel opens. The leak's settings are refused there too: a hold negative or not finite, offsets that do not rise from 0 Hz or above.
The error sign's rule is refused at `min_dits` negative or 1, `max_dits` under it, a ratio under 1 or not finite, a range not rising from above 0, context letters under 1 or a minimum above the count, and a share outside (0, 1].
The word-space rule (`validate(WordSpaceRule)`) is refused at a mode other than 0 or 1 and, with it on, a weight negative or not finite, a lookback under 1, a memory under 4, a dot count under 1, a minimum negative, priors not positive and finite, σ bounds not in order around the prior, a ratio floor outside (0, d₀), a share outside (0, 1), weights negative, fewer than 1 iteration, the search's or the digits' bonus negative or not finite, a digit guard negative and `call_guard` other than 0 or 1; `CharLm` refuses a row outside its alphabet, a repeated n-gram and a symbol with no unigram.
Settings the code refuses: `level_step_db` not positive, top not above bottom, more than 256 levels, `level_on_floor`, `level_noise_bottom` or `leak_own` other than 0 or 1, `level_noise_above_floor_max_db` or `leak_own_hold_s` negative or not finite, `level_noise_above_floor_max_db` past 255 grid steps,
`level_walk_high_nepers_per_sqrt_s` negative or not finite and, with it above 0, `level_walk_rise_to_db_s500` not above
`level_walk_rise_from_db_s500`, a jump probability outside [0, 1), a key probability outside (0, 0.5), non-whole frames or strides, a floor quantile outside (0, 1), start outside [0, window].

**Cost.** The evidence is once per stream; the search touches each open element per boundary, and that count rises near threshold, where a broad belief and more stories within the beam cost most. A dropped stream costs nothing after. Building `SegmentalShared`: about 0.1 s at any rate (measured; "The tables' channel"). CPU is stated in ms per channel-second in the decision log and the results records.

## A.9 Timing and latency

### Exact form

The rules of this section as the code implements them (moved verbatim from the body on 2026-10-05, when the body was rewritten for reading).

| Stage | Delay |
|---|---|
| Processing block (hop) | 21.33 ms |
| Detection | nothing in the first 1 s; then ~0.5–1.5 s for a new station (averaging + 0.5 s persistence) |
| Channel filter | 10.7 ms group delay |
| Envelope smoothing | ~¼ dit (τ_s) |
| Matched | 0.32 s warm-up per channel; boxcar delay (K − 1)/2 samples, 19 ms at 25 WPM |
| Envelope, Matched | a character is emitted once a > 2-dit gap follows it |
| Bank | block 21.33 ms; branch delay (N_k − 1)/(2r) = 4.3–91.7 ms (removed from character times); a character is published when its following space is classified (at the next key-down), at a new over or at the stream's end; corrections reach up to 20 s back (a resync is not bounded by it) |
| Viterbi | the whole text at `flush` (the channel's end); each sample searched as it arrives; a channel opened at the stream's start (oracle mode) does not search its first block (21.33 ms), N₀ being 0 before the first spectrum frame (a detector channel opens later, with N₀ already set); its channel is shifted to the detector's frequency of each block's start, held over the block (21.33 ms; A.7) |
| Segmental | every 0.25 s of stream the last 64 symbols compared with what is out (A.9b); the whole text at `flush`, with 17 samples of zero evidence pushed first; each sample's evidence committed 64 to 127 samples after it arrives (170.7 to 338.7 ms), a boundary searched once evidence 16 samples past it exists, so the evidence lags at most 0.387 s; the same first block and channel as viterbi; at m = 2 and 3 the lag is at most 0.43 s and 0.46 s (A.8e) |
| Track removal | the average's decay (~6–7 s at S₅₀₀ = 20 dB) plus the 10 s timeout |


Nothing beyond section 9: its delays are derived in the sections it names (A.6 for the average's decay, A.7 for the channel filter's group delay, A.8c for the bank's blocks and branch delays, A.8d for viterbi, A.8e for segmental).

## A.9b Live operation

### Exact form

**Engine (`resolved`, `Engine`).** `FrontEnd::Segmental` on the detector's path applies `apply_path_defaults` (A.6, "The segmental path's detector": `local_floor_radius_hz` 1000 Hz, `one_track_per_peak`, the finer spectrum and its rules, the DC blocker), and turns on `judge_tracks` (default true; `--no-judge` in the bench) and the replay. A sample rate whose channel rate is no whole number of the decoder's samples is refused ("this decoder needs a sample rate of 48, 96, 192, 384 or 768 kHz").

**Which decoder.** `kDefaultDecoderName` is `segmental` (the app; `engine_config_for_decoder`). The bench's own default stays Matched.

**Live text.** While a channel runs, `SegmentalDecoder::process` compares, every 0.25 s of stream, the best story's last 64 symbols with what it has published; it sends the new symbols, or a correction from the first that differs (reason `story`); only with the margins' variant also where a margin's half-nat step changed (reason `confidence`, A.8e). A letter still open stays back until it closes, or E would show on its way to I, S, H. `flush` compares the whole text. A change of mind more than 64 symbols back goes out only at the channel's end.

**Speed sent (`DecodeUpdate::wpm`; the track list's speed).** Each published symbol keeps, as sent, its own speed: for a letter with a code, w = 1.2 s × u / d (WPM), u = (dots) + 3 (dashes) + (elements − 1), d = `end_s` − `start_s`, the search's claimed rise of its first mark to the claimed fall of its last (`SegmentalDecoder::letter_wpm`); 0 for a word space, a symbol with no code ("*") and d ≤ 0. Every update carries the median of the last 16 nonzero values of the list as it then stands (the mean of the middle two for an even count; fewer while fewer exist; 0 before the first letter), corrections included (`text_wpm`); with the error sign (A.8e) the list is the story's, a sign's E's among its letters. So a speed changes only with the text, and between transmissions it holds. u counts marks and element gaps only, so w is a character speed, as the story's fist's T_s: a Farnsworth sender reads at the character speed. `TrackTable` keeps the latest nonzero speed of a row's events. The best story's own speed at the instant (its last element's T_s) is not sent: in a silence it is whatever slow junk story leads.

**Worker pool.** `WorkerPool`: `worker_threads` threads (by default half the machine's), the caller's included. For one block every channel's job (replay if due, cut, follower, decoder) reads the block's spectrum, the kept spectra, the hiss estimator and the configuration, and writes only its own `Channel`. Results go out afterward on the pipeline's thread, by track id. The verdicts and the budget follow on that thread.

**Linear power.** `SpectrumFrame::power_fs2` is the frame's power in FS², 10^(`power_db`/10) but for rounding. The detector's average and the hiss read it; only peaks that clear the threshold are converted to dB. `power_db` itself comes from the table logarithm (A.8e), the analyzer's largest cost by the C library's. On segmental's path the detector reads its own analyzer's frames, which carry `power_fs2` only (`SpectrumAnalyzer`'s `decibels` false), and `floor_every_frames` is 2: the median, a selection over 4N bins, every 171 ms, against an average of time constant 1 s.

**Local floor.** At a new peak in bin i, `average` within ±1000 Hz: `nth_element` at a quarter of the bins (the lower quartile; 171 bins either side at 5.86 Hz). The peak must stand `threshold_db` (7 dB) above it, besides above the band's median. Only a new track is tested; a live one is not.

**One track per peak.** In `follow_peaks` a track skips a peak within `attribution_distance_hz` of an older track. After following, a younger track within that distance of an older one dies, as `TrackEnd::Merged`.

**DC.** The DC blocker (A.6) takes a radio's offset out; `dc_guard_hz` is 0 on segmental's path (a candidate peak with |f| < `dc_guard_hz` would be skipped).

**Replay.** `Channelizer::keep_past(⌈replay_s / hop time⌉ + 1)` keeps each block's whole spectrum, reusing the oldest's memory: 94 past blocks and the current one at 2 s, 2.005 s of past, 95 × N × 8 bytes (6.2 MB at N = 8192, 24.9 MB at N = 32768). Each block a turn accrues, `replay_tracks_per_s` × hop time = 2.13, saved up to that plus 1. A channel opened and without a turn is not cut or decoded, is not judged and counts no channel-seconds. Given a turn, it decodes all kept past blocks in order (its bin and follower as for a live block, at the detector's current frequency, N₀ read now) and the current block; its updates go out in order before the block's. At the stream's end a waiting channel replays the kept blocks. A channel granted its turn while a budget is in force skips the replay and goes live.

`EngineStats::channel_seconds` counts live time only; `replayed_channel_seconds` the replays'; their CPU stays in the stages, so CPU per channel-second includes it. `longest_replay_wait_s` reports the wait.

**Judge (`TrackJudge`, once per second of stream per channel, from `judge_channels`).** With the history of `KeyingEvidence` a second apart, and age the number of readings less one:

- For each view v of the channel (the segmental decoder's filter scales, the widest and the first three narrower in `filter_scales` order; `KeyingEvidence`, from `keying_evidence`, whichever stream leads): R_v = (ΔS_v − max(0, ΔF_v)) / min(age, 12 s), E_v = ΔS_v / min(age, 12 s), ΔS_v and ΔF_v over 12 s, S_v the stream's best score and F_v its own two-state chain at 5 switches/s on its own L1. With `judge_streams` 1 (the default) R and E are those of the view of largest R among the views running at both ends of the window (a dropped stream reads NaN and is left out; the widest always runs); with 0, the widest's. `earning` (the budget's rank) is the widest's E either way. The text sums read the published text, the leader's.
- tiny, garbage: running sums, each floored at −12 nats, with lowest tiny and highest garbage; word spaces skipped; `RunningTextEvidence` adds only new symbols and on a correction goes back to the nearest saved state (every 256 symbols). A symbol the prior lacks counts at the prior's floor, 0.002.
- proven, once true for good: lowest tiny ≤ −6 nats and highest garbage < +6 nats.
- Before the rules, on the segmental path: a copy of a neighbor (A.6, "Copies of a neighbor"): `Copy`, no hold.
- Rule 1, age ≥ 4 s, R < 3 and (tiny ≥ +8 or garbage ≥ +6): `NotMorse`, hold 8 s. Rule 2, age ≥ 12 s, R < −8, and (not proven, or E ≥ 1000 and −R > 10⁻³ E): `NotMorse`, hold 8 s. Rule 3, not proven and R < 3: age ≥ 8 s and ΔS over 8 s < 40 nats: `Quiet`, hold 8 s; else age ≥ 14 s: `NotMorse`, hold 8 s. Rule 4, proven, age ≥ 30 s and ΔS over 30 s < 30 nats: `Quiet`, no hold.

**Holds (`SignalDetector::retire`, `close_place`).** Every retirement removes the track; one with hold_s > 0 also holds its place. The first one within D (30 Hz) of a place among the holds kept (`first_retirement_open` 2) records the place with count 0 and no hold, and logs nothing; otherwise it closes radius D and logs (f, t). If at least 4 logged retirements in the last 60 s lie within 750 Hz of f, it also closes radius 750 Hz from 30 s. Closing: find a hold of that radius within that radius; if none, new, count 0. If count = 0 or now ≥ until, count + 1. Then until = max(until, now + min(hold_s × 2^(count−1), 120 s)). A hold is forgotten once open for 120 s. New peaks inside a running hold of either radius are skipped; a live track there stays.

**List (`TrackTable::set_plausible_only`).** A new row is hidden until `text_evidence(row).plausible()`, then listed for good. A new track within 30 Hz (`kSamePlaceHz`, the detector's D) of an ended row, listed or hidden, goes on with it after a word space, and its corrections start after the earlier tracks' symbols. Rows ended over 60 s ago leave (with `--report` or `--decoded`, into the retired rows the files are written from, `set_keep_retired`, so no row's text is lost when it leaves). Past 4 256 symbols a row moves its oldest 256 out of its vectors (`kMaxRowSymbols` 4 000, `kTrimStep` 256): the list, the one-signal pane and the report's `text` then hold its last 4 000 to 4 256 symbols only. With `--decoded` those symbols go to the row's store (`TrackTable::set_keep_whole`, `TrackRow::stored`), which only that file reads; without it they are dropped. The vectors are the same either way, so the list, the pane and the report do not depend on it. The store holds per symbol its text's bytes, a length byte, a flag byte (left out; the table's own word space, stored at 0.0 and 0.0) and its start and end as 32-bit integers of ms (the 1 ms the file writes): 11 bytes for a symbol of one character, against 53 in the vectors (a 32-byte string, the source 4, the left-out mark 1, two doubles 16). A correction from index f (the row's base, the symbols of earlier tracks it goes on from, plus the decoder's index, counted from its own track's first symbol) below the trimmed count t keeps the store's symbols before f, of those not dropped, and sets t = f: the vectors then start at f, where the corrected text begins, and the next correction lands where the decoder means it (before `decoded-whole-1` t stayed, and a later correction of the same track landed t − f symbols too early). The decoder compares its whole text at a channel's end and when its leading stream changes (A.8e), so a correction can reach any depth; the store is not final. A hidden row that retires drops its store: no file holds hidden rows. A row leaves out a stretch its tracks heard from a neighbor where the neighbor's listed row holds it, and a hidden row that ends as a copy with text of its own waits as a faded one (A.6, "A neighbor's text"); the report and `--decoded` hold what the rows show.

**The app's `--decoded` file (`decoded_json`, `app/core/decoded_file.hpp`; `format_version` 4).** One JSON object on one line: `front_end`, `recording` and `tracks` with each row's `id`, `freq_hz`, `last_freq_hz` and `text` as before (what `kz4ap-bench --score-decoded` reads, which reads no other key, so it reads files of every version alike). Since version 4 each row is whole: `text` and `symbols` are what the row shows from its first symbol (`TrackRow::whole_shown`), its store's symbols and then its vectors' fed through the one rule of what a row shows (a left-out stretch as one word space), so a row past 4 256 symbols is no longer its end only; for any other row the file is as version 3 wrote it, but for `format_version` and `stored`. At the top also `stream_start_utc` (the stream's first sample, in the form a recording's sidecar uses, for example `2026-11-17T12:30:05.046Z`, or null), `stream_s` (the stream time at writing, s), `written_utc` (the system clock at writing), `lost_samples` (the report's `pipeline_lost_samples`) and `radio_resets` (null for a recording). Per row also `track_ids`; `born_s`, its first track's birth; `died_s`, the table's stream time when its last track's Died event was applied (the GUI advances that clock each tick, so up to one tick late), or the stream's end for a row live then, null while `live`; `start_s` and `end_s`, its span, from the earlier of `born_s` and its first character's start (a character decoded from the replay's kept past starts up to 2 s before the birth) to the later of `died_s` (`stream_s` while live) and its last character's end; `trimmed`, the symbols dropped from its head and not stored, so missing from the file (`TrackRow::dropped`; 0 in the app, which keeps whole rows with `--decoded`; in version 3 every symbol moved out past 4 256); `stored`, the symbols that came from the store, which the list and the report no longer hold (0 for most rows); and `symbols`, the shown characters as [text, start_s, end_s], the decoder's own times (`DecodedSymbol`) rounded to 1 ms (a stored symbol's when it was stored, the same values), whose texts concatenate to `text`. A word space the table puts in has null times: one for a left-out stretch, and one between tracks at one place, which the table stores at 0.0 and 0.0, so a " " at 0.0 and 0.0 is taken for the table's (no decoder's word space, a gap of 7 dits, has both). UTC of a character is `stream_start_utc` + its start_s.

**Stream start, live (`SdrplaySource::start_unix_ms`, `LiveStart`).** None until the radio's first block with samples arrives; then t₀ = t_arrival − n/f_s, the system clock (ms since 1970 UTC) at that block's callback less the block's n samples at the rate f_s (`first_sample_unix_ms`), stamped once: an empty block stamps nothing, and a reset never stamps again. The app takes it when it first writes the report, `--decoded` or `--calls`. It is late by the radio's and driver's buffering before the callback, not measured (heuristic: a few ms to a few tens of ms for a USB radio), plus the system clock's error. Stream time counts samples received, and the zeros filled for skips in the radio's numbers only with `--radio-fill-gaps` (below); after a gap not filled (`lost_samples` > 0, a radio reset, a real loss the numbers show, or one they do not show) every later character is dated early by the gap; the sample clock's drift against the system clock adds about 1.8 ms per hour at 0.5 ppm (an estimate, not measured). The file shows the total: lag = (`written_utc` − `stream_start_utc`) − `stream_s`, the gaps, the backlog not yet decoded and the drift, less the start's own lateness.

**Overflow.** `SdrplaySource::read`: when the driver's callback finds no room it sets a flag, and the next read empties the ring and counts the samples as lost. So one gap, not a click each read.

**The clock check (`DeliveryClock`, `SdrplaySource::on_samples`).** At each stream callback the source reads the performance counter, t_k (s), and the clock check adds the block's L_k samples to D_k, the samples delivered so far, and forms x_k = (D_k / f_s − (t_k − t_1)) × 1000 ms + C, C the losses already found. Derivation: the radio makes samples at f_s (1 + ε) by its crystal, ε its offset against the counter's, so the block ending with sample D_k was finished at D_k / (f_s (1 + ε)) and arrives a latency ℓ_k ≥ 0 later; hence x_k = 1000 (ε t_k − ℓ_k) + const to first order, and a loss of d samples before block k lowers every later x by 1000 d / f_s ms while a late block that only waited (a queue, a stall ridden out) is followed by blocks that catch up. Measured on the first trace (build/trace-1, 1 800 s at 192 kHz, an RSP1A on 80 m, 2026-12-09): blocks come in 96-block transfers (6 048 samples, 31.5 ms) handed over on the system timer's ticks, so ℓ is a sawtooth of about ±12 ms with a period of 1 to 2 s (the transfer's 31.5 ms against two ticks of 15.625 ms), and the 60 s median of ℓ wandered within ±1.6 ms over the run; ε = −4.30 ppm. Steps: (1) each window of `kWindowS` = 1 s of counter time (index ⌊(t_k − t_1) / 1 s⌋) gives v_w, the mean of its x_k within `kWindowTrimMs` = 20 ms of their median; (2) at each boundary b the sets B = {v_w : b − 20 ≤ w < b} and A = {v_w : b ≤ w < b + 20} (`kCompareWindows` = 20; each needs `kMinCompareWindows` = 10 windows with blocks) give s_b = m(B) − m(A) + 1000 ε̂ (c_A − c_B), m the mean of a set's values within `kSetTrimMs` = 10 ms of its median, c its windows' mean center (s), ε̂ the least-squares slope of v over the windows that have left the comparison (losses taken out), used once they span `kRateFitMinS` = 60 s; (3) boundaries with s_b > `kThresholdMs` = 6 ms form a run (a *shortfall*), and so do boundaries with s_b < −6 ms (a *catch-up*: what was late arrives, or the latency falls), each ended by `kEndWindows` = 3 boundaries inside ±6 ms or by a run of the other sign (the trimmed sets hold a step's level until it passes their median, so a step of d gives a run of about 20 boundaries at s ≈ d, not a peak); (4) the step is placed at the boundary c that maximizes the count of windows within 10 of the run on the before-side of the midpoint of the levels before and after it (m over the 20 windows before the run's first boundary and the 20 after its last, at least 3 each, `kLevelMinWindows`) before c and on the after-side from c on, ties to their median, and sized d = m(v_{c−20..c−2}) − m(v_{c+1..c+19}) plus the drift term (the windows c − 1 and c, one of which holds the step, left out; each set needs 10 windows); steps with |d| ≤ 6 ms are dropped. Then C += d, windows from c on count d back and c − 1, c are left out of later sets; (5) a shortfall is held: a catch-up placed within `kReverseWindows` = 40 boundaries after it adds its (negative) d to the latest shortfall held there, and once the boundary c + 40 has been compared with no catch-up run open that began by then, what is left, d′, is judged: a loss if d′ > 6 ms and the numbers confirm it (below), or d′ > `kClockOnlyThresholdMs` = 16 ms without them; otherwise it is dismissed. So a stall that catches up within 40 s, or a latency that rises and falls back, is no loss, and a lasting rise of the latency by up to 16 ms (the API service's thread waking on the 15.625 ms Windows timer in place of 1 ms: about +7 ms) is none either. The loss is placed at the first block of window c, to within one window (1 s), and reported about 20 + 40 = 60 windows (60 s) after it; none in the first 10 s of stream (the first comparison needs 10 windows before it). At the stream's end (`finish`, called when the source stops: `SdrplaySource::stop_stream`, which the app calls before its last `--report`, and the destructor) the open window closes, the last boundaries are compared with at least 10 windows after them (`kMinCompareWindows`), a run still open is taken and every shortfall still held is judged without waiting for its 40 boundaries: one the numbers confirm is a loss above 6 ms as before; a clock-only one is not judged, since a process starved up to the stop looks the same, and is counted *unjudged at end* (`radio_unjudged_at_end`: their count and total ms, over 16 ms each). A loss needs 10 whole windows after its own to be sized, so one in the last 11 s of the stream is not found. Each loss is listed in stream order (`RadioControl::radio_gaps`), noted in a recording's sidecar at its place in the file (`IqRecorder::note_gap_back`; disk losses since then make that place late by their size), counted (`radio_losses`, `radio_lost_samples`) and traced. Its UTC is t₀ + (k + losses found before it) / f_s. Confirmation: the numbering skips the source passes to the check (`on_numbering_skip`) whose block arrived within windows c − 3 to c + 2 sum to n ms; the loss is *confirmed* if n > 0 and |n − d′| ≤ `kSizeToleranceMs` = 4 ms, *clock-only* otherwise. Replay (`DeliveryClock.TraceReplay`, labeled measurement, desktop only; results in build/trace-1-analysis/sc3-trace-replay.log): the trace as it came gives no loss and no step taken, largest |s| 3.18 ms, ε̂ = −4.29 ppm; with blocks cut out for 10.17, 50.20, 500.06 and 1 000.12 ms at 300, 900 and 1 500 s (the later blocks keeping their times), each run once clock-only and once with a numbering skip of its size at its place: the 10.17 ms losses are found only with the skip (confirmed), the others both ways (clock-only, confirmed), each once, placed at the window it starts in (1 000 ms: the next), sized within −0.72 to +1.08 ms.

**The radio's numbers (`SampleNumbering`), corroboration only.** Each stream callback carries n_b, the block's first sample number (`sdrplay_api_StreamCbParamsT::firstSampleNum`, taken modulo M = 2²⁸ = `kModulus`, measured), and L_b samples. The expected number is e_b = n_{b−1} + L_{b−1} mod M, and the step s_b = n_b − e_b mod M (a counter of 32 bits taken mod 2²⁸ still steps right, 2³² being a multiple of 2²⁸). The first block, and a block with the reset flag after it, takes up its number, takes trust away and starts `kIgnoreBlocks` = 192 blocks that are passed over (no comparison); a reset after the first block is listed as a *reset* (loss unknown). Otherwise: s_b = 0 adds one to a run, and a run of `kTrustSteps` = 4 makes the numbers *trusted*; s_b ≥ M / 2 is a step backward by M − s_b, listed as *numbering_back* with that size if they were trusted, and trust goes; 0 < s_b < M / 2 while trusted is a *numbering skip* of s_b samples at stream index k = (samples received) + (zeros filled so far), reported as unverified and passed to the clock check; only with `SdrplaySettings::fill_gaps` (`--radio-fill-gaps`; off by default since `sample-count-2`) is it filled, when s_b ≤ `kMaxFillS` × f_s (2 s: 384 000 samples at 192 kHz), with s_b samples of 0 FS (I and Q) put into the ring and the recorder before the block; an untrusted mismatch is only counted (`unmatched_steps`). A skip keeps trust. Each place is listed with its index in the decoder's stream, k′ = k − (samples the ring had dropped by then), the index the stream runner's time counts, t = k′ / f_s, and, once the stream's start is known, its UTC, t₀ + k / f_s (every sample the radio made, the ring's losses included; an overflow found after the gap, whose ring held samples from before it, moves the decoder's place earlier than k′ by those) (the first 10 000; the counts go on). The wrap at 2²⁸ (1 398 s at 192 kHz, 350 s at 768 kHz) is no gap by the modular difference. Filler is a run of at least K = 64 consecutive exact 0 + 0j samples, from its K-th sample on (`kFillRunSamples`): the DC blocker passes those as 0 and leaves its average (A.6), so the filler reaches the spectrum and the channels as exact zeros, missing data; the run's first 63 samples pass the blocker as any sample (y = −d). The hiss estimate leaves out frames that are zero in every bin (its 1 s average holds; only the frames that straddle the gap's two edges count), and the segmental decoder's channel floor (`ChannelFloor::sigma2`) takes neither a value nor a step of its clock from the 64th envelope sample of a run of e = 0 exactly on. A channel does reach exact zeros on the app's path: the channelizer's FFT of a block of zeros is zeros and the front filter is FIR (test `OnTheAppsPathAFillersChannelIsExactZeros`). Without these two rules (this branch's first form, the review's derivation): the blocker turned the zeros into −d, a constant at 0 Hz, the hiss average fell as e^(−g / 1 s) through a gap of g s, 4.3 dB below the true hiss at g = 1 s and 8.7 dB at 2 s (derived), and the floor's 10% quantile over its 5 s window went to about 0 for gaps of 0.5 s or more until 4.5 s after the gap. A channel still reads the filler as key-up of the gap's length; the text sent in the gap is lost. Measured (decision log, 2026-12-09; `GapFill.Measurement`: a generated band of 8 stations at 6 to 30 dB SNR in 500 Hz, 48 kHz, 24 seeds, about 1 450 characters sent in the 5 s after each gap): the CER there, filled under the rule, is 0.028, 0.032 and 0.053 after gaps of 0.1, 0.5 and 2 s; filled as before the rule (1e-30 FS in place of zeros), 0.027, 0.030 and 0.069; spliced out, 0.027, 0.031 and 0.038; with no gap, 0.003, 0.001 and 0.002. The rule's effect, paired over seeds: +0.001 ± 0.001, +0.002 ± 0.001 and −0.015 ± 0.005 (one standard error).

**What the radio's numbers did on a real radio (2026-12-09; docs/plans/2026-12-09-radio-numbering-trace.md).** 32 min on 80 m at 192 kHz (an RSP1A, ADC 3.072 MHz, decimation 16, zero IF): 369 029 745 samples received = 1 922.03 s against a process wall time of 1 922.69 s, so at most 0.66 s was lost (the process started before the stream), yet 22 skips summing to 973 829 samples (5.07 s) and 6 steps back. Every block held 63 samples (369 029 745 = 63 × 5 857 615 blocks: 1 008 ADC samples, an RSP1A USB packet's, over 16). The skips: (a) six of 842 to 867 samples after every 26 or 27 blocks (8.5 to 8.9 ms of stream) in the first 0.06 s, sizes not whole blocks; (b) at 869 to 898 s a cluster of skips of exactly 193 536 samples (3 072 blocks, 1.008 s) and of 63 to 252 (1 to 4 blocks), with the steps back among them, and one more step back at 1 403 s. The hypotheses and what the callback trace would show under each: docs/plans/2026-12-09-radio-numbering-trace.md. The trace of a second run (build/trace-1, 1 800 s, same settings; 5 484 769 blocks, 0 trace rows lost) settled two of them: the one step back, at 1 398.44 s, went from 268 435 420 (a block of 63) to 27 = 268 435 420 + 63 − 2²⁸, a 28-bit wrap with no gap in the counter's time and no event (the first run's step at 1 403 s is the same wrap: its stream time included 5.07 s of fills); and the start-up skips came again, 621 then 842 or 843 samples after every 26 blocks, 8 in the first 192 blocks (two transfers, delivered 0.346 to 0.395 s after the start by the counter), with every change flag 0 and no event. Whether those were real losses the counter cannot tell (the first transfer has none before it; the burst times jitter by ±16 ms). After them the numbers never skipped in 1 800 s, and the delivered samples kept to the counter at −4.26 ppm with the 60 s median latency within ±1.6 ms: no loss over about 3 ms. The first run's 1.008 s jumps did not recur; that its net was about 1.2 k samples (from where its wrap fell) suggests they were undone by its steps back (inferred). Hence the clock check, the numbers as corroboration only, mod 2²⁸ and the 192 blocks passed over (`sample-count-3`).

**Callback trace (`RadioTrace`, `--radio-trace FILE`).** One CSV row per stream callback (the performance counter, s since the trace began, to 0.1 µs; `firstSampleNum`; the callback's `numSamples` and `params->numSamples`; the reset flag; `grChanged`, `rfChanged`, `fsChanged`) and per event callback (gain change with gRdB, lnaGRdB and currGain; power overload detected or corrected; device removed or failed) and per Update the program asks for (overload acknowledgment, gain), per numbering skip or step back (the block's number and the size, `skip` or `back`) and per loss the clock check finds (when found, with its samples, `confirmed` or `clock_only`), after a start row with the system clock's UTC and the counter's frequency. The callback stamps the counter and copies the row into a buffer allocated up front (no allocation in the callback), under a mutex; a thread writes every 100 ms; at most 2¹⁸ rows wait (86 s at 192 kHz; heuristic, two buffers of about 25 MB), past which rows are counted lost, and lost rows in the file say how many. A row counts as written only once its flush succeeded: after a failed write every row is lost, and the report (`radio_trace_error`) and the status line say so. About 3 050 rows/s at 192 kHz, about 0.55 GB per hour (50-byte rows; an estimate from the row length).

**Budget (`StreamRunner`, with a live source).** b, s of stream: the source's backlog (`IqSource::backlog_s`, the ring's), and
with a tap (A.15) for a live source the reader's queue besides; a recording's queue is never counted (an engine behind a recording
plays it slower, with or without a tap, and sheds nothing; a recording's backlog is 0). At each check, at least 1 s of stream after the last: grown = b > b_last + m, m = 0.05 s if b_last ≤ 0.25 s, else 0; g = grown ? g + 1 : 0. If b > 1 s, g ≥ 2 and live > 8: budget = max(8, ¾ live), and the engine closes the rest at its next block, ranked (proven, E) lowest first, `TrackEnd::Shed`, hold 8 s; a new track must then replace a weaker. Else if a budget is in force, b < 0.25 s and 5 s have passed since it changed: budget + 5; at `max_tracks` it goes away.

**Silence (`DeliveryWatch`).** No new sample from the radio for 5 s of wall clock: the status says so, a recording shows as recording nothing, the markers stop showing live. A recorder keeps its own ring, 10 s; its file is valid at any stop.

### Provenance

Decisions and their measurements: `docs/decision-log.md`, 2026-10-30 and 2026-10-31. Results: the results records under `docs/plans/`.

- Replay 2 s: heuristic. A keyed signal crosses the threshold within about 1 s of its start (τ = 1 s, A.6) and is then a candidate for 0.5 s. Valid while `average_s` and `birth_s` stand.
- Replay's rate, 100 tracks/s: heuristic, from CPU, set with one filter width: a replay cost 2 s × at most about 25 ms per channel-second (weak or wide real channels, 192 kHz, this desktop), 50 ms, so at most 5 CPU-seconds per second of stream, near 4 threads' capacity, in the worst burst. Two streams and the channel's age raise it about the same. Measured at `app-6`'s code: 400 stations at 768 kHz on 4 threads, as a file, 14.9 s of wall for 25 s of stream, longest read 0.21 s, which the ring's 5.46 s absorbs; on the stand-in radio no samples lost, no budget. The burst is short: 100 tracks/s has a maximum of 4 s at the cap of 400.
- Local floor's ±1 kHz: heuristic, wide against a station's few bins. Lower quartile: heuristic, set on 62 s of real 40 m.
- DC guard, removed (det-1): ±47 Hz had kept the radio's offset, read as `0 TOO0`, from opening tracks, and every station within 47 Hz of the center with it; the DC blocker takes the offset out instead (A.6).
- W, 5 switches/s, 4, 8, 14, 30 s, 3, 1, 5 nats/s: heuristics by measurement on one 62 s recording and generated bands.
- −8 nats/s: heuristic. Not a margin below real stations: on a 30 min recording, 9 of 57 tracks at real stations' places fell below it over a full window; `held_to_it` and the text test keep them.
- The largest R of the views (`judge_streams` 1; `track-judge-1`): a heuristic in the form of a filter bank's maximum, chosen by measurement. It is not a generalized likelihood ratio: each view has its own data and its own free key, and the maximum compares their rates, as the choice of stream compares their S − F (A.8e, also a heuristic). Why (measured, `EngineCopies.TwoCallersKeyingAtOnceKeepTheirTracks`, seeds 1 to 30: callers 60 Hz apart, A +29 dB S₅₀₀, B +21 dB S₅₀₀): over B's first 12 s the widest view reads R −12.3 to −13.5 nats/s with E 1 300 to 1 900 nats/s, so −R is 0.7 to 1.0% of E and rule 2 retired B's track in every draw while it read `KQ2RP KQ2RP`; the narrower view read −1.5 to −3.2 nats/s. B alone reads at least +36 nats/s on the widest view, beside A at +17 dB S₅₀₀ (B at +21 dB S₅₀₀) +6.3 to +6.6: what the widest view loses grows with the neighbor's keying in its passband (an on-off key explains two keyings at once, one Morse story only one). A carrier earns no timing on either view, so the maximum leaves rule 2 for it as it was (measured: `TrackJudge.ACarrierOnEveryViewStillGoesAfterAWindow`, `EngineJudge.ACarrierIsRetiredWhicheverViewsTheJudgeReads`); FT8 and speech are not measured on the narrower view. With two views, the maximum of two noisy rates lies above either, a bias not measured beyond the replay sets' track counts (results: `docs/decision-log.md`, 2026-11-23).
- The thresholds were all set on the widest view: keyed 3 nats/s, not keyed −8 nats/s, the strong-track gate E ≥ 1 000 nats/s and the 10⁻³ share. Applied to the larger of the views' rates they are not validated. Two cases they may miss: an unproven junk track kept alive because a narrower view reads R ≥ 3 nats/s (rules 1 and 3 then pass it by), and a proven track whose chosen view earns E < 1 000 nats/s, which rule 2 then exempts (`held_to_it`).
- E ≥ 1000 nats/s, 10⁻³: heuristics from generated strong stations.
- Text's q: fitted to 4 968 symbols of real junk (one recording), raised for T; 0.03 to the rest. −6, +8, +6 nats: Wald's bound gives P(reach +x under p) ≤ e^(−x) and P(reach −x under q) ≤ e^(−x) (derived for independent symbols from the models). As error rates on the air they are not valid: real junk is neither independent nor from q. They are heuristics.
- Holds 8, 30, 120 s, 60 s, 750 Hz, 4: heuristics on real 40 m.
- List's 60 s, 30 Hz: heuristics, the second the detector's D. 4 000 symbols: heuristic, 27 min at 30 WPM. The store's 11 bytes a symbol: derived from its layout (one byte of text for a letter, 1 + 1 + 4 + 4 bytes), before the vectors' spare capacity; its 32-bit ms hold stream times within ±2³¹ ms, 24.8 days.
- A live stream's start, late by a few ms to a few tens of ms: heuristic, not measured; t₀ = t_arrival − n/f_s is derived for a callback at the block's last sample, and anything the radio and driver hold before the callback adds to the lateness. The system clock's own error (Windows' time service) is added and not measured here.
- Sample-clock drift, about 1.8 ms per hour: an estimate, from an assumed 0.5 ppm offset of the radio's sample clock against the system clock (0.5 × 10⁻⁶ × 3 600 s = 1.8 ms), not measured on this radio; `written_utc` measures the total lag.
- Speed's formula: derived from PARIS (a dot 1.2 s / WPM) and the code's element lengths; valid while the claimed edges are unbiased: a clean 40 WPM station at +20 dB S₅₀₀ reads 39.92 to 40.10 WPM (measured, `SegmentalSpeed` test). 16 letters: heuristic, about 4 s at 40 WPM; a median, so with up to 7 junk letters among the 16 it stays within the range of the other letters' own speeds (derived).
- First retirement open: heuristic, chosen by measurement (A.6).
- Budget's values: heuristics. 5.46 s is derived: 2^k ≥ 4 s × rate, at each radio rate 2^k / rate = 5.46 s. Cap 400: heuristic; a 300-station generated band needs over 300 and the project's goal names 500 tracks on half the desktop.
- 7031.5 kHz, the default center: heuristic. Chosen to keep the DC guard off the 7030 kHz calling frequency; kept with the guard gone, since a radio's raised noise near its center opens short tracks there (A.6). No row within 47 Hz of it in the 30 min recording.
- The radio's sample numbers: the SDRplay API specification (v3.15, sections 2.10.2 and 3.21, in the API's install) gives `firstSampleNum`'s name and type (unsigned int, 32 bits) and the reset flag's meaning ("a re-initialisation has occurred within the API and that local buffering should be reset"), nothing more. That it counts samples at the delivered rate is inferred from the name; that it wraps at 2²⁸, not 2³², was measured (build/trace-1, 2026-12-09); whether it restarts at a reset is not known. The 192 blocks passed over (`kIgnoreBlocks`): measured, every start-up skip on both radio runs fell within the first 187 blocks (two 96-block transfers). The trust rule exists so that numbers meaning something else fill nothing. Since `sample-count-3` (docs/decision-log.md, 2026-12-09) the numbers only corroborate: losses come from the clock check, standard practice for a stream whose own counter cannot be trusted (compare the samples delivered against an independent clock). Its values: the 1 s window (`kWindowS`), about one period of the latency's sawtooth, heuristic; 20 windows a side (`kCompareWindows`), measured: on build/trace-1 with no loss the largest |s_b| over all boundaries is 4.3, 3.1 and 2.6 ms with 10, 20 and 30 windows a side (computed with plain set means), and 20 trades that noise against the delay before a loss is found; the threshold 6 ms (`kThresholdMs`), heuristic, about twice that 3.1 ms (the check's own largest |s| on the trace, 3.18 ms; the largest positive s 2.66 ms); the size tolerance and confirmation margin 4 ms (`kSizeToleranceMs`), heuristic, the 3.1 ms rounded up (the replay's size errors were within 1.1 ms); the trims (20 ms within a window, past the sawtooth's ±12 ms; 10 ms within a set, so that a window a stall moved is left out), the 3 boundaries that end a run and the 60 s before the drift is fitted, heuristic. The 16 ms for a clock-only loss (`kClockOnlyThresholdMs`): heuristic, one tick of the Windows timer (15.625 ms) rounded up, so that the latency's rise when the API service's thread wakes on that timer in place of 1 ms (about +7 ms, a mean of half a tick) cannot read as a loss without the numbers. The 40 boundaries in which a catch-up undoes a shortfall (`kReverseWindows`, 2 × 20): heuristic. The 3 windows at the fewest for locate's levels (`kLevelMinWindows`): heuristic. Validity: the 6 ms threshold, the 4 ms tolerance and the 20 windows rest on one trace, and a quiet one: one radio, one rate (192 kHz), one machine, 30 min, with no loss, no stall and no load beyond the live decode; another machine's timer, another rate or a loaded system may widen the sawtooth and the null s. To be validated on the radio (measure with `--radio-trace` and `DeliveryClock.TraceReplay`). 4 steps (`kTrustSteps`): heuristic, a few blocks. 2 s (`kMaxFillS`): heuristic, under half the ring's 5.46 s so that a filler does not itself overflow a ring the pipeline keeps near empty. Filling rather than only counting was decided 2026-12-08 (`sample-count-1`: stream time is the pipeline's only clock, and the decoders' timing is in dits, which a splice breaks) and reversed to report-only by default 2026-12-09 (`sample-count-2`, docs/decision-log.md): on the first real radio run the skips did not match the wall clock, and filling false skips put 5.07 s of silence into the stream and made every later time late by it. The 10 000 places kept and 100 reported: heuristics (memory and a page). 5 s before the app says the numbers are not usable (`kNumbersVerdictS`, main_window.cpp): heuristic, hundreds of blocks at any rate. The DC blocker's and the channel floor's rule for filler, a run of at least K = 64 exact zeros (`kFillRunSamples`): heuristic. A single exact 0 + 0j is no sign of filler: a 16-bit recording quantizes weak noise to zero often (1 156 to 41 704 isolated zeros per 240 s slice of three D1a recordings at 192 kHz, 2.7% of the samples of another), and an earlier form of this rule that took every exact zero for filler changed the decode of every real recording. At a per-sample chance of 0.027, independent, a chance run of 64 has probability 0.027^64, about 1e-100 (derived); a radio's filler is hundreds of samples or more (a 2.5 ms skip at 192 kHz is 480). With the rule, the decode of the three D1a slices and a generated 192 kHz band is byte for byte as before it; the recording with 2.7% zeros, which holds real runs of 512 and 4 096 zeros, changes only in the last digits: the same text, times, calls and rows, frequencies within 6.4e-5 Hz (decision log, 2026-12-09).

### Limitations

- A row's speed is its last 16 letters': where those are a caller's on the runner's frequency, or a junk row's, it is theirs.
- A stored symbol keeps the left-out mark it had when stored, 4 000 symbols back, far past the recheck's 30 s: a neighbor's row listed only later no longer takes such a stretch out, so the `--decoded` file can show it on both rows (a duplicate, not a loss). Only a correction reaching into the store changes it.
- A hidden row's store grows while the row lives (about 100 kB an hour at 2.5 symbols/s and 11 bytes a symbol) and is dropped when it retires still hidden: bounded by the row's life, and only with `--decoded`.
- The `trimmed = f` fix to a correction past the trimmed count applies with or without `--decoded`, so the list after such a correction is not main's before this branch (it was wrong there); on the 40 m hour of 2026-11-23 no correction reached past it.
- The rows that leave are kept whole for the files (`set_keep_retired`) at about 53 bytes a symbol: a single run of 24 h on the live corpus's bands would keep about 2.8 million symbols, about 150 MB (an estimate, backlog); the hourly logger holds a 24th of it.
- Text sent during a hold is lost, not late. Short overs and a carrier before a CQ can lose some; a runner with callers within 30 Hz can read as not keyed and retire (backlog).
- The views' maximum needs a narrower view through the whole window: where the decoder drops it at 10 s (not eligible: the widest filter, reading the neighbor too, read over twice its symbols), the widest view decides alone and a weaker caller beside a stronger one still retires at 12 s (3 of 30 draws of the two-callers scene). And the narrower view earns little more than its free key while the neighbor keys (−1.5 to −3.2 nats/s), above −8 nats/s by a margin of about 5 nats/s only.
- A hold can close a place on a real station up to 120 s; ±750 Hz up to 120 s if a wide signal returns.
- Rows of data and speech read as plausible stay on the track list: it is 35% to 63% junk. The call list beside it (section 11) has none of them; a view of the rows by plausibility is not built.
- A steady carrier that came first takes a station within 30 Hz of it. Beside one 0 to 10 dB re wanted stronger, at 45 to 90 Hz, a station reads CER 0.33 to 0.64 on the detector's path (0.98 to 0.99 before det-1); 10 to 20 dB stronger, 0.94 to 0.97 (det-1's cells, A.6). A carrier alone costs a few hidden T's and up to 14 s of a channel, then holds.
- The narrower stream's CPU is spent to at least 10 s of a channel's age, even on a channel the judge then retires.
- Replay near a recent neighbor reads what the channel holds, including its neighbor. A wait over about 0.5 s loses pre-roll, at the stream's start the least.
- For viterbi and bank the budget's rank is equal for all, so it sheds the oldest first.
- A replay's first block starts with its filter and level empty, as any channel.
- The radio's sample numbers are unverified: on the first real radio run they showed 5.07 s of skips that the samples received did not bear out (above), so gaps are reported, not filled, unless asked (`--radio-fill-gaps`), and a real loss leaves later times early by it.
- The clock check finds no loss in the first 10 s or the last 11 s of a stream, none of 6 ms or under, none of 16 ms or under that the numbers do not confirm, and reports a loss only about 60 s after it; it places a loss to within 1 s and sizes it to within about 4 ms (heuristic bound; within 1.1 ms on the one trace). Two losses less than about 20 s apart are taken for one, of their summed size, placed at one of them (not measured). A loss followed within 40 s by a catch-up (a stall that ends, a latency that falls) is reported less the catch-up, or not at all. A latency that rises for good by more than 16 ms, or a stall that lasts more than about 40 s before catching up, reads as a loss (not seen); a clock-only shortfall in about the stream's last 50 s (40 boundaries, plus the 10 windows the last comparison needs; a real loss or a stall not yet caught up) is not reported as a loss, only counted as unjudged at the end. A loss found while a recording runs is placed in the file by counting back from the file's end, so disk losses after it make that place late by their size. Losses are not filled: later times are early by them. The numbers corroborate only once trusted, after the 192 blocks passed over: a numbering skip in the first 192 blocks of a stream or a restart is not seen, and a reset's loss is of unknown size. A skip over 2 s is located but not filled, and later times are early by it. A filled skip reads as silence (key-up) on every channel: the text sent during it is lost, and a letter cut by it may read as two (not measured). The two spectrum frames that straddle a filled gap's edges, partly zero, still enter the hiss average (a dip of at most two frames' share of its 1 s). After a 2 s gap the CER in the next 5 s is 0.053 against 0.002 with no gap and 0.038 with the gap spliced out (measured, generated band, section above): the decoder recovers from a filled 2 s gap more slowly than from a splice, by 0.015 ± 0.006 in CER (not diagnosed). A run of 64 or more exact zeros in a recording (zero padding, a dropout) is filler too since `sample-count-1`. The ring's overflow (`pipeline_lost_samples`) is still not filled.
- The recorder does not flush to the disk; an operating-system crash can lose what the system holds.

## A.10 Parameters at a glance

| Parameter | Value | Where | Status |
|---|---|---|---|
| Input scale | b-bit integers × 2^−(b−1); 32-bit floats as stored | wav_reader.cpp | standard choice |
| Input rate | file's if 48 000 × 2^k samples/s (k = 0–4) or below 48 kHz; else the largest of those below, by L/M ≤ 4 096 | `decoder_rate_for`, `RationalResampler::kMaxFactor` | derived (the decoder's rates); the 4 096 heuristic |
| Resampler filter | Kaiser sinc, stopband from half the lower rate, transition (10/192) × the lower rate below it (10 kHz at 192 kHz: pass band to 86 kHz, −6 dB re the passband at 91 kHz), design value 82 dB re input for at least 80 dB re input (82.0 dB re input measured); 129 taps per phase at 96/125, delay 257.979 µs | `RationalResampler::kTransitionRatio`, `kAttenuationDb` | heuristic (Kaiser's formulas sourced; the transition chosen against CPU; 82 measured to meet 80) |
| Center from a file name | span edges when 0.8–1.001 fs apart, else the first `<f>Hz/kHz/MHz` word that is not fs | `center_hz_from_file_name` | heuristic |
| Listening filter (`kz4ap-listen`) | Kaiser sinc on the complex baseband, width B = 500 Hz at −6 dB re the passband, transition 0.4 B: passband ±0.3 B (150 Hz), stopband from ±0.7 B (350 Hz), at least 80 dB re the passband (design value 82 dB re the passband); 311 taps at 12 kHz, 209 at 8 kHz | `listen_filter_taps`, `kListenTransitionRatio`, `kListenAttenuationDb` | heuristic (B, the transition; Kaiser's formulas sourced; 80 dB re the passband tested) |
| Listening tone, rate, level (`kz4ap-listen`) | 600 Hz; 12 000 samples/s (or 8000); one gain per clip, its peak to −1 dBFS | `ListenConfig`; `kPeakDbfs` (listen_main.cpp) | heuristic |
| Listening filter as a receiver's (`kz4ap-listen --filter-center-hz`) | centered on that audio frequency instead of the tone, transitions 200 Hz wide (2400 Hz at 1500 Hz: −6 dB re the passband at 300 and 2700 Hz, within 0.01 dB of it from 400 to 2600 Hz) | `ListenConfig::filter_center_hz`, `kReceiverTransitionHz` | heuristic |
| Listening live: rates (A.15) | baseband 6000 samples/s; decimator and interpolator flat to ±800 Hz, stopband from 3000 Hz, design value 82 dB re the passband (452 taps at 192 kHz; 15 a phase to 48 kHz) | `LiveListener::kBasebandRate`, `kDecimatorPassHz` | heuristic (Kaiser's formulas sourced) |
| Listening live: pitch, filter, volume | pitch 600 Hz (200–1500 Hz); width 200 Hz (100–1000 Hz, ≤ 2.5 × pitch; 500 Hz until 2026-11-28), listen_filter_taps at 6 kHz (389 taps, delay 32.33 ms; the chain 39.75 ms); filter center max(pitch, 0.7 × width); volume −10 dB re the AGC's level (−60 to 0 dB), ramps of 5 ms | `LiveListenConfig`, `kMaxWidthPerPitch`, `kRampS` | heuristic; 200 Hz the coordinator's ruling on the owner's "much narrower"; the 2.5 and the center derived |
| Listening live: AGC | target 0.5 FS; attack τ 1 ms; look-ahead 5 ms; hang 0.5 s; decay τ 0.5 s (17.37 dB/s); cap: the noise 20 dB below the target, the noise the 20th percentile of 20 ms block powers over 3 s / its χ² value (Wilson–Hilferty); at most 100 dB re unity | `CwAgcConfig`, `CwAgc::kNoiseBlockS`, `kNoiseWindowS`, `kNoiseQuantile`, `kMaxGainDb` | heuristic; the χ² correction derived (approximate), the noise level measured within 1.5 dB |
| Listening live: tuning | a new station: ramp out, filters and the AGC (peak, look-ahead, noise) afresh, ramp in; a drift moves the mixer past 5 Hz | `kDriftDeadbandHz` | heuristic |
| Listening live: safety clip | every output sample to ±0.9 FS (+5.1 dB re the AGC's target) | `LiveListener::kSafetyClipFs` | heuristic |
| Listening live: buffer and output | margin 30 ms to start, + 20 ms an underrun, at most 150 ms, − 20 ms after 30 s without one and each 10 s after; start at margin + 30 ms; cut to the margin when the least fill over 2 s exceeds it by 40 ms, 2.5 ms cross-fade; at most 1 s; the runner's reader queue at most 2 s; device buffer asked 40 ms; file 48 000 samples/s, 10 ms timer | `ListenFeed::kMarginS` and the rest, `kQueueS` (stream_runner.cpp), `AudioOutput::kDeviceBufferS`, `kFileRate`, `kFileTickMs` | heuristic |
| Listening live: receiver audio (the plain decoder) | Re of the analytic stream, resampled to the output's rate; volume 0 dB re the recording's level (−40 to +20 dB), ramps of 5 ms; clipped at ±1 FS | `AudioPassThrough`, `kMinGainDb`, `kMaxGainDb` | heuristic (the range); Re = the audio derived |
| Listening live: Back (the plain decoder) | the reading moves back 10 s (to the stream's start at most); the engine takes only samples past those it has had | `PlainWindow::kBackS`, `PlaybackControl::rewind` | heuristic (10 s) |
| Receiver audio's rate | 48 000 complex samples/s | `kAudioEngineRate` | derived (the decoders' lowest rate) |
| Analytic filter | h(t) = w(t)[sinc t + j(1 − cos πt)/(πt)], Kaiser β = 8.078, 1 240 taps, transitions 200 Hz wide at 0 Hz and 24 kHz, design value 82 dB re the passband; center D + μ, μ the resampler's fraction of a sample; overlap-save, FFT 4 096 | `analytic_filter_taps`, `kAnalyticTransitionHz`, `kAnalyticAttenuationDb`, `AudioAnalytic` | form standard (sourced); Δ, A and the FFT size heuristic; the delay's removal derived |
| Receiver audio's range searched | 100–3000 Hz unless the bench's `--passband-hz` (the app: no setting); bounds the detector's peaks and local floor and the receiver profile's bins | `kAudioPassbandLoHz`, `kAudioPassbandHiHz`; `EngineConfig::passband_lo_hz`, `passband_hi_hz` | heuristic |
| Receiver profile (A.8d) | per band bin, the 10% quantile over time of the frame power, ln-domain stochastic approximation, τ 10 s, step × max(1, 469/n), ξ × running mean for the first 1 s; S̃ the median over ±2 bins; the level the median over ±500 Hz and ±10 dB re S̃ of a(j)/S(j), ÷ β₅₀, a the 1 s average for the detector and a 64 ms one for N₀ | `ReceiverProfileConfig` (`quantile`, `time_s`, `smooth_bins`, `region_hz`, `region_db`, `level_s`); `EngineConfig::receiver_audio`, `receiver_profile` | heuristic (values); the update's form sourced (Robbins–Monro 1951; Stahl et al. 2000); ξ, η and β₅₀ derived |
| Receiver audio: detector floor and turnover | max(L(k), 0.5 S(k)) per band bin, ÷ 4 on the detector's bins, clamped to the band; a peak within D 6 dB over a track's level takes the track | `Engine::give_detector_floor`, `receiver_detector_floor`, `ReceiverProfileConfig::own_factor`, `SignalDetector::set_floor_fs2`, `DetectorConfig::turnover_jump_db` | ÷ 4 derived; 0.5 and 6 dB heuristic |
| Receiver profile: start, silence, own keying, shape change | the empirical 10% quantile of the first 48 frames; held while the band is 10 dB under its noise with no bin 10 dB over the card's floor, bridged 0.5 s, up to 120 s; S_n the same quantile over key-up frames (under 50 S_n), keyed bins (h > 0.15) out of R(k); restarted when 4 bins in runs of 4 or more have had their share under S (1 s) under 0.02 or over 0.8 for 1 s, stations' bins (M₂/M₁² < 1.4, or lifted 0.05 N by a tonal bin's Hann leakage, exact form) left out (out of R(k) at a lift of 0.25 N), frames pumped under −6 dB re the profile within 0.5 s of one that was not learned into nothing | `ReceiverProfileConfig::silence_db`, `silence_contrast_db`, `bridge_s`, `hold_s`, `mismatch_s`, `mismatch_bins` | heuristic (the false-alarm chances and the bias derived) |
| Plain decoder: turnover | another live row within 250 Hz of the pitch and 60 Hz of the followed one, with 4 own characters started since the followed one was last heard; the text kept | `kTurnoverChars`, `kTurnoverHz`, `turnover_pick`, `SignalFollow::follow_on` | heuristic |
| Plain decoder: recording | the sound card's mono audio at its rate, 16-bit PCM WAV, header rewritten every 0.5 s of audio; refused while no sound card runs | `MonoWavRecorder`, `PlainWindow::start_recording` | heuristic (0.5 s) |
| Receiver audio's waterfall scale | automatic floor 5 dB below the rows' 90th percentile instead of their median | `NoiseFloorTracker::kReceiverAudioQuantile` | heuristic |
| Receiver audio live: ring | at least 4 s of audio, a power of two (5.46 s at 12 and 48 kHz); emptied on overflow (one gap, counted) | `AudioCapture::kRingS` | heuristic, as the SDR's |
| Receiver audio live: reads | at most 0.1 s of audio each; 2 ms waits on an empty ring | `ReceiverAudioSource::read` | heuristic |
| Sound device's buffer | 1 s aimed at (ten times the bytes, for Qt 6.8.3's unit error), the granted size read back; clock check: a jump of the shortfall over half the buffer + 0.25 s within 10 s is a loss, warned of for 10 s; the card's rate, ppm, reported after 60 s; zeros warned after 5 s | `SoundCardInput::kDeviceBufferS` | heuristic |
| Receiver audio's waterfall | the range searched and 100 Hz beyond each edge (display only) | `kPassbandMarginHz` | heuristic |
| Plain decoder: panes | 1 to 3 | `kMaxPlainPanes` | owner ("one or a very small number"); 3 heuristic |
| Plain decoder: nearest the pitch | the first pane follows the live row nearest the pitch within 250 Hz; moves to one more than 50 Hz nearer | `kNearPitchHz`, `kSwitchMarginHz` | heuristic |
| CW pitch, sideband | 600 Hz, upper; RF = dial + (f − pitch), lower: dial − (f − pitch) | `AudioOptions` (bench) | heuristic (the pitch); the formula derived |
| Bin width Δf | ~23 Hz (rule: largest power-of-two N with Δf ≥ 20 Hz) | `choose_fft_size` (engine.cpp) | heuristic |
| Hop / overlap | N/2, 50% (largest hop keeping Hann constant-sum) | engine.cpp | standard choice |
| Spectrum window | periodic Hann (ENBW 1.5 bins = 35.2 Hz) | spectrum.cpp | standard choice |
| Impulse blanker: on | on, a pulse's power P added to σ² where P ≥ σ² (`threshold_db` 0 dB re σ²); off (bench `impulse_mode=0`); segmental path only | `ImpulseBlankerConfig::on`, `threshold_db` | on chosen by measurement; the 0 dB heuristic (no effect from −10 to 0 dB re σ² on the ear clips) |
| Impulse blanker: occupied bins | 1 s average ≥ +6 dB re the subband's lower quartile of averages, ±2 bins | `occupied_db`, `occupied_guard_bins`, `average_s` | heuristic (±2 bins Hann's main lobe, derived) |
| Impulse blanker: subbands | 12 kHz rounded to a power of two of bins (512: 16, 8, 4 subbands at 192, 96, 48 kHz); a subband counts with ≥ 25% of its bins quiet; at least 4 needed | `subband_hz`, `min_quiet_share`, `min_subbands` | heuristic |
| Impulse blanker: noise | median over 1 s of the frames' median quiet power / ln 2; nothing read in the first 0.5 s | `noise_memory_s` | ln 2 derived; 1 s, 0.5 s heuristic |
| Impulse blanker: a pulse | the subbands' lower quartile of excess ≥ 1 (re the noise) and the upper ≤ 4 × the lower; its power their median; a run cut at 0.2 s | `gate`, `flat_ratio`, `max_run_s` | heuristic, chosen by measurement (the ratio against simulated quartiles, 2.6 at the 99th percentile) |
| Impulse blanker: response | G²[d], the channel and front filters' \|g\|² by channel sample, from d = 14 (below it under 10⁻⁴) | `SegmentalParts::impulse_response`, `impulse_lead` | derived; the 10⁻⁴ heuristic |
| Power average τ | 1 s (≈ 94-frame boxcar on the band's 21.33 ms frames; ≈ 23 frames on segmental's path's 85.3 ms) | `DetectorConfig::average_s` | heuristic |
| Detection threshold / hysteresis, band's spectrum (not segmental's path) | 6 dB / 3 dB SNR per bin (35.2 Hz) | `DetectorConfig` | heuristic |
| Noise floor | median of all bins (receiver audio with viterbi or segmental: per bin, from the receiver profile) | signal_detector.cpp | heuristic |
| Detection warm-up | 1 s from the first frame (equal to the average's τ) | `DetectorConfig::average_s` | heuristic |
| Persistence before a track | 0.5 s | `DetectorConfig::birth_s` | heuristic |
| Candidate tracking, band's spectrum (not segmental's path) | may move ±23 Hz (1 bin at 23.4 Hz) between frames | `DetectorConfig::candidate_step_hz` | heuristic |
| Track timeout | 10 s | `DetectorConfig::death_s` | heuristic |
| Track following and attribution (Matched path) | each track follows its own peak within D_ch = 47 Hz (at least 3 dB above the floor); a new peak within D_ch of a track's current frequency belongs to it | `DetectorConfig::attribution`, `attribution_distance_hz` (set from `EngineConfig::channel_distance_hz`) | heuristic (owner decisions 2026-09-29, option 1) |
| Attribution (Envelope path) | frequency fixed at birth; peaks less than 3 bins (70 Hz) from a track's bin belong to it | `DetectorConfig::min_separation_bins` | heuristic (milestone 1) |
| Peak neighborhood, band's spectrum (not segmental's path) | ±47 Hz (±2 bins at 23.4 Hz) | `DetectorConfig::peak_radius_hz` | heuristic |
| Track level neighborhood, band's spectrum (not segmental's path) | ±23 Hz (±1 bin at 23.4 Hz) | `DetectorConfig::level_radius_hz` | heuristic |
| Tracker anchor (Matched path) | the detector's current frequency for the track, set before every channel block; the tracker fine-tunes within ±12 Hz of it | `Decoder::set_frequency_anchor_hz`; `FrequencyTrackerConfig::fine_tune_hz` | heuristic (owner decisions 2026-09-29, option 1) |
| Max tracks | 400 | `DetectorConfig::max_tracks` | heuristic |
| Channel bins / decimation | 64 / D = N ÷ 64 (r = 1500 samples/s) | `EngineConfig::channel_bins` | heuristic within derived bounds |
| Channel filter cutoff | ±150 Hz (−6 dB relative to the passband) | `EngineConfig::channel_cutoff_hz` | heuristic |
| Channel filter | Blackman-windowed sinc, N/2+1 taps (21.3 ms) | channelizer.cpp | standard choice; length derived from the hop |
| Cutoff limit | cutoff + ½·5.5·fs/taps ≤ r/2 | channelizer.cpp | derived |
| Following the detector (viterbi and segmental only) | the channel's bin moves, from the next block, to the bin nearest f_det when \|f_det − f_bin\| > Δf/2 = 11.71875 Hz; the block is shifted by −(f_det − f_bin), f_det held over the 32-sample block (21.33 ms); at a move the shift's phase gains (f₁ − f₂)(t₀ − D_g), D_g = 1/(4Δf) = 10.667 ms | `ChannelFollower`, `Channelizer::set_center_bin`; engine.cpp | half a bin derived; the hold per block the plan's (O3: the detector's update interval); D_g derived (the channel filter's group delay); for these decoders only, a ruling (plan O2) |
| Oracle frequency (viterbi, segmental) | the label's: f = frequency_hz + drift_hz_per_s·(t − drift_origin_s) of the segment in force at the block's start; one segment for a single station, one per transmission of a QSO at freq_offset_hz + the sender's offset_hz | `EngineConfig::oracle_frequency_tracks`, `OracleSegment`; `oracle_frequency_track` (bench) | the generator's own frequency law (A.11, "Oracle frequency") |
| Envelope smoothing | ¼ dit | `ClassicalDecoderConfig::smoothing_dits` | heuristic |
| Level attack / decay | 4 ms / 3 s | `ClassicalDecoderConfig` | heuristic, test-confirmed |
| Squelch | mark ≥ 3 × space | `ClassicalDecoderConfig::squelch_ratio` | heuristic, test-confirmed |
| Key thresholds | 60% down / 40% up | classical_decoder.cpp | heuristic |
| Glitch limit | 0.3 dit | `ClassicalDecoderConfig::glitch_dits` | heuristic |
| Dit/dah boundary and width | 2 dits, 0.08 (log) | classical_decoder.cpp | heuristic |
| Character / word gap | > 2 / > 5 dits | classical_decoder.cpp | heuristic (the conventional midpoints between the nominal 1, 3 and 7 dits) |
| Speed window / range | 24 marks, 5–60 WPM | classical_decoder.cpp | heuristic |
| Edge-shortening ratio band | 3.0–3.85 | classical_decoder.cpp | measured |
| Decoder | Matched (the bench's default), Envelope, the bank, viterbi or segmental | `ClassicalDecoderConfig::front_end` (`FrontEnd::Bank` makes the engine create a `BankDecoder`, `FrontEnd::Viterbi` a `ViterbiDecoder`, `FrontEnd::Segmental` a `SegmentalDecoder`); `kz4ap-bench --decoder` (`--front-end` its old alias) | Matched default and Envelope owner decisions 2026-09-29; the bank selectable (owner decision D1, 2026-10-03); viterbi selectable (the first prototype's plan, D2); segmental selectable (decision log, 2026-10-30) |
| LLR keying hysteresis (Matched) | g > +1 nat down, g < −1 nat up; the key-up threshold, −1 nat, is also the evidence that a mark's start was observed (row "Marks not counted for speed", Task 16) | `ClassicalDecoderConfig::llr_hysteresis` | heuristic |
| Filter follows speed after (Matched) | 8 marks in the speed window (8 new ones after a re-acquisition) | `ClassicalDecoderConfig::follow_after_marks` | heuristic |
| Dit-estimate growth bound (Matched) | decided: at most ×1.25 per mark while the filter follows the speed, and the filter's own dit at most ×1.25 per mark from its first follow step (from the 20 ms acquisition dit). Applied at each key-up counted for speed; a dropout merge restores the state before the merged mark's update, so each physical mark is bounded once (Task 15) | `ClassicalDecoderConfig::max_dit_growth` | heuristic value (owner decisions 2026-09-29); applied per physical mark (derived from the code, Task 15; re-measured in Task 17: 2a record, sections 3.7, 3.8 and 8.3) |
| Marks not counted for speed (Matched) | a mark whose key-down came with no keyable key-up sample (log-odds below −1 nat) seen since the last sample on which keying was impossible (warm-up, squelch closed) | `ClassicalDecoder::step_matched`, `key_up_seen_` | derived rule, no new parameter: its threshold is the key-up hysteresis, −1 nat (Task 16; measured in Task 17: 2a record, sections 3.8 and 8.3) |
| Re-acquisition (Matched) | after max(0.5 s, 12 dits) of key-up: filter back to 60 WPM, ŝ, the frequency average and the speed window restart; the old speed window and the narrow filter come back if nothing is keyed within 2 s | `ClassicalDecoderConfig::reacquire_after_dits`, `reacquire_min_s`, `reacquire_window_s` | heuristic |
| Matched filter | boxcar, K = round(0.8·dit·r), starts at 60 WPM (16 ms, K = 24), clamped to 16–192 ms (60–5 WPM; K = 24–288) | `MatchedFrontEndConfig` | derived shape; β and start heuristic |
| Likelihood | Λ = −a²/2 + ln I₀(a·x); prior P₁ = 0.44 | matched_front_end.cpp | derived |
| Amplitude / noise estimates | τ_a = 0.5 s (EM, p-weighted) / τ_n = 2 s (middle tap below κ = 1.75, neighbors below κ_n = 4, truncation mean 0.632 divided out) | `MatchedFrontEndConfig` | heuristic; the truncation correction derived |
| Noise floor | 10th percentile of 64 samples of \|v\|² taken K apart, over 2·(−ln(1 − 0.1/0.25))·2.5; a lift caps W_n at 10.67 ms of samples and restarts ŝ only if the floor exceeds 4·σ̂_v² | `MatchedFrontEndConfig::floor_*` | heuristic; the occupancy bound derived, c = 0.25 from computed clean fractions of continuous text |
| Matched warm-up | 0.32 s at K = 24; 20th / 90th percentiles, weight 0.1 × its length | `MatchedFrontEndConfig::warmup_s` | heuristic |
| Matched squelch | a ≥ 3·(T_v/16 ms)^(1/4), T_v = K/r the filter duration (3·(K/24)^(1/4) at r = 1500 samples/s) | `MatchedFrontEndConfig::squelch_a`, `squelch_exponent` | 3 heuristic; the duration scaling derived |
| Frequency discriminator lag | τ_L = 8/r = 5.333 ms (`lag_s` = 5.33 ms rounded to whole samples at r = 1500 samples/s); unambiguous range ±1/(2τ_L) = ±93.75 Hz | `FrequencyTrackerConfig::lag_s` | heuristic within derived range |
| Frequency average | τ_f = 0.5 s of key-down weight; moves the NCO at weight ≥ 0.6 and coherence > 0.3, every 21.3 ms | `FrequencyTrackerConfig` (`tau_s`, `min_weight`, `min_coherence`, `update_interval_s`) | heuristic; the resulting accuracy measured (median 0.11 Hz at S₅₀₀ = 5 dB, 0.13 Hz at S₅₀₀ = 0 dB, group F; A.7) |
| Fine-tuning range | ±12 Hz around the anchor (the detector's frequency for the track); farther estimates are discarded; the NCO jumps to an anchor more than 12 Hz away | `FrequencyTrackerConfig::fine_tune_hz` | heuristic (owner decision 2026-09-29, option 1) |
| NCO range | ±75 Hz | `FrequencyTrackerConfig::max_offset_hz` | heuristic |
| Bank ladder (decoder: bank) | L_k = 9.6 ms × 1.1^(k−1), k = 1…32 (9.6 to 184.3 ms): 0.8 dit at 100 to 5 words/min; ratio 1.1 | `BankConfig::min_wpm`, `max_wpm`, `ladder_step`, `length_dits` | WPM range and ratio owner; length 0.8 dit heuristic |
| Bank branch filter | boxcar, N_k = round(L_k · r) samples (14 to 276 at r = 1500 samples/s), zeros before the stream | `bank::branch_samples`, `bank::boxcar` | derived from the ladder |
| Bank envelope likelihood | Λ = −a²/2 + ln I₀(a·x) nats; p = logistic(g), g clipped to ±50 nats | `kz4ap::envelope_llr` (shared with Matched), `bank::logistic` | derived; clip a numerical choice |
| Bank noise method | "spectrum": branch 1's three-tap level × spectrum ratios (variant (a)); "spectrum-level" (variant (b)) and "branch" (per-branch three-tap fallback) selectable | `BankConfig::noise_method`, `bank::make_noise` | measured (prototype E10) |
| Bank three-tap noise level | κ = 1.75, κ_n = 4, τ_n = 2 s, truncation mean m(κ) = 0.632 divided out; warm-up 0.32 s of non-zero input, 20% quantile (numpy "linear") / (2·(−ln 0.8)); floor 10⁻²⁰ FS² (−200 dBFS) | `BankConfig::noise_guard`, `neighbor_guard`, `noise_tau_s`, `noise_warmup_s`; `bank::ThreeTapNoise` | heuristic (Matched's, milestone 2); m(κ) and the warm-up scale derived; floor a numerical choice |
| Bank noise: exact zeros | an exact-zero input sample enters no warm-up, recovery history or count (an all-zero block updates nothing); taps count from 2N_k samples after the sample following the latest exact zero; an all-zero spectrum segment is not offered, an exact-zero sample is left out of the mask; σ² unknown (nothing keyed or published) until the first non-zero block | `bank::ThreeTapNoise`, `bank::SpectrumNoise`, `bank::BankChannel` | derived (a receiver's output carries noise: zeros are missing data; Plan B, B3) |
| Bank noise: stuck-level recovery | when branch 1 has accepted no tap for 8 s (4 τ_n) of non-zero input, every branch's σ² is set again by the warm-up rule over its last 0.32 s of non-zero input | `BankConfig::noise_stuck_s`; `bank::ThreeTapNoise` | heuristic (8 s, seconds because the noise has no keying speed); the gate on branch 1 derived for rectangular keying (a tap needs 3N_1 = 42 samples, a character space at 100 words/min is 54) and measured (no firing on the development set); Plan B, B3 |
| Bank noise spectrum | segments T_seg = 256/1500 s = 170.7 ms (M = 256 samples, bins 5.86 Hz at 1500 samples/s), periodic Hann; exponential average τ_n = 2 s (β = 0.0818 per segment); smoothed ±25 Hz (±4 bins); W_k from 16 points per bin | `BankConfig::segment_s`, `spectrum_smoothing_hz`; `bank::SpectrumNoise` | heuristic; 16 points a numerical choice |
| Bank spectrum mask | a sample is left out if \|v_1\|² ≥ κ_n·2σ²_v,1 anywhere from g before it to (N_1 − 1)/r + g after it, guard margin g = 0.5·L_1 = 4.8 ms (7 samples at 1500 samples/s; stage 1: 20 ms); a segment enters if ≥ 50% is left in | `BankConfig::guard_margin_s`, `min_clean_fraction` | heuristic (g: owner, stage-2 spec section 3.3, Plan B task B4b; class: seconds tied to branch 1's filter) |
| Bank mask bias b_mask,k | 0.8381 (k = 1) … 0.7812 (k = 32), dimensionless; divides each branch's spectrum reading (stage 1's 0.8370 … 0.7852 at 20 ms) | `BankConfig::mask_bias` | measured (Plan B B4b, white noise, 200 seeds: 1001–1200, 60 s each; adopted by B4d; valid only for the defaults at 1500 samples/s) |
| Bank keying log-odds and hysteresis | g = Λ + ln(P₁/(1 − P₁)) nats, P₁ = 0.44 (−0.2412 nats); down at g > +1 nat, up at g < −1 nat | `BankConfig::prior_key_down`, `hysteresis_nats`; `bank::BankKeyer::step` | P₁ derived (PARIS: key-down 22 of 50 dit units); h heuristic |
| Bank squelch | a_k ≥ a_min,k = 3·(L_k/16 ms)^(1/4) (2.622 at k = 1 to 5.525 at k = 32), dimensionless | `BankConfig::squelch_a`, `squelch_ref_s`, `squelch_exponent` | 3 heuristic; L^(1/4) scaling derived |
| Bank amplitude EM | τ_a = 0.5 s of key-down weight (α = 1.332·10⁻³ per sample at 1500 samples/s), p-weighted, one step per block | `BankConfig::amplitude_tau_s`; `bank::BankKeyer` | heuristic (heuristic running form of an EM update, as Matched) |
| Bank unknown-amplitude test | key down at x > x_on,k (4.6428 at k = 1 … 4.2036 at k = 32, dimensionless), up at x < x_off = √(−2 ln 0.3) = 1.552; target R_fa = 0.01 false marks/s per branch | `BankConfig::x_on_values`, `release_probability`, `false_marks_per_s` | x_on measured (E9a); release probability heuristic; R_fa heuristic target kept by E9b |
| Bank amplitude seed and re-key | while unknown: ŝ² = 90% quantile (by selection, bit for bit the sorted form; B4f) of the last ≤ 4 × W_min of keyed \|v\|² − 2σ², FS²; ready to re-key after W_min = 0.8 s of keyed time on every branch (memory 3.2 s); `rekey_after_s` must be positive (0 s, which once selected the removed variants, is refused); class: seconds (stage 1's measured 0.8 s, E9b) | `BankConfig::rekey_after_s` (0.8), `seed_memory_rekeys`; `bank::check_rekey_times`, `bank::BankKeyer`, `bank::rekey` | 0.8 s measured (E9b, stage 1; the default again since Plan B's B4g, owner 2026-10-06); memory and 90% quantile heuristic |
| Bank re-key wait, variants (removed) | in dits, 16.7 d_k (B4a), and in marks, 8 provisional marks (B4e), with two guards (B4f); removed 2026-10-07 | — | measured: Plan B record, sections 6, 11 and 12 |
| Bank duration-fit classes | dit T + w, dah qT + w; element space T − w, character gap 3 T_g − w, word gap 7 T_g − w (s); log-normal in ln d, s_c² = σ_ln² + σ_t²/μ_c², σ_ln = 0.15 (marks), 0.25 (spaces); priors 0.5716 / 0.4284 (marks), 0.6467 / 0.2379 / 0.1154 (spaces) | `BankConfig::sigma_ln_mark`, `sigma_ln_space`; `bank::class_priors` | σ_ln heuristic; priors derived (VE3NEA tables) |
| Bank timing resolution | σ_t² = 2 (L_k / max(a, 1))² + 2 / (12 r²), s² | `bank::resolution_var_s2` | derived (first order, high SNR) |
| Bank outlier class | ε = 0.05, log-uniform on 1 ms–10 s (−5.216 nats in ln d); durations clamped to that range | `BankConfig::outlier_prior`, `outlier_range_s` | heuristic |
| Bank fit memory | N_mem = 48 marks and spaces, λ = e^(−1/48) = 0.97938; tables untruncated; refinement and quality on the last ⌈4 N_mem⌉ = 192 (tail e^(−4) = 1.8%) | `BankConfig::fit_memory`; `bank::DurationFit` | N_mem measured (E4); the 1.8% tail derived |
| Bank fit grid | T 12 ms to 242.2 ms in 1% steps (303 points); q ∈ {3, 4, 5}; w/T ∈ {−0.4, 0, 0.4, 0.8}; T_g/T ∈ {1, 1.59, 2.52, 4, 6.35} | `BankConfig::t_grid_step`, `q_grid`, `w_grid`, `tg_grid` | q, w, T_g grids measured (E5, "coarse"); T step placeholder kept by E5 |
| Bank T_P prior | −π (ln T − ln T_P)² / (2 σ_P²) nats, σ_P = 0.1 in ln T | `BankConfig::prior_sigma_ln` | heuristic |
| Bank fit refinement | 2 Gauss–Newton steps in ln d, damping 0.2 T per parameter; T ≥ 0.1 ms, w ∈ [−0.6, 1.2] T, qT ∈ [2, 6] T, T_g ∈ [0.8, 10] T; kept only if the weighted log-likelihood does not drop | `BankConfig::refine_iterations`; `bank::DurationFit::refine`, `best` | heuristic; the 0.1 ms floor a numerical choice |
| Bank fit grid constants | ln μ, 1/μ² and a validity flag per class and grid point (432.7 kB with the defaults), built once per process per configuration and shared, immutable, by every fit of a configuration with bit-identical values of the 13 fields they read; freed when no fit uses them | `bank::DurationFit::shared_model` | a memory choice with no arithmetic effect (Plan B B1: tested bit for bit across threads; development-set texts identical) |
| Bank fit evaluation | ℓ_total = m + ln(1 + Σ e^(x − m)) over the observation's kind of classes and the outlier, in one pass, the others added after the largest's 1; terms more than 40 nats below m left out, and a grid class's ln s_c² skipped when its bound (with σ_ln² for s_c²) is more than 41 nats below the outlier's −5.216 nats; logaddexp skips exp and log1p at \|x − y\| ≥ (58 − k) ln 2 nats (38.8 nats at k = 2) | `bank::DurationFit::grid_loglik`, `terms`, `log_sum_exp`, `logaddexp` | the 40 nats and the skip threshold derived (no bit changes against the one-pass sum, which starts at the largest term's 1, respectively against numpy's formula; both tested bit for bit); the one-pass sum changes ℓ_total by ≤ 1.3 · 10⁻¹⁵ nats (measured, Plan B B2(a); development-set texts and records identical) |
| Bank fit exp and ln | SLEEF 3.9.0 `_u10` (stated error bound 1.0 ulp) on arrays: grid points in blocks of 256, the retained history at once; finz (FMA) on AVX-512F (8 doubles) or AVX2 + FMA (4), else cinz on AVX-512F, AVX or SSE2 (8, 4, 2), chosen at run time; changes ℓ_total by ≤ 1.001 · 2^−52 · (5 \|ℓ_total\| + 14.3 + \|ln σ_ln²\|) nats against the C library's | `bank::vecmath` (`engine/src/bank/vecmath*.cpp`); `bank::DurationFit::grid_loglik`, `terms`, `refine` | the bound derived (1 ulp per call through the formula, assuming the C library's exp and ln within 1 ulp as SLEEF's; tested on the sweeps); the implementation order measured (Plan B B2(b)); the block of 256 a heuristic (stack scratch of 25 856 B, no measured effect claimed) |
| Bank periodicity method | the comb on Π = 2T over branch 1's posterior p (the edge comb and the spectrum fit are not ported) | `BankConfig::periodicity_method`; `bank::Periodicity` | owner (E1); Π = 2T derived |
| Bank periodicity input and updates | p averaged to r_P = r / max(1, round(r / 750 samples/s)) (750 samples/s at r = 1500 samples/s); recomputed every 0.25 s of p (375 samples at 1500 samples/s) | `BankConfig::periodicity_rate_hz`, `periodicity_update_s` | heuristic |
| Bank periodicity windows | 5 and 10 s (3750 and 7500 samples at 750 samples/s), the same for every candidate τ_c; the shortest confident window gives T_P; the comb's reach τ_c ≤ W/18.3 (273 ms, 4.4 words/min, in the 5 s window), so every candidate is in reach of both; class (2) seconds, a latency after a change; stage 1's 2, 5 and 10 s with `--set periodicity_windows_s=[2,5,10]` | `BankConfig::periodicity_windows_s` (`kStage1PeriodicityWindowsS`); `bank::Periodicity` | values placeholder (stage 1's, E2) less the 2 s window, dropped on a measured failure below 10 words/min (owner, 2026-10-07); seconds the owner's decision (2026-10-06; Plan B, B4d); reach derived |
| Bank periodicity windows, variants (removed) | per candidate, N_w · τ_c (B4a), and one per row following the selected branch's dit, N_w · T̂ (B4a-C); removed 2026-10-07 | — | measured: Plan B record, sections 6 and 6.6 |
| Bank comb teeth and width | 4 teeth at kΠ, k = 1…4, negative teeth at (k ± ½)Π, each ±0.075 Π (±15% of T) wide; score = mean contrast, dimensionless; biased autocorrelation | `BankConfig::comb_teeth`, `comb_width`; `bank::comb_estimate` | placeholder (E3), not measured for the comb on 2T; biased estimate heuristic |
| Bank comb confidence | T_P counts when its window's score ≥ 0.03 (dimensionless) | `BankConfig::comb_confidence_min` | placeholder (E1) |
| Bank text model | ln(w / 2688) nats per character (VE3NEA's table); valid codes missing from it ln(8/2688) = −5.817 nats; "*" ln(10⁻⁶) = −13.816 nats; mean over the branch's last 10 characters (word spaces not counted), applied by the channel decoder | `bank::TextModel`; `BankConfig::text_window_chars`; `bank::Branch::text_logprob` | probabilities derived (VE3NEA); the two fallbacks heuristic; window 10 characters placeholder, kept by E8 |
| Bank eligibility | \|ln(L_k / (0.8 T_k))\| ≤ ln 1.1 = 0.0953 (one ladder step), fit weight ≥ 8 elements | `BankConfig::eligibility_tolerance`, `min_fit_weight`; `bank::Selector::eligible` | heuristic |
| Bank selection ties | quality tie ε_Q = 0.05 nats per element; then text tie 0.1 nats per character; then the longest branch. None eligible: text leading by ≥ 1.0 nats per character, else nearest 0.8 T_P, else branch 1 | `BankConfig::quality_tie_nats`, `text_tie_nats`, `text_separation_nats`; `bank::Selector::best` | ε_Q placeholder, kept by E8; text tie and separation heuristic |
| Bank switch persistence | M = 4 selection instants in a row, of one kind (eligible or fallback) | `BankConfig::switch_persistence`; `bank::Selector::update` | placeholder, kept by E6 |
| Bank block cadence | every stage advances once per block of round(block_s · r) samples, block_s = 32/1500 s = 21.33 ms (32 samples at 1500 samples/s); input in pieces of any length, a partial last block at the end | `BankConfig::block_s`; `bank::BankChannel::push`, `finish` | heuristic (the engine's channel block) |
| Bank stored power | \|v_k\|² rounded to float32 as each sample arrives (as the prototype stores P), FS²; the channel's window stores it as a 4-byte float (lossless) and every read widens it to double exactly | `bank::boxcar_power_f32`; `bank::PowerMatrix`, `bank::BankChannel` | rounding a numerical choice (the prototype's, reproduced); the float storage a memory choice with no arithmetic effect (Plan B B1: development-set texts identical) |
| Bank new over | key up longer than T_new = max(0.5 s, 12 · T_g) since the branch's last key-up (2.88 s without a fit; 0.576 s at 25 words/min) | `BankConfig::new_over_min_s`, `new_over_gaps`; `bank::Branch::new_over_due` | placeholders, kept by E7 |
| Bank re-key and time-out | the over's start re-keyed with the full LLR once the over has a mark and 0.8 s of keyed time, at the seed s² and the previous over's s² (best mean log-likelihood per element wins), over the stretch (at most 20 s back); if that is not reached within 2 s of channel time from the amplitude becoming unknown (every branch), re-keyed at the previous over's s², or its provisional characters deleted; both `rekey_after_s` and `rekey_timeout_s` must be positive (0 s, which once selected the removed variants, is refused); class: seconds | `BankConfig::rekey_after_s` (0.8), `rekey_timeout_s` (2.0); `bank::check_rekey_times`, `bank::Branch::rekey_over`, `clear_over` | stage 1's (wait measured, E9b; time-out heuristic; the default again since Plan B's B4g, owner, 2026-10-06, option a′); candidate choice heuristic |
| Bank re-key clocks | stage 1's: the time-out counts and the stretch starts where the amplitude became unknown; a cleared time-out restarts only the count | `bank::BankChannel` | heuristic (stage 1) |
| Bank re-key clocks, variant (removed) | the count from the branch's first provisional mark, the stretch's lead 7 · d_k, a cleared time-out moving the stretch (B4d); removed 2026-10-07 | — | measured: Plan B record, section 10 |
| Bank fresh fit against the previous | the over's fresh fit replaces the previous over's continued fit with ≥ 8 of the over's marks and spaces and a log-likelihood gain > ½ · 4 · ln n nats on them (4.16 nats at n = 8); the competition ends after 192 (⌈4 N_mem⌉) | `BankConfig::fresh_fit_min_obs`; `bank::kFitParameters`; `bank::Branch` | 8 a placeholder (heuristic); ½ k ln n form derived (BIC), k = 4 heuristic; the end at 4 N_mem derived (e⁻⁴ = 1.8%) |
| Bank corrections | a replacement at t changes nothing that starts before t − 20 s; overlap cut at max(from, t − 20 s); recorded only if the text differs, with its kept-character count | `BankConfig::correction_reach_s`; `bank::Output::replace_from` | 20 s owner; overlap cut heuristic |
| Bank switch replacement | from the start of the new branch's character containing the time its eligible run began (its own time base); a fallback pick from the switch's time | `bank::BankChannel` | heuristic (spec 4.8; the fallback rule documented behavior) |
| Bank anchor mixing (engine) | u[n] = y[n] exp(−jφ[n]), φ[n] = 2π (Σ_{m≤n} Δ[m] − Δ[n]) / r, Δ = detector frequency (oracle: the label's, without its drift) − channel center, Hz, per channel block; no tracker | `BankDecoder::process` | derived: the prototype's `anchored_baseband`, mixing at the frequency where option 1 (the detector decides where the station is) puts the station; the oracle anchor without drift is the plan's choice, not tuned |
| Bank events (engine) | new characters, then corrections (index: the smaller of the number kept and the first position whose text changed; the bank's characters from it on; time, reason, reach), applied in order, plus a "resync" correction if the consumer's list ever differs from the bank's (its reach not bounded by the 20 s correction reach; never on the suite, measured; tested by forcing one); final text = all corrections applied, immediate text = characters as first appended | `TextCorrection`, `DecodeUpdate::corrections`, `DecodedTextEvent::corrections`; bench `TrackText` | derived: the consumer's rule rebuilds the bank's final text exactly (proof in A.8c); not signal processing, an interface choice of the port (owner decision D1 for `--decoder`); the event's probability 1, speed 0 and confidence 0 are placeholders |
| Viterbi, segmental: sample interval Δ | 4/r = 2.667 ms, a whole number of channel samples | `sample_interval_s`; `whole_count` | owner (2026-10-23, D17); r refused at 44.1 and 88.2 kHz |
| Viterbi, segmental at m = 1: front filter | 25 taps, a 12 ms dot with raised-cosine edges of 2.5 ms 10–90% rise; delay 8.000 ms; σ_y²/N₀ = 74.50 Hz; w = 0.1987 | `front_dot_s`, `edge_rise_s`; `front_filter_taps`, `output_noise` | owner (D17); taps, 74.50 Hz and w derived |
| Viterbi, segmental: template | s_j, v_j, c[a][b] from the chain; rise range 0.8–4.7 ms uniform, 79 points | `edge_rise_min_s`, `edge_rise_max_s`; `make_template_tables` | owner (range: ARRL Lab, D17); values derived |
| Viterbi, segmental: speeds | dots of 12.0 ms × 1.1^s, s = 0 … 31 (100 to 5.2 WPM) | `dot_min_ms`, `speed_ratio`, `speed_count` | owner |
| Viterbi: spacing | standard only: no Farnsworth factor (segmental: gap stretch, below) | — | owner (2026-10-21, D14) |
| Viterbi, segmental: fist | log-normal about 1, 3, 1, 3 and 7 dots, σ = 0.3 in ln(length), shifts 0 dots; rounded to whole samples, at least one | `fist_medians_dots`, `fist_sigmas`, `fist_shifts_dots`; `Fist` | placeholders, heuristic (the ITU ratios); no heavy tail: owner (D5) |
| Viterbi, segmental: speed prior | 1/32 (3.466 nats) where a newborn's or rescue's speed is taken | `Search` | owner (flat) |
| Viterbi, segmental: symbol prior | ln(1/p): ln 62 = 4.127 nats at the start, ln p + ln 62 at the end; p = max(count/2 688, 0.002) / 1.042 | `symbol_prior_on_air` (true), `symbol_prior_floor` (0.002); `on_air_log_prior` | counts sourced (VE3NEA); floor heuristic; the flat prior a selectable option |
| Viterbi, segmental: ends of words and overs | p_w = 1/3.06, q = 1/24: a letter gap 0.396 nats, a word gap 1.161, an over's end 4.296 | `word_end_p`, `over_end_q` | p_w VE3NEA's mean word length, q counted (the development set); placeholders |
| Viterbi, segmental: overs from silence | 0.05 s⁻¹: P = 1.333 × 10⁻⁴ per sample (8.92 nats at a birth) | `over_rate_per_s` | placeholder |
| Viterbi, segmental: rescue | ε = 10⁻³ per letter start (6.908 nats) | `rescue_epsilon` | placeholder |
| Viterbi, segmental: hiss | each bin's one-pole 1 s average; ±2 000 Hz (±85 bins), the 25th percentile (the 43rd of 171); ÷ β; ÷ 1.5 bins; a frame of exact zeros not counted | `hiss_average_s`, `hiss_half_width_hz`, `hiss_percentile`; `HissEstimator` (for segmental, from `SegmentalConfig::model`) | 1 s heuristic (the detector's); width and rank placeholders; β, the 1.5 bins and the zero rule derived; the 0.01 dB margin above −200 dBFS heuristic |
| Viterbi, segmental: events | the whole text at `flush` (viterbi), every 0.25 s (segmental); probability 1 (segmental's margins' variant: from the margin, A.8e), speed 0 (viterbi), confidence 0; no `freq_offset_hz` | `ViterbiDecoder`, `SegmentalDecoder`, engine.cpp | placeholders |
| Viterbi: systematic floor | f = 0.02 of the carrier's amplitude, 0 to 1 | `ViterbiConfig::systematic_floor` | placeholder (D17; too small for flutter, A.8d) |
| Viterbi: fading spread | f_D = 2 Hz (a Gaussian Doppler spectrum, twice its standard deviation) | `fading_spread_hz` | owner (2026-10-22, D16) |
| Viterbi: lag-1 added variance | × m = 1 + (M − 1)x/(1 + x), x = Ω̄/(X₀σ_y²), M = 16, X₀ = 42 (+8.0 dB S₅₀₀) | `added_variance_multiplier_max`, `added_variance_level_knee`; `predict_amplitude_at_level` | heuristic, chosen on a review's slices, possibly fitted to them |
| Viterbi: amplitude update | only where \|s\| ≥ 0.01; the sample is scored regardless | `amplitude_update_min_template` | heuristic |
| Viterbi: long-run power | ν's bins 16 samples (42.67 ms), cross terms over 10 bins (426.7 ms); Ω̄'s prior flat in dB over −15 to +85 dB S₅₀₀ | `nu_bin_s`, `nu_memory_s`, `level_min_db`, `level_max_db`; `LongRun`, `OmegaBarTable` | owner (D17); range placeholder; table grid heuristic, within 0.1% measured |
| Viterbi: the evidence | adaptive Gauss–Hermite of order 5 at the mode; tables where y ≤ 4 and κ′ ≤ 2 | `quadrature_order`; `sample_evidence` | order: plan D4; bounds and steps heuristic, their accuracy measured |
| Viterbi: newborn | flat in ln a over −15 to +85 dB S₅₀₀, 128 points; live range 160 nats; hand-over at σ_u < 0.1 nepers or j = 15 after the first key-up; diffusion every 8 scored samples (21.33 ms) | `newborn_grid_points`, `newborn_live_range_nats`, `newborn_switch_sigma_u`, `newborn_fade_interval_s` | 128 heuristic with a derived bound; 160 nats heuristic; 0.1 nepers derived (owner, D17); 21.33 ms chosen by measurement (D24) |
| Viterbi: merge key | the state plus the claimed edges of the last 12 samples; a rescue's own key bit | `merge_edge_history_samples`; `kRescueKeyBit` (search.cpp) | 12 chosen by measurement; the bit heuristic |
| Viterbi: beam, ceiling | 40 nats, 1 700 stories | `ViterbiConfig::beam_nats`, `ceiling` | placeholders |
| Viterbi: genie | per channel, the true fading spread or fist | `genie_fading_spread_hz`, `ViterbiGenie`, `EngineConfig::viterbi_genie` | genie runs only (oracle mode) |
| Segmental: systematic floor | f = 0.1 of the carrier's amplitude | `fast_form_model()`, `SegmentalConfig::model.systematic_floor`; `--set systematic_floor=` | heuristic chosen by measurement (2026-10-31) |
| Segmental: floor's window | 5 s (0 s leaves the floor out) | `channel_floor_window_s` | heuristic |
| Segmental: floor's quantile | 0.10, factor to noise 1/−ln(1 − q) = 1/0.10536 | `channel_floor_quantile` | quantile heuristic; factor derived for noise alone |
| Segmental: floor's margin | −3 dB re the floor as estimated | `channel_floor_margin_db` | heuristic |
| Segmental: a neighbor's leak | σ² at least +3 dB re L's peak over 0.2 s, 9 blocks (0 s leaves it out), bins 3 to 14, 70.3 to 328.1 Hz from the center; the responses and the factor 1.5 | `leak_floor_db`, `leak_hold_s`, `leak_min_offset_hz`, `leak_max_offset_hz`; `SegmentalParts::leak_response` | +3 dB and 0.2 s heuristics chosen by measurement; the offsets heuristic; the responses and 1.5 derived |
| Segmental: the leak without the channel's own carrier (variant) | a bin counts max(0, P − ρ_k P₀); P₀ the largest center bin (\|k\| ≤ 1) held 1 s, 47 blocks; ρ_k −10.6 to −25.1 dB re key-down at k = 3 … 14 | `leak_own` (0; 1 the variant), `leak_own_hold_s` (1 s); `SegmentalParts::leak_own_bound` | ρ_k derived (computed: hard edges anywhere in the Hann window, tones within half a bin); 1 s heuristic |
| Segmental: floor's stride | every 4th sample, 10.67 ms (ρ₄ = 0.14) | `channel_floor_stride_s` | heuristic |
| Segmental: floor's refresh | every 36 samples, 96 ms | `channel_floor_refresh_s` | heuristic |
| Segmental: floor's start | once 1 s of values is held; first in at 1.056 s | `channel_floor_start_s` | heuristic |
| Segmental: level grid | −6 to +84 dB S₅₀₀ in 1.5 dB, 61 levels, re the floor F = max(hiss, channel floor); a_l²/F = S₅₀₀ × 500/74.50 | `level_min_db_s500`, `level_max_db_s500`, `level_step_db`, `level_on_floor` (1; 0: re σ²) | range and step heuristic; the ratio derived; on the floor: the cause traced on VE3NEA's conditions (A.8e) |
| Segmental: noise above the floor | σ² taken at F × 10^(1.5 d / 10), d the nearest whole steps, at most 40 (60 dB re F; past it σ² as it is); level l scored as l − d; below −6 dB S₅₀₀ re σ² as −6 | `level_noise_above_floor_max_db` (60 dB), `level_noise_bottom` (1) | 60 dB heuristic (40 dB re the hiss the most measured); the bottom heuristic, the old grid's, chosen by the engine's neighbor tests |
| Segmental: the grid in V | step²/12 = 0.002485 nepers² added to f²; f′ = 0.1117 | `level_grid_in_v` (1) | derived |
| Segmental: key's switch rate | 30 s⁻¹, 0.08 per sample | `key_switch_per_s` | heuristic chosen by measurement |
| Segmental: level's walk (the fading regime) | 4.8 nepers/√s; per frame (0.70 nepers)²; 25 passes, p = 0.3296 | `level_walk_nepers_per_sqrt_s`; `LevelTables` | heuristic chosen by measurement; passes derived from it, the 0.33 per pass a numerical limit |
| Segmental: level-dependent walk (variant) | off (0); with W_h > 0 the walk from a level L rises linearly in dB from 4.8 nepers/√s at L₁ = +20 dB S₅₀₀ re F to W_h at L₂ = +40 dB S₅₀₀ re F, a dense kernel, its columns Gaussians folded at the ends | `level_walk_high_nepers_per_sqrt_s` (0), `level_walk_rise_from_db_s500` (+20 dB S₅₀₀), `level_walk_rise_to_db_s500` (+40 dB S₅₀₀); `LevelTables::walk_kernel` | heuristics; tried at 10 and 14 nepers/√s, not adopted |
| Segmental: steady regime of the level | a second regime walking 0.3 nepers/√s (one pass, p = 0.0322 over 21.33 ms), changing to and from the fading one at 1 s⁻¹, q = (1 − e^(−2rT))/2 = 0.0209 per 21.33 ms; both start at ½ | `level_steady_walk_nepers_per_sqrt_s` (0.3; 0 off), `level_regime_switch_per_s` (1); `LevelEvidence::step_message` | heuristics by measurement (slow-weak-1, A.8e Provenance); q derived from r |
| Segmental: level's jump | 0.05 s⁻¹, 1.07 × 10⁻³ per frame, to flat | `level_jump_per_s` | heuristic |
| Segmental: frame | 8 samples, 21.33 ms | `level_frame_s` | heuristic |
| Segmental: the fast frame (text-fast-1) | 10.67 ms, 4 samples at m = 1; 8 ms, 1 sample at m = 3; joined into level_frame_s while the walk is slow and where a tail is modeled (and, with `doppler_hold_frames` 1, until it is decided) | `level_fast_frame_s` | heuristic by measurement |
| Segmental: the walk set by the Doppler spread (text-fast-1) | fast from f_D 3 Hz, back under 2.5 Hz, with the runs at +18.3 dB re F (+10 dB S₅₀₀) or more, ln \|ρ(21.33 ms)\| / ln \|ρ(τ)\| within 0.4 to 1.6 of (21.33 ms / τ)² at τ = 8 … 18.67 ms (`doppler_shape_lo`, `doppler_shape_hi`), and each run's own \|C\| reading at least 0.5 of f_D (`doppler_min_runs_ratio`); W = 1.4 nepers/√s per Hz of f_D, 4.8 to 20, a Gaussian matrix | `doppler_fast_hz`, `doppler_slow_hz`, `doppler_min_db`, `doppler_walk_per_hz`, `doppler_walk_max` | heuristics by measurement |
| Segmental: the Doppler estimator (text-fast-1) | the widest stream's runs above +10 dB re F; pairs 8 to 21.33 ms apart within each stretch at or above −10 dB re the run's median, 8 ms inside its ends, the front filter's noise correlation taken out; memory 100 runs, used from 20; f_D = 2σ_D at 21.33 ms, Gaussian spectrum | `doppler_end_guard_s`, `doppler_memory_runs`, `doppler_min_runs` | form derived; values heuristic |
| Segmental: the channel's tail (text-fast-1, text-tail-2) | per stream; runs above +10 dB re F of at least 32 ms, median at least +20 dB re F; memory 200 runs, first made at the 33rd strong run (weight 30), then every 10th; on at the mean of (e² − F)/M at m = 11 ≥ −15 dB re the mark, kept while ≥ −25 dB re the mark, to 48 ms (18 positions at m = 1, 6 at m = 3); 0 s leaves it out | `echo_max_s`, `echo_run_db`, `echo_min_db`, `echo_min_run_s`, `echo_memory_runs`, `echo_min_runs`, `echo_on_db`, `echo_end_db` | likelihood derived; values heuristic, `echo_min_db` and `echo_min_runs` by measurement |
| Segmental: the tail's power (text-tail-2) | absolute, g_m min(M̄, κa²): g_m = Σ(e² − F)/ΣM, M̄ the median e² of every run at +10 dB re F or more over 20 runs (exponential memory), κ 6 dB above each level of the belief; 0: g_m a² at the belief's level, g_m the mean of (e² − F)/M (text-fast-1's); the fall window's noise in whole 1.5 dB steps (none for ρ₀ < 0.1885) | `echo_absolute` 1, `echo_level_runs` 20, `echo_level_min_db` 10, `echo_level_margin_db` 6 | form derived; 1 by measurement; 20 runs, +10 dB re F and 6 dB heuristics by measurement (the review's channels, a replay's call); the steps an approximation |
| Segmental: look-ahead, commit | 8 frames each, 170.7 ms; a sample committed 64 to 127 samples after it arrives | `level_lookahead_s`, `level_commit_s` | heuristic; no measured effect from 0.085 to 1.5 s |
| Segmental: belief threshold, edge groups | P̂ ≥ 10⁻⁴; at most 8 groups of levels for the edges | evidence.cpp, `kEdgeLevels` | heuristic |
| Segmental: template's window | m = 5 … 10 (0 below, 1 from 11); elements below 6 samples by the pair's template | `kEdgeFirst`, `kEdgeCount`; `short_score` | derived approximation |
| Segmental: horizon | boundary j searched with evidence through j + 16 | `kHorizon` | derived (a claim's window ends at j + 10, plus up to 6 for a next edge) |
| Segmental: over's tail | 6 samples; with a channel's tail of n positions n + 6 | `kEdgeCount` in search.cpp, `RunningSums::tail_positions` | derived (the windows' length) |
| Segmental: duration cut | an element ends within 4 σ of its median, a factor of 3.32 | `duration_z_max` | heuristic |
| Segmental: beam, ceiling | 15 nats, 1 500 elements | `SegmentalConfig::beam_nats`, `ceiling` | heuristics set by measurement |
| Segmental: an unproven track's ceiling (variant, `cpu-4`) | off (0); a variant: the widest filter's ceiling, and the narrower filters' at most it, while the track judge has not proven the track (`Decoder::set_track_proven`); detector's path only | `unproven_ceiling` | off: at 300 elements it changed 47 lost and 57 gained of D1a's 3 075 calls, with later first reports (A.8e) |
| Segmental: a stretched story at the ceiling | ranked 4 nats above its partial score | `ceiling_stretch_bonus_nats` | heuristic chosen by measurement |
| Segmental: spacing of opened elements | none within T_s / 8 of one opened in the same state with a base as high | `open_spacing_dots` 0.125, `ModelTables::open_spacing` | heuristic chosen by measurement |
| Segmental: gap survival's table | every length to 256 samples, then 1 in 16, each entry the bin's first length's | `ModelTables::survival_index` | heuristic; the bound stays optimistic (derived) |
| Segmental: exp, ln, ln I₀ | 32 + 256 + 2 049 table entries, errors below | `segmental/fast_math.hpp` | derived |
| Detector: band's median, segmental's path | every 2nd frame of its own spectrum, 171 ms | `DetectorConfig::floor_every_frames` | heuristic |
| App: display | 12.5 pictures/s; track list 4.2 times/s, changed cells only; call list and status bar about once a second | `kTickMs`, `kTextEveryTicks`, `kStatusEveryTicks` | heuristics |
| Segmental: rings | C, rise, fall 8 192 samples (21.8 s at m = 1); context 1 024 samples; level 18 frames | `RunningSums`, `LevelEvidence` | sized before the gap stretch; holds the longest element, a word gap of 15.27 s at m = 1 (derived) |
| Segmental: filter scales | m = 1, 3 | `filter_scales`; `--set filter_scales=[1,2,3]` or one number | heuristic chosen by measurement |
| Segmental: tables' channel | the channel filter at 48 kHz for any whole multiple of 48 kHz | `segmental_tables_channel` | derived |
| Segmental: scale m, m = 2 selectable | dot 12 ms × m, Δ 2.667 ms × m, fastest dot 12 ms × m; 25, 45, 67 taps (`front_filter_taps_any_width`); σ_y²/N₀ 74.50, 38.87, 26.01 Hz; w 0.1987, 0.2073, 0.2081; 32, 25, 20 speeds | `at_filter_scale` | derived from m |
| Segmental: narrower filter's edges | E = 0.25 T at m > 1: 6 ms, 9 ms; 10–90% rise E × 0.590334; 0: 4.235 ms; refused outside 0 to 1; m = 1 keeps 4.235 ms | `front_taper_ratio`; `front_filter_rise_s`, set by `at_filter_scale` | heuristic by measurement (plateau 3/16 to 5/16); the response derived |
| Segmental: template delay | 0, 16, 24 ms at m = 1, 2, 3 (half a step's response at 7.84 samples, to a sample) | `template_delay_s`, set by `at_filter_scale` | derived |
| Segmental: narrower ceiling | 300 elements at m > 1 | `filter_scale_ceiling` | heuristic for CPU |
| Segmental: choice's start | 1.5 s of the channel's age | `filter_scale_start_s` | heuristic |
| Segmental: eligibility | at least 0.5 of the widest's symbols, or S − F ≥ 100 nats | `filter_scale_min_symbols`, `filter_scale_enough_nats` | heuristics by measurement |
| Segmental: taking the lead | 120 nats above the leader | `filter_scale_switch_nats` | heuristic by measurement |
| Segmental: drop | from 10 s of the channel's age, a narrower stream not leading, ineligible or over 30 nats behind | `filter_scale_drop_after_s` (negative: never), `filter_scale_drop_margin_nats` | heuristics for CPU |
| Segmental: gap stretches | g = 1.1^(5n) = 1.61ⁿ, n = 0 … 6, 1 to 17.4 | `gap_stretches` (7), `gap_stretch_speed_steps` (5) | reach derived (g = 15.7 at 33/5 WPM); step heuristic |
| Segmental: longest gap unit | gT_s ≤ 0.7 s, about 4.5 WPM overall; 420, 308, 236 fists at m = 1, 2, 3 with the weights and the precise fist (242, 179, 138 without the precise fist; 178, 129, 98 without either) | `gap_unit_max_s` | heuristic; fist counts derived |
| Segmental: stretch's prior | π = 0.002: ln(1 − π) = −0.002 nats for g = 1, ln(π/6) = −8.0 nats for another, once per over | `gap_stretch_prior` | heuristic chosen by measurement |
| Segmental: change of spacing | a letter or word gap moves a stretched story's g one step, ln p = −5.0 nats, p = 0.0067, where the step's end stands ≥ 1 nat above the story's own; the variant from g = 1 only at a gap ≥ 7T_s e^(zσ), 12.8 dots at z = 2, σ = 0.3, for −8.0 nats | `gap_stretch_change_prior` (0.0067), `gap_stretch_change_min_gain_nats` (1), `gap_stretch_change_from_plain` (off), `gap_stretch_change_plain_min_z` (2) | heuristics chosen by measurement; 12.8 dots derived from z; −8.0 nats the birth's charge |
| Segmental: weights | w = 0, +0.2, +0.4 dots: marks +wT_s, the gap after a mark −wT_s (letter and word gaps too), at g = 1 only | `fist_weights_dots`, `fist_weight_letter_gaps` (on), `fist_weight_stretched` (off) | heuristics chosen by measurement; the step's cost derived |
| Segmental: scaled weight (variant) | medians (1 ± w)… dots in place of the shift | `fist_weight_scaled` (off) | variant, measured |
| Segmental: weight's prior | π_w = 0.01: ln(1 − π_w) = −0.010 nats for w = 0, ln(π_w/2) = −5.3 nats for another, once per over | `fist_weight_prior` | heuristic chosen by measurement |
| Segmental: precise fist | at w = 0 and every g: σ_p = 0.1 in ln(length) for dots, dashes and element gaps, a tail η = 0.1 at the loose σ = 0.3 ((1 − η) LN(σ_p) + η LN(0.3)); letter and word gaps w = 0's; none at a birth or rescue, and a precise story goes on loose from its next letter, once the channel's tail has been on (per stream, to its end) | `fist_precise_sigma` (0.1; 0 off), `fist_precise_tail` (0.1), `fist_precise_stretched` (on), `fist_precise_under_tail` (off) | heuristics chosen by measurement; the element/letter boundary (1.44 dots against 1.73) derived |
| Segmental: precise fist's prior | π_p = 0.5: of w = 0's 1 − π_w, ln(1 − π_p) = −0.69 nats loose and ln π_p = −0.69 nats precise, once per over; a loose birth under the tail takes the −0.69 back | `fist_precise_prior` | heuristic (0.1, 0.5, 0.9 read the ear clips alike) |
| Segmental: publishing | every 0.25 s; last 64 symbols compared | `kPublishEveryS`, `kPublishTailSymbols` | heuristic |
| Segmental: speed sent | median of 1.2 s × u / d over the last 16 published letters (A.9b, "Speed sent") | `kSpeedLetters`, `letter_wpm`, `text_wpm` | formula derived (PARIS); 16 heuristic |
| App: default decoder | segmental | `kDefaultDecoderName` | coordinator's choice |
| App: default center | 7031.5 kHz, until a saved one (README, "Settings kept between runs") | `UserChoices::center_khz`, `SdrplaySettings::center_hz`, `--center-khz` | heuristic |
| Local floor, segmental's path (off elsewhere) | ±1 kHz, lower quartile, 7 dB above it | `DetectorConfig::local_floor_radius_hz`; signal_detector.cpp | heuristic |
| One track per peak, segmental's path (off elsewhere) | D = 30 Hz | `DetectorConfig::one_track_per_peak` | heuristic |
| DC guard | none (0 Hz) | `DetectorConfig::dc_guard_hz` | heuristic |
| DC blocker, segmental's path | one-pole average of the input from 0 FS, τ = 10 s; notch at 0 Hz, −3 dB re the passband at ±0.0159 Hz (0.032 Hz wide); from the 64th exact 0 + 0j in a row (`kFillRunSamples`, heuristic), a sample passes as 0, the average unchanged | `EngineConfig::dc_block_s`; `Engine::process_hop` | heuristic, chosen by measurement (τ); derived (notch) |
| Detector's spectrum, segmental's path | 4N-point Hann FFT, hop 2N: 5.86 Hz bins, 170.7 ms window, 85.3 ms frames, ENBW 8.79 Hz | `DetectorConfig::fft_factor` | heuristic, chosen by measurement (factor); derived (the rest) |
| Detector's neighborhoods, segmental's path | peak ±12 Hz; level ±6 Hz; candidate step 6 Hz a frame; follow 12 Hz a frame; D = 30 Hz | `peak_radius_hz`, `level_radius_hz`, `candidate_step_hz`, `follow_radius_hz`, `attribution_distance_hz` | heuristic (D chosen by measurement) |
| Detector's threshold, segmental's path | 7 dB SNR per fine bin (8.79 Hz); hysteresis 3 dB | `DetectorConfig::threshold_db` | heuristic, chosen by measurement |
| Prominence, segmental's path (off elsewhere) | 6 dB re the lowest bin toward a higher one, within ±150 Hz | `prominence_db`, `prominence_radius_hz` | heuristic, chosen by measurement |
| Keying sidebands, segmental's path (off elsewhere) | a bin at +10 dB re the peak within ±150 Hz whose mirror stands within 3 dB of the peak | `sideband_db`, `sideband_mirror_db`, `sideband_radius_hz` | heuristic (values); derived (the symmetry) |
| First retirement at a place, segmental's path (off elsewhere: 0) | leaves it open; the next closes it as a first hold | `EngineConfig::first_retirement_open` = 2 | heuristic, chosen by measurement |
| Copies of a neighbor, segmental's path (off elsewhere: 0 s) | window 6 s (281 blocks of 21.33 ms), high-pass 0.5 s; ρ ≥ 0.5, β ≤ 1, own ≤ 0.25 (linear, power); source older, proven, within 150 Hz, 15 dB or more above at the detector; no hold | `EngineConfig::copy_window_s`, `copy_detrend_s`, `copy_rho`, `copy_gain_max`, `copy_own_snr_max`, `copy_older_only`, `copy_source_proven`, `copy_radius_hz`, `copy_level_db` | forms derived (ρ, β ≤ 1, own); values heuristic, chosen by measurement (ρ, own, level, older, proven) or not varied (6 s, 0.5 s, 150 Hz, no hold) |
| A neighbor's text, segmental's path (off elsewhere: 0 s) | a symbol's span ± 0.5 s, at least 0.5 s (23 blocks of 21.33 ms), high-pass 0.5 s; ρ ≥ 0.5, K_W < K_S, own ≤ 0.5 (linear, power); any source within 150 Hz, the loudest (largest K_S) of several; envelopes kept 30 s | `EngineConfig::attribute_pad_s`, `attribute_min_s`, `attribute_rho`, `attribute_own_max`, `attribute_source_proven`, `attribute_radius_hz`, `attribute_history_s` | forms derived (ρ, own, K_W < K_S, the loudest); own and any source chosen by measurement; the rest heuristic, not varied |
| Level-scaled exclusion (a variant, off) | no track within 30 Hz × 10^((ΔL − 12 dB)/20) of one ΔL dB stronger, at most 150 Hz | `DetectorConfig::skirt_exclusion_db` (0 = off), `skirt_exclusion_hz`, `skirt_exclusion_radius_hz` | 6 dB per doubling derived (1/f²); 12 dB, 30 Hz heuristic; dropped by measurement (A.6) |
| Replay | 2 s, 94 past blocks | `EngineConfig::replay_s` | heuristic |
| Replay's rate | 100 tracks/s, 2.13 per block | `EngineConfig::replay_tracks_per_s` | heuristic |
| Judge: window, first verdict | 12 s, 4 s | `TrackJudge::kWindowS`, `kFirstVerdictS` | heuristic |
| Judge: rates | keyed 3, not keyed −8 nats/s; strong 1000 nats/s, share 10⁻³ | `kKeyedRate`, `kNotKeyedRate`, `kStrongRate`, `kShortfallShare` | heuristic |
| Judge: views | the largest R of the filter scales running through the window (1); the widest alone (0) | `EngineConfig::judge_streams` | heuristic in the form of a filter bank's maximum, chosen by measurement; the thresholds above set on the widest view |
| Judge: quiet | new 5 nats/s over 8 s; at most 14 s unproven; proven 1 nat/s over 30 s | `kQuietNew*`, `kUnprovenS`, `kQuietOld*` | heuristic |
| Judge: free key | two states, 5 switches/s | `kFreeKeySwitchPerS` | heuristic |
| Text test | floor −12, plausible −6, tiny junk +8, garbage junk +6 nats; q fitted | `kTextFloorNats`, `kPlausibleNats`, `kTinyJunkNats`, `kGarbageJunkNats`, `kTinyShares` | heuristic (the bound is derived, for the models only) |
| Holds | place ±D (30 Hz on segmental's path), 8 s, doubling to 120 s; a repeat only after the hold's end; forgotten after 120 s open | `TrackJudge::kHoldS`, `SignalDetector::kLongestHoldS` | heuristic |
| Region | 4 retirements within 750 Hz in 60 s close ±750 Hz, 30 s up | `kRegionRetirements`, `kRegionRadiusHz`, `kRegionMemoryS`, `kRegionHoldS` | heuristic |
| List | ended rows 60 s; same place 30 Hz (the segmental path's D); about 4 000 symbols a row (4 000 to 4 256; with `--decoded` the rest in the row's store, 11 bytes a symbol); a stretch heard from a neighbor left out whole where the neighbor's listed row holds every symbol of it within 25 ms; rechecked within 300 Hz and 30 s | `TrackTable::kRetainEndedS`, `kSamePlaceHz`, `kMaxRowSymbols`, `kTwinS`, `kRecheckHz`, `kRecheckS` | heuristic; 25 ms the duplicate rule's, twins' offsets measured (A.6) |
| Ring | at least 4 s; 5.46 s at each radio rate | `SdrplaySource::kRingS`, `SpscRing` | 4 s heuristic; 5.46 s derived |
| Losses: the clock check | 1 s windows, each the mean of its x within 20 ms of its median; 20 windows a side (10 at the fewest), each set's mean within 10 ms of its median; steps past ±6 ms; a run ended by 3 boundaries inside ±6 ms; locate's levels from 3 windows; a shortfall held 40 boundaries for a catch-up; a loss above 6 ms if confirmed, 16 ms if clock-only; size tolerance and confirmation within 4 ms, numbering skips within windows c − 3 to c + 2; drift fitted after 60 s | `DeliveryClock::kWindowS`, `kWindowTrimMs`, `kCompareWindows`, `kMinCompareWindows`, `kSetTrimMs`, `kThresholdMs`, `kEndWindows`, `kLevelMinWindows`, `kReverseWindows`, `kClockOnlyThresholdMs`, `kSizeToleranceMs`, `kMatchWindows`, `kRateFitMinS` | measured (20 windows, from build/trace-1); heuristic (the rest; the 6 ms about twice the measured no-loss s on one quiet 192 kHz trace, the 16 ms one Windows timer tick) |
| Gaps in the radio's numbers | modulo 2²⁸ (measured); the first 192 blocks of a stream or restart passed over (measured); trusted after 4 exact steps; reported as unverified, corroboration only; with `--radio-fill-gaps` (off by default) a skip filled with exact zeros up to 2 s; "not usable" if never trusted within 5 s of samples (`kNumbersVerdictS`); listed: the first 10 000 (source, recording's sidecar), 100 in the report | `SampleNumbering::kModulus`, `kIgnoreBlocks`, `kTrustSteps`, `kMaxFillS`, `RadioControl::kMaxRadioGapsKept`, `IqRecorder::kMaxGapsListed`, `kMaxReportedGaps` (main_window.cpp) | heuristic; the numbers' meaning inferred, not specified (A.9b) |
| Budget | shed above 1 s, grown over 2 checks 1 s apart (margin 0.05 s below 0.25 s), over 8 tracks, to ¾; back by 5 per 5 s below 0.25 s | stream_runner.cpp | heuristic |
| Silence | 5 s | `DeliveryWatch::kStalledAfterS` | heuristic |
| Bank: locked-level recovery | last 0.32 s's 20% quantile over 10 dB under the level | `kLockedLevelRatio` (bank/noise.cpp) | heuristic |
| Callsign stage: read text settled for | 10 s, on each whole second of stream | `CallSearchConfig::settle_s` | heuristic, chosen by measurement (A.12) |
| Callsign stage: text a correction changes | read again; kept 200 s back | `reread_corrected`, `history_s` | heuristic, chosen by measurement (A.12) |
| Callsign stage: same place | 300 Hz | `CallSearchConfig::same_place_hz` | heuristic, chosen by measurement (A.12); manta's bucket |
| Callsign stage: evidence window | 1 800 s, at one place and, since `rob-1`, over the band (pooled points) | `CallSearchConfig::window_s` | heuristic, chosen by measurement at one place; not re-chosen for the band-wide use (A.12) |
| Callsign stage: points to report | framed S, bare S (the strictness, default 3); listed framed 1, listed bare 2 (at most S) | `points_framed`, `points_bare`, `points_known`, `points_known_bare` | unlisted: the strictness, its default 3 the owner's choice (2026-12-05) from checkpoint 6's curve (2 before, chosen by measurement, A.12); listed: heuristic, chosen by measurement (A.12); from CW Skimmer's table |
| Callsign stage: points of a reading | whole or glued 1, joined 0.75, stripped 0.5 | `joined_points`, `stripped_points` | joined heuristic, chosen by measurement (A.12); stripped heuristic |
| Callsign stage: a word named | no exception: S points (default 3), as any word (1, `call-1` to `rob-1`: a whole or glued word named by another passed alone) | `points_named` | standard practice (CW Skimmer's Normal level, secondhand through the RBN's 2021 post), checked by measurement (A.12) |
| Callsign stage: places pooled | a call's readings add over the band, one per transmission (overlap in time), leaving out places where a variant holds it; the same support decides report and, with `final_reports` 0, withdrawal | `pool_places` 1 | heuristic motivated by the evidence rule (readings at several places are not independent when a misreading is systematic); scope (the band, `window_s`) a choice; on by measurement (A.12) |
| Callsign stage: glued pieces | each piece of a glued word has its own characters' times (K1ABCK1ABC: two readings) | `glued_pieces_timed` 1 | derived from the evidence rule (A.12) |
| Callsign stage: joined words segmented | on (1): a word of 6 characters or more that rule 2 cannot split (2, a variant: every such word; 0 off); a Viterbi cuts it into keywords, calls and strays (gains in nats against noise text); a call is believed at 2.5 nats of evidence (repeats; DE before 2.77, DE after 1.0, a K after 1.5) on a word at least as likely the protocol's text as noise; at most 64 characters | `segment_joined` 1, `segment_min_chars` 6, `segment_alternatives` 1 (both readings, stripped, of a call whose last E, I or K the segmentation cannot place; 0 the segmentation's alone), `CallSearchConfig::segmentation` (`SegmentationCosts`) | on by measurement and a license check: +8 window-confirmed calls for +1 RBN misreading on the 2026-11-17 recordings, none the RBN can see held out (it spots CQ only), the calls added checked in the FCC's license file, about 12 likely real for 2 false (A.12); keyword shares, call lengths and `call_nats` measured, the form's gain derived for 3 to 9 characters, the rest heuristic |
| Callsign stage: tiny calls | whole words only: S of them unlisted (set by the strictness, default 3), 2 listed (at most S); 0 leaves them unread | `tiny_points`, `tiny_points_known` (one setting before `strictness-1`) | heuristic, chosen by measurement (A.12; 2 for both before 2026-12-05); unlisted, the strictness |
| Callsign stage: a call that starts another | held as a variant at distance 1 (0: by edit distance alone) | `prefix_held` | heuristic, chosen by measurement (A.12) |
| Callsign stage: withdrawal | none: a reported call stays on the list (`final_reports` 1, the default), marked lost when a rival or a containing call would have taken it off; with `final_reports` 0, the rule before: pooled, when its pooled support no longer passes; with `pool_places` 0, any local defeat | `final_reports`, `pool_places` | no withdrawal: the owner's ruling (2026-12-03, a report is final); the rest heuristic, by measurement (A.12) |
| Callsign stage: variants | edit distance 1, or 2 at over 2 times the points (2 only between calls of 4 characters or more, or a short pair); within 150 Hz, 1 800 s; a tie goes to the earlier call, or within 1 s to the later (a heuristic constant in the code) | `far_variant_ratio`, `variant_hz`, `variant_s` | heuristic, chosen by measurement (A.12) |
| Callsign stage: a list against a rival | factor 3 | `known_rival_factor` | heuristic |
| Callsign stage: known-call list | text, one call a line; NUL bytes or no line with a call's form refused | `KnownCalls::read` | interface choice |
| Callsign stage: short pairs | one letter after the digit, same prefix and digit, distance 2: held at over 2 times the points | `short_variant_ratio` | heuristic, chosen by measurement (A.12) |
| Callsign stage: locators | six characters, AA00AA with letters A–R, A–X: no reading | `is_locator` | heuristic |
| Callsign stage: call forms | three characters before the digit only for 3D? (a half series) and 3XY, then three letters at most; US series (K, N, W, AA–AL): one to three letters, two after AA–AL and NA–NZ (AF#EMA, NF#EMA excepted), no 1x1 ending in X; a letter-digit prefix (C6, E7) and 1 to 4 letters, its digit the call's; around a slash both sides tried as the base, and when both can: the listed one, else the one that is not a location form (VP2V), else the left | `parse_form` (`three_character_prefix`, `us_form`, `location_form`), `CallSearch::add` | derived: RR 19.68 and 19.68.1, Appendix 42; 47 CFR 97.3(a)(11) and the FCC's HD.dat of 2026-11-15; 3XY sourced (Guinea's DXpeditions); the prefix-digit form measured (MASTER.SCP, the RBN); the slash's choice heuristic (A.12) |
| Callsign stage: unusual forms | four letters after one digit (VK3FABC): unlisted, with or without a list loaded, at least this many points, fewer when a counted occurrence signed (2; 1: from a list only, the rule before `calls-list-1`; 0: as any call; `unusual_listed_only`, the old name, sets the same) | `unusual_form` 2, `unusual_points` 4, `unusual_points_signed` 3 | heuristic, CW Skimmer's practice in kind (an unusual pattern needs more); the owner's ruling (several repeats, no signature required); the bars chosen by measurement: the lowest bare bar of 4 to 8 losing no window-confirmed call and adding no generated false call, the signed bar the lowest adding none (A.12); no recall evidence for any bare bar |
| Callsign stage: prefix-digit forms | no digit but the prefix's (C6AGU): as unusual forms | `prefix_digit_form` 2, `prefix_digit_points` 4, `prefix_digit_points_signed` 3 (`prefix_digit_listed_only`, the old name) | heuristic, as unusual forms (A.12) |
| Callsign stage: words of CW | one or two letters before 5NN (R5NN, TU5NN, DJ5NN): as unusual forms (from a list only, always, before `calls-list-1`); no fixed names of rigs, antennas or software since the review of `calls-form-3` | `is_cw_word`, `ParsedCall::cw_word`; `cw_word_form` 2, `cw_word_points` 4, `cw_word_points_signed` 3 | heuristic, the 5NN form measured (UR5NN read 14 times on one recording); the names dropped by the owner's ruling (2026-11-22; A.12) |
| Callsign stage: special forms | two or more digits after the prefix (W100AW, TM100TF): as unusual forms (from a list only, always, before `calls-list-1`) | `special_form` 2, `special_points` 4, `special_points_signed` 3 | heuristic, as unusual forms (A.12) |
| Callsign stage: truncation evidence | a 1x1's or prefix-digit call's occurrence within this many Hz and s of an own occurrence (not only named) of a reported longer call containing it (L3I in DL3I) counts toward its bar at `contained_weight` times its points and does not sign it; a reported fragment the containment alone makes fail is withdrawn when its container reads beside it; when a container is withdrawn its fragments are judged again (0: every occurrence in full) | `truncation_evidence` 1, `truncation_hz` 10 Hz, `truncation_s` 120 s, `contained_weight` 0.5 | the owner's ruling (evidence adjusts a bar, never excludes); 10 Hz measured (382 of 399 readings of `main`'s misread and unknown 1x1 and prefix-digit calls beside a container lie within 10 Hz of it, 376 within 1 Hz; the rest spread to 130 Hz, where a pileup's callers lie); 120 s and 0.5 heuristics, chosen by measurement (30 s and 0.75 lost K1LGQ, window-confirmed; 0.25 lost N4N, spotted that day; 600 s changed nothing; A.12) |
| Callsign stage: those four forms' readings | unlisted, only whole and glued readings reach a candidate (0: every reading) | `form_whole_words` 1 | heuristic, as a tiny call's rule; chosen by measurement (A.12) |
| Callsign stage: a keyword run onto 5NN | a word of CW whose letters before 5NN are a keyword (UR5NN, TU5NN, R5NN): unlisted, not reported without a counted signed occurrence (0: the bar alone) | `keyword_report_signed` 1 | heuristic, chosen by measurement (A.12) |
| Callsign stage: those four forms against variants | unlisted and not reported, such a call holds no rival back; reported, it holds and defends at its full points (0: as any call) | `form_rival_reported` 1 | heuristic, the review's ruling (the weight must give way to evidence); measured (A.12) |
| Callsign stage: CQ and an event word | a call whose role is unknown, after CQ and one contest or event word (CQ CWT K5NN; 20 words, exact), is signed (0: bare) | `cq_event_signed` 1, `is_cq_event_word` | heuristic, chosen by measurement (A.12) |
| Callsign stage: BK run together | the decoder's one symbol -...-.-, the abbreviation BK (never a prosign), written BK in every text, is its own word, the keyword BK | `words_of`, `kz4ap::morse` | the owner's rulings (2026-11-21, 2026-11-23); measured: no list changed (A.12) |
| Callsign stage: joined periodic text | a joined reading whose text, run on through the next words, repeats with a period shorter than the call over max(n, 2p) characters is refused (0: read) | `joined_periodic` 1 | heuristic, chosen by measurement (A.12) |
| Callsign stage: a repeat after a joinable keyword | no evidence in the segmentation (1: a repeat as any) | `SegmentationCosts::ambiguous_repeat` 0 | heuristic, the ambiguous K's rule turned around; chosen on one case (W7Q) and measured (A.12) |
| Callsign stage: an X in front | also read as TU run onto the call, a stripped reading (XW3RJ: W3RJ at 0.5 point; 0: not) | `x_as_tu` 1 | X = T + U with the letter space lost, derived; the half point heuristic (`stripped_points`); on by measurement (A.12) |
| Callsign stage: a fragment a joined reading covers | in the variants' comparison, a transmission read as a whole-word call and as a joined reading starting with it (K4VR T) counts for the longer only, when the longer has `covers_own_points` of its own at the place; else for both; no cover when the words added are only K and R (3; variants 1: for the longer always, 2: for neither, 0: for both) | `joined_covers` 3 | heuristic, chosen by measurement (A.12) |
| Callsign stage: the longer call's own points for a cover | 1.5 points outside the covered transmissions (more than one reading, two joined at least) | `covers_own_points` | heuristic; 1.0 let one whole word take a real call's transmissions (review of `call-arb-1`, A.12) |
| Callsign stage: a 1x1's bar | an unlisted call of three characters (N4A, W6S, G2M) needs at least this many points, whatever else it passes on; signed means a counted occurrence (in the pooled window, not held by a variant) signed, not the List's *Signed* | `short_points` 3, `short_points_signed` 2 | heuristic, chosen by measurement; 3 characters are 0.63% to 0.73% of the calls the RBN spots, measured (A.12) |
| Callsign stage: a cut number's shape | a digit 2 to 9, A, N or T, then the digit, outside 9A, 7N, 8N (2T7A, 3N4D): unlisted, it needs at least this many points, fewer when a counted occurrence signed, as a 1x1 (2; 1: from a list only; 0: as any call) | `cut_number_form` 2, `cut_number_points` 5, `cut_number_points_signed` 2 | heuristic, the bar chosen by measurement; 4 of 11 370 spotted calls have the shape, measured; not 1 or 0 first, derived: a number's 1 and 0 are sent cut themselves (A.12) |
| Callsign stage: signed | some reading had the role signed, at any place and time; never undone | `is_signed` (`CallRow::framed`) | heuristic (A.12) |
| Callsign stage: pooling only for rare strings | an unlisted call pools over the band only with at least this noise cost (Σ ν(c) over its characters, `noise_text_nats`: E5E 9.08 nats, K1A 11.16, KR8L 16.04); any other is judged at one place at a time (the unheld occurrences within `same_place_hz`, 300 Hz, of one of them: up to 600 Hz across), and a listed call always pools (0: every call pools) | `pool_min_nats` 12.5 nats | heuristic, chosen by measurement in-sample on the 23 real recordings, no held-out set (A.12); the chance rate it bounds measured: e^(8.92 − 0.993 c) readings per string per recording-hour, about e^(8.23 − c) per 30 min over a band, slope −0.993 per nat against the model's −1 (derived) |
| Callsign stage: a dit run | a call of E, I, S, H and 5 alone (E5E, S55S), unlisted: at least this many points, fewer when a counted occurrence signed, at one place, never pooled; holds no rival back unreported (2; 1: from a list only; 0: as any call of tiny pieces) | `dit_run_form` 2, `dit_run_points` 4, `dit_run_points_signed` 3, `is_dit_run` | heuristic, the forms' bars (A.12); no such call confirmed on the 23 real recordings, ours or CW Skimmer's, measured |
| Callsign stage: truncation for every form | with truncation evidence on, an unlisted call that a reported longer call starts or ends with (WB4HR in WB4HRL) counts its contained occurrences at `contained_weight` toward the general bars (framed, bare, named, tiny), as a 1x1's do toward its own; not toward the cut-number, unusual, CW-word, special or dit-run bars (0: the 1x1 and prefix-digit forms only) | `truncation_all` 1 | heuristic, the 1x1's rule extended; chosen by measurement (A.12) |
| Callsign stage: the CQ and DE flags | a call read after CQ or TEST, or after CQ and DX, POTA, SOTA or an event word, either perhaps then DE, or after CQ, a word with no call's form and DE, is flagged CQ (the list's column `cq`), and one read right after DE is flagged DE (`de`); nothing else reads them; a CQ frame's words at most `cq_max_gap_spaces` word spaces apart (0: no limit) | `cq_max_gap_spaces` 10 word spaces | heuristic, standard operating practice's CQ frames; 10 word spaces chosen by measurement among 3, 5 and 10 (the unflagged calls 12 of 22 unconfirmed) (A.12) |
| Callsign stage: only the longest join | among the joins from one first word, a shorter one is dropped when a longer adds a word other than K or R (K B 8 B G U: KB8BGU; W 4 PM K: W4PM and W4PMK) (0: every join) | `join_longest` 1 | heuristic, maximal munch (the tokenizer's standard rule) with the sign-off exception; on by measurement (A.12) |
| Callsign stage: a call extending its prefix | a call L adding a tail to F (`adds_tail`: not only K and R, not a tiny word) holds unlisted F at a place when L's points there (within `truncation_hz`, `window_s`; joins covering F as a whole word left out) reach `covers_own_points` and this many times F's points over the band outside the transmissions L also read (0: off) | `extension_ratio` 1 | derived for equal chances of a tail lost and of letters added (q = s; not measured), the majority over the transmissions where the two readings differ; on by measurement (A.12) |
| Callsign stage: a merged `$` | a word with a `$` (...-..-) also read with V U (...- ..-) in its place, a stripped reading (0.5); 2: also S X; 0: off | `merged_split` 1 | heuristic (the `$` only); the split derived from the code (9 + 1 + 7 dits); on by measurement (A.12) |
| Callsign stage: a CQ after another call | a call right before the frame's CQ or TEST that is not this call (nor contains or is contained in it, nor is one edit from it) ends that call's over: the call after flags no CQ (0: off) | `cq_after_call` 1 | heuristic, standard operating practice (a runner ends a QSO with his call and TEST or CQ); on by measurement, at the criterion's threshold exactly: over the 25 D1a recordings it takes 26 calls out of the CQ stratum, 13 RBN-unconfirmed (on the 23 before the one-edit tolerance was added on the same data, 12 of 25); the owner's blind set B decides whether it stays (A.12) |
| Callsign stage: a call holding another's elements | a call L whose Morse elements (letter gaps kept) hold an unlisted call S's as a run cut inside a letter, S no run of L's characters (W5E in W5WMQ), holds S at a place when L's points within `truncation_hz` and `window_s` reach `covers_own_points` and this many times S's points over the band outside the transmissions L also read; such a pair compared even beyond the edit limit (0: off) | `element_ratio` 1, `element_cut`, `element_string` | the relation measured (the element kind of highest likelihood ratio against chance, 12.4, precision 0.920, on set A's readings; fixed before D1a was read); the ratio 1 derived at q = s as the extension rule's, a cautious choice (the evidence for losses likelier than additions indirect); a pair also a variant at no less than its own need; on by measurement (A.12) |
| Callsign stage: a tiny tail inside the word | the extension rule also for a tail of E, T, I (EE, TT, IE, EI, ET, TE), only the longer's whole and glued readings weighed (0: the exemption as before) | `extension_tiny_tail` 1 | on by measurement: D1a's RBN part 8 to 6 judged false (at `extension_tiny_ratio` 1.5), confirmed calls 1 589 to 1 591, D1b unchanged (A.12) |
| Callsign stage: the tiny tail's ratio | the longer's whole and glued points on the carrier at least this many times the shorter's own, in place of `extension_ratio` for a tiny tail | `extension_tiny_ratio` 1.5 | heuristic, `covers_own_points`'s value reused, chosen after 2 was measured to lose N0ZT (post hoc); any ratio above 1 keeps the real call at equal counts, which 1 did not (A.12) |
| Callsign stage: a short copy beside a longer one | a whole word right beside a longer copy of it (past stray E, T, I; one over) that adds a tail and no glued sign-off is also read as that call at its own times, stripped, a word for the tiny tail's rule; one partner per longer copy, none with the same short copy on both sides (0: off) | `pair_copies` 1 | heuristic (one call sent twice, one copy short); built in-sample from NC4R, which it removes at exact equality (1.5 ≥ 1.5 × 1); on by measurement: D1a's RBN part 6 to 5 judged false, confirmed calls unchanged, D1b true and false counts unchanged (its only out-of-sample firings, 3 generated lists, touch true calls only) (A.12) |
| Callsign stage: one over for the pair | the longest pause between the two copies, in word spaces of 7 dits (the dit the shorter word's duration over its length in dits); 0 no bound | `pair_max_gap_spaces` 10 word spaces | heuristic, the CQ frame's `cq_max_gap_spaces` value reused; its own setting since the review of `cq-false-2` (A.12) |
| Callsign stage: the copies hold (final reports) | a call passing with under S points (default 3) at its place (`same_place_hz`) is held for max(`hold_free_s`, 2 × the length of its latest reading) of reading time, then reported only if it passes again | `hold_copies` 2, `hold_copies_below` S (set by the strictness, default 3), `hold_free_s` 0 | one copy and its word space about 1.2 copies (derived); 2 a heuristic margin (1.5, 2, 3 measured alike, at S = 2); the place's S points the report bar (A.12) |
| Callsign stage: the carrier holds (final reports) | 20 s when a longer call on its carrier would take the call off by the extension or the element rule were that call read 1 point more there (the rules' own tests exactly) | `hold_extension_s` 20, `hold_element_s` 20, `hold_reach` 1 | 20 s heuristic (20, 30, 45 s measured alike, 10 s less); in s, not dits: they wait for the rival station's next over; the reach of 1 point measured (1 and 1.5 alike, 0.5 and 2 less) (A.12) |
| Callsign stage: holds off by default | by one edit (the variant rule), by containment, a fixed free hold, a carrier test by points alone, a rival's share: each 0 | `hold_variant_s`, `hold_fragment_s`, `hold_free_s`, `hold_carrier_points`, `hold_rival_share` | off by measurement: the withdrawals they would anticipate were as often of real calls as of false ones (A.12) |
| Callsign stage: strictness | S points, 1.5 to 5 in steps of 0.5, default 3 (the general bars' own defaults, so a default configuration equals S = 3): sets `points_framed`, `points_bare`, `points_named`, `tiny_points`, `hold_copies_below` to S, and `points_known_bare`, `tiny_points_known` to min(2, S); the forms' bars and every other setting unchanged | `apply_strictness`, `kStrictnessDefault`, `kStrictnessMin`, `kStrictnessMax`, `kStrictnessStep`; the app's Strictness box and `--strictness`; `kz4ap-calls --strictness` | one bar for framed and bare calls: a heuristic; the default 3 the owner's choice (2026-12-05) from checkpoint 6's measured curve (`docs/plans/2026-12-04-checkpoint-6-results.md`; A.12); 2 a placeholder before |
| Callsign stage: busts over the band (variant, `false-calls-1`) | off (0); a variant: an unlisted call one character edit and one Morse element or letter gap from a call V, or a start of V or started by it, held at every place when V's points over the band reach 15 times its own and 4 at least, V read at 8 places (300 Hz buckets) or more; optionally only where V was read beside it (300 Hz, 120 s) | `band_variant_ratio` 0, `band_variant_min_points` 4, `band_variant_places` 8, `band_coincide_share` 0, `band_coincide_hz` 300, `band_coincide_s` 120 | off since the owner's ruling that a report is final (its gain was mostly calls already shown); the values heuristics chosen on D1a (A.12) |
| Callsign stage: which text it reads | the decoder's list as the search spaced it (`search_chars`, `search_corrections`), not the shown list with the word-space reader's spaces | `DecodedTextEvent::search_chars` | the coordinator's ruling (`word-gap-2`): call lists unchanged by the reader (A.12) |
| Callsign stage: a reported call shown as a word | each accepted reading's span (track, times, the call as read) kept; in the skimmer's list (and `--decoded`'s whole rows) the span's spaces are joined and a space put at both its edges; a span whose symbols no longer hold the call skipped, none splitting another call's letters; a live track's spans kept 1 800 s | `CallSearch::reported_spans`, `take_span_changes`, `callsign::call_word_edits`, `kSpanHorizonS` | the owner's concern (2026-12-02); 1 800 s heuristic (a row's 4 000 symbols) (A.12) |
| App: decoder-only mode | off by default; on, no stage runs | `UserChoices::decoder_only`, `--decoder-only` | owner (2026-11-18) |
| App: call list | every call by default; signed calls only an option | `UserChoices::signed_only`, `--signed-only` | owner (2026-11-18) |
| App: known-call download | on the button only; file 16 MiB at most, listing 1 MiB; fails after 30 s without data | `kMaxListBytes`, `kMaxListingBytes`, `kTransferTimeoutMs` | owner (the button); limits heuristic |
| App: settings kept | per user, an INI file; none read or written with `--no-settings`, without an operator or offscreen (unless `--settings`); a command-line option not saved unless changed in the run | `SettingsStore`, `start_choices`, `choices_to_save` | interface choices (README, "Settings kept between runs") |
| App: pane's pick on the waterfall | the nearest marker within 8 px | `WaterfallWidget::kPickPx` | heuristic (the marker is 8 px wide) |
| App: pane's pick from a call; its follow distance | the nearest listed row within 30 Hz, a live one first; a successor within 30 Hz | `row_near`, `TrackTable::kSamePlaceHz` | the list's own same place (the segmental path's D), reused; heuristic for this use |
| App: pane's successor | a live row, first track born after the followed signal's newest, started no earlier than 2 s before it was last heard (its latest symbol's end) | `SignalFollow::kSuccessorOverlapS` | heuristic (about the engine's 2 s replay) |
| App: pane's earlier text | 16 384 bytes, the oldest cut at a word space | `SignalFollow::kMaxEarlierBytes` | heuristic (about 20 min at 30 WPM) |
| App: calls on the waterfall | heard at their place (`CallRow::heard_s`) within 60 s of stream; white within 16 s; 3 lanes, 6 px between labels | `kCallLabelAgeS`, `kCallLabelRecentS`, `WaterfallWidget::kLabelLanes`, `kLabelGapPx` | heuristics (16 s: the picture's height at its first size, 380 rows at 23.4 rows/s, derived) |
| Spots: the level with the text | 10 log₁₀(10^(L/10) − 1) + 10 log₁₀(B / 500 Hz), dB SNR in 500 Hz of the averaged power; B = 1.5 bins, 8.789 Hz on the segmental path's fine bins (−17.55 dB), 35.16 Hz elsewhere (−11.53 dB) | `DecodedTextEvent::snr_500_db`, `spots::snr_in_500_hz_db`, `Engine::detector_noise_bandwidth_hz_` | derived (white noise, a carrier inside the bin) (A.16) |
| Spots: SNR | the highest level of the track's text within 60 s before its latest, + 4.05 dB, rounded to 1 dB | `SpotConfig::level_window_s`, `key_down_offset_db` | 4.05 dB measured (synthetic CW on a jittered grid of 48: anywhere in a bin, 15 to 35 WPM, 10 to 30 dB S₅₀₀; 5th to 95th percentile 3.18 to 4.92 dB below S₅₀₀); 60 s heuristic (A.16) |
| Spots: track and speed | the nearest track within 100 Hz with a level and a speed, a dead one's kept 120 s; its latest nonzero WPM | `SpotConfig::track_hz`, `track_keep_s` | heuristic (A.16) |
| Spots: respot | within 500 Hz of its last spot, again only on a reading 600 s after the spotted one; sooner on a reading after a move or a rising tag (none, DE, CQ) | `SpotConfig::respot_s`, `respot_hz` | 600 s sourced (the RBN's skimmers); 500 Hz heuristic; the rising tag sourced (A.16) |
| Spots: which calls | every reported call by default; only those read calling CQ an option | `SpotConfig::cq_only`, `UserChoices::spot_cq_only` | the coordinator's brief: the list's own default (owner, 2026-11-18) |
| Spot server | port 7300 on every interface, IPv4 and IPv6 (no option); 32 clients; 256 KiB unsent per client, then disconnected; 100 spots kept for `sh/dx` (10 by default, at most 100); a line 256 characters; 5 logins refused close; 60 s to log in; input read 4 096 bytes ahead, a line answered only under half the bound; the skimmer's call 1 to 12 characters | `UserChoices::spot_port`, `SpotServer::Options` (`login_timeout_ms`), `SpotServer::kRecentSpots`, `kReadBufferBytes`, `ClusterSession::kMaxLineChars`, `kMaxLoginTries`, `spots::kMaxCallChars` | every interface the owner's ruling (2026-11-29); the rest heuristics (7300 DXSpider's and manta's default; sh/dx's 10 DXSpider's; 60 s the coordinator's ruling) (A.16) |
| Segmental: margins | off (0); a variant: a merge's runner-up within R (measured at 16 nats; at most 16.6); symbols matched by time (30 ms or half the shorter's length; 2 ms; 3 agreeing; 24 steps); published at half-nat steps | `rival_margin_nats`; `note_rival`, `confidence_level` | the update derived (soft-output Viterbi); the constants heuristic (A.8e) |
| Segmental: error sign | a run of E's in one word, 5 to 16 (variant: from 4; 0 off), gaps max/min ≤ 1.5, marks ≤ 2, mean gap 1.5 to 4 T, mean mark 0.5 to 2.5 T, T the median own dot of the 16 letters before (at least 8), under half of them E, I, T; decided once followed | `ErrorSignRule` (`error_sign_*`), `read_error_signs` | heuristic (A.8e, "Error sign"); English's 0.29 E, I, T derived |
| Segmental: word spaces (word-gap-2) | between letters x = ln(gap/T), T the median own dot of 16 letters around; EM on the last 64 boundaries (10 iterations, two starts), μ_W − μ_L ~ N(0.847, 0.3²) at least ln 1.3, σ 0.25 at 4 pseudo-gaps in 0.1 … 0.5, share 0.25 at 8; LLR = Δμ(2x − μ_L − μ_W)/(2σ²), pooled σ; order-5 character model (cutoffs 3, 8, 16, 32; 65 986 rows) at weight 0.5; DP beam 20 nats, 64 states; at least 12 boundaries; decided again from 12 letters back; zero-length spaces kept | `WordSpaceRule` (`word_space_*`), `CharLm`, `fit_gaps`, `read_word_spaces`, `WordSpaceReader` | heuristics by measurement (A.8e, "Word spaces"); ln(7/3) ITU; the model's estimator standard (Kneser–Ney), its cutoffs a size trade |
| Segmental: word spaces, what reads them | the shown and written text only (the skimmer's list, `--decoded`, the plain decoder's panes); the call stage, the spots, the track judge and `kz4ap-calls --log` read the search's spacing | `DecodeUpdate::search_chars`, `search_corrections` | the coordinator's ruling (`word-gap-2`) (A.8e) |
| Segmental: word spaces, variants | off: a bonus for agreeing with the search's decision (`word_space_search_bonus_nats` 0); a guard near digits, the text model not read within so many letters of a digit with a bonus for the search's decision (`word_space_digit_guard_letters` 0, `word_space_digit_bonus_nats` 0); a word of the search's spacing with a call's form kept as spaced (`word_space_call_guard` 0) | `WordSpaceRule::search_bonus_nats`, `digit_guard_letters`, `digit_bonus_nats`, `call_guard` | off by measurement (`word-gap-2`: the call lists; the list shows reported calls' spans instead) (A.8e) |

## A.11 Definitions used in tests and the benchmark

- **Duplicate tracks** (det-2's count on real recordings, results analysis, not the engine's test): a symbol (not a word space) of
  track W is a copy when a track within 150 Hz of W (at its birth or its end), stronger by the detector's level (the larger of its
  levels at birth and end), alive at the same time, has a symbol of the same text whose start and end lie within 25 ms of W's; W is
  a duplicate when it has at least 8 symbols and at least half of them are copies (a track of fewer than 8 is not tested: its
  copied symbols are counted as 0). Two decoders behind like filters read one station's
  characters at the same times; an independent station's do not line up. Heuristics: 25 ms is about half a dot at 25 WPM. Short
  junk tracks on wide signals, retired as not Morse, count as duplicates of one another too.
- **Text shown twice** (copy-2's measure on real recordings, results analysis, not the engine's test): two tracks within 150 Hz
  of each other (at birth or at the end), alive at the same time, both proven when they end (`TrackEvent::proven`, the judge's: the
  tracks a list shows); a symbol (not a word space) of one and a symbol of the other are *printed twice* when their texts are equal
  and their starts and their ends each lie within 25 ms (the duplicate rule's match, without its level); *shown twice* when the
  list's rule (A.6, "A neighbor's text") leaves neither out, the source's listing read as its being proven. It sees exact twins only:
  a neighbor's keying read otherwise on the weaker row is not counted; A.6 gives that residual beside it. Counted once per pair of symbols. Heuristic, as the duplicate rule. It counts junk rows' junk too,
  where they are proven.
- **Ghost cells** (det-2's scratch generator over `kz4ap_synth`, 48 kHz, one seed): QSOs of three signals, A's CQ at the slot, B's
  answer 30 to 130 Hz away (12 to 18 dB S500), then A's long over (110 characters); A at 5 to 36 dB S500; jittered cells of offset
  (30, 45, 60, 80, 100, 130 Hz) and A's level (5, 12, 20, 28, 36 dB S500), three QSOs a cell; machine keying, 18 to 32 WPM. A
  copy: a symbol of a track within 15 Hz of B during A's over matching A's track's by text and by start and end within 25 ms.

- **SNR** (synthetic recordings): key-down carrier power A² (for a fading
  signal, its mean) over the noise power in a **500 Hz** bandwidth,
  σ²·500 Hz / fs. The generator adds complex
  white noise across the whole sampled span with σ = 0.02 FS. See section 5
  for converting to the detector's per-bin SNR.
- **Transmissions** (synthetic recordings): a signal may send its text
  several times (`repeats`), with `pause_s` seconds of silence between the
  last key-up of one sending and the first key-down of the next. The labels
  file lists each sending as a transmission with its start and end time, s;
  the signal's reference text is the sendings joined by word spaces. A
  signal may start at 0 s, the first sample of the recording.
- **Tune-up carrier:** an unkeyed carrier of `tune_s` seconds before the
  first sending, followed by 0.5 s of silence. It is not part of the
  reference text.
- **Drift:** the carrier's frequency changes linearly at `drift_hz_per_s`
  (Hz/s) from `freq_offset_hz` at the signal's start time t₀; its phase is
  2π·(f·t + ½·ḟ·(t − t₀)²).
- **Keying styles** (synthetic recordings, `keying`): every element and
  space duration is T·exp(N(μ, σ_ln²)), T = 1.2 s / WPM, never below
  0.2 dit. "machine" is exact PARIS timing (σ_ln = 0; the default). The
  others are VE3NEA's DeepCW styles with their parameters (MIT; notes in
  `docs/research/deepcw-generator-notes.md` §1):

  | Style (their name) | μ: dit, dah, element space, character space, word space | σ_ln: same order |
  |---|---|---|
  | computer (Computer) | 0, 1.10, 0, 1.10, 1.94 | 0.05, 0.016, 0.05, 0.016, 0.008 |
  | paddle (Paddle) | 0, 1.10, 0, 1.10, 1.94 | 0.05, 0.016, 0.05, 0.2, 0.2 |
  | bug (Vibroplex) | 0, 1.10, 0, 1.10, 1.94 | 0.05, 0.2, 0.05, 0.2, 0.2 |
  | hand (HandKey) | 0, 1.50, 0, 1.50, 2.0 | 0.15, 0.3, 0.2, 0.3, 0.2 |

  Medians exp(μ): 1, 3.00, 1, 3.00, 6.96 dits; hand key 1, 4.48, 1, 4.48,
  7.39 dits. Character and word spaces are one draw each (VE3NEA sums
  several draws; same medians). `imbalance_dits` = δ/T lengthens every mark
  and shortens every space; VE3NEA draws δ ~ N(0, (0.1·T)²) once per
  operator, and their training mix is hand 0.25, paddle 0.50, computer 0.25.
  `wpm_end` changes the speed within a sending: `step` switches at the
  middle word, `ramp` changes linearly from word to word.
- **Farnsworth spacing** (synthetic recordings, `farnsworth_wpm`): elements
  and element spaces at the character speed c (T = 1.2 s / c); character
  and word gaps drawn on the gap timebase T_g = (60/s − 37.2/c)/19 s instead
  of T, for an overall speed s (the ARRL standard, Bloom 1990: the added
  time per PARIS over its 19 gap units), so one PARIS takes 60/s s
  (derived). Random keying styles draw the gaps with their own σ_ln in
  units of T_g; an imbalance keeps its length in seconds. Suite group I:
  (c, s) = (18, 5), (18, 10), (25, 13), (25, 18) WPM (T_g/T = 7.84, 3.11,
  3.43, 2.02), machine and paddle keying, S₅₀₀ 5, 10, 20 dB. Labels carry
  `farnsworth_wpm` only when it is set.
- **Fading** (synthetic recordings, `fading_hz`, `fading_shape`): flat
  Rayleigh fading. The carrier is multiplied by a complex Gaussian gain
  g(t) with E|g|² = 1. `fading_hz` is the frequency spread f_D, Hz. The
  Doppler power spectrum is Gaussian with f_D = 2σ (`gaussian`, the
  default; the Watterson / CCIR 520 HF convention) or VE3NEA's DeepCW
  spectrum S(f) ∝ 1/(1 + (f/f_c)⁴), f_c = 0.625·f_D (`butterworth`;
  VE3NEA's parameter, taken from their code, not derived or measured here),
  whose Gaussian least-squares fit has 2σ = 1.01·f_D (measured by VE3NEA:
  their notebook fits a periodogram of one hour of simulated gain at
  f_D = 1 Hz and prints 2σ = 1.012 Hz; a fit to the analytic spectrum over
  ±20 Hz gives 1.016 Hz, computed; `docs/research/deepcw-generator-notes.md`),
  so f_D means the same spread to about 1–2%. The Butterworth has heavier
  tails: 0.91% of the power beyond 2·f_D, against 6.3×10⁻⁵ for the Gaussian
  (both derived, by integrating the two spectra; 2·f_D is 3.2·f_c and 4σ;
  the f⁻⁴ tail approximation gives 0.92%, the value `test_fading.py` checks
  within ±30%).
  The gain is synthesized at
  50 samples/s and linearly interpolated (at most 0.04 dB, Gaussian, or
  0.06 dB, Butterworth, of power lost relative to the mean between points
  at f_D = 3 Hz, derived).
  **Defect (the review of `synth-tail-1`, 2026-11-22): 50 samples/s does
  not realize a fast spread.** It cuts the Doppler spectrum at ±25 Hz, and
  the interpolation's triangle narrows it further. By coherence time (the
  lag where |ρ| first falls to 0.5, against the same synthesis at
  10·f_D samples/s; 8 gains of 60 s; measured) the realized spread is the
  request at 3 and 5 Hz (and at 7 Hz within seed scatter, about ±0.2 Hz) and 0.89, 0.80, 0.69 and 0.57 of it at 14,
  21, 30 and 42 Hz (Butterworth: 6.8 to 7.0, 12.4, 16.7, 20.8, 23.9 Hz; Gaussian
  within 0.02 of these); the review's yardstick, the second moment of the
  interpolated gain's spectrum, reads a Gaussian 20, 30, 42 Hz as 18.4,
  22.8, 25.2 Hz. `fading_full_rate` (off by default, so every set made
  before regenerates byte for byte; in the labels only when on)
  synthesizes the direct path's gain at max(50, 10·f_D) samples/s
  (heuristic, as the tail's taps), which realizes the request to 42 Hz
  (`test_tail.py`, by |ρ| at the Gaussian's half-correlation lag). No
  committed suite requests more than 5 Hz (B and VE3NEA's grid at most
  3 Hz, B2 at most 5 Hz), so none is affected. The scratch matched
  fast-fading set of 2026-11-21 (`build/tl-1/fast/`, git-ignored) was made
  without it: its 7–14 Hz cell realizes about 6.8–12.4 Hz and its
  21–42 Hz cell about 16.7–23.9 Hz.
- **Diffuse tail** (synthetic recordings, `tail_db`, `tail_decay_s`,
  `tail_fading_hz`; `training/kz4ap_synth/tail.py`): off unless `tail_db`
  is set, and only then written to the labels, so every existing set is
  unchanged (its recordings regenerate byte for byte). Scattered, delayed
  copies of a station's keyed carrier, added to its direct path; the
  standard diffuse-scatter channel, a tapped delay line of independent
  Rayleigh taps:
  s_tail(t) = A e^(j(2πft + φ)) Σ_k √w_k g_k(t) env(t − d_k), with A, f, φ
  and env (edges included) the direct path's, taps at d_k = (k + ½)·1 ms
  for k < ⌈5τ / 1 ms⌉, τ = `tail_decay_s` (s), weights w_k ∝ e^(−d_k/τ)
  summing to 10^(`tail_db`/10), `tail_db` in dB re the direct path's mean
  key-down power. Each g_k is a complex Gaussian gain, E|g_k|² = 1, with a
  Gaussian Doppler spectrum of spread f_D = 2σ = `tail_fading_hz` (Hz),
  independent of the other taps and of the direct path's fading. The phase
  e^(−j2πf d_k) a delay adds is a constant phase of a circular Gaussian
  gain and is absorbed into g_k (derived). After a mark longer than the
  delays, the tail's mean power t after key-up is
  10^(`tail_db`/10)·e^(−t/τ) re the direct path (derived; a shorter mark
  leaves less; `test_tail.py` checks it within 1 dB from 5 to 80 ms), t
  counted from the fall's half-amplitude point: key-up for "centered"
  edges, key-up + E/2 for "start" edges (whose fall ends E after key-up),
  key-up − E/2 for "inside" edges. Exactly, the profile is a staircase,
  P(t) = Σ_{d_k > t} w_k, which follows
  10^(`tail_db`/10)·(e^(−t/τ) − e^(−5))/(1 − e^(−5)), differing from it by at
  most ±Δ/(2τ) relative to 10^(`tail_db`/10)·e^(−t/τ)/(1 − e^(−5)) (so the relative
  error grows only in the last millisecond before the 5τ cut, about −30 dB re the
  tail's starting power), Δ = 1 ms the tap spacing (derived; ±3.3% at τ = 15 ms). It is
  valid for τ ≫ 1 ms: a τ under about 1 ms leaves one tap or a few
  (τ = 0.01 ms gives one tap, at 0.5 ms). A non-finite `tail_db` or
  `tail_decay_s`, a τ at or below 0 s and a negative `tail_fading_hz` are
  refused; `tail_fading_hz` 0 is a static tail (each tap one complex
  Gaussian draw), as `fading_hz` 0 is no fading. The
  tail is built at 4 kHz as a complex baseband, each tap's gain synthesized
  at max(50, 10·f_D) samples/s and linearly interpolated, then linearly
  interpolated to the recording's rate (heuristic rates). The cut at 5τ
  leaves e^(−5) = 0.67% of the profile's power out (derived); the 1 ms tap
  spacing is a heuristic (1/20 of a dit at 60 WPM, which is 20 ms, and τ/15
  at the default τ). The direct path's
  samples are the same with the tail on or off: the tail draws from its own
  random stream ([seed, index, 4]) and the signal's span is extended by the
  tail's reach only for the tail (`test_tail.py` checks that with the tail
  made zero a recording is bitwise the one without, for every edge
  placement and a signal keyed to the recording's end). A QSO's overs take
  no tail (refused by `generate` and by `labels`). The
  defaults when `tail_db` is set, τ = 15 ms and f_D = 8 Hz, with `tail_db`
  −7 dB re the direct path, are **measured**: fitted to the owner's two W1AW
  clips (80 m, 2026-11-19, 35 WPM machine keying) by applying the same
  measurements to synthetic recordings of the clips' text (one station,
  120 s, 35 WPM machine keying, 2 ms centered edges, direct path Butterworth
  f_D 4 Hz, S₅₀₀ +26.5 dB) over a grid of `tail_db` −12 to −6 dB re the direct path's mean key-down power, τ 10 to
  60 ms, f_D 3 to 40 Hz: `kz4ap-fading --fall`'s power after a mark's fall,
  dB re the mark, at 4 to 40 ms (0.52 dB rms from the clips' mean; the two
  clips differ from their mean by 0.63 dB rms), its coherence with the mark
  over the same times (0.044 rms; the clips 0.029), and the share of dits
  whose next 4 to 34 ms hold a mean power at or above −10 dB re the dit
  (0.39; the clips 0.47 and 0.34). Choosing among the grid's near ties by
  these three together is a heuristic. The model reproduces the clips' one
  other signature: a gap's power does not follow the mark before it (a
  slope of gap power, dB re the median mark, on that mark's level of
  0.06 and 0.10 dB per dB on the clips, about 0 on the model).
  **Limitations.** The exponential profile is a standard choice, not the
  clips' shape: the clips' fall is flatter from 4 to 10 ms (−10.2 to
  −10.8 dB re the mark against the model's −9.7 to −11.1). The fit assumed
  the direct path's fading (Butterworth, f_D 4 Hz); the clips' slow fading
  (`kz4ap-fading`'s spread of the median key-down level per second, dB re
  the noise: 3.9 and 3.6 dB rms for clip03 and clip11 over the 38 s cuts,
  3.4 and 3.6 dB rms over the 31 s spans the owner copied, the values of
  the decision log's 2026-11-21 entry) is about twice that path's (1.9 dB
  rms over 120 s), a property of the direct path, not of the tail. The tail adds its power
  to the marks (+0.8 dB at −7 dB), and S₅₀₀ stays the direct path's.
- **Interferers and tags:** a labeled signal with `score: false` is an
  interferer. The benchmark matches it to its track (so that track is not
  counted as a false track) but leaves it out of every error rate and of
  detection recall. `tag` names the condition a signal represents
  (for example `df 100 Hz, +10 dB re wanted key-down power`), and suite summaries group by it.
- **Two-station QSOs** (synthetic recordings, `senders`, `overs`): the two
  stations of a QSO are one labeled signal, as a receiver hears them on one
  channel when they are close; `station_labels` also labels each station
  as its own signal at its own carrier, for stations heard as two tracks.
  The answering station's offset is drawn, where a suite draws it, with
  |f_sep| in 0–10 Hz with probability 0.40, 10–50 Hz 0.30, 50–100 Hz 0.15
  and 100–200 Hz 0.15 (**heuristic**: zero-beat by ear versus sidetone and
  RIT mismatch; no measured distribution yet). Over k is keyed at its sender's speed, keying style and
  imbalance, on its sender's carrier (`freq_offset_hz` + `offset_hz`, Hz)
  at its sender's level (S₅₀₀ + `relative_db`, dB, noise in 500 Hz), with
  its sender's own carrier phase and fading path; a silence drawn uniformly
  from `turn_s` (default 0.5–2.0 s) separates two overs. The labels list
  each over as a transmission with its sender, speed, style, imbalance,
  offset and level, so the first word of every over is scored.
- **Keying edges** (synthetic recordings, `edge_s`, `edge_placement`):
  every mark rises and falls as a raised cosine, c(x) = ½ − ½ cos(π x) for
  x = (t − t₀)/`edge_s` from 0 to 1 (0 before, 1 after), where `edge_s` is
  the cosine's **full length** (s), not its 10–90% time (10–90% = 0.5903 ×
  `edge_s`, derived: (π − 2 acos 0.8)/π). `edge_placement` says where the
  edges lie, one of three values:
  - **"start"** (D17; owner, 2026-10-23): the rise starts at key-down and the
    fall at key-up, so env(t) = c(t − on) · (1 − c(t − off)) for each mark
    (summed over marks), 2.5 ms 10–90% (owner), full length
    `edge_s` = 2.5 ms / 0.5903 = 4.235 ms (derived). Each mark keeps its
    keyed length at half amplitude at every speed (its envelope crosses ½ at
    on + `edge_s`/2 and off + `edge_s`/2) and reaches `edge_s` past its
    key-up; a 12 ms dot is 7.765 ms flat (65%). A mark shorter than
    `edge_s` follows the product and never reaches 1; a gap shorter than
    `edge_s` sums the fall and the next rise, which stays at or below 1
    because c does not decrease (derived). These are the edges of DEV2
    (DEV2e) and of every new suite, **set explicitly by their builders**
    (`D17_EDGES` in `training/kz4ap_synth/generate.py`): they are not the
    code's default.
  - **"centered"**: each edge is centered on the mark's end, so the
    50%-amplitude length is the nominal one: VE3NEA's convention with their
    2 ms edges (groups B and B2).
  - **"inside"**: milestone 1's: each edge lies inside its mark (5 ms, the
    default of `SignalSpec` and of `keying_envelope`), so a mark is `edge_s`
    shorter, and a space `edge_s` longer, at 50% amplitude than its nominal
    length: an imbalance of −5 ms/T, −0.10 dit at 24 WPM (derived). **The
    milestone-1 scenarios and suites (single, band, `smoke`, `full`,
    including the stage-1 benchmark's groups) keep these edges, because they
    are frozen evidence: the smoke check's figures below rest on them**
    (new decoder plan 1b, Ruling 70). Group S scales its 5 ms with its time
    base (× 25/12).

  S2 (the stretch test of the development set) scales D17's edges with its
  time base, 2 × 4.235 ms = 8.470 ms, placement "start" (plan 1b,
  Ruling 62). The labels carry `edge_s` and `edge_placement` (an older
  field, `edges_centered`, is gone: "centered" is its True).
- **Oracle frequency** (the oracle channels of viterbi and segmental, `kz4ap-bench
  --oracle --decoder viterbi|segmental`; design Part 1, plan O3): the detector
  frequency an oracle channel follows is its label's true carrier, as the
  generator makes it (angle 2πft + πḟ(t − start_s)²): f(t) =
  `freq_offset_hz` + `drift_hz_per_s`·(t − `start_s`), Hz from the span's
  center, for a signal of one station; for a QSO label, the over in
  progress, `freq_offset_hz` + its sender's `offset_hz` (+ the same drift
  term, from the QSO's `start_s`), switching at each transmission's
  `start_s` (the first from 0 s) and held through the silence after it.
  It is evaluated at each 32-sample channel block's start (21.33 ms) and
  held over the block. A per-station label of a drifting QSO is refused
  (its `start_s` is the station's first over, not the QSO's). The other
  decoders' oracle channels keep the label's frequency at `start_s` as
  their anchor (Matched) or mixing frequency (the bank), unchanged. The
  frequency genie (`--genie frequency`), which gave the decoder the
  carrier, is removed: the channel now carries it.
- **Character error rate (CER):** the minimum number of symbol insertions,
  deletions and substitutions to turn the decoded text into the reference,
  divided by the number of reference symbols. A prosign token counts as one
  symbol, and word spaces count as symbols; BK, run together or not, is two
  (B and K), the text never marking how it was sent.
- **Where the edits are** (spec §5.4): the benchmark takes one minimum-edit
  alignment (ties broken, from the end, as match or substitution, then
  deletion, then insertion) and charges each edit to one reference symbol:
  a substitution or deletion to its own symbol, an insertion to the
  reference symbol it precedes (the last one after the end). An edit that
  involves a word space on either side is a **space edit**; the rest are
  **character edits**. Reported alongside CER, each summed over scored
  signals before dividing:
  - **character CER** = character edits / reference symbols that are not
    word spaces;
  - **space error rate** = space edits / reference word spaces;
  - **first-word CER** = edits charged to the first word of each
    transmission / the symbols of those words.
  Character and space edits add up to the CER's edit count. The benchmark
  also reports, for each transmission (for a QSO, each over): its reference
  symbols and the edits charged to them, and the same pair for its first
  word.
  **Where an edit lands when the alignment is ambiguous is a heuristic, and
  it biases first-word and per-transmission rates upward.** Walking the
  trace back from the end and preferring a match or substitution over a
  deletion or insertion (the tie-break above) means that among several
  minimum-edit alignments, matches are pushed as late as possible and
  deletions/insertions as early as possible — so an ambiguous edit is always
  charged to the *earliest* reference symbol it could belong to, never a
  later one. Two consequences: (1) when the reference text repeats (for
  example a CQ sent twice) and a later repetition is the one actually lost,
  the missing symbols are still charged to the first occurrence, so
  first-word CER for that transmission can read 100% even though the first
  word was copied correctly; first-word and per-transmission CER are
  therefore an **upper bound**, not an exact attribution, whenever the text
  repeats or whole words are dropped. (2) An insertion decoded before a
  transmission's own start (for example noise the decoder read as characters
  before the true key-down) is charged to that transmission's first
  reference symbol, i.e. counted against its first word, because insertions
  are charged to the reference symbol they precede. Because insertions can
  outnumber a short first word's own symbols, first-word CER (and the
  per-transmission and space rates, by the same mechanism) can exceed 1.
- **No-space CER** (VE3NEA's metric): the Levenshtein distance between
  reference and decoded symbols with every word space removed, over the
  reference symbols that are not word spaces. It differs from character
  CER when a character and a word space trade places.
- **Letters** (viterbi's and segmental's rates): the reference text's characters
  that are not word spaces, a prosign counting one (1 086 215 in the
  development set DEV2, counted by the plan's analysis).
- **Search error** (viterbi and segmental): every edit, word-space edits
  included, in the bench scorer's alignment (above) between a run's text and
  the text of the *wide-beam reference*, the same decoder on the same
  recording with a much wider beam and higher ceiling (80 nats and 17 000
  stories, the first prototype's placeholders); counted per 1 000 letters.
- **Live stories** (viterbi): the stories alive after a sample's
  pruning. Its statistics (`SearchStats`, kept when `ViterbiConfig::stats`
  is set) count the samples by live stories in bins of 10, the mean and the
  largest in each 0.1 s, the samples at which the ceiling dropped a story,
  and what became of each newborn line (born from silence or as a rescue;
  when it first led; its largest deficit behind the best until then; the
  step, merge, beam or ceiling, that removed its last story).
- **Bench settings** (`kz4ap-bench --set NAME=VALUE`, repeatable): read as given and applied after all options (`bench/src/main.cpp`), since which decoder a setting belongs to is known only then, and before the recording is read, so a refused setting costs nothing and the order of `--set` and `--decoder` does not matter. With `--decoder viterbi` it sets a `ViterbiConfig` field by its name. With `--decoder segmental` it sets a `SegmentalConfig` field where the name is one (`beam_nats`, `ceiling`, the gap stretch's and the filter scales' included, `filter_scales` as a JSON list or one number), else the field of `SegmentalConfig::model`. An unknown name is refused; so is `--set` with the other decoders.
- **Message text** (synthetic recordings, `training/kz4ap_synth/messages.py`):
  CQ calls, contest exchanges, and whole ragchew QSOs as a list of overs,
  each with its sending station: CQ, answer, RST and name and QTH, rig and
  power and antenna and weather, optional chat, closing. `<BT>` separates
  thoughts inside an over; every over before the closing ends with `<AR>` and
  `<KN>` (the answer with `<AR>`); each station's closing over ends with `<SK>`.
  Templates and callsigns are this project's (heuristic). Filler text draws
  i.i.d. characters and word lengths from VE3NEA's on-air tables (DeepCW,
  MIT; E is 11.9% of characters, mean word length 3.06 characters).
- **CPU time per channel-second:** the process's CPU time (user plus
  kernel) over the bench's timed window divided by the total duration of
  channel output delivered to decoders, summed over channels, in ms per
  channel-second. The timed window (`bench/src/main.cpp`, `cpu_started` to
  `cpu_s`) starts after the labels are read and the engine is built, and
  covers reading the WAV file block by block, the engine (the shared FFTs,
  the channels, the decoders and, except in oracle mode, the detector) and
  the bench's own event subscriber, which collects the decoded text; it
  ends after `finish()`. In oracle mode (`--oracle`; groups A–G and
  "H, oracle") the detector is skipped, though the windowed spectrum FFT
  still runs. So it is an upper bound on the per-channel cost, and oracle
  and detector runs are not comparable; `decoder_ms_per_channel_s` counts
  only steady-clock time inside decoders (the engine runs on one thread).
  Measured values: 2a record, sections 3.3 and 8.4 (Envelope and
  Matched; they vary by about a fifth between sessions on one machine);
  Plan A record, section 4.6, and the Plan B record (the bank).
- **Smoke check** (`bench/smoke.sh`; CI runs it on Windows and Linux):
  generates the `smoke` recording (band scenario, 8 stations, 30 s,
  192 kHz, seed 1) and scores it twice on each path. The Envelope path
  (`--decoder envelope`) must meet `bench/baselines/smoke.json` (CER
  ≤ 0.09, detection recall ≥ 0.875) and the Matched path
  `bench/baselines/smoke-matched.json` (CER ≤ 0.07, recall ≥ 0.875); the
  two runs of each path must write byte-identical results (run-to-run
  determinism on one platform). **CI therefore bounds the Envelope CER; it
  does not pin bit-identity with milestone 1.** What establishes that the
  Envelope path is unchanged: the generator's frozen-copy tests
  (`test_default_signals_match_milestone_1_generator`,
  `test_band_defaults_match_milestone_1` in `training/tests/test_generate.py`:
  the band scenario and the generator's default output match frozen copies
  of milestone 1's code), reading the engine's Envelope path (final branch
  review, 2026-09-30), and its smoke CER, 34 edits in 964 symbols (0.0353,
  measured), the same as at milestone 2a's Task 2, before any engine
  change. These figures stay valid: the `smoke` recording keeps milestone 1's
  "inside" edges (Keying edges, above), so D17's edges change none of them.
  **Provenance of the Matched limit 0.07 (heuristic):** the
  measured 0.0622 = 60/964 (Windows, before milestone 2a's Tasks 15 and
  16) plus a margin of 3/482 = 6/964 (0.0685), rounded up to two decimals:
  the check fails from 68 edits (Envelope's 0.09 fails from 87 edits, a
  margin of 52 over its 34). The limit is never widened, and is tightened
  only when the Matched CER is below 0.0622 on both CI platforms, Windows
  and Linux, to the higher of the two plus 6/964, rounded up to two
  decimals. The measured history (now 0.0436 = 42/964 on Windows; the Linux
  value not yet measured, so the limit stays 0.07): 2a record, sections
  3.5 and 8.4.
- **Suites** (`training/kz4ap_synth/suites.py`): `smoke` is the CI
  recording; `full` covers sensitivity (oracle, S₅₀₀ −10 … +20 dB at 12, 25
  and 40 WPM), fading anchored to VE3NEA's DeepCW benchmark (their
  Butterworth spectrum, f_D grid 0.1, 0.3, 1, 3 Hz, their ten SNR points as
  S₅₀₀ = their 3 kHz key-on SNR + 7.78 dB, their styles, imbalance, style mix
  and text statistics, and their 2 ms centered edges; compare their curves
  with the no-space CER, their metric), fists, speed changes, interference,
  tuning offsets and drift, whole ragchew QSOs (one station's speed and
  style for both sides), two-station QSOs 0–200 Hz apart with each
  operator's own speed, style, imbalance and level, strong signals, pauses, tune-up carriers, stations
  present from the first sample, crowded bands and a whole band.
  **Per-over CER** (QSOs): the edits charged to an over's reference
  symbols by the benchmark's alignment, over those symbols; the word space
  between two overs belongs to neither.
  **Intervals:** every rate and crossing in the summary carries a
  bootstrap 95% interval over signals (1000 resamples; errors cluster
  within a signal, so signals are the units), and decoders are compared
  signal by signal on the same recordings. The full suite is sized for
  3 seeds: at least 1000 characters per S₅₀₀ point in groups A–C, and at
  least 100 fade times per point at f_D = 0.1 Hz.
  **QSO regimes** (group H): how the detector sorts a QSO's two stations
  into tracks depends on the decoder's attribution rule (section 6), so
  the regime is judged per path (`suites.qso_regime`):
  - **Envelope path** (`Attribution::Bins`, the milestone-1 rule; derived
    from the 3-bin minimum peak separation at 23.4 Hz bins): same-track
    for an answering station within 2 bins (46.9 Hz) of the caller,
    ambiguous below 3 bins (70.3 Hz; it depends on where the stations fall
    within their bins), separate-track from 70.3 Hz. This is the regime
    word in every group-H tag (written when the recording is generated).
  - **Matched path** (`Attribution::Distance`, the default): same-track
    below D_ch = 47 Hz; ambiguous from D_ch up to D_ch + 2 bins = 93.9 Hz;
    separate-track from 93.9 Hz. The code has no band of its own: it
    tests whether a peak's interpolated frequency is strictly less than
    D_ch from the track's current frequency (itself an interpolated peak
    frequency). The band is the derived bound on how far those can read
    from the carriers: each interpolated frequency is clamped to ±½ bin
    around its peak bin, and a clean tone's peak bin lies within ½ bin of
    its carrier, so each can be up to one bin (23.4 Hz) off, and carriers
    up to D_ch + 2 bins apart can read closer than D_ch (a bound for one
    step; a track that followed intermediate peaks over several frames
    could go farther, which the code allows and no run has shown). How the
    full suite's QSOs fell into tracks on the Matched path (measured): 2a
    record, section 8.5.
  In the full suite's QSOs (grid 0, 10, 25, 50, 100, 200 Hz; drawn offsets
  up to 42.8 Hz, 53.9–70.2 Hz and from 94.6 Hz) the two rules put every
  QSO in the same regime. Each QSO is scored with one label for the QSO
  and with one label per station. The summary marks with † the view that
  does not fit: through the detector, by the QSO's regime on the row's own
  path (labels per station do not fit a row whose QSOs are all
  same-track, labels per QSO one whose QSOs are all separate-track;
  ambiguous rows and rows that mix regimes fit both; a row whose QSOs fall
  in another regime on its path than its tag's word says so, "on this
  path: …"); with oracle channels, by the channel's passband, whose
  response relative to the passband is −1.17 dB at 100 Hz from its center,
  −6.02 dB at 150 Hz and −18.0 dB at 200 Hz (measured, A.7): labels
  per QSO fit when the answering station is less than 150 Hz from the
  caller, labels per station otherwise.
  **Summary precision:** no bootstrap interval is printed for a row with
  fewer than 2 signals, and an S₅₀₀ crossing is computed only when every
  S₅₀₀ point holds at least 2 signals (groups that draw S₅₀₀ per signal,
  band and crowded, have one per point and get none). A crossing at the
  lowest point, where no point fails, is printed "≤ x dB". First-word and
  per-over CER are upper bounds (see "Where the edits are" above).
  **Not meaningful (oracle anchor):** with oracle channels there is no
  detector, so the Matched tracker's anchor is the labeled frequency and it
  fine-tunes only within ±12 Hz of it (section 7, "Frequency
  re-centering"). A Matched row (and its paired difference, and its
  per-over row) of an oracle recording is marked "not meaningful (oracle
  anchor)" when some label in it gets more than 12 Hz from its labeled
  frequency: a drift of ḟ Hz/s over the signal's length t_end − t_start,
  |ḟ|·(t_end − t_start) > 12 Hz, or a QSO label whose answering station is
  more than 12 Hz from the caller. A per-station label's channel sits on
  that station, so the per-station view is not marked.
  **S₅₀₀ at a CER threshold:** for a condition with at least three S₅₀₀
  points, CER per point is pooled over its stations; scanning down from the
  highest S₅₀₀, the first point above the threshold and the one above it
  bracket the crossing, interpolated linearly in dB. No crossing is
  reported if the highest point already fails; if none fails, the lowest
  point is reported (an upper bound).
- **Frequency error:** for each matched label, |f_tracked − f_true|, Hz,
  where f_tracked is the frequency of the track's latest decoded text
  (its birth frequency until then) and f_true is the label's carrier; for a
  QSO label, the carrier of the station that sent the last over (that is
  where the latest text came from); for a station label (group H), that
  station's carrier. Signals with drift are left out. Summaries report the
  median per condition.
- **Recorded channel streams** (`kz4ap-bench --oracle --record-channels
  DIR`): for each label i, `channel-(i+1).c64` holds oracle channel i + 1's
  channelizer output (r = 1500 samples/s at 48 and 192 kHz; complex64, I
  then Q, little-endian; FS), before the frequency tracker, so the station
  sits at f_off = labeled frequency − channel center (up to ±½Δf =
  ±11.7 Hz); `channels.json` gives each channel's label index, labeled
  frequency, center (Hz from the span's center), first sample index and
  sample count. The decoder that reads them (`kz4ap-bank-replay`, as the
  stage-1 prototype did) mixes the stream down by f_off (and a labeled
  drift) itself. With `--decoder viterbi` the stream is the followed one
  (A.7), its center the label's frequency, and a channel whose center
  moves (a drifting or QSO label) stops the run with an error when it
  first moves.
  **Detector form** (`--record-channels DIR` without `--oracle`, used with
  `--decoder matched`): `channel-<track id>.c64` holds the channelizer
  output of every channel the detector opens, from its first block to its
  track's death (to the end if it never dies). `channels.json` gives each
  one's track id, `birth_freq_hz` (the track's frequency at birth, Hz from
  the span's center), center, first sample index, `open_s` (first sample
  index / r, s), `close_s` (end of its last block, s; null unless the track
  died), sample count, and `anchors`: [first sample index, Hz] at every
  block where the detector's frequency for the track changed
  (`ChannelBlock::anchor_hz`). `label_index` and `label_freq_hz` are null
  (and `birth_freq_hz` is null for oracle channels, whose entries carry
  `open_s`, `close_s` and `anchors` too). The stage-1 prototype
  (`streams.anchored_baseband`; removed on 2026-10-07) decoded these: it
  mixed a detector channel down by
  anchor − center, block by block, with a continuous phase: the anchor the
  Matched path's NCO starts from and follows (option 1), without the
  tracker's fine-tuning within ±12 Hz of it. Mixing at the channel's
  center alone would leave the station up to ±½Δf = ±11.7 Hz off, which
  through a 40 ms branch costs 10·log₁₀|sinc(11.7 Hz × 40 ms)|² ≈ −3.4 dB of
  signal power relative to a centered station (derived), a handicap the
  Matched path does not have.
- **Externally decoded text** (`kz4ap-bench --labels L --score-decoded
  D.json`): one text per label, in the labels file's order, scored as
  oracle tracks 1…n at the labels' frequencies by the same scoring and JSON
  as an engine run (`bench/src/report.cpp`); `tracked_freq_hz` is null and
  `channel_seconds` 0. Checked identical to an engine oracle run's own
  texts on the smoke recording (apart from `tracked_freq_hz`).
  **Tracks form**: `{"front_end", "recording", "tracks": [{"id",
  "freq_hz" (birth, Hz from the span's center), "text", "last_freq_hz"
  (optional; defaults to "freq_hz")}]}`, one entry per detector track,
  scored as the engine's detector path is — tracks at their birth
  frequencies matched to labels within 50 Hz, false tracks counted — by the
  same code (`score(..., match_by_order = false)`, `score_json`,
  `print_score`); `tracked_freq_hz` is each track's `last_freq_hz`. A file
  must give either `texts` or `tracks`, not both. Checked identical on the
  smoke recording's Matched detector path (apart from `tracked_freq_hz`).
- **Runs on recorded channels** (`training/kz4ap_proto/runner.py` records
  the channels and scores the decoded files, `metrics.py`, `report.py`;
  built in milestone 2b, stage 1, for the Python prototype, removed on
  2026-10-07; `kz4ap-bank-replay` now writes the decoded files, oracle
  test cases only). **Oracle copies:** the recordings of the groups normally decoded
  through the detector path (pauses, strong, tune-up, first sample, band,
  crowded; `suites.ORACLE_COPY_GROUPS`) are decoded once more on oracle
  channels, as result `<recording>.oracle` in
  group `<group>, oracle`, by Envelope and Matched (`kz4ap-bench --oracle`)
  and by the bank (`kz4ap-bank-replay`), so every regime has a like-for-like decoder
  comparison; group H already has its own oracle copy. **Channels:** the
  oracle test cases' channels are recorded with `--oracle --decoder envelope
  --record-channels` and mixed at the label; every non-oracle recording is
  recorded once more through the Matched path's detector (`--decoder
  matched`, no `--oracle`, D_ch = 47 Hz) as `<recording>.detector`, each
  channel decoded from its opening and mixed by the detector's frequency
  block by block (by the prototype; the replay tool decodes oracle test
  cases only), and scored in the tracks form under the engine's own
  result names, so on the detector path such a run pairs with Matched
  per track (the same tracks) and with Envelope per label (Envelope's
  detector opens its own tracks). **Comparison** (no acceptance gate;
  owner, 2026-09-30): for each (group, tag), the mean over signals of the
  per-signal CER difference (the run minus the reference, on the same
  labels), with a paired bootstrap 95% interval; "better" if the
  interval's upper end is below 0, "worse" if its lower end is above 0,
  else "unchanged"; "no interval" below 2 signals. The CER columns beside
  it are pooled (summed edits over summed symbols), so a paired mean and
  the difference of two pooled CERs can differ, even in sign. **What the
  statistics do and do not model:** the "interval excludes 0" verdict is
  a convention (heuristic), not a derived decision rule. The bootstrap
  unit is the signal (1000 resamples of signals within each group and
  tag, the milestone-2 convention); signals of one recording share its
  noise and keying draws, and that within-recording correlation is not
  modeled, so intervals are likely too narrow where a regime has few
  recordings (the report shows the number of recordings per regime).
  There is no multiplicity correction: with R regimes compared, about
  0.05·R that are truly unchanged are expected to read better or worse by
  chance; the report prints that number beside its counts. Rows not comparable by construction are marked and not
  counted: group F drift (the oracle mix follows the labeled drift,
  favoring the run) and group H oracle QSO labels with a nonzero
  answering offset (the answering station is off the mix, handicapping
  it). **Which track a label scores** on the detector path (`score`,
  `match_by_order` false; since `word-gap-2`): among the tracks not yet
  matched within 50 Hz of the label's frequency whose text holds at least
  half the most letters any of them holds (spaces not counted), the one
  nearest the label's frequency; at equal distance the one with more
  letters. Before, the longest text with its spaces won, so a keyed
  neighbor 40 Hz off whose junk held about as many letters won or lost by
  its word spaces; detector-path scores of earlier commits are not
  comparable where two tracks lie within 50 Hz of a label. On the oracle
  path track i scores label i. **Detection measures** on the detector path, per decoder and
  group: labels scored, labels detected, detection recall (detected /
  scored) and false tracks (tracks that decoded text and matched no
  label), summed over each recording's main test case, and tracks per QSO
  (group H, as in the suite summary); as the bench counts them they depend
  on the decoder. **The bank's own statistics** (oracle channels,
  scored labels): *speed error* — at each selection instant from 3 s after
  a transmission's start to its end, the selected branch's fitted dit T is
  "off" if |ln(T/T_true)| > ln 1.5 or there is no fit, T_true = 1.2 s/WPM,
  constant-speed labels only (no `wpm_end`; QSOs only if both senders share
  a speed) at S₅₀₀ ≥ 6 dB; reported as the fraction of instants off, with a
  bootstrap 95% interval over channels, and *lock-ins*, transmissions with
  off instants for 3 s or longer in a row; *switches* of the selected
  branch per minute of transmission time, and *alternations*, a switch
  straight back to the previous branch within 5 s; *spurious over starts*,
  over starts from 1 s after a transmission's start to its end, per
  transmission; *false characters*, final characters other than word
  spaces starting outside every transmission padded by 0.5 s, per minute
  outside the padded transmissions; *decoding CPU*, the decoded files'
  CPU time per channel-second (s/s; the replay tool's per-channel thread
  time). All
  thresholds here (×1.5, 3 s, 5 s, 1 s, 0.5 s, 6 dB) are heuristic choices
  of the report, not measured.
- **Bank corrections in the bench** (`kz4ap-bench`, any decoder): the
  bench assembles each track's final and immediate text from the events
  (`TrackText`, A.8c "The consumer's rule"), writes both per track (`text`,
  the final text, and `text_immediate`), and scores both: `cer` (and every
  other rate, and the baseline check) on the final text, and
  `cer_immediate` (with `decoded_immediate`, `edits_immediate` and
  `cer_immediate` per signal) on the immediate text. The JSON keeps the
  key `front_end` (stage 1's tooling reads it) and adds `decoder`, with the
  same value (`envelope`, `matched` or `bank`). For Envelope and Matched
  the two texts are equal. For the bank it also writes, per track,
  `corrections`: every correction the events carried, with `t_s` (s,
  stream time), `reach_s` (s), `reason`, and `removed` and `inserted`
  (characters): the final text's characters from the correction's index on
  against its new ones, less what the two share at their start (an index
  before the first change) and at their end (characters re-sent
  unchanged), so the smallest contiguous block that differs; an upper
  bound of the correction's edit distance (derived), and removed plus
  inserted, summed over a track, is at least the net Levenshtein distance
  from the immediate to the final text (derived: an append adds the same
  character to both texts, and each correction changes the final text by
  at most its removed plus inserted). `kz4ap_synth.suites summarize`
  counts them per group (section "Corrections" of the summary: corrections
  per channel-minute of the group's engine runs, by reason, the reach's
  median, 99th percentile and maximum, numpy's linear percentile, and the
  characters removed and inserted per channel-minute, shown as "—" for
  results written before these counts; each engine run once, a
  detector-path recording's station-label result being the same run).

## A.12 Callsign stage

### Exact form

`engine/include/kz4ap/callsign.hpp` and `engine/src/callsign.cpp`; the tool `kz4ap-calls` (`bench/src/calls_main.cpp`) runs it over a
recording or over a log of a decoder's events, and the app holds it in `app/src/call_list_model.hpp`, on the GUI's thread.

**Form.** `parse_form`: letters, digits and at most one slash. A base call is a prefix of length p, then d digits, then l letters, with
l from 1 to 4 and d from 1 to 4, d > 1 being a *special* form, and d = 1 with l = 4 an *unusual* one (`ParsedCall::unusual`). p is 1 only
for the series that are a whole letter's (B, F, G, I, K, M, N, R, W); else 2; 3 only for a digit, a letter and a letter that open a half
series or Guinea's 3XY (`three_character_prefix`: 3D?, 3XY; 3DA0RU, 3XY1D), and then l is at most 3. A prefix of the United States'
series (`us_prefix`: K, N or W alone, or followed by a letter, or AA to AL) with d = 1 takes the FCC's forms (`us_form`): l at most 3; l at
most 2 after AA to AL and NA to NZ, except AF#EMA and NF#EMA; and a 1x1 (K, N or W, the digit, one letter) never X. The special forms
of those series (W100AW) are as any other's. `allocated_pair` is the ITU's table: no Q; no pair of two digits; no 0
first, 1 only in 1A; a digit and a letter except 4N; two letters except YZ; a letter and a digit by the table (A2-A9, C2-C9, D2-D9, E2-E7,
H2-H4, H6-H9, J2-J8, L2-L9, P2-P9, S2, S3, S5-S9, T2-T8, V2-V8, Y2-Y9, Z2, Z3, Z8), with S0 and Z6, which amateurs use outside it. DE
as a prefix is refused: it is the word DE glued on. A *prefix-digit* form (`ParsedCall::prefix_digit`, since `call-form-2`): an
allocated pair of a letter and a digit outside the whole-letter series (C6, E7, J6, P3, D4, T8, V3, Z3, A6, S0), then 1 to 4 letters and
nothing else, the prefix's digit standing for the call's (C6AGU, E7DX, J6M; 3 to 6 characters); with 4 letters it is unusual too. A
digit-letter pair (3B, 9H) has no such form: its calls have a digit after it (3B8CF, 9H1A). Around a slash: `base/P`, /M, /MM, /AM, /QRP,
/QRPP, /A, a digit, or a prefix-like word (`is_prefix_like`: a whole-letter series' letter, or at most 4 characters opening with an
allocated pair); or `prefix/base`, the left side prefix-like. A prefix can itself be a base call (VP2V, VK9X, 3D2R). When both sides
can be the base (a heuristic, the review's ruling in `call-form-2`), in order: (a) in the stage (`CallSearch::add`), the side the
known-call list holds, when it holds exactly one (`ParsedCall::other_base` carries the other side); (b) the side that is not a
*location form* (`location_form`: exactly four characters, an allocated pair, a digit and one letter, outside the United States'
series: VP2V, VP2E, VK9X, 3D2R, CE0Y, PJ2T), when exactly one is; (c) the left. So VP2V/K1ABC and K1ABC/VP2V give K1ABC (one side only
can be the base), W1AW/VP2V, VP2V/W1AW and VK9X/W1AW W1AW, K1A/W1AW K1A and N4A/K4SV N4A (a 1x1 or a US call of four characters, KH6A,
is no location), and with K4SV alone listed, K4SV. Before `call-form-2` the left side was the base whenever it parsed, and VP2V/K1ABC
was refused. `training/kz4ap_proto/calls_score.py`'s `base_call` takes rules (b) and (c), with no list, and since the review of
`calls-list-1` the prefix-digit form (C6AGU, L3I) too; a call in a CSV it still does not take is scored as it stands and counted.

**Words of CW.** `is_cw_word`: any base of one or two letters before 5NN (R5NN, TU5NN, FN5NN, DJ5NN, W5NN; measured: UR5NN read
14 times on 2026-11-17 40 m). No fixed names: the 21 names of rigs, antennas and software with a call's form listed until the review
of `calls-form-3` (G5RV, K3S, K4D, N1MM, K1EL, K9AY, TH7DX, TH6DX, TH5DX, TH3JR, TH2MK, HF5B, HF6V, HF9V, HF2V, FT8DX, FT5DX, FT3DX,
W2DU, W8JK, W3DZZ; manta's practice, never counted on a corpus) were dropped by the owner's ruling (2026-11-22: "No on keeping the
list of calls for now"), so each is a call of its own shape under that shape's bar (N1MM a 1x2 call, K3S a 1x1, G5RV a 1x2); the
5NN form, which
takes in the exact list it replaces, {R, K, E, T, N, TU, UR, ES, EE, TT, ET, TE}5NN. Since `call-form-2` such a word is not refused:
`parse_call` marks it (`ParsedCall::cw_word`), every reading rule treats it as a call, and the stage holds it to its own bar unless
the list holds it (`cw_word_form`, report test below; from a list only before `calls-list-1`). A joined reading (rule 4 below) neither starts at one nor runs through one. `only_tiny_pieces`: every character in E T I S H A N M U 5:
read only as a whole word. `is_locator`: a word of six characters, two letters A to R, two digits, two letters A to X (a Maidenhead
locator, FN31PR), gives no reading at all, whole, glued, stripped or joined.

**BK run together.** BK is an abbreviation, never a prosign (the owner, 2026-11-21: "I don't really consider bk a prosign, it is an
abbreviation... Some folks send it all run together. Others send it as separate characters. I consider either acceptable"; and
2026-11-23: "According to regulatory standards such as the ITU, BK is a standardized abbreviation, not a prosign... I will always
write just BK"). The Morse table (`kz4ap::morse`) keeps its run-together code -...-.- as one symbol, so that the decoders read its
timing as one character (one leaf of the Morse tree, at the prior's floor as before), and writes that symbol "BK": every text (the
app's, the `--decoded` files, the bench's JSON and text) shows BK, as for BK sent as two letters. The scorers split text into
characters (`morse::symbols`), so BK counts two characters either way, and a reference BK against a decoded BK is no edit (since
`bk-text-1`; before it the decoder wrote <BK>, one symbol, which a reference BK charged two edits). `words_of` makes a symbol of
more than one character its own word, so the run-together BK is the word BK, read exactly as BK sent as two letters with spaces
around (`is_keyword`: no call is read from it, and a joined reading stops at it); being its own word, it is never glued to a call
(K1ABC beside it with no space gives the two words), while BK sent as two letters run onto a call (K1ABCBK) is the glued case,
split by `split_glued`. The symbol "<BK>" of an event log written before `bk-text-1` reads as BK too. BK has no role of its own
(`role_from`: neither a sender's sign-off as K is, nor a namer), so a call before it reads bare, after DE signed. *Measured:* since
`calls-list-1` (on the 2026-11-17, 2026-11-18 and 2017 replays) and again at `bk-text-1`, reading the run-together BK as the word BK
changed no call list. At `bk-text-1` against main dc45629, on the ten 2026-11-17 and 2026-11-18 recordings and the five 2017 and owner's files: every call list byte for byte main's, from the decode and from its log replayed without a list and with MASTER.SCP (45 of 45), and every logged decoder event main's with <BK> written BK (2 837 of them; only the logs' closing CPU-time line differs).

**Margin.** A reading's `margin_nats` is the least of `margin_of(p)` = max(0, ln(p / (1 − p))) over the symbols it came from, the word spaces
between joined words included; −1 (unknown) if any has p = 1, as every symbol of a decoder that keeps no margins (the segmental decoder's are
below 1 with their margins' variant: A.8e, "Margins"). The
margin is read once, when the word is read (`settle_s` after it), and a correction that changes only margins reads nothing again, so a
margin that falls later is not seen (W3OA: 484 of 12 639 falls from 8 nats or more to below 8 nats come more than 11 s after the symbol;
review 10). Nothing the stage decides reads it; the reading log (`kz4ap-calls --readings`) prints it.

**A neighbor's text.** Every symbol is read, `heard_from` or not (review 18). A rereading after a correction is triggered by a change of text only, not of `heard_from`.

**Readings of the word at i,** which are alternatives; the evidence decides.

1. *Whole:* the word parses, unless it ends in CQ with a call before that, or in DE with a call before that and another, different call
   as the next word.
2. *Glued,* when it does not: the call twice, with at most one character behind; a keyword in front (DE, CQ, TU, TEST, QRZ); DE inside,
   recursively on the right; a keyword behind (DE, 5NN, ENN, TEST, TU, CQ, QRZ, KN, BK). The pieces are the word's characters in order
   (at most one left behind), and each piece's reading takes the start of its first character and the end of its last
   (`glued_pieces_timed` 1; at 0 every piece has the word's times), so the call glued to itself is two occurrences, as with a space.
3. *Stripped:* one or two characters of E, T, I off the front, while what is left parses, and with `x_as_tu` 1 (the default since
   `call-arb-1`) an X there too: TU run onto the call, T (-) and U (..-) with the letter space between them lost being X (-..-), as a
   runner ends each QSO, TU and his call (XW3RJ gives W3RJ, EXW3RJ both XW3RJ and W3RJ); one of E, T, K off the back.
4. *Joined:* from a word of at most 4 characters, up to five following words of at most 4 characters, not a prosign, keyword (K and R
   excepted) or refused word, up to 9 characters: each concatenation that parses; with `join_longest` 1 (the default since
   `calls-trunc-1`, below) only the longest, but for one that a longer adds only K and R words to. K and R may start a join, not a whole reading.
   When the first word is itself a whole reading, every concatenation made from it *covers* it (`CallReading::covers`: K4VR T gives
   K4VRT covering K4VR), unless the words added are only K and R (sign-offs and rogers: W4PM K, N4A K K, W4PM R R). A shorter
   joined reading (K 4VR T) is covered by none. An occurrence keeps the first cover it is given, and a re-read text (`reread_corrected`)
   never clears it: a correction that took the joined reading back leaves the link, which only ever lowers a fragment's side of the
   comparison where the longer call also stands on points of its own (conservative; not seen to matter on the replays).
   With `joined_periodic` 1 (the default since `call-form-1`), a concatenation C of n characters is refused when the text T of its
   words and those after it (up to 3n characters, stopping at a prosign) has a period p < n over a run from its start of at least
   max(n, 2p) characters (T[k] = T[k − p] for p ≤ k < that length): periodic text, whose call forms are phases of the period (L 9 6LL
   9 6LL: L96LL, T periodic in 96LL; N 5 JJ N 5 JJ: N5JJN). A call sent twice has its own length as period and stays (N5JJ).
5. *Segmented* (`segment_joined`, 1 by default since `joined-words-1`; `segment_word`): with 1, a word of at least
   `segment_min_chars` (6) characters that is no call itself and that rule 2 cannot split; with 2 (a variant), every such word,
   before rule 2, which then reads it only if no call on it is believed; with 0, none. The word w (at most 64 characters) is cut into tokens by a Viterbi over its split points that maximizes
   the sum of the tokens' gains G, log probability ratios in nats against noise text, whose characters cost ν(c) = e(c) ln 2 + ln 4.09375
   each, e(c) the character's count of dots and dashes (p(c) ∝ 2^−e over the 36 letters and digits and the slash, whose sum is
   4.09375: E and T 2.10 nats, I A N M 2.80, a digit 4.87):
   - a keyword κ (`is_keyword`'s 39 words): G = Σ ν(c) − λ_κ, λ_κ = −ln of its share of decoded words (the table in `callsign.cpp`:
     CQ 3.9, TU 4.5, K 4.2, R 4.4, DE 5.1, DX 8.7, AR 7.8 nats), so CQ gains 4.5 nats, DE 0.5, K −0.7, DX −1.0;
   - a stray character: G = −`stray_nats` (2.30);
   - a new call C of m characters (`parse_call`, not tiny, not a shorter string twice or more, 3 to 12 characters):
     G = Σ ν(c) − m ln 36 + φ(m) + ln π(m) − `call_nats` (2.4), φ(m) = −ln of the share of random strings of m letters and digits that
     parse (`call_form_nats`: 2.29, 1.45, 1.54, 1.85, 2.40, 3.66 and 5.05 nats for m = 3 to 9, derived, remade for the grammar of
   `call-form-2`, which takes the prefix-digit forms and the words of CW; 10 to 12 reuse 9's, a heuristic; φ counts the forms reported
   from a list only too, a modeling choice that costs every regular call 0.72, 0.18, 0.14 and 0.13 nats at 3 to 6 characters against
   the table of `call-form-1`, with no effect on the three replay sets), π(m) the share of calls of m
     characters (`call_length_nats`: 0.63%, 20.0%, 41.1%, 37.3%, 0.65% for 3 to 7, 0.07% each for 8 to 12): K8DX gains −0.86 nats,
     NA9M −3.63;
   - the call in the cache again: G = Σ ν(c) − `repeat_nats` (1.61): K8DX 14.4 nats;
   - after a DE, a call gains `de_before_nats` (2.77) more; after a call, a DE gains `de_after_nats` (1.0), a K or KN `sign_off_nats`
     (1.5).

   The cache (a cache model, Kuhn and De Mori 1990, of one entry) holds the last call; a keyword keeps it, a stray empties it, so that
   copies apart in garbled text are no repeat. Only a string found twice without overlap has a cache state of its own: the states are
   (place, cache, last token DE, call or other). A call on the best path is *believed* when its evidence E, summed over its copies,
   reaches `believe_nats` (2.5): each copy after the first its gain, each DE before a copy 2.77, each DE after one 1.0, each K or KN
   after one 1.5 (`ambiguous_sign_off`, which gave no evidence to a K that would also make a longer call, was removed in
   `call-prune-2`), a copy right after a keyword other than DE with which it is a call nothing (TTW7QKW7Q: W7Q K W7Q, or W7Q KW7Q;
   `ambiguous_repeat` 0, since `call-form-1`), and
   the path's whole gain reaches `word_min_nats` (0: the word at least as likely the protocol's text as noise). A first copy's gain is
   no evidence, since noise text holds many call forms. So a repeat is always enough, a DE before is, a DE after only with a K. Each copy of a believed call is a *glued* reading (1 point) with its own characters' times, as in rule 2, and
   the role (below) of the nearest path tokens outside it and its other copies, stray E, T, I skipped, and the words around at the
   word's ends. Examples (`JoinedWords` tests): DEK8DXK8DXK8DXK is DE K8DX K8DX K8DX K, E = 2.77 + 2 × 14.4 = 31.6 nats (K8DXK is
   a call); CQCQPOTADENA9M is CQ CQ POTA DE NA9M, E = 2.77; N5JJDEWA0QZK is N5JJ DE WA0QZ K, N5JJ 1.0 (not believed), WA0QZ 2.77;
   CQCQDXCQDXCQDXDEK8DXK8DK reads K8DX once (the last copy, K8DK, is a new call of no evidence).
   With `segment_alternatives` 1 (the default since `joined-words-1`; 0 reads the segmentation's choice alone, glued), a believed copy whose last E, I or K the
   segmentation cannot place gives both readings, each *stripped* (0.5 point), for the stage's repeats and arbitration to choose
   between: a call ending in E, I or K that is a call without it (73DEWN4ATI: WN4AT and WN4ATI), and a call followed by a stray
   beginning with E or I, or by the keyword K, that is a call with it (K5NUDEAK4JK73: AK4JK and AK4J). The segmentation's own choice
   is emitted last, so that on a tie the stage's rule for near calls that begin within 1 s (the later made wins) leans to it. Each
   reading takes its own characters' times.

**Role,** from the nearest words outside the call and its repeats, skipping E, T, I, EE, TT, IE, EI, ET, TE: next word DE, *named*; previous word DE, *signed*; next word
in {5NN, ENN, 599, UR, NR, RST, GM, GA, GE, GN, FB, TNX, TKS, R, SRI, AGN}, *named*; previous in {CQ, TEST, QRZ, CQCQ, TESTTEST, POTA, SOTA,
DX, UP} or next in {K, KN, AR, SK, TEST, QRZ, CQ, UP, <KN>, <AR>, <SK>, <KA>}, *signed*; with `cq_event_signed` 1 (the default since
the review of `calls-list-1`; `ReadOptions::cq_event`), a call whose role is still unknown and whose previous word is a contest or
event word (`is_cq_event_word`: CWT, SST, MST, NS, NAQP, SS, FD, NA, QRP, FOC, SKCC, BUG, ARRL, WAE, WWFF, IOTA, BOTA, LOTA, SEQP,
SPRINT, exact) with CQ before that, *signed* (CQ CWT K5NN, CQ SST W1AW; not two words back, CQ CWT JOHN K1ABC; and only when the
word before the call lies outside it, not for the second piece of a glued word); else unknown (*bare*). A station running the CWT
sends CQ CWT and its call, so before this rule it never signed (8T2BH, review of `call-short-1`).

**Reading.** On each whole second of stream (a whole number of seconds, so that how often the clock is given does not change what is read), the words ended
by that second less `settle_s`; all of a track's words when it ends. A correction that changes a symbol behind what has been read (`reread_corrected`; an unchanged tail of a correction does not count) sends the reader back to the start of
the word it falls in, so the new text is read when settled. Nothing already read is taken back: a stream that takes over can be worse there than the one it replaces (at settle_s 1e6 s, reading only final text, real 40 m loses E51MWA). Text is kept back to `history_s`, and eight words at least.

**Evidence.** A reading overlapping an occurrence of the same call in time within `same_place_hz` betters it (points, role) and is not
counted again, so text read twice adds nothing. *Local* points at f: the sum over occurrences within `same_place_hz` of f and within `window_s` of now; a whole or glued reading 1, a joined one `joined_points`, a stripped one `stripped_points`. Framed: any of them had a
role (a call sent twice is not framed by that: `doubled_is_framed` was removed in `call-prune-2`). *Pooled* points (`pool_places` 1, the default): over every occurrence o within
`window_s`, leaving out o when the call is held at o's frequency (the arbitration below, with supports taken within `variant_hz` of o), and
counting each chain of occurrences connected by overlaps in time once, at the largest of their points, wherever they lie (a sweep in order of start, so the result does not depend on the order of the tracks); framed, named and sure as
any counted o. A candidate's first time is its earliest reading, which a correction can move back.

**Report test** (a named word no exception: CW Skimmer's practice, provenance below), on the pooled points when `pool_places` is 1 (the default: the same test then reports and, with `final_reports` 0, withdraws, so a row does not come and go; review 15), else on the local points; in order. First, since `call-short-1`, an unlisted call of three characters (`is_short_call`: a letter, a digit, a letter, the 1x1 form of any series: N4A, W6S, G2M) needs at least `short_points` (3) on the points tested, or `short_points_signed` (2) when an occurrence counted holds a reading with the role *signed* (`Occurrence::sender`; `Support::sender`), whatever it would pass on below (a tiny call, a named word); 0 leaves the bar to the rules below. And with `cut_number_form` 2 (the default) an unlisted call of a cut number's shape (`is_cut_number_form`: a digit 2 to 9, then A, N or T, then the call's digit, the pair not 9A, 7N or 8N: 2T7A, 3N4D, 5A3BOB, 4A7A) needs in the same way at least `cut_number_points` (5), or `cut_number_points_signed` (2) with such a signed occurrence; with 1 its readings off the list are dropped before they reach a candidate; with 0 it is any call. And since `calls-list-1`, four forms each with its own setting, the owner's ruling (2026-11-21) that without the list no real form is excluded outright: a special form, two or more digits after the prefix (`ParsedCall::special`: W100AW, TM100TF; `special_form`), an unusual one, four letters after one digit (`unusual`: VK3FABC; `unusual_form`), a prefix-digit one, a letter-digit prefix whose digit is the call's (`prefix_digit`: C6AGU, E7DX, D4C; `prefix_digit_form`), and a word of CW (`cw_word`, `is_cw_word`: one or two letters before 5NN, R5NN, DJ5NN; `cw_word_form`). With the setting at 2 (the default) an unlisted call of the form needs at least its `*_points` (4 each: `special_points`, `unusual_points`, `prefix_digit_points`, `cw_word_points`), or its `*_points_signed` (3 each) with a signed occurrence counted, as the 1x1's bar works; with 1, the rule before `calls-list-1`, its readings off the list are dropped before they reach a candidate; with 0 it is any call. Three rules go with the bar, all for these four forms unlisted at 2 only. (a) `form_whole_words` 1: only whole and glued readings reach a candidate; a joined or stripped one is dropped in `add`, as a tiny call's are (0: every reading). (b) `keyword_report_signed` 1: a word of CW that is a keyword run onto 5NN (`is_keyword_report`: the one or two letters before 5NN one of `is_keyword`'s words) is not reported without a counted signed occurrence, however many points it has (0: the bar alone). Its exact reach, 24 strings: K5NN, R5NN, CQ5NN, DE5NN, TU5NN, KN5NN, BK5NN, SK5NN, AR5NN, NR5NN, UR5NN, UP5NN, DX5NN, GM5NN, GA5NN, GE5NN, GN5NN, OM5NN, ES5NN, FB5NN, HW5NN, NA5NN, SS5NN, FD5NN. Nearly all are calls' forms of allocated series, and some are issued: K5NN (active in the FCC's file), NA5NN and NR5NN (in MASTER.SCP); KN5NN has a US form too; and the forms of Scotland (GM5NN), Slovakia (OM5NN), Estonia (ES5NN), Ukraine (UR5NN), Sweden (SK5NN), Germany (DE5NN), Pakistan (AR5NN), Kazakhstan (UP5NN), the Philippines (DX5NN), France (FB5NN, FD5NN, HW5NN), China (BK5NN), Portugal (CQ5NN) and Russia (R5NN). Unlisted, each needs a signed reading; one running a contest signs by CQ and the event word (`cq_event_signed`, Role above). (c) `form_rival_reported` 1, in the arbitration below. A call of two such forms needs the highest of its bars (`max`), the 1x1's and the cut number's among them. A listed call of any of these forms needs only what any listed call needs; with a list loaded, a call it does not hold still needs its bar (the review's ruling: MASTER.SCP is one-sided evidence, and CW Skimmer does the same). The first digit is 2 to 9 by derivation: a member's number sent in cut digits has its 1 and 0 sent as A and T too, so it never starts with either digit. *Counted*: the pooled test counts an occurrence, and its role, only inside the window (`window_s`) and where no variant holds the call (`held_at`), so a signed reading at a place where a variant holds the call does not lower the bar; the List's *Signed* (`CallRow::framed`) counts every reading, held or not, and is another thing. A tiny call: `tiny_points`. Any occurrence that is a whole or glued word with the role *named*: `points_named` (S, 3 by default, so no exception; 1 a variant), listed or not. On a list: `points_known` if framed, else `points_known_bare`. Off it: `points_framed` if framed, else `points_bare`.

**The forms' evidence** (`calls-form-3`; the owner, 2026-11-22: "I don't see why unusual calls such as N1MM should necessarily need to have the same evidence as very short calls such as N4K, they are special in different ways", and his ruling on it: evidence adjusts a form's bar, and no reading of a real call's shape is excluded outright). Each rule is for an unlisted call of its form at the form's setting 2, and each has its own setting, at 0 the rule before (every occurrence at its points, against the bars above; both at 0 give `main`'s lists byte for byte on the 2026-11-17 and 2017 replays, without and with MASTER.SCP, and on the 46 generated logs without it, but for the one 2026-11-17 recording where the words of CW's fixed names, dropped by the owner's ruling, change a call: K3S on 20 m at 19:00Z). (a) *Truncation* (`truncation_evidence` 1), for a 1x1 and a prefix-digit call, whose typical false reading is a fragment of a longer call (DL3I read L3I, N3QE read N3Q): an occurrence o is *contained* when some reported call whose base holds the call's base as a substring (L3I in DL3I, N4K in KN4KX), and is longer, has an occurrence x of its own (`Occurrence::own`: some reading of it not named by another, since a runner names each caller on his own carrier) with |f_x − f_o| ≤ `truncation_hz` (10 Hz) and start_x − `truncation_s` < end_o, start_o < end_x + `truncation_s` (120 s). The bars of the two forms (`short_points`, `prefix_digit_points` and their signed values) are then tested on Σ w_o p_o over the counted occurrences, transmissions grouped as for the pooled points, with w_o = `contained_weight` (0.5) for a contained occurrence and 1 for any other; and a contained occurrence's signed reading does not lower the bar (`Support::clean_sender`). So a fragment read often enough on its longer call's carrier is still reported, and a real call of the form elsewhere, or on a caller's carrier more than 10 Hz away, counts in full. Two judgments follow a reading (`after_reading`): when a reported call's reading (or, when the call was reported by it, any of its occurrences) has an occurrence of its own within `truncation_hz` and `truncation_s` of a reported 1x1 or prefix-digit call it contains, that call is withdrawn only if it fails its pooled test with the containment and passes it without (`withdraw_fragments`), so a fragment that fails for another reason is left to the arbitration; and when a call is withdrawn, the unreported calls of these forms inside it that it contained are judged again at the present (`recheck_fragments`), so a fragment weighed down by a container that later leaves is reported if it passes. A call reported on a counted signed occurrence that no reported longer call contained (`Candidate::reported_signed`, from `Support::clean_sender` at the report) is not weighed by containment while it stays reported (`containers` gives none), so containment alone never withdraws it; a rival at its place still can, by the arbitration, and once withdrawn it is weighed again toward its next report (the re-review of `calls-form-3`: a special-event 1x1 running a pileup of callers whose calls contain it, N4A and KN4ABC 5 Hz off at zero beat). Only a reported call contains: on the replays a real 1x1 (W7E, W6S, N7S on the 2017 recordings) is read beside dozens of junk extensions of itself (W7EE, EW7E, W7EA), so containment by any reading would weigh down every real 1x1. (b) *Join form*: none. Four letters after the digit keep the bar of calls-list-1; `calls-form-3` measured a rule (a reading ending in K, R, E, I or T whose gap before that letter was over 1.6 times its other letter gaps weighed half) and dropped it: it changed no call on any replay or generated set (provenance). (c) *Words of CW:* every occurrence counts, against `cw_word_points` and `cw_word_points_signed`; the frame rule that also passed the bar on occurrences in a QSO's frame from two overs (`cw_word_evidence`) was removed in `call-prune-2`. (d) The special form is unchanged: repeats remain its evidence. The reading log (`kz4ap-calls --readings`) still prints each reading's frame (`CallReading::qso_frame`: past its repeats and stray E, T, I, DE right before or after it, or the same word right before or after it), which nothing the stage decides reads.

**Arbitration.** Against every other candidate with a reading within `variant_hz` of this one and whose occurrences span to within `variant_s` of the judgment time on either side (now, or a loser's last reading, below), by base-call edit distance d,
the limit being 2 for a shorter call of 4 characters or more, else 1, and 2 also for a *short pair* (`short_variant_ratio` not 0): one of the two has one letter after its last digit and both have the same characters up to their last digit (K1T and K1BX); a call that is the start of the other, or starts with it, counts as d = 1 at any distance (`prefix_held`). A rival beats a call if both are on or off the list and its points
exceed its need (1 at d = 1; at d = 2 `short_variant_ratio` for a short pair, else `far_variant_ratio`) times the call's, or at d = 1 tie: with an earlier first reading, unless the two first readings are within 1 s (one word, heuristic), when the one seen later wins, being what a correction made of the word; before the points, a call adding a tail to it holds an unlisted call on its carrier by the extension rule (`extension_ratio`, below), and a call holding its elements by the element rule (`element_ratio`, below; for a pair that is also a variant at no less than the variant's need: K1T beside K1BX at `short_variant_ratio`, 2); a listed rival beats
an unlisted call at a third of its points; an unlisted rival a listed call at three times. With `form_rival_reported` 1 (the default since the review of `calls-list-1`), an unlisted call of one of the four forms with their own bar (report test, at 2) that is not reported holds no rival back (`holds_nothing`: it is skipped as a rival); once reported, that is once it has passed its own bar, it holds and defends at its full points as any call. Its defense is never weighed down, so a weaker rival cannot keep its readings out of its own pooled support before it reaches its bar. (The first form, a weight `points_bare` / b on both sides, b its bar, lost the owner's own case: N1MM read 10 times was held by N1M read 3 times, which was reported; the review's probes are now tests.) A stripped reading with an X taken off the front counts at a listed call's weight like any other (`flat_stripped`, which counted it once, was removed in `call-prune-2`). *Covers* (`joined_covers`), for a pair one
of which starts the other: an occurrence of the shorter (the fragment F) and an occurrence of the longer L that covers F, overlapping
in time within `same_place_hz` and both within `variant_hz` and `window_s`, are one transmission read two ways. With 3, the default
since `call-arb-1`, F's points in such transmissions are left out of F's side of the comparison when L's points there less its
covering occurrences' points reach `covers_own_points` (1.5: more than one reading, two joined at least; heuristic), so the
transmission counts for L alone; else nothing changes. With 1 they are left out
always; with 2 both sides lose theirs, unless both are then at 0, when neither does; with 0 both count, F at 1 and L at
`joined_points`. The report test is unchanged, but the pooled points change with the comparison: `pooled_support` leaves out the
places where `held_at` holds the call, so a fragment held there under the covers loses those occurrences from its pooled points. A held call is not reported. Pooled (the default): a reported call held here, or beaten here by a call being reported, leaves when its pooled points no longer pass, judged at the earlier of now and its own last reading: its occurrences within `window_s` before it, against rivals' occurrences within `window_s` of it on either side (so a rival's later readings count up to `window_s` after it). At the stream's present the two-sided window is the one-sided one: occurrences ahead of a reading's end lie within `history_s` (200 s, re-read corrections) or a second (other tracks), inside `window_s`. Unreported candidates are pruned `window_s` + `variant_s` (3 600 s) after their last reading, the longest a rival can count for a judgment (derived). Heuristic, motivated by the evidence rule (a reported call stood on readings that have since aged out of the window, and a rival heard over `window_s` after them is not evidence against them); chosen by measurement. Judged at the present, the 2026-11-17 80 m recording's WK0B (five signed readings to 1 045 s) was taken off at 2 647 s by W5FB's three at its place (stage-aging, 2026-11-18: on the seven 2026-11-17 recordings one confirmed call more, no other change). With `pool_places` 0: if it was reported, it leaves (any local defeat; `withdraw_own_place`, which kept a call that passed elsewhere, was removed in `call-prune-2`). A reported call withdraws the reported calls it beats by the same test. With `final_reports` 1, the default, none of this takes a call off the list: below.

**Final reports and holds** (`final-reports-1`; the owner's ruling of 2026-12-03, "How will you ever retract a call that has already been reported out on the telnet server?": a report is final). With `final_reports` 1 a reported call is never taken off the list. A rival that later holds it at its place or beats it at the rival's, and a longer call reported later that contains it (`truncation_evidence`), leave it reported; the withdrawal log (`set_withdrawal_log`, `kz4ap-calls --why`) still records when and why it would have left (`Withdrawal::kept`). Such a call is marked *lost* (`CallSearch::lose`): it no longer weighs its fragments down as a reported container, and they are judged again, as after a withdrawal, until it stands again. Since nothing shown can be taken back, a call that might later be withdrawn is *held* first (`pending_`; `set_hold_log`, `kz4ap-calls --holds`): a call passing its report test is held for a time h, and reported only if, when the hold ends, it passes again as the withdrawal tests judge it (not held by a near variant at the place it passed at, and standing on its support where nothing holds it, containment weighed); one that fails then is not reported, and is held anew when it next passes. h is in seconds of the readings' time (`settle_s` behind the stream), so every track's words that end within the hold have been read when it ends. h is the larger of the *copies hold* and the largest of the relation holds the call has when it passes, with a candidate that has points near it (`hold_for`):
- *Copies hold:* h = max(`hold_free_s`, `hold_copies` × d), d the length of the call's latest reading (s), for a call with fewer than `hold_copies_below` points at its place (`same_place_hz`) when it passes, one that passed on support from other places; `hold_copies` 2, `hold_copies_below` S (the report bar, set with it by the strictness; 3 by default), `hold_free_s` 0. The hold waits for the call's next copy (a call is sent twice in a row, and a misread copy is often followed by a clean one: CC3M then KC3M). The latest reading's length is taken also for a fragment judged again with no reading of its own.
- *Carrier holds:* h = `hold_extension_s` or `hold_element_s` (20 s each) when a longer call on the call's carrier (`truncation_hz`, 10 Hz) would take it off by the extension rule or the element rule were that call read `hold_reach` (1) point more at the place, by the rule's own test exactly: the carrier points against the call's own points at the rule's ratio (for a pair that is also a variant, max(need, `element_ratio`), as `held_at`).
- *Off by default* (each 0): a hold by one character edit (`hold_variant_s`), by containment (`hold_fragment_s`), a carrier hold set by a longer call's points alone (`hold_carrier_points`), a rival counted only above a share of the call's own points (`hold_rival_share`).
A call reported when its hold ends does what one reported at a reading does: the reported rivals it beats are marked lost, `after_reading` runs (its contained fragments weighed, those of lost calls judged again), and without pooling it is judged by passes on its place's support. `final_reports` 0 is the rule before: nothing held, and a reported call that loses leaves.

**Strictness** (`strictness-1`; the owner's ruling of 2026-12-04 that D1a parity is judged at matched strictness and that strictness is an app setting, its default his choice). One number S in points, the report bar an unlisted call must reach as repeats heard (a whole word 1, stripped 0.5, joined 0.75), from 1.5 to 5 in steps of 0.5 (`kStrictnessMin`, `kStrictnessMax`, `kStrictnessStep`), default 3 (`kStrictnessDefault`; the owner's choice of 2026-12-05 from checkpoint 6's curve, `docs/plans/2026-12-04-checkpoint-6-results.md`; 2, a placeholder, before). The general bars below default to it, so S = 3 leaves a default configuration as it is, and `kz4ap-calls` without `--strictness` gives what `--strictness 3` gives. `apply_strictness`(config, S) sets `points_framed`, `points_bare`, `points_named`, `tiny_points` and `hold_copies_below` to S. Every other setting stays: the forms' bars (`short_points`, `unusual_points` and the like) apply on top of it, so at S at or above theirs they no longer bind (every unlisted bar is at least S: at the default, 3, a signed 1x1 or cut number, whose own signed bar is 2, needs 3 points, and a signed form of the four 3); a listed call's bars (`points_known`, `points_known_bare`, `tiny_points_known`) stay, except that none is left above S (`points_known_bare` and `tiny_points_known` become min(2, S), which binds below 2), so that a listed call never needs more than an unlisted one. `sanitized_strictness` clamps a value to the range and rounds it to the nearest step (one not finite gives the default, 3); `kz4ap-calls --strictness` and the app's scripted `strictness=` step refuse a value off the steps; `strictness_of` reads `points_framed`. In the app (the Strictness box, `--strictness`, kept between runs; choosing the default saves nothing, so a settings file that holds none follows the default: one written while the default was 2 never holds 2 and now reads 3, and a 2 a file holds was chosen and stays) a new strictness applies from then on (`CallSearch::set_strictness`): each call is tested against the new bars at its next test, a call held at its hold's end; what has been reported stays.

**Busts over the band** (`false-calls-1`; a variant, off: `band_variant_ratio` 0). With a ratio r > 0, an unlisted call C one character edit from a call V that is also one Morse element or letter gap from it (edit distance 1 over `element_string`: W1WEF read M1WEF), or that V starts or is started by (N6CHU read N6CH), is held at every place when V's points over the band in [t − `window_s`, t] reach r times C's there and at least `band_variant_min_points` (4), and V is read at `band_variant_places` (8) or more places (`same_place_hz`-wide buckets of its occurrences' frequencies), V judged at its own last reading; with `band_coincide_share` > 0 only where that share of C's occurrences have one of V within `band_coincide_hz` (300 Hz) and `band_coincide_s` (120 s). The noisy-channel reading: a station searching and pouncing is read at each runner's frequency, so its busts lie anywhere in the band, e n_V of them for n_V readings and a chance e that a reading of V reads C, beyond the 150 Hz the variant rules reach.

**Which text, and reported calls shown as words** (`word-gap-2`). The stage reads the decoder's list as the search spaced it (`DecodedTextEvent::search_chars`, `search_corrections`), not the shown list with the word-space reader's spaces (A.8e), so the call lists are as without the reader; an event that changed only the shown spaces is no news to it. Each accepted reading's span is kept (`CallSearch::reported_spans`: the track, the reading's start and end times, the call as read), and the stage gives the tracks whose reported calls' spans changed (`take_span_changes`; a full reconciliation only when the list changes), letting an ended track's spans go after `window_s` + `variant_s` and a live track's after `kSpanHorizonS` (1 800 s). `callsign::call_word_edits` makes each span read as its call, one word, in the text shown (the skimmer's track list, earlier text included; `--decoded`'s whole rows; `kz4ap-calls --shown`): the spaces inside it joined, a space put at both its edges (a glued stray letter split off, a stripped front split off), the span's letters found by bisection on symbol times with later occurrences tried on symbol boundaries; a span whose symbols no longer hold the call is skipped, and no span may put a space inside another reported call's letters (TK9CW and K9CW read from the same letters). The list applies a row's spans over its shown tail, per revision; a span reaching more than 64 symbols before that tail is not applied to it.

**Short busts** (`short-busts-1`). Three rules for an unlisted call, each with its own setting; at 0 each is the rule before ((c), an established rival, a variant, was removed in `call-prune-1`).

(a) *Pooling only for calls chance text makes rarely* (`pool_min_nats`). A call's *noise cost* is `noise_text_nats`(b) = Σ ν(c) over its base's characters, ν(c) = e(c) ln 2 + ln 4.09375 nats, e(c) the character's count of dots and dashes (`noise_char_nats`, the segmentation's model of noise text): E5E 9.08 nats, W8T 10.47, K1A 11.16, KR8L 16.04. `pools`(c) is true for a listed call, and for an unlisted one when its noise cost is at least `pool_min_nats`. Such a call is judged as before, on its pooled points. Any other is judged *at one place at a time* (`stands`): its occurrences within `window_s`, each tested once for whether a variant holds the call there (`held_at`), then for each place f an unheld occurrence gives (one within 1 Hz of a place already tried is not tried again: a track's occurrences share its frequency), the pooled points of the unheld occurrences within `same_place_hz` of f, 300 Hz either side, so a place can gather readings up to 600 Hz apart (W8T read once each at 1 000, 1 300 and 1 600 Hz passes at the 1 300 Hz place; at 1 000, 1 301 and 1 602 Hz it does not: the review's probe), wider than the arbitration's `variant_hz` (150 Hz) and than one decoder's signal (transmissions grouped as for the pooled points, each form's counted points and signed occurrence among them); the call passes when it passes at some such place, and that support is the one the report test, the withdrawal (`leaves`), the fragments' withdrawal (`withdraw_fragments`) and `reported_signed` use. A listed call always pools. At `pool_places` 0 nothing pools, as before.

(b) *A dit run* (`dit_run_form`). `is_dit_run`(b): every character of the base is E, I, S, H or 5, letters of dits only (E5E, E5I, EE5E, S55S). At 2 an unlisted such call needs `dit_run_points` (4), or `dit_run_points_signed` (3) with a counted signed occurrence, as the forms with their own bar do (report test), and it never pools (a); at 1 it is reported from a known-call list only, as the other forms' 1 (`listed_only`); at 0 it is any call of tiny pieces; as a form with its own bar it holds no rival back until reported (`holds_nothing`, `form_rival_reported`). It is also a call of tiny pieces (`only_tiny_pieces`), read only as a whole word, and a 1x1 or prefix-digit call of this shape needs that bar too (the highest bar).


(d) *Truncation for every form* (`truncation_all`). With `truncation_evidence` 1, `containers` gives, for an unlisted call that is neither a 1x1 nor a prefix-digit call, the reported longer calls that start or end with its base (WB4HR in WB4HRL, K0FUX in IK0FUX; for those two forms, any longer call containing it, as before), and the general bars of the report test (`points_framed`, `points_bare`, `points_named`, `tiny_points`) are tested on the points truncation weighs (`Support::truncation_points`: a contained occurrence at `contained_weight`), as the 1x1's and the prefix-digit form's bars already were. The bars of the cut-number, unusual, CW-word, special and dit-run forms are not: they count every occurrence in full, and a contained signed occurrence lowers them (limitations below). The withdrawal of fragments and their rechecking (`withdraw_fragments`, `recheck_fragments`) reach these calls too.

**Short busts, continued** (`short-busts-2`). An index that changes no rule; the three variants beside it, (e) a cheap call's bare bar, (f) repeats within a span and (g) an unproven track's readings, all off by default, were removed in `call-prune-1`.




*Near variants by index* (`short-busts-2`; no rule changed). `held_at` takes its rivals from `near_candidates`, not from a scan of every candidate: an index (`near_index_`) from each base with up to two of its characters deleted (`deletion_keys`, the base itself among them) to the bases that give it, since two strings within two edits share such a key (symmetric deletion: a substitution deletes the same position from both, an insertion deletes from the longer; derived), and an ordered set of the bases (`bases_`) for the calls that start the call or start with it, at any length (`prefix_held`). Every rival the scan reached, within the distance limit (at most 2) or by prefix, is among them, and the comparison that follows is the scan's. The rivals are taken in the order of their first readings (`Candidate::made`), not in the hash table's order, so the order in which a call withdraws the calls it beats no longer depends on the library (`Order and clock`, below); and the span of a rival's readings (`variant_s`) is tested after its distance, which rules out nearly every candidate first. A pruned candidate leaves the index (`prune`). *Measured, not guaranteed:* `main` iterated an `unordered_map`, whose order depends on the library and on the map's history of inserts and erases, and the order of `beaten` feeds the withdrawal loop in `evaluate`, where withdrawing one call can change the next one's `stands` (`holds_nothing`, `established`); so the output can differ from `main` when one call beats two reported near calls, one of a form with its own bar. On the 23 real recordings' logs (04e058e), the 46 generated sets' and checkpoint 5's 25 logs (94 in all) every call list is byte for byte `main`'s, and the review's mutant with the rival order reversed gives the same lists on all 94: on these data the order matters nowhere.

**Prefix busts, a merged `$` and answerers' flags (`calls-trunc-1`).** Four settings, from the diagnosis of the owner's blind ear copy of clip set A (2026-11-28: of our 50 CQ-flagged calls the RBN did not confirm, 12 were busts that are a prefix of the real call and 9 real stations answering a CQ, flagged as calling it). Each at 0 is the rule before; all four are on by default (measured: Provenance). Three variants beside them (a prefix tie to the longer call, joins read again, a row's flags from its window) were removed in `call-prune-1`.
- *Only the longest join* (`join_longest` 1, the default; `ReadOptions::join_longest`, `read_calls`'s own default 0). Among the joined readings from one first word (rule 4), a shorter one is dropped when a longer one adds a word other than K or R: K B 8 B G U gives KB8BGU, not KB8B or KB8BG; W 4 PM K gives W4PM and W4PMK, a sign-off being no letter of the call (rule 4's covers make the same exception). Maximal munch, the standard rule of tokenizers, with the stage's sign-off exception; a whole-word reading of the first word is not a join and stays.
- *A call extending its prefix* (`extension_ratio` 1, the default). In `held_at`, before the listed weights and the points: a call L that starts with the call F and adds a *tail* (`adds_tail`: characters that are neither only K and R, a sign-off or a roger, nor a tiny word, E, T, I, EE, TT, IE, EI, ET, TE, the strays a decoder scatters, which the stage skips wherever it frames a call; a tiny word read inside the call's word counts since `cq-false-1`, `extension_tiny_tail`, below) holds an unlisted F at a place f when L's points at f (its occurrences within `truncation_hz`, 10 Hz, the containment's carrier, and within `window_s` of now, leaving out those holding a joined reading that covers F as a whole word, S55S OK read S55SOK, which joined_covers already weighs) reach `covers_own_points` (1.5: two joined readings) and at least `extension_ratio` × F's *own* points: F's points within `window_s` over the band, leaving out its occurrences that overlap in time one of those occurrences of L within `truncation_hz` (one transmission read both ways counts for L). Then F does not beat L there, by points or otherwise. *The ratio, derived under a stated symmetry:* let each transmission of station L lose its tail with chance q (a fade, a word space inside the call, a reading made before the last letter is decoded) and each transmission of station F gain letters that make L with chance s. A transmission read as L (a joined one reads F too: every concatenation that parses is emitted) has likelihood ratio (1 − q)/s for L against F, one read as F alone q/(1 − s); over a readings of L and b of F alone the ratio is ((1 − q)/s)^a (q/(1 − s))^b, which at q = s < 1/2 is ((1 − q)/q)^(a − b): above 1 exactly when a > b, 1 at a = b (the tie given to L, a choice). Points stand in for the counts (a joined reading 0.75, a whole one 1). q and s are not measured, so the ratio 1 is the symmetric choice, not an estimate. L's points only on F's carrier and F's over the band, so that a call reported on its own carrier is not held where another station names it with a longer reading (the generated QSOs' runner sending N6RF D E, DE split: N6RFD) and a longer call never read on F's carrier holds nothing there.
- *A merged `$`* (`merged_split` 1, the default). `$` (...-..-) is V (...-) and U (..-) with the letter space between them read as an element space (9 + 1 + 7 = 17 dits), as an X is T and U (`x_as_tu`). `read_merged` reads the words just read again with each `$` among them (and one right after the last word), split into V and U, each letter at its share of the `$`'s time (V the first 9/17, U the last 7/17); the readings that hold a split letter are added as *stripped* (`stripped_points`, 0.5: a repair, as an X stripped off the front), with their own role, flags and margins. With 2 (a variant) also as S and X (... -..-, 5 + 1 + 11), the code's other split into two letters. KC1Y$ (A030) reads KC1Y (1 point, the `$` ending the word, as before) and KC1YVU (0.5); with the extension rule KC1YVU takes the transmissions once it has 1.5 points. The `$` only: a heuristic, the one merged symbol the diagnosis found in a call; the other punctuation is decoded as often (on the 23 recordings' logs, symbols in text events, corrections included: ? 15 857, comma 12 079, . 9 511, $ 5 159, against 6.44 million letters, digits and slashes), and some of it is QSO text (QRZ?, NAME?).
- *A CQ after another call* (`cq_after_call` 1, the default; `ReadOptions::cq_after_call`, `read_calls`'s own default 0). In `cq_sender`, a word with a call's form right before the frame's CQ or TEST (p₂ for rule (a), p₃ for (b) and for (c)'s DE after CQ or TEST, p₄ for (c)'s CQ, a word and DE) ends that call's over: the call after the keyword answers it and is not flagged (K0AD TEST W8TDA, TU W6S TEST NG2H, CQ CWT W8CAR CQ K1RIF). A word of CW (`cw_word`, `is_keyword_report`: R5NN, TU5NN, EE5NN, a report run onto a word) is no station's call there (the review's fix; no list changed on the 96 replays). The call itself there, a word containing its base or contained in it (W1AW TEST W1AW, EW1AW TEST W1AW), or one edit from it (`edit_distance` ≤ 1, the arbitration's near variant: the CWT's R N3SD TEST N3AD, TU UE3KIU CQ CWT VE3KIU) is its own CQ. A heuristic: a runner ends each QSO with his call and TEST or CQ, and the caller who answers follows on his carrier.

**Busts at the level of Morse elements (`calls-elem-1`).** One setting, from the diagnosis of set A's 13 other busts (`build/earcalls-1/diag-other/report.md`, git-ignored): in 9 of the 11 true busts elements were lost in a fade at one letter (W5WMQ sent `DE W5E TMQ`, the W's dashes lost and the gap stretched to a word space; E70T read E B0T, the 7's first dash lost), 2 to 3 character edits from the real call, beyond the arbitration's limit, and no run of its characters. At 0 it is the rule before; it is on by default (measured: Provenance). The variants beside it (one element added, single readings not pooled, and the review's bounds on a cut) were removed in `call-prune-1`.
- *Element runs* (`element_ratio` 1, the default). `element_string`(b): each character's code (`morse::encode`), `|` between letters: W5E `.--|.....|.`. `element_cut`(S, L): `element_string`(S) is a substring of `element_string`(L), shorter, and S is not a substring of L as characters (W5E in W5WMQ, N7V in KC7V, B0T in E70T, EA3U in EA3FZT; not K1ABC in EK1ABC, nor WB0OD in WB0ODW): the run starts or ends inside one of L's letters. A run of characters is left to the character rules (the extension rule, truncation, the prefix variants), whose guards against joins it needs; a join concatenates whole words, so every reading it gives holds whole letters, and no reading of L that `element_cut` relates to S can be a join of S's word (derived). In `held_at`, `near_candidates` also takes the calls with an occurrence in the carrier buckets (`carrier_index_`, buckets `truncation_hz` wide, the place's and the two beside it), and a pair related by `element_cut` either way is compared even when it is no variant (edit distance over the limit, no prefix); such a pair is judged by this rule alone. L holds S at f, after the extension rule and before the listed weights and the points, when S is unlisted and L's points within `truncation_hz` of f and `window_s` of now reach `covers_own_points` (1.5) and at least r × S's points within `window_s` over the band, leaving out S's occurrences that overlap in time one of those readings of L within `truncation_hz` (one transmission read both ways counts for L) (`carrier_points`, the extension rule's sides without its covers); then S does not beat L there. The ratio r is `element_ratio`, or, for a pair that is also a variant (edit distance within the limit, or a prefix), the larger of it and the variant's need (1 at d = 1; `short_variant_ratio` for a short pair, `far_variant_ratio` else at d = 2), so the element rule never lowers a measured variant ratio (the review of `calls-elem-1`: before the fix K1T beside K1BX was held at 1:1 in place of the short pair's 2); the comparison is ≥ where the variant's is >. *The relation, from the standard form, measured:* the standard repair of a misread string is a noisy channel P(S read | L sent) scored by an edit distance with asymmetric costs (deletions cheaper than insertions; Kernighan, Church and Gale 1990, Brill and Moore 2000, who estimate the costs from pairs of errors), and a reading inside a longer string is its fitting alignment, the end deletions free. Here the alphabet is the elements and the letter gap, and each kind of single internal edit was weighed by its likelihood ratio against chance on set A's readings (decoder 04e058e, the 25 recordings, no RBN judgment: `build/calls-elem-1/py/opmeasure.py`, git-ignored): readings of other calls (whole or glued words) within 10 Hz and 1 800 s of an own reading of a listed call of at least 10 points, against the same kind of readings on another such call's carrier more than 500 Hz from it (chance). On the carrier (630 183 reading pairs) against chance (4 825 713, scaled), kind by kind (the cheapest that holds), readings and precision (the share not explained by chance): a run of characters 1 115, 0.969; a run of elements cut inside a letter 1 934, 0.920 (likelihood ratio 12.4); a letter gap lost 66, 0.887; an element lost inside 563, 0.737; one added 2 581, 0.616; a gap added 142, 0.531; a dot for a dash 802, 0.362. With anchors of 5 or 20 points, 300 s or 30 Hz the cut's precision is 0.884 to 0.968 and the order the same but for the rare gap lost. Losses are likelier than additions (the standard asymmetry, measured), and the cut, whose costs inside are none, is the strongest element relation: taken alone; the gap lost (22 calls) left out for its rarity, a choice. This was fixed before D1a was read (decision log, 2026-11-28). *The ratio:* the extension rule's derivation with q the chance that a transmission of L is read S (elements lost at its edges) and s the chance that one of S is read L (elements added at both ends, and letters): over a readings of L and b of S on the carrier, L is the likelier when a ln((1 − q)/s) > b ln((1 − s)/q); at q = s the threshold is a = b, and with s < q it is below 1. Taken 1 (the tie to L): it rests on the derivation at q = s and is a cautious choice; the evidence for s < q is indirect (the measurement's precision of an element lost inside, 0.737, against one added, 0.616: shares of readings, not the channel's chances), and 1 leaves room for the case the model leaves out, two stations on one carrier. Points stand in for the counts, as there.

**Order and clock.** Tracks are read in the order of their ids, and a call's rivals in the order of their first readings (since `short-busts-2`; before, in the hash table's order), so the result does not depend on a library's hash. The app's stage gets the clock among the events: `DisplayFeed` puts a `StreamClock` in the updates at the first spectrum frame of each whole second, and `MainWindow` applies them in order, so the stage reads at the same place in the events as `kz4ap-calls` whatever the display's pace.

**Row.** The place is that of the reading of the highest rank, latest on a tie: rank = 2 x (signed 2, bare 1, named 0) + (a whole or glued
reading 1). `call` is the base, or the most common form with a slash seen at least twice and more often than any other. A candidate not reported
and older than the longest window is dropped, each 30 s of stream.

**The list and the tools.** `kz4ap-skimmer --known-calls PATH` takes MASTER.SCP's format: one call a line, lines starting with #, ; or !! (a directive to logging programs, MASTER.SCP's `!!Order,1,1`) skipped, case ignored,
whatever follows white space ignored. A file with a NUL byte (a binary one: CW Skimmer's MASTER.DTA) or with no line whose first word has
a call's form is refused with a message naming the file, since it would match nothing, silently (W3OA: 107 calls with no list, 74
with MASTER.DTA given as it is, before the check, when a named word passed only listed; review 10); the file is read in binary
mode. The app and `kz4ap-calls` print to standard error how many calls they read. `--calls PATH` writes the list as `calls_csv` at the stream's end, with the absolute kHz when the
center is known and `first_utc`, `last_utc` when the recording's header dates it (A.1). `kz4ap-calls --known PATH --out PATH
[--center-khz KHZ] [--mirror] [--log PATH | --replay PATH] [--candidates PATH] [--readings PATH] [--set NAME=VALUE]`; the log keeps each
symbol's probability when below 1 (a fourth element) and each update's speed (`"w"`, WPM; A.9b), the readings their margin (nats; −1: unknown). The log holds a clock line every 0.5 s and at each whole second's first frame, where the stage reads, so that a replay reads the same text at the same point of the events as the run (since `joined-words-1`); a replay of an older log reads up to 0.5 s late: on the seven 2026-11-17 recordings it changed 8 of 408 rows (one call added, one read as another, point totals, counts, a framing, frequencies within 0.4 Hz), the counts of window-confirmed, misread and unknown calls unchanged. `training/kz4ap_proto/calls_score.py compare` reads a run and
another program's list and reports calls in both, in each only, counts, and pairs one letter apart, and keeps of a Reverse Beacon Network
day file only the spots of given skimmers, a continent, a UTC window, a span and a mode (`--spotter`, `--continent`, `--from`, `--to`,
`--khz`, `--tx-mode`); `truth` reads a run and a recording's labels and
reports precision and recall, and how many calls found are within 100 Hz of their station. Its reader takes ADIF, telnet spot lines, CSV with a
header (`dx` ahead of `callsign`, as in the Reverse Beacon Network's files) and, failing those, the first word of a call's form on each line,
and prints which it used: CW Skimmer's export format is not known here. A telnet session's own lines are never a call: in a file that holds
any spot line every other line is skipped, and a banner line (the prompt after login, "KZ4AP de SKIMMER ... CwSkimmer >", the welcome, the
login questions, `SETT:`) is skipped wherever it stands (checkpoint 5's review; before it, the prompt was read as the call KZ4AP). Calls compare by base call. A telnet spot's word is kept as it stands where the reader's grammar has no form for it (D4C, LZ1SPACE; the Python reader has no prefix-digit form): a spot is the spotter's test, and dropping it would flatter this decoder.

**Signed (`is_signed`).** A row is *signed* when `CallRow::framed` is true: some reading of the call, at any place and time since its
first, had the role *signed* (`Role::Sender`, the rule above), whether or not a variant held the call where it was read; once true it
stays. It is not the report test's *framed* of an occurrence: a call named by another is framed there but not
signed. A heuristic, a choice made here (2026-11-18): it reuses the Role rule unchanged, since its word lists are what the stage
already calls signed (the list's How column showed it before); every reading counts, not only those the pooled points count, so that a
row never leaves the signed list again. The cost (a conjecture, not measured): a reading that signs at a place where a better-supported
variant holds the call still marks the call signed, so when that reading is a misreading of the variant's own signing (DE K1ABD read for
DE K1ABC), the misread call shows as signed wherever it is reported.

**CQ and DE (`CallRow::cq`, `CallRow::de`; `cq-flag-1`).** A row's *CQ* is true when some reading of the call, at any place and time since its first, held
by a variant or not, was read as the station calling CQ (`CallReading::cq`); once true it stays. Nothing the stage decides reads it:
it is the list's column `cq`, the last but one, written by `kz4ap-calls --out` and `kz4ap-skimmer --calls` (1 or 0), so that our calls can be
compared with the Reverse Beacon Network's, which spots only stations calling CQ, and with CW Skimmer's spots tagged CQ
(`rbn_judge.py --cq`). The rule (`cq_sender`), on the words before the call past its repeats and stray E, T, I, EE, TT, IE, EI, ET,
TE (`tiny_word`), nearest first p₁, p₂, p₃: (a) p₁ is CQ or TEST (CQCQ and TESTTEST, as a decoder joins them, too): `CQ K1ABC`,
`TEST K1ABC`, `CQ TEST K1ABC`; (b) p₁ is DX, POTA, SOTA or an event word (`is_cq_event_word`) and p₂ is CQ: `CQ DX K8DX`, `CQ CWT
K5NN`; (c) p₁ is DE, and p₂ is CQ or TEST, or p₂ is a word without a call's form (`parse_call`) and p₃ is CQ: `CQ CQ DE W1AW`,
`CQ DX DE K8DX`, `CQ EU DE K1ABC`, but not `CQ W1AW DE K1ABC`, whose call after DE answers W1AW. For a piece of a glued or
segmented word, the pieces or segments before it in its word (not copies of it, not tiny) come first, then the words before the
word (`CQW1AW`, `CQDXCQDXDEK8DXK8DXK`); a copy of the call is skipped anywhere among the word's earlier pieces, not only next to
it, so `CQW1AWDEW1AW`'s second W1AW reads `DE` then `CQ` (rare, and it flags the same call); a joined reading takes the words before its first word, a stripped one those before its
word. Not CQ: QRZ before the call (a running station's "who called?"; one of the RBN's keywords), the call before
CQ (`K1ABC CQ`), CQ two or more words before DE, a garbled keyword, and since `calls-trunc-1` a frame whose CQ or TEST has another call right before it (`K0AD TEST W8TDA`; `cq_after_call`, below). A heuristic: the frames of standard
operating practice (CQ … DE call; TEST call in a contest; CQ with DX, POTA, SOTA or the event's name), narrower than the RBN's
documented rule (CQ, TEST, QRZ, FD, SS, NA or UP anywhere in CW Skimmer's 256-character buffer), because the flag is to mark the
call that sends the CQ, not every call near one. On the 23 real recordings' logs (no list, judged by the RBN as in D1a; the decoder of
`main` bfe2529, cq_max_gap_spaces 10): 819 calls flagged, 766 RBN-confirmed (94%), 53 not, against CW Skimmer's 688 calls tagged CQ,
683 confirmed (99.3%). The flag changes no call: every list on the 23 real recordings and the 46 generated sets
is `main`'s byte for byte but for the column (measured, `docs/decision-log.md`, 2026-11-27). *Across a turn* (the review of
`cq-flag-1`): the words before a call are the track's, with no transmission boundary, so on a runner's track `TU K1ABC TEST`, the
caller's turn unheard, then `W3ABC 5NN` read W3ABC as calling CQ. Since then a frame whose words are more than `cq_max_gap_spaces`
(10) word spaces apart, call to keyword and keyword to keyword, is none: a word space is 7 dits, the dit the call's word's duration
(its first character's start to its last's end) over its length in dits at standard spacing (dot 1, dash 3, 1 inside a character, 3
between characters); pieces of one word have no gap between them. A heuristic: standard practice reads a CQ as one transmission, and
a turn is a pause the sender's own word spaces do not reach. *Measured* on the 25 D1a recordings with no list (the calls it unflags
against the rule before, confirmed / unconfirmed / likely false): 3 word spaces 31 / 17 / 10, 5 word spaces 19 / 16 / 9, 10 word spaces
10 / 12 / 7; 10 taken, its unflagged calls the most often unconfirmed (55%, against the CQ stratum's 7%), at 10 of 788 confirmed CQ
calls. *In-sample:* 10 was chosen on the same 25 recordings D1a's CQ test is measured on, so that test is now in-sample; and 12 of 22
(55%) is about ±21 percentage points at 95% (binomial, normal approximation), not clearly better than 5 word spaces' 16 of 35 (46%,
about ±17). It changes no call: every list on the 23 real recordings and the 46 generated sets is `main`'s byte
for byte but for the two columns at each setting measured (and the column `de` is the same). A row's *DE* (the column after it,
`de`) is true likewise when some reading of the call had DE as p₁, the word right before it past its repeats and stray letters (`K1ABC
DE W1AW`, `DE W1AW`, `CQ DE W1AW`, `DEW1AW`; for a piece or a joined or stripped reading, as for CQ): the sender after DE. A garbled DE
is none, and DE after the call is none. A heuristic, the Role rule's *signed* by DE alone, for D1a's strata (the owner's
test, 2026-11-27): a call flagged CQ is in the CQ stratum whatever its DE; else flagged DE, the DE stratum; else neither. Nothing reads
it either; every list on the 23 real recordings and the 46 generated sets is `main`'s byte for byte but for the two columns, and the
column `cq` is unchanged by it (measured).

**The CQ stratum's busts (`cq-false-1`).** One setting from the diagnosis of D1a's RBN part (our CQ-flagged calls judged false
or unjudged by judges-1; provenance); at 0 it is the rule before. The two variants beside it (a prosign run onto a call read as its
letters, another's CQ at the place) were removed in `call-prune-1`.
- *A tiny tail inside the word* (`extension_tiny_tail` 1, the default). The extension rule above (`extension_ratio`) exempts a
  tail that is a tiny word (E, T, I, EE, TT, IE, EI, ET, TE: `adds_tail`), a stray the decoder scatters. With this setting such a tail
  counts too (`adds_tiny_tail`), but then only the longer call's occurrences that hold a whole or glued reading (`Occurrence::word`)
  weigh on its side (`carrier_points` with `words_only`): the tail read inside one word with the call, no word space between
  (W8UE, N0ZT), where a stray is a word of its own and gives only a join (W6SX E: W6SXE, which weighs nothing here). L's points
  within `truncation_hz` (10 Hz) and `window_s` of the place must reach `covers_own_points` (1.5), as for any tail, and at least
  `extension_tiny_ratio` (1.5, a heuristic; in place of `extension_ratio`'s 1) times F's own points over the band outside the
  transmissions both read: a stray E, T or I glued on is as likely as a last letter lost, so the symmetric ratio of 1 gave the
  row to a junk extension read as often as the call clean (review of `cq-false-1`: W1AWT held W1AW 82.9 s); any ratio above 1
  keeps the real call at equal counts, and 1.5 is `covers_own_points`'s value, reused, chosen after 2 was measured (provenance). *Why the tie:* every
  whole reading of L = F + E (or T) also gives F a stripped reading of the same word (rule 3: one of E, T, K off the back, 0.5
  point), so over a readings of L and b of F alone the comparison of points is a against b + a/2: F wins whenever b > a/2, and
  the tie at b = a/2 goes to the later-made reading of the one word (F's stripped one). The extension rule weighs a against 1.5 b, the
  shared transmissions counting for L.

**The CQ stratum's busts, continued (`cq-false-2`).** Two settings for the mechanisms behind what `cq-false-1` left of D1a's RBN
part (provenance); at 0 each is the rule before. One-letter tails weighed together (`tail_pool`, on until then) and the two variants
beside them (a garbled head, a CQ flag at its place) were removed in `call-prune-1`.
- *A short copy beside a longer one* (`pair_copies` 1, the default; `ReadOptions::pair_copies`, `read_calls`'s own default 0). A call
  is sent twice in an over, and one copy is read short: NC4R right before NC4RT, the first copy's T lost. In `read_calls`, a whole word F (rule 1)
  whose neighbor, the word right before or after it past stray E, T, I (`prev_index`, `next_index`), is a call L that starts with F
  and adds a tail (`adds_tail`; a tiny word too when `extension_tiny_tail` is on, `pair_copies` 2 in the reader), with no sign-off
  glued on (L less a last K or KN, `is_sign_off`, is no call: KA1RXK gives nothing), in the same over (a pause between them of at
  most `pair_max_gap_spaces` word spaces, 7 dits each, the dit F's duration over its length in dits; its own setting, 10, the CQ
  frame's `cq_max_gap_spaces` value reused, a heuristic), is also read as L at F's own times, when F is L's one partner: the short
  copy before L, else the one after it, and none when the same short copy stands on both sides of L (K3XY K3XYN K3XY: the call sent
  twice around a junk word; the review of `cq-false-2`, which found such a K3XYN given two paired readings and the row). The word
  after L counts only if decoded when F is read (about `settle_s` later). The reading (`CallReading::paired`) is a *stripped* reading (0.5 point: the shorter word read as the call beside it, a repair, as a
  stray taken off), framed as sent twice, its role and CQ marks those of the two copies' run. In `add` it counts as a word for the
  tiny tail's rule (`Occurrence::word`). The extension rule then weighs the pair: F's copy and L's paired reading are one
  transmission (time overlap), which counts for L, and L's own copy is another. NC4R's 1 + 0.5 + 1 points against NC4RT's 1 become
  NC4RT's 1.5 on the carrier against NC4R's 1 of its own: 1.5 ≥ 1.5 × 1, held at exact equality. Neither then has a report's 2 points. A heuristic,
  standard practice in kind (a call is sent twice; the second copy is evidence for the first), built in-sample from NC4R; the copy
  beside it must be a call extending this one, so K3XY W1AW, K3XY K3XYK (a sign-off) and K3XY DE K3XYZ (a word between) give nothing.

**Heard at its place (`CallRow::heard_s`).** The end, s of stream, of the latest occurrence within `window_s` that holds a reading
of the call not in the role Named, within `same_place_hz` (300 Hz) of the row's `freq_hz`; −1 for none. `last_s` counts every reading,
named ones too, while `freq_hz` stays where the best reading put it (signed, then bare, then named), so a call named elsewhere moves
`last_s` and not its place; the app's calls on the waterfall go by `heard_s`. Bookkeeping only: nothing the stage decides reads it.

**The app's modes and list.** `Startup::start` (`app/src/main_window.hpp`), the controls of the toolbar's third row; they are kept
between runs with the app's other settings (README, "Settings kept between runs"; a saved list is read from disk only).
- *Mode:* Skimmer, the default, runs the stage. Decoder only (`--decoder-only`) builds none (`CallListModel::stop`): no `CallSearch`
  exists, no event reaches one, and the call list, its controls and its status are hidden; the waterfall, the track list and its text are
  as in skimmer mode, since the stage changes nothing they read. Back in skimmer mode a new stage starts, reading the tracks born from then
  on: a track's earlier text is not given to it, since a correction's `from_index` counts from the track's first symbol and a stage begun
  mid-track could not place it. In decoder-only mode the known-call list's actions are refused, from the controls (hidden) and from
  the automation steps `known=` and `download` (the status says so). The command line sets the start: `--decoder-only` refuses
  `--known-calls` and `--signed-only`, which configure a list it does not have (the steps `mode=skimmer`, then `known=`, `list=signed`
  set them later); `--calls` is an output and is taken, written at the end as the list then stands, the header alone in decoder-only mode.
- *List:* all calls, the default (every reported row, signed, bare or named, as CW Skimmer lists every call; the owner's ruling,
  2026-11-18), or signed calls only (`--signed-only`): the rows with `is_signed`. The filter is the list's, not the stage's: the stage
  reports the same rows either way, and `--calls` writes the rows shown. The status bar reads "Calls N signed of M".
- *Known calls:* none by default, and none ships with the program. Open list... and `--known-calls PATH` read the user's file in
  MASTER.SCP's format the same way (`read_known_calls`: the file through memory into `KnownCalls::read`, so any path the system takes
  is read). Download MASTER.SCP (`KnownCallDownloader`, `app/src/known_call_downloader.hpp`) asks supercheckpartial.com, as its guide
  for developers says (read 2026-11-18):
  1. GET `https://supercheckpartial.com/api/v1/files`, a JSON array of name, size, etag, modified; an answer over 1 MiB is stopped.
  2. GET `https://supercheckpartial.com/downloads/<name>` for the entry named MASTER.SCP (case ignored; a name other than letters,
     digits, `.`, `-`, `_` is refused, so a listing names no path or query), with `If-None-Match` set to the ETag kept from the last
     download when the copy is still there. An answer over 16 MiB is stopped.
  3. HTTP 304: the kept copy is read; if it no longer reads, its ETag is deleted and step 2 runs once more without `If-None-Match`, so
     a damaged copy cannot be held in place by its 304s. HTTP 200: the body's size must equal its Content-Length, or with none the
     listing's size, else it was cut short (a closed connection ends an answer with no error) and nothing is kept; then it is read as a
     list (a page of HTML or a file of no calls is refused, and the list in use stays), and only then saved atomically (`QSaveFile`) to
     `QStandardPaths::AppLocalDataLocation`/MASTER.SCP (Windows: `%LOCALAPPDATA%\kz4ap-skimmer\MASTER.SCP`), its ETag beside it in
     `MASTER.SCP.etag`.
  Every request carries exactly these headers, checked by test against a local server: `Host`, `Connection` (Qt's), `User-Agent:
  KZ4AP-Skimmer/<version>` (the program's version, 0.1.0), `Accept-Language: *` (set, so that Qt does not send the system's languages),
  `Accept-Encoding: identity` (so that Content-Length is the file's size), and on a conditional request `If-None-Match`. No cookie is sent
  or kept. A redirect is followed only to the same scheme, host and port (`SameOriginRedirectPolicy`); any other is refused. Limits,
  heuristic: 16 MiB for the file (MASTER.SCP was 359 821 bytes on 2026-11-18), 1 MiB for the listing (2 166 bytes), and a request that
  moves no data for 30 s fails as such; each answer is checked against its limit while it comes and again when it ends. The program
  reaches the network only on that button (or the automation step `download`), and makes its network manager on the first press. The
  status beside the buttons shows the list's size and origin, or why the last try failed. A new list, or none, takes effect at once (`CallSearch::set_known`): every call
  held is marked listed or not, its row too, and is judged so at its next reading; reported rows stay until a reading takes them back,
  and a special form (W100AW) refused before is not read again.
- *CPU:* the stage runs on the GUI's thread. The report's `call_stage_cpu_s` is that thread's CPU (`thread_cpu_precise_seconds`) inside
  the stage's `apply`, `advance` and `finish` and the list model's refresh, painting not included; `call_stage_ms_per_channel_s` divides it
  by the stream's channel-seconds. `process_cpu_ms_per_channel_s` is the whole process's.

### Provenance

**What came from where** (all *secondhand* through `docs/research/decoder-survey.md`, the RBN's 2021 article and manta's
`wiki/pages/spot-validation.md`, read 2026-10-31; no source's code was used).

- *CW Skimmer and the RBN.* A call must pass a pattern check and repeat: at its Normal level 1 for a watch list, 2, 3 or 5 by how common the
  pattern is, and it is not re-spotted near a frequency within 10 min. Taken: the idea, list 1, framed 2, bare 3, the 10 min as a first
  window. Not taken: `patt3ch.lst`, which is unpublished in form and comes with their program; the requirement of CQ or TEST, RBN's alone.
- *manta.* Refusal of exact non-call words only (`DJ5NN` stays), unallocated prefixes refused, a list that does not exempt from context, a 300 Hz bucket,
  arbitration by withholding a better-supported rival's confusable. Taken as these. Not taken: repetition counted only across messages 3 words or 60 s apart
  (CW Skimmer counts repeats in its buffer; sent twice in a row counted here as context until `call-prune-2`); manta's beacon exemption, a cautionary 29 false spots in a night.
- *ITU Radio Regulations.* 19.68 and Appendix 42 as read on Wikipedia's ITU prefix table on 2026-10-31, the three additions from amateur use (*sourced*).
- *The design spec, section 6:* never match against the Reverse Beacon Network (owner, 2026-10-14). Nothing here reads from it.

**Chosen by measurement,** replaying the logged events of the generated contest (`w7_contest`, 280 stations), `w12_cap` (300), `w11_pairs` and `band192k_100`, and of 30 min
and 62 s of real 40 m; the numbers are in the decision log, 2026-10-31.

- `settle_s` 10 s: at 2 s the 30 min of real 40 m gave 7 calls against 10 at 6 s (it read text the decoder had not yet corrected). On the final decoder 10 and 15 s read alike; 20, 25 and 30 s lost WA0QZK and gained one true call of 280 on the contest. Waiting does not reach the longest corrections in any case: see `reread_corrected`.
- `reread_corrected` on and `history_s` 200 s: on real 40 m 2 025 corrections changed text, reach median 2.6 s, 99% 36.4 s, maximum 199.2 s; on the contest maximum 106.7 s (measured on the final decoder). 53 reach past 20 s on real 40 m. One of them turned OL1TM OL1TM into ZL1TM ZL1TM, 50 s after it had been read. The maximum seen before the leak floor, 164.9 s, plus a margin set `history_s`, a heuristic; the longest now reaches just under 200 s. It cost one false call on H2, seed 2 (N5PX and DE, glued, in corrected text; `prefix_held` now takes it away), and gained one true on the contest.
- The tie at 1 s: chosen for that word, tested on all the generated recordings, where it changes nothing. A heuristic on one case of real 40 m.
- `same_place_hz` 300 Hz: 100 Hz loses a partner named at another's place 210 Hz away; 300 and 500 Hz gave the same lists.
- `window_s` 1 800 s: 600 s missed an ID repeating every 255 s on real 40 m; no misreading came with 1 800 s on 30 min, with points added at one place (300 Hz). Valid at one place for real bands as busy as those recordings. Since `rob-1` the same window bounds the band-wide pooled points, a use it was not chosen for: there real30 (the same 30 min) gains the misreadings K0HBN, K6QO, K6T and IK0I, read the same way at several places within it. A shorter band-wide window was not tried; the window's validity for pooling is not established.
- `points_bare` 2 (3 at first; the default until 2026-12-05, then the strictness's default, 3): on the final decoder 3 refused EA1DR, read exactly twice 31 s apart, and the two spellings under which real 40 m has IK6QOP; 2 added no false call on any generated recording and 3 true on the contest with the re-read. On real 40 m it also adds one misreading (IK0S). Before the filter change 2 cost one false call on `w12_cap`; it no longer does. With `points_framed` at the same value, framing matters only with a list. The bar is about as many calls as CW Skimmer on a real recording, whose Normal level asks 2 repeats of a common pattern.
- `points_framed` 2 (the default until 2026-12-05, then 3 with `points_bare`): 3 lost 28 true calls on the contest to take away one false call; 1 gains 20 true for 22 false on the contest, 1.5 gains 2 true on the contest for 5 false on the two QSO groups. One reading is for a list, as in CW Skimmer.
- `points_known_bare` 2: 1 tripled false calls with a list.
- `variant_hz` 150 Hz: 500 Hz held back a true station 237 Hz from a call one letter away; real recordings read alike. 300 Hz on the final decoder: 3 false calls fewer on H2, 1 true call fewer on the contest; not adopted, a trade that favors precision.
- `far_variant_ratio` 2: at 3, a call read twice next to six readings of the true call stayed; 1.4 changed nothing on any recording.
- The five rules of review 5, adopted together, each chosen looking at the contest and the 30 min of real 40 m, the same overfitting as the settings above; the crowded band, the 100 stations, G2 and the short real recordings are the checks. Alone and together: `calls-rules.csv`, results record. `points_named` 1 is the largest gain on the contest, 12 more true and 6 more false, and the source of most of the false calls gained. `joined_points` 0.75 brings KF0YUX on real 40 m; 1 lists false calls there. `tiny_points` 2 reads SM5NU on the contest and EA5MEE on the 100 stations. `prefix_held` takes H2's false calls down (K5N beside K5NXY). `withdraw_own_place` (read only with `pool_places` 0 since `rob-1`; removed in `call-prune-2`): a call doubled and signed at 1 kHz stayed off the list for a misreading at 2 kHz, 60 s later; a simpler form, keeping any call with support elsewhere, kept K0HBN, K0HBT and K6QO on real 40 m's list.

**Chosen in `call-2` against CW Skimmer 2.1** on the four 2017 recordings, replaying the logged events (the text the same in all): one
judge for both programs, a call *confirmed* if the Reverse Beacon Network spotted it inside the recording's UTC window and 192 kHz span, a
*misreading* if one edit from a call it spotted that day. Tuned on W3OA and KC2LRC-1; KC2LRC-2 and N2GZ held out, though every tuning run
scored and printed all four (review 10). The numbers below are confirmed / misreadings, the tuned two together and then the held-out two
(CW Skimmer 102 / 23 and 104 / 30); `docs/decision-log.md`, 2026-11-04, has each recording. The list is CW Skimmer's own `MASTER.DTA` of
2018, its 40 035 calls taken out of the binary file as text for this measurement, the list it ran with.

- *Standard practice.* CW Skimmer standalone validates against a watch list, MASTER.DTA and pattern tables, with repeats needed by validation
  level (RBN 2021; CW Skimmer's manual); the RBN's own busted-call filters (Skimbusted in AR-Cluster 6, after CT1BOH) mark a spot busted
  when a call one character inserted, deleted or substituted from it is already valid within 0.1 kHz, and valid after two spots within
  0.2 kHz (secondhand, through the RBN's pages). The arbitration within `variant_hz` is that rule's form; the list is CW Skimmer's.
- `short_variant_ratio` 2: K1T and N1T (W3OA), K5K and K7D (KC2LRC-1) go; with the list 102 / 29 to 102 / 26 tuned, 117 / 26 to 117 / 25
  held out; without one 97 / 49 to 97 / 45 tuned, the held-out two unchanged; the generated recordings unchanged. 3 keeps one of KC2LRC-1's.
  Distance 2 for every call of three characters was not tried.
- `is_locator`: L96UD of EL96UD (KC2LRC-1, SEQP's exchange) and two calls of KC2LRC-2, one a misreading, and with the list DM04JG and DM95CB, which MASTER.DTA
  holds; without a list 108 / 52 to 108 / 51 held out.

**Chosen in `rob-1`** against CW Skimmer 2.1 on the four 2017 recordings, with the judge above, after a diagnosis of every call CW
Skimmer lists that the RBN confirms and we did not, and of every call we list that it does not confirm (decision log, 2026-11-15). The
diagnosis read all four recordings; W3OA and KC2LRC-1 stay the tuned two, KC2LRC-2 and N2GZ the held-out two by name only, since their
cases (N5ZC, GM3YOR, W7QC) are among those the rules were made from. Numbers: calls / confirmed / unconfirmed, the four together, `main`
(d44c7d6) then `rob-1`, CW Skimmer 406 / 206 / 200; logged events replayed, so the text is the same in all.

- *Standard practice.* CW Skimmer at its Normal level asks 2 to 5 repeats by pattern and 1 for a listed call, and spots no call from one
  word otherwise (RBN 2021); the evidence rule here (one transmission, one occurrence; independent readings add) is the same idea, a count
  of independent decodes.
- `points_named` 2 (no exception for a named word): 506 / 205 / 301 to 322 / 176 / 146 alone. Of the 128 calls that rested on one named
  word, 18 were confirmed, 34 spotted by the RBN elsewhere that day, 44 judged misreadings, 32 unknown. The contest 221 / 5 to 210 / 1,
  its fresh seed 236 / 3 to 228 / 0, the strong pairs 40 / 2 to 39 / 1 and 42 / 0 to 40 / 0, H2 seed 2 40 / 1 to 40 / 0. 1.5 points (a
  named word and half a point more), with pooling: 421 / 200 / 221 against 2's 417 / 200 / 217, no better. Chosen as CW Skimmer's documented practice, not tuned.
- `pool_places` 1, a heuristic motivated by the evidence rule (independent readings add), not derived from it: a misreading the decoder makes the same way at several places is not independent (real30's K0HBN), and the scope, the whole band over `window_s`, is a choice. With the above, 322 / 176 / 146 to 417 / 200 / 217; the calls it adds are 24 confirmed, 41 spotted by the RBN that day
  (callers such as N4NO, N4QM and VE3OU, read in 10, 9 and 6 bins of 300 Hz), 14 misreadings, 17 unknown. Alone, without the named rule's change,
  506 / 205 / 301 to 550 / 217 / 333. The generated recordings read alike with and without it (their callers do not move). The
  held-place exclusion and the withdrawal by pooled points came from KC2LRC-2's N5ZC (confirmed by 21 skimmers): named once on N5ZO's
  track one edit away and read three times 5 kHz away, it was withdrawn when N5ZO's best passed its own.
- `glued_pieces_timed` 1: K9BGL (W3OA, confirmed, CQCQTESTDEK9BGLK9BGLK) and KC9AWL (KC2LRC, spotted that day); 506 / 205 / 301 to
  509 / 206 / 303 alone; the generated recordings unchanged.
- Together, by pair: tuned 250 / 97 / 153 to 215 / 92 / 123 (CW Skimmer 196 / 102 / 94), held out 256 / 108 / 148 to 202 / 108 / 94
  (210 / 104 / 106). With CW Skimmer's MASTER.DTA of 2018: 444 / 219 / 225 to 479 / 226 / 253 (pooling adds unlisted calls read at two
  places; of the 15 misreadings and unknowns it adds in the replay, CW Skimmer lists 6). The owner's file 42 / 21 / 21 to 41 / 21 / 20.
- *Tried and dropped:* a fragment beside a whole call (5LN K5LN, three characters or more with the digit) read as a repeat at 1 point
  (+2 confirmed, +7 misreadings, +11 unconfirmed; at 0.5 point nothing changes); `joined_points` 1 (+4 confirmed, +16 unconfirmed; the
  contest +1 true); a transmission read as two near calls counted for the better reading only (`shadow_alternatives`: 200 to 199
  confirmed, misreadings 54 to 57, OH2J false on H2; it did take K0HBN off real30).

**Heuristics not tuned:** `stripped_points`, the keyword sets, the 5NN form of the words of CW and the refused characters.

**Not taken:** `near_factor` (a call's near variants adding to its points: 217 true and 3 to 11 false on the contest, but 24 to 76 rows on real 40 m); a call before UP at 1 point (does not bring E51MWA back when the word is lost); CW Skimmer's 1 repetition for a listed call on real MASTER.SCP (1 true for 3 false on real 40 m; review 5). In `call-2`, on the two tuned 2017 recordings without a list (int-1's rules 97 / 49, `call-2`'s 97 / 45): a word named once to pass only at a margin of 0.05, 0.1, 0.2, 0.5 or 1 nat (0.5 nat: 95 / 36, and on the contest 216 / 4 against 220 / 6; 0.05 nat: the contest 219 / 5, but W4BOH, confirmed, lost on W3OA); a whole word of margin under 0.2, 0.5, 1 or 2 nats scoring 0.5 or 0.75 point (0.5 nat at 0.5 point, without the short pairs: 92 / 29, the contest 206 / 3); no word named alone at all (85 / 22, the contest 210 / 2; taken in `rob-1` with pooled points, above); a call named once held while a reported call one edit from it stands anywhere in the band (96 / 42: one confirmed call fewer, three misreadings fewer). Each takes confirmed calls with the misreadings: the margin of a correct named word is often under 0.5 nat too (W4BOH 0.00, N1XI 0.22), and wrong ones can be sure (K8VC, W6UM).


- `segment_joined` 1 and `segment_alternatives` 1 (`joined-words-1`, 2026-11-19): on the seven 2026-11-17 recordings, 42 calls the RBN spotted in the
  window and the defaults did not report appear inside a decoded word of 7 characters or more within 0.5 kHz of a spot (about 35
  stations; the gate before building). On their decoded text (the defaults' decodes again, with the clock lines: calls equal to the
  earlier decodes' and the replays equal to the decodes, byte for byte), mode 1 gave 168 / 83 / 103 (window-confirmed / misread /
  unknown) against 160 / 82 / 102: KD2ITZ, KG5VNQ, NA9M, W3GTR, N8CKU, CO3ET, KE2EH and K8DX in the window, WA4BAM and WA9TOP that day,
  one misreading (KD5Z, from S73DEKD5ZCQ), one unknown (WA7WKY, from DEWA7WKYK), none lost; `believe_nats` 3: 166 / 82 / 102 (NA9M and
  KG5VNQ, a DE before alone, go). Mode 2: 168 / 85 / 102 (W4PM and WA5DT for K9IHK and WA5DTK, which the RBN also spotted). Around the
  chosen costs (replays of the earlier logs): `believe_nats` 2.0 the same, `stray_nats` 1.5 and 3.0 the same; `word_min_nats` −5
  167 / 86 / 103, +3 168 / 83 / 102. Held out, replaying logged events: the three 2026-11-18 recordings (mostly the CWT contest; RBN day
  file of 2026-11-18) 576 / 309 / 212 at the defaults, 576 / 313 / 215 with mode 1, 576 / 312 / 212 at `believe_nats` 3 (AK4JK lost as
  AK4J K from K5NUDEAK4JK73; misreadings WN4ATI from 73DEWN4ATI, W7Q and B3FW beside KW7Q and KB3FW; unknown W3QRE from ES73DEW3QRE,
  KC4HCH, AC0BU); the four 2017 recordings (review 18's logs) 200 / 56 / 54 to 200 / 56 / 55 (L99E from a grid square, EL99, sent
  over and over). By the RBN it is no win held out. With `segment_alternatives` 1 as well (one iteration, no value retuned):
  2026-11-17 168 / 83 / 103 (exact; WA9TOP, spotted that day, lost: GMDEWA9TOPK's readings split between WA9TOP and WA9TOPK);
  2026-11-18 576 / 310 / 214 (AK4JK kept; WN4ATI, B3FW, AK4J and W3QRE gone; W7Q, KC4HCH and AC0BU stay); 2017 200 / 56 / 55. The
  rule first set for a default (window-confirmed calls up on 2026-11-17, and on no held-out set more than one new misreading per
  window-confirmed call gained) failed on 2026-11-18 (none gained, one new misreading, W7Q). It was set aside on better evidence, and
  both options are on by default since `joined-words-1`: (1) the RBN cannot see this variant's gains, since it spots stations that
  call CQ: 99.9% of its non-beacon spots on 2026-11-17 are type CQ (423 137 against 305 DX), and "DE call" joined words come from
  contacts, where a station signs without calling CQ; (2) every call the variant adds or changes was looked up in the FCC's amateur
  license file (l_amat.zip of 2026-11-15, HD.dat: 822 120 active calls, 1 607 238 ever issued): active licenses are the 8
  window-confirmed calls gained, KD5Z (judged a misreading by the RBN, from S73DEKD5ZCQ), WA7WKY, KC4HCH, AC0BU, AK4JK, WA9TOP,
  WN4AT, AK4J and KB3FW; never issued are W7Q, W3QRE and WN4ATI (the last two gone with the alternatives), and L99E is a grid square (gone since the periodic-run test, below).
  Net against the old defaults, about 12 likely real calls for 2 false ones (W7Q, L99E; 1, W7Q, after the review's fixes). "Active" is weak evidence alone: a one-edit
  garble of a confirmed US call is an active license 38.1% of the time (measured over every one-edit variant of US form of the 284
  confirmed US calls of 2026-11-17); "never issued" is strong evidence that a US call is false as of the file's date (2026-11-15),
  not proof, since a license granted since or purged long ago reads the same. At the new defaults the seven 2026-11-17 recordings read
  168 / 83 / 103, exact replays equal to the mode 1 and alternatives column call for call. After the review's fixes (an alternative
  only where emit takes it; the periodic-run test), call for call the same on 2026-11-17 (168 / 83 / 103) and 2026-11-18
  (576 / 310 / 214), and 2017 200 / 56 / 54, L99E gone, the old defaults' figures. The clean held-out set (the 2026-11-19
  recordings) waits for the RBN's day file, not posted at 14:03Z on 2026-11-19.
  An earlier form (keywords equally likely, a call's first copy counted as evidence,
  repeats across strays, `believe_nats` 3) gave 168 / 90 / 106 on 2026-11-17: N0TAR lost as N0T AR, OO0O and W1BR from garbled
  repeats; and until strings repeated within themselves were refused, 3J3J from periodic garbage. On 2 000 words of noise text (12 to
  40 characters drawn with p(c) ∝ 2^−e) 0 words hold a believed call (the test allows 2: 3 or more is 0.15%, the 95% upper bound
  that 0 in 2 000 gives) (the first form, its noise characters uniform at ln 36, DE after a call
  at 2.77 nats and no test of the word: 52). The stage's CPU: 0.00423 ms per channel-second at the defaults, 0.00424 with mode 1
  (exact replays over 819 447 channel-seconds, the keywords matched once a place); on the dense CWT recordings of 2026-11-18 the stage
  costs 1.2 to 2.7 ms per channel-second whether mode 1 is on or off (566 219 and 607 817 channel-seconds a recording; the wall clock
  there varied by more than the variant's effect between runs of the same text). Classes: ν(c) a model, heuristic; λ_κ measured, the
  mean of −ln shares over the 2026-11-17 recordings' 127 036 decoded words (general text) and the 2026-11-18 recordings' 366 101
  (mostly the CWT contest), SOTA unseen at 11 (heuristic); φ(m) derived from the grammar for 3 to 9 characters, 10 to 12 reusing 9's (heuristic) (2 000 000 random strings a length; a test
  checks it within 0.1 nats); π(m) measured, the 4 314 base calls three or more RBN skimmers spotted on 2026-11-17 (8 to 12
  characters share their 0.35% evenly: heuristic); `call_nats` measured, the mean of 3.32 and 1.52 nats on those two days;
  `stray_nats`, `repeat_nats`, the bigram gains, `believe_nats`, `word_min_nats`, `segment_min_chars` and the 64-character limit
  heuristic, the bigram gains of the size measured on 2026-11-17's words (DE before a call 2.72 nats, DE after 1.22, K after 1.54; the
  CWT text of 2026-11-18 gives 1.06, −1.34, −0.03). The keyword shares and the call lengths were measured on the days the variant was
  judged on, the 2026-11-18 recordings among them: a held-out check of the costs' form, not of those values.

- Call forms (`call-form-1`, 2026-11-19). *Standard practice:* CW Skimmer validates a call by the ITU's blocks, a watch list or
  MASTER.DTA, and its pattern, typical, unusual or suspicious (its help, "Callsign Validation"), an unusual pattern asking more
  repeats (2, 3 or 5 at its Normal level; RBN 2021, secondhand); its pattern table is unpublished. *Sources* (read 2026-11-19):
  RR Article 19 (ITU's own copy of section III, fxm-art19-sec3.pdf): 19.68, one character (B, F, G, I, K, M, N, R, W) or two, a
  single digit, then a group of not more than four characters, the last a letter; 19.68.1 (WRC-07), in a half series "the call sign
  shall consist of three characters followed by a single digit and a group of not more than three characters"; 19.68A, more than
  four on special occasions. Appendix 42's half series (Wikipedia's ITU prefix table): 3DA–3DM Eswatini, 3DN–3DZ Fiji, SSA–SSM
  Egypt, SSN–SSZ Sudan. 47 CFR 97.3(a)(11) and the FCC's pages on its call sign systems: one or two letters, a digit, one to
  three letters; Group A (Extra) 1x2, 2x1 and AA–AL 2x2, Group B 2x2 of K, N, W, Group C 1x3, Group D 2x3 of K or W; the special
  event 1x1, K, N or W, a digit, a letter A to W, Y or Z. *Derived and checked:* the FCC's HD.dat of 2026-11-15, 1 607 237 calls
  ever issued: all but WB4MZ0 have one or two letters, a digit and one to three letters; of A or N with two prefix letters only
  AF0EMA–AF9EMA and NF0EMA–NF9EMA (FEMA) have three; no 1x1 (the coordinators keep them). Guinea's 3XY is sourced practice
  outside 19.68.1 (3XY7C, 3XY1D, 3XY1T; GDXF's DXpedition records; 3XY3D, ARRL bulletin 2017); MASTER.SCP of 2026-11-18 holds
  no other digit-letter-letter-digit call than 3DA0GY and 3DA0PA, and the base calls three or more RBN skimmers spotted on
  2026-11-17, 2026-11-18 and 2017-08-21 none but the bust 8RN8RN. *Unusual forms, measured:* of those base calls 11 of 4 366
  (0.25%), 9 of 4 835 and 3 of 3 468 have four letters after one digit, most of them busts by inspection (SD6MCWT, IK4EATX,
  W0RAUW, KE4COHK) beside a few specials (8N3ACAF, 8N5JAZZ); MASTER.SCP holds 65 of 50 034 (0.13%: YOTA and IARU stations,
  VK5FBIC). The rule's form (list only, not more points) is a choice; 5 points did not refuse EE4EEEE (5.25). *Measured* (exact
  replays of the defaults' logged events; RBN judge with MASTER.SCP and HD.dat; tables in `build/cf-1/judge/`, git-ignored),
  window-confirmed / misread / unknown, never-issued US calls in brackets: 2026-11-17 168 / 83 / 103 (14) to 170 / 85 / 90 (13);
  2026-11-18 576 / 310 / 214 (99) to 578 / 305 / 188 (99); 2017 200 / 56 / 54 (31) to 200 / 56 / 53 (31). No call the RBN spotted
  in the window was lost, and every call removed was judged junk by its text. Removed, by rule: three characters before the digit
  (5NN5NN on four recordings, 5NN5NNK, 5NN5NNCT, 5NN5NNNJ, 5RE5RE; 3TN6JIM, 3TN6R, 3TT5TU, 2NN3R, 3OA6E, 3TA3R, 3TN4TU, 3TT3R,
  3TT3TU, 4OO3R from the CWT's exchanges); the US forms (K9STPL twice, AB9CAEE, N5X, AA5YOM, K4TMYL, KF0UVLK, N7WYDA, WX2ZAQT,
  WB4DCWR, KZ5ZQNI; N5X and AA5YOM never issued); unusual forms (`unusual_listed_only`; GA5NNON, TE7TTTD, EE4EEEE; on
  2026-11-18 4T5DAVE, AT7BILL, 4T5MARK, A78DAVE, AT7RICH, a call and a CWT name run together, and F5PLTN, FI8IEEE, FN5NNDK,
  FN5NNNY, GW0TAUW, JD3NTTT, TU5NNNY; 2017 SS7SSDH, T34BIEI); periodic joined text (`joined_periodic`; L96LL; 9P9P and W9NW);
  the ambiguous repeat (`ambiguous_repeat`; W7Q, never issued, KW7Q's misreading); by arbitration, a junk rival gone, N7ORE (N7OR
  E). Gained: window-confirmed AB9CA (11 signed readings, held before by AB9CAEE), N5XE (held by N5X), KF0UVL (DE KF 0UVL K,
  three times), KZ5ZQN (DE KZ5ZQNI, never issued as of 2026-11-15, the RBN's own spot perhaps a bust); spotted that day WA9TOP, N7ATU, K0XF
  (listed) and W9W; K4MF (listed, active; FB K4MF TU); and junk the removals stopped holding back: EN5X (a phase of N5 X E N5 X
  E), K4SP, NN5NN (twice), FN5NN, FK0X (a phase of K 0 X F), JD3NTT and WX2ZAQ (never issued). The stage's CPU (`kz4ap-calls`,
  the stage's time over channel-seconds): 0.001 to 0.013 ms per channel-second before and after on the seven 2026-11-17 and the
  four 2017 recordings; on the densest, the 2026-11-18 CWT on 20 m (566 219 channel-seconds), the two builds side by side 1.66 ms
  before and 1.28 ms after (fewer candidates), against the bar's 40 ms and the goal's 8 ms.
  The decoders are untouched: on live2.wav every decoded symbol's event is the same byte for byte with and without the change.

- Call forms (`call-form-2`, 2026-11-19), the real calls `call-form-1`'s review found refused. *Sources* (read 2026-11-19): RR 19.68
  (ITU's copy, fxm-art19-sec3.pdf) asks two characters and a single digit, then the group: a call whose only digit is the second
  character of its prefix (C6AGU) is outside its letter, so the form is *measured*, not derived: MASTER.SCP of 2026-11-18 holds 92
  (C6 11, E7 12, D4 9, P3 9, C4 8, E2 7; none with four letters), and of the base calls three or more RBN skimmers spotted, 37 of 4 423
  (0.84%) on 2026-11-17, 55 of 4 901 on 2026-11-18 and 8 of 3 513 on 2017-08-21 have it, real by their spots (C8K by 136 skimmers in
  2 282 spots on 2026-11-18, E6DX by 41, T2DE by 19, T7LW by 11, A6BB by 7) though MASTER.SCP holds only 1, 4 and 0 of them. The
  slash rule is a heuristic (the review's ruling): the RBN's three days, MASTER.SCP and the FCC's file change no base against `main`
  (a first rule, the longer side, made N4A/K4SV K4SV, which the RBN spotted as N4A/K4SV 10 times on 2017-08-21). *Grammar check* (every call of
  each list through `main`'s `parse_call` and this one's; refused before and after): the FCC's calls ever issued (1 607 237) 9 to 1
  (WB4MZ0), the 8 gained the words of CW K1EL, K5NN, K9AY, N1MM, N5NN, W2DU, W3DZZ, W8JK, now listed only; active (822 120) 7 to 0;
  MASTER.SCP (50 028 lines) 107 to 13, 92 prefix-digit calls and N1MM, K9AY gained; the RBN's spotted calls 259 to 65 (8 976,
  2026-11-17), 335 to 55 (10 179, 2026-11-18), 98 to 40 (6 600, 2017-08-21); no call refused that was not before. *Measured*
  (exact replays of the logged events, no list, RBN judge with MASTER.SCP and HD.dat; tables in `build/cf-2/judge/`, git-ignored),
  window-confirmed / spotted that day / misread / unknown, never-issued US calls in brackets: 2026-11-17 170 / 66 / 85 / 90 (13) to
  170 / 66 / 84 / 90 (13); 2026-11-18 578 / 180 / 305 / 188 (99) to 578 / 180 / 304 / 186 (99); 2017 200 / 107 / 56 / 53 (31),
  unchanged. Removed, all one or two letters before 5NN and junk by their text: NN5NN on two recordings (5 NN5NN NE; NALD 5 NN5NN AR),
  FN5NN (GAAGN FN5NN NY), BK5NN (MOBK BK5NN 73). Gained: none. The prefix-digit form as any call (`prefix_digit_listed_only` 0,
  measured with the form gains of `call-form-1`) gained no confirmed call and 35 calls on 2026-11-17 (misread 85 to 115, unknown 90 to
  95: E5E, T5E, E4E, A9E, D4Y; D2OWJ for KD2OWJ) and 12 on 2017 (misread 56 to 61, unknown 53 to 60: A8DT, Y4EL, S5N), so it is
  listed only. With MASTER.SCP as the list, against `main` with it: the same removals, and gained D4A (spotted that day; D4A ALEX 388N,
  a CWT exchange), E2E (spotted that day; one whole word, E2E JIM 2216, and joined junk), E2M (spotted that day, but only joined
  pieces, E 2M ETT) and E7A (a fragment of KE7AEO, K E 7AE O); of the listed words of CW only NR5NN was read, once (1 point, not
  reported), and K5NN and N5NN, read 6 and 13 times, are on no list. The stage's CPU (`kz4ap-calls`, the stage's wall time over channel-seconds), the two builds side by side and
  alone on the densest recording, the 2026-11-18 CWT on 20 m (566 219 channel-seconds): 1.31 ms per channel-second before, 1.29 after;
  0.001 to 0.010 ms on the seven 2026-11-17 and four 2017 recordings either way; against the bar's 40 ms and the goal's 8 ms.

- Arbitration (`call-arb-1`, 2026-11-19), from `gap-1`'s comparison with CW Skimmer on the spare radio's recordings (a record:
  `flat_stripped`, built in its review, was removed in `call-prune-2`). *W3RJ* (the
  2026-11-18 CWT on 20 m, 116 RBN skimmers in the window) was reported at 17.7 s and withdrawn at 2 150.4 s by the arbitration
  working as designed (a trace of `evaluate` in a scratch build): XW3RJ, one edit away, had 52.5 points within `variant_hz` and
  `window_s` of the place against W3RJ's 46.0, since each QSO of the run ends TU W3RJ and the decoder loses the space between T
  and U, which then read X (derived from the Morse code). On 40 m W3RJ was listed again only from 3 455 s. With `x_as_tu` each
  XW3RJ gives W3RJ half a point: W3RJ is listed from 17.7 s to the end on 20 m (94.0 points) and from 92.1 s on 40 m, and XW3RJ
  is held. A half point, not a whole one, keeps a real X call (XE2ABC) ahead of the stripped reading it also gives (E2ABC).
  *Fragments:* on the 2026-11-17 40 m recording K4VRT sends DE K4VR T with a 7.8-dit space before the T against 3.4 to 4.3 dits
  inside the call (`gap-1`, measured), a word space by the standard 7, so the gap cannot tell; each such transmission gave K4VR a
  whole word's point and K4VRT 0.75, and K4VR (11.2 points) beat K4VRT (10.0). The proposal (`gap-1`): count such a transmission
  once, for the longer call or for neither. Tried: for the longer always (`joined_covers` 1), for neither (2), for the longer when
  it has points of its own (3), and 1 and 3 with a shorter joined reading covered too (K 4VR T). *Measured* (exact replays of the
  logged events, no list; RBN judge with MASTER.SCP of 2026-11-18 and HD.dat; tables in `build/arb-1/judge/`, git-ignored),
  window-confirmed / spotted that day / misread / unknown, never-issued US calls in brackets; `main` 2026-11-17 170 / 66 / 84 / 90
  (13), 2026-11-18 578 / 180 / 304 / 186 (99), 2017 200 / 107 / 56 / 53 (31):
  - `x_as_tu` alone: 2026-11-18 the same counts, W3RJ for XW3RJ, which the RBN spotted too (2 skimmers: its own reading of TU W3RJ);
    the other sets and the generated ones unchanged.
  - 1: 2026-11-17 170 / 67 / 74 / 89 (10), 2017 200 / 104 / 49 / 54 (24), but window-confirmed HC5A (HC5A M) and W6SX (W6SX E,
    KC2LRC-2) lost to the longer call read only so, and a false call on H2 seed 2 (N3YPB). Not taken.
  - 1 and 3 covering a shorter joined reading: 2026-11-17 167 / 64 / 73 / 89 (8) and 170 / 67 / 81 / 90 (11); lost HB9T, KZ8R,
    K8BZ, HC5A, W1B, W6SX with 1, K8BZ and W1B with 3. Not taken.
  - 2: 2026-11-17 170 / 67 / 81 / 90 (11), 2017 201 / 106 / 54 / 53 (29); K4VR stays (its glued DEK4VR T readings outnumber K4VRT's
    own). Not measured on 2026-11-18.
  - 3, with `x_as_tu`, as first taken (before the review's fixes below): 2026-11-17 171 / 67 / 79 / 90 (10), 2026-11-18 580 / 180 / 297 / 185 (95), 2017 201 / 105 /
    55 / 53 (29). The generated sets (checkpoint 4's logged events, replayed): every list the same, true / false the contest 207 / 1,
    fresh seed 225 / 0, strong pairs 39 / 1 and 39 / 0, crowded 297 / 1, 100 stations 98 / 0, G2 40 / 0 and 38 / 2, H2 39 / 2 and
    39 / 0 (seeds 1 and 2). No window-confirmed call lost but XW3RJ. Gained, window-confirmed: K4VRT (DE K4VR T K, DE K4VRT K;
    1 skimmer), KS4OT (KS4O T KS4O T; 1), WB4FDT (DE WB4F D T, DE WB4FDT QNI K; 13), W4BOH (N2GZ; W4B OH K, W4BOH 569; 1), W3RJ;
    spotted that day KA2SJG (KA2S JG DE K); K4VRT on N2GZ (K4VRT TU EL 88; judged a misreading, the RBN having K4VR that day, probably wrongly: in the FCC's HD.dat K4VR was cancelled 2015-12-29 and granted again 2018-01-17, and K4VRT has been active since 2004-10-08, so the RBN's K4VR spots of 2017-08-21 were most likely its own reading of this operator's K4VR T); junk
    OO0QOT (OO0Q OT). Removed, each a fragment of a longer call by its text: K4VR, KS4O, WB4F, W4B, VE3F (VE3F I T: VE3FI), K2H
    (K2H T), W1F (W1F J), N0B (N0B PM), KA2S, OO0Q, W1N (W1N S), W9G (W 9 G TA), JA1G (JA1G MO D), K4P (beside K4PI), K7S (beside
    K7SV), I4K (I4K ZS), and on KC2LRC-1 K2W (K2WK K; spotted that day, never issued); XW3RJ (TU W3RJ). Not reached: K1L, N2E,
    W1B and WA5D (read joined themselves, K 1L GQ), VE3GF and EA1E stay. The stage's CPU (`kz4ap-calls`, the stage's wall time
    over channel-seconds), the two builds side by side and alone on the densest recording, the 2026-11-18 CWT on 20 m (566 219
    channel-seconds): 1.38 ms per channel-second before, 1.46 after (the comparison's extra loop over a pair's occurrences); 0.001 to 0.010 ms
    before and 0.001 to 0.013 ms after on the seven 2026-11-17 and four 2017 recordings; against the bar's 40 ms and the goal's 8 ms
    (measured before the review's fixes, which add no loop).
  - The review's fixes (the defaults now): `covers_own_points` 1.5 (above 0 before; the reviewer's probe, a real W1AW T K three
    times beside one QRZ W1AWT 50 Hz away, listed W1AWT; at the ruled 1.0 one whole word still did, so 1.5, more than one reading,
    is taken, a heuristic), no cover after a run of K and R (N4A K K), and `flat_stripped` 1 (a stripped reading with an X taken off
    the front counts flat, not three times, in a listed call's points: with F4ABC listed, four CQ XF4ABC XF4ABC K listed F4ABC and
    dropped XF4ABC). Measured as above. No list: 2026-11-17 171 / 66 / 82 / 90 (12), 2026-11-18 580 / 180 / 302 / 185 (99), 2017
    200 / 107 / 55 / 53 (31); against `main`, gained W3RJ, K4VRT, KS4OT (it keeps its covers: KS4O T read four times joined, 3
    points of its own) and WB4FDT, all window-confirmed, removed K4VR, N0B, XW3RJ, KS4O, WB4F, I4K and VE3F, no window-confirmed
    call lost but XW3RJ. Against the first version the fragments with under 1.5 points of their own longer call come back: W1F,
    K2H, KA2S (KA2SJG, spotted that day, gone), OO0Q (OO0QOT gone), W1N, W9G, JA1G, K4P, K7S, and on 2017 K2W, K4VR on N2GZ (K4VRT
    gone) and W4B (window-confirmed W4BOH gone: one whole word of its own at that place, the others 870 Hz away). With MASTER.SCP of
    2026-11-18 as the list, `main` / the fixes: 2026-11-17 170 / 71 / 84 / 94 (10) / 171 / 71 / 82 / 94 (9) (K4VRT for K4VR, N0B
    gone); 2026-11-18 571 / 173 / 227 / 183 (38) / 572 / 173 / 228 / 182 (38) (KS4OT gained, K0HT gained, spotted that day, K0 H T
    and K0HT BUD 242, the judge's misreading of K0HTF; I4K gone); 2017 219 / 120 / 60 / 55 (20) / 219 / 120 / 59 / 55 (20) (VE3F
    gone). W3RJ, listed, is reported from 17.7 s on 20 m and from 92.1 s on 40 m with the list, before and after. `flat_stripped` 2
    (stray E, T, I flat too), with the list: 2026-11-17 the same as 1; 2017 M7N (listed, junk: GRID EM7N QC) for EM7N; 2026-11-18
    572 / 173 / 226 / 182 (38), but listed M2E lost (spotted that day: M 2E ND, EM2E), and F5DM and M7W (listed, judged
    misreadings) gone, NB7O (spotted that day) gained: a loss of an RBN-spotted listed call, so 2 stays a variant. The generated
    sets: every list byte for byte the same as before the fixes.

- Short calls and cut numbers (`call-short-1`, 2026-11-20), from the held-out check of the two 2026-11-19 recordings, where 26 of the
  29 calls the RBN judge marked never-issued US calls were 1x1s (N5N, W6S, K0E) and CW Skimmer reported none of that form. That mark
  is no evidence for a 1x1 (review): the FCC's HD.dat of 2026-11-15 holds no US 1x1 at all (0 of its 1 607 236 distinct US-form calls
  match K, N or W, a digit, a letter; the coordinators keep them), so every US 1x1, real or not, reads never-issued. The case rests on
  the window-confirmed and same-day counts and on the traces below; since the review the judge marks a US 1x1 `-`, not judged
  (`rbn_judge.us_license`), and the never-issued counts here are of other shapes only. *Why they pass* (a trace
  of `evaluate` in a scratch build, 2026-11-18 CWT on 20 m): K7U, a fragment of K7UT, is held wherever K7UT is read, but the pooled
  points sum three scattered readings no K7UT is within 150 Hz of (0.75 joined at +6 003 Hz, a tie with K7UTE; 1 whole word at
  −23 883 Hz; 0.5 stripped at −23 955 Hz): 2.25 points, none signed. The 1x1s the stage reported on the tuning sets had mostly two to
  five bare whole words, or were such fragments (K7U, N6N, N3J, W1Q of K7UT, N6NT, N3JT, W1QK, each read 59 to 192 times
  stripped); the real ones, the 2017-08-21 eclipse stations (W0D, N7S, W7E, W0E, K7Y, W6S; 6 to 18 RBN skimmers), had 6 to 74
  transmissions, signed in 1 to 64. *Measured shares* (base calls three or more RBN skimmers spotted on 2026-11-17, 2026-11-18,
  2017-08-21): three characters 27 of 4 311 (0.63%), 33 of 4 772 (0.69%), 24 of 3 287 (0.73%); MASTER.SCP of 2026-11-18 holds 268
  calls of three characters, none of the US series. A cut number's shape: 16, 21 and 23 calls, all 9A, 7N or 8N but 5A1AL, 5N80Y, 5T5T
  and 9N1HA (4 of 11 370, 0.035%); MASTER.SCP holds 389, 349 of them 9A, 7N or 8N (the rest 7A 19, 4A 11, 8A 3, 4T 2, 5N 2, 4N, 7T,
  9N). The CWT's exchange is a name and a member's number, sent in cut digits by many (A 1, N 9, T 0): DREW N7N, SCOTT 4T2A, JOHN 5A3
  BOB, read as calls. *Tried* (exact replays of the logged events, no list; RBN judge with MASTER.SCP and HD.dat; tables in
  `build/cs-1/judge/`, git-ignored), window-confirmed / spotted that day / misread / unknown, never-issued US calls of other shapes in
  brackets (1x1s left out; re-judged in the review, `build/csf-1/judge/`, git-ignored); `main` 2026-11-17 171 / 66 / 82 / 90 (3),
  2026-11-18 580 / 180 / 302 / 185 (16), 2017 200 / 107 / 55 / 53 (3). As (unsigned,
  signed) bars: (3, 3) 171 / 64 / 73 / 90 (3), 577 / 173 / 233 / 183 (16), 199 / 104 / 45 / 52 (3), losing window-confirmed K2W
  (N2GZ, 1 skimmer); (4, 4) and (5, 5) on 2026-11-17 and 2017 170 / 64 / 72 / 90 (3) and 170 / 64 / 71 / 90 (3), 198 / 104 / 41
  / 52 (3), losing W1B (6 skimmers), W6K and K2W; signed only (2 signed, else never) 171 / 65 / 70 / 90 (3), 199 / 104 / 50 / 53 (3), losing W6K
  (KC2LRC-1, 1 skimmer, named only: W6K5NN); (4, 2) 171 / 65 / 72 / 90 (3), 578 / 174 / 234 / 183 (16), 199 / 105 / 50 / 53 (3),
  losing W6K; (5, 2) 171 / 65 / 71 / 90 (3), 199 / 105 / 50 / 53 (3), losing W6K; (5, 3) 171 / 64 / 71 / 90 (3), 198 / 104 / 43
  / 52 (3), losing W6K and K2W (on 2026-11-17 and 2017 only); (3, 2), taken: 171 / 65 / 73 / 90 (3), 578 / 176 /
  245 / 183 (16), 200 / 105 / 52 / 53 (3); no bar changes a never-issued count of another shape. With the cut-number rule (`cut_number_form`) on 2026-11-18: 2 as first taken (signed only) 578 /
  176 / 237 / 167 (16), 1 (list only) 578 / 176 / 237 / 165 (16); a points bar since the review (next item); on the other sets neither changes anything. The defaults lose
  window-confirmed W8K and N0T, both the RBN's own misreadings: W8K's one spot (EA8BFK, 14 040.4 kHz, 19:07Z) is on W8CAR's
  frequency (486 spots by 79 skimmers; our CQ CWT W8K TR is CQ CWT W8CAR), as are W8T's two, and N0T's one (JA1CCA, 7 032.1 kHz,
  13:19Z) is on N0TA's (509 spots by 99 skimmers). Every other call removed is a fragment of a longer call or junk by its text (lists
  in `build/cs-1/judge/changed-*.txt`): K7U, N6N, W1Q, N1L, K0H, K4Y, W2H, W0O, K4P, K8A (VK8A K8A), K9V (K 9 V P L), W7G (DE W7G F
  T, W7GKF), W4Z (4Z YT W4Z YT), B4V, I5E, I8O, I7X and the like; of the removed calls spotted that day, all had one RBN spot that day
  (N4R, K1N, K9T, K9V, W7G, W0M) but W1T (5 skimmers, 17:31Z to 18:49Z, hours after the recording; TU NE5A W1T K); two removed calls
  are in MASTER.SCP, M5A (W5LA M5A A T B) and M3E (E M3E). The cut-number rule removes 25 numbers (DANI 2N7N, DON 2N8N, SCOTT
  4T2A, STAN 3N7N, CHIP 4T5 JIM) and gains 2T2M (JIM 2T2M, no longer held by 2T2T); 2T7A and 3T7T, one signed reading each, stay (signed only). With
  MASTER.SCP (`main` / the defaults): 2026-11-17 171 / 71 / 82 / 94 (3) / 171 / 71 / 75 / 94 (3), 2026-11-18 572 / 173 / 228 / 182
  (12) / 571 / 172 / 202 / 163 (12), 2017 219 / 120 / 59 / 55 (2) / 219 / 120 / 57 / 55 (2) (signed only for cut numbers), the same calls removed and N0T, W9W
  (one spot that day, 15 m, 08:49Z; DTT S DTT S) gone; none gained. The generated sets (checkpoint 4's logged events): false calls
  unchanged on every set (the contest 1, fresh seed 0, strong pairs 1 and 0, crowded 1, 100 stations 0, G2 0 and 2, H2 2 and 0);
  true calls the same but on the two contests, 207 to 204 (G6I, I1J, I8Z) and 225 to 221 (F8L, I0M, K2Z, W4T), callers of three
  characters read twice bare: the generator gives 8.6% to 12.5% of its stations that form. A heuristic: the bar of 3 points and
  the signed reading are CW Skimmer's practice in kind (a rarer pattern needs more repeats), their values the test set's choice.
  The stage's CPU (`kz4ap-calls`, the stage's wall time over channel-seconds), the two builds side by side and alone on the densest
  recording, the 2026-11-18 CWT on 20 m (566 219 channel-seconds): 1.67 ms per channel-second before, 1.66 after; 0.001 to 0.010 ms
  on the seven 2026-11-17 and four 2017 recordings; against the bar's 40 ms and the goal's 8 ms. *Held out, once* (the two
  2026-11-19 recordings, exact replays judged against the RBN's 2026-11-19 file; `build/cs-1/heldout/`, git-ignored), calls /
  window-confirmed / spotted that day / misread / unknown, never-issued US calls of other shapes and US 1x1s (not judged) in
  brackets (re-judged in the review, `build/csf-1/heldout/`, git-ignored): `main` 534 / 260 / 66 / 131 / 77 (3; 26) to 499 / 260 /
  65 / 102 / 72 (3; 8); with MASTER.SCP 514 / 259 / 69 / 108 / 78 (3; 12) to 491 / 259 / 67 / 91 / 74 (3; 4); CW Skimmer 420 / 224 /
  49 / 93 / 54 (2; 0) (cut numbers signed only). No window-confirmed call lost, none gained at all; removed without a
  list 35, among them the cut numbers 3N3T, 5T7R, 3T2T, 2N7N (signed only; the bar since the review gives back 3N3T, 3T2T and
  2N7N, next item), the 1x1s N5N, W6S, K1K, N4M, N8P, W8O, N4W (2 RBN spots that day,
  15 m, 16:43Z) and G1T (in MASTER.SCP, never spotted); with the list M0T too (1 spot that day). Left without a list, US 1x1s the judge classes as misreadings: K0E, N0N,
  N5O, N8W, W0M, W0T, W4K, W7M.

- The cut number's bar (review of `call-short-1`, 2026-11-21): a points bar as the 1x1's, `cut_number_points` 5 bare,
  `cut_number_points_signed` 2 signed, in place of a signed reading required, by the owner's ruling on calls the list does not
  hold ("I think several repeats should be enough, I don't think signed should be required for these special calls. It's more a
  question of how many times it gets repeated. Obviously fewer would be required if signed."), and since a DX station running the
  CWT need not sign by the Role rule (CQ CWT 8T2BH TU 8T2BH: CWT is no keyword; a CQ or K after the call would sign it). *Measured*
  (exact replays, no list; `build/csf-1/judge/`, git-ignored), window-confirmed / spotted that day / misread / unknown, never-issued
  US calls of other shapes in brackets, then the cut-shaped calls reported outside 9A, 7N and 8N, on the 2026-11-18 CWT: no rule
  578 / 176 / 245 / 183 (16), 27; signed only 578 / 176 / 237 / 167 (16), 3 (25 removed, 2T2M gained); bar 3 578 / 176 / 242 / 179
  (16), 20 (7 removed: 2T1T, 2T6I, 4T5JIM, 5A3T, 2N8T, 5T6R, 5T7TU); bar 4 578 / 176 / 242 / 176 (16), 17 (also 5A3BOB, 2A8O,
  5A3JIM); bar 5, taken, 578 / 176 / 239 / 177 (16), 15 (also 2T2T, 3T7T on 20 m, 5T7R; 2T2M gained, as with signed only), the lowest
  bar that removes most (13) of the 25. No call but cut-shaped ones changes at any bar, so no window-confirmed call is lost; on
  2026-11-17, 2017 and the generated sets every list is byte for byte the signed-only rule's at every bar (the shape is not reported
  there either way), so the generated false calls are the same. Left at 5: 2T7A, 3N7N, 2N7N, 3T2T, 4T2A (20 m and 40 m), 2N8N (both),
  3N4D, 2A2A, 4T5R, 5A3R, 3T7T (40 m) and 2T2M, each a runner's own number read in 7 to 71 transmissions: no bar of several repeats
  can tell them from a DX station's call. With MASTER.SCP, bar 5: 2026-11-18 571 / 172 / 203 / 171 (12), 12 (signed only 571 / 172 / 202 / 163 (12), 3; `main` 572 / 173 / 228 / 182 (12),
  24), the 9 calls added all numbers of the 12 above; 2026-11-17 and 2017 byte for byte the signed-only rule's. *Held out* (the 2026-11-19 recordings, looked at again only
  to report, not to choose): calls / window-confirmed / spotted that day / misread / unknown (never-issued US calls of other shapes; US 1x1s), signed only to
  bar 5, without a list 499 / 260 / 65 / 102 / 72 (3; 8) to 502 / 260 / 65 / 102 / 75 (3; 8), with MASTER.SCP 491 / 259 / 67 / 91 /
  74 (3; 4) to 494 / 259 / 67 / 91 / 77 (3; 4): three numbers back (3N3T, 3T2T, 2N7N), nothing else changed (`build/csf-1/heldout/`). A heuristic, the bar the test set's choice.
- The series a cut number's shape covers, checked against the ITU (review of `call-short-1`, 2026-11-21; *sourced*). Allocation:
  the ITU's Table of International Call Sign Series (Appendix 42 to the RR), GLAD (itu.int/gladapp/Allocation/CallSigns, read
  2026-11-21): 2A, 2N, 2T the United Kingdom; 3A Monaco; 3N, 3T China; 4A Mexico; 4T Peru; 5A Libya; 5N Nigeria; 5T Mauritania; 6A
  Egypt; 6N the Republic of Korea; 6T Sudan; 7A, 8A Indonesia; 7N, 8N Japan; 7T Algeria; 8T India; 9A Croatia; 9N Nepal; 9T the
  Democratic Republic of the Congo; 4N has no row (returned; `allocated_pair` refuses it). Amateur use: the ITU's list of the forms
  of call signs administrations assign their amateur stations (Annex to Operational Bulletin 1350, position on 15 October 2026)
  names 3A (3A2AA–3A2ZZ, 3A9A–3A9Z), 5N (5N, a digit, three letters), 5T (5T5 and 5T2, two letters), 6N (6N2AA–6N2ZZ experimental;
  6N with a digit, special occasions), 7N (7K–7N, digits 1 to 4, three letters), 8N (8J and 8N), 9A and 9N (9N1AA–9N1ZZZ); its forms
  for the United Kingdom (2E, G, M), Mexico (XE, XF), Peru (OA), Egypt (SU), Indonesia (YB–YH) and India (VU) name none of these
  series, and China, Libya, Sudan, Algeria and the DRC give no forms. Special-event use is wider than the list: MASTER.SCP holds 4A
  11 (4A2DX), 7A 19 (7A0A), 8A 3, 4T 2 (4T4T), 5N 2, 7T 1, 9N 1 and a 4N1A; the RBN, at three skimmers or more, spotted 5A1AL,
  5N80Y, 5T5T and 9N1HA on 2017-08-21 and none of the shape outside 9A, 7N and 8N on 2026-11-17, 2026-11-18 or 2026-11-19. So every
  series the rule covers is allocated, a few are used, and 9A, 7N and 8N are left out as the ones most real calls of the shape use
  (349 of MASTER.SCP's 389). Downloaded copies in `build/csf-1/itu/`, git-ignored.
- The four forms' bars (`calls-list-1` and its review, 2026-11-21 and 22): a special form, an unusual one, a prefix-digit one and a
  word of CW, each from a list only before, each now on a points bar unlisted (report test), by the owner's ruling (2026-11-21: "If
  we aren't using the master call list, we can't just exclude calls willy nilly. With that reasoning, poor N1MM would never be
  spotted when he chooses to operate!!!", and "I think several repeats should be enough, I don't think signed should be required
  for these special calls. It's more a question of how many times it gets repeated. Obviously fewer would be required if signed.").
  The known-call list is optional, so every real form must be reportable without it. *Standard practice* (secondhand and black-box):
  CW Skimmer reports a call of its MASTER.DTA on 1 copy, a typical pattern on 2, an unusual one on 3 and a pattern absent from its
  table on 5 (a probe of CW Skimmer 2.1 with generated calls: random C6, E7 and J6 prefix-digit calls on 2 copies, N1MM, K1EL and
  W8JK on 2, two-digit specials on 5 and three-digit on 3; `build/cws-probe-1/`, git-ignored); its pattern table (Patt3Ch.lst) lists
  prefix-digit patterns per series (C6@, D4@, E7@, J6@ typical; E5 only as E51@@), which our flat bar does not. *Measured shares*
  (base calls three or more RBN skimmers spotted, by pattern, an approximation of `parse_call`; `build/cl-1/shares.txt`,
  git-ignored): prefix-digit 37, 56 and 8 on 2026-11-17, 2026-11-18 and 2017-08-21 of 4 311, 4 772 and 3 287 (A5A, S5IS, T5AT
  among them: tiny-piece letters alone are no sign of junk); a keyword before 5NN none on any day, MASTER.SCP 2 (NA5NN, NR5NN).
  *Tried* (exact replays of the logged events; RBN judge with MASTER.SCP and HD.dat; tables in `build/cl-1/judge/`, git-ignored),
  window-confirmed / spotted that day / misread / unknown; never-issued US calls of other shapes stay 3, 3 and 16 without the list
  and 3, 2 and 12 with it in every run here. `main`, and this branch with the four forms at 1 and `cq_event_signed` 0 (byte for byte
  the same lists on every replay and generated log): 2026-11-17 171 / 65 / 73 / 90, 2017 200 / 105 / 52 / 53, 2026-11-18 578 / 176
  / 239 / 177. (i) A bar alone, every reading counted (3, 4, 5 bare, 2 signed): 2026-11-17 172 / 67 / 89 / 93, 172 / 67 / 85 / 92,
  172 / 67 / 83 / 91, losing window-confirmed KD2OWJ (2 skimmers) to D2OWJ (19 skimmers spot it so: the K lost); 2017 202 / 108 /
  58 / 75, 202 / 107 / 54 / 67, 202 / 106 / 53 / 61, the two gained window-confirmed calls DM04JG and EM28OU grid squares of the
  eclipse QSO party read as joined words, each spotted by one RBN skimmer's own misreading, among 30, 19 and 13 calls of the special
  form in all. Hence whole and glued readings only (`form_whole_words`) and the keyword rule (`keyword_report_signed`), which keep
  KD2OWJ and remove the squares and the joined fragments (A9E, E7L, E4EEEE). (ii) Then, on the 2026-11-18 CWT, candidates of these
  forms, never held before, held real calls back without being reported: E5EB held G5EB, and EE5EB, S58M (in MASTER.SCP, spotted
  that day), UR5NT and S73DE were lost likewise. A first fix, a weight 2 / b on such a call's points on both sides of the
  arbitration (b its bar), was rejected in review: it weighed the call's defense down too, so N1MM read 10 times lost to N1M read 3
  times, VK3FABC read 12 times to VK3FAB read 4, and E7DX read 40 times to E77DX read 11 (the review's probes, now regression
  tests). In its place, `form_rival_reported`: a call of these forms holds nothing until reported and then holds and defends at
  full points. (iii) With it, `cq_event_signed` 1 and the signed bar 2, bar 8: 2026-11-18 579 / 180 / 248 / 183 (`cq_event_signed`
  0: 578 / 180 / 248 / 183, the one difference W8K, below); and on the generated contest of a fresh seed L3I, DL3I read without its
  D, signed once and read twice, became a false call at every bare bar 4 to 8, with or without MASTER.SCP. The generated sets'
  scorer (`calls_score`) refuses the prefix-digit form by its own call pattern and skipped the row, so its score lines showed no
  change; counted by hand (`build/cl-1/scratch/genskip.py`), it is one false call (the scorer is fixed since: limitations below). The signed bar 3 removes it, and no generated
  list then changes a call at any bare bar (one list changes a row's report time). (iv) Taken: `form_rival_reported` 1,
  `cq_event_signed` 1, signed bar 3, bare bars 4, 5, 6, 7, 8, no list: 2026-11-17 172 / 66 / 79 / 91, 172 / 66 / 78 / 90, 172 / 65
  / 77 / 90, 172 / 65 / 76 / 90, 172 / 65 / 75 / 90; 2017 200 / 105 / 53 / 57, 200 / 105 / 53 / 53, then 200 / 105 / 53 / 52 at 6, 7
  and 8; 2026-11-18 580 / 182 / 244 / 181, 580 / 180 / 244 / 182, then 580 / 180 / 243 / 180 at 6, 7 and 8. With MASTER.SCP
  (`main`: 2026-11-17 171 / 71 / 75 / 94, 2017 219 / 120 / 57 / 55, 2026-11-18 571 / 172 / 203 / 171): 2026-11-17 172 / 72 / 81 / 95,
  172 / 72 / 80 / 94, 172 / 71 / 79 / 94, then 172 / 71 / 77 / 94 at 7 and 8; 2017 219 / 120 / 58 / 60, 219 / 120 / 58 / 56, then 219
  / 120 / 58 / 55 at 6, 7 and 8; 2026-11-18 572 / 178 / 209 / 174, 572 / 176 / 209 / 175, then 572 / 176 / 208 / 173 at 6, 7 and 8. No bar loses a window-confirmed call on any set, with or without the list,
  and none adds a generated false call, so the rule (the lowest such bar; the coordinator's ruling) takes 4. *Basis, plainly:* the
  data give no recall evidence for any bare bar. Every call these forms gained on their bare bar was junk, a contest exchange's
  number or an RBN skimmer's own one-spot misreading; the one real call gained, AM800CT (15 m, window-confirmed by 27 skimmers),
  signed, 7 signed whole readings, and passes any bar. Bar 4 costs more junk than 6 to 8 (2026-11-17 misread 79 against 77 to 75,
  2017 unknown 57 against 52, 2026-11-18 misread 244 against 243) and buys nothing measured; it stands on the ruling's "several
  repeats" and CW Skimmer's absent-pattern bar of 5 (4 points of ours are four transmissions read whole). Calls changed at 4, no
  list: 2026-11-17 gained AM800CT, D4Y (20 m, 19:00Z; 44 whole words), E7R (20 m, 19:00Z), E5E (30 m, 40 m 12:30Z, 40 m 22:29Z,
  80 m), N5NN (40 m, 12:30Z; spotted that day, an active US license), TU72DE (40 m, 12:30Z), none lost; 2017 gained EM66CW (W3OA, a
  grid square), CN88S, M74TC, N53HP (KC2LRC-1), M94JE, T8E (N2GZ), lost CN8T (KC2LRC-1, unknown); 2026-11-18
  gained T5M (20 m; window-confirmed by one skimmer), W8K (20 m; window-confirmed by one skimmer, the
  RBN's own misreading on W8CAR's frequency, now signed by CQ CWT W8K), E4E, E5EB, E7R, ES73DE, NN5NN, T2T, T4J, T5T, UR33N (20 m),
  3T14TU, A2EW, A7AT, A7TA (a CWT member's number, 1701 in cut digits, by its text), C4PGN, E5E, P2P, T5T, T8Q (40 m), E5E, T5E (80 m), lost
  EE5EB, EE7R (in MASTER.SCP; E7R, read 13 times whole, reaches its bar and holds it), G5EB, S73DE (20 m) and EI5E (40 m), none
  window-confirmed. With MASTER.SCP at 4 the same on 2026-11-17 and 2017 but CN8T kept; on 2026-11-18 the same but W8K, A7AT and EI5E unchanged (window-confirmed 571 to 572, T5M). *The bar with a list
  loaded* (the coordinator's ruling: kept, MASTER.SCP being one-sided evidence and CW Skimmer doing the same): its cost against
  `main` with the list, at 4, 2026-11-17 misread 75 to 81 and unknown 94 to 95, 2017 misread 57 to 58 and unknown 55 to 60,
  2026-11-18 571 / 172 / 203 / 171 to 572 / 178 / 209 / 174 (misread 203 to 209, unknown 171 to 174). The generated sets (checkpoint 4's logged events, 46 logs), no list and with MASTER.SCP, at every bare bar
  with the signed bar 3: every list's calls those of `main` (no list: the contest 1 false, fresh seed 0, strong pairs 1 and 0,
  crowded 1, 100 stations 0, G2 0 and 2, H2 2 and 0; G2-01's second seed shows EA4J reported 13.8 s later). The stage's CPU
  (`kz4ap-calls`, the stage's wall time over channel-seconds, three replays side by side with another program's tests running): on
  the 2026-11-18 CWT, 20 m 2.41 ms per channel-second and 40 m 4.65 ms at bar 4 (the old rule, in an earlier batch, 2.75 and 3.98 ms; the wall times move by 10% with the machine's load); against the bar's 40 ms and the goal's 8 ms. *Held out, once* (the two 2026-11-19 recordings, run after the
  choice, to report only; `build/cl-1/heldout2/`, git-ignored), calls / window-confirmed / spotted that day / misread / unknown, the
  old rule to the defaults: no list 502 / 260 / 65 / 102 / 75 to 509 / 261 / 68 / 105 / 75, with MASTER.SCP 494 / 259 / 67 / 91 / 77
  to 501 / 260 / 69 / 95 / 77 (never-issued US calls of other shapes 3 throughout). Plainly: no real call gained. The one
  "window-confirmed" gain is A7TA (80 m, during the CWT's 03:00Z session), a member's number, 1701 in cut digits, which 4 RBN
  skimmers also took for a call; E5E, E5I (80 m) and S5O (40 m) are misreadings by the judge, and with the list OK1M (40 m, in
  MASTER.SCP, one edit from three calls spotted that day) too; T5T (80 m and 40 m) and H8M (40 m) the RBN spotted elsewhere that
  day, unverified (T5T is gained on four recordings of two days, 20 m to 80 m, more like a fragment than a Somali station). None lost. A heuristic,
  the bars the test set's choice.
- The forms' evidence (`calls-form-3` and its review, 2026-11-22; the owner: "I don't see why unusual calls such as N1MM should
  necessarily need to have the same evidence as very short calls such as N4K, they are special in different ways"; on the first
  form of the rule, which counted only uncontained, gap-measured or framed occurrences: "I don't like 'only copies in call position
  count', that seems too restrictive. How you identify 'call position' is very specific to contests, for example", ruled so that
  evidence adjusts a bar and never excludes a reading; and in the review, on the words of CW: "No on keeping the list of calls for
  now"). *Measured* first, each form's typical false reading (`build/cf-3/scratch/trunc.py`, `gaps.py`, `cwframe.py`, `dfcheck.py`
  over the replays' reading logs; git-ignored). (i) Truncation: of the 1x1 and prefix-digit calls `main` reported, the misreadings
  read most often lie beside a reported call that contains them on the same carrier (N3J beside N3JT, W1Q beside W1QK, K0H beside
  K0HT on the 2026-11-18 CWT, read 32 to 56 times), while the real 1x1 calls of the 2017 recordings (W7E, W6S, N7S, W0E, W0D) have
  no reported container though dozens of their junk extensions are read (W7EE, EW7E, W7EA): so containment is by a reported call
  only. The carrier offset from such a fragment's reading to its container's nearest reading (within 150 Hz and 120 s), over the
  three replay sets on `main`: of the 399 readings of calls the RBN judge calls misread or unknown, 376 within 1 Hz, 382 within 10
  Hz, 388 within 50 Hz, the largest 130 Hz; of the 143 of calls it confirms (real or the RBN's own misreadings), 131 within 1 Hz,
  the largest 104 Hz. So `truncation_hz` 10 Hz (measured; the margin from 1 Hz to 10 Hz takes in 6 more readings), where 150 Hz
  (`variant_hz`, the first form) let a pileup's caller 60 Hz off weigh the runner down (the review's probe: N4A withdrawn from
  8.6 s to 98.6 s). The prefix-digit junk is mostly not a fragment (E5E, T5T, A2EW, D4Y: no container). (ii) Join: the gap before
  the last letter over the median of the other letter gaps, on 2 412 whole readings of reported calls of 5 to 7 characters on the
  2026-11-17 and 2017 replays: median 1.00, 99% 1.44, 99.5% 1.6; the join form's 131 whole readings there are mostly noise text
  with ordinary gaps (G5ETEE 0.69 to 0.78), so a rule weighing a long-gap reading ending in K, R, E, I or T half was tried; on every
  replay and generated set it could act only on UR5NNET and R9CEPE (2026-11-18 80 m, two readings each, far below the bar) and
  changed no call, so it was dropped (the coordinator's ruling: no inert code). (iii) Words of CW: of the rigs', antennas' and
  loggers' names then listed none is read more than twice in a recording on any replay set (K3S, K4D twice); the 5NN forms are read
  more (UR5NN 14 times on 2026-11-17 40 m), kept off by the keyword rule. *Tried* (exact replays; RBN judge with MASTER.SCP and
  HD.dat; window-confirmed / spotted that day / misread / unknown; tables in `build/cf-3/judge/`, git-ignored). The first form,
  withdrawn by the ruling: its truncation part gained K1LGQ (window-confirmed by 31 skimmers) on 2026-11-17, as every later form
  does (`main` reported K1L, read whole and joined, in its place). Lower bars, measured with that first form (a contained
  occurrence counting nothing), none gaining a window-confirmed call: a 1x1 bar of 2 on uncontained readings gained 7 generated 1x1
  callers (G6I, I1J, I8Z on the contest, F8L, I0M, K2Z, W4T on its fresh seed) but added 7 misreadings on 2026-11-17 (B4V, N4A, I5E,
  K1I, K2H, N3V, R5I) and K2T, K3Z and W0M (spotted that day) on 2017; a prefix-digit bar of 3, 2 signed, brought back L3I on the
  fresh-seed contest and added P2P, T5E, E4E, E5S, E5E, T3E on the replays; so the bars stay `main`'s. The second form (a contained
  occurrence at 0.5 within 150 Hz; every reading of a word of CW counted, the frame bar 2 points; the join rule): `truncation_s`
  30 s and `contained_weight` 0.75 lost K1LGQ, 600 s changed nothing, 0.25 lost N4N (2017, N2GZ; spotted that day); and it lost
  T2T, N7W and W3P on 2026-11-18 20 m and K4N on 40 m. The review traced those losses to the first retest (a reported fragment
  judged again at any reading of its container anywhere in the band, against every rival present: `contained_weight` 1 lost them
  too), found the frame bar reached by one over of conversation (G5RV G5RV), and a fragment never released when its container
  left. *Taken* (the review's fixes: 10 Hz and the container's own occurrences, the retest only beside the container and only when
  the containment alone makes the fragment fail, a withdrawn container's fragments judged again, frames once per over and two
  overs needed, the join rule dropped, the fixed names of the words of CW dropped; and from the re-review, a call reported on a signed reading not weighed by containment again while it stays reported), `main` to the branch, calls / window-confirmed /
  spotted that day / misread / unknown. No list: 2026-11-17 408 / 172 / 66 / 79 / 91 to 410 / 173 / 66 / 80 / 91; 2017 415 / 200 /
  105 / 53 / 57 to 413 / 200 / 105 / 51 / 57; 2026-11-18 1 187 / 580 / 182 / 244 / 181 to 1 184 / 580 / 182 / 240 / 182, of which its CWT recordings (20 m and 40 m) 1 120 / 564 / 169 / 226 / 161 to 1 117 / 564 / 169 / 222 / 162 and its 80 m (non-CWT) 67 / 16 / 13 / 18 / 20 unchanged. With MASTER.SCP: 2026-11-17 420 / 172 / 72 / 81 / 95 to 421 / 173 / 72 / 81 / 95;
  2017 457 / 219 / 120 / 58 / 60 to 456 / 219 / 120 / 57 / 60; 2026-11-18 1 133 / 572 / 178 / 209 / 174 to 1 134 / 572 / 178 / 209 / 175 (CWT 1 059 / 555 / 163 / 187 / 154 to 1 060 / 555 / 163 / 187 / 155, 80 m 74 / 17 / 15 / 22 / 20 unchanged). Every set together, no list: non-CWT 890 / 388 / 184 / 150 / 168 to 890 / 389 / 184 / 149 / 168, CWT 1 120 / 564 / 169 / 226 / 161 to 1 117 / 564 / 169 / 222 / 162; with MASTER.SCP non-CWT 951 / 408 / 207 / 161 / 175 to 951 / 409 / 207 / 160 / 175, CWT 1 059 / 555 / 163 / 187 / 154 to 1 060 / 555 / 163 / 187 / 155. No window-confirmed call lost on any set, with or without
  the list. Calls changed, no list: 2026-11-17 40 m 12:30Z K1L lost (misread), K1LGQ gained (window-confirmed by 31 skimmers, an
  active license), K1M gained (misread; 4 points, signed, not on `main`'s final list); 20 m 19:00Z K3S gained (misread; a word of CW
  until the owner's ruling, now a 1x1 read three times); 2017 N4I (W3OA), K7D (KC2LRC-1) lost, both misread; 2026-11-18 20 m E5EB, N7W lost (misread), EE5EB (misread) and G5EB (unknown; E5EB held it on `main`) gained; 40 m I7Y, K7S, W1Q lost (misread); 80 m none (T2T and K4N, spotted that day, which the second form lost, are kept; and the re-review's rule keeps K2M on 2017 and W3P and W9G on 2026-11-18 20 m, misread 1x1 calls the review's version withdrew after a signed report, the cost of never withdrawing a signed call by containment alone). With
  MASTER.SCP: 2026-11-17 K1L to K1LGQ and K3S gained; 2017 K7D lost; 2026-11-18 E5EB lost, EE5EB and G5EB gained. Of these, the gear-word removal alone (both evidence
  settings at 0, against `main`): K3S gained on 2026-11-17, with the list too; nothing on 2017, nor on 2026-11-18 (no list there gains or loses a gear word). Report times (`reported_s`)
  of the calls both lists hold: no list, 1 993 of 2 002 unchanged; earlier W3QT (−19.2 s), N4QS (−107.3 s), EE4E (−626.8 s), N3MK (−4.4 s); later N4N (+853.2 s; 2017, spotted that day) and four 1x1 fragments now weighed down, N4E (+944.4 s), W9G (+699.8 s), K0H (+94.2 s), N4F (+56.2 s), all misread; with MASTER.SCP 2 006 of 2 007 unchanged, W3QT −19.2 s. The generated sets (46 logs), no list and with MASTER.SCP: every list's calls `main`'s,
  and with both settings at 0 byte for byte (no list: the contest 1 false, fresh seed 0, strong pairs 1 and 0, crowded 1, 100
  stations 0, G2 0 and 2, H2 2 and 0). The stage's CPU (`kz4ap-calls`, wall time over channel-seconds, up to six replays side by
  side with other programs running): on the 2026-11-18 CWT, 20 m, `main` and the branch (as of the review; the re-review's rule adds a flag test) run side by side at Idle priority, 2.570 and 2.567 ms per channel-second (1 455.0 and 1 453.2 s of wall time); the replays above, under other load, gave the branch 6.25 ms on 20 m, and 0.010 ms on 80 m, against the bar's 40 ms and the goal's 8 ms. *The re-review* (of the review's version): a signed, reported 1x1 was withdrawn by a zero-beat caller containing it (N4A, then KN4ABC 5 Hz off, worked; N4A back only at 98.6 s), hence the signed-report rule (exact form, (a)); its tests are the probes. Its long-over probe (DE DJ5NN at both ends of one over), which it found not reported, reports at 11.8 s here, with the commit it reviewed rebuilt and with this one: its two readings lie 10.5 s apart at the test's 0.1 s a character, two overs by the rule as written, so neither the code nor this description was wrong; the cause of the different result on the re-review's side was not found. A test now holds both sides (10.5 s apart: reported; 7 s apart: not). *Held out, once* (the two 2026-11-19 recordings, both in CWT hours, run after the re-review's fix, to report only; `build/cf-3/heldout3/`, git-ignored), calls / window-confirmed / spotted that day / misread / unknown, `main` to the branch: no list 509 / 261 / 68 / 105 / 75 and with MASTER.SCP 501 / 260 / 69 / 95 / 77, both unchanged, no call changed (the second form had lost N5O, misread). The one new non-CWT recording (40 m, 2026-11-22 16:00Z, a weekend daytime hour) was not run: it has no logged decoder events, the RBN's file of that day is not yet out to judge it by, and its decode would have held the desktop busy while the decode-only sessions were pausing for a busy machine.
- `cq_event_signed` (the review of `calls-list-1`): the CQ and an event word sign the call after them (Role, above). *Measured* at
  bar 8 and signed bar 2, on and off: on the 2026-11-17 and 2017 replays and the generated sets the same calls (4 rows signed now,
  N5ZC, W0ECC, WA3AER on KC2LRC-2 and AB9CA on W3OA, and some rows placed at their signed reading); on the 2026-11-18 CWT W8K
  gained (above), nothing lost. Adopted by the ruling's test: no window-confirmed call lost, no generated false call added. It
  changes every call's signed flag where the words are CQ and an event word, the 1x1's and the cut number's bars among them.
- Short busts (`short-busts-1`, 2026-11-26). *The problem* (checkpoint 5, D1a): 611 likely-false calls against CW Skimmer's 217 on the 23 real recordings, of which a capture–recapture estimate (lf-1's review: per call length L, the share c(L) of our calls the RBN spotted that day but not in the window that CW Skimmer reported too; real misreadings = misreadings both reported / c(L)) puts about 316 busts, 103 of them every three-character misreading (none of which CW Skimmer reported, against 9 of the 17 confirmed). *What the decoder read* around them (the event logs, git-ignored): noise tracks' runs of dits (E5E in 13 recordings, read at up to 18 places in an hour, 10 of 12 readings on 30 m from tracks the judge never proved), a rig's name (K3S, "IM RUNNING A K3S"), a member's number in cut digits (N7N, 979, from an S&P caller at 89 places in the CWT), fragments of longer calls (K2H T, W1Q of W1QK, N4 E of N4KL), pileup garbles (T8Q beside W8BG, K0H beside K0II); the four-character ones mostly ordinary QSO text (K5IU K5IU <AR>, DEKE0N GM), stations the RBN never spots.
  *The pooling rule's mechanism, measured:* 47 of the 103 three-character misreadings and 86 of the 359 four-character ones passed only on readings pooled from several places (their best support at one place below their bar), against 3 of 17 and 27 of 707 confirmed calls. Chance text makes a string at a rate that falls with its noise cost as the model says: over the 23 recordings' unreported three- and four-character candidates (20.95 recording-hours), readings per possible string per recording-hour, binned by Σ ν(c), fit e^(8.92 − 0.993 c) (18 bins, 9 to 18 nats; the model's slope is −1, derived), so λ(c) = e^(8.92 − 0.993 c) / 2 per string per 30 min (`window_s`) over a band, from the fit: 0.49 at 9 nats (E5E's), 0.068 at 11, 0.015 at 12.5, 0.0034 at 14 (about e^(8.23 − c), which gives 0.46, 0.063, 0.014 and 0.0031). Pooled over the band a cheap string reaches a bar of 2 or 3 by chance; at one place, with a band's readings spread over its places, it rarely does. Hence (a): a call judged where it was read, unless its string is rare enough that chance does not pool it. *Measured*, judged by `rbn_judge`: replays of checkpoint 5's logs (34c4ab7's decoder; `build/sb1/`, git-ignored), confirmed / likely false (main's D1a definition) against 1 442 / 611: `pool_min_nats` 11 1 439 / 572, 12.5 1 438 / 535, 13.5 lost SE4E (76 RBN skimmers) and N0TA as well; `dit_run_form` 2 alone 1 442 / 588; `truncation_all` 1 alone 1 442 / 603; `short_points` 4 (a bar raise, not taken) 1 440 / 584. The defaults together: 1 438 / 523, the confirmed calls lost N2E, W8T, EE5T and M7M (1, 2, 1 and 1 RBN skimmers; none in CW Skimmer's list), still 3 recordings under 90% of CW Skimmer's confirmed calls, the capture–recapture busts 316 to 241 (bootstrap over recordings 95% 108 to 414); the generated sets (D1b) unchanged, 1 053 true and 6 false calls of 1 216. On logs decoded again at 04e058e (the farnsworth-1 decoder), main 1 443 / 615 to 1 439 / 518, the same four confirmed calls lost, still 3 recordings under 90%, busts 321 (95% 154 to 532) to 233 (104 to 404). The stage's time (wall time inside its calls, replays side by side on the Linux machine, one thread a process, the 23 real recordings' 4 443 062 channel-seconds): 0.366 to 0.370 ms per channel-second, 0.0007 to 1.53 by recording (the CWT hours highest), against the bar's 40 ms and the goal's 8 ms; the decoder is untouched. Removed on the 04e058e logs: 62 three-character, 36 four-character and 1 five-character likely-false calls (99; E5E on 13 recordings, N7N, K3S, W4A, W4N, W4R, W4T; AC5X, EA6B, KG5VN, WA2S, WD5E, W0MI by truncation), 2 gained (EE0EE, G5VN); 36 other unconfirmed calls removed (EE5E, SE5E, and calls the RBN spotted that day: N9EE, PA3A, K4D, W7A, N4T) and 2 gained. On the 34c4ab7 logs: 59, 29 and 1 removed, 1 gained, 40 other removed. Chosen by those numbers: each rule's likely-false calls removed against the confirmed calls it loses (the coordinator's criteria, with the 90% test and D1b not worse). The thresholds are heuristics, and `pool_min_nats` 12.5 was chosen *in-sample*: on the same 23 recordings, decoded twice, that the results above are reported on, with no held-out recording; the dit run's evidence and the chance-rate fit come from them too. D1b, the only independent set, cannot show the rule's cost (limitations).
- Short busts, continued (`short-busts-2`, 2026-11-26): the index of near variants (`near_candidates`), which changes no rule. *The stage's cost* (`kz4ap-calls --replay`, the 23 real recordings' logs, 4 443 062 channel-seconds, the Linux machine, one thread a process, `main`'s binary and the branch's side by side six at a time, beside other replays of this branch's sweeps, the machine's load 8 to 23 on its 10 cores): the stage's wall time inside its calls 0.673 to 0.056 ms per channel-second (`short-busts-1` measured 0.370 in other conditions), the whole replay process's CPU time (user, `/usr/bin/time`; reading the log included) 0.580 to 0.022 ms per channel-second; on the 40 m CWT of 2026-11-18 1 524.8 to 124.4 s of wall time (1 396.5 to 44.4 s of CPU time), on the 20 m CWT 1 117.2 to 84.5 s (996.9 to 30.1 s), on 80 m 2026-11-19 02:55Z 282.7 to 21.7 s (152.6 to 9.0 s): the index's doing. Against the bar's 40 ms and the goal's 8 ms (real recordings) negligible either way; taken under load, these figures want a measurement on an idle machine (backlog)
- Prefix busts, a merged `$` and answerers' flags (`calls-trunc-1`, 2026-11-28). *The problem* (D1a's CQ test: among calls flagged CQ, our RBN-unconfirmed calls at most CW Skimmer's): over the 25 D1a recordings `main` fda101f had 60, CW Skimmer 5. The owner's blind ear copy of clip set A found among our 50 unconfirmed CQ calls of cq-flag-1's lists 22 real stations (9 answering a CQ, flagged as calling it), 12 busts that are a prefix of the real call, 13 other busts and 3 he could not copy; the diagnosis (`build/earcalls-1/diag-truncated/report.md`, git-ignored) traced the prefix busts to a word space inside a letter-spaced call (7 of 12), joins read before the last letter was decoded (3), a tail lost in a fade (5), a tie given to the earlier call (1) and a `$` for V U (1), and the answerers' flags to the frame reading only the words before the call (TU K0AD TEST W8TDA). *Measured* by `kz4ap-calls --replay`, the Linux machine, one thread a process, no list: D1a over main fda101f's decoder logs (slow-weak-1's D1a logs of the 23 recordings, decoded by that branch's binary built at 84ef0b1, the decoder `main` merged, the later commits adding a variant off, tests and docs; and the two cuts decoded again here at fda101f), judged by `rbn_judge.py` as D1a; D1b over the 46 generated sets decoded at fda101f with `--log`; set A over the logs its clips were cut from (decoder 04e058e). With every new setting at 0 the 96 lists are `main`'s binary's byte for byte. The criterion was written before any D1a result of the branch was read (its text first committed in de9cf79, after the results; decision log, 2026-11-28): a setting that changes calls is on when over the 25 it removes at least 4 likely-false calls per RBN-confirmed call it loses, puts no recording newly under 90% of CW Skimmer's confirmed calls and keeps D1b no worse; one that changes only the flags or first times is on when the calls it takes out of the CQ stratum are RBN-unconfirmed at least half the time. Each alone against `main` (confirmed calls lost / gained; likely-false calls; the CQ stratum's unconfirmed): `join_longest` 4 / 5, 616 to 585, 60 to 57; `extension_ratio` 1 0 / 3, 611, 60; `merged_split` 1 0 / 1 (KC1YVU), 616, 60; `cq_after_call` no call changed, 26 calls out of the CQ stratum, 13 unconfirmed (taken at the threshold exactly, after its one-edit tolerance was added on the same data: 12 of 25, 48%, on the 23 before; the owner's blind set B decides whether it stays). The defaults together against `main` (after the review: the prefix tie off, the CQ rule's word-of-CW fix, which changes no list): calls 3 375 to 3 336, confirmed 1 586 to 1 588 (lost EA1EYL, KZ9V, VE3TNF, KA5IX; gained KC1YVU, WB3DOM, WA5DSS, DL1MDU, W5TEN, W0OPW), likely false 616 to 584; the CQ stratum (flagged / confirmed / unconfirmed / likely false) 904 / 844 / 60 / 38 to 874 / 831 / 43 / 27, CW Skimmer's 718 / 713 / 5 / 2; the lowest recording's ratio of our confirmed calls to CW Skimmer's 0.98 to 0.963 (40 m 2026-11-23 15:00Z), none under 90%; D1b true 1 074 to 1 074, false 4 to 3 (PA8PG, a truncation of the real PA8PGW, gone; CW Skimmer 973 and 9). Leave-one-out from the four call options as first measured, the tie on and the CQ rule off (likely false 585 with all four): without `join_longest` 610, the extension rule 586, the tie 584 (off since the review), the `$` split 586 and KC1YVU lost. Variants beside the defaults: `extension_ratio` 0.5, one confirmed call more and 4 likely-false fewer than 1 (in-sample on the test itself; 1, the derived value, kept); `merged_split` 2, one call more, unconfirmed, not likely false. *Set A by ear, in-sample* (it was the diagnosis's material; the owner's set B, copied blind, is the check), `main`'s stage against the defaults on the same logs (the same with the tie on or off): of the 12 prefix busts 7 no longer listed (N0Z, WB3F, KC1Y, KG5GG, KB8BG, WB0OD, N2E), with the real call listed and flagged in three places (WB3FNJ, KC1YVU, KG5GGI); KB2SE, R7C, K1M, T4J and VE5H stay; of the 13 other busts 2 lose the CQ flag (B0T, B5A); of the 9 answerers 6 lose it (K7DSE, K1RIF, N4JED, W8TDA, NG2H, WA1FCN; W7QDM, WA5YOM, W8EWH keep it); of the 22 real calls and 15 controls none is lost or read as another call, 31 rows byte for byte `main`'s and 6 differing in `cq` alone (the answerers). *Design after results, stated:* the extension rule's points were made band-wide for the fragment after D1b's first replay showed N6RFD and YO1YDE reported (a runner's N6RF D E), and its joins covering the fragment as a whole word left out after the unit tests' S55S OK failed (both before the 25-recording measurement above, after the 23 recordings' first one); the CQ rule's one-edit tolerance for the runner's own call (the 2026-11-19 80 m CWT's R N3SD TEST N3AD, TU UE3KIU CQ CWT VE3KIU) after reading the texts of the confirmed calls it unflagged on the 23 (12 of 25 unconfirmed there). Of the 13 confirmed calls the CQ rule unflags, 11 are on the two 2026-11-18 recordings of CWT sessions (20 m 18:55Z, 40 m 12:54Z), stations that ran and searched: every reading of theirs flagged CQ had another call before the keyword (K4GM: CQ N3QE TEST K4GM); the RBN confirms the station, not the reading. *CPU:* the stage's time (`kz4ap-calls`'s steady-clock wall time on its one thread, not thread CPU) over the 25 replays 82.6 s to 74.4 s, 0.0141 to 0.0127 ms per channel-second (real recordings, the Linux machine, one thread a process, 8 replays at once): fewer joined readings.
- Busts at the level of Morse elements (`calls-elem-1`, 2026-11-28). *The problem:* D1a's CQ test over the 25 at `main` f8593c2, 43 RBN-unconfirmed calls flagged CQ against CW Skimmer's 5; the diagnosis of set A's other busts (Exact form). *Measured* as for `calls-trunc-1` (the same 96 logs; `kz4ap-calls --replay`, the Linux machine, one thread a process, no list; `rbn_judge.py`; with every new setting at 0 the 96 lists are `main`'s byte for byte). The criterion, committed before any measurement (ec6a40d; decision log): as `calls-trunc-1`'s, and the element relation fixed from readings before D1a's replays were run (bfc82a6). Each alone against `main` (confirmed calls lost / gained, gross; likely-false calls; the CQ stratum flagged / confirmed / unconfirmed / likely false): `element_ratio` 1: 0 / 1 (S51B), 584 to 567, 874 / 831 / 43 / 27 to 865 / 831 / 34 / 18; calls 3 336 to 3 317, 21 lost (17 likely false; W3E, M1X, HB9D spotted by the RBN that day outside the window; CN8O unknown) and 2 gained; lowest ratio of our confirmed calls to CW Skimmer's 0.963 unchanged, none under 90%; D1b 1 074 true and 3 false, unchanged: taken. *After the review's fix* (a variant pair held at no less than its own need; f17b622), re-measured against `main`: `element_ratio` 1, 0 / 1 (S51B), likely false 584 to 568, the CQ stratum 874 / 831 / 43 / 27 to 865 / 831 / 34 / 18; calls 3 336 to 3 319, 19 removed (the fix gave back WB2M, likely false, and CN8O, unknown); lowest ratio 0.963, none under 90%; D1b unchanged: still taken. *D1a's CQ test still fails:* 34 against CW Skimmer's 5 (likely false 18 against 2). Of the 34, 15 are set A clips the owner judged real by ear (11 real stations, WA5YOM answering, KB8BGU the full call of a bust) or judged real by the diagnosis (N5ER, KA5IXE): in-sample, but the unconfirmed count is not a count of false calls. *Set A by ear, in-sample* (the owner's set B, copied blind, is the check), `main` against the default: of the 11 true other busts, 6 leave the list (W5E, N7V, B0T, EA3U, B1A, OE5T), 5 of them flagged CQ before, so 5 of the 9 flagged leave the CQ stratum; C9GNN (A011, a consistent misreading), HA8A and W6SN (rows from other places, A038, A042), M6PU (its real call 1.25 points) stay flagged; B5A (an element added) stays, unflagged. Also gone: the prefix bust T4J (NA4J with N and A's dot lost); K1M and the uncopyable N7M, gone before the review's fix, are listed again after it. Of the 22 real calls and the controls none is lost or changed: their 39 rows byte for byte `main`'s; NA4W, which the diagnosis found inside NA4J, keeps its row; likely reason, not traced: NA4J's readings lie on tracks up to 23 Hz apart, and those within 10 Hz of NA4W's place are fewer than NA4W's 15 readings over the band (5 of them 7 to 18 kHz away; set A's readings). *CPU:* the stage over the 25 D1a replays, after the review's fix, 77.0 s to 135.5 s, 0.0132 to 0.0232 ms per channel-second (real recordings, the Linux machine, one thread a process, 9 replays at once; before the fix 0.0129 to 0.0227 at 8 at once): the carrier candidates compared.
- The CQ stratum's busts (`cq-false-1`, 2026-11-28). *The problem:* D1a's RBN part by judges-1's judges (`training/kz4ap_proto/false_calls.py`, census weighting): our 865 CQ-flagged calls over the 25 D1a recordings, 8 judged false and 4 unjudged, corrected false share (unjudged left out) 0.0123, against CW Skimmer's 718, 3 and 0.0041 (difference 0.0084, 95% band 0.0048-0.0117). *The diagnosis* (the reading log and fda101f's event logs): W8U for W8UE and N0Z for N0ZT (the E or T read inside the word in most transmissions, the shorter also stripped from each: W8U 4 + 8 × 0.5 = 8 points against W8UE's 8, the tie to the later-made reading); NC4R for NC4RT and SM5AC for SM5ACT (the longer read once); F6H for F6HAA (its AA read as the prosign `<AA>` run onto the call); M1A, SD1A's call garbled where he runs; KB2SE for KB2SER (set A's A014, a letter-spaced call read before its last letter); W2L for W2LCK (CK read CQ, split off as a keyword); HK3ZZK and SA8JV pooled from one reading at each of two or three places; AA2IA and KB8BGU real by the owner's ear (A018; A041's KB8BGU). Set A's two answerers still flagged, N5ER and WA5YOM, were read after a CQ or TEST at a place where the runner had called CQ within the minute. *Measured* by `kz4ap-calls --replay` (the Linux machine, one thread a process, no list) over fda101f's D1a logs, set A's logs (decoder 04e058e) and D1b's 46 generated sets as `gen-calls-2` regenerated them (decoder e48a4c3), judged by judges-1's pipeline unchanged (main's lists and judged table reproduced byte for byte first). The criterion, committed before any measurement (decision log, 2026-11-28): a setting that changes calls is on when, alone against main, the RBN part's judged-false plus unjudged calls are fewer and its corrected share lower, and nothing is worse: RBN-confirmed calls (1 589) and the lowest recording's ratio to CW Skimmer's (none newly under 90%), all calls' judged-false plus unjudged and corrected share, D1b's true and false calls (1 090, 2), set A's answerers flagged (2); a flag-only setting needs the first, fewer of the calls it unflags CQ-tagged by CW Skimmer than not, no real non-answering station of set A unflagged, and the answerers part. Results (RBN part calls, false, unjudged, corrected share with its 95% band; all calls' false + unjudged and corrected share; confirmed): main 865, 8, 4, 0.0123 (0.0088-0.0156); 361, 0.0582; 1 589. `extension_tiny_tail` 865, 6, 4, 0.0100 (0.0066-0.0132); 357, 0.0574; 1 591; it changes 6 rows of 4 recordings: W8U to W8UE and N0Z to N0ZT (both RBN-confirmed, flagged CQ), IK1EQ (confirmed) and K1EQE (false) to IK1EQE (confirmed), JA2UJ (unjudged) to JA2UJI (real by another judge); lowest ratio 0.963 as before; D1b, set A's flags and every generated list unchanged (it fires on no generated set). Passes: on (at the ratio of 1 then; below). The six rows are of the final lists; at the ratio of 1 the option also moved two reports, W1AW's (20 m 2026-11-24 17:00Z, held by W1AWT, two words against its two clean: 3 032.0 s to 3 114.9 s) and N2ESE's (40 m 2026-11-17 12:30Z, 2 248.5 s to 1 872.9 s), and the withdrawals per recording (5 up by one, N2GZ and 40 m 2026-11-17 12:30Z down by one and two; 240 in all either way). *A change after the measurement* (the review of `cq-false-1`, the coordinator's ruling): `extension_tiny_ratio`, 2, a heuristic fixed before it was measured, after the review showed a stray glued on as often as the call is read clean taking the row at 1 (three made-up cases, now tests, and W1AW). At 2 (before at 1 / after): RBN part 865, 6, 4, 0.0100 (0.0066-0.0132) / 865, 7, 4, 0.0115 (0.0083-0.0146); all calls 357, 0.0574 / 360, 0.0579 (0.0281-0.1037); confirmed 1 591 / 1 590; of the six rows only W8U to W8UE stays (W8UE 8 words against W8U's 4 of its own): N0Z (N0ZT 3 against 2), IK1EQ and K1EQE, JA2UJ are main's again, and no report moves (W1AW at 3 032.0 s, N2ESE at 2 248.5 s), withdrawals 240 to 239 (N2GZ 8 to 7); lowest ratio 0.963, D1b (1 090 / 2, every generated list main's), set A's flags (2 answerers on the D1a lists, 5 on set A's own logs) as main's: it still passes the criterion against main. The smallest ratio keeping all six rows is 1 (IK1EQE and JA2UJI change at no ratio from 1.01 to 1.49 measured; they are equal counts), which does not keep the real call at equal counts. *Chosen after that measurement* (the coordinator's ruling, post hoc): 1.5, `covers_own_points`'s value, the default, since any ratio above 1 keeps the real call at equal counts and 2 lost N0ZT (3 against 2); its gain over 2 is one call. At 1.5: RBN part 865, 6, 4, 0.0100 (0.0066-0.0132); all calls 359, 0.0576 (0.0276-0.1036); confirmed 1 591; the rows W8U to W8UE and N0Z to N0ZT only (IK1EQ, K1EQE and JA2UJ as main's), no report time moved (W1AW at 3 032.0 s, N2ESE at 2 248.5 s), withdrawals 240 (N2GZ 8 to 7, 80 m 2026-11-25 2 to 3); lowest ratio 0.963; D1b 1 090 / 2 with every generated list main's; set A's flags as main's. The result at the defaults: RBN part ours 0.0100 (0.0066-0.0132) against CW Skimmer's 0.0041 (0.0033-0.0042), difference 0.0060 (0.0026-0.0093); all calls 0.0576 against 0.0315 (0.0136-0.0705), difference 0.0245 (-0.0218-0.0750). *CPU:* the stage's time, `kz4ap-calls`'s steady-clock wall time around its calls on the replay's one thread (not thread CPU), over the 25 replays: 132.7 s at main's defaults (4 replays at once) against 135.5 s at the new ones (ratio 1.5), 134.7 s at 2 and 134.2 s at 1 (8 at once), 0.0227 against 0.0232, 0.0231 and 0.0230 ms per channel-second (real recordings, the Linux machine, one thread a process): within the spread between runs (the same binary twice measured 131.3 and 143.1 s at 8 at once).
- The CQ stratum's busts, continued (`cq-false-2`, 2026-11-28). *The problem:* after `cq-false-1`, our 865 CQ-flagged calls over the 25 D1a recordings had 6 judged false and 4 unjudged, corrected share 0.0100 (0.0066-0.0132) against CW Skimmer's 0.0041; the diagnosis of the ten (`cq-false-1`'s, above) named mechanisms, and each option is one mechanism, tested on made-up calls, not fit to a call. *Measured* as for `cq-false-1` (the same logs and judges; main 72bcef1's lists, readings and judged table reproduced byte for byte first, and every option at 0 gives main's 96 lists byte for byte). The criterion, committed before any measurement (decision log, 2026-11-28, commit 3b208cb): `cq-false-1`'s against main (RBN part: judged false + unjudged under 10 and the corrected share under 0.0100; confirmed calls 1 591, none newly under 90% of CW Skimmer's; all calls not over 359 and 0.0576; D1b 1 090 true, 2 false; set A's answerers 2), report times moved listed. Results (RBN part calls, false, unjudged, corrected share and its 95% band; all calls' false + unjudged and corrected share; confirmed): main 865, 6, 4, 0.0100 (0.0066-0.0132); 359, 0.0576; 1 591. `pair_copies` (before the bound of one over) 863, 5, 4, 0.0082 (0.0054-0.0110); 359, 0.0570; 1 591: NC4R (false) out, K1EQE (false) and IK1EQ (confirmed) to IK1EQE (confirmed), KA1R, KA1Z and W6SN (real by a judge, unspotted; set A's A042 W6SN is false by the owner's ear) out, K2OID (real) and K3ZGA and VE3GSS (unjudged) in; 205 rows' counts or points up by paired readings: passes. The ShortBusts tests then showed a track's text read in turn pairing words 20 s apart (WB4HR beside WB4HRL in another over), and the pair was bounded to one over (`pair_max_gap_spaces`, `cq_max_gap_spaces`'s 10 word spaces, reused); with that bound W6SN stays and K3ZGA is not added. D1b: 1 090 true and 2 false under every option; `pair_copies` changes 3 generated lists, all true calls: 33 rows' counts and points up, and OH5F and JA3MO reported again 27 to 28 s later. The rows over the 25 against main, before the review, with `tail_pool` on: NC4R and SM5AC (false) out; K1EQE (false) and IK1EQ to IK1EQE; KA1R and KA1Z (real by a judge) out; K2OID (real) and VE3GSS (unjudged) in; first reports moved: KC1YVU −1.2 s, K7GT −0.8 s, N4DXI −4.9 s, K0TF +4.8 s, KN3A +5.1 s, KD1CT +6.9 s, WJ0T +10.7 s, W3MA +21.9 s, ON7PQ −103.7 s, K5LZD −125.8 s (earlier: paired readings) and W4AG +2 725.9 s (a withdrawal and a second report, below); withdrawals 240 to 239. *CPU:* the stage's time (`kz4ap-calls`'s steady-clock wall time on the replay's one thread) over the 25 replays, 4 at once, alternately twice: main 131.1 and 131.7 s, the new defaults 139.4 and 138.5 s; 0.0225 and 0.0226 against 0.0239 and 0.0237 ms per channel-second (real recordings, the Linux machine, one thread a process): about 6% more, the paired readings and the tails' lookups.
- The review of `cq-false-2` (2026-11-29; the coordinator's rulings). *The defect:* the pair reading paired one longer copy with both short copies beside it: DE K3XY K3XYN K3XY K and DE K3XY K3XY K reported K3XYN (false) at 1 + 0.5 + 0.5 = 2 points and lost K3XY. *The rulings, built after that finding:* one partner per longer copy, none with the same short copy on both sides of it, none for a longer copy with a sign-off glued on (KA1RXK); `pair_max_gap_spaces` its own setting (10, not read from `cq_max_gap_spaces`); tests for each guard, each failing without it (mutated one at a time on the Linux machine). *Re-measured* against the same criterion, the final binary (2036101): all options at 0 give main's 96 lists and the D1a reading logs byte for byte (`cmp`). `pair_copies` alone 864, 5, 4, 0.0093 (0.0062-0.0123), difference 0.0053 (0.0022-0.0084); 359, 0.0574; 1 591 (NC4R out, KA1Z out, K2OID and VE3GSS in): passes. Both (the defaults then, with `tail_pool`): 863, 4, 4, 0.0085 (0.0057-0.0114), difference to CW Skimmer 0.0046 (0.0017-0.0074); 358, 0.0572 (0.0272-0.1031), difference 0.0241 (-0.0223-0.0745); 1 591; lowest ratio 0.963; D1b true and false counts unchanged (1 090, 2); set A's answerers 2 on the D1a lists, 5 on its logs; each passes against the other alone (`tail_pool` on top of `pair_copies`: 9 to 8 and 0.0093 to 0.0085, 359 to 358 and 0.0574 to 0.0572; `pair_copies` on top of `tail_pool`: 9 to 8, 0.0093 to 0.0085, 358 and 0.0575 to 0.0572). Rows against main: NC4R and SM5AC (false; SM5AC by `tail_pool`) out; KA1Z out (its readings are KA1ZE's stripped ones, and KA1ZE is RBN-confirmed and in MASTER.SCP: likely KA1ZE's truncation, though a judge calls it real); K2OID (real) and VE3GSS (unjudged) in; with the guards IK1EQ, K1EQE and KA1R are main's again. Report times moved: K7GT −0.8 s, N4DXI −4.9 s, K0TF +4.8 s, KN3A +5.1 s, KD1CT +6.9 s, WJ0T +10.7 s, W3MA +21.9 s, ON7PQ −103.7 s, K5LZD −125.8 s; and W4AG withdrawn (limitations). Withdrawals, logged at the stage's calls (`kz4ap-calls --withdrawals`, each row leaving the list; a row withdrawn and reported again within one call is not seen, so the totals are below the stage's own count): over the 25, main 194 (21 of RBN-confirmed calls, 9 of calls real by another judge), the defaults 191 (22: W4AG added; 8: KA1Z's gone); on D1b the same 5 in both, and no true call withdrawn that main keeps (OH5F's and JA3MO's withdrawals before the guards are gone): 27 true calls' counts and points up on 3 generated lists, no report time moved. *In-sample:* both options were built from the false calls they remove on the 25 (NC4R, SM5AC); `tail_pool` fired on one row anywhere measured and on nothing out of sample; `pair_copies`' only out-of-sample firings, 3 D1b lists, touch true calls only; NC4R goes at exact equality (1.5 ≥ 1.5 × 1).

**Variants removed (`call-prune-1`, 2026-11-29).** The owner asked: "How many 'one-off' rules do we have to identify callsigns?" The
settings that were off by default, with their code, `kz4ap-calls --set` names and tests, were removed: `skip_neighbors_text` and
`neighbor_twin_s`, `known_margin_nats`, `pool_min_chars` (its default 0 never bound: every call has at least 0 characters),
`established_ratio`, `established_hz` and `established_kinds`, `repeat_span_s`, `unproven_takes_back`, `cheap_bare_nats` and
`cheap_bare_points`, `frame_buffer_chars`, `cq_garbled`, `cq_exchange_rule`, `join_reread`, `prefix_tie_longer`, the four
`cq_lookback_*` settings, `row_flags_supported`, `element_added`, `pool_min_place`, `element_max_lost` and `element_short_ratio`,
`prosign_split`, `cq_owner_hz` and `cq_owner_s`, `head_ratio`, `cq_place_points` and `cq_place_repeats`, and the matching
`ReadOptions` fields. So were the six loose-frame kinds of `frames-1` (`frame_near_keyword`, `frame_gap`, `frame_fragment`,
`frame_pair`, `frame_exchange`, `frame_sign_off`), `loose_frames`, `CallReading::loose_frame`, `near_cq`, `near_de`, `near_test`
and `morse_near`, and the reading log's column `loose_frame`: on by default, they changed no list while `points_framed` equals
`points_bare`, the one bar that read them apart (a cheap call's bare bar) being gone. So was `tail_pool`, on until then: built in-sample from SM5AC, on the 2026-11-28 CQ WW recording none of the
rules was tuned on (`oos-1`) it changed no row of the list (only the withdrawal log: R5Q and SV1M withdrawn, SV1MT's withdrawal at
2 914.0 s against 2 929.0 s). Measured (`call-prune-1`, `kz4ap-calls --replay`): `main` 48d00ae with `tail_pool` 0 and the branch at its
defaults give byte-identical call lists, withdrawal logs and candidate lists, and reading logs identical once the reference's
column `loose_frame` is cut out, on the 25 D1a recordings' logs (no list,
and with MASTER.SCP), the CQ WW recording's log, set A's logs and D1b's 46 generated sets; against `main`'s own defaults the branch
differs only by `tail_pool`'s firings: SM5AC listed again on 40 m 2026-11-19 06:54Z (no list and with MASTER.SCP), one withdrawal
moved on 40 m 2026-11-18 12:54Z (K4PE, 1 092.0 s to 1 144.0 s), WM3O first reported at 1 095.8 s against 2 287.6 s on set A's log
of 40 m 2026-11-24 21:00Z, and the CQ WW withdrawals above; D1b unchanged. Each removed setting's code, tests, exact form and
measurements remain on `main` 48d00ae (this appendix there; `docs/decision-log.md`); a variant brought back is restored from there.

**Rules removed (`call-prune-2`, 2026-11-29).** The owner's question again. `ablate-1` (`main` 1159317, `kz4ap-calls --replay`, each
default-on rule off alone, no list, over D1a's 25 logs, the out-of-sample CQ WW log and D1b's 46 generated sets, judged by `oos-1`'s
pipeline; `build/ablate-1/`, git-ignored) found ten that changed no reported call or verdict. Six were removed with their code
paths, `--set` names and tests, the code left at each off value: `doubled_is_framed`, `flat_stripped`, `cw_word_evidence` (with
`cw_word_frame_overs` and `over_gap_s`), `withdraw_own_place` (read only with `pool_places` 0), `named_listed_only` and the
segmentation's `ambiguous_sign_off`; `CallReading::doubled` and `qso_frame` stay for the reading log. Four stay, their premise
failed (the coordinator's rulings): `joined_covers` (with MASTER.SCP, off lost KA1CPR, KB2SER, W4GDX and N0ANE, called real, to
listed fragments), `x_as_tu` (off, the bust XW3RJ replaced W3RJ on the 2026-11-18 CWT), `cq_event_signed` (it sets the signed flag)
and the segmentation's `ambiguous_repeat` (off, set A's log listed W7Q, never issued, the case it was made for). Measured
(`call-prune-2`): `main` 1159317 with the six off and the branch give byte-identical lists, withdrawal, candidate and reading logs
on D1a (no list and MASTER.SCP), CQ WW, set A and D1b. The one difference from `main`'s defaults: with MASTER.SCP 254 listed calls
are reported 1.5 to 9.7 s later (median 3.0 s), a listed call sent twice now needing its second copy (2 points bare against 1
framed). With `x_as_tu` on and `flat_stripped` gone, a listed twin stripped of an X weighs triple (limitations). The code, tests,
exact forms and measurements remain on `main` 1159317.

**Final reports and holds (`final-reports-1`, 2026-12-04).** No withdrawal is the owner's ruling. The holds were chosen on D1a's 23 recordings by `false-calls-1`'s criterion, V = false calls removed − 2 × RBN-confirmed calls lost − 0.5 × calls real by the other judges lost, a real call first shown more than 60 s after `main`'s first report or CW Skimmer's first spot counted lost (the owner's ruling, 2026-12-03), every call ever shown counted (the live record, `kz4ap-calls --row-events`); 34 settings in 39 replays of the 33 logs, the held-out 10 recordings a check that V not be negative. What had withdrawn `main`'s false calls (D1a / held out): the tie rule 24 / 13 (the call's next copy read clean a word later, shown a median 5 s), one edit 13 / 10, the element rule 9 / 7, the extension rule 7 / 5, others 13 / 6; the same rules withdrew 137 real calls (one edit 38, the tie rule 31, two edits 30, prefix 17, element 10, extension 4, containment 4), so a hold by a rule turns as many real calls into unshown or late ones as false ones into unshown ones, except where the rule is mostly right: hence the copies hold (the tie rule's false calls had a median 1 point at their place, its real ones 2; measured) and the carrier holds (16 false against 7 real withdrawn by those rules on D1a), and no hold by one edit (V −11.5 at 20 s), two edits, prefix or containment. `hold_copies` 2: one copy and the word space after it is about 1.2 copies at 5 to 7 characters a call (derived), 2 a heuristic margin (1.5, 2 and 3 measured alike). The carrier holds' 20 s: 20, 30 and 45 s measured alike, 10 s less; in seconds, not dits, since they wait for the rival station's next over on the carrier, set by the operators' turn-taking (`main` withdrew by those rules a median 11 s and 82 s after the report). `hold_reach` 1 (one whole-word reading, the rival's next): the rules' exact test, 1 and 1.5 alike on D1a (V +8.5), 0.5 and 2 less; a test by the longer call's points alone (`hold_carrier_points` 1, 1.5, 2: V +8.0, +4.5, +3.5) not taken. At the defaults against `main`'s withdrawing rule: D1a 3 197 calls shown against 3 213, 136 judged false against 151, real calls lost 289 against 282 (V +8.5); held out 1 481 against 1 487, 90 against 94, 121 against 120 (V +3.5); D1b's generated sets unchanged; first reports later than `main`'s by a median 5 s (90th percentile 14 s); the stage's CPU unchanged (0.0725 ms per channel-second, real recordings, Linux build server, one thread). Every count: `docs/decision-log.md`, 2026-12-04.

**Strictness (`strictness-1`, 2026-12-04).** One knob over every general bar, because setting only the framed bar (S on `points_framed`) or only the bare ones (`points_bare`, `points_named`) gave a worse curve on D1a (framed only at 4: 1 389 RBN-confirmed calls with 115 judged false; every bar at 3: 1 364 with 44), and the bare-only family leaves calls flagged CQ unchanged. `settle_s` is not part of it (5 s at S = 3 kept confirmed and false calls level and moved the median latency from +11.4 to +6.5 s, but raised the CQ calls the RBN did not confirm from 22 to 25: a separate question). The listed bars' cap at S is the review's fix (a listed bare call needed 2 against an unlisted call's 1.5). The default, 2 at first, changed nothing (the 33 logs' lists and row events byte for byte). Since `strictness-default-3` (2026-12-05) it is 3, the owner's choice from the measured curve: the general bars' own defaults are 3, and the default gives `--strictness 3`'s lists, readings and row events byte for byte (the 33 logs, the two W1AW spans and D1b's 46 sets). The measured curve, S from 1.5 to 5, is in the checkpoint 6 results record (`docs/plans/2026-12-04-checkpoint-6-results.md`).

**Busts over the band (`false-calls-1`, 2026-12-03), off.** Chosen on D1a before the owner's rulings: ratio 15 of 3, 5, 7, 10, 15, 20, 30 (V 8.0 at 15; held out +1.0), 8 places of 0, 4, 8 (0 lost K8RL, K5KV and other runners' neighbors and delayed K0FX 282 s), the element relation over any one edit (which lost N3AM, N2YC, S53K beside N3AD, N2YO, S53R); `band_variant_min_points` 4 never bound. Turned off when a report became final: 7 of its 16 false calls removed had been shown live first, and its holds delayed or took off real calls (AE2T shown from 22 to 2 740 s, then withdrawn). `band_coincide_share` is unmeasured.

**Reported calls shown as words (`word-gap-2`, 2026-12-02).** The owner: "I'm just worried a listener/user might get confused if they see a call reported but can never find it in any of the printed text". The spans were chosen over the decoder's guard (`word_space_call_guard`, A.8e), which leaves calls joined across spaces unfound; with them the shown text's CER with spaces on the detector's path read G2 0.0302 to 0.0232 and the receiver set's seed 2 0.2358 to 0.2290 (`kz4ap-calls`' text). The spans' cost follows what changes: on the review's replay (40 m 2026-11-18, 4 200 s, 431 calls, Linux build server) the span handout took 0.38 s, the repaints 5.1 s, the worst GUI tick 3.2 ms. `kSpanHorizonS` 1 800 s: a heuristic, about a row's 4 000 symbols.
- A call read only once, anywhere in the band, is not reported without a list: that is the rule (since `rob-1` named or not; before it, named words passed alone). On W3OA, of the 13 calls CW Skimmer lists that the RBN confirms and `main` (d44c7d6) did not, 5 were read as one transmission (K5LN after a fragment 5LN, N4KGL and NZ9Z signing, VE3KP bare, KQ2M on two tracks at once), W0OPW twice as joined letters (1.5 points), K9BGL glued to itself (two readings since `rob-1`), and 5 were never read whole (weak or garbled text: N0AIS as N0AI and 0AIS); CW Skimmer read both repeats where our decoder read one. Reading a fragment beside a whole call (5LN K5LN) as a repeat was tried and dropped (A.12, `rob-1`). On the generated contest it is not the largest loss of callers: of the 78 lost before the rules below (review 5), 45 were never decoded, every one overlapped by a keying station within 150 Hz over at least 30% of its bursts, and 33 were read: 28 once, 1 at 1.5 points, 4 refused before the evidence (SM5NU; N9AZ, EA7UPZ, KB8AKK glued inside a word). The generator's callers key at random over the runner and each other, where a real caller waits his turn, so this overlap is likely overstated (conjecture).
- Since `rob-1` a word named once does not pass without a list: a caller whose own signal is never read loses his row (the contest 221 to 210 true calls; on the four 2017 recordings 18 confirmed calls and 36 the RBN spotted elsewhere that day, nearly all real callers). With `points_named` 1, as before, a misread call before 5NN was listed: most of the false calls the rules gained on the contest (6 of 7), and about half the misreadings on the 2017 recordings without a list. A row reached by naming shows the namer's frequency. With a list an unlisted caller named once is lost, as is one not on the list at all (the contest with a list of none of its callers: 206 true calls against 216).
- Withdrawal (with `final_reports` 0) judged at a loser's last reading (stage-aging): a misreading reported early stays when its true call comes more than `window_s` after its last reading, and a reported call that survives a defeat once cannot leave later, since a rival's support at that time only falls as its old occurrences age out.
- Pooled points let a misreading the decoder makes the same way at several places through, where only one place's points would not: on real30 (30 min of real 40 m) K0HBN and K6QO, misreadings of IK0HBN and IK6QOP that drop the I, come back to the list (the withdrawal at one place, `withdraw_own_place`, had taken them off), as do IK0I and K6T. Without a list the arbitration cannot tell which of two near calls is the station when both are read often (backlog: spellings of one station).
- The segmentation (`segment_joined`, on by default): W7Q (never issued), KW7Q with its K read as a keyword (W7Q K W7Q), is gone
  since `call-form-1` (`ambiguous_repeat`), at a cost: a call sent twice with a K between whose K joins it to a call (K8DXKK8DX:
  KK8DX) gains nothing from its repeat; the alternatives do not touch a K before a call. The RBN cannot judge the variant's
  gains (it spots stations calling CQ), and an active license is weak evidence (38.1% of one-edit garbles of confirmed US calls are
  active). A call ending in K beside a sign-off is a choice the lengths' shares and the K's bigram
  make by fractions of a nat (K8DX K over K8DXK by 0.2 nats), and the RBN's skimmers split the same way (K9IHK and K9IH, WA5DTK and
  WA5DT; AK4JK read as AK4J K); a stray E or I behind a call after DE is taken into it (WN4ATI, W3QRE), since a fifth character costs
  less than a stray; a call before DE with nothing after it is not believed (N5JJ DE ...); a repeat with a garbled copy (K3BFQK3BF)
  does not count, nor a single copy with two strays behind (AB9CAEE, read 19 times; refused by its form since `call-form-1`); a single copy after DE is believed on 2.77 nats
  alone, so the stage's two points are what keeps a call's form after a chance DE in noise off the list; the keyword shares come from
  two days' text, one mostly a contest, and the noise model is not measured. A run of copies side by side that is a phase of
  periodic text (a grid square sent over and over: EL98EL98EL98 cuts as E L98E L98E L98) is refused only when its word has a
  character on both sides of it; a shifted phase that starts or ends its word (L98EL98EL98, the last copy cut short) is still read
  as a call repeated, since a real call sent again is the same there (GEHKE2EHKE2EH, KE2EH confirmed, the H before a garbled
  copy's tail). A garbled middle copy (K1ABCK1ABK1ABC) gives the shorter call twice (K1AB), not the call: no repeat within one edit.
- Call forms (`call-form-1`): only the United States' national rules are taken, since only the FCC's file proves a rule against
  every call issued; other administrations' suffix rules (the UK's, Spain's) are not, so a string of three letters after its digit that
  breaks another country's rules (GA5NNO) passes. A run of dots read as a whole word (SH5SHI, three times on 20 m, 2026-11-17) has a real call's form, and real calls of
  dots alone exist (EE5E and SE5S, listed and spotted), so no form rule refuses it. A joined phase at the call's own period (EN5X
  in N5 X E N5 X E, FK0X in K 0 X F K 0 X) is not refused. A call that repeats within itself (9A9A, 9K9K, 4K4K, 3Z3Z; 11 in
  MASTER.SCP) is refused when read joined (9 A9A) by `joined_periodic`, though not as a whole word. Without a list, a real
  call of four letters after its digit (Australia's foundation calls, VK3FABC; Japan's specials, 8N3ACAF) needs its bar since
  `calls-list-1` (4 points, 3 signed; before it, it was not reported).
- Call forms (`call-form-2`), reported from a list only until `calls-list-1`, so lost without one then; since, each needs its bar
  unlisted (4 points, 3 signed; next items): a call whose only digit is its prefix's (C6AGU, E7DX; the
  RBN spots many that MASTER.SCP lacks, C8K, E6DX, T2DE, A6BB, T7LW), the active US licenses that are words of CW (K1EL, K5NN, K9AY,
  N1MM, N5NN, W2DU, W8JK; MASTER.SCP holds K9AY and N1MM), and every call of one or two letters before 5NN (the FCC's file holds 18
  active: AA5NN, KE5NN, NN5NN, W5NN and others; MASTER.SCP 5: DJ5NN, DM5NN, NA5NN, NR5NN, W5NN). With a list, a fragment of a longer
  call that is a listed prefix-digit call is reported (E7A, from K E 7AE O, KE7AEO, on 40 m, 2026-11-17). On a slash with a call on
  both sides and no list to tell, the left is taken unless it alone is a location form, so a call of a non-US series with one letter
  after its digit (DL1A, 9A1A) beside another call is taken for a location (DL1A/W1AW gives W1AW), and a US call of four characters
  or a 1x1 written first (KH6A/W1AW, K1A/W1AW) is taken as the base.
  The derived rules hold as of their sources' dates: a new US call system or a new half series needs the code changed.
- Arbitration (`call-arb-1`): only a fragment that is a whole word starting a joined reading is covered, so a fragment read joined
  itself or glued (K 1L GQ, N 2E DD, W 1B HC, DEK4VR T) still beats its call (K1L, N2E, W1B, WA5D on the 2026-11 recordings). A real
  call followed by a stray letter (W1AW T K, three times) keeps its transmissions while the longer call has under
  `covers_own_points` (1.5) of its own at the place: one whole word of W1AWT elsewhere (QRZ W1AWT, 50 Hz away) does not take them
  (the reviewer's probe, a test); two such words, or a whole one and a joined one, do, and the longer call is then listed. An X before a call that is the call's own (XE2ABC) gives a stripped twin (E2ABC) at half its points, which weighs
  triple if the twin is listed (a test: four CQ XF4ABC XF4ABC K, F4ABC listed, give F4ABC's row; `flat_stripped`, which counted such
  readings once, was removed in `call-prune-2`, changing no list on D1a with MASTER.SCP or without); other keywords run together
  (DE before a call reads B: BW3RJ) are not read. A listed call read only stripped of a stray E, T or I (EM2E: M2E) still weighs
  triple against the word it came from (making it flat lost M2E, listed and spotted that day, on 2026-11-18).
- Short calls and cut numbers (`call-short-1`): a real 1x1 heard only bare (a contest's caller who never signs, the generated contest's I1J, G6I, K2Z) needs three readings where another call needs two; the generator draws 8.6% to 12.5% of its stations in that form against 0.63% to 0.73% of spotted calls, so its loss there (7 of 59 such callers on the two contests) overstates a real band's. A signed reading is the Role rule's: CWT was not among its keywords, so CQ CWT W8K was bare; since the review of `calls-list-1` CQ and an event word sign the call (`cq_event_signed`), so CQ CWT W8K is signed and W8K, the RBN's own misreading on W8CAR's frequency, is listed on 2026-11-18. A real call of a cut number's shape outside 9A, 7N and 8N (4A7A, 7A1A, 5N7Q; 40 in MASTER.SCP), off the list and heard only bare, needs 5 points in 30 min (a running station reaches that, a caller seldom does), and a CWT runner's own number, sent in every exchange, passes the bar as a call would (12 on the 2026-11-18 CWT: 2T7A, 3N7N, 4T2A); telling them apart would take the exchange's context (a name before the number), which the stage does not read. Fragments of a longer call that are not of three characters (MO0M, OQ0MM) and a CWT number run onto a name in another shape (A78JIM: Qatar's A7, then 8) are not touched.
- The four forms' bars (`calls-list-1`): unlisted, a real call of these forms heard only bare (a caller who never signs) needs 4
  points in 30 min, where another call needs 2, or 3 with a signed reading, where another needs 2; one read only joined or stripped
  (a special call sent with spaces, W 100 AW) is never reported. So too, a low-severity case: the segmentation's alternatives for a
  last E, I or K it cannot place (`segment_alternatives`) are both Stripped readings, so for a call of these forms off the list both
  are dropped and the word gives nothing, where an ordinary call gets 0.5 point from each. Every keyword before 5NN (the 24 strings of
  the report test, among them K5NN, an active US license, and the forms of Scotland, Estonia, Slovakia and Ukraine, GM5NN, ES5NN,
  OM5NN, UR5NN) needs a signed reading unlisted: a CQ, DE or K beside it, or CQ and an event word (CQ CWT K5NN); a station of that
  form only calling others bare is never reported. A junk word read often passes any bar (D4Y, 44 whole words on 20 m, 2026-11-17;
  A2EW, 9), as does a CWT runner's number that starts with a 1, sent A, and so has the prefix-digit form (A7TA, 1701, 71 readings),
  as the cut-shaped numbers do. Since the review of `calls-form-3` the names of rigs, antennas and software (G5RV, N1MM, K9AY) are
  calls of their own shapes, so one read twice in 30 min in a QSO about rigs or software is reported at any call's bar (a test: LOG
  IS N1MM N1MM); the owner's ruling, its cost measured by the false-call checks on the casual-QSO recordings. A call of these forms that reaches its bar holds its near variants as any call does, so a commoner
  misreading of a real call can take the call's row (E7R, read 13 times whole, holds EE7R on the 2026-11-18 CWT). A pattern table per
  series, as CW Skimmer's, would separate C6@ from E5@ (backlog). BK run together is read as the word BK, but BK has no role, so "call BK" reads bare.
  The generated sets' scorer (`calls_score`) refused a prefix-digit call by its own pattern and skipped its row, so a false call of
  that form went uncounted (L3I on the fresh-seed contest, found by hand). Fixed in the review: its `base_call` takes the prefix-digit
  form, and a CSV row whose call its grammar does not take is scored as it stands and counted and printed (`CallFile.unparsed`),
  never dropped; a test scores an L3I-like false call and a C6AGU-like true one. Rescored with it, `main`'s and the final build's
  generated lists give the same numbers as before, without and with MASTER.SCP, no row outside the grammar; the signed-bar-2 runs
  now show L3I (the fresh-seed contest's false calls 0 to 1).
- The forms' evidence (`calls-form-3`): no reading of a real call's shape is excluded, so every rule only moves a bar. A fragment
  weighs half only beside a *reported* call's own occurrence containing it within 10 Hz: one whose call is never reported (the
  generated contest's DL3I, read only as P L3I and L3I C) counts in full, as does one read from another track of its signal more
  than 10 Hz off (17 of `main`'s 399 contained fragment readings lie 10 to 130 Hz from their container), and a fragment read often on
  its call's carrier (twice the bar) is still reported. A containing reading
  that is not reported weighs nothing, since a real 1x1's own junk extensions are read beside it (W7EE beside W7E). Containment is a
  substring, so a real 1x1 inside a longer call's own transmissions on its carrier within 120 s (a 1x1 answered by a caller
  whose call contains it, both on one carrier within 10 Hz) is weighed down too. A container's later withdrawal releases its
  fragments at once; a container that merely ages out does not (the fragment is judged at its next reading, as any call). The join
  form has no rule: a call glued to the over's K (DL1ABC K read DL1ABCK), to TU or to a name passes on the form's bar. The names of rigs,
  antennas and software (G5RV, N1MM, K9AY, K3S) are calls of their own shapes by the owner's ruling, so one read twice in 30 min in
  conversation, or sent twice in one over, is reported at its shape's bar (the review's probes: ANT G5RV G5RV, LOG IS N1MM N1MM,
  BALUN IS W2DU W2DU, and G5RV, K9AY, HF6V read once in each of two overs, are reported; K3S on 2026-11-17 20 m); the false-call
  checks on the casual-QSO recordings measure that cost. The QSO frames of the 5NN words (DE before or after, or sent twice) hold
  in casual QSOs and contests alike, and the overs are told apart by a 10 s pause between framed readings, not by the sign-offs,
  so one long over that names the call at its start and its end more than 10 s apart counts as two overs and passes the frame bar
  (a test: DE DJ5NN at both ends of one over, 10.5 s apart, is reported; 7 s apart it is not). Callers within 10 Hz: a caller at
  zero beat whose call contains a 1x1 or prefix-digit runner (KN4ABC beside N4A) weighs the runner's readings half toward his first
  report, and his signed readings then do not lower his bar; once the runner is reported on a signed reading he is not weighed
  again while reported, so the residual is a runner who never signs (a contest runner sending only TU N4A) beside such a caller:
  he needs up to twice the readings for his first report, and when the caller is reported, if the containment alone makes him
  fail, is withdrawn (with `final_reports` 0; with 1 he stays, marked lost). The recheck after a withdrawal or a loss evaluates a
  fragment at the present without a reading of its own, so a fragment reported again can take off (with `final_reports` 0; with 1,
  mark lost) the rivals it beats at its place, which `main` does only on a reading; the rechecks run at most
  1 000 rounds after a reading, and what is still queued waits for the next reading's rechecks. The re-review found no case of either;
  the replays do not count them apart. No rule lowers a bar below `main`'s but the frame rule: no lower bar was measured safe
  (provenance).
- Short busts (`short-busts-1`): judged at one place, a real call whose characters are cheap as noise text and that is heard once at each of several places (a 1x1 calling several runners) is lost; the threshold is one number for every band and hour, its chance rate an average over the 23 recordings, not measured hour by hour. That recall cost, on search-and-pounce callers read once or twice at each of several places, is not measured: the RBN spots only stations calling CQ, so a caller who never calls CQ is confirmed nowhere (W8T, read whole 7 times at 7 places on the 20 m CWT and confirmed only because it also called CQ, is one of the four lost), and D1b's generated callers each stay at one runner's place (its 46 lists are unchanged call for call). One place can be up to 600 Hz wide (Exact form, (a)), so in a crowded sub-band the rule is weaker than per-signal counting. Many of the 99 likely-false calls removed on the 04e058e logs have outside evidence of being real, which D1a's measure counts as false: by lf-1's verdicts 47 were spotted by the RBN on another day (though a dit run's other-day spots are themselves often RBN skimmers' busts), 6 are in MASTER.SCP (M4J, B5A, W0MI, EE4E twice, EE7E), and M4J, W0W and N4E were spotted by 100, 61 and 41 RBN skimmers on other days; so the gain in true precision is smaller than 97 calls. The capture–recapture estimate is itself a model: for three-character calls it counts every misreading a bust only because CW Skimmer reported none, which assumes CW Skimmer treats 1x1s as other calls. Truncation for every form does not reach the forms' own bars: EE5E read four times, every reading contained by a reported EE5ET, is still reported on its dit-run bar (the review's probe; backlog). A dit run is barred, not refused: one read four times at one place (E5E on 30 m 2026-11-17) is still reported. No rule holds a garble by its true call reported elsewhere (the established rival, a variant, was removed in `call-prune-1`; it reached a garble only where its true call was reported); of lf-1's 63 likely-false calls read at their RBN partner's place, 36 have a partner we never report (MA2SON beside WA2SON on W3OA). Truncation for every form weighs a real call that starts another reported station's call on the same carrier (a caller zero-beat on a runner whose call extends his).
- The CQ flag (`cq-flag-1`) reads only the words right before the call: a CQ the decoder splits or garbles (`C Q P OT A N 4 OI` for CQ POTA N4OI on 40 m 2026-11-17, which CW Skimmer tagged CQ) gives none, so at the defaults (the decoder of `main` bfe2529) 86 of CW Skimmer's 688 CQ-tagged calls are ours unflagged or not ours at all (58 and 28, all but 3 confirmed); and a misreading of the call after a true CQ is flagged as the call is (53 of our 819 flagged calls unconfirmed, 29 of them likely false). Of our 819, 217 are calls CW Skimmer did not tag CQ, 166 of them confirmed. The flag says how the call was read, not whether it is right; so does the DE flag, which marks whatever the decoder read right after a DE, a misreading of the call included. At `main` e48a4c3's stage over the 25 D1a recordings, 63 of CW Skimmer's 718 CQ-tagged calls are ours unflagged (most after keywords run together, CQDE, CQCWT, TESTDE, CQPOTADE, or a keyword two or more words back, TEST CWT, CQ CQ DX DX DE) and 25 not ours; a lookback over the RBN's keywords in the track's recent text, measured, flagged 34 to 61 of the 63 but more calls CW Skimmer lists untagged besides, and was removed (`call-prune-1`; `main` 48d00ae).
- The CQ stratum's busts (`cq-false-1`): the tiny tail needs the longer call read inside its word on the carrier at least 1.5 points and 1.5 times as often as the shorter alone (`extension_tiny_ratio` 1.5), so a real call ending in E or T read whole less than 1.5 times as often as without its last letter still loses to the shorter (NC4RT and SM5ACT, read once), and a real call read with a stray E, T or I glued on (no word space) in 1.5 times as many transmissions as clean, or more, is held by that junk extension (three against two). At equal counts the real call keeps its row (the reviewer's cases, now tests); at the ratio of 1 it did not, and on the 25 W1AWT held W1AW (20 m 2026-11-24 17:00Z, two words each) and delayed its row by 82.9 s, with no change to the final list; at 1.5 no row and no report time on the 25 differs from main's but W8U's and N0Z's, now W8UE and N0ZT. Left as found: a letter-spaced call read before its last letter (KB2SE), CK read CQ and split off as a keyword (W2L for W2LCK), the same misreading pooled from single readings at several places (HK3ZZK).
- The CQ stratum's busts, continued (`cq-false-2`). The pair reading assumes a call beside a longer copy of itself is one call sent twice: a station sending a shorter call right beside a longer one that extends it (K3XY K3XYZ, two calls) gives the longer the shorter's transmission, and a stray glued onto the second copy (W1AW W1AWT) gives the junk extension a half point; the extension rule's ratios still weigh both, so a call read clean in more transmissions keeps its row, but a real call read clean in only one other transmission is lost to a junk word beside one of its copies (DE K3XY K3XYN, then DE K3XY: K3XYN's 1.5 against K3XY's 1; a test pins it). A zero-beat caller answering a runner it extends on his track (TEST K3XY K3XYZ) takes the runner's transmission and, with it, the CQ flag. The guard against the same short copy on both sides sees the word after the longer copy only if it is decoded by the time the first copy is read. It moves report times: over the 25 D1a recordings 10 rows' report times move, and one real call is withdrawn and reported again: W4AG (40 m 2026-11-23 21:00Z, RBN-confirmed), reported at 1 529.4 s, withdrawn at 4 217 s after W4AG right before W4AGN at 4 180 s gave W4AGN 1.5 points on the carrier against W4AG's one reading of its own in the window, and reported again at 4 255.3 s. Before the review's guards two generated true calls (OH5F, JA3MO) were withdrawn and reported again 27 to 28 s later the same way; with them, none. Left as found: KB2SE (a join read before its last letter), W2L (the decoder reads W2LCK's K as Q in every transmission; the CQ flag is the station's own CQ, so no keyword rule helps: W2LCQ read whole would be the false call in its place), F6H, M1A, HK3ZZK and SA8JV (the variants measured on them were removed in `call-prune-1`).
- Prefix busts (`calls-trunc-1`): the extension rule's ratio assumes equal chances of a tail lost and of letters added (q = s), never measured; a real call whose every transmission on its carrier is read with letters after it that make a longer call (not K, R, a stray E, T, I as a word of its own, or the next word after its whole word; an E, T or I inside its word counts since `cq-false-1`) is held there. `join_longest` drops a real call's join when a short word other than K or R that makes a longer call follows it (D1a: 4 confirmed calls lost for 31 likely-false fewer). A join still reads only the words that exist when its first word settles (a reread of joins was measured and removed: `call-prune-1`), so a letter-spaced call that outlasts `settle_s` is first read short: A041's KB8BG goes, but KB8BGU is not listed at the defaults. Untouched: a head lost (A035, T4J for NA4J), a tail lost in a fade with no longer reading on the carrier (A014 KB2SE, A019, A024, A049), a merged symbol other than `$`. The CQ rule unflags a runner whose own call before TEST is garbled by two edits or more, and a station that also runs whose every reading we have answers (RBN-confirmed); it keeps the flag of an answerer after a runner's call with no call's form (A050: TEST K1VUT WALOOM TEST WA5YOM) or with no call read before the keyword (A005 TEST W7QDM, A034 CQ W8EWH, A045 CQ CWT T K9CW). Its test for the runner's own call (containing, contained, or one edit) also takes a different station before the keyword for the runner: K1MM TEST K1M, W1AB TEST W1AW keep K1M's and W1AW's flags. `join_longest`'s exception (only K and R added) is narrower than the extension rule's `adds_tail` (which also exempts a stray E, T, I): K Z9 V EE gives only KZ9VEE, which explains 2 of its 4 confirmed losses (KZ9V, KA5IX); the review measured exempting tiny words in the join too: confirmed 1 588 to 1 590, likely false 585 to 593, exactly the criterion's 4 to 1, no clear gain, so the K and R form stays. Out of scope, a follow-up in the decoder: its choice between letter and word gaps for senders who space letters as widely as words (5 of the 12 prefix busts: letters 5 to 13 dits apart against word gaps of 6 to 13), the cause of every join here.
- Element busts (`calls-elem-1`): the rule reads only the carrier (`truncation_hz`, 10 Hz): a copy track's reading 47 Hz off (A002's N7V) is out of its reach, and a real call read less often on its own carrier than its bust over the band (A066: W6PU 1.25 points, M6PU 2) does not hold it. A call whose row was reported from readings at other places keeps a CQ flag from a reading the rule holds (A038 HA8A, A042 W6SN). Not reached: elements added (A046's B5A), a letter gap lost (AE2T read R2T, measured precision 0.887, left out), a consistent misreading (A011, VE read C in all 16 transmissions). Two real stations on one carrier, one call's elements a run cut inside a letter of the other's (a caller zero-beat on a runner: W6SN calling W6SX, say), lose the weaker's readings there; not seen in set A's 22 real calls. Of the calls the rule removes from the 25, three were spotted by the RBN that day outside the window, and their readings make each a bust (the review of `calls-elem-1`): W3E from `W3E T`, W3AJL's A split into E T, 8.7 Hz from W3AJL, its one RBN spot on W3AJL's frequency; M1X from `K M1X` and `N M1X` on KW1X's carrier while KW1X ran; HB9D from `HB9D JL`, HB9BJL with B read as D, RBN-spotted there. Short calls are the exposure: the reviewer counted that 96% of the 3-character real calls of a day can be held by elements by some real call of that day, so on one carrier a 3-character caller beside a longer runner relies on its own points (bounds on a cut, measured and removed: `call-prune-1`). The ratio 1 rests on the derivation at q = s (above). The carrier index keeps a call in every bucket it was ever read in until the call is pruned, so its buckets are a superset of the calls on the carrier (correct: each is tested against its occurrences) and grow over a long live session with every call held.
- Who sent a call is known only from the words around it: a DX naming a caller twice with no 5NN read next to it counts as *bare*, at the DX's frequency. *Named*
  is only as good as the decoder's reading of those words.
- A misreading read twice, with its true call read less, is reported: on real 40 m IK0S beside IK0HBN (too many edits apart for the arbitration); IK6QOP, read exactly once, shows as K6QOP and IK6QO, the stray-letter reading of a word giving half a point to the shorter call. The arbitration cannot know which of two near calls is the true one without a list, and with one a misreading that lies on the list beats the true call.
- A tiny call needs S whole words without a list (3 by default) and 2 with one (at most S), and glued, stripped or joined tiny readings do not count.
- The text reads a station's latest place: a station that moved shows there only.
- A correction that reaches what has been read adds its readings and does not take back the old ones, so a misreading it replaces can stay beside it, unless the arbitration rules on them. Beyond `history_s` it is not read.
- A row can hang on one transient reading: K6QOP's second point on real 40 m is a word the decoder corrects away 10.30 s after its end, and `settle_s` from 10.5 to 14 s loses it. So what is listed near such a word depends on `settle_s` to the second (measured, review 5), though no longer on the app's pace.
- Final reports (`final-reports-1`): a call held and beaten when its hold ends is never shown, real or not (on D1a M0DOS, VE3N, N7NTU and WB2W, real, were never shown; KD2QAR, WD5EEI, VE3T, AA9RK and K4WAL came over 60 s late); every first report of a held call comes a few seconds later (a median 5 s over the calls whose time moved); a false call once shown stays shown, whatever the rules later find; holds act only for the relations listed, so most of the false calls that remain were never withdrawn by `main` either (17 of 151 removed on D1a).
- Strictness (`strictness-1`): a higher S trades latency and real calls for fewer false calls (the curve in the checkpoint 6 record): at the default, S = 3, the median first report is about 12 s after CW Skimmer's first spot on D1a, at S = 3.5 about 20 s; the forms' own bars (the 1x1's 3 points; 4 for four letters after the digit, a lone prefix digit, two digits, a 5NN word and a dit run; the cut number's 5) bind only while S is below them, so from S = 5 no form needs more than any call (at 4.5 the cut number's 5 still binds).
- Reported calls shown as words (`word-gap-2`): a call read from text the decoder later corrected stays unfound in the text shown (its letters are gone: N3MK, W9NXN, WD5EEI on two D1a recordings); a call reported more than half an hour after a live track's reading of it shows that reading unjoined; a span reaching more than 64 symbols before a row's shown tail is not applied to the tail; the edits are worked out again at each repaint, O(symbols × spans) for a row.
- Points are heuristic weights, not probabilities. Segmental's margins (A.8e, a variant) are a ranking, not a calibrated posterior, and no default rule reads them; a posterior on the call would need calibrated ones. The bank's and viterbi's symbols say 1, so their readings' margins are unknown; Envelope's and Matched's carry the product of their elements' confidences, which the stage reads as a margin too, untested as one.

- A known-call list's size counts every first word of a line that is not skipped (#, ;, !!, blank), a word with no call's form
  included, so a list with stray lines reads a little larger than its calls (MASTER.SCP of 2026-11-18: 50 021, its header skipped).
- Leaving decoder-only mode mid-stream finds no call in a track already running until a new track starts there.

## A.13 Listening clips (`kz4ap-listen`)

A tool beside the decoders, in no decoder's chain: one frequency of a recording as mono audio, so that a decoding can be checked
by ear (the owner, 2026-11-15). `engine/include/kz4ap/listen.hpp`, `bench/src/listen_main.cpp`. It writes a file and plays
nothing. With `--live` it runs the app's listening chain instead (A.15) over the clip in 20 ms blocks, writes its output at the
device's rate (`--rate`, default 48 000 samples/s) with `MonoWavWriter`, and reports the chain's CPU per second of stream.

### Exact form

- **Input.** `RecordingReader` as section 1: resampled to the decoder rate fs, mirrored with `--mirror`. The station's offset
  f_o = f − center, Hz, in the true spectrum (`--khz` less the center from `--center-khz`, the header or the file name, as the
  app's; or `--offset-hz`). Refused unless |f_o| + W (W under Tone, below) lies within the band the input holds flat: fs/2,
  or, for a resampled recording, the resampler's passband (±86 kHz from the center at 192 kHz, A.1), beyond which a station
  is attenuated.
- **Listening path (the default), in order.**
  1. Mix: z₁[n] = x[n] e^(−j2π f_o n / fs), the oscillator's phase kept in cycles in [0, 1) as a double.
  2. Resample fs → f_a (`--rate`, 8000 or 12000 samples/s, default 12000) with `RationalResampler` (A.1): stopband from f_a/2,
     transition (10/192) f_a below it (625 Hz at 12 kHz, flat to 5375 Hz), at least 80 dB re the passband. Only input at
     |f| ≥ f_a − 0.7B (11.65 kHz at 12 kHz and B = 500 Hz) can fold into the listening band, at least 80 dB below the passband (derived).
  3. Listening filter (`listen_filter_taps`): a Kaiser-windowed sinc, linear phase, real taps applied to the complex baseband,
     so it passes the station's own band and rejects the other side of the tone (the image a real mixer would fold onto it) as
     much as any other frequency. Width B (`--bandwidth-hz`, default **500 Hz**, at −6 dB re the passband, both sides of the
     carrier together; heuristic, a common width for a CW filter). Cutoff ±B/2 at −6 dB re the passband; transition 0.4 B
     centered there (heuristic): **passband |f| ≤ 0.3 B (±150 Hz), stopband |f| ≥ 0.7 B (±350 Hz), at least 80 dB below the
     passband**. Kaiser's estimates for a design value A = 82 dB re the passband (as the resampler's, to meet 80 dB): β = 0.1102 (A − 8.7) = 8.078,
     L = ⌈(A − 7.95) / (2.285 · 2π · 0.4B / f_a)⌉ + 1, made odd: **311 taps at 12 kHz** (25.9 ms, delay 12.92 ms), 209 at 8 kHz.
     Taps normalized to a sum of 1 (unity gain at 0 Hz). B from 50 Hz (3097 taps at 12 kHz; heuristic) to f_a/2.
  4. *A receiver's filter* (`--filter-center-hz C`): the same path for the frequency that comes out at C, mixed by
     f_o + (C − f_t) and heard at C, so that the station comes out at f_t (derived) with its neighbors from C − B/2 to C + B/2
     in the audio; transitions 200 Hz wide (`kReceiverTransitionHz`, heuristic: a transceiver's steep DSP or crystal filter):
     `--bandwidth-hz 2400 --filter-center-hz 1500 --tone-hz 600` gives −6 dB re the passband at 300 and 2700 Hz, within
     0.01 dB of it from 400 to 2600 Hz, the receiver-audio clips' filter (A.1, "Receiver audio"). No AGC: one fixed gain.
- **Track path (`--track-filter`).** The channelizer (section 7, A.7) with one channel at bin c = round(f_o / Δf), its stream at
  r mixed by e^(−j2π (f_o − c Δf) j / r) (`ChannelFollower`'s shift for a detector frequency held at f_o), then
  `RationalResampler` r → f_a (1500 → 12000 samples/s: transition 78 Hz, flat to 672 Hz). Its filter is the channel's: −6 dB re
  the passband at ±150 Hz, within 0.015 dB of the passband to about 39 Hz, at least 74 dB below it from about 279 Hz. This is the stream
  segmental's and viterbi's channels hand their decoders for a station held at f_o; the decoders' own front filters (A.8d,
  A.8e) are not applied, nor the DC blocker (A.6), which acts within 0.03 Hz of the center only. Refused where r is not a whole
  number of samples/s (44.1 kHz input).
- **Tone.** a[k] = Re(z[k] e^(j2π f_t k / f_a)), z the path's output with the station at 0 Hz, f_t = `--tone-hz` (default
  600 Hz; heuristic, settable). A complex tone of amplitude A FS at f_o gives a real tone of amplitude A FS at f_t, power A²/2
  FS² (derived). Refused unless f_t ≥ W and f_t + W ≤ f_a/2 − (10/192) f_a, with W = 0.7 B (about 279 Hz with the track's
  filter). The derived limits are 0 Hz and f_a/2, so that nothing folds when the real part is taken; the margin of (10/192) f_a
  below f_a/2 (625 Hz at 12 kHz) is a heuristic, keeping the band off the resampler's transition to f_a.
- **Time.** a[k] stands for the recording's time t₀ + k / f_a (`--start` t₀, s from its first sample), the delays taken out:
  the path's output k from reader sample s stands for reader sample s + (k / f_a − d_p) fs, and reader sample m for the file's
  time m / fs − d_r, so reading starts at s = round((t₀ + d_r + d_p − K / f_a) fs) and the first K = max(⌈2 d_p f_a⌉ + 1, 16) outputs
  are dropped (d_r the reader's resampler delay, d_p the sum of the path's linear-phase delays; K / f_a ≥ 2 d_p, so the first
  output kept rests on input from s on only). Rounding s leaves every output e = s − s_exact input samples late (|e| ≤ ½,
  up to 2.6 µs at 192 kHz; ½ exactly whenever d_p holds a half sample, as from 192 kHz to 12 or 8 kHz, whose decimators have even lengths, 1586 and
  2378 taps). A fractional
  delay at f_a takes it out: a Kaiser-windowed sinc of 33 taps (heuristic) centered at 16 + μ samples, μ = e f_a / fs
  (|μ| ≤ f_a/(2 fs): 0.031 at 192 kHz in and 12 kHz out, 0.125 at 48 kHz in and 12 kHz out), β = 8.078, taps summing to 1; the identity at μ = 0. A burst's edges then land within
  about 0.05 µs of their times at 48, 96, 192 and 250 kHz with either path (measured; the test allows 1 µs, and fails a bookkeeping
  error of one input sample, 5.2 µs). A station off its channel's bin center sees an asymmetric channel response, so its
  edges' half points spread apart (1.2 µs each at 7.8 Hz off, measured): the burst's shape, not a shift. Input before the
  recording's start or past its end counts as zero; a clip past the end is shortened to it; one shorter than an audio sample
  (round(duration × f_a) = 0) is refused.
- **Level.** One fixed gain for the whole clip: the clip's peak to **−1 dBFS** (20 log₁₀(|a|max / 1 FS); 1 dB of room for a
  player's own resampling, heuristic), or `--gain-db`, dB re unity (1 FS in, 1 FS out). Not an AGC: a fixed gain keeps the
  station's level against the noise, and its fades, as the decoder had them, where an AGC would raise the noise between overs
  and flatten fades over its time constant. The clip is held in memory (60 s at 12 kHz: 0.72 M samples), so its peak is known
  before the file is written. The tool reports the power in the band, mean |z|², dBFS re 1 FS² on the recording's scale, and
  the clip's peak and rms, dBFS re 1 FS (a full-scale sine's rms reads −3.01 dBFS by section 0's convention).
- **Output.** Mono 16-bit PCM WAV, 1 FS = 32 768 counts, rounded and clipped (none clip at the default gain).

### Limitations

- A click or static crash in the band sets the peak and leaves the station quieter; `--gain-db` sets the gain by hand.
- The band holds whatever else lies within it: stations 45 Hz apart are heard together at 500 Hz (their tones 45 Hz apart);
  `--bandwidth-hz 100` narrows it (passband ±30 Hz, stopband ±70 Hz).
- The track path follows no drift: the channel stays at f_o, where the decoders' channels follow the detector (section 7).

## A.14 Fading measurement (`kz4ap-fading`)

A tool beside the decoders, in no decoder's chain (text-level-1; the owner's "auroral" clips): how fast one station's carrier fades
on a span of an I/Q recording. `bench/src/fading_main.cpp`. It prints its measurements, writes a table of |ρ(τ)| with `--rho` and
of the fall after a mark with `--fall` (text-fast-1), and nothing else.

### Exact form

- **Input.** `kz4ap-fading FILE.wav --offset-hz F --start S --seconds T [--rho RHO.csv] [--fall FALL.csv] [--end-guard-ms G]`: `WavIqReader` at the file's rate f_s, no
  resampling or mirroring; the span [S, S + T) s from the file's first sample; F the station's offset from the center, Hz. Refused,
  exit status 1 and one line on stderr: an option unknown or without its value, a value that is not a finite number, T not above
  0 s, S below 0 s, a span the file does not hold (no sample read, or fewer than 16 samples after the low-pass), and a span with no
  key-down run (test `FadingTool.*`).
- **Channel.** Mixed by e^(−j2πFn/f_s); low-passed by a Blackman-windowed sinc, cutoff 200 Hz (heuristic: wide enough for keying
  sidebands at 35 WPM, narrow enough to leave out most neighbors), 2 × 8D + 1 taps, D = round(f_s / 1 500 Hz), taps summing to 1;
  decimated by D, to r = f_s / D, about 1 500 samples/s.
- **Noise and key-down.** The noise N: the mean of the lowest 20% of the means of |y|² over 16-sample blocks (10.67 ms; heuristic,
  for a station whose gaps fill more than a fifth of the blocks). Where every block is noise it reads N at 0.677 of the noise's
  mean, −1.69 dB re it (computed: the mean of the lowest fifth of means of 16 exponential values), so the threshold below stands
  +8.3 dB re the noise's mean. Key-down: |y|² > 10 N, above +10 dB re the noise
  (heuristic); a run of key-down samples counts if at least round(8 ms × r) + 2 round(3 ms × r) samples long, and round(3 ms × r)
  are trimmed from each end (heuristic: the low-pass's edges).
- **Doppler spread.** The mean frequency, arg Σ y[k+1] y*[k] over the runs, is removed. |ρ(τ)| = |Σ y[k+τ] y*[k]| / Σ (|y[k]|² −
  N) over pairs inside one run, τ = 1 … 40 samples (to 26.7 ms), the noise's power taken out of the denominator (derived). A Gaussian
  Doppler spectrum gives |ρ(τ)| = exp(−2π²σ_D²τ²) (derived); σ_D by least squares of ln |ρ| on τ² through the origin, over the lags
  with 0.2 ≤ |ρ| ≤ 0.97 (heuristic: above the estimate's noise and past the lags where the noise's own decorrelation dominates),
  and f_D = 2σ_D (Watterson's and DeepCW's two-sigma width; `docs/research/deepcw-generator-notes.md`); NaN when no lag qualifies.
- **Slow fading.** Per whole second, the median |y|² of its key-down samples (more than 20), dB re N; their mean, rms spread and
  range (largest less smallest), dB.
- **Marks and gaps.** Key-down with gaps under 6 ms closed (heuristic); the 10th, 50th and 90th percentile marks and the median gap
  under 300 ms, ms.
- **The fall after a mark.** For each run of at least 12 samples: its median power P_m, its last sample at or above P_m / 4 (−6 dB re
  the mark's median) up to 3 trims past its end, and the mean of |y|² / P_m 0 … 60 samples after that sample, until the next run
  starts, in dB re the mark's median: an echo stands as a shelf for its delay; a clean carrier falls in a few ms through the low-pass.
  With `--fall` (text-fast-1) the same per sample, ms, dB re the mark, runs counted, and the coherence |Σ y[last + j] y*[last − 3]| /
  √(Σ |y[last + j]|² Σ |y[last − 3]|²) over the runs (amplitudes re √P_m): near 1 for a ringing of the same path, near 1/√runs for
  another path's power.
- **Off the runs' ends** (text-fast-1). |ρ(τ)| again with every pair inside [b, e − G) of its run (G = `--end-guard-ms`, 30 ms by
  default), and least squares of ln |ρ| = −aτ − bτ² over the lags with 0.2 ≤ |ρ| ≤ 0.999, for every pair and off the ends, f_D from
  b alone: pairs across a mark's end into another path's tail take |ρ| down in proportion to τ (a), a Doppler spread as τ² (b). The
  first sample of a pair may stand on the run's rise, where its power is lower than its partner's, so |ρ| off the ends can pass 1 (the
  clips: 1.011 at 2.67 ms); the decoder's own estimator (A.8e) normalizes by both ends and stays inside each mark.

### Provenance

- **Calibration.** On our port of VE3NEA's generator the tool reads f_D 3, 10 and 30 Hz requested as 3.6, 9.6 and 20.4 Hz (measured; |ρ| at
  26.7 ms 0.956, 0.730, 0.237; decision log and backlog, 2026-11-21). The generator realizes them as 3.0, 9.6 and about 20.8 Hz by
  coherence time (A.11, "Fading": its 50 samples/s), so the tool is close at 10 and 30 Hz and high at 3 Hz; at 30 Hz |ρ| falls
  below 0.2 within a few lags and few lags enter the fit. A clean carrier falls to the noise within 2.7 ms after a mark (measured).
  The cutoff, the noise's fifth, the +10 dB re the noise, the trims and the fit's range are heuristics, so a reading is the
  instrument's, to be read against that calibration.

### Limitations

- One station: a neighbor within about ±200 Hz, or its leak, enters the runs and the correlation.
- A station under about +10 dB re the noise key-down has few or no runs; a station whose gaps fill under a fifth of the span reads
  N high.
- Drift within the span reads as fading: only the mean frequency is removed.
- The Gaussian fit over every pair of a run reads a tail of another path after each mark as Doppler spread (the clips: 9.1 and 9.9
  Hz, where the decoder's estimator inside the marks reads about 4.6 Hz; text-fast-1).

## A.15 Listening live (the app's Listen; `LiveListener`, `AudioPassThrough`, `ListenFeed`, `AudioOutput`)

The followed signal as a CW receiver's audio, through the sound card (design §3, C1; the owner, 2026-11-28). In no decoder's
chain: it reads the I/Q blocks and changes nothing the engine does. `engine/include/kz4ap/live_listen.hpp` (the signal
processing), `app/core/listen_feed.hpp` (the buffer), `app/src/audio_output.hpp` (Qt: the device or a file; it moves samples only).

### Exact form

- **Where it reads.** Given an `IqTap`, `StreamRunner` reads the source on a thread of its own, which hands each block to the tap
  (`ListenFeed::on_samples`) and then queues it for the engine's thread (at most 2 s of stream, `kQueueS`, heuristic; past it the
  reader waits and a live source's ring takes the backlog, as without a tap; the backlog the track budget reads is the ring's plus,
  for a live source only, the queue's: A.9b, "Budget"). The app always passes its tap, so every app run reads this way, listening
  on or off. The engine's time on a block never delays the audio while the engine keeps up, and its events are those of a direct
  run whatever the blocks (tested). An engine behind a recording at 1x plays it slower, as without a tap; the audio then has gaps
  once the 2 s queue is full (measured below). With listening off, with no output running, or with a recording not at 1x or paused, the tap only notes the stream's position (below) and makes no audio.
  The plain decoder passes its tap for a WAV file only (on the sound card the operator hears his radio). Each block reaches the tap
  with its stream index (`IqTap::on_samples`'s first_sample: `IqRead::first_sample` from a file, else the samples read before), and
  `ListenFeed` keeps the position read to (`ListenStats::position_s`, s).
- **Back 10 s** (the plain decoder; `PlaybackControl::rewind`, `FileIqSource`). The reading moves back by min(10 s, the stream read
  so far), taken by the read waiting or the next one (`RecordingReader::seek`: receiver audio's analytic step starts over a little before, so the samples are
  those read the first time to float rounding), at the same pace. The stream runner hands the engine only samples past those it has
  had: with D samples delivered, a block at stream index i of n samples gives it its last n − min(n, max(0, D − i)). So the decoding
  holds while the audio replays and goes on, sample-continuous, once the reading has passed D: no text is decoded twice and the
  engine's events are a direct run's (tested). `ListenFeed` takes a block whose first sample is not where the last ended for a jump:
  the sound is cut with a fade (below, "The buffer") and the chain starts afresh, as at a new station. 10 s is a heuristic: about a
  call's exchange at 20 WPM, and the button repeats.
- **Pause** (the plain decoder) is the file's (`PlaybackControl::set_paused`): no sample is read, so the engine and the tap stop
  together; the pause's start cuts the sound with a fade, the feed is not realtime meanwhile, and on Resume the chain starts afresh, its
  output ramping in.
- **The chain** (`LiveListener::push`), at input rate fs (192 000 samples/s by default), baseband rate f_b = 6000 samples/s
  (heuristic: holds the widest band, ±700 Hz, with room for the resamplers' transitions), output rate f_d (the device's; the file's
  48 000 samples/s), pitch p (default **600 Hz**, 200–1500 Hz; heuristic), width B (default **200 Hz**, 100–1000 Hz and B ≤ 2.5 p;
  the coordinator's ruling on the owner's "Default filter should be much narrower for audio listening", 2026-11-28: its
  rise time, about 1/B = 5 ms, is well under a dit at 60 WPM, 20 ms; until then 500 Hz), volume V (default **−10 dB re the AGC's
  level**, −60 to 0 dB; heuristic), in order:
  1. *Mix:* x[n] e^(−j2π f_m n / fs), f_m = f_s + (C − p), f_s the followed signal's frequency (Hz from the stream's center, the
     one-signal pane's, `SignalFollow::freq_hz`), C = max(p, 0.7 B) the filter's center in the audio. The phasor is kept in double
     by multiplication and renormalized every 1024 samples. C = p unless 0.7 B > p, where the band would reach below 0 Hz and fold
     when the real part is taken; the filter then moves up and the station sits C − p below its center (derived; a receiver's
     passband shift). B ≤ 2.5 p keeps the station in the filter's flat part: |C − p| ≤ 0.3 B ⇔ 0.4 B ≤ p (derived).
  2. *Decimate* fs → f_b: `RationalResampler` (A.1), stopband from f_b/2 = 3000 Hz, transition (f_b/2 − 800 Hz)/f_b = 0.3667 of f_b,
     so flat to ±800 Hz (`kDecimatorPassHz`, heuristic: above the widest stopband edge, 700 Hz), design value 82 dB re the passband:
     452 taps at 192 kHz (delay 1.174 ms; Kaiser's estimates, derived). Input from 3000 to 5200 Hz off folds onto −3000 to −800 Hz,
     outside the band, and step 3 removes it; from 5200 Hz on it is down at least 80 dB re the passband before it folds (derived;
     tested at 3, 4.5, 6, 6.1, 12, 24 and 60 kHz off, both sides).
  3. *CW filter:* `listen_filter_taps(B, f_b)`, A.13's design at f_b: a Kaiser-windowed sinc on the complex baseband, −6 dB re the
     passband at ±B/2 (within 0.15 dB, tested), transition 0.4 B: flat (within 0.05 dB through the chain, tested) for |f| ≤ 0.3 B,
     at least 80 dB below the passband for |f| ≥ 0.7 B (tested at 100, 500 and 1000 Hz); **389 taps at 200 Hz (delay 32.33 ms)**, 775
     at 100 Hz (64.50 ms), 157 at 500 Hz (13.00 ms), 79 at 1000 Hz (6.50 ms). Applied in float, the symmetric taps' pairs added
     first. Its step response overshoots by 7.9% (measured, AGC off, at 200 and 500 Hz: the ringing of a sharp CW filter). Its noise
     bandwidth B_n = f_b Σh² (Hz) enters step 4.
  4. *AGC* (`CwAgc`): a hang AGC with look-ahead on the complex envelope at f_b, the standard form of a receiver's AGC. For each
     sample, with e = |z[n]|:

       if e > P: P ← P + a (e − P), hang ← H;  else if hang > 0: hang ← hang − 1;  else P ← d P;
       g = min(A_t / P, G_cap, G_max);  out[n] = g z[n − D].

     a = 1 − e^(−1/(τ_a f_b)), τ_a = **1 ms** (heuristic: 0.6 cycle at 600 Hz); D = round(5 ms × f_b) = 30 samples of look-ahead
     (heuristic: 5 τ_a, so that the peak has risen 99.3% of a step before the step reaches the output, derived; a key-down 60 dB
     above the noise overshoots the target by less than 1 dB, tested; the filter's overshoot, which the peak follows at 200 Hz,
     then leaves the key-down up to 0.67 dB under the target for the hang, tested); H = 0.5 s × f_b (heuristic: a word space, 7 dits, at
     17 WPM); d = e^(−1/(τ_d f_b)), τ_d = **0.5 s**: the gain rises at 20 log₁₀(e)/τ_d = 17.37 dB/s after the hang (derived; tested
     within 0.2 dB); A_t = **0.5 FS** (−6.02 dBFS), the target (heuristic; keying from −100 to 0 dBFS comes out within 0.3 dB of it,
     tested); G_max = 100 dB re unity (only digital silence reaches it). The cap: G_cap = A_t 10^(−20/20) / √N, so the band's noise
     comes up to **20 dB below the target** between transmissions (`noise_below_target_db`, heuristic: a receiver's AGC threshold).
     N, the noise's mean power (FS²): the 20th percentile of the mean |z|² over blocks of 20 ms, over the last 3 s (150 blocks;
     quantile noise estimation; heuristics: 20 ms is under a dit to 60 WPM, and the percentile falls in the gaps while a station
     keys under 80% of the time), divided by that percentile's expected value for noise alone, χ² with k = 2 B_n × 20 ms degrees of
     freedom (the time-bandwidth product, an approximation), by Wilson and Hilferty, (1 − 2/(9k) + z₀.₂ √(2/(9k)))³, z₀.₂ = −0.8416
     (within 0.01 of the exact value at k = 2, 10 and 40, tested). Through the chain on white noise the noise comes out within 1.5 dB
     of −20 dB re the target at B = 100, 500 and 1000 Hz (measured, tested). After the filters start afresh, their first outputs
     (the CW filter's length and the decimator's, 403 samples at 200 Hz) read low and are left out of N; until the first 20 ms
     block after them gives N the output is 0.
  5. *Interpolate* f_b → f_d: `RationalResampler`, the same passband (±800 Hz) and stopband (from 3000 Hz: the band's images at
     6000 ± 700 Hz at least 80 dB down); 15 taps per phase at 48 kHz (delay 1.240 ms).
  6. *Pitch and level:* out[m] = v[m] Re(z[m] e^(j2π C m / f_d)), v ramped linearly toward 10^(V/20), or toward 0 (nothing followed,
     the band outside the stream's, a switch), by at most 1/(5 ms × f_d) a sample (`kRampS`, heuristic: 3 cycles at 600 Hz; no
     click). A complex tone of amplitude A FS at f_s comes out, AGC off at 0 dB, as a real tone of amplitude A FS at p (derived;
     tested at 8 000, 44 100, 48 000 and 96 000 samples/s out, 96, 192 and 768 kHz in, pitches 400, 600 and 1000 Hz: the pitch
     within 0.02 Hz, the amplitude within 0.05 dB). The band outside the stream's, |f_m| + 0.7 B > fs/2: silent, and said.
  7. *Safety clip:* every output sample clipped to ±**0.9 FS** (`kSafetyClipFs`; heuristic: +5.1 dB re the AGC's 0.5 FS target,
     above any level the AGC sets, so it touches nothing but a fault), so that no burst can reach full scale whatever the AGC does
     (tested: a fixed gain of +40 dB on a 0.1 FS carrier, 10 FS asked, comes out at 0.9 FS).
- **Receiver audio** (the plain decoder's other choice; `AudioPassThrough`), in the chain's place. The stream is receiver audio's
  analytic signal x at f_a = 48 000 samples/s (A.1, "Receiver audio"): its real part is the file's audio (resampled to 48 kHz if it
  was not) at the audio's own time, since the analytic filter's real taps w(t) sinc(t) are a pure delay (a unit impulse at its
  center, or with the resampler's fraction of a sample a windowed-sinc fractional delay), which the source takes out; the lower
  sideband's conjugate leaves it unchanged (derived). In order: 1. resample f_a → f_d, `RationalResampler` with its
  defaults (none at f_d = f_a; delay 0); 2. out[m] = clip(v[m] Re(z[m]), ±1 FS), v ramped linearly toward 10^(V/20) by at most
  max(10^(V/20), v)/(5 ms × f_d) a sample (`kRampS`: any change within 5 ms), from 0 at the start and after a jump. V, the volume, dB
  re the recording's own level: default **0 dB** (as recorded), **−40 to +20 dB** (`kMinGainDb`, `kMaxGainDb`; heuristic: down for a
  file near full scale, up for one recorded at a line level of −40 dBFS). No AGC, no filter: what the receiver gave. A sample a FS
  in the file plays at a FS at 0 dB: exactly at f_d = 48 kHz, within 0.05 dB and 0.05 Hz at 44.1 and 96 kHz (tested). The clip
  is the device's full scale; clipped samples are counted and shown.
- **The chain's delay** d_c = decimator + (L − 1)/(2 f_b) + D/f_b + interpolator: **39.75 ms** at the defaults (1.174 + 32.333 +
  5.000 + 1.240 ms; derived), 1.47 times the 28.91 ms at 300 Hz (the filter's part scales as 1/B, the rest, 7.41 ms, does not), 71.91
  ms at 100 Hz, 20.41 ms at 500 Hz. Measured with the AGC off (no look-ahead): a key-down's half-amplitude point 34.743 ms after it
  went in at 200 Hz against 34.747 ms computed, 66.913 against 66.914 ms at 100 Hz, 15.411 against 15.414 ms at 500 Hz (tested within
  0.05 ms).
- **Tuning.** A click on another signal (`MainWindow::follow_track`) is a new station: v ramps to 0; at the next block the filters
  and the AGC start afresh: its peak, hang and look-ahead emptied (the look-ahead's old samples at the new gain were a burst of up
  to 13.9 FS, +28.9 dB re the target, found by the review), its noise estimate begun again for the new band (the old one's blocks
  hold the old station's filter tails between its elements), its gain 0 until the new band's first block; the mixer at the new
  f_m; v ramps up. The gap: the rest of the block, the chain's delay and the ramp (tested with the AGC off: under 20 ms + d_c +
  5 ms + 2 ms), and with the AGC on about 87 ms more at 200 Hz (the filters' start left out of the estimate, 67 ms, and its first
  20 ms block; derived). After a switch from a station to one 40 dB weaker, and after a change of width, no sample passes the target
  by more than 1 dB and the key-down comes to it within 1 dB (tested: peaks 0.507 and 0.537 FS). The pane's own
  following (the track's frequency as it drifts, a successor row at the same place) moves the mixer, phase-continuous, once f_s is
  more than **5 Hz** from the frequency tuned (`kDriftDeadbandHz`, heuristic: under 1% of a 600 Hz pitch), with no gap or dip
  (tested within 0.5 dB); the GUI passes f_s at each 80 ms tick. A new pitch or width is taken as a new station.
- **The buffer** (`ListenFeed`), in samples at f_d, between the blocks and the output's pulls. It plays once it holds the margin M
  plus 30 ms (`kStartExtraS`), M = **30 ms** to start (`kMarginS`; heuristic, against blocks of 20 ms); run dry, it plays zeros,
  counts an underrun while audio is expected, adds 20 ms to M (at most 150 ms) and waits for M + 30 ms again. Once 30 s of audio
  have passed with no underrun (20 s quiet and a 10 s step) M comes down by 20 ms, and again each 10 s, to 30 ms (`kMarginQuietS`, `kMarginDecayEveryS`; heuristics: one
  transient, a start under load, would otherwise keep the latency high for the session; 150 ms back to 30 ms in 80 s; tested). When the least fill
  over 2 s of audio pulled exceeds M + 40 ms, the fill is cut to M, the 2.5 ms after the cut cross-faded from the samples dropped
  into those kept (heuristics: a source's clock and the device's differ by tens of ppm, a few ms a minute; tested with a source 1%
  fast: no underrun, 0.6 s dropped over 60 s). It holds at most 1 s. A cut (a pause's start, a rewind, a change of what is heard,
  listening off) keeps the next 5 ms faded linearly to 0, w = (n − i − 0.5)/n over the n kept (`kFadeOutS`, heuristic: `kRampS`;
  the trim's cross-fade into silence), drops the rest, counts no underrun and then waits for the margin again; the stream's end
  plays the whole buffer out, its last 5 ms faded, before the plain decoder closes the output (`ListenFeed::finish`).
- **The output** (`AudioOutput`, on a thread of its own). The device: Qt Multimedia's `QAudioSink` on the default output, its
  preferred format (else 48 kHz mono 16-bit), pull mode, a buffer of **40 ms** asked for (heuristic); every read is answered whole,
  the feed padding with zeros, the same sample in every channel; on Windows Qt's WASAPI backend (`QT_MEDIA_BACKEND=windows`). The
  file (`--listen-wav`): mono 16-bit WAV at 48 000 samples/s, a 10 ms timer pulling what the wall clock says is due since the
  start, as a device would; the header rewritten every 1 s of audio.
- **Latency,** from a block's first sample to the speaker: L = T_b + d_c + F + Q, T_b the block's length (its first sample waits
  that long before the block is read: 20 ms for a recording at 1x; a live radio's read takes what has come since the last), F the
  buffer's mean fill at the pulls, Q the device's buffer (the file's: its 10 ms tick). The app shows L and its parts beside the
  controls; `--report` writes them (`listen_latency_ms` and the rest).

### Provenance

- **CPU** (measured, 2026-11-28, on the desktop, Intel Core i7-9700F at 3.0 GHz, at Idle priority under the agents' CPU cap; real
  recording `20m_20261128_1400Z_14050kHz.wav`, 192 kHz, CQ WW CW): `kz4ap-listen --live` over 300 s from 600 s at 14 030.0 kHz, one
  thread: **4.90 ms per s of stream** at the default B = 200 Hz, 4.04 ms at 500 Hz, 5.69 ms at 100 Hz, 3.84 ms at 1000 Hz (the
  filter's symmetric float form; 4.72 ms at 500 Hz before it). In the app (`--listen-wav`, 4 decoder threads, 75 s at 1x, two
  stations followed, the defaults): **5.26 ms per s of stream** on the reader's thread, buffer included, beside a pipeline at
  7.99 ms per channel-second over about 218 channels on average (259 at most): about 0.02 ms per channel-second, 0.3% of the
  pipeline's (4.60 ms at the old 500 Hz default).
- **Latency** (measured, that app run at the defaults, file output): L = **133 ms** (block 20.6 ms, chain 39.7 ms, buffer 62.4 ms
  mean, timer 10 ms), 1 underrun in 75 s, the engine at 0.999 of real time. At 500 Hz the same run gave 114 ms, no underrun.
  Before the reader's thread (the tap on the engine's thread), 4 underruns and 218 ms: blocks came in bursts whenever the engine
  took longer than a block. With the device's 40 ms in place of the file's 10 ms, about 163 ms (20.6 + 39.7 + 62.4 + 40 ms;
  inference: the device's own figure is reported when it opens). `AudioOutput`'s test (a synthetic carrier, 20 ms blocks at real
  time): 61.7 ms from a key-down's block reaching the tap to its half-amplitude point in the file at 200 Hz (58.4 ms at 500 Hz).
- **An engine that cannot keep up** (measured, the same recording at 1x with 1 decoder thread: the stream at 0.58 of real time):
  195 underruns in 60 s of stream (104 s of wall clock), the buffer 95.2 ms on average (200 ms at most), L = 220 ms; no track shed,
  259 at most. A recording then plays slower than real time, with or without a tap; the audio comes as the engine takes it and
  breaks up. The review measured 11 underruns and 287 ms on its run before the fix below.
- **The tap and the track budget** (measured, review F1; the same recording, 1x, 4 threads, 60 s of stream, listening off):
  `listen-1` as first built counted the reader's queue in a recording's backlog and shed tracks (the review: 8 708 channel-seconds,
  181 tracks at most, budget 181, against `main`'s 13 243, 259, none; at 3x a budget of 56 and 173 rows against 278). Counting the
  queue for a live source only: 13 247.1 channel-seconds, 259 tracks at most, no budget, 278 rows, against `main` (its build of 2026-11-27, `lv-3`)
  13 251.5, 258, none, 278; at 3x 13 251.5, 258, none, 278 against 13 247.1, 259, none, 278 (runs of either binary differ by this
  much between themselves).
- **The text's lag behind the audio heard** (the user guide's figure; measured, 2026-11-30, the desktop at Idle priority under the
  agents' CPU cap; `plain-listen-1` at 888c4a8, `kz4ap-skimmer --plain FILE --listen-wav OUT --report R --quit-at 150 --threads 2`,
  offscreen, receiver audio at 0 dB; three generated QSOs, `kz4ap_synth.receiver --seed 2 --per-cell 1`). At each refresh of the
  first pane (every 240 ms), each new symbol of its row gives lag = s_h − its end, s_h = the tap's position less the chain's delay,
  the buffer's mean fill and the device's buffer (`TextLagMeter`; `text_lag_*` in the report). Median (10th, 90th percentile):
  RX2-s2-c4-cw-off, 24.5 WPM, **0.705 s** (0.520, 0.949) over 221 characters; RX2-s2-c3-cw-slow, 12.5 WPM, **1.059 s** (0.764,
  1.448) over 96; RX2-s2-c4-cw-fast, 8.6 WPM, **1.053 s** (0.702, 1.500) over 110: 14, 11 and 7.5 dits. The pane's refresh adds
  120 ms on average to the decoder's own delay (A.9). The sound in those runs was the file's own samples, delayed (a scratch
  comparison of 2 s at 60 s: correlation 1.0, difference 0).
- The defaults are standard practice for a CW receiver's audio taken as starting points; none was chosen on a test set. The ranges
  follow CW Skimmer's (a pitch, a filter of 20 to 700 Hz; `docs/research/2026-11-18-cw-skimmer-survey.md`), the narrow end raised to
  100 Hz for the linear-phase filter's delay, the wide end to 1000 Hz.

### Limitations

- A carrier keyed down for more than about 80% of 3 s (a tuning carrier) is taken for the noise: the cap then holds it near
  −22.5 dB re the target at 200 Hz (−21.4 dB at 500 Hz; the quantile's correction depends on B) until gaps return (tested).
- A narrow filter is slow: linear phase gives 32.3 ms of delay at 200 Hz and 64.5 ms at 100 Hz, where a minimum-phase design
  would give a few ms.
- The filter rings: an edge overshoots 7.9%, and the AGC, holding that peak, leaves key-down up to 0.67 dB under the target.
- An underrun is a hard gap, and a cut, though cross-faded, a small jump in the keying's timing; both are counted in the report.
- The sound device has not been tried (it needs the owner's say): its own latency beyond the buffer it reports, and Qt's pull on
  WASAPI, are untested; the file output and the format conversion are tested.
- A recording is heard at 1x only; faster playback is silent (in the plain decoder, which has no speed control, a `--speed`
  other than 1x: it opens no output).
- A rewind, a pause's start, a change of what is heard and listening off cut the sound: the next 5 ms play faded to 0, the rest
  of the buffer is dropped, and the sound after it (a rewind's, a pause's end, which ramps in) waits for the buffer's margin, a
  gap of about 60 ms. Back 10 s after the file's end does nothing: the stream has finished and the file must be opened again.
- Receiver audio has no filter or AGC by design: what the file holds, hum and clicks included, is heard.
- A source whose clock runs slower than the device's empties the buffer: at 50 ppm the fill falls 3 ms a minute, so the buffer
  (60 ms at the start) runs dry after about 15 to 20 min, then (each underrun adds 20 ms of margin and refills to margin + 30 ms)
  about every 25 min and longer, each a gap of the refill, 80 ms or more (estimated, not measured: the device's clock against a recording's or the radio's is unknown
  until the device is tried). A faster source is cut, as above.

## A.16 Spots and the DX-cluster line (`spots.hpp`, `cluster_session.hpp`, the app's `SpotServer`)

The call list's calls as DX-cluster spots for local logging and contest programs (design §3, D; telnet-1). In no decoder's chain: it
reads the callsign stage's rows and the engine's text events and changes nothing the engine or the stage does. Its one addition to
the engine is the level each text event carries, `DecodedTextEvent::snr_500_db`. `engine/include/kz4ap/spots.hpp` (the spots and
their line), `engine/include/kz4ap/cluster_session.hpp` (one client's protocol, bytes in and out), `app/src/spot_server.hpp` (Qt
Network: the sockets only).

### Exact form

- **The level sent with the text.** Each text event carries snr_500_db = 10 log₁₀(10^(L/10) − 1) + 10 log₁₀(B / 500 Hz), dB SNR in
  500 Hz, where L is the channel's `Track::snr_db` as the text goes out (10 log₁₀ of the averaged power of the strongest bin within
  ±6 Hz over the floor, section 6 and A.6: (S + N)/N in one bin, dB) and B = 1.5 f_s/(k N) is that bin's noise bandwidth (the
  periodic Hann window's 1.5 bins; k = 4 on the segmental path's fine bins, B = 8.789 Hz at every rate of 48 × 2^j kHz, so
  10 log₁₀(B / 500 Hz) = −17.55 dB; k = 1 on the band's bins elsewhere, 35.16 Hz, −11.53 dB). NaN for L ≤ 0 dB. Derived: the floor
  is the noise power of one bin, N₀B; a carrier of power P inside the bin reads P; so S/N = P/(N₀B) = 10^(L/10) − 1 in the bin and
  P/(N₀ × 500 Hz) in 500 Hz. It is the averaged power's ratio, not the key-down carrier's (A.5). On the Envelope path and in oracle
  mode nothing updates L after the birth: the birth's level (oracle: 0 dB, so NaN).
- **A spot's SNR and speed.** `SpotSource` keeps per track the times and levels of its text events within `level_window_s` = 60 s
  before its latest (an event's time: its newest symbol's end, or the stream clock for corrections only), its latest nonzero speed
  and its latest frequency, and a dead track's for `track_keep_s` = 120 s of stream. A spot takes the track nearest the call's
  frequency, within `track_hz` = 100 Hz, that has a level and a speed (of two as near, the one born first): SNR = round(the highest
  level + `key_down_offset_db`), 4.05 dB, an estimate of S₅₀₀; speed = round(WPM). A call with no such track waits for a later pass.
- **Which calls, and the tag.** Every row of `CallSearch::calls()`, signed, bare or named, as the list shows by default; with
  `cq_only` (the Settings box) only rows with `CallRow::cq`. Tag: CQ with `CallRow::cq`; DE with `CallRow::de` and not CQ; else none.
- **Respot.** Per base call the spot keeps the row's `last_s`, `freq_hz` and tag. A row is spotted again only after a reading since
  (a greater `last_s`), and then if it lies more than `respot_hz` = 500 Hz from where it was last spotted, or its `last_s` is
  `respot_s` = 600 s or more after the spotted reading's, or its tag has risen (none, then DE, then CQ).
- **Frequency and time.** Center + `CallRow::freq_hz`, Hz, written in kHz to 0.1 kHz (`%.1f`); no spot while the stream's center
  is unknown. The time: the stream's start (a recording's header, a live radio's first block) plus the stream clock, else the system
  clock; written as the UTC hour and minute, truncated.
- **When.** The app updates the spots on every third GUI tick (240 ms), after the call list's refresh, on the GUI's thread, only while
  the server listens; the time counts in the report's `call_stage_cpu_s`.
- **The line** (`format_line`), 75 columns, 1-based, a local skimmer program's: `DX de ` 1–6; the skimmer's call and `-#:` from 7;
  the frequency right-aligned to end at 24; two spaces; the call from 27; the SNR right-aligned to end at 43; ` dB` 44–46; the speed
  right-aligned to end at 50; ` WPM` 51–54; two spaces; the tag 57–58; spaces through 70; the time and `Z` 71–75. No mode. A field
  too long pushes what follows only as far as it must, one space kept. Lines end in CR LF.
  `DX de N0CALL-#:  14025.0  K1ABC          12 dB  25 WPM  CQ            1234Z`
- **The skimmer's call** (`normalized_call`, `call_problem`): trimmed and in upper case, nothing else changed (an SSID such as `-2`
  stays); refused, with its reason shown, unless it has 1 to 12 letters, digits, `/` or `-` with a letter and a digit among them. The
  server does not listen without one (`SpotServer::start` refuses, and whatever listened stops).
- **The session** (`ClusterSession`). On connecting: a greeting and `Please enter your call: `. The login is the first word of the
  first line that is not empty, in upper case: 3 to 20 letters, digits, `/` or `-`, a letter and a digit among them; 5 refused close
  the connection. Then a greeting and the prompt `<call> de <skimmer>-# 28-Nov-2026 1234Z >`, after every answer. Commands, in
  either case, their words split at spaces and slashes: `sh/dx [n] [call]` (also `show/dx`, `sh dx`, `sh/dx/n`, `sh/fdx`): the latest
  n spots (10, at most 100), of calls starting with `call` if given, oldest first, as DX lines; `set/skimmer`, and `set/noskimmer` or
  `unset/skimmer` (the client's spots on or off); `sh/version`; `help`; `bye` (also `quit`, `q`, `exit`, `logout`). Any other
  `set`, `unset`, `accept`, `reject` or `clear` is acknowledged and changes nothing; anything else is answered as unknown. Telnet's
  commands (IAC …, RFC 854) are removed and never answered; a line ends at CR, LF, CR LF or CR NUL; backspace and delete remove a
  character; other control characters are dropped; a line keeps its first 256 characters.
- **The server** (`SpotServer`, Qt Network, the GUI's thread). Listens on every network interface (owner, 2026-11-29; no option): one
  listener on `QHostAddress::Any`, which Qt 6.8.3 opens
  as a dual-stack socket (AF_INET6, IPV6_V6ONLY cleared, bound to ::), taking IPv4 and IPv6 at once. Where the system has no IPv6,
  Qt falls back to IPv4 by itself on Unix but not on Windows, so the server then listens on IPv4's any address (0.0.0.0), said in
  the status line. Tests listen on 127.0.0.1 and ::1 only (`Options::loopback_only_for_tests`). Port 7300 by default; at most 32 clients,
  more refused with a line. Each write goes to the system's socket buffer at once (`flush`, never waiting); a client whose unsent
  bytes would pass 256 KiB is disconnected (design §7), so none waits for another; the engine runs on its own thread, behind the
  display feed, and never waits for the GUI. A client's input is read 4 096 bytes ahead at most and answered one line at a time
  (`receive_line`), only while its unsent bytes are under half the bound: one line's answer is at most about 7.8 kB (100 spot lines
  and a prompt), so answers alone never reach the bound, and a client that sends faster than it reads is held back by TCP. A
  connection not logged in within 60 s is closed with a line; a logged-in client has no idle limit. The last 100 spots are kept for
  `sh/dx`. A port that cannot be had is the status line's message, not an error dialog. The window stops the server, unheard, before
  its own members go.

### Provenance

- **The line's columns.** Measured on a local skimmer program's telnet output in our replays (CW Skimmer 2.1,
  `build\cwskimmer-replay\out-spare\20m_20261118_1855Z_14050kHz\spots.txt`, git-ignored): all 1 891 spot lines are 75 characters,
  the frequency ending at column 24, the call from 27, the SNR ending at 43 and ` dB` at 44–46 in all of them, the speed ending at 50
  and ` WPM` at 51–54 in all of them, the tag (491 CQ, 67 DE, 1 333 none) at 57–58, the time at 71–75; no mode. That is what logging
  programs already read from a local skimmer (the coordinator's ruling, review of telnet-1); no claim is made about the RBN's own
  columns. `SpotLine.IsTheLocalSkimmersLineCharacterForCharacter` reproduces four of those lines exactly. Logging programs are taken
  to read the `-#` as a skimmer's mark (an assumption, not tested against N1MM Logger+, DXLog or Log4OM).
- **Respot.** 10 min: the RBN's skimmers (`docs/research/2026-11-28-rbn-spot-tagging.md`, finding 7; sourced). 500 Hz: the window
  that note measured it in (heuristic). The rising tag: the other program's practice of a spot posted untagged and again with CQ once
  running is seen (that note, finding 5; sourced).
- **4.05 dB.** Measured on a jittered grid (the review of telnet-1, the coordinator's ruling; `spots_test.cpp`, `snr_grid()`: all 48
  cases with ctest's `SpotSnr.Measurement`, label measurement, every 4th by default): the segmental path at 48 kHz, complex white
  noise of σ = 0.02 FS; 4 cells of the carrier's offset from a detector bin's center over one bin, 0 to 5.859 Hz, × 4 of the speed,
  15 to 35 WPM, × 3 of S₅₀₀, 10 to 30 dB, each value uniform within its cell (seed 20261129); 4 texts each sent twice (`CQ CQ DE
  K1ABC K1ABC K`, `TEST K1ABC K1ABC TEST K1ABC`, `K1ABC 5NN 05 TU K1ABC`, `DE K1ABC QTH BOSTON NAME JOE`; key-down 50 to 52% of the
  time, −2.8 to −3.0 dB). The highest level of a run re S₅₀₀: mean −4.05 dB, 5th to 95th percentile −4.92 to −3.18 dB, range −4.99 to
  −3.05 dB; so once corrected, −0.87 to +0.87 dB (5th to 95th), −0.94 to +1.00 dB at the extremes. By the carrier's place in its bin:
  −3.82 dB within ¼ bin of the center (offset 0 to 1.46 Hz), −4.28 dB from ¼ to ½ bin and from ½ to ¾ (1.46 to 4.39 Hz), −3.84 dB
  within ¼ bin of the next center (4.39 to 5.86 Hz); at a bin's center −3.9 to −4.0 dB at 25 WPM (the first measurement, 36 runs on
  centers only, and the reviewer's), the reviewer's −5.0 to −5.1 dB at exactly ½ bin. By speed, faster keying lower: a mean of −3.46 dB at 15 to 20
  WPM (range −4.03 to −3.05 dB), −4.62 dB at 30 to 35 WPM (range −4.99 to −4.23 dB). As A.5 derives: slow keying keeps its sidebands inside the 8.8 Hz bin, the
  averaged power then being the key-down power times the duty cycle; faster keying puts more of them outside, towards the carrier
  line alone (D², −5.8 dB at D = 0.51); a carrier off the bin's center loses to scalloping besides.
- **60 s, 100 Hz, 120 s.** Heuristics: the level read while the station sends rather than in the pause after an over; tracks are at
  least 30 Hz apart on the app's path; the stage reads text 10 s old and reports a call up to a few overs later.
- **Port 7300.** Heuristic: DXSpider cluster nodes' default and manta's (recalled); the RBN's own telnet feed is on 7000 (recalled).
- **256 KiB, 32 clients, 100 spots, sh/dx's 10, 4 096 bytes read ahead, half the bound.** Heuristics (sh/dx's 10 is DXSpider's
  default, recalled). **60 s to log in:** the coordinator's ruling, a heuristic.
- **12 characters of call:** heuristic: a spotter of up to 12 characters with `-#:` keeps the frequency in its columns.

### Limitations

- The SNR is the averaged power's plus a constant: on clean signals −0.87 to +0.87 dB off from the 5th to the 95th percentile of the
  grid above (at most 1.0 dB), reading high for slow keying and a carrier at a bin's center and low for fast keying and a carrier
  between bins; more for a duty cycle far from one half (a tuning carrier, a run of dits), and under fading the highest of 60 s takes a fade's peak
  where the RBN's SNR is averaged over the fading. Not yet compared with the RBN's or the other program's SNRs on real recordings
  (A.5, "Limitations").
- A call only named by another station is spotted at that station's frequency, as the list places it.
- A spot cannot be taken back. With final reports (the default, A.12) the stage never takes a call off its list, so the spots and the list agree; with `final_reports` 0, a call the stage later withdraws stays spotted.
- A recording's spots carry its own times, hours or days old, which a logging program may treat as stale.
- No spots while the center frequency is unknown, nor in decoder-only mode.
