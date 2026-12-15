<p align="right"><a href="PRD_CHEER.zh_CN.md">简体中文</a> | English</p>

# CHEER - Pocket Praise Spirit

> Status: In implementation (v1.4 in progress)
> Hardware: FoloToy AI Passport (ESP32-C3, 240x320 ST7789P3, 3 ADC buttons, ES8311)
> Target branch: feature/cheer (from upstream main)
> PRD version: v1.4 (2026-12-14: CARE/FIT/SAY scenes, library expanded to
> 224 cards, glow tiers, mute switch)
> History: v1.0 (2026-10-22: initial release - praise-card dispenser with
> bag draw, warm chime, brightness-growth spirit, milestone celebrations,
> history browse); v1.1 (2026-10-26: voltage readout, idle deep sleep);
> v1.2 (2026-11-10: 124-card library, balanced line breaks, history moved
> to the top of the screen, system-heap allocator); v1.3 (2026-11-17:
> scene picker, growth-scale chimes, library expanded to 164 cards,
> favorite cards)
> Mode: user-authorized build; chime synth ported from feature/ear-buddy
> (same repository, device-proven 2026-10-20)

## 1. Product Overview

- UI name: CHEER — a pocket praise spirit you wear
- Fully offline; no network, no account, no microphone use in v1
- Press OK: the spirit hands you one warm praise card (Simplified Chinese)
  with a soft chime; every card you take feeds its glow; the chime
  transposes up as the spirit grows (v1.3)
- v1.3 scene picker (nine scenes since v1.4): hold OK to open the picker
  (DAILY / WORK / STUDY / BRAVE / NIGHT OWL / OUT & ABOUT / CARE
  (low days / sick days) / FIT (sport / workouts) / SAY (social /
  speaking up) / ALL); draws then come from that scene's own bag, and the
  active scene tags the title row
- v1.3 favorites: hold OK while browsing history to favorite a card; the
  FAVS row browses saved cards, and every 10 favorites plays a fanfare
- v1.4 glow tiers: the long-term chase past MAX GLOW - crossing 480/640/
  800/1000/1250/1600/2000 lifetime cards enters the MOON / SAKURA / LAKE /
  STAR / DAWN / COMET / AURORA tiers; the lantern takes the tier color,
  and the final AURORA tier is uncapped
- v1.4 mute switch: long-press UP on the card screen toggles mute, stored
  to NVS immediately; while muted every chime is silent, unmuting answers
  with one draw chime
