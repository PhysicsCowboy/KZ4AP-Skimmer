# KZ4AP Skimmer user guide

`kz4ap-skimmer` shows a band as a waterfall and decodes every CW signal on it,
from an I/Q recording or a live SDRplay radio (receive only), or a receiver's
audio from a sound card or a WAV file ("Receiver audio" below). Building it is
described in [developing.md](developing.md). On Windows the program is
`build\windows\app\Release\kz4ap-skimmer.exe`; on Linux
`build/linux/app/kz4ap-skimmer`.

    kz4ap-skimmer RECORDING.wav

With no argument it opens idle: press **Open...** for a recording, or type your
radio's serial number in **Radio serial** and press **Start radio**.

## Installing

On Windows, unzip `KZ4AP-Skimmer-<version>-win64.zip` anywhere you can write
(your Documents folder, for example) and double-click `kz4ap-skimmer.exe` in
the folder it makes. There is no installer, and the program writes nothing to
the registry; the folder holds everything the program needs except the SDRplay
API, which the radio needs installed from SDRplay (see The radio). Windows may
warn that the program is from an unknown publisher, since it is not signed.

The program keeps its settings in `%LOCALAPPDATA%\kz4ap-skimmer\settings.ini`
and a downloaded MASTER.SCP beside it (see Settings kept between runs). To
remove the program, delete its folder, and `%LOCALAPPDATA%\kz4ap-skimmer` for
the settings and the list.

## The window

- **Waterfall.** The whole span of the recording or radio (on receiver audio,
  100 to 3000 Hz of audio; see "Receiver audio"). A marker above it
  shows each signal the program is following. **Auto floor** holds the color
  scale's floor 5 dB below the median bin power; **Range** sets the scale's
  span in dB above the floor.
- **Track list** (left table): one row per signal found, with its frequency in
  kHz, speed in WPM, level at birth (dB above the noise floor, in one 23.4 Hz bin) and decoded
  text. Data and speech signals also open rows here, and some stay; the call
  list does not take them.
