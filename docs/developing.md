# Developing KZ4AP Skimmer

The engine, the benchmark and the tools are C++20 (`engine/`, `bench/`); the
desktop app is Qt 6 (`app/`). Python is used only for the test-signal
generator and the analysis of results (`training/`). How the signal
processing works is in [signal-processing.md](signal-processing.md).

## Building

Windows: Visual Studio Build Tools 2022 or later, C++ workload. Its CMake is
not on PATH; in PowerShell:

    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
    $env:PATH += ";$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"

Linux: GCC 11.4 or later or Clang 17 or later, CMake 3.25 or later, Ninja.

    cmake --preset windows      # or: linux
    cmake --build --preset windows
    ctest --preset windows

The `windows` preset builds in `build/windows` (Release configuration), the
`linux` preset in `build/linux` (Ninja, Release).

**Dependencies.** The first configure downloads GoogleTest, nlohmann/json and
SLEEF (vectorized math for the bank decoder) with CMake's FetchContent, so it
needs network access. Configure through the presets: with a
single-configuration generator and no `CMAKE_BUILD_TYPE`, SLEEF's CMake code
sets `CMAKE_BUILD_TYPE` to Release in the cache, which then applies to the
whole project from the next configure on.

**Qt.** The app needs Qt 6 Widgets and Network and is built only where CMake
finds them; everything else builds and tests the same without Qt. Point
`CMAKE_PREFIX_PATH` at your Qt, for example
`cmake --preset windows -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64`. Without
it the configure step prints "Qt 6 Widgets and Network not found:
kz4ap-skimmer is not built". If you have no Qt, `python -m pip install
aqtinstall` then `python -m aqt install-qt windows desktop 6.8.3
win64_msvc2022_64 -O C:\Qt` installs one. On Windows the build copies Qt's
DLLs next to the program.

**SDRplay API.** Radio support is compiled when the API's headers are found
(`C:\Program Files\SDRplay\API\inc` on Windows, `/usr/local/include` on
Linux, or set `KZ4AP_SDRPLAY_INCLUDE_DIR`); turn it off with
`-DKZ4AP_WITH_SDRPLAY=OFF`. The library is loaded at run time, never linked;
the environment variable `KZ4AP_SDRPLAY_DLL` names another one. Without the
headers everything builds, and the app says so when asked for the radio.

## Packaging

On Windows, with Qt found (the app is built), the `package` target writes the
release package, a portable ZIP (no installer, no registry):

    cmake --build --preset windows --target package

gives `build/windows/KZ4AP-Skimmer-<version>-win64.zip`, the version being
`project()`'s in the top `CMakeLists.txt` (the same string the spot server's
`sh/version` and the list download's User-Agent carry). Its one folder,
`KZ4AP-Skimmer-<version>-win64`, holds `kz4ap-skimmer.exe`, `kz4ap-listen.exe`
and `kz4ap-resample.exe`, the Qt DLLs and plugins the app needs (windeployqt,
with the build's options and, for the package, no image-format, icon-engine,
touch or style plugins and no DXC shader compiler), Qt's offscreen platform
(for scripted runs), the Visual C++ runtime DLLs, `README.md`,
`docs/user-guide.md`, `LICENSE` and `LICENSE-EXCEPTION.md`. The rules are in
`cmake/packaging.cmake`. The package step fails if the folder would hold the
SDRplay API's DLL (the program loads it from the user's own SDRplay install)
or a known-call list (`MASTER` or `MASTER.*`, any `.scp` or `.dta`):
`cmake/check_package_contents.cmake`, itself tested by the ctest test
`Package.ContentsCheck`. It also fails for a configuration other than
Release, since the package's Qt DLLs are the release ones.

## Release hand test

Before a release, on the unzipped package, on a Windows machine with the
SDRplay API installed. Items marked *his say* touch hardware and run only when
the owner runs them.

1. Unzip into a new folder; double-click `kz4ap-skimmer.exe`: the window opens
   idle, with no error box.
2. `kz4ap-skimmer.exe --help` shows the options and the settings file's path in
   a message box (a Windows program without a console); with its output
   redirected (`--help > help.txt`) it writes them to the file instead.
3. **Open...** a recording: the waterfall fills, tracks appear in the track
   list, calls in the call list, call labels on the waterfall.
4. Click a marker, a track row and a call: the text pane follows each.
5. Transport: Pause, Restart, Speed 1x to Max, drag Position; the decoders
   start afresh after a seek.
6. Waterfall: Auto floor on and off, Floor and Range change the colors.
7. Mode *Decoder only*: no call list or call labels; back to *Skimmer*: they
   return. List *Signed calls only* thins the list.
8. Known calls: **Open list...** a MASTER.SCP file; **No list**; a MASTER.DTA
   is refused with a reason.
9. **Download MASTER.SCP**: it downloads, the Known calls line shows the count,
   and the file is in `%LOCALAPPDATA%\kz4ap-skimmer`.
10. Listening (*his say*: the sound card): tick **Listen** on a recording at
    1x; click another signal and the sound follows; Pitch, Filter and Volume
    change it; untick and the sound device closes.
11. `--listen-wav OUT.wav` writes the sound to a file instead (no sound
    device).
12. Spot server: **Settings...**, enter a call, tick **Spot server**; the line
    shows the port and all network interfaces.
13. A logging program (N1MM Logger+, DXLog or Log4OM) with a telnet cluster at
    127.0.0.1 port 7300 connects, logs in and shows spots in its band map;
    `sh/dx` and `sh/version` answer in a telnet client.
14. With the port taken by another program, the box stays clear and the line
    says so.
15. SDR (*his say*): **Radio serial** empty, **Start radio** lists the radios
    and opens none; with the serial, the waterfall runs live, no ADC OVERLOAD.
16. SDR (*his say*): **Record**, then **Stop recording**; the file opens
    again with **Open...**.
17. On a machine without the SDRplay API, Start radio says the radio is not
    available and nothing else breaks.
18. Settings kept: change the Mode, the list, the Speed, the waterfall's scale,
    Listen's controls, the spot server's settings and the window's layout;
    quit and start again: all are as left.
19. `--no-settings` starts at the defaults and leaves the saved file alone;
    deleting `%LOCALAPPDATA%\kz4ap-skimmer\settings.ini` restores the
    defaults.
20. `kz4ap-listen.exe IN.wav OUT.wav --khz F --start S --seconds 30` writes a
    clip; `kz4ap-resample.exe IN.wav OUT.wav` writes a copy.
21. Receiver audio (*his say*: it opens a sound device; on his station, where
    the SDR and the receiver share one antenna, stop the SDR first). The
    receiver's line out into the sound card's line in; `kz4ap-skimmer --plain`; **List
    devices**, pick the sound input the receiver feeds by its exact name; set
    **Channel** (on a K3's line out, for example, the main receiver is left),
    **CW pitch** to the receiver's, **Sideband** and **Dial** in kHz; any CW
    or SSB filter and the AGC as the receiver has them; **Start receiver
    audio**. The line names the device, channel and rate and reports no lost
    audio; the first pane's text matches the ear for the station tuned to the
    pitch, both sides of a QSO in turn. **Record receiver audio** writes a WAV
    file, its path and length on the status line; it refuses while nothing
    runs from the sound card. In the skimmer's window the same rows decode the
    audio and list calls at their RF; **Start radio** there replaces the
    receiver audio. Unplug the device while running: the line says it stopped
    and why.
22. Listening in the plain decoder (*his say*: the sound card).
    `kz4ap-skimmer --plain FILE.wav` with a receiver-audio recording (his
    K3 file, or one from **Record receiver audio**); tick **Listen**:
    *Receiver audio* plays the file as recorded, in step with the text, and
    **Volume** at 0 dB re the file sounds as the file does; *Followed
    signal* plays the first pane's station alone at the pitch, Pitch and
    Filter showing. **Pause** (and the space bar) stops the sound and the
    text together, **Resume** goes on; **Back 10 s** replays the sound while
    the text stands still, and the text goes on, with nothing repeated, once
    the sound has caught up. Started with `--speed 2` the line says a file
    is heard at 1x only and nothing plays. On the sound card (**Start
    receiver audio**) the line says listening is for a file. Quit and start
    again: Listen, the choice and both volumes are as left.
23. Removing: delete the folder, and `%LOCALAPPDATA%\kz4ap-skimmer` for the
    settings and the downloaded list; nothing else is left.

## Tests

`ctest --preset windows` (or `linux`) runs the C++ tests (GoogleTest) except
the long ones; the presets `windows-full-sweep` / `linux-full-sweep` and
`windows-measurement` / `linux-measurement` run those labeled `full-sweep` and
`measurement`.

The Python tests need Python 3.12 (the version CI uses):

    python -m venv .venv
    .venv\Scripts\python -m pip install -r training/requirements.txt    # Linux: .venv/bin/python
    .venv\Scripts\python -m pytest training -q

The figure tests skip unless `training/requirements-analysis.txt` (matplotlib)
is installed too.

CI (`.github/workflows/ci.yml`) runs on Windows and Linux: the Python tests,
the build, ctest, and `bench/smoke.sh`, which decodes one generated recording
with the Envelope and Matched decoders, fails if either is worse than
`bench/baselines/smoke.json` or `bench/baselines/smoke-matched.json` (CER and
stations detected), and fails if two runs of the same decoder differ.

## Test-signal generator

`kz4ap_synth.generate` writes a synthetic I/Q recording and, beside it, a
labels file (`.json`) with each station's true text, frequency, speed and
level:

    $env:PYTHONPATH = "training"    # Linux: PYTHONPATH=training before the command
    .venv\Scripts\python -m kz4ap_synth.generate --scenario band --signals 8 --duration 30 --seed 1 --out build/synth/band.wav

`--scenario single|band`, `--signals N`, `--duration S` (s), `--sample-rate HZ`
(default 192000), `--seed N`, `--wpm-min`/`--wpm-max` (WPM), and
`--snr-min`/`--snr-max` (S₅₀₀: key-down carrier power over noise power in
500 Hz, dB; defaults 10 and 30). `--help` lists the rest.

The stations' calls are drawn at random (`random_callsign` in
`generate.py`, `callsign` in `messages.py` for QSOs). By default
(`issued_only`) a US call keeps to the forms the engine's call grammar reads
from 47 CFR 97.3(a)(11): after AA to AL or NA to NZ at most two letters, and a
1x1 (K1A) never ending in X. Where the draw gives another form, the call is
changed without drawing again (AA3IQY becomes AA3IQ, K1X becomes K1Y), so a
seed's other draws stay the same. That is not every rule: the FCC also skips
three-letter suffixes that read as Q signals (QRA to QTZ are absent from its
file; a few old W calls end in QU), SOS and PIS, and the draw can still give
those (about 0.15% to 0.17% of draws).

Two suites are frozen and keep the old draws (`issued_only` off), so that
their recordings and every result recorded on them stay reproducible from the
seeds: the milestone-1 suite (`full`) and DEV2 (`dev2`, the tuning and held-out
set). DEV2 as built today has D17's keying edges (DEV2e); the copy on the Linux
machine that milestone D's D1b was first scored on is the first generation
(2026-10-06, 5 ms edges inside the marks).

D1b's generated call sets are rebuilt with the issued-only draw from committed
code, the files without such a call byte for byte as before:

- G2 and H2: `kz4ap_synth.suites generate --suite d1b-qso --seeds 2 --out DIR`,
  DEV2's QSOs of seeds 1 and 2 with the first generation's edges.
- The 100 stations: `kz4ap_synth.generate --scenario band --signals 100
  --duration 60 --sample-rate 192000 --seed 7 --min-spacing 500 --wpm-min 14
  --wpm-max 45 --snr-min 4 --snr-max 40`.
- The two contests, the two strong-pairs sets and the crowded band were made by
  review scripts over `kz4ap_synth` (`gen_attacks.py` and `gen_fresh.py`, kept
  in `build/review7/` on the Linux machine, not in the repository); rerun with
  today's generator they reproduce the files, the first strong-pairs set's audio
  aside (its labels match; it has none of the calls, so its file is kept).

`training/tests/test_messages.py` checks the rule against the FCC's list of
calls ever issued, `build/uls/ever.txt` of the main checkout (one call a line,
from HD.dat); elsewhere, set `KZ4AP_ULS_EVER` to that file's path, or the test
is skipped.

## kz4ap-bench

`kz4ap-bench` runs the engine over an I/Q recording and, given the generator's
labels, scores the decoded text (character error rate, CER, and detection) and reports CPU time in ms per
channel-second:

    build\windows\bench\Release\kz4ap-bench.exe build/synth/band.wav --labels build/synth/band.json
    build/linux/bench/kz4ap-bench build/synth/band.wav --labels build/synth/band.json

`--decoder envelope|matched|bank|viterbi|segmental` selects the decoder; the
bench's default is `matched` (the app's is `segmental`). `--oracle` gives each
labeled station its own channel instead of the detector's; `--json FILE`
writes the results; `--set NAME=VALUE` (repeatable) sets a field of the
segmental decoder's configuration (`engine/include/kz4ap/segmental/config.hpp`)
or the viterbi decoder's (`engine/include/kz4ap/viterbi/config.hpp`), in the
field's own unit. Run it with no arguments for the full usage. Each track's
final text (`text`) and its text as first published (`text_immediate`) are
both scored (`cer`, `cer_immediate`).

`kz4ap-calls` runs the callsign stage over a recording without the app and
writes the call list as CSV; see the comment at the top of
`bench/src/calls_main.cpp`.

## kz4ap-recording-check

Every recording is checked once, offline, before any result relies on it
(the owner's ruling of 2026-12-09, `docs/backlog.md`), and its verdict goes
in the register `docs/plans/data/recording-register.csv`: one row per
recording with its file name, verdict, key numbers, and the date and tool
version that checked it (no paths). The tool ports the scratch audit of
2026-12-09 (rec-audit-1) to the bench with the audit's thresholds; where it
departs from the audit, the code says "Departure:".

    build\windows\bench\Release\kz4ap-recording-check.exe REC.wav --out build\rec-check\out

It maps the 16-bit WAV (stereo I/Q, or mono audio) read-only, so the file's
pages are the operating system's cache, dropped and read again as needed; the
tool's own memory is about 0.5 GB for files up to about 1.5 h at 192 kHz
(measured on the Linux server over the 47 registered recordings: at most
0.47 GB of private memory, for 4 800 s at 192 kHz, while 3.6 GB of the file
sat in the cache; the repeat search's table, 0.4 GB, doubles beyond 1.5 h),
and `--inject` adds 4 bytes a sample (the codes are copied so they can be
changed). Run it at Idle priority. CPU: about 5 min (293 s, 267 s of it the
repeat search) per hour of 192 kHz recording on the desktop (40 m 2026-11-17
1230Z, a real recording); on the Linux server, a median of 188 s per hour
(124 to 381 s) over the 33 recordings of 192 kHz longer than 1 000 s. Beside `REC.wav` it reads the note `REC.txt`
(written beside the spare radio's recordings by the script that recorded them
with our app, outside the repository: `center_khz`, and
`recording_start_utc`, the app's launch time plus the run report's wall time
to the record step, about 0.1 s uncertain, which moves the timeline's start
by as much) and our app's run report `REC-report.txt`. The center frequency comes from `--center-hz`, else
the `auxi` chunk (HDSDR's and CW Skimmer's header), else the file name
(`14050kHz`), else the note, else the report; the start UTC from
`--start-utc`, else the note, else the report's `stream_start_utc` plus the
record step's stream time, else the `auxi` chunk. Codes are the file's
16-bit integers (32 768 codes = 1 FS).

1. **Cheap checks.** Clipped codes (a component at +32 767 or −32 768),
   zero runs (I = Q = 0) and frozen runs (one (I, Q) other than (0, 0)
   repeated), each of at least 16 samples (83 µs at 192 kHz; heuristic).
   The effective quantization step q_eff (codes): 2R + 1 over the codes
   occupied in [−R, R] of I, R = 1.5 × I's rms clamped to [8, 1 000] codes,
   when fewer than R are occupied (a file scaled up after quantization, as
   N2GZ's +32 dB re unity gain), else 1 (heuristic).
2. **Noise floor.** Hann-windowed FFTs of N samples (the least power of 2
   with rate / N ≤ 50 Hz) every 10 ms; once a second the floor
   σ = √(median bin power / ln 2), codes rms per complex sample (derived: a
   white Gaussian noise bin's power is exponential, its median ln 2 times its
   mean); its 5th percentile σ_p5 over the file sets the repeat threshold.
3. **Repeat search** (a *splice*: a stretch where x[n] = c x[n − L], or
   c conj(x[n − L]), for one lag L and one complex factor c, as when a
   buffer's stale contents are written again). Each window of 528 samples
   (33 sub-blocks of 16) is fingerprinted by the 32 signs of the differences
   of its sub-block energies Σ|x|², which no complex factor changes; a second
   fingerprint on sub-blocks offset by 8 samples must agree within 3 bits.
   Every position is looked up; every 61st is indexed (at most 4 per
   fingerprint). A hit is verified by the least-squares c: accepted when the
   residual is at most r_acc = min(3 q_eff, 0.35 σ_p5) codes rms per complex
   sample and at most 5 % of the window's power; then extended in 32-sample
   blocks (block rms ≤ 1.5 r_acc and ≤ 10 % of its power), then sample by
   sample (|error| ≤ 3 r_acc). Provenance: a false match leaves about √2 σ
   (derived), so 0.35 σ is 12 dB below it (heuristic margin); rounding a
   rotated copy to codes leaves about q_eff / √6 (derived), under 3 q_eff
   (heuristic); the window sizes, the stride, the 4 per key, the 3 bits and
   the 5 % and 10 % bounds are the audit's heuristics, kept because its
   positive controls passed with them (injected copies found 40/40, 60/60
   and 59/60 in real recordings; 71 runs, 9.48 s, in the HDSDR file).
   Windows under 3 q_eff rms, or with more than one tie among their energies,
   are not searched (`--min-rms` lowers the first: the quiet 2017 KC2LRC files
   needed 1 code). A repeat of 588 samples (3.1 ms at 192 kHz) or more always
   holds an indexed window; shorter ones may be missed. A lag under 528
   samples (2.75 ms at 192 kHz) is never found: an indexed window must lie
   wholly before the window looked up. `repeat_margin_dB_re_accept` is the
   smallest rejected residual in dB re r_acc; it means something only in a
   file with no runs (in a spliced file it measures the near misses beside
   the true runs, 0.2 dB re r_acc in 20 m 1855Z, and it can be negative,
   since candidates rejected by the 5 % bound alone count too).
4. **FT8 slot-grid timeline**, where an FT8 dial (1 840, 3 573, 5 357, 7 074,
   10 136, 14 074, 18 100, 21 074, 24 915, 28 074 or 50 313 kHz) lies in the
   span. FT8 stations transmit in 15 s UTC slots, from 0.5 s into the slot for
   12.64 s (the protocol's numbers), so the band's power is a clock. The power
   from dial + 250 to dial + 2 250 Hz (dB re 1 FS² per bin, every 10 ms, in
   the orientation with the stronger 15 s pattern) is cut into windows of 2
   slots, one a slot, and for files over 1 200 s also of 8 slots, one every
   4; each window's profile is fitted with that on/off template, and
   dev = the fitted phase minus the one the start UTC predicts is the file's
   time error there (minus the samples missing so far over the rate, plus
   the stations' common clock offset). A window's contrast is the mean band
   level over the template's on part minus that over its off part, so dB re
   the off part's level; windows under 1.5 dB re that level are not used
   (heuristic). **Unwrapping:** each change between used windows is read
   modulo 15 s, in [−7.5, 7.5) s. The 2-slot windows are one slot apart; each
   8-slot window is moved by the multiple of 15 s that brings it nearest the
   2-slot windows within its span, so the losses are followed slot to slot.
   What stays ambiguous is a single loss of 7.5 s or more within one slot
   pair (or across a stretch of unused 2-slot windows): it reads 15 s less
   (a loss of 9 s as a gain of 6 s, a loss of 15 s as none). Losses in our
   files arrive in pieces far under that; the cross-checks are the run
   report's wall time and the `auxi` chunk's span, each minus the file's
   length (step 5). The **net change** is the median dev of the last W minus
   the first W, W = min(300 s, span / 5) (heuristic), on the 8-slot timeline
   (the 2-slot one when FT8 is too brief for the 8-slot one's statistics); a
   loss shows as a negative change. A **change** is found where medians of 5
   windows each side differ by at least max(0.1 s, 5 × 1.2533 σ_w √(2/5)),
   σ_w a window's scatter (5 standard errors, derived; 0.1 s heuristic), and
   persists in medians over 300 s (the audit's detector, on the 2-slot
   timeline). Its **place**, `from_s` to `to_s`, runs from the center of the
   last window at the old level to the center of the first at the new one:
   the old level, a straight line and the new level are fitted to the
   windows near the detector's run (least absolute deviations; each window
   between the levels costs one window's scatter, a heuristic). A sudden loss
   gives adjacent windows, 15 s apart, and lies between their centers, give
   or take the few seconds within which a window centered near the loss reads
   either level; a change over several windows is one span, marked
   *gradual*, with its total. **Parts:** losses closer than about 5 windows
   (75 s) fall in one detector run, which that fit would place as a single
   step at the larger (the HDSDR file's 0.78, 5.33 and 0.73 s losses at
   210–225, 270–285 and 300–315 s read as one at 270–285 s). So every pair
   of adjacent windows (q − 1, q) near the run whose change, in the change's
   direction, reaches the step threshold across both neighbors (the least of
   dev[j] − dev[i] over i in {q − 2, q − 1} and j in {q, q + 1}, so a single
   garbled window is not a part) is a part, and the span is widened to cover
   them all; two or more parts are listed with their changes (that least
   change across both neighbors, so a single window's scatter each). In
   clean files station-mix swings of up to about 0.5 s that last two
   windows make parts too, so spans there are wider than any loss would
   need (a monotone fit did not separate them either; heuristic). A change
   is marked *uncertain* unless it exceeds 0.75 s (heuristic: the largest
   change in a clean spare-radio file is 0.73 s, 30 m 1529Z, of either sign,
   from which stations dominate a slot) or a repeated run lies within 15 s
   of its span; an uncertain change still counts in the sizes and should be
   cut with the others. Its **size** is the median dev of the windows
   after it minus that of the windows before it, each side up to 300 s and
   never past a neighboring change, so changes less than 300 s apart are not
   counted twice: the sizes add up to the net change, less any drift between
   the changes. Its standard error is 1.2533 σ_w √(1/n_before + 1/n_after),
   n the windows each side. The **fold period** is the period (12 to 18 s,
   by 2 ms, then 0.1 ms) that best folds the band power (the folded
   profile's 95th minus 5th percentile, dB re the 5th percentile's level); a
   sample-rate error e shows as 15 s × (1 + e), samples missing evenly as a
   shorter period. Resolution: about ±0.1 s per hour in our files and
   ±0.5 s in the 2017 files (which stations dominate a slot is a systematic
   effect, not noise). It needs about 2 min of FT8.
5. **Hints**, which decide nothing while the FT8 timeline is there: the run
   report's wall time minus `radio_received_samples` / rate, and its wall
   time from `record` to `stoprecord` minus the file's length (the
   pipeline's delay at stop shows there too); the `auxi` chunk's stop minus
   start minus the file's length.

**Verdict** (heuristic thresholds, set on the audit's 47 recordings unless
stated):

- *spliced* if any repeat is found;
- *losing samples* if the net change is at most −max(0.3 s, 3 × the step
  threshold); or if the fold period is 5 000 ppm or more short of 15 s
  (e = period / 15 s − 1) and either the loss is too fast for the timeline
  to see (tested first: a fold of F slots smears the pattern by
  |e| × F × 15 s, and at 1.18 s or more, half the 2.36 s off part of an FT8
  slot, 15 − 12.64 s, the half heuristic, the net change is no measure; the
  evidence says so) or the timeline agrees in size: the net change is at
  most −0.3 s and at least half (heuristic) the e × span that samples
  missing evenly would lose over the timeline's span;
- *unknown* if the net change is otherwise beyond ±max(0.3 s, the step
  threshold); if the fold period says a loss the timeline does not show (a
  false peak, from weak FT8 or another periodic signal, is the likelier
  cause); if a hinted loss is 7.5 s or more beyond the timeline's (a single
  loss the timeline may read 15 s less); or, with no FT8, if a hint shows
  0.3 s or more. *spliced, loss unknown* combines the first and this;
- *dropouts* is added ("clean" becomes "dropouts", "losing samples" becomes
  "losing samples, dropouts") for any zero or frozen run of 16 samples or
  more that starts after the first 0.1 s and that chance does not explain
  (the coordinating session's rulings of 2026-12-09: a driver that fills a
  lost buffer with zeros loses samples without moving the time; the first
  0.1 s is start-up, the owner's K3 file has 25 ms of such runs there; in a
  quiet file runs of 16 equal codes occur by chance). For a run of L samples
  of value v = (I, Q), p is the share of pairs of samples (k − 1, k) with
  sample k − 1 equal to v whose sample k equals v too, counted 1 s either
  side of the run (1 to 1.1 s for zero runs, which are counted in 0.1 s
  blocks); E = N p^(L − 1), N the file's samples, bounds the expected
  number of runs of at least L samples by chance. Derivation: for a
  first-order Markov chain a run of v starts where the chain enters v, at a
  rate P(v) (1 − p) per sample, and lasts at least L samples with
  probability p^(L − 1), so the expectation is N P(v) (1 − p) p^(L − 1)
  (for independent samples, p = P(v): N (1 − p) p^L). E drops the factor
  P(v) (1 − p) ≤ 1/4: it needs no estimate of P(v), holds for correlated
  samples to first order, and errs toward calling a run chance. The run
  counts if E < 0.01 (heuristic). p is conditioned on v because in a quiet file v is the
  commonest value: in white noise of 0.3 codes rms per component a sample
  equals its predecessor 68 % of the time over all values but 82 % after
  (0, 0). With no pair from v outside the run, p = 0 and the run counts.
  Other runs beside it would bias p: another dropout makes it near 1 (N2GZ's
  fills come in clusters with gaps of 3 to 29 ms, in a file where (0, 0) is
  otherwise rare), while leaving out a quiet file's chance runs makes it too
  low (0.79 instead of 0.82 above). So p is estimated twice: first with
  every run of 16 samples or more left out, then with only the run itself and the runs
  the first pass counted left out; the second gives E. p is a one-step
  (first-order) estimate: in band-limited audio, where neighboring samples
  are correlated, a run that has lasted may be likelier to go on than p
  says, so E may be low there (a known limitation). E and p are in
  `NAME.code-runs.csv`. A run that ends the file is a truncation (a writer
  padding or repeating its last buffer): reported, not a dropout;
- *clipping* is added when more than 10⁻⁵ of the codes are at full scale
  (heuristic: about 4 clipped codes a second at 192 kHz, single impulses
  below it; the gain tests' 1 and 4 clipped codes are 2.6 × 10⁻⁷ and
  3.5 × 10⁻⁷ of theirs); the count and the share are always reported;
- *clean* otherwise. A check that did not run is named: *(no FT8 check)*,
  *(no repeat search)*. An `--inject` run's verdict reads *injected test
  (K copies), not a verdict: …*.

0.3 s is twice the largest |net change| of the 27 clean spare-radio files
(0.14 s) and under the smallest loss found (0.77 s); the factor 3 asks about
0.6 to 1.2 s of the 2017 files' coarser timelines; 5 000 ppm is far beyond a
sample clock's error (the RSP1A within 20 ppm) and the scan's step. A fold
period off by 300 ppm or more is noted, not judged.

**Output** in `--out`: `NAME.check.csv` (one row: verdict, evidence and the
numbers, including `cpu_s`; `options`, every option given that can change a
result; `checked_by`, the tool's version), `NAME.runs.csv` (each repeat:
start, end, lag, `gain_dB_re_unity`, phase, residual and signal codes rms),
`NAME.timeline.csv` and `NAME.steps.csv` (both folds; each change's
`parts`, `from-to:change` joined by `/`, and `uncertain`),
`NAME.code-runs.csv` (zero and frozen runs: start, length, `p_equal`,
`chance_expected`, `ends_file` and `dropout`, 1 if the run counts). Every
dB column names its reference: `contrast_dB_re_off`,
`ft8_period_contrast_dB_re_p5`, `ft8_fold_contrast_dB_re_p5`,
`repeat_margin_dB_re_accept`, `gain_dB_re_unity`. `--inject K SEED`
adds K random copies to the samples in memory as a positive control and
writes `NAME.inject.csv`. In the register, a row checked by the tool takes
its numbers from `NAME.check.csv` (`dropout_runs` and `options` among them)
and its `checked_by` adds the commit; its
`ft8_steps` are the changes of the 2-slot timeline
(`from-to s[ gradual]:size s+-error s[ parts from-to:change/…][ uncertain]`,
`;` between changes): the damaged windows are these spans, every change
listed, the uncertain ones marked. Not ported from the audit: the JT65
timeline, the per-second level table and the near-miss list.

Known limitations, not fixed:

- The unwrapped timeline's anchor is not rounded to a multiple of 15 s:
  when its first five windows straddle ±7.5 s, every dev of that timeline
  shifts by up to the windows' scatter (the net change does not).
- Without a start UTC, the reference phase is a linear median of circular
  phases (clustered at 14.9 and 0.1 s it can read 7.5 s); every FT8 row in
  the register has a start UTC.
- `ft8_slope_with_steps_ppm` splits its stretches at the detector's place
  `t_s`, not at the fitted span, and windows inside spans bias it; use
  `from_s` and `to_s` for places.
- Cost in a pathological quiet file: each frozen run scans 2 s of samples
  and each run's estimate loops over its neighbors; a quiet hour at 192 kHz
  with a DC offset could hold millions of chance runs (about 10¹² steps).
  No recording is near this (K3 has 19 runs).
- On Windows, a file another program holds open for writing (a recorder
  still running) cannot be mapped, and the tool falls back to copying it
  into memory (2.8 GB an hour at 192 kHz), shown only on the last stdout
  line.

## Named suites

`kz4ap_synth.suites` generates many recordings at once, scores them with
`kz4ap-bench`, and summarizes CER, character and word-space errors,
first-word errors, the S₅₀₀ where CER crosses 0.10 and 0.05 (each with a
bootstrap 95% interval), and CPU time per channel-second:

    $env:PYTHONPATH = "training"
    .venv\Scripts\python -m kz4ap_synth.suites generate --suite full --seeds 3 --out build/suite/full
    .venv\Scripts\python -m kz4ap_synth.suites run --out build/suite/full --bench build\windows\bench\Release\kz4ap-bench.exe --decoder segmental --decoder matched
    .venv\Scripts\python -m kz4ap_synth.suites summarize --out build/suite/full

The suites are `smoke` (the CI recording), `full` (sized for `--seeds 3`),
`dev2` (the jittered development set) and `n2` (its noise-only group). A run
writes into `results/DECODER`, or `results/NAME` with `--name NAME`, and
refuses a folder that already holds results: give a new `--name`, or pass
`--overwrite` to replace the test cases it runs, or `--skip-existing` to
resume. `--jobs N` runs N bench processes at once. The module's docstring
(`training/kz4ap_synth/suites.py`) describes the groups.