- Anti-repeat "praise bag": cards are drawn without replacement until the
  bag empties, then reshuffled - no card repeats until you have seen them
  all, and never the same card twice in a row across a reshuffle (the
  same rules hold inside a single scene's bag)
- The spirit grows brighter with collected cards: 6 stages from a faint
  ember to a radiant glow; a stage-up plays a small fanfare celebration

## 2. Hardware Facts

- Same board baseline as the repository guide; battery % top-right with
  the cell voltage underneath (bsp_battery_soc()/bsp_battery_mv(),
  -1 -> "--%" / "--.-V"). Readings are cached in RTC memory so a deep-sleep
  wake immediately shows the pre-sleep values; a 30 s LVGL timer refreshes
  them (and every draw refreshes instantly)
- No RTC: growth is driven by the lifetime collected-count, never by dates
- ES8311 playback only in v1 (no capture); Q15 integer wavetable synth
  ported from EAR BUDDY's ear_tone.c (no-FPU-safe, ~1% CPU)
- Chinese text requires a bundled subset font; see section 5

## 3. Behavior, Screen & Buttons

Single screen, redesigned UI (not the demo shell):

- Top: "CHEER" title; the active scene tags the title when a scene other
  than ALL is picked (e.g. "SCENE: WORK"); battery % and voltage top-right
- Center: the praise card - category chip (Montserrat 14, DAILY/WORK/
  STUDY/BRAVE/NIGHT/OUT/CARE/FIT/SAY; " FAV" suffix on favorited cards)
  above the card text in the bundled CJK font, up to 3 lines
- Below the card: the spirit, a procedurally drawn paper lantern whose
  palette brightens across 6 stages (ember -> spark -> glow -> warm ->
  bright -> radiant; thresholds 0/10/30/80/160/320 collected); once praise
  enters a glow tier the halo and inner light take the tier color (MOON
  moonwhite / SAKURA sakura pink / LAKE lake blue / STAR star violet /
  DAWN dawn red / COMET comet blue / AURORA aurora green) while halo size
  and opacity keep following the growth stage
- Aux line: "PRAISE n / goal" lifetime count + next stage target; at the
  final stage "PRAISE n - MAX" (ASCII only: Montserrat 14 has no U+00B7);
  from 10000 on just "PRAISE n" - five digits plus the suffix would not
  fit the aux column (140 px) next to the lantern
- Top status line (ASCII, left-aligned at x=14; budget 169 px before the
  right-aligned voltage label; the separator is two spaces):
  - live card: "UP/DN HIST  UPL MUTE"; while muted the whole line reads
    "MUTED  UPL SOUND"
  - top stage below the first tier: "MAX n/480"; inside a glow tier the
    tier name and next floor ("MOON 480/640"); the final tier has no goal
    ("AURORA n") - these lines carry no key hint
  - history browse: "-n/N[ FAV][  MUTED]"; favorites: "Fn/N[  MUTED]";
    no favorites yet: "NO FAVS[  MUTED]" (a resting line, so it keeps the
    mute suffix)
  - transient flashes (overwrite the line until the next action):
    "FAV n SAVED!", "<TIER> GLOW!" - event text only, never a mute suffix
- OK click: draw the next card (bag algorithm) + warm 3-note arpeggio;
  count +1; crossing a stage threshold adds a 5-note fanfare and the
  spirit brightens; crossing a glow-tier floor plays the 6-note rising
  glow run (root+4 to root+16, a rising scale sharing the fanfare's top
  note, all <= MIDI 96) and flashes "<TIER> GLOW!"
- UP/DOWN: browse the drawing history (most recent first, cap
  CHEER_HISTORY_CAP; browsing plays no sound and does not change the
  count); the first OK after browsing draws a fresh card
- OK hold: opens the scene picker on the card screen; while browsing
  history it favorites/unfavorites the current card (on-screen hint)
- UP hold (v1.4): toggles mute on the card screen (live or browsing) and
  persists immediately; muting is silent, unmuting plays one draw chime;
  no effect in the picker or the favorites browser. Muting takes effect
  at the next note boundary: a sequence already playing finishes its
  current note and drops the rest silently (accepted v1.4 behavior)
- Scene picker: night overlay (270 px tall, 20 px rows, 11 rows; spans
  y 34..304 so it never covers the title, and while open it hides the
  status line, voltage and bottom hint labels); rows = ALL / nine scenes /
  FAVS; UP/DOWN moves, OK confirms (a fresh
  card is drawn from the new scene at once, the scene is stored in NVS and
  tags the title), OK hold cancels; picking FAVS enters the favorites
  browser (UP/DOWN browse, OK draws a fresh card and leaves, OK hold
  unfavorites the current card - on an empty page it opens the scene
  picker instead, "Fn/N" on top; every 10 favorites plays a
  fanfare and flashes "FAV n SAVED!")
- 10 s idle dims the backlight to 30%; 60 s idle enters deep sleep with
  any-key GPIO wake (~0.6 s to ready; SOC/voltage re-read fresh each boot,
  gauge suspend/restart handshake per the baseline low-power demo)

## 4. Technical Architecture

main/
  cheer.h           - shared constants ([PURE] header)
  cheer_cards.c/.h  - [PURE] praise-card library (224 cards, 9 groups:
                      4 x 31 + NIGHT/OUT/CARE/FIT/SAY x 20) and the
                      shuffled-bag draw engine (Fisher-Yates over
                      xorshift32, no-repeat across reshuffle; scene bags
                      draw from a contiguous group window) + stage math +
                      group chip text/colors (>= 5:1 on the card paper,
                      test-enforced; text columns tied to the 186 px card
                      label by static asserts); zero IDF/LVGL deps
  cheer_fav.c/.h    - [PURE] favorite-card list (cap 32, NVS blob
                      roundtrip, every-10 milestone math). v1.3; the
                      deserializer drops out-of-range indices since v1.4
  cheer_glow.c/.h   - [PURE] glow-tier table (7 floors/names/colors) and
                      the tier lookup. v1.4
  cheer_status.c/.h - [PURE] status-line text formats, rendered through
                      cheer_status_render (live/browse/favs views) and
                      cheer_status_flash (event text only); ASCII only,
                      two-space separator, always NUL-terminated, -1 when
                      the text does not fit. v1.4
  cheer_tone.c/.h   - [PURE] Q15 wavetable synth ported from ear_tone.c
                      (LUT + 3 partials + attack/decay/release envelope)
                      plus the growth-scale chime note tables and the glow
                      run. v1.3/v1.4
  cheer_audio.c/.h  - worker task: serializes bsp_audio calls; plays the
                      draw chime, stage-up fanfare and glow run transposed
                      by the spirit's stage (fanfare/glow share note
                      timing); the mute flag gates queued and running
                      sequences worker-side; volume fixed at 80. v1.4
                      adds mute
  cheer_store.c/.h  - NVS persistence: lifetime count ("cc"), scene ("sc"),
                      favorite blob ("fv"), favorite-milestone high-water
                      ("fm"), mute switch ("mu", only 1 counts as muted);
                      pre-v1.3 devices migrate by defaults
  cheer_ui.c/.h     - single LVGL screen: card view with FAV chip mark,
                      history browse, modal scene picker overlay (11 rows),
                      dynamic mode hints, procedural lantern spirit (6
                      stage palettes + 7 glow-tier colors), idle backlight
                      manager
  cheer_font.c/.h   - generated CJK subset font (28 px, 4 bpp) covering
                      the card library's characters, four punctuation
                      glyphs the generator force-includes (·—…、 unused)
                      and the ASCII 0x20-0x3F chrome range
  main.c            - BSP init -> input dispatch -> draw -> UI/audio
