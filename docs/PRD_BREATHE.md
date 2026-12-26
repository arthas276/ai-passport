<p align="right"><a href="PRD_BREATHE.zh_CN.md">简体中文</a> | English</p>

# BREATHE - Pocket Breathing Coach

> Status: v1.5 released (CN community project 1339, revision 9408, 2026-12-25, firmware 30db5a8b...); the English-default build is released on the overseas site (project 311, revision 438, firmware 3bb193c8..., 2026-12-25)
> Hardware: FoloToy AI Passport (ESP32-C3, 240x320 ST7789P3, 3 ADC buttons, ES8311)
> Target branch: feature/breathe (from upstream main; v1.5 merges upstream
> main at b2c65ce, PR #160)
> PRD version: v1.5 (2026-12-23: night-and-power pass - deep sleep after
> 10 idle minutes outside a session: waking is a reset, any key is back on
> HOME in about 1 s and the wake key triggers nothing; a running session
> never sleeps. With the glow setting DARK the screen stays off when a
> session ends and the device sleeps after 2 minutes (an empty session that
> ends at 0 ms because the audio cannot start is the exception: its summary
> is lit like BRIGHT); NIGHT ends on the
> summary at 12%; any key peeks at 100% and the screen returns to its own
> level after 10 s. HOME selects the last completed rhythm at boot and
> after wake. The summary pace line is in Chinese. UP/DOWN get the tuner's
> key-chain recovery: presses at least about 0.12 s apart count one by one;
> a single held key still does nothing. Fix for the fault when the volume
> screen is opened from SETUP (since v1.3 the deleted SETUP screen was
> refreshed after the switch - a use-after-free; the build before the fix
> rebooted all three times in the first v1.5 device round; see device item
> 14). Pure modules breath_idle.h and
> breath_keys.h with host tests; the deep-sleep entry order is pinned by
> tests/test_breath_sleep_contract.py); v1.4 (2026-11-22: Chinese UI + overview pass - the whole
> interface in Chinese on a generated 20 px WenKai subset
> (tools/breathe/gen_assets.mjs, 119 glyphs, digits seeded for
> runtime-formatted values; numeric readouts stay on Montserrat); palette
> moved to the family night-navy baseline (bg/card/edge/muted shared with
> EAR/OTP/TUNER) with the app teal kept as the accent; STATS overview
> screen reached from a fifth SETUP row - a last-session line plus seven
> per-pattern guided-minute rows (NVS keys m0..m6 / lm / lp, recorded at
> session end); hint pills re-budgeted for WenKai, enforced by
> tests/test_hint_budget.py from the generated font's glyph widths);
> v1.3 (2026-11-13: your-pace pass - SIGH physiological
> sigh preset (2.5 s in + 1.5 s top-up + 7 s out; engine gains a fifth
> phase INHALE2, tone glides A3->E4 then E4->G4 on the top-up and falls
> G4->A3 on the exhale, screen word "TOP UP"); YOURS custom pattern
> (seventh slot; SETUP->YOURS opens the EDIT screen; in/hold/out/hold2
> 1-10 s / 0-10 s adjusted per row with wrap, OK advances rows, OK on the
> last row saves, long-press cancels; NVS keys ci/ch/co/c2; live sub on
> HOME and SETUP like "4 + 2 + 6 + 2"; HOME relaid out as 8 rows at a
> 33 px pitch); v1.2 (2026-11-02: sleep-ready pass - SLEEP (4+6 extended
> exhale) and WAKE (6+3 inhale-dominant) patterns; timed sessions (FREE /
> 1 / 3 / 5 minutes, ending on the first completed cycle boundary after the
> target); GLOW setting (BRIGHT / NIGHT 12% / DARK audio-only, session
> backlight settles to the level after 10 s idle, any key peeks back);
> lifetime-minute milestones celebrated on SUMMARY (10/30/60/120/300/600,
> then doubling); SETUP screen holds DURATION / GLOW / VOLUME with rounded
> hint pills on every screen and a frozen-glyph 204 px text budget enforced
> by tests/test_hint_budget.py; session pace readout on SUMMARY); v1.1
> (2026-10-16: stop-fade kills the OK-long pop, chime
> zero-crossing start + edge ramps, default volume 60->70; v1.0 initial)
> Mode: creator-selected new standalone play (breathing companion); tone
> renderer lineage: ear_tone.c integer wavetable (device-proven 2026-09-29).

## 1. Product Overview

- UI name: BREATHE - a pocket guided-breathing companion
- Fully offline; no network, no account, no microphone
- Seven guided rhythms (six presets + YOURS custom) + adjustable volume;
  lifetime minutes/cycles/sessions
- Eyes-free by design: a soft tone glides UP while breathing in and DOWN
  while breathing out; holds fade to silence - you can follow with eyes closed

## 2. Hardware Facts

- Same board baseline as the repository guide; battery % top-right
  (bsp_battery_soc(), -1 -> "--%"); ES8311 playback at 16 kHz mono
- Montserrat 14/20/48 for numeric readouts (48 added to
  sdkconfig.defaults for the big countdown/value, same as feature/tuner);
  v1.4 UI text is Chinese on the generated 20 px WenKai subset
  (breath_font_20.c + breath_strings.h from tools/breathe/gen_assets.mjs)
- No RTC -> no dates, no streaks; persistence is lifetime counters only
- Deep sleep (v1.5) follows the tuner's board-proven flow: refused while a
  key is held or a session runs; stop the 1 Hz timer -> hand the button back
  to a digital input -> arm low-level GPIO wake -> suspend the fuel gauge,
  the codec, the I2S pins and the shared I2C pins -> hold the LVGL lock and
  suspend the panel -> sleep. The audio worker blocks on its job queue
  between sessions and does not touch the codec then
- Continuous-playback feed-latency rule (hardware guide 8.1): NVS writes and
  volume changes happen only outside playback; DMA budget is 90 ms and the
  integer synth keeps >10x realtime render headroom

## 3. Patterns (v1.3)

| Pattern | Inhale | Hold | Top-up | Exhale | Hold2 | Cycle | Feel |
| --- | --- | --- | --- | --- | --- | --- | --- |
| FLOW | 5.5 s | - | - | 5.5 s | - | 11 s | coherent breathing, ~5.5 breaths/min |
| CALM | 4 s | 7 s | - | 8 s | - | 19 s | 4-7-8 relax |
| SIGH | 2.5 s | - | 1.5 s | 7 s | - | 11 s | physiological sigh: double inhale + long exhale (v1.3) |
| BOX | 4 s | 4 s | - | 4 s | 4 s | 16 s | box breathing, focus |
| SLEEP | 4 s | - | - | 6 s | - | 10 s | extended exhale, wind-down (v1.2) |
| WAKE | 6 s | - | - | 3 s | - | 9 s | inhale-dominant, morning (v1.2) |
| YOURS | 1-10 s | 0-10 s | - | 1-10 s | 0-10 s | custom | user-defined rhythm, NVS-persisted (v1.3, default 5+5) |

Zero-length phases are skipped, not rendered as phases. Phase order:
inhale -> hold -> top-up (INHALE2, SIGH preset only) -> exhale -> hold2.

## 4. Behavior, Screens & Buttons

- HOME: title "BREATHE", battery top-right; v1.4 rows show the Chinese
  pattern names (WenKai subset; exact strings in the zh_CN PRD) over the
  same 8-row 33 px layout (7 patterns + SETUP), with sub-lines (phase
  durations / live YOURS summary / the SETUP row's live duration+glow
  values); footer lifetime stats "N min - N cycles" (numeric,
  Montserrat). v1.5: the rhythm of the last completed session is selected
  at boot and after wake (the first row until one has finished). UP/DOWN
  move the selection (wrap; rapid presses count one by one since v1.5), OK
  enters (YOURS starts like any preset). 10 s idle dims to 30% (repo power
  convention), any key wakes the backlight; 10 idle minutes end in deep
  sleep (v1.5).
- SETUP (v1.4): five rows at a 44 px pitch - duration (free / 1 / 3 / 5
  minutes, OK cycles), glow (bright / night / dark, OK cycles), volume
  (OK opens the big screen), YOURS (live sub shows the custom summary,
  OK opens EDIT) and STATS (v1.4, opens the overview); OK long-press
  returns HOME. VOLUME/EDIT/STATS keep their screens and return to
  SETUP.
- EDIT (v1.3): YOURS pace editor, rows IN / HOLD / OUT / HOLD2; UP/DOWN
  adjust the selected row's seconds (in/out 1-10, holds 0-10, wrapping so
  no key is a silent no-op; the row's sub shows the live "N s"); OK moves
  to the next row, OK on the last row (HOLD2) saves and returns to SETUP;
  OK long-press cancels (discards edits). The pill switches with the
  selection: "UP/DOWN: SEC  OK: NEXT" / "OK: SAVE  LONG: CANCEL".
- SESSION: 3 s "GET READY" countdown with a soft tick each second, then
  repeating cycles: the center circle grows on INHALE and shrinks on EXHALE
  (a SIGH top-up resumes growth from three quarters, phase word
  "TOP UP"); phase word + per-phase seconds countdown; cycle counter and
  elapsed M:SS
  (timed sessions count down the remaining time instead). Backlight starts
  at 100%; with GLOW NIGHT/DARK it settles to 12% / 0% after 10 s idle and
  any key peeks back to full (settling to the level again 10 s later). A
  running session never sleeps (v1.5). OK long-press ends it (soft rising
  chime) and opens SUMMARY. A timed session ends by itself at the first
  inhale start after the guided target - never cutting a breath cycle in
  half.
- SUMMARY: this session (cycles, time, pace in cycles/min when >=1 min - a
  Chinese line since v1.5) plus lifetime totals and, when crossed, the
  milestone line; stats are persisted here, once, after playback has
  stopped; OK returns HOME. v1.5: the backlight at the end follows the glow
  setting - BRIGHT 100% then 30% after 10 s (as v1.4), NIGHT rests at 12%,
  DARK stays off and the device sleeps after 2 minutes (the end chime is
  the completion cue; a key lights the summary). Exception: an empty
  session that ends at 0 ms because the audio cannot start ignores the glow
  setting and shows a lit summary, as BRIGHT.
- STATS (v1.4): read-only overview reached from the fifth SETUP row; a
  last-session line (pattern + minutes, or an empty-state line before the
  first session) plus seven per-pattern guided-minute rows. OK returns to
  SETUP. Per-pattern minutes and the last-session record are written with
  the other stats at session end, outside playback.
- Audio guidance: inhale = soft glide A3->E4 (220->330 Hz), exhale reversed,
  holds fade to silence; a SIGH top-up glides E4->G4 (330->392 Hz) and
  patterns with a top-up exhale from G4 down to A3; end chime E5->A5;
  volume follows the setting (constants BREATH_HZ_* in breath.h).
- UI language is chosen at compile time; the default build is Chinese
  (WenKai 20 px subset). Setting the environment variable `BREATH_LANG=en`
  for `tools/validate.sh --firmware` produces the English-default build for
  the overseas channel: every string renders in the built-in Montserrat
  fonts (main/breath_strings_en.h; the wording follows v1.3, with
  deliberate changes: the phase words IN/HOLD/OUT, ALL DONE, CYC, RUNS,
  NOTHING YET, and the HOLD-based hints). The WenKai subset carries
  all digits plus '%', ',', '.', '/' and 23 uppercase letters (A-I,
  K-P, R-Y; missing J, Q, Z); it has no lowercase letters and none of
  '- : +', so the en build cannot reuse it. The six Chinese hints are
  width-checked by
  tests/test_hint_budget.py; the English text by
  tests/test_breath_en_layout.py. CI's Firmware checks also runs a parallel
  job that builds the English-default variant (see
  docs/development/ci/CI-validation.md); the firmware for an overseas
  release still comes from the archived gate build, not from CI artifacts.
  The variable is read at configure time only, and switching language needs
  a fresh build directory or an `idf.py reconfigure` first.

## 5. Technical Architecture

```text
main/
  breath.h           - shared constants/types ([PURE] header)
  breath_engine.c/.h - [PURE] pattern tables + session timeline: elapsed ms
                      -> phase / progress / remaining; zero-length holds
                      skip; cycle & minute accumulation; v1.3 runtime
                      table (init / pattern accessor / set_custom
                      validated write into the YOURS slot; sessions
                      snapshot the struct against edit races)
  breath_tone.c/.h   - [PURE] integer wavetable glide renderer (LUT approach
                      ported from feature/ear-buddy ear_tone.c): linear
                      frequency glide via per-sample phase-step interpolation,
                      attack/release envelope, fade-out arm for holds
  breath_audio.c/.h  - worker task owning the session clock (sample count ->
                      elapsed ms): renders 512-sample chunks, re-arms glides
                      at sample-exact phase boundaries, posts 10 Hz UI
                      events, plays the end chime; all bsp_audio calls
                      serialize here
  breath_store.c/.h  - NVS namespace "breathe": vol/du/gl +
                      ci/ch/co/c2 (YOURS seconds, v1.3; a partial or
                      corrupt set falls back to the 5+5 default) plus
                      ssn/min/cyc/ms and m0..m6/lm/lp (v1.4 per-pattern
                      minutes + last-session record); failures degrade
                      to defaults, log only
  breath_idle.h      - v1.5 [PURE] idle policy: DIM at 10 s, SLEEP at
                      10 idle minutes, SLEEP 2 minutes after a screen-off
                      session; never SLEEP while a session runs
  breath_keys.h      - v1.5 [PURE] key-chain recovery for UP/DOWN (ported
                      from feature/tuner's tuner_keys.h, same logic): the
                      ADC key lock shared by the three keys merges two
                      presses less than about 0.12 s apart, and the button
                      library chains a re-press within 180 ms into a
                      multi-click that reports no CLICK; the module replays
                      each press on the driver's report times
  breath_font_20.c   - v1.4 generated 20 px WenKai subset (glyph-audited
  breath_strings.h     by tools/breathe/gen_assets.mjs; STR_* macros)
  breath_text.h      - compile-time language dispatch (BREATH_LANG=en ->
                      breath_strings_en.h + Montserrat 20/14 aliases;
                      default: breath_strings.h + the WenKai subset)
  breath_strings_en.h - hand-maintained English STR_* set (same 43 macros)
  breath_ui.c/.h     - LVGL: HOME / SETUP / VOLUME / EDIT / SESSION /
                      SUMMARY / STATS screens + idle dim (breath_idle) +
                      battery refresh; v1.5 UP/DOWN clicks replayed through
                      breath_keys
  main.c             - BSP init -> event queues -> input/audio dispatch
                      (key_guard wiring mandatory; pattern per
                      feature/tuner); v1.5: the input task checks
                      breath_ui_sleep_due() after unlocking and
                      enter_deep_sleep() sleeps in a fixed order
tests/test_breath_engine.c, tests/test_breath_tone.c,
tests/test_breath_idle.c, tests/test_breath_keys.c,
tests/test_breath_sleep_contract.py, tests/test_breath_keys_pins.py,
tests/test_breath_en_layout.py
```

[PURE] modules: zero IDF/LVGL deps; compile with cc -std=c11 -Wall -Wextra
-Werror; registered in tools/validate.sh.

Timing ownership: the audio worker's sample counter is the single session
clock; the UI only renders the 10 Hz events it posts (no second clock to
drift).

## 6. Risks & AI Default Decisions

| Decision | Value | Rationale |
| --- | --- | --- |
| Glide range 220-330 Hz | a fourth up/down (A3->E4) | clearly directional, calm, small-speaker friendly |
| Volume default 70 | balanced | calmer than 80, still audible on the tiny speaker; user-adjustable |
| No pause (kept in v1.5) | OK long ends the session | a pause complicates the timeline; guided breathing rarely pauses |
| No streaks | no RTC | honest lifetime counters only |
| Sleep after 10 idle minutes, 2 minutes after a screen-off session | a running session never sleeps | a bedtime device must not stay lit and awake all night; a session must not be cut off |
| A key only peeks at 100%, then the screen returns to its own level | session and summary use the glow level, everything else 30% | a night or screen-off session must not settle at 30% after a key |
| A screen-off session ends dark | the end chime is the cue; a key lights the summary; an empty session ended at 0 ms shows a lit summary | someone falling asleep must not be woken by the summary page; a black screen after nothing was heard looks like a dead battery |
| HOME selects the last rhythm | the last completed session | a daily practitioner presses OK and starts |
| Key-chain recovery on UP/DOWN | the tuner's module, replay on release and on the 100 ms poll | the shared key lock merges rapid presses; the shared BSP stays untouched |
| No hold-to-scroll | scope kept small | a single held key does nothing, as in v1.4 |
| YOURS bounds 1-10 / 0-10 s | edit-time wrap + engine validation | in-bounds values are always legal cycles (in/out non-zero); out-of-range NVS falls back to defaults |
| Session-start pattern snapshot | runtime slot editable from SETTINGS | the snapshot makes the two invisible to each other, no locking |
| NVS only outside playback | guide 8.1 | no crackle risk from flash stalls |
| Risk: tone audibility at volume 70 on the tiny speaker | device check v1.1 | direction clarity confirmed on device 2026-10-16 |
| Risk: task ownership at deep-sleep entry (the tuner hit a use-after-free on this board) | refuse while a session runs + the entry-order pins + device items 1 and 4 | the audio worker blocks on its job queue between sessions |
| Risk: a dark screen after a screen-off session looks like a dead battery | the end chime + the usage text | v1.5 on the device: at the default volume 70 the operator could not hear the end chime (fine at 100); a stronger chime or a higher default volume is left for the next version |

## 7. Delivery Report Format

Build / Host tests / Device tests / Unverified reported separately. Device
checklist: pattern timing feel, glide audibility and direction clarity,
volume range, dim behavior, stats persistence across reboot.

## 8. Device Verification Record

v1.0 and v1.1 passed on the device on 2026-10-16/17 (see the messages of
commits 6a8aef0 and f358871). The v1.2-v1.4 features have no device record
in this repository; they are re-checked as the regression item of v1.5.

v1.5 was verified on the device on 2026-12-24/25 (firmware `9bee524`,
flashed per partition with NVS kept). The first round ran on `fdb037a`, the
build before the fix, and found the reboot on entering the volume screen
(item 14); the remaining items were completed on the fixed build in the
second round. In the results, "serial" is direct evidence from the device
log and "observed" is what the operator saw.

| # | Item | Criterion | Result |
| --- | --- | --- | --- |
| 1 | HOME left idle for 10 minutes | serial shows `BREATHE sleep (idle)` and the button handover lines, no panic, USB drops | PASS: asleep exactly 600 s after the wake (23:44:05 to 23:54:05, serial), USB dropped, no panic |
| 2 | Key wake | `key wake:` followed by `BREATHE ready` within about 1-1.5 s, HOME at 100%, the wake key triggered nothing | PASS: four wakes ready within 0.96 s (serial); HOME at full brightness, the wake key moved nothing (observed) |
| 3 | Last rhythm remembered | after wake / reboot HOME highlights the last completed rhythm; the first row before any session | PASS: box breathing was practised last; after a reset the log reads `home: rhythm 3 selected` (serial) |
| 4 | No sleep during a session | 12+ minutes of practice are not interrupted; the summary follows | PASS: a free session of about 12-15 minutes (from 00:06:25) with no sleep entry and no panic (serial); long-press OK opened the summary (observed) |
| 5 | Screen-off ending | the screen stays off after the session and the end chime plays; about 2 idle minutes later the device sleeps; UP/DOWN light the summary and it goes dark again after 10 s; after that key the 10-minute limit applies whether the device stays on the summary or OK returns HOME; a session stopped within 10 s of starting ends dark too | PASS: the screen stayed off; asleep 2 minutes later when untouched (started 23:21:13, asleep 23:24:23, serial); UP lit the summary, dark again after about 10 s, then asleep 10 minutes after that key (23:28:46 to 23:38:46, serial). Finding: at the default volume 70 the operator could not hear the end chime; fine at 100. Not tested: a session stopped by long-press within 10 s of starting |
| 6 | Night-glow ending | the summary rests at 12%; any key 100%, back to 12% after 10 s | PASS (observed) |
| 7 | Bright ending | summary 100%, 30% after 10 s (as v1.4) | PASS (observed) |
| 8 | Summary pace line | shown for sessions of 1 minute or more, no overlap with the lines above and below | PASS: first round on `fdb037a`, 1-minute session (observed) |
| 9 | Rapid presses | taps at least about 0.12 s apart count one by one (HOME, SETUP, EDIT, VOLUME); a tap followed at once by a 0.2 s press is two steps too; a tap followed at once by a press held for half a second or more is one step (the held press counts as a long-press); a single held key does nothing; single presses and OK long-press unchanged | PASS: HOME, SETUP, EDIT (first round) and VOLUME +20 / -20 (second round); a single held key did nothing (observed) |
| 10 | Regression | seven rhythms, timed ending, milestones, overview and settings persistence as v1.4 | PASS: timed ending (several 1-minute sessions), glide direction of the seven rhythms, overview, settings kept across a power cycle (observed); no milestone was reached |
| 11 | Cold boot, no session, left idle | the sleep path with the audio never opened: asleep after 10 minutes, no panic | PASS: the same run as item 1, audio never opened after boot (serial), asleep after 600 s, no panic |
| 12 | Key held at the deadline | hold any key first and keep it held through the 10 minutes (every press and long-press restarts the count): no sleep, one refusal line every 10 s (with the millivolt reading); after release the screen lights and the 10-minute count starts over | not tested (optional; needs a key held for 10 minutes) |
| 13 | Empty session when audio cannot start | the summary stays lit instead of going black; only testable on a device whose audio init fails, otherwise record as not applicable | not applicable (the device's audio works) |
| 14 | Opening the volume screen | OK on the SETUP volume row opens the screen without a reboot (a defect since v1.3; the build before the fix rebooted all three times in the first v1.5 device round); UP/DOWN adjust the volume, OK returns to SETUP still on the volume row; long-press OK leaves the volume screen without changing the volume; the YOURS row and the STATS row are each entered and left once without a reboot | PASS: three reboots on `fdb037a` in the first round; on the fixed build the screen opens, OK returns with the highlight on the volume row, long-press leaves it unchanged, the YOURS and STATS rows open and close (observed) |

Finding (left for the next version): at the default volume 70 the end
chime is too quiet, and it is the only completion cue of the screen-off
ending - make the chime stronger or raise the default volume.

Known finding (left for the next version, 2026-12-25): in the Chinese
default build, the SETUP YOURS row overflows its 180 px budget by about
5 px when all four custom values are 10 s - the name plus the
"10 + 10 + 10 + 10" sub-line measures 184.88 px; the HOME row of the
same pair has a 194 px budget and does not overflow. The English build
measures 177.44 px and stays within both budgets.

English-default build (overseas site, 2026-12-25): the published firmware
comes from source snapshot `d2b66c5`; the firmware gate passed
(`BREATH_LANG=en tools/validate.sh --firmware`, version string `d2b66c5`,
merged image 902,096 bytes, sha256
`3bb193c8f59a469ccf664714b5e502aea69f0540565201d8ad1de70d26abae79`;
the Chinese default build of the same snapshot is 920,064 bytes, sha256
`45a94e9c49c7cdadac209ab947e3b9cd072ca5a551e87f5211071c4cd7ea49ba`).
The same `main/` sources are also in the commit "feat(breathe): add an
English-default build for the overseas site" on `feature/breathe`.
Two device rounds: the first flashed the pre-fix English build
`9f34bdf2...` and walked HOME, SETUP, VOLUME, EDIT, STATS, SESSION and
SUMMARY - all normal; the second flashed the published `3bb193c8...` and
re-checked the three reworded hints ("HOLD OK: END" on SESSION, "OK: SET
HOLD OK: BACK" on SETUP, "OK: SAVE  HOLD OK: BACK" on the last EDIT
row) - shown in full. No panic in either serial log; the boot log carries
the "BREATHE ui: English default build" line (observed + serial).