- **Call list** (right table, skimmer mode only): one row per call read well
  enough to report, with its frequency in kHz, when it was last heard, how
  many times it was read, and how: *signed* (sent after DE, CQ or TEST, or
  before K, KN or AR), *bare* (alone, or sent twice), or *named* (only by
  another station, so the frequency is that station's). Click a heading to
  sort. The status bar's "Calls" counts the rows.
- **Text pane** (under the waterfall): click a signal on the waterfall, its
  row in the track list, or a call in the call list (the track nearest its
  frequency within 30 Hz). On the waterfall, a click in the band of triangles
  above the picture takes the nearest marker within 8 pixels; a click in the
  picture itself takes a marker only within the click's reach: 30 Hz, or one
  pixel if a pixel is wider (about 108 Hz with 192 kHz across about 1 780
  pixels), so that a click on a station is not taken by a neighbor's marker.
  The pane shows that signal's text as it is decoded, with its frequency in
  kHz, speed in WPM and whether it is still live. It keeps following the
  station when its track ends and a new one starts within 30 Hz.
- **Clicking a signal before it has a marker:** a new signal gets its marker
  and its row only once its text reads as plausible, typically a few seconds
  after it starts (with the segmental decoder). Click it in the waterfall's
  picture anyway: with no marker within the click's reach, a white dashed line
  marks the frequency clicked, the pane says "Waiting for a signal at" that
  frequency in kHz, and the pane follows the first live track listed within
  the click's reach as soon as there is one. A click on a marker, on the track
  list or on the call list ends the wait, and so does the end of the stream (a
  recording's end, or stopping the radio or receiver audio).
- **Calls on the waterfall** (skimmer mode): each call in the call list whose own station
  was heard at its frequency (within 300 Hz) in the last 60 s of stream is
  written at the top of the waterfall beside that frequency: white if heard in
  the last 16 s, gray before that, in up to three rows. A call only named by
  others gets no label.
- **Transport:** Pause, Restart, **Speed** (1x real time to Max), and
  **Position**, which seeks in a recording; the decoders start afresh from
  there.

## Skimmer and decoder-only modes

**Mode** selects *Skimmer (calls)*, the default, or *Decoder only*: a plain
CW decoder with the waterfall and the text and no call search, call list or
known-call list (`--decoder-only`).

**List** selects *All calls*, the default, or *Signed calls only*: calls sent
at least once after DE, CQ or TEST, or before K, KN or AR (`--signed-only`).

A call is reported once its readings add up within 30 min, anywhere in the
band. A call not on the known-call list needs three readings (the default
Strictness, below). A call on the list
needs one reading that is signed, named, sent twice or beside 5NN, or two bare ones. Less
common forms not on the list have counts of their own, which apply only where
they are above the Strictness: four letters after the digit (VK3FABC), no digit
but the prefix's (C6AGU, E7DX), two or more digits (W100AW), words of CW with a
call's form (DJ5NN) and calls made of dit runs (E5E) need four readings, or
three if signed; shapes of numbers sent in cut digits (5T7R) need five, or two
if signed; 1x1 calls (N4A) three, or two if signed. So at the default no call
not on the list is reported on fewer than three readings, signed or not. Words like R5NN need a signed reading. A call
appears about 10 s after the reading that qualifies it. The rules and their
values are in [signal-processing.md](signal-processing.md), section 11.

**Strictness** sets how many readings a call not on the known-call list
needs, in points: a whole word read as the call is 1 point, a reading with a
stray letter taken off or with its letters joined from pieces less (0.5 and
0.75). The default, 3, is the three readings above; 1.5 to 5 in steps of 0.5
(`--strictness POINTS`). Once chosen, a setting is kept; left at the default,
it follows the program's default. A stricter setting reports fewer false calls, but
also fewer real ones, and later. Calls already reported stay when it is raised.
The less common forms still need their own counts when those are higher, and
a call on the known-call list needs what it needed, never more than a call not
on it.

## Listening

Tick **Listen** to hear the signal the text pane follows through the
computer's default sound output, as a CW receiver would play it: the signal's
carrier at the **Pitch** (default 600 Hz, 200 to 1500 Hz), through a CW
**Filter** (default 200 Hz wide, measured between the points 6 dB below its
passband; 100 to 1000 Hz, and at most 2.5 times the pitch). The filter is
centered on the pitch unless it is wider than 1.43 times the pitch: then it
moves up so that it does not reach below 0 Hz of audio, and the signal sits
below its center, still in its flat part. Automatic gain control holds
signals at one level, and the **Volume** sets the sound below it (dB re that
level; default −10 dB). Click another signal on the waterfall, in the
track list or in the call list, and the sound switches to it; when a station
drifts, the sound follows it as the text pane does. While the pane waits at a
frequency clicked on the waterfall, the sound plays that frequency, and moves
to the track's own frequency (within the click's reach) once it is listed. The sound device is opened
only while Listen is ticked.

A recording is heard at 1x speed only: at other speeds, or paused, listening is
silent. The line beside the controls says what is heard, the delay from the I/Q
samples to the speaker (about 0.15 s), and the processor time listening takes.
If the computer cannot decode the recording in real time, the recording plays
slower and the sound breaks up. No sample is ever louder than 0.9 of full scale.

Options: `--listen` starts with listening on; `--pitch HZ`,
`--listen-width HZ` and `--volume DB` set the controls; `--listen-wav FILE`
writes what would play to a WAV file (mono, 16-bit, 48 000 samples/s) instead of
the sound device.

## Receiver audio

The program also decodes a receiver's audio: what you hear from your own
radio, taken into a sound card (its line out into the computer's line in), or a
WAV file of it. The row **Receiver audio (sound card)** and the row below it
set it up:

- **Device**: the sound input your receiver's audio goes into (the line in
  its line out feeds), by its name exactly as Windows lists it. **List
  devices** reads the system's list into the box; nothing is opened by
  listing. Two inputs of one name are listed as "NAME #1" and "NAME #2", in
  the system's order. With no name, nothing is opened: the program never takes the
  default device by itself. Only that device is opened, and only while receiver
  audio runs.
- **Channel**: *Left*, *Right* or *Both* (their mean). A K3's line out, for
  example, carries the main receiver on the left and the sub receiver on the
  right.
- **Receiver's CW pitch** (default 600 Hz): the tone a station on the dial frequency is
  heard at. **Sideband**: *USB* (CW's usual) or *LSB* (CW reverse).
  **Dial**: the radio's dial frequency in kHz, typed in (radio control comes
  later); *unknown* leaves frequencies as audio tones.

The receiver's filter is not a setting: the program learns it from the audio,
as the noise level at each audio frequency, within a few seconds of the start
(any filter, a 200 Hz CW filter or a 2.7 kHz SSB one), and follows the
receiver's AGC as it moves that noise.

Press **Start receiver audio**. Every signal from 100 to 3000 Hz of audio is
decoded as on the SDR, and in skimmer mode its calls are listed at RF = dial +
(audio − pitch) on USB, dial − (audio − pitch) on LSB. The waterfall shows
those 100 to 3000 Hz and 100 Hz beyond, RF rising to the right on either
sideband, in kHz when the dial is known (else in audio Hz, negated on LSB); its
automatic color scale follows the noise inside the receiver's filter, so that a
narrow filter's noise shows as texture and the rest stays dark. A WAV file
opened with **Open...** that has one channel is read as receiver audio with the
same settings. A change of pitch, sideband or dial starts the stream afresh. The line
beside the button names the device, its channel and rate, and any audio lost
because the computer fell behind (each gap 4 to 6 s).

Each window decodes one input at a time: in the skimmer's window, **Start
radio** replaces receiver audio, and **Start receiver audio** (or opening a
recording) replaces the radio. Separate windows run separate inputs at once:
the SDR in the skimmer's window and receiver audio in a plain decoder's window
(**Plain decoder...**), or receiver audio in several windows, each from its own
sound device (two receivers on two sound cards, for example). Closing the
skimmer's window closes the plain decoders it opened. The line also gives the sound card's buffer as Windows granted it
(about 1 s), and says so if the sound card delivers nothing for 5 s, sends only
zeros for 5 s (muted, or blocked in Windows' privacy settings: Settings,
Privacy, Microphone), or has had a gap in its deliveries (audio lost; said for
10 s, the total in the report). A sound card whose clock runs a little slow or
fast is not a loss: the report gives its rate against the computer's clock in
ppm.

Levels and SNRs on receiver audio are the receiver's, after its gain, filter and
AGC: they are not comparable with the SDR's, even in the same bandwidth. dBFS is
relative to the sound card's full scale (a full-scale sine reads 0 dBFS).
The radio's AGC may stay on (tested with a fast and a slow AGC on generated
audio, and on a K3's fast AGC); the quieter the AGC keeps the noise behind a
strong signal, the less a weak one beside it can be read.

## The plain decoder

`kz4ap-skimmer --plain` (or **Plain decoder...** in the skimmer's window) opens
a small window that only decodes: one to three signals of the receiver's audio
as text, with no call list. Under the receiver-audio rows, a short waterfall
shows 100 to 3000 Hz of the audio (and 100 Hz beyond), audio frequency rising
to the right on either sideband; under it, the text panes (**Signals**: 1, 2
or 3).

- The first pane, with **Nearest the pitch** ticked (the default), follows the
  live signal nearest the CW pitch, within 250 Hz, as a radio's own decoder
  does: tune a station to the pitch and its text appears. It moves to another
  signal when that one is more than 50 Hz nearer the pitch, when its own ends
  or leaves the 250 Hz, or at a turnover: when another signal within the 250 Hz
  has sent four characters since the followed one fell silent (the other
  station of a QSO answering, a few Hz off). The text shown so far stays, so
  the pane reads as the QSO went.
- A click on a signal's marker on the waterfall puts that signal in the pane
  whose round button is set (and the next click in the next pane). A pane
  filled by hand stays on its signal; **Clear** empties it.
- Each pane's header gives the signal's audio frequency, its RF when the dial
  is known, its speed and whether it is still live.

`kz4ap-skimmer --plain FILE.wav` decodes a WAV file of receiver audio as it
plays in real time (its channel as the Channel box says; *Both* reads the left
one, and a mono file its one channel whatever the box says); `--plain --sound-card --audio-device NAME` starts the sound card at once.
A change of sideband starts the stream afresh; the pitch and dial
only move the first pane's aim and the labels.

**Listening to a WAV file.** Tick **Listen** (in the row under the
receiver-audio controls) to hear the file through the computer's default sound
output as it is decoded, and compare your copy with the text:

- **Receiver audio** (the default): the file's audio as recorded, its channel
  as the Channel box says. The **Volume** is in dB relative to the file's own
  level: 0 dB plays it as recorded, −40 to +20 dB. Nothing louder than full
  scale is played; if the volume pushes the audio past it, the status line says how
  many samples were clipped.
- **Followed signal**: the first pane's signal alone, through the same CW
  filter, pitch and automatic gain control as the skimmer's Listen (see
  Listening; the **Pitch**, **Filter** and volume are the skimmer's, shared).

The sound plays in step with the decoding, at real time. The text of a
character appears on screen about **0.7 s after you hear it end at 25 WPM,
and about 1.1 s at 9 to 13 WPM** (medians; nine characters in ten within
1.0 s at 25 WPM and 1.5 s at the slower speeds; measured on generated QSOs). That is the decoder's own
delay, about 7 to 14 dits: it decides a character once enough of what follows
has come, and it corrects what it has written as later signal firms it up.
The sound itself reaches the speaker about 0.1 s after the decoder reads it.

- **Pause** (or the space bar) stops the file: its sound and its decoding stop
  together, and **Resume** goes on from there.
- **Back 10 s** plays the last 10 seconds of sound again (to the file's start
  if less has played). The decoding waits meanwhile, and goes on where it was
  once the sound has caught up: the text already shown is not decoded again.
  Press it again to go further back.

Listening is for a file only: on the sound card you hear your radio itself.
A file is heard at 1x speed only. The plain decoder plays a file at 1x
unless `--speed` says otherwise; at any other speed listening stays silent
and says so. The sound device is opened only while Listen is ticked and a
file plays. `--listen` starts with Listen ticked; `--listen-wav FILE` writes
what would play to a WAV file instead of the sound device.

**Record receiver audio** writes the receiver's audio, as the sound card
delivers it, to a WAV file (16-bit mono at the card's own rate) until pressed
again (**Stop recording**) or receiver audio stops. It asks where to save it
(by default `receiver-audio_DATE_TIMEZ.wav` in the last recording folder), and
the status line shows the file's path and the audio's length in seconds while
it records. It works only while receiver audio runs from the sound card; with
none running it says so and records nothing. Such a file opens again with
**Open WAV...**, to decode it as often as wanted, or to send.

## Spot server

The spot server sends the call list's calls as spots to logging and contest
programs (N1MM Logger+, DXLog, Log4OM and others that take a DX cluster by
telnet), so that they appear in the program's band map and spot window. It is
not a feed to the Reverse Beacon Network: it serves the programs that connect
to it, on this computer or another.

1. Press **Settings...** on the Spot server row and enter your call (the spots
   carry it as `DX de YOURCALL-#`): up to 12 letters, digits, `/` or `-`,
   kept as you type it (`KZ4AP-2` stays `KZ4AP-2`); one the spots cannot carry
   is refused with the reason. The port is 7300 unless you change it.
2. Tick **Spot server**. The line beside it shows the port, how many programs
   are connected and logged in, and how many spots have been sent. If the port
   is taken by another program, it says so and the box stays clear: choose
   another port in Settings.
3. In the logging program, add a telnet cluster (a "DX cluster" or "telnet"
   node) with host `127.0.0.1` (or `localhost`) and port `7300`, and connect.
   A program on another computer uses this computer's name or address instead.
   When it asks for a call, it sends yours. Most programs do this by
   themselves once the cluster is set up; with a plain telnet client, type
   your call at `Please enter your call:`.

To look at the feed by hand, connect any telnet client to `127.0.0.1` port
7300 (PuTTY with connection type Telnet, for example), and type your call.

**A spot** is one line, in the 75 columns a local skimmer program's telnet
lines use (measured on such a program's output):

    DX de N0CALL-#:  14025.0  K1ABC          12 dB  25 WPM  CQ            1234Z

the skimmer's call, the frequency in kHz to 0.1 kHz, the call, the
signal-to-noise ratio, the speed, CQ (or DE, or nothing) and the time in UTC
(hhmm). The SNR is in dB in a 500 Hz bandwidth, an estimate of the key-down
signal's power over the noise in 500 Hz, the convention the Reverse Beacon
Network uses: the program measures the signal's average power over the noise,
which reads lower than the key-down power by about the keying's duty cycle,
and adds 4.05 dB for it. Measured on clean computer-generated CW (the carrier
anywhere within the detector's 5.9 Hz frequency bins, 15 to 35 WPM, 10 to 30
dB SNR in 500 Hz): the estimate lies within 0.9 dB of the true value in 90% of cases and
within 1.0 dB in all; it reads high for slow keying and for a carrier at a
bin's center, low for fast keying and for a carrier between bins. Fading moves
it more. The speed is the decoder's, in
words per minute. For a recording, the time is the recording's own (from its
header) when it is known.

**Which calls.** By default every call the call list reports, as the list
shows them; **Spot only calls read calling CQ** in Settings sends only those
the list marks CQ (read after CQ or TEST). A call is spotted once when it is
reported, and again only when it is heard again 10 minutes or more after the
reading it was spotted on (the Reverse Beacon Network's skimmers wait 10
minutes too), or sooner when it moves more than 500 Hz or is first read as DE
or calling CQ. A call that the list later takes back stays spotted: a DX
cluster has no way to withdraw a spot. No spots are sent in decoder-only mode,
or while the stream's center frequency is unknown (give `--center-khz` for a
recording without one).

**Who can connect.** The server listens on every network interface, IPv4 and
IPv6 (IPv4 alone where the computer has no IPv6, and the line says so), so a
program on this computer or on any computer that can reach it may connect.
At most 32 programs at once. A program that
stops reading falls behind by at most 256 KiB of spot lines (about 3 400
spots) and is then disconnected, so it never holds up the others or the
decoders; a program that sends commands faster than it reads the answers is
answered only as it reads. A connection that has not given a call within 60 s
is closed; a logged-in program may stay silent as long as it likes.

**What a program can send.** After the call, the server answers these
commands; anything else gets a short reply and changes nothing:

| Command | Meaning |
|---|---|
| `sh/dx [n] [call]` | The latest n spots (10, at most 100), oldest first; only calls beginning with `call` if given. `show/dx`, `sh dx 20` and `sh/dx/20` work too. |
| `set/skimmer`, `set/noskimmer` | Spots on (the default) or off for this connection. |
| `sh/version` | The program's version. |
| `help` | The commands. |
| `bye` | Close the connection (also `quit`). |

Options: `--spot-server` starts with the server on, `--spot-port PORT` and
`--spot-call CALL` set its port and call.

## Known-call lists

**Known calls** takes an optional list of calls in MASTER.SCP's format: a
text file of one call a line. None ships with the program. The call list works
without one.

- **Open list...** loads your own file (`--known-calls FILE`).
- **Download MASTER.SCP** fetches Super Check Partial's list and uses it. It is
  kept in `%LOCALAPPDATA%\kz4ap-skimmer` on Windows
  (`~/.local/share/kz4ap-skimmer` on Linux) and fetched again only when you
  press the button again.
- **No list** goes without.

A binary list (MASTER.DTA) is refused, as is a file with no call in it.

## Command-line options

`kz4ap-skimmer --help` lists them all. The main ones:

| Option | Meaning |
|---|---|
| `RECORDING.wav` | Open this I/Q recording. |
| `--decoder NAME` | `segmental` (the default), `envelope`, `matched`, `bank` or `viterbi`. |
| `--speed X` | Stream seconds per second of wall clock, or `max`. |
| `--threads N` | Threads for the channels (default: half the machine's). |
| `--decoder-only`, `--signed-only` | As the Mode and List boxes. Not together. |
| `--strictness POINTS` | As the Strictness box: 1.5 to 5 points in steps of 0.5 (not with `--decoder-only`). |
| `--known-calls FILE` | A known-call list (not with `--decoder-only`). |
| `--calls FILE` | Write the call list as CSV when the stream ends. |
| `--quit-at-end` | Quit when the stream ends. |
| `--center-khz KHZ` | The radio's center frequency in kHz, or a recording's in place of its header. |
| `--mirror` | The recording's spectrum is inverted (an SDR on a transceiver's IF output). |
| `--radio`, `--sdrplay-serial SERIAL` | Start that radio at once. |
| `--rate HZ` | The radio's sample rate: 96000, 192000, 384000 or 768000 Hz. |
| `--gain-reduction DB`, `--lna-state N` | The radio's IF gain reduction (20 to 59 dB) and LNA state (0 to 9, 0 the most gain). |
| `--list-sdrplay` | List the SDRplay radios' serial numbers and models, open none, and quit. |
| `--radio-fill-gaps` | Fill the skips in the radio's sample numbers, up to 2 s each, with silence (off by default: the skips are unverified; see "The radio"). |
| `--radio-trace FILE` | Write a CSV line for every block and event the radio's driver delivers (about 0.55 GB an hour at 192 kHz; see "The radio"). |
| `--listen`, `--listen-wav FILE` | Start with listening on, to the sound device or to a WAV file (with `--plain`: the WAV file being decoded). |
| `--pitch HZ`, `--listen-width HZ`, `--volume DB` | Listening's pitch, filter width and volume. |
| `--spot-server`, `--spot-port PORT`, `--spot-call CALL` | Start with the spot server on; its port and the call its spots carry. |
| `--sound-card`, `--audio-device NAME`, `--audio-channel left\|right\|both` | Start receiver audio at once, from that sound input and channel (not with `--radio`: the skimmer's window runs one input at a time). |
| `--pitch-hz HZ`, `--sideband usb\|lsb`, `--dial-khz KHZ` | The receiver's CW pitch, sideband and dial frequency (0: unknown). (`--passband-hz`, an older version's, is ignored: the filter is learned from the audio.) |
| `--plain` | Open the plain decoder instead of the skimmer (with a WAV file of receiver audio, or `--sound-card`). |
| `--fake-audio-input FILE.wav` | For tests: a WAV file stands in for the sound card (one device, named "WAV file (no sound device)"); no device is listed or opened. |
| `--no-settings`, `--settings FILE` | Use no saved settings, or keep them in FILE. |

## Settings kept between runs

When the program quits it saves, in `%LOCALAPPDATA%\kz4ap-skimmer\settings.ini`
on Windows (`~/.config/kz4ap-skimmer/settings.ini` on Linux; `--help` prints
the path): the Mode, the List filter, the Strictness (choosing the default saves
nothing, so that you follow the program's default, even a later one, until you
choose another), the known-call list (your file's path, or
the downloaded copy, read from disk only), the Speed, the radio's serial,
center, rate, IF gain reduction and LNA state, the waterfall's auto floor,
floor and range, Listen and its pitch, filter and volume, the plain decoder's
Listen (on or off, Receiver audio or Followed signal, and the receiver
audio's volume), the spot server (on or
off, its call, port and which calls), receiver audio's device,
channel, pitch, sideband and dial (the plain decoder saves these and its
Listen when started as `--plain`; one opened with the skimmer's **Plain
decoder...** button saves nothing), the window's size and
layout, the tables' columns and sort, and the last recording folder. A saved list that is gone or refused leaves no
list, and the Known calls line says why. The decoder and the threads are not
saved.

An option on the command line sets its choice for that run only: the saved
value stays unless you change that control during the run. Scripted runs
(`--screenshot`, `--report`, `--decoded`, `--calls`, `--quit-at-end`,
`--quit-at`, `--transport`) and offscreen runs read and save no settings unless
`--settings FILE` is given. Deleting the file restores the defaults.

## Other programs' recordings

The program reads stereo I/Q WAV files of 16-, 24- or 32-bit integers or 32-bit
floats, I left and Q right. The center frequency comes from `--center-khz`,
else the file's `auxi` chunk (SpectraVue, HDSDR, CWSL_File), else the file name
(`7000_7192kHz`, `14091kHz`). Rates of 48 000 × 2^k samples/s (48 to 768 kHz)
are used as they are; any other rate above 48 kHz (HDSDR's 250 kHz, for
example) is resampled exactly to the largest of those below it, flat to ±86 kHz
at 192 kHz, with anything that folds into the band at least 80 dB below the
passband (dB re the passband). A one-channel file is receiver audio (see
"Receiver audio").

## kz4ap-listen and kz4ap-resample

To keep a clip of a station, `kz4ap-listen` writes what one frequency of a
recording holds as a mono 16-bit WAV, for checking a decoding by ear: the
station shifted to a 600 Hz tone, through a 500 Hz filter (width at −6 dB re
the passband; flat to ±150 Hz around the tone, at least 80 dB below the
passband beyond ±350 Hz), at 12 000 samples/s, with the clip's peak set to
−1 dBFS. It writes a file and plays nothing. For example, 60 s from 155 s into
a recording, at 7029.855 kHz:

    kz4ap-listen IN.wav OUT.wav --khz 7029.855 --start 155 --seconds 60

`--offset-hz` gives the frequency from the center instead; `--tone-hz`,
`--bandwidth-hz`, `--filter-center-hz` and `--rate 8000` change the tone, the
filter and the rate; `--gain-db` sets a fixed gain (dB re unity); `--track-filter`
uses the decoder's own channel filter (±150 Hz at −6 dB re the passband);
`--mirror` and `--center-khz` are as for the app. `--live` uses the app's
listening chain instead (gain control, 48 000 samples/s, `--volume-db`) and
reports its processor time. `--help` lists them.

`kz4ap-resample IN.wav OUT.wav [--mirror] [--center-khz KHZ] [--gain-db DB]`
writes a 16-bit copy at the rate the decoders use (as above), with an `auxi`
chunk holding the center frequency, for programs that need one.

Both are built beside `kz4ap-bench` (`build\windows\bench\Release\` on Windows,
`build/linux/bench/` on Linux).

## The radio

The radio needs the SDRplay API 3.x installed, the same version the program
was built against. The program builds and runs without it, and says so when
asked for the radio.

The program opens only the radio whose serial number you give, in **Radio
serial** or with `--sdrplay-serial`, so that with two radios on the machine it
never takes the wrong one. With no serial it opens none: **Start radio** then
lists the serial numbers it found, as `kz4ap-skimmer --list-sdrplay` does. The
radio starts only when you press Start radio or give `--radio`. The defaults
are 7031.5 kHz center, 192 kHz rate, 40 dB IF gain reduction and LNA state 0.

To record a band: set Radio serial, Center, Rate, IF gain reduction and LNA
state; press **Start radio**; check the waterfall, with no "ADC OVERLOAD"
beside the buttons (raise the gain reduction or the LNA state if there is);
press **Record** and choose a file; press **Stop recording**. The file is 16-bit
stereo WAV, 0.77 MB/s at 192 kHz, up to the format's 4 GiB limit (93 min at
192 kHz), where recording stops by itself. Put the center frequency in the
file name, which this format does not otherwise hold. Center and rate are
locked while recording, and a pipeline that falls behind ("pipeline lost"
beside the buttons) leaves no gap in the file.

The program checks that the radio lost no samples on their way to it: it
holds the samples delivered against the computer's clock (its performance
counter), since the radio makes them at its fixed rate whatever the computer
does. A loss shows beside the buttons as "RADIO LOST N ms in K places (clock
check; C confirmed by its numbers)". The check needs 30 s of stream before it
compares anything, reports a loss about a minute after it happened, places it
to within a second and sizes it to within about 4 ms. It reports a loss over
16 ms, or over 6 ms where the radio's numbers skipped as much. A delay that
makes up for itself within 40 s (the computer too busy for a while) is no
loss, nor is a lasting rise of the delay by up to 16 ms. A loss in the first
10 s or the last 11 s of the stream is not found; when the program quits with
`--report`, the radio's stream is ended first: a loss in its last minute the
radio's numbers confirm is counted, and one by the clock alone, which the
computer falling behind just before the end would look like, is counted
apart as `radio_unjudged_at_end` (how many, and their total in ms).

The radio's driver also numbers its samples, and the program follows the
numbers as a second opinion. Where they jump, "radio numbering skips,
unverified: N ms in K skips" shows beside the buttons (with ", M steps back"
where they jumped back). These are not known to be lost samples: on the first
two runs on the radio most jumps came with no loss at all. A loss the numbers
skipped by as much at the same place counts as confirmed; the others are the
clock's alone. By default nothing is put in the place of a jump, and the times
of the text and spots count the samples received. `--radio-fill-gaps` fills
each jump of up to 2 s with silence (samples of exact zero), in the decoding
and in a recording. `--radio-trace FILE` writes a CSV line for every block and
event the radio's driver delivers (its time by the computer's performance
counter, the sample number, the count, the reset flag and the driver's other
flags; about 0.55 GB an hour at 192 kHz), and a line for each numbering jump
and each loss found. A recording gets a file beside it, the recording's name
ending in `.gaps.csv` in place of `.wav` (band.wav: band.gaps.csv), with a line
for each place: `kind` (`lost`: the clock check found samples missing;
`numbering`: the radio's sample numbers skipped there, unverified, not known to
be lost samples; `numbering_back`: they jumped back; `reset`: the radio's
stream restarted, loss unknown; `disk`: the disk fell behind, samples missing
from the file), `file_sample` and `file_s` (where in the file, in samples and
seconds; a loss to within a second), `samples` and `ms` (how much is missing:
for `numbering`, how far the numbers jumped), `filled_samples` (how many
samples of silence stand in its place, 0 unless filling; fewer than `samples`
if the disk could not take them all, which a `disk` line then shows), `utc`
(when, by the computer's clock) and `confirmed` (for `lost`: 1 if the numbers
agree, 0 if not). With no gaps it holds the header line alone. If the radio's
numbers never follow on within 5 s of starting, "radio sample numbers not
usable: losses by the clock check alone" shows beside the buttons.

With `--report` the same counts appear as `radio_clock_check` (`armed`, or
`pending` in the first 30 s), `radio_rate_offset_ppm` (the radio's rate against
the computer's clock, in parts per million, once 60 s have been measured, or
`unknown`), `radio_losses`, `radio_lost_samples`, `radio_lost_ms`,
`radio_losses_confirmed`, `radio_unjudged_at_end` (count and ms), `radio_numbering` (`unverified, not filled` or
`unverified, filled`), `radio_numbering_skips`,
`radio_numbering_skipped_samples`, `radio_filled_samples`,
`radio_numbering_steps_back`, `radio_numbers_trusted` (`never` if the numbers
never followed on), `radio_numbering_check` (`on`, `off` or, in the first 5 s,
`pending`), and one `radio_gap:` line for each of the first 100 places in
stream order, with its kind, its time in the decoder's stream (s), its size
(samples and ms), its UTC and, for a loss, whether the numbers confirm it; and
`radio_trace` (the trace's file, or `none`), `radio_trace_rows`,
`radio_trace_lost_rows` and `radio_trace_error` (`none`, or what went wrong
writing it, also shown beside the buttons).

## Known limitations

- The track list holds rows of data and speech signals that read as
  plausible; the call list does not.
- At most 400 tracks at once; at the cap a stronger new signal replaces the
  weakest track.
- A station near a stronger neighbor, or within 30 Hz of a steady carrier, is
  read badly or not at all.
- A tune-up carrier writes T's, and a carrier held for most of 5 s fades from
  the text.
- The radio's DC offset at its center frequency is notched out (about 0.03 Hz
  wide), but the raised noise near the center can open short tracks.
- The app has no tuning; the dial frequency for receiver audio is typed in.
- Receiver audio has not yet been tried on a real receiver and sound card:
  its AGC and filter shape are untested, and the SNRs are the receiver's.
- The spot server's SNR is estimated from the signal's average power and has
  not yet been compared with the Reverse Beacon Network's on the air.

The full list, with causes, is in [signal-processing.md](signal-processing.md)
(the appendix's Limitations sections).