tests/test_cheer_cards.c - library integrity, bag exhaustion/no-repeat,
                      stage thresholds, group extents (legacy six pinned),
                      chip uniqueness/contrast, whole-library line balance,
                      scene bags, rng anti-stick
tests/test_cheer_glow.c  - tier floors increase, first above the top stage,
                      exhaustive tier lookup, name/color constraints. v1.4
tests/test_cheer_status.c - exact status and progress strings, truncation
                      with NUL termination, pixel budgets. v1.4
tests/test_cheer_fav.c   - favorite toggle/cap/serialization/milestones
tests/test_cheer_tone.c  - LUT peak, render silence-after-end, no clip,
                      growth-scale monotonicity, 6-note glow run
tests/test_cheer_ui_budget.c - Montserrat 14 pixel budgets for the chrome
                      strings (frozen width table). v1.3/v1.4
tests/test_cheer_ui_ascii.py - every panel-bound string literal is ASCII:
                      all of cheer_ui.c / cheer_status.c, and in main.c
                      only the cheer_ui_set_hint() arguments (\u escapes
                      rejected; Chinese log strings allowed). v1.4

[PURE] modules compile with cc -std=c11 -Wall -Wextra -Werror and are
registered in tools/validate.sh. Bag state lives in RAM only (fresh
shuffle per boot); the lifetime count, scene, favorites, milestone
high-water and mute switch persist in NVS.

