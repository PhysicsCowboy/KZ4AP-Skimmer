# What the RBN tags as calling CQ (research, 2026-11-28)

The owner (2026-11-28): "We care about what *RBN* tags as calls, you should be looking at any available RBN documentation
(or chats on public websites) which document what *RBN* tags as calls as well as what CW Skimmer does." Milestone D's RBN
part (design §3.1) judges calls "tagged as calling CQ, by the keywords the RBN spots on"; this note documents that set.
Public sources only, read 2026-11-28; no software was run or inspected. RBN-OPS (groups.io) could not be read directly
(rate-limited); what it says here comes from search summaries and is marked so.

Terms: **RBN**, the Reverse Beacon Network. A **node** is one skimmer station feeding it. **Skimmer Server** (SkimSrv) and
**CW Skimmer** are VE3NEA's (Afreet's) skimmer programs; the **Aggregator** is the RBN's program on each node that takes
the skimmer's spots and forwards some to the RBN server. A **runner** is a station calling CQ on its own frequency; an
**S&P** (search-and-pounce) station answers runners. **VE3NEA** is Alex Shovkoplyas, author of CW Skimmer (Afreet
Software); N4ZR (of the RBN team), N6TV, CT1BOH and K1MK are hams who
have written about the RBN and its skimmers. **NCDXF** is the Northern
California DX Foundation's beacon network. **MASTER.DTA** and **MASTER.SCP** are lists of calls active in contests;
**patt3ch.lst** is CW Skimmer's file of common call patterns and the **watch list** its user's list of calls taken as
valid; the **validation level** sets how many repeats a call needs. **Retail cluster nodes** are the DX-cluster servers
users connect to, fed by the RBN. **HamSCI** is the Ham Radio Science Citizen Investigation.

## Findings

1. **On HF the RBN carries only CQ spots and beacons.** The Aggregator, directed by the RBN server, forwards "only CQ
   spots and regular beacon spots below 50 MHz, and all spots on 50 MHz and above" (RBN blog, 2012-03-06; the same rule
   2011-09-03, 2011-11-10 and 2022-07-03, the last giving the reason, "to avoid spotting every reply to every CQ"). DE-tagged and untagged spots are
   dropped below 50 MHz. Measured on the RBN's raw data for 2026-11-18 (data.reversebeacon.net/rbn_history/20261118.zip):
   CW CQ 564 433 spots, NCDXF B 24 829, BEACON 23 487, DX 280 (all 280 on 6 m, 4 m or 2 m), RTTY CQ 1 623 and BEACON 285.
2. **Beacons are typed by the Aggregator from lists** (the NCDXF set; calls ending /B; beacons on
   widely used published lists: "three widely-accepted lists" in 2022, "the five most commonly-used beacon lists" in
   2021), not by the skimmer (RBN blog 2022-07-03, 2021-09-28).
3. **The CQ keywords.** N4ZR's "How to get spotted" page (reversebeacon.net, undated; about 2023, an estimate): "you must send one of the
   key-words: TEST or CQ (FD, SS, NA and UP also work in appropriate settings), as well as enough repetitions of your own
   call". N6TV (Contest University 2018, slide 22): "Originally just: "CQ", "TEST", and "QRZ" / VE3NEA Added: "FD",
   "SS", "NA" and "UP"". So the documented set is **CQ, TEST, QRZ, FD, SS, NA, UP**. TU is in no documented list. RBN-OPS
   (search summaries, undated): a list from VE3NEA of DE, SS, UP, UP1, UP2, QRZ, QRZ?, FD, NA, CQ, TEST; DE marks the
   DE tag, not CQ.
4. **The keyword and the call need not share a transmission.** "Each decoder is 256 characters "deep"… you don't have to
   meet Skimmer's requirements in any one transmission, so long as you don't change frequency enough to confuse the
   software" (N4ZR, as above). HamSCI (about 2017, not from RBN or Afreet): one other word may stand between the keyword
   and the call ("CQ TEST", "TEST SEQP").
5. **CW Skimmer's three tags** (CW Skimmer 2.1 manual, dxatlas.com): CQ "if the station is running", DE "if the call
   belongs to the transmitting station" but it is not running, and no tag otherwise (the call may be the correspondent's).
   A spot is first posted untagged and updated with CQ once running is detected.
6. **Repeats needed before a spot** (RBN blog 2021-09-28, N4ZR after correspondence with VE3NEA; repetitions of the call by validation level
   Minimal / Normal / Aggressive / Paranoid): on the watch list 1 / 1 / 2 / 2; a "+" pattern in patt3ch.lst 2 / 2 / 4 / –;
   a pattern in the file without "+" 2 / 3 / 4 / –; a pattern not in the file 2 / 5 / – / –; for "Not ITU prefix" the
   table shows only dashes, with no legend, read here as never spotted (an interpretation). The "How to get spotted" page says 4, not 5, for an unlisted pattern. Of the nodes online on 2026-11-28
   (reversebeacon.net/nodes/detail_json.php, self-reported): 265 Normal, 18 Minimal, 6 Aggressive, 1 Paranoid; about 206
   run Skimmer Server 1.6, 22 CW Skimmer 2.1. Skimmer Server has no MASTER.DTA (N6TV 2018, slide 8); the Aggregator's
   MASTER.SCP filter is "recommended against" (Aggregator manual v6.0, §5.4) and was on for 1 node.
7. **A node respots a call on the same frequency only after 10 minutes** ("Skimsrv will not spot you on or close to the
   same frequency more than once every 10 minutes", RBN blog 2021-09-28). Measured on 2026-11-18: 40.4% of a skimmer's
   consecutive spots of one call within 0.5 kHz come 10–11 min apart; a few nodes respot much sooner.
8. **The RBN server does not filter calls.** No busted-call, multi-skimmer, "seen before" or rate filter, and no
   de-duplication across skimmers ("It is common for the RBN to collect (and forward) 8-10 near simultaneous spots of the
   same station on the same frequency", RBN blog 2010-12-29). On 2026-11-18, 4 049 of 9 741 distinct CW CQ calls were
   spotted by one skimmer only, 3 870 only once. Quality tags (CT1BOH's V/B/Q/?) and de-duplication are done by retail
   cluster nodes (AR-Cluster, VE7CC), not the RBN.
9. **Answering and S&P stations are not meant to be spotted on HF**; callers spotted as runners are a known, long-
   standing limitation (RBN blog 2011-12-06, 2012-04-25; "The RBN and You", 2014). K1MK (2026) measured the RTTY caller
   share at a 0.8% median for 2023–2025.
10. **"TU <call>" alone:** nothing authoritative. A runner who CQs now and then stays spotted through the 256-character
    buffer. One third-party CW Skimmer 2.1 replay (SparkGap issue 48, 2026-10-15) did not spot CY0S from about seven
    clean "TU CY0S UP", although UP is a documented keyword.

## What this means for milestone D

- The RBN part's population is calls CW Skimmer would tag CQ: a documented keyword (CQ, TEST, QRZ, FD, SS, NA, UP) on
  the same frequency within the last 256 characters, with the call repeated (2 to 5 times by its pattern at Normal).
- Our CQ flag fires on CQ and TEST (and their garbled forms) just before the call. To judge both programs on the same
  calls it needs QRZ, FD, SS, NA and UP, the keyword anywhere in the track's recent text rather than just before the
  call, and not TU alone.
- Gaps: no definition of "DX" beyond every spot at 50 MHz and above; no statement on how long CQ status lasts without a
  new keyword; the Normal count for unlisted patterns is given as both 4 and 5.
