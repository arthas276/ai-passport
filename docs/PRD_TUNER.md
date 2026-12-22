<p align="right"><a href="PRD_TUNER.zh_CN.md">简体中文</a> | English</p>

# TUNER - Pocket Chromatic Tuner

> Status: Ready for firmware implementation
> Hardware: FoloToy AI Passport (ESP32-C3, 240x320 ST7789P3, 3 ADC buttons, ES8311)
> Target branch: feature/tuner (from upstream main)
> PRD version: v1.4 (2026-12-17: low-register detection path (30-170 Hz:
> a 1536-sample history window decimated by 2 to 8 kHz, the same
> earliest-peak algorithm); instruments grow from 5 to 10 - BASS,
> 5-STRING BASS, CELLO, VIOLA and BANJO appended after VOICE; holding OK
> opens the instrument picker screen (replacing mode cycling; the choice
> saves immediately; hold UP/DOWN to scroll through it); hold UP plays
> an A4 reference in CHROMATIC/VOICE (follows the user's A4 calibration);
> a rapid double press on UP/DOWN counts as two clicks (recovered in the
> app: the shared button library swallows that gesture); battery %
> refreshes every 60 s; a failed save shows a 2.5 s on-screen notice;
> power saving - the
> backlight drops to 30% after 10 s without sound or keys, deep sleep
> after 10 minutes without keys or sound, any key wakes it; the
> per-frame decision logic extracted into the pure tuner_logic.c module
> and the idle policy into tuner_idle.h, pinned by host tests)
>; v1.3 (2026-11-19: Chinese UI labels from a generated glyph-audited WenKai 20 subset; settings screen on hold-DOWN with A4 reference 415-466 Hz, written-pitch transpose OFF/Bb/Eb/F, speaker volume; NVS persistence of mode/volume/A4/transpose; string-progress dots, EMA needle smoothing, all-strings-done status; v1.2 2026-10-21: hold UP in instrument modes plays the current target string's reference tone ~1.2 s, capture pauses while it plays; v1.1 2026-10-11: GUITAR/UKULELE/VIOLIN string modes with lock-to-next-string, VOICE mode with session range, OK-long mode cycling; v1.0 chromatic core)
> Date: 2026-12-17
> Mode: user-authorized autonomous build; pitch detector ported from
> feature/ear-buddy ear_pitch.c (same repository, device-proven 2026-09-29).

## 1. Product Overview

- UI name: TUNER — a wearable chromatic tuner
- Fully offline; no network, no account. Since v1.3 four UI settings
  (mode, volume, A4 reference, transpose) persist in NVS
- Detects any sustained pitch from low guitar E2 (82.4 Hz) to ~1000 Hz,
  shows the nearest note name, octave, frequency, and a +/-50 cent needle.
  Since v1.4 the bass register is covered by a second detection path
  (30-170 Hz): bass low E1 (41.2 Hz), a 5-string bass's low B0
  (30.9 Hz) and cello C2 read correctly instead of an octave high
- Since v1.4 the instrument count grows from 5 to 10: BASS (4 strings),
  5-STRING BASS (5), CELLO (4), VIOLA (4) and BANJO (5) join
- A green lock zone (+/-5 cents) with an audible chime when the note holds

## 2. Hardware Facts (bsp_pins.h / specs / AGENTS)

- Same board baseline as the repository guide; battery top-right convention
  (bsp_battery_soc(), -1 -> "--%"); ES8311 capture+playback at 16 kHz mono
- Montserrat 14/20 enabled upstream; v1 adds Montserrat 48 in
  sdkconfig.defaults for the big note readout. Since v1.3 the Chinese UI
  labels (title, aux line, status, hints, settings rows) render in a
  generated 20 px WenKai subset (tools/tuner/gen_assets.mjs, glyph-audited;
  the on-screen Chinese wording lives in PRD_TUNER.zh_CN.md); note names,
  the Hz readout and the battery stay Montserrat ASCII
- No RTC, no persistence features in v1

## 3. Behavior, Screen & Buttons

Single screen (redesigned UI, not the demo shell) with ten modes since
v1.4: CHROMATIC (default), GUITAR (E2 A2 D3 G3 B3 E4), UKULELE
(G4 C4 E4 A4, reentrant), VIOLIN (G3 D4 A4 E5), VOICE, and the modes
appended after VOICE - BASS (E1 A1 D2 G2), 5-STRING BASS (B0 E1 A1 D2
G2), CELLO (C2 G2 D3 A3), VIOLA (C3 G3 D4 A4) and BANJO (D3 G3 B3 D4
G4). Holding OK opens the instrument picker screen (replacing the
v1.3-and-earlier mode cycling).

- Top: bare mode-name title (Chinese since v1.3; the on-screen names live
  in PRD_TUNER.zh_CN.md); battery % top-right, refreshed automatically
  every 60 s since v1.4 and once more whenever activity restores the
  brightness (unchanged text is not rewritten; an unreadable gauge
  shows --%)
- Center: the note name at Montserrat 48 - the current target string in
  instrument modes, the nearest note otherwise; "--" when unvoiced.
  Since v1.3 free modes (CHROMATIC/VOICE) show the WRITTEN pitch when
  transpose is active (sounding + offset); instrument targets always show
  sounding pitch, and the VOICE range line transposes with the setting.
  Aux line: string index in instrument modes, session low/high in VOICE
  (every voiced frame). Frequency in Hz below at Montserrat 20
- Needle bar 200 px wide, +/-50 cents around the reference (target string
  or nearest note), green +/-5 cent zone, moving marker clamped at the
  edges and EMA-smoothed since v1.3 (factor 0.35, reset on unvoiced or
  string change; lock judgement stays on raw cents); status word is the
  Chinese low/high/in-tune label
- Lock: 8 consecutive in-tune frames -> in-tune status (green) + one chime;
  instrument modes then auto-advance to the next string (wraparound).
  v1.3: a per-string done bit lights a progress dot row (done green /
  current accent / pending edge); since v1.4 the row is centred on the
  screen (v1.3 drew it 20 px left of centre); every string done shows an all-done status
- Keys (updated in v1.4):
  - OK click freezes/resumes the readout (frozen hint shows)
  - OK long opens the instrument picker screen (replacing mode cycling)
  - UP/DOWN click steps the target string in instrument modes
  - UP long plays a reference tone for ~1.2 s, capture paused while it
    plays: the current target string in instrument modes (since v1.2);
    A4 in CHROMATIC and VOICE (since v1.4, derived from the user's A4
    calibration)
  - DOWN long opens the settings screen
  - any key counts as activity: the backlight returns to 100% and the
    idle timers reset
- Instrument picker screen (new in v1.4): the picker title; one row per
  instrument, 10 rows (24 px tall, 208 px wide, no scrolling), the current
  instrument highlighted (2 px cyan border, white text) and the others in
  gray with a 1 px border; a footer line at the bottom ("OK confirm /
  OK long cancel"). UP/DOWN click moves the highlight (wraparound); a
  quick double click (reported by the button library as one double-click
  event) moves two rows; holding UP/DOWN moves one row and then keeps
  scrolling about every 190-210 ms until the key is released; OK
  click confirms - the mode updates, strings/range/progress/readout reset
  exactly like the old mode cycling, and the choice is written to NVS
  immediately (only the mode key, so it survives a reboot) before
  returning to the main screen; if the write fails the status line shows
  the save-failed notice for 2.5 s (note name, frequency and needle keep
  updating; only the status line is not overwritten; the notice also
  expires while the readout is frozen). OK long cancels
  (mode unchanged) and returns; any other click does nothing on this
  screen
- Key latency and rapid presses (v1.4): the three keys share one ADC pin
  and the driver reports a press only after ~40 ms and a release only
  after ~120 ms of stable readings, so a click takes effect ~0.3 s after
  the key is released. The button library also treats a second press
  within 180 ms of a release report as part of a multi-click chain, and
  with that release latency a human press always looks too long to it,
  so it reports no click for either press (the same since v1.3: "a quick
  double press does nothing"). Since v1.4 the app re-derives, for UP and
  DOWN, the action each press would have produced on its own: a quick
  double press is two clicks (the second takes effect as soon as the key
  is released, without waiting for the library); a click followed by
  holding the key is one click plus one long press. Two presses count as
  two only when they are at least ~0.12 s apart: the driver needs 120 ms of
  stable release before it accepts a second press, so a faster pair still
  merges into one press and moves once. OK gets no such recovery (a rapid
  double press on OK can still be swallowed). Press timing is taken when
  the driver reports the event, so screen redraws do not disturb it. In
  the picker and the settings screen a long press on UP/DOWN acts as a
  move; on the main screen UP/DOWN long keeps its reference-tone/settings
  meaning
- The bottom hint line rotates over three pages every 2.5 s: instrument
  modes show "pick a string with UP/DOWN, hold UP for the reference /
  OK pause, OK long for the picker / hold DOWN for settings"; CHROMATIC
  and VOICE show "hold UP for an A4 reference / OK pause, OK long for the
  picker / hold DOWN for settings"
- Power (v1.4): "activity" means keys and voiced frames - silent frames
  no longer count (in v1.3 the backlight never dimmed while capture was
  running), and a voiced frame counts even while the readout is frozen or
  the settings/picker screen is open. After 10 s without sound and without keys the backlight drops
  to 30%; sound or any key restores 100%. After 10 minutes with no keys
  and no sound the device enters deep sleep: the screen goes dark and the
  USB serial disappears; any key wakes it back to TUNER ready in about
  1 second, and the wake key itself triggers nothing (the boot key guard
  swallows it)
- Settings screen (v1.3): three rows - A4 reference (415-466 Hz, OK steps
  +1 with wraparound), transpose (OFF/Bb/Eb/F), volume (0-100, OK steps
  +10 with wraparound); UP/DOWN selects the row (a long press moves one
  row too, since v1.4), OK adjusts, OK long saves
  everything (current mode included) to NVS and returns; since v1.4 a
  failed save shows the same save-failed notice on the status line for
  2.5 s. A4 recalibrates note naming, reference tones and the green zone
  together; defaults 440 Hz / 80 / OFF / CHROMATIC restore v1.2 behaviour
  exactly

## 4. Technical Architecture

main/
  tuner.h           - shared constants/types ([PURE] header). Main-path
                      constants unchanged (16 kHz, 1024-sample frame,
                      70-1000 Hz); v1.4 adds the low-path constants: the
                      1536-sample low window (96 ms), the 30/170 Hz low
                      range, the 170 Hz re-check split and the 2x decimation
  tuner_pitch.c/.h  - [PURE] autocorrelation detector ported from
                      feature/ear-buddy ear_pitch.c: RMS gate, earliest-peak
                      + integer-divisor octave safety, parabolic
                      interpolation, median-3; the main-path algorithm and
                      constants stay untouched (only two extra out
                      parameters that change no existing value). v1.4
                      adds a low path: the history window is decimated
                      to 8 kHz (adjacent-pair averaging), multiplied by
                      a Hann window and its autocorrelation normalized
                      by the window-product sum (removes the
                      finite-window ripple), then scanned over lags
                      47..266 (30-170 Hz) with the same peak-picking
                      rules as the main path (energy gate, global peak,
                      earliest significant peak, divisor recheck,
                      parabolic interpolation); on both paths every
                      lag's correlation is computed exactly once (half
                      the multiply-adds on bass frames). It runs when
                      the main path returns nothing (low confidence or
                      rejected below the main floor), lands below
                      170 Hz, or its winner lacks "far-end period
                      support" (the shoulder-ghost check: the maximum
                      autocorrelation around 5x the winning lag,
                      normalized by the overlap lengths, must hold the
                      peak ratio - it is only a trigger); it does not
                      run when the main path was rejected as above the
                      range and passes the support check (over-range
                      guard, so tones above 1 kHz cannot alias into a
                      fake bass note after decimation). The low path's
                      divisor recheck descends to 6 samples (the
                      sub-multiple veto): an aliased mid or high tone
                      leaves a peak whose 1/k lags are strongly
                      correlated, so the recheck pushes the winner out
                      of the low range and the main result stands.
                      Adoption - the low result must be valid
                      (confidence at the gate, inside the low range)
                      and either the main path is empty, or it is
                      below 0.75x the main result, or both paths are
                      voiced and agree within 3% (low path preferred);
                      the reported confidence is the winning path's;
                      main/CMakeLists.txt compiles tuner_pitch.c with
                      -O2 alone (no fast-math flags and no undefined
                      behaviour, so the results do not change; the
                      repository default -Og makes a bass frame overrun
                      the 64 ms frame period)
  tuner_logic.c/.h  - [PURE] (new in v1.4) per-frame decision logic moved
                      out of tuner_ui verbatim: 8-frame green-zone lock,
                      needle EMA 0.35, one chime per lock, auto string
                      advance, voice range tracking, unvoiced reset
  tuner_idle.h      - [PURE] (new in v1.4) static-inline idle policy
                      header: dim after 10 s, sleep due after 600 s; the
                      timing lives in the main.c input task (it wakes every
                      100 ms to call tuner_ui_poll under the LVGL lock,
                      then checks the read-and-clear tuner_ui_sleep_due to
                      decide on deep sleep)
  tuner_modes.c/.h - [PURE] mode tables (10 instruments since v1.4; the
                      first 5 enum values frozen, so old saves keep their
                      meaning), string stepper with lock advance,
                      voice-range tracker
  tuner_audio.c/.h - worker: continuous 16 kHz capture -> detect -> event
                      queue; since v1.4 it keeps a 1536-sample history
                      window for the detector (median-3 smoothing
                      unchanged), summarizes the detection time per 60 s
                      window (one log line only when a frame took at
                      least half the budget or the detector voiced
                      something) and yields once after a
                      frame that reached the budget; tuner_audio_stop
                      ends the worker before deep sleep so that no audio
                      read is in flight while the codec is deleted; the
                      output volume is the one call made from the input
                      task (it shares no mutable state with the data path);
                      reference and lock
                      tones are synthesized with a 32-bit phase accumulator
  tuner_ui.c/.h     - single LVGL screen + instrument picker + idle and
                      battery management; tuner_ui_poll (polled by the
                      input task under the LVGL lock: idle timing, dimming,
                      60 s battery refresh) and tuner_ui_sleep_due
                      (read-and-clear); notices such as save-failed ride
                      the status line for 2.5 s
  main.c            - BSP init -> settings load/apply -> input task (wakes
                      every 100 ms to poll tuner_ui_poll; when
                      tuner_ui_sleep_due fires it runs the deep-sleep flow
                      in a fixed order of 8 steps: 1 a held key refuses
                      sleep for this attempt; 2 no timer wakeup source,
                      keys only; 3 bsp_button_prepare_deep_sleep, failure =
                      esp_restart; 4 enable low-level GPIO wakeup on the
                      button pin, failure = esp_restart (it is the only
                      wake source); 5 stop the audio worker with
                      tuner_audio_stop, failure = esp_restart (the worker
                      is the only task that moves audio data); 6 battery / audio / I2C prepared for
                      deep sleep in turn; 7 take the LVGL lock (failure =
                      esp_restart) then bsp_display_prepare_deep_sleep;
                      8 esp_deep_sleep_start) / audio dispatch
  tuner_synth.h     - [PURE] (new in v1.4) static-inline reference tone
                      phase step: a 32-bit phase accumulator (step =
                      hz * 2^32 / sample rate, the wave table index is
                      the top 10 phase bits); the v1.3 1024-level
                      accumulator made low reference tones sound badly
                      flat (B0 came out at 15.6 Hz)
  tuner_keys.h      - [PURE] (new in v1.4) static-inline key-chain
                      recovery for UP/DOWN: the shared button library turns
                      a quick second press into a multi-click chain and
                      reports no click for either press; this re-derives
                      one action per press (short = click, held = long)
                      from the driver's event order. Every UP/DOWN event
                      is dispatched through tuner_keys_feed; a held press
                      inside a chain is reported by tuner_keys_long_due
                      from tuner_ui_poll
  tuner_stats.h     - [PURE] (new in v1.4) static-inline detector timing
                      statistics: per 60 s window the worst frame, the
                      frame count and the frames that reached the 64 ms
                      budget; the first 1.5 s after boot are skipped
  tuner_settings.c/.h - [PURE] settings model: defaults, sanitisation,
                      transpose table
  tuner_store.c/.h  - NVS persistence (4 scalar keys; missing -> defaults);
                      v1.4 adds tuner_store_save_mode, which writes only
                      the mode key and rejects invalid modes without
                      writing
  tuner_font_20.c   - generated WenKai 20 subset (tuner_strings.h literals)
tests/test_tuner_pitch.c - main-path regression: sine sweep across range,
                      low-E2 detection, octave-safety, median-3, note
                      naming, gates; v1.3: A4 calibration math
tests/test_tuner_pitch_low.c - v1.4 low path: B0 30.87 up to E3 164.81 Hz
                      (harmonics + white noise at 20 dB) within 5 cents
                      worst case (B0 within 8, C1 within 6) and the right
                      octave; 70-170 Hz within 3 cents through the real
                      entry point; weak-fundamental tones still correct on
                      B0/E1 (within 5 cents); 82.41 must not read 41.20;
                      silence and noise return nothing; the original
                      9-point sweep unchanged; 440 Hz never takes the low
                      result; the legacy 1024-sample call matches the
                      pre-change result (within 0.3 Hz); shoulder-ghost
                      escape regression (no 30-70 Hz frame may read
                      >= 170 Hz), no high-tone hijack (280-1000 Hz), and
                      the over-range guard (1005-1050 Hz never produces a
                      decimation-alias bass reading); the v1.3 440.1905 Hz
                      signal is pinned as a regression (within 0.1 Hz);
                      one pin each for the 0.75 clause and the divisor
                      recheck; expression anti-hijack (vibrato, onset
                      ramps, decay and low SNR over 285-1000 Hz keep the
                      final reading on the true note), two-tone inputs
                      (a bass note plus a high sine never reads f/k), and
                      low-pass noise never locks after median-3 and the
                      logic module
tests/test_tuner_modes.c  - first 5 enum values frozen, new mode string
                      counts/tables/cycling, done_mask; v1.3: progress
                      mask, transpose, EMA
tests/test_tuner_store.c  - full round trip, missing-key defaults; v1.4:
                      save_mode writes only the mode key, invalid modes
                      rejected without writing
tests/test_tuner_logic.c  - v1.4: an unvoiced frame resets readout and
                      lock, 8 consecutive frames to lock, one out-of-zone
                      frame clears the count, one chime per lock, lock
                      advances strings and sets done bits, ALLDONE when
                      every string is done, manual stepping never clears
                      done bits, the free mode never advances, voice range
                      tracking, EMA convergence
tests/test_tuner_idle.c   - v1.4: NONE at 9.999 s, DIM once at 10 s,
                      activity restarts the clock and clears the dim flag,
                      SLEEP with sleep_due set at 600 s, step accumulation
tests/test_tuner_text_width.py - v1.4 text pixel budgets: title <= 80 px,
                      hint and picker footer lines <= 228 px, picker row
                      text <= 188 px
tests/test_tuner_ui_pins.py - v1.4 UI source contract: OK long opens the
                      picker, confirm calls tuner_store_save_mode, hold UP
                      plays MIDI 69 in the free mode, 60 s battery refresh,
                      2.5 s notice, no inline lock logic left in
                      handle_audio, no tuner_idle esp_timer created,
                      poll/sleep_due read-and-clear semantics
tests/test_tuner_sleep_contract.py - v1.4 deep-sleep contract: the main.c
                      call order matches the 8 steps above, no timer
                      wakeup source, the audio worker stops before any
                      peripheral is suspended (timeout restarts), and the
                      input loop polls and checks sleep_due on every wake
tests/test_tuner_audio.c - v1.4 audio worker lifecycle: a stop is
                      acknowledged by the worker, a worker that does not
                      acknowledge times out and can be stopped again,
                      stopping twice succeeds, cue/tone requests after the
                      stop do not crash, a stop requested while a reference
                      tone is playing lets it finish, the wait equals the
                      configured timeout, a runaway worker fails the test
                      instead of hanging it, a restarted worker does not
                      replay old jobs
tests/test_tuner_synth.c - v1.4: frequencies recovered from the step for
                      MIDI 21-96 are within 2 cents; B0/E1/E2/C2 within
                      0.1% of the target
tests/test_tuner_keys.c - v1.4 key-chain recovery: simulated physical
                      keys (key-lock decoder + button library state
                      machine, transcribed from the driver source) fed to
                      tuner_keys.h, events handled in generation order and
                      timed on the driver's report instants, against what
                      the library would report for each press on its own;
                      fixed scenarios (including three edge gestures) and
                      random timing sets at three poll cadences (4000 sets
                      and several seeds each), plus directed edge-gesture
                      sets with processing delays up to 120 ms (no
                      failures), all give the action sequence of that truth
tests/test_tuner_stats.c - v1.4 detector timing statistics: boot skip,
                      60 s window edges, budget edge, millisecond
                      truncation, clock going backwards, independent
                      windows
tests/test_tuner_settings.c - defaults, sanitisation, transpose cycling
tools/tuner/gen_assets.mjs - font subset generator + glyph audit

[PURE] modules: zero IDF/LVGL deps; compile with cc -std=c11 -Wall -Wextra
-Werror; registered in tools/validate.sh.

## 5. Risks & AI Default Decisions

| Decision | Value | Rationale |
| --- | --- | --- |
| Range (dual path since v1.4) | main path 70-1000 Hz unchanged + low path 30-170 Hz (8 kHz decimation, lags 47..266) | the main path keeps guitar low E2 to violin E5; bass E1, 5-string B0 and cello C2 land on the low path |
| Green zone +/-5 cents | tight but visible | standard tuner display |
| Lock = 8 frames (~0.5 s) | stable, not sluggish | 64 ms frames |
| No string-target markers | v1.1 adds instrument modes | guitar/ukulele/violin strings with auto-advance |
| Bass mode (was "no bass mode") | added in v1.4 | the low path crosses the 70 Hz main floor with a 96 ms history window; the 5-string bass is kept (worst error 5.46 cents at 20 dB in the synthetic host tests) |
| Settings in NVS (v1.3) | 4 scalar keys | mode/volume/A4/transpose; missing keys take defaults (CHROMATIC/80/440/OFF); no blob, no migration needed |
| Risk: low-string detection in noise | synthetic tests + device check | lowest period ~229 samples vs 1024 frame (main path) |
| Risk: B0 (30.87 Hz) accuracy | synthetic host tests + device check | B0 completes only ~2.4 periods in the 96 ms window, little octave headroom; worst error 5.46 cents at 20 dB (2.66 without noise), degrading to about +/-32 cents at 10 dB |
| Risk: low-register readout wander | the low path uses a Hann-windowed autocorrelation normalized by the window-product sum; plain (n-L) normalization measured worse and was rejected | the finite-window truncation term shifts the very flat low-note peak: without windowing the worst error at 20 dB was E1 +13.1 cents and it drifts with the window phase; with windowing 5.46 (B0), 3.76 (C1), 2.96 (E1) and <= 1.89 cents over 70-170 Hz. When both paths are voiced and agree within 3% the low path wins, so 70-170 Hz bass and cello notes benefit; above 170 Hz the v1.3 main path is unchanged and its low end still wanders by a few cents. On the device (round 2, phone speaker) B0, E1 and C2 occasionally jumped to about +30 cents while E2 and above were stable, and every note still locked green. A host experiment reproduced it: the low path's "earliest qualified peak" rule (0.80 x the global maximum) stops on a noise shelf on the left shoulder of the very wide low-note peak, 2-3.5 lags short of the true period, so the error is always positive; pure argmax picking is not an option because it reads f/2 and f/3 at 20 dB. Taking the maximum inside a 30-lag window after the threshold crossing clears it in the experiment and is left for the next version, since the peak rule is also the octave protection |
| Risk: tones above the range read as a fake bass note | the low path does not run when the main path was rejected as above the range and passes the support check | after decimation the low path sees a strong 800-2000 Hz tone as a high-confidence peak near lag 48 (150-170 Hz); 1005-1010 Hz showed "--" in v1.3. Known and not addressed here: 1020/1050 Hz read as ~510/525 Hz on the v1.3 main path |
| Risk: main-path shoulder ghost | far-end period support check (the correlation at ~5x the winning lag, normalized by the overlap lengths, falling below the ratio marks it), and marked frames also run the low path; false triggers are caught by the low path's sub-multiple veto | with a true fundamental under 70 Hz the autocorrelation shoulder near lag 16 can pass as a legal peak (~1000 Hz out, high confidence) and the low path would be skipped. The unnormalized support ratio keeps only a 2% margin on steady tones; vibrato, slow onsets and fast decay pushed it under the threshold and hijacked mid and high notes into a fake bass at f/k (review: 32-83 of 128 frames with +/-30 cent vibrato). With the veto: 0 hijacked frames for +/-30 cent vibrato, onset ramps, per-frame decay and 6 dB SNR; a few f/k aliases remain at 3 dB SNR and below, where v1.3 also misreads |
| Risk: detection time on bass frames | every lag's correlation computed once on both paths; tuner_pitch.c compiled with -O2 alone; once-a-minute frame-time summary; measured on the device | the firmware defaults to -Og on a core without an FPU. First device round: a frame below 170 Hz ran longer than 64 ms, the audio task saturated the CPU (9 task-watchdog hits) and the readout wandered by up to 32 cents, while A4 on the main path alone locked normally; the multiply-adds were cut from 720k to 336k first and -O2 added afterwards - see the device record |
| Reference tone synthesizer resolution | 32-bit phase accumulator since v1.4 (tuner_synth.h, pinned by a host test) | the v1.3 1024-level accumulator floors its step: the B0 reference tone came out at 15.6 Hz, E1 at 31.25 Hz, E2 92 cents flat; the low modes are the point of v1.4 |
| Risk: deep-sleep entry and wake on device | flash the release image and wait the full 10 idle minutes with a streaming serial recorder; the wake key is swallowed by the boot key guard | expected: any key back to TUNER ready and no action triggered (wake time as measured); the USB serial disappears during deep sleep. The second test round caught a crash on entry: bsp_audio_sleep() deleted the codec device while the audio worker was still inside its read, and the worker read the freed device object (instruction access fault, a reboot every 10 idle minutes, the screen only ever dimmed). Fixed by stopping the worker first (step 5), pinned by the sleep contract and the worker lifecycle test |
| Risk: 10-row picker readability | 24 px rows, 188 px in-row text budget test | ten rows fit the 240x320 panel without scrolling at the 20 px font |
| Risk: rapid UP/DOWN presses seem ignored | the app re-derives the action of every UP/DOWN press (pure module tuner_keys.h, timed on the driver's report instants); a host test checks it against a simulator transcribed from the driver source; confirm the feel on the device and record the longest wait of the input task for the UI lock | two causes stack up: a release is reported only after 120 ms of stable readings, so a second press closer than that merges into the first one; and a second press within 180 ms of a release report joins the button library's multi-click chain, whose test uses the reported press-to-reported release time, which a human press always exceeds, so it reports no click for either press (the same since v1.3). Changing the driver affects every app and is out of scope here. The library reports press, release, then the click about 180 ms later - release always comes first, so a release event cannot simply replay a click (a first attempt made every single click move twice); the recovery replays only when the second press arrives before the first click does. Device round 3 (2026-12-22): a quick double press at least ~0.12 s apart moves two rows; a faster pair is merged by the driver's 120 ms release lock and the app never sees the second press, so supporting it needs a shared-driver change. The same round measured a 101 ms wait for the UI lock; timing on processing instants can misjudge at that delay, so the module now judges on the driver's report instants |
| Risk: very quiet sustained notes dim the screen | expected behaviour, spelled out in the copy | silent frames are not activity: a sustained tone below the RMS gate counts as silence, so the screen dims after 10 s until sound or a key returns |

### Device verification record

| # | Item | Expected | Result |
| --- | --- | --- | --- |
| 1 | Fresh-save boot | `TUNER ready`, CHROMATIC by default, battery shown correctly | Pass (2026-12-20 round 1, archive `8e60fa39...`, fresh save) |
| 2 | v1.3 save (mode = VIOLIN) | still VIOLIN after boot; A4/transpose/volume unchanged | Pending (the save format and loader are unchanged; host tests cover the round trip and missing keys) |
| 3 | Instrument picker | hold OK lists the 10 instruments with the current one highlighted; picking BASS survives a reboot | Partly pass (2026-12-20/22): the 10 instruments are listed, highlight and UP/DOWN move work; "survives a reboot" to be confirmed |
| 4 | Bass detection | 41.2/55.0/73.4/98.0 Hz (and 30.9 Hz) read correctly, no octave jumps; 82.4 Hz shows E2, not E1 | Pass for note names and octaves (2026-12-20 round 2, archive `e0e146bf...`): B0, E1, C2, E2, A2, D3 and A4 all lock, 82.4 Hz shows E2; B0/E1/C2 sometimes jump to about +30 cents (see the risk table, next version). 55.0/73.4/98.0 Hz were not played on the device on their own |
| 5 | Free-mode reference tone | hold UP plays the A4 reference | Pending (in round 3 "tap then hold UP" on the main screen stepped a string and played the reference tone; its intonation cannot be judged by ear) |
| 6 | Power (dim + battery) | the backlight dims after 10 s of silence and sound or a key restores it; the battery percent moves over time | Partly pass (2026-12-20 round 1): dim and restore work; the battery percent moving over time to be confirmed |
| 7 | Deep sleep and wake | after 10 idle minutes the device sleeps (screen off, USB gone) with no panic in the serial log; any key returns to `TUNER ready` (wake time as measured) and the wake key triggers nothing. The device uses the chip's own USB serial, which drops during deep sleep, so the boot lines before re-enumeration cannot be read and the reset reason is not required from the log | Pass (2026-12-22 round 3, archive `8b6d3d7b...`): asleep after 600.8 idle seconds, no panic in the sleep-entry log; after a key press the USB serial came back and `TUNER ready` followed 1.05 s after boot; the wake key triggered nothing. Four error-level `i2s_channel_disable ... has not been enabled yet` lines appear at entry: the shared driver's expected handling of channels that are already stopped, harmless |
| 8 | Regression | GUITAR/UKULELE/VIOLIN string stepping, lock chime, freeze, settings save | Pending |
| 9 | String dots centred | in GUITAR/BASS the dot row is symmetric about the screen centre line | Pass (2026-12-20 round 2) |
| 10 | Bass frame detection time | while bass notes play, the serial line `detect: worst frame ... voiced ... (60 s)` (at most one per minute, printed only when a frame took at least 32 ms or the detector voiced something - no line means neither happened) stays at or below 40 ms with 0 frames over the budget, and no task watchdog fires; the measured value goes into this record 40 ms target missed, works in practice (2026-12-22 rounds 3 and 4): with no tone the worst frame per minute was 28-46 ms with 0 frames over the budget; while bass notes played (and the screen kept updating the readout) the worst was 70-73 ms with 8-10 frames over the budget per minute (about 1%); while the screen was being redrawn the worst was 111-113 ms with 1-7 frames over the budget per minute. A bass frame runs both detector paths, and the UI task and the audio task share priority 4 and take turns. No task watchdog at any time, all seven notes lock. Cutting the bass-frame cost is on the next-version list together with the +30 cent peak rule |
| 11 | Picker rapid and held presses | two short taps at least ~0.12 s apart move two rows (also when the second tap is held ~0.2 s); eight quick taps move eight rows; holding for ~0.5 s scrolls continuously and stops within ~0.12-0.2 s of the release (it may move one more row, the release is reported 120 ms late); holding UP for ~2 s moves ~9-10 rows; on the main screen, releasing after hold-DOWN entered the settings screen does not move the row, and a tap followed at once by holding UP steps one string and plays the reference tone; in the settings screen a quick double press moves two rows; two edge gestures each move one row: "tap, hold ~0.6 s, then tap at once after the release" and "two quick taps, then one more press ~0.25 s later" | Pass (2026-12-22 round 4, archive `efb522f7...`, key timing on the driver's report instants): the whole list passed, including a double press at least ~0.12 s apart, a tap followed by a ~0.45 s press that moves one row without scrolling, and both edge gestures. The round-3 remark "a quick double press moves one row" came from a pair under ~0.12 s apart, which the driver merges into one press |
| 12 | Input-task wait for the UI lock | over the whole key test the serial line `LVGL lock wait N ms (new maximum)` appears only for a new maximum of at least 30 ms; the measured maximum goes into this record (above 70 ms the key timing must not depend on processing instants) | 101 ms in round 3, 99 ms in round 4 (2026-12-22, both while the picker opened). Key timing now uses the driver's report instants; in round 4 the whole key list passed under the same delay |

### Release record

| Version | Community revision | Date | Notes |
| --- | --- | --- | --- |
| v1.1 | rev 2615 | 2026-10-11 | first release |
| v1.2 | rev 3466 | 2026-10-22 | reference-tone release |
| — | rev 5463 | 2026-11-12 | — |
| v1.3 | rev 6170 | 2026-11-19 | machine review |
| v1.4 | — | — | not released yet |

## 6. Delivery Report Format

Build / Host tests / Device tests / Unverified reported separately. Device
check needs a real sustained instrument note (user-provided).