## 5. Chinese Font Pipeline

- Source: Noto Sans SC (SIL OFL 1.1) - subset = unique characters of
  CHEER_CARDS[] plus four punctuation glyphs the generator force-includes
  (·—…、 - three of them are not even fullwidth, and nothing displays
  them any more) and the ASCII 0x20-0x3F range (digits and UI punctuation)
- Generation: tools/gen_cheer_font.mjs (wrapped by gen_cheer_font.sh)
  runs lv_font_conv --size 28 --bpp 4 over the parsed character set; the
  output is committed as main/cheer_font.c and regenerated only when the
  library changes. The generator spawns no shell: bunx --bun when bun is
  on PATH, otherwise node against npm's npx-cli.js (package-manager
  installs fall back to plain npx), always --no-install (offline
  npm-cache hit, never network). On Windows npm's npx still starts the
  converter through cmd.exe; the glyph coverage check run afterwards
  guards the result
- Size: 749 glyphs (716 non-ASCII + 33 ASCII: the 0x20-0x3F block plus
  tilde) = ~240 KB of bitmap data in v1.4 (233 KiB measured in
  main/cheer_font.c); the app partition has ~7 MB headroom
- The static gate runs the coverage check via tools/check_glyphs.py: it
  scans the string literals under main/ and asserts every non-ASCII
  character has a glyph in the bundled fonts' cmaps; the count it reports
  is len(checked) - the distinct non-ASCII code points found in main/'s
  display string literals (712 in v1.4; the font itself carries 716,
  including the four unused punctuation glyphs)

## 6. Risks & AI Default Decisions

| Decision | Value | Rationale |
| --- | --- | --- |
| Card count 224, 4 groups x 31 + 5 x 20 | variety without bloat | full bag cycle = 224 draws no-repeat |
| Scene picker via OK hold | zero new buttons | picker row == scene id, stored in NVS |
| Favorite cap 32, milestone every 10 | NVS blob size | 64 B rewrite per toggle, cheap |
| 6 stages at 0/10/30/80/160/320 | mirrors EAR BUDDY pacing | proven growth rhythm |
| Glow tiers 480/640/800/1000/1250/1600/2000 | long-term goal past MAX GLOW | floors never coincide with stage thresholds, so one draw triggers one celebration |
| Mute via UP hold (card screen only) | no new buttons, no picker row | persisted to NVS at once; one chime confirms unmute |
| New scene chips CARE 0x6B3A5B / FIT 0x3F5A2A / SAY 0x1F5A8C | >= 5:1 on the card paper | match the existing chip system; DAILY measured 4.8:1 and was darkened to 0x9B570F |
| History cap 20 | RAM bounds | LVGL label reuse |
| Chinese cards, English chrome | audience is Chinese-first | title/hints stay Montserrat |
| No mic / no TTS in v1 | keep v1 shippable today | prosody ideas deferred |
| Risk: fixed cards decay | 224-card bag + glow-tier chase | reviewer-identified weakness |

## 7. Delivery Report Format

Build / Host tests / Device tests / Unverified reported separately. Device
test needs only buttons and ears (no instrument); the battery calibration
run has priority for the device today, so on-device verification may trail
the build gate.

## 8. Release Record

- v1.4: published as community revision 8488 on 2026-12-15 (machine review,
  about five minutes after submission). The published image
  `CHEER-1.4-c771b62e.bin` (1,063,728 bytes) is byte-identical to the
  merged image of the release build archive of commit `2c164a1`. It was
  flashed on device on 2026-12-15 (23:45 local time) as a segmented flash
  (bootloader, partition table and application at their own addresses) and
  booted clean from a fresh state: `App version: 2c164a1`, `CHEER ready
  (praise 0, audio 1, mute 0)`, no error lines. The owner then confirmed
  the first screen, card draws, the 11-row scene picker with the three new
  scenes, mute on and off, and history browsing.
