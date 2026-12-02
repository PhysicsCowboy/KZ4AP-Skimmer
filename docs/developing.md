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
